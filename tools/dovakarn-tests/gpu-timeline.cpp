// Dovakarn (GPL-3.0, 2026-12-23): tries the time stamps of src/Dovakarn/GpuTimeline.h on this PC's graphics card, without the game.
// gpu-timeline.py builds and runs it, and then plants faults that it has to find. Exit code 0: all held.

#include <Windows.h>

#include "Dovakarn/GpuTimeline.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <d3dcompiler.h>
#include <string>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

using DovakarnShadows::Gpu::Timeline;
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

	com_ptr<ID3D11Device> device;
	com_ptr<ID3D11DeviceContext> context;
	com_ptr<ID3D11ComputeShader> work;
	com_ptr<ID3D11VertexShader> vs;
	com_ptr<ID3D11PixelShader> ps;
	com_ptr<ID3D11UnorderedAccessView> out;
	com_ptr<ID3D11RenderTargetView> target;

	const char* kSource = R"(
RWBuffer<uint> Out : register(u0);
[numthreads(64, 1, 1)] void Work(uint3 id : SV_DispatchThreadID)
{
	uint x = id.x + 1;
	for (uint i = 0; i < 4000; ++i) x = x * 1664525 + 1013904223 + (x >> 13);
	Out[id.x] = x;
}
float4 Vertex(uint i : SV_VertexID) : SV_Position { return float4((i % 3 == 1) ? 3 : -1, (i % 3 == 2) ? -3 : 1, 0.5, 1); }
float4 Pixel() : SV_Target { return 1; })";

	com_ptr<ID3DBlob> Compile(const char* a_entry, const char* a_model)
	{
		com_ptr<ID3DBlob> code, said;
		if (FAILED(D3DCompile(kSource, std::strlen(kSource), nullptr, nullptr, nullptr, a_entry, a_model, 0, 0, code.put(), said.put())))
			std::printf("%s\n", said ? static_cast<const char*>(said->GetBufferPointer()) : "no shader");
		return code;
	}

	bool Setup()
	{
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put())))
			return false;
		auto c = Compile("Work", "cs_5_0"), v = Compile("Vertex", "vs_5_0"), p = Compile("Pixel", "ps_5_0");
		if (!c || !v || !p)
			return false;
		device->CreateComputeShader(c->GetBufferPointer(), c->GetBufferSize(), nullptr, work.put());
		device->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, vs.put());
		device->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, ps.put());
		D3D11_BUFFER_DESC b{ 65536 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0 };
		com_ptr<ID3D11Buffer> buffer;
		device->CreateBuffer(&b, nullptr, buffer.put());
		D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
		u.Format = DXGI_FORMAT_R32_UINT;
		u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		u.Buffer.NumElements = 65536;
		device->CreateUnorderedAccessView(buffer.get(), &u, out.put());
		D3D11_TEXTURE2D_DESC t{ 64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
		com_ptr<ID3D11Texture2D> texture;
		device->CreateTexture2D(&t, nullptr, texture.put());
		device->CreateRenderTargetView(texture.get(), nullptr, target.put());
		return work && vs && ps && out && target;
	}

	void Work(uint32_t a_times)
	{
		ID3D11UnorderedAccessView* view = out.get();
		context->CSSetShader(work.get(), nullptr, 0);
		context->CSSetUnorderedAccessViews(0, 1, &view, nullptr);
		for (uint32_t i = 0; i < a_times; ++i)
			context->Dispatch(1024, 1, 1);
	}
	void Triangles(uint32_t a_count)
	{
		ID3D11RenderTargetView* view = target.get();
		context->OMSetRenderTargets(1, &view, nullptr);
		const D3D11_VIEWPORT port{ 0, 0, 64, 64, 0, 1 };
		context->RSSetViewports(1, &port);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vs.get(), nullptr, 0);
		context->PSSetShader(ps.get(), nullptr, 0);
		context->Draw(a_count * 3, 0);
	}
	// Only a test may wait
	bool Wait(Timeline& a_line, Timeline::Frame& a_frame)
	{
		context->Flush();
		for (int i = 0; i < 4000; ++i) {
			if (a_line.Take(a_frame))
				return true;
			Sleep(1);
		}
		return false;
	}
	double Median(std::vector<double> a_v)
	{
		std::ranges::sort(a_v);
		return a_v.empty() ? 0 : a_v[a_v.size() / 2];
	}

	void Order()
	{
		Timeline line;
		line.Start(device.get(), context.get());
		Timeline::Frame frame;
		std::vector<double> one, three, again, whole, outer, sums;
		D3D11_QUERY_DESC q{ D3D11_QUERY_TIMESTAMP, 0 }, d{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
		com_ptr<ID3D11Query> from, to, clock;
		device->CreateQuery(&q, from.put());
		device->CreateQuery(&q, to.put());
		device->CreateQuery(&d, clock.put());
		bool shape = true, tags = true;
		for (uint32_t n = 0; n < 40; ++n) {
			context->Begin(clock.get());
			context->End(from.get());
			Check(line.Begin(7, 1000 + n, false), "a frame begins");
			Work(4);
			line.Mark(9);
			Work(6);
			line.Mark(9);  // still the same part
			Work(6);
			line.Mark(8);
			line.Mark(7);
			Work(4);
			line.End(n % 5);
			context->End(to.get());
			context->End(clock.get());
			if (!Wait(line, frame)) {
				Check(false, "a frame comes back");
				return;
			}
			tags &= frame.tag == 1000 + n && frame.extra == n % 5;
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT c{};
			uint64_t a = 0, b = 0;
			while (context->GetData(clock.get(), &c, sizeof(c), 0) != S_OK || context->GetData(from.get(), &a, 8, 0) != S_OK || context->GetData(to.get(), &b, 8, 0) != S_OK)
				Sleep(0);
			if (c.Disjoint || frame.spans.empty())
				continue;
			shape &= frame.spans.size() == 4 && frame.spans[0].part == 7 && frame.spans[1].part == 9 && frame.spans[2].part == 8 && frame.spans[3].part == 7 && frame.marks == 5;
			if (!shape)
				break;
			one.push_back(frame.spans[0].ms);
			three.push_back(frame.spans[1].ms);
			again.push_back(frame.spans[3].ms);
			whole.push_back(frame.ms);
			double sum = 0;
			for (const auto& s : frame.spans)
				sum += s.ms;
			sums.push_back(sum / frame.ms);
			outer.push_back((b - a) * 1000.0 / c.Frequency);
		}
		Check(tags, "tag and extra come back with their frame");
		Check(shape, "four spans in order, the same part twice in a row is one");
		Check(one.size() >= 20, "the card's clock was steady in " + std::to_string(one.size()) + " of 40 frames");
		const double x = Median(one), y = Median(three), z = Median(again), w = Median(whole), o = Median(outer);
		std::printf("4 loads %.3f ms, 12 loads %.3f ms, 4 loads %.3f ms, whole %.3f ms, by a clock of the test's own %.3f ms\n", x, y, z, w, o);
		Check(x > 0.02 && y / x > 2.4 && y / x < 3.6, "three times the work, three times the time: " + std::to_string(y / x));
		Check(z / x > 0.7 && z / x < 1.4, "the same work, the same time: " + std::to_string(z / x));
		Check(std::abs(Median(sums) - 1) < 1e-6, "the parts add up to the frame");
		Check(std::abs(w / o - 1) < 0.05, "and the frame is as long as another clock says: " + std::to_string(w / o));
	}

	void Counts()
	{
		Timeline line;
		line.Start(device.get(), context.get());
		Timeline::Frame frame;
		for (const bool count : { true, false, true }) {
			line.Begin(1, 5, count);
			Triangles(3);
			line.Mark(2);
			Work(1);
			line.Mark(3);
			Triangles(50);
			line.Mark(4);
			line.End(0);
			if (!Wait(line, frame) || frame.spans.size() != 4) {
				Check(false, "a counted frame comes back whole");
				return;
			}
			const auto& s = frame.spans;
			const std::string on = count ? " (counting)" : " (not counting)";
			Check(s[0].triangles == (count ? 3u : 0u) && s[2].triangles == (count ? 50u : 0u), "triangles" + on + ": " + std::to_string(s[0].triangles) + ", " + std::to_string(s[2].triangles));
			Check(s[0].dots == (count ? 3u * 4096 : 0u) && s[2].dots == (count ? 50u * 4096 : 0u), "dots" + on + ": " + std::to_string(s[0].dots) + ", " + std::to_string(s[2].dots));
			Check(!s[1].triangles && !s[1].dots && !s[3].triangles && !s[3].dots, "none where nothing is drawn" + on);
		}
	}

	void Room()
	{
		Timeline line;
		line.Start(device.get(), context.get());
		Timeline::Frame frame;
		line.Begin(1, 1, false);
		Work(4);
		for (uint32_t i = 0; i < Timeline::kMostMarks + 100; ++i)
			line.Mark(2 + (i & 1));
		Work(4);
		line.End(0);
		Check(Wait(line, frame), "a frame with too many marks comes back");
		// 3,100 changes between part 2 and part 3, room for 2,999 after the first mark. The last with room was part 2; of the 101 after it
		// 51 say part 3 (time that goes to the wrong part) and 50 say part 2, which is what the timeline believes anyway.
		Check(frame.left == 51, "it says how many found no room: " + std::to_string(frame.left));
		if (frame.spans.size() == Timeline::kMostMarks)
			Check(frame.spans.back().ms > 0.5 * frame.spans.front().ms, "what came after stays with the last part");
		else
			Check(false, "it has all the marks there is room for: " + std::to_string(frame.spans.size()));
		line.Begin(5, 2, false);
		Work(1);
		line.End(0);
		Check(Wait(line, frame) && frame.spans.size() == 1 && frame.left == 0 && frame.tag == 2, "and the next frame is a clean one");
	}

	// The card far behind: nobody waits, frames are left out, and none is mixed up with another
	void Behind()
	{
		Timeline line;
		line.Start(device.get(), context.get());
		Timeline::Frame frame;
		uint32_t begun = 0, refused = 0;
		LARGE_INTEGER f, a, b;
		QueryPerformanceFrequency(&f);
		QueryPerformanceCounter(&a);
		for (uint32_t n = 0; n < 12; ++n) {
			if (line.Begin(1, n, false)) {
				++begun;
				Work(60);
				line.Mark(100 + n);
				Work(1);
				line.End(n);
			} else {
				++refused;
			}
		}
		QueryPerformanceCounter(&b);
		Check(begun == Timeline::kSlots && refused == 12 - Timeline::kSlots, "eight frames under way, the rest left out: " + std::to_string(begun));
		uint32_t back = 0;
		bool right = true;
		while (back < begun && Wait(line, frame)) {
			right &= frame.tag == back && frame.extra == back && (frame.spans.empty() || (frame.spans.size() == 2 && frame.spans[1].part == 100 + back));
			++back;
		}
		Check(back == begun && right, "they come back in order, each its own");
		std::printf("12 heavy frames handed over in %.2f ms\n", (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart);
		Check(!line.Take(frame), "and then there is none");
		Check(line.Begin(1, 77, false), "and it goes on");
		line.End(0);
		Check(Wait(line, frame) && frame.tag == 77, "with new frames");
	}

	void Nothing()
	{
		Timeline line;
		Timeline::Frame frame;
		line.Mark(3);
		line.End(0);
		Check(!line.Begin(1, 1, false) && !line.Take(frame) && !line.Recording(), "without a card nothing happens");
		line.Start(device.get(), context.get());
		line.Mark(3);
		line.End(0);
		Check(!line.Take(frame), "marks outside a frame count for nothing");
		Check(line.Begin(1, 1, false) && !line.Begin(1, 2, false) && line.Recording(), "one frame at a time");
		line.End(0);
	}
}

int main()
{
	if (!Setup()) {
		std::printf("no graphics card to try it on\n");
		return 9;
	}
	Order();
	Counts();
	Room();
	Behind();
	Nothing();
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
