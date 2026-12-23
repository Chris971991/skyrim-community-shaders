// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): dynamic resolution for the FSR upscaler. See DovakarnUpscale.h.
// Modified by the Dovakarn team, 2026-12-19.

#include "DovakarnUpscale.h"
#include "Dovakarn/CardWatch.h"
#include "Dovakarn/HistoryCut.h"
#include "Dovakarn/Settle.h"
#include "DovakarnShadows.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <winrt/base.h>

extern "C"
{
	__declspec(dllexport) volatile int DovakarnUpscaleOverride = -1;
	__declspec(dllexport) volatile float DovakarnUpscaleScale = 1.0f;
	__declspec(dllexport) volatile float DovakarnUpscaleBehind = 0.0f;
	__declspec(dllexport) volatile float DovakarnUpscaleFrameMs = 0.0f;
	__declspec(dllexport) volatile unsigned DovakarnUpscalePictures = 0;
	__declspec(dllexport) volatile unsigned DovakarnUpscaleForgotten = 0;
}

namespace DovakarnUpscale
{
	namespace
	{
		constexpr auto kIni = ".\\Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini";
		constexpr int kQueries = 4;

		float ReadFloat(const char* a_section, const char* a_key, float a_default, const char* a_path)
		{
			char buf[64]{};
			GetPrivateProfileStringA(a_section, a_key, "", buf, sizeof(buf), a_path);
			if (!buf[0])
				return a_default;
			char* end = nullptr;
			const float v = std::strtof(buf, &end);
			return (end != buf && std::isfinite(v)) ? v : a_default;
		}

		// Display Tweaks' frame rate limit (its custom file wins over its own), 0 when none
		float DisplayTweaksLimit()
		{
			const float custom = ReadFloat("Render", "FramerateLimit", -1.0f, ".\\Data\\SKSE\\Plugins\\SSEDisplayTweaks_custom.ini");
			if (custom >= 0.0f)
				return custom;
			return std::max(0.0f, ReadFloat("Render", "FramerateLimit", 0.0f, ".\\Data\\SKSE\\Plugins\\SSEDisplayTweaks.ini"));
		}

		// J, K, L, M or 1 to 4; 0 for anything else
		unsigned ReadPreset(const char* a_path, unsigned a_default)
		{
			char buf[16]{};
			GetPrivateProfileStringA("Upscale", "Preset", "", buf, sizeof(buf), a_path);
			const char c = char(buf[0] & ~0x20);
			return !buf[0] ? a_default : c >= 'J' && c <= 'M' ? unsigned(c - 'J' + 1) : buf[0] >= '1' && buf[0] <= '4' ? unsigned(buf[0] - '0') : 0u;
		}

		DovakarnSettle::Settle settling;
		DovakarnHistory::Count told;

		winrt::com_ptr<ID3D11Query> queries[kQueries];
		bool issued[kQueries]{};
		uint64_t frame = 0;
		LARGE_INTEGER qpf{};
		LARGE_INTEGER lastFrame{};
		LARGE_INTEGER lastChange{};
		LARGE_INTEGER lastDown{};
		LARGE_INTEGER lastLog{};
		float scale = 1.0f;
		float behind = 0.0f;   // share of recent frames the card was still on the previous frame
		float frameMs = 0.0f;  // smoothed frame time
		float targetFps = 60.0f;
		bool targetKnown = false;
		uint32_t changes = 0;
		// A step down is checked 1.5 s later: when the frame did not get faster the card was not what held it back (the
		// processor was), so the step is undone and no step down is tried again for a while (10 s, doubling up to 80 s)
		bool checking = false;
		LARGE_INTEGER checkFrom{};
		float checkScale = 1.0f, checkFrameMs = 0.0f;
		LARGE_INTEGER holdUntil{};
		double holdSeconds = 10.0;

		double Seconds(const LARGE_INTEGER& a_from, const LARGE_INTEGER& a_to)
		{
			return qpf.QuadPart ? double(a_to.QuadPart - a_from.QuadPart) / double(qpf.QuadPart) : 0.0;
		}
	}

	void Load()
	{
		settings.dynamicResolution = GetPrivateProfileIntA("Upscale", "DynamicResolution", 0, kIni) != 0;
		settings.targetFps = std::max(0.0f, ReadFloat("Upscale", "TargetFps", 0.0f, kIni));
		settings.minScale = std::clamp(ReadFloat("Upscale", "MinScale", 0.5f, kIni), 0.33f, 1.0f);
		settings.maxScale = std::clamp(ReadFloat("Upscale", "MaxScale", 1.0f, kIni), settings.minScale, 1.0f);
		settings.log = GetPrivateProfileIntA("Upscale", "Log", 0, kIni) != 0;
		// These are the server's to switch for everybody: the player's own file, else the server's, else the default
		constexpr auto kServer = DovakarnShadows::kServerIniPath;
		settings.settle = std::clamp(int(GetPrivateProfileIntA("Upscale", "Settle", int(GetPrivateProfileIntA("Upscale", "Settle", 1, kServer)), kIni)), 0, 2);
		settings.settleSeconds = std::clamp(ReadFloat("Upscale", "SettleSeconds", ReadFloat("Upscale", "SettleSeconds", 5.0f, kServer), kIni), 0.0f, 60.0f);
		settings.preset = ReadPreset(kIni, ReadPreset(kServer, 0));
		settings.mask = GetPrivateProfileIntA("Upscale", "Mask", int(GetPrivateProfileIntA("Upscale", "Mask", 1, kServer)), kIni) != 0;
		settings.widen = GetPrivateProfileIntA("Upscale", "Widen", int(GetPrivateProfileIntA("Upscale", "Widen", 1, kServer)), kIni) != 0;
		settings.mip = std::clamp(ReadFloat("Upscale", "Mip", ReadFloat("Upscale", "Mip", 1.0f, kServer), kIni), 0.0f, 1.0f);
		const auto shared = [](const char* a_key, float a_default, float a_min, float a_max) {
			return std::clamp(ReadFloat("Upscale", a_key, ReadFloat("Upscale", a_key, a_default, kServer), kIni), a_min, a_max);
		};
		settings.fsrMip = shared("FsrMip", 0.5f, 0.0f, 1.0f);
		settings.fsrHdr = shared("FsrHdr", 1.0f, 0.0f, 1.0f) != 0.0f;
		settings.fsrLens = shared("FsrLens", 1.0f, 0.0f, 1.0f) != 0.0f;
		settings.flies = shared("Flies", 1.0f, 0.0f, 1.0f);
		settings.fliesRain = shared("FliesRain", 1.0f, 0.0f, 4.0f);
		settings.fsr4 = shared("Fsr4", 0.0f, 0.0f, 1.0f) != 0.0f;
		logger::info("[Dovakarn] Upscale: Settle={} SettleSeconds={} Preset={} Mask={} Widen={} Mip={}; FSR: FsrMip={} FsrHdr={} FsrLens={} Flies={} FliesRain={} Fsr4={}", settings.settle,
			settings.settleSeconds, "0JKLM"[settings.preset], int(settings.mask), int(settings.widen), settings.mip, settings.fsrMip, int(settings.fsrHdr), int(settings.fsrLens),
			settings.flies, settings.fliesRain, int(settings.fsr4));
		scale = settings.maxScale;
		DovakarnUpscaleScale = scale;
		QueryPerformanceFrequency(&qpf);
	}

	bool BeginFrame(bool a_menu)
	{
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		const double now = qpf.QuadPart ? double(t.QuadPart) / double(qpf.QuadPart) : 0.0;
		const bool before = settling.Waiting(), waits = settling.Frame(now, a_menu, settings.settleSeconds);
		if (before && !waits)
			logger::info("[Dovakarn] Upscale: the game has settled, {:.1f} s after the arrival. The card's memory: {}", settling.SinceArrival(now), DovakarnCard::Memory());
		else if (!before && waits)
			logger::info("[Dovakarn] Upscale: an arrival, {}", settings.settle ? "so DLSS waits until the game has settled" : "and Settle=0: the upscaler goes on");
		return settling.Anew() && !a_menu;
	}

	bool Waiting()
	{
		return settings.settle != 0 && settling.Waiting();
	}

	bool HeldBack(bool a_dlss, bool a_fsr)
	{
		return Waiting() && (a_dlss || (a_fsr && settings.settle == 2));
	}

	void Told(bool a_forget, const DovakarnHistory::Cut& a_history)
	{
		if (told.Told(a_forget, a_history.Expected()))
			logger::warn("[Dovakarn] Upscale: {} of the last {} pictures had to be made without the ones before them, and nobody had arrived anywhere. Leaves, grass and "
						 "roofs get stairs and shimmer like that. The camera's last jump: from {:.0f}, {:.0f}, {:.0f} to {:.0f}, {:.0f}, {:.0f}. So far: {} such thousands, {} of {} pictures",
				told.Over(), told.kWindow, a_history.from[0], a_history.from[1], a_history.from[2], a_history.to[0], a_history.to[1], a_history.to[2], told.Bad(), told.forgotten,
				told.pictures);
		DovakarnUpscalePictures = told.pictures;
		DovakarnUpscaleForgotten = told.forgotten;
	}

	bool SizeForDynamic()
	{
		return settings.dynamicResolution;
	}

	int OverrideFixedMode()
	{
		const int o = DovakarnUpscaleOverride;
		return (o >= 0 && o <= 4) ? o : -1;
	}

	bool DynamicInUse(bool a_fsrActive)
	{
		const int o = DovakarnUpscaleOverride;
		return settings.dynamicResolution && a_fsrActive && (o == -1 || o == 10);
	}

	float DynamicScale()
	{
		return scale;
	}

	void OnSceneSubmitted(ID3D11Device* a_device, ID3D11DeviceContext* a_context, double a_refreshRate, bool a_fsrActive)
	{
		if (!a_device || !a_context)
			return;

		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		const float ms = lastFrame.QuadPart ? float(Seconds(lastFrame, now) * 1000.0) : 0.0f;
		lastFrame = now;

		const bool active = DynamicInUse(a_fsrActive);
		if (!active && !settings.log)
			return;

		// The card is behind when last frame's marker is still pending now that this frame's scene is submitted
		const int idx = int(frame % kQueries), prev = int((frame + kQueries - 1) % kQueries);
		bool sample = false, wasBehind = false;
		if (frame > 0 && issued[prev] && queries[prev]) {
			const HRESULT hr = a_context->GetData(queries[prev].get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
			sample = SUCCEEDED(hr);
			wasBehind = hr == S_FALSE;
		}
		if (!queries[idx]) {
			D3D11_QUERY_DESC desc{ D3D11_QUERY_EVENT, 0 };
			a_device->CreateQuery(&desc, queries[idx].put());
		}
		if (queries[idx]) {
			a_context->End(queries[idx].get());
			issued[idx] = true;
		}
		frame++;

		// A frame over a quarter of a second is a load or a hitch, not the card: it never moves the scale
		if (sample && ms > 0.0f && ms < 250.0f) {
			behind = behind * 0.9f + (wasBehind ? 0.1f : 0.0f);
			frameMs = frameMs > 0.0f ? frameMs * 0.9f + ms * 0.1f : ms;
		}
		DovakarnUpscaleBehind = behind;
		DovakarnUpscaleFrameMs = frameMs;

		if (!targetKnown) {
			float t = settings.targetFps;
			if (t <= 0.0f)
				t = DisplayTweaksLimit();
			if (t <= 0.0f)
				t = float(a_refreshRate > 0.0 ? a_refreshRate : 60.0);
			targetFps = std::clamp(t, 20.0f, 360.0f);
			targetKnown = true;
			logger::info("[Dovakarn] Dynamic resolution: {} (target {:.0f} FPS, scale {:.2f} to {:.2f})", settings.dynamicResolution ? "on" : "off",
				targetFps, settings.minScale, settings.maxScale);
		}

		if (active && frameMs > 0.0f && Seconds(lastChange, now) >= 0.5) {
			const float targetMs = 1000.0f / targetFps;
			float next = scale;
			bool startedCheck = false;
			if (checking) {
				if (Seconds(checkFrom, now) >= 1.5) {
					checking = false;
					if (frameMs > checkFrameMs * 0.97f) {
						// No faster at the lower scale: the processor holds the frame back, so the picture goes back
						next = checkScale;
						holdUntil.QuadPart = now.QuadPart + LONGLONG(holdSeconds * double(qpf.QuadPart));
						holdSeconds = std::min(holdSeconds * 2.0, 80.0);
					} else {
						holdSeconds = 10.0;
					}
				}
			} else if (behind > 0.6f && frameMs > targetMs * 1.04f && now.QuadPart >= holdUntil.QuadPart) {
				// The card holds the frame back: shrink by the pixels it needs (render time follows the pixel count), at
				// most 0.1 a step, and check 1.5 s later that the step paid
				next = std::max(scale * std::sqrt(targetMs / frameMs), scale - 0.1f);
				lastDown = now;
				checking = true;
				checkFrom = now;
				checkScale = scale;
				checkFrameMs = frameMs;
				startedCheck = true;
			} else if (behind < 0.2f && Seconds(lastDown, now) >= 3.0) {
				// The card waits for the processor: give it pixels back slowly
				next = scale + 0.05f;
			}
			next = std::clamp(std::round(next * 40.0f) / 40.0f, settings.minScale, settings.maxScale);
			if (std::abs(next - scale) >= 0.01f) {
				scale = next;
				lastChange = now;
				changes++;
			} else if (startedCheck) {
				checking = false;  // the step rounded to nothing: nothing to check
			}
		}
		DovakarnUpscaleScale = scale;

		if (settings.log && Seconds(lastLog, now) >= 10.0) {
			lastLog = now;
			logger::info("[Dovakarn] Upscale: scale {:.3f}, frame {:.2f} ms (target {:.2f}), card behind on {:.0f}% of frames, {} changes, dynamic {}",
				scale, frameMs, 1000.0f / targetFps, behind * 100.0f, changes, active ? "in use" : "not in use");
			changes = 0;
		}
	}
}
