// Dovakarn (GPL-3.0, 2026-12-23): tries src/Dovakarn/KeepBusy.h with the time stamps of GpuTimeline.h on this PC's graphics card, without the
// game. It plays a game whose main thread is slower than its card (Windhelm's forge): the wait has to show in a tiny pass without the load, and
// to be gone with it. keep-busy.py builds and runs it, and then plants faults that it has to find. Exit code 0: all held.
// With a compiled compute shader (.cso) as its argument the tiny pass is that one, on a cube picture of 256 by 256 (ImageBasedLighting's).

#define NOMINMAX
#include <Windows.h>

#include "Dovakarn/GpuTimeline.h"
#include "Dovakarn/KeepBusy.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

using namespace DovakarnShadows::Gpu;
using winrt::com_ptr;

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const std::string& a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what.c_str());
		}
	}
	double Now()
	{
		static LARGE_INTEGER f{};
		if (!f.QuadPart)
			QueryPerformanceFrequency(&f);
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		return t.QuadPart * 1000.0 / f.QuadPart;
	}
	void Spin(double a_ms)
	{
		for (const double end = Now() + a_ms; Now() < end;)
			YieldProcessor();
	}
	double Median(std::vector<double> a_v)
	{
		std::ranges::sort(a_v);
		return a_v.empty() ? 0 : a_v[a_v.size() / 2];
	}

	com_ptr<ID3D11Device> device;
	com_ptr<ID3D11DeviceContext> context;
	com_ptr<ID3D11ComputeShader> work, tiny;
	com_ptr<ID3D11UnorderedAccessView> out, answerView;
	com_ptr<ID3D11ShaderResourceView> cube;
	com_ptr<ID3D11SamplerState> sampler;

	const char* kSource = R"(
RWBuffer<uint> Out : register(u0);
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
	uint x = id.x + 1;
	for (uint i = 0; i < 4000; ++i) x = x * 1664525 + 1013904223 + (x >> 13);
	Out[id.x] = x;
})";

	bool Setup(const char* a_shader)
	{
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put())))
			return false;
		com_ptr<ID3DBlob> code;
		if (FAILED(D3DCompile(kSource, std::strlen(kSource), nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, code.put(), nullptr)))
			return false;
		device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, work.put());
		tiny = work;
		if (a_shader) {
			std::ifstream file(a_shader, std::ios::binary);
			const std::string bytes((std::istreambuf_iterator<char>(file)), {});
			tiny = nullptr;
			device->CreateComputeShader(bytes.data(), bytes.size(), nullptr, tiny.put());
			D3D11_TEXTURE2D_DESC t{ 256, 256, 1, 6, DXGI_FORMAT_R11G11B10_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, D3D11_RESOURCE_MISC_TEXTURECUBE };
			com_ptr<ID3D11Texture2D> texture, answer;
			device->CreateTexture2D(&t, nullptr, texture.put());
			device->CreateShaderResourceView(texture.get(), nullptr, cube.put());
			t = { 3, 1, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
			device->CreateTexture2D(&t, nullptr, answer.put());
			device->CreateUnorderedAccessView(answer.get(), nullptr, answerView.put());
			D3D11_SAMPLER_DESC s{ D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP };
			s.MaxLOD = D3D11_FLOAT32_MAX;
			device->CreateSamplerState(&s, sampler.put());
			if (!tiny || !cube || !answerView || !sampler)
				return false;
		}
		const D3D11_BUFFER_DESC b{ 65536 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0 };
		com_ptr<ID3D11Buffer> buffer;
		device->CreateBuffer(&b, nullptr, buffer.put());
		D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
		u.Format = DXGI_FORMAT_R32_UINT;
		u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		u.Buffer.NumElements = 65536;
		device->CreateUnorderedAccessView(buffer.get(), &u, out.put());
		return work && out;
	}
	void Work(uint32_t a_groups)
	{
		ID3D11UnorderedAccessView* view = out.get();
		context->CSSetShader(work.get(), nullptr, 0);
		context->CSSetUnorderedAccessViews(0, 1, &view, nullptr);
		context->Dispatch(a_groups, 1, 1);
	}
	void Tiny()
	{
		if (!answerView)
			return Work(8);
		ID3D11UnorderedAccessView* view = answerView.get();
		ID3D11ShaderResourceView* from = cube.get();
		ID3D11SamplerState* how = sampler.get();
		context->CSSetShader(tiny.get(), nullptr, 0);
		context->CSSetSamplers(0, 1, &how);
		context->CSSetShaderResources(0, 1, &from);
		context->CSSetUnorderedAccessViews(0, 1, &view, nullptr);
		context->Dispatch(1, 1, 1);
	}

	struct Seen
	{
		double tiny, big, load, frame, waited;
		uint32_t held;
	};

	// Frames as a game makes them: 9 ms of the main thread, 2 or 3 ms of the card, the picture before the last must be done before the next begins.
	// The main thread takes its time inside the tiny pass, with the work before it already handed over (the driver does that when it likes).
	Seen Play(bool a_full, uint32_t a_frames, double a_mainMs)
	{
		enum : uint32_t
		{
			Load = 1,
			Before,
			TinyPass,
			After
		};
		Timeline line;
		line.Start(device.get(), context.get());
		KeepBusy busy;
		Timeline::Frame frame;
		D3D11_QUERY_DESC q{ D3D11_QUERY_EVENT, 0 };
		com_ptr<ID3D11Query> done[2];
		for (auto& d : done)
			device->CreateQuery(&q, d.put());
		std::vector<double> tinies, bigs, loads, frames, waits;
		uint32_t held = 0;
		double waited = 0;
		for (uint32_t n = 0; n < a_frames; ++n) {
			const bool recording = line.Begin(Load, n, false);
			uint32_t groups = 0;
			if (a_full) {
				busy.size.Waited(waited);
				groups = busy.Load(device.get(), context.get());
			}
			line.Mark(Before);
			Work(40000);
			Spin(a_mainMs * 0.25);
			line.Mark(TinyPass);
			Tiny();
			context->Flush();
			Spin(a_mainMs * 0.5);
			line.Mark(After);
			Work(40000);
			Spin(a_mainMs * 0.25);
			if (recording)
				line.End(groups);
			context->End(done[n & 1].get());
			context->Flush();
			// Present: until the picture before this one is done
			const double from = Now();
			BOOL is = FALSE;
			if (n)
				while (context->GetData(done[(n + 1) & 1].get(), &is, sizeof(is), 0) == S_FALSE)
					YieldProcessor();
			waited = Now() - from;
			while (line.Take(frame)) {
				if (frame.spans.size() != 4)
					continue;
				busy.size.Took(frame.extra, frame.spans[0].ms);
				if (frame.tag < a_frames / 2)
					continue;  // it settles first
				loads.push_back(frame.spans[0].ms);
				bigs.push_back(frame.spans[1].ms);
				tinies.push_back(frame.spans[2].ms);
				frames.push_back(frame.ms);
			}
			if (n >= a_frames / 2) {
				waits.push_back(waited);
				held += waited >= 1.0;
			}
		}
		return { Median(tinies), Median(bigs), Median(loads), Median(frames), Median(waits), held * 100 / (a_frames - a_frames / 2) };
	}

	// What the tiny pass and the big one cost by themselves
	void Alone(double& a_tiny, double& a_big)
	{
		Timeline line;
		line.Start(device.get(), context.get());
		Timeline::Frame frame;
		std::vector<double> tinies, bigs;
		for (uint32_t n = 0; n < 60; ++n) {
			line.Begin(1, n, false);
			Work(4096);  // (the card is awake)
			line.Mark(2);
			Tiny();
			line.Mark(3);
			Work(40000);
			line.End(0);
			context->Flush();
			while (!line.Take(frame))
				Sleep(0);
			if (frame.spans.size() == 3) {
				tinies.push_back(frame.spans[1].ms);
				bigs.push_back(frame.spans[2].ms);
			}
		}
		a_tiny = Median(tinies);
		a_big = Median(bigs);
	}

	void Bound()
	{
		KeepBusy busy;
		busy.size.Waited(0);
		ID3D11UnorderedAccessView* view = out.get();
		context->CSSetShader(work.get(), nullptr, 0);
		context->CSSetUnorderedAccessViews(0, 1, &view, nullptr);
		Check(busy.Load(device.get(), context.get()) > 0, "a load goes out");
		com_ptr<ID3D11ComputeShader> shader;
		com_ptr<ID3D11UnorderedAccessView> after;
		context->CSGetShader(shader.put(), nullptr, nullptr);
		context->CSGetUnorderedAccessViews(0, 1, after.put());
		Check(shader.get() == work.get() && after.get() == view, "what was bound for compute shaders is bound again");
		KeepBusy idle;
		Check(idle.Load(device.get(), context.get()) == 0, "no load before it is known that one is needed");
	}
	void Sizes()
	{
		LoadSize s;
		for (int i = 0; i < 1000; ++i)
			s.Waited(0);
		Check(s.Groups() > 0 && s.Groups() <= LoadSize::kMostMs * 2000, "however long it goes on, no more than the most: " + std::to_string(s.Groups()));
		const uint32_t most = s.Groups();
		for (int i = 0; i < 1000; ++i)
			s.Took(4000, 1.0);  // a card twice as fast as the guess
		Check(s.Groups() > most * 3 / 2, "a faster card gets more: " + std::to_string(s.Groups()));
		for (int i = 0; i < 2000; ++i)
			s.Waited(20);
		Check(s.Groups() == 0, "none where the card is far behind anyway");
	}
}

int main(int a_count, char** a_words)
{
	if (!Setup(a_count > 1 ? a_words[1] : nullptr)) {
		std::printf("no graphics card to try it on, or no such shader\n");
		return 9;
	}
	Sizes();
	Bound();
	double tinyMs = 0, bigMs = 0, tinyAfter = 0, bigAfter = 0;
	Alone(tinyMs, bigMs);
	const Seen as_is = Play(false, 100, 9), full = Play(true, 300, 9), other = Play(true, 300, 16);
	Alone(tinyAfter, bigAfter);  // (the card's pace changes with what other programs ask of it)
	std::printf("by themselves the tiny pass %.4f ms and the big one %.3f ms, and after it all %.4f and %.3f\n", tinyMs, bigMs, tinyAfter, bigAfter);
	const double bigLeast = std::min(bigMs, bigAfter), bigMost = std::max(bigMs, bigAfter);
	const auto Say = [](const char* a_what, const Seen& a_seen) {
		std::printf("%-46s tiny %.4f ms, big %.3f ms, load %.2f ms, the card's frame %.2f ms, the main thread waited %.2f ms (over 1 ms in %u of 100 frames)\n", a_what, a_seen.tiny, a_seen.big, a_seen.load, a_seen.frame, a_seen.waited, a_seen.held);
	};
	Say("main thread 9 ms a frame, no load:", as_is);
	Say("main thread 9 ms a frame, kept busy:", full);
	Say("main thread 16 ms a frame, kept busy:", other);
	Check(as_is.tiny > 3.0 && as_is.held < 10, "without the load the wait lies in the tiny pass: " + std::to_string(as_is.tiny));
	for (const auto& seen : { full, other }) {
		Check(seen.held > 70, "with it the card is the slower one in most frames (other programs may be using it too): " + std::to_string(seen.held));
		Check(seen.tiny < tinyMs + 0.02, "and the tiny pass reads what it costs: " + std::to_string(seen.tiny));
		Check(seen.big > bigLeast * 0.75 && seen.big < bigMost * 1.35, "and so does the big one: " + std::to_string(seen.big));
		Check(seen.waited > 1.5 && seen.waited < 12, "the load is no bigger than it must be: " + std::to_string(seen.waited));
	}
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
