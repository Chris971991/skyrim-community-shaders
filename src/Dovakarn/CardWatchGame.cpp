#include "Dovakarn/CardWatchGame.h"

// Dovakarn (GPL-3.0, 2026-12-23): see CardWatchGame.h.

#include "Dovakarn/CardWatch.h"
#include "DovakarnShadows.h"
#include "DovakarnUpscale.h"
#include "Features/Upscaling.h"
#include "Globals.h"
#include "State.h"

namespace DovakarnCard
{
	namespace
	{
		// BSGraphics::Renderer::MapDynamicTriShapeDynamicData: takes the next of three buffers for things that change every frame
		// (particles, cloth), and waits until the card has finished with it: GetData, Sleep(1), again, for ever, whatever GetData
		// answers. The hook sits on that Sleep
		constexpr uint64_t kWaitId = 77271;
		constexpr std::ptrdiff_t kSleepAt = 0xBB;
		// The frames shown so far. SkyrimPlatform's freeze watch goes by it (skyrp FreezeWatch.cpp)
		constexpr uint64_t kFramesShownId = 411489;

		// Written once a frame by the thread that draws, read once by whoever sees the card go
		struct Seen
		{
			std::atomic<uint32_t> world{ 0 }, cell{ 0 };
			std::atomic<float> x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
			std::atomic<int> method{ 0 };
			std::atomic<uint32_t> quality{ 0 };
			std::atomic<float> scale{ 1.0f };
			std::atomic<bool> waiting{ true }, loading{ true };
		} seen;

		volatile LONG* framesShown = nullptr;

		struct EngineSleep
		{
			static void WINAPI thunk(DWORD a_ms) { EngineWaits(a_ms); }
			static inline REL::Relocation<decltype(thunk)> func;
		};

		std::string Scene()
		{
			static constexpr const char* kNames[] = { "no smoothing", "TAA", "FSR", "DLSS" };
			const float2 size{ float(globals::game::graphicsState->screenWidth), float(globals::game::graphicsState->screenHeight) };
			const float scale = seen.scale;
			return std::format("{} (quality mode {}), {:.0f}x{:.0f} to {:.0f}x{:.0f}{}{}, world {:08X} cell {:08X} at {:.0f} {:.0f} {:.0f}",
				kNames[std::clamp(seen.method.load(), 0, 3)], seen.quality.load(), size.x * scale, size.y * scale, size.x, size.y,
				seen.loading ? ", in a loading screen or the main menu" : "", seen.waiting ? ", not settled since the arrival" : "",
				seen.world.load(), seen.cell.load(), seen.x.load(), seen.y.load(), seen.z.load());
		}

		void HookEngineWait()
		{
			if (!REL::Module::IsAE()) {
				logger::warn("[Dovakarn card watch] the engine's wait for the card is not known in this version of the game");
				return;
			}
			const auto at = REL::ID(kWaitId).address() + kSleepAt;
			// mov ecx, 1 / call [Sleep]
			static constexpr uint8_t kBefore[] = { 0xB9, 0x01, 0x00, 0x00, 0x00, 0xFF, 0x15 };
			if (std::memcmp(reinterpret_cast<const void*>(at - 5), kBefore, sizeof(kBefore)) != 0) {
				logger::warn("[Dovakarn card watch] the engine's wait for the card is not where it was: left alone");
				return;
			}
			stl::write_thunk_call<EngineSleep, 6>(at);
		}
	}

	void NoteScene()
	{
		const auto& upscaling = globals::features::upscaling;
		seen.method = static_cast<int>(upscaling.GetUpscaleMethod());
		seen.quality = upscaling.settings.qualityMode;
		seen.scale = upscaling.resolutionScale.x;
		seen.waiting = DovakarnUpscale::Waiting();
		seen.loading = globals::state->IsMainOrLoadingMenuOpen();
		if (seen.loading)
			return;
		if (const auto* player = RE::PlayerCharacter::GetSingleton()) {
			const auto* cell = player->GetParentCell();
			const auto* world = player->GetWorldspace();
			const auto place = player->GetPosition();
			seen.cell = cell ? cell->GetFormID() : 0;
			seen.world = world ? world->GetFormID() : 0;
			seen.x = place.x;
			seen.y = place.y;
			seen.z = place.z;
		}
	}

	void WatchGame()
	{
		static bool once = false;
		if (std::exchange(once, true))
			return;

		Host host;
		host.log = [](const char* a_line, bool a_bad) {
			if (a_bad)
				logger::error("[Dovakarn card watch] {}", a_line);
			else
				logger::info("[Dovakarn card watch] {}", a_line);
			spdlog::default_logger()->flush();
		};
		host.scene = Scene;
		host.alive = [] {
			if (framesShown)
				InterlockedIncrement(framesShown);
		};
		if (const auto folder = logger::log_directory())
			host.reportFolder = folder->wstring();
		wchar_t exe[MAX_PATH * 2]{};
		if (const DWORD size = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe))); size && size < std::size(exe))
			host.gameFolder = std::filesystem::path(exe).parent_path().wstring();
		// The player's own file, else the server's (so it can be switched for everybody), else on
		const auto on = [](const char* a_key) {
			return GetPrivateProfileIntA("Card", a_key, int(GetPrivateProfileIntA("Card", a_key, 1, DovakarnShadows::kServerIniPath)), DovakarnShadows::kIniPath) != 0;
		};
		host.showMessage = on("Message");
		host.marks = on("Marks");

		if (REL::Module::IsAE())
			framesShown = reinterpret_cast<volatile LONG*>(REL::ID(kFramesShownId).address());
		HookEngineWait();
		Start(globals::d3d::device, globals::d3d::context, std::move(host));
	}
}
