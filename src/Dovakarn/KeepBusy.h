#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): work of its own for the graphics card, at the start of each frame, just enough that the card is always the
// slower of the two. Direct3D 11 only, nothing of the game in it (tools/dovakarn-tests/keep-busy.cpp tries it on a real card).
//
// Why: GpuTimeline.h lays the card's time end to end. Where the main thread is slower than the card, the card stands still in the middle of a
// frame until it is handed more work, and that wait falls into whatever part is open just then. At Windhelm's forge "ImageBasedLighting", one
// dispatch that takes 0.01 ms, read 2.04 ms so (23/12/2026), and "far trees in the reflection picture" 0.8 ms. A card that always has a queue
// of work never waits, and then every part reads what it costs. The load is a part of its own and is left out of the sums.
//
// A test aid ([Perf] CardFull=1, only with ShadowStats=1): it makes the game slower on purpose. Never on in a reading of frames a second.

#include <d3d11.h>
#include <d3dcompiler.h>
#include <winrt/base.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace DovakarnShadows::Gpu
{
	// How much load the next frame gets, from how long the main thread stood in Present in the last one
	class LoadSize
	{
	public:
		static constexpr double kWantedMs = 4.0;  // it shall stand there this long: enough that a slower frame does not eat it up
		static constexpr double kMostMs = 60.0;
		static constexpr double kUp = 0.25;      // the answer to a change comes some frames later: slow enough not to swing,
		static constexpr double kDown = 0.05;    // and slower down than up, so that it is the rare frame that comes too short
		static constexpr double kStepMs = 1.0;
		static constexpr uint32_t kDispatch = 65535;  // the most Direct3D takes at once
		static constexpr uint32_t kMostGroups = kDispatch * 8;

		// Of one frame: how long the main thread waited
		void Waited(double a_ms)
		{
			const double missing = kWantedMs - a_ms;
			wantedMs = std::clamp(wantedMs + std::clamp(missing * (missing > 0 ? kUp : kDown), -kStepMs, kStepMs), 0.0, kMostMs);
		}
		// The card says how long a load took
		void Took(uint32_t a_groups, double a_ms)
		{
			if (a_groups < 64 || a_ms < 0.02)
				return;  // too short to learn from
			const double now = a_groups / a_ms;
			groupsPerMs += (std::clamp(now, groupsPerMs * 0.5, groupsPerMs * 2.0) - groupsPerMs) * 0.1;
		}
		uint32_t Groups() const
		{
			return static_cast<uint32_t>(std::min(wantedMs * groupsPerMs, static_cast<double>(kMostGroups)));
		}
		void Reset() { wantedMs = 0; }

	private:
		double wantedMs = 0;
		double groupsPerMs = 2000;  // a guess to begin with
	};

	class KeepBusy
	{
	public:
		LoadSize size;

		// Hands the card this frame's load; how many groups it was, 0 when there is none. What was bound for compute shaders is bound again after it.
		uint32_t Load(ID3D11Device* a_device, ID3D11DeviceContext* a_context)
		{
			const uint32_t groups = size.Groups();
			if (!groups || !Make(a_device))
				return 0;
			winrt::com_ptr<ID3D11ComputeShader> shader;
			winrt::com_ptr<ID3D11UnorderedAccessView> view;
			a_context->CSGetShader(shader.put(), nullptr, nullptr);
			a_context->CSGetUnorderedAccessViews(0, 1, view.put());
			ID3D11UnorderedAccessView* own = out.get();
			a_context->CSSetShader(work.get(), nullptr, 0);
			a_context->CSSetUnorderedAccessViews(0, 1, &own, nullptr);
			for (uint32_t left = groups; left;) {
				const uint32_t now = std::min(left, LoadSize::kDispatch);
				a_context->Dispatch(now, 1, 1);
				left -= now;
			}
			ID3D11UnorderedAccessView* before = view.get();
			a_context->CSSetUnorderedAccessViews(0, 1, &before, nullptr);
			a_context->CSSetShader(shader.get(), nullptr, 0);
			return groups;
		}

	private:
		bool Make(ID3D11Device* a_device)
		{
			if (tried)
				return work && out;
			tried = true;
			static constexpr char kText[] = "RWBuffer<uint> Out : register(u0);\n"
											"[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {\n"
											"	uint x = id.x + 1;\n"
											"	for (uint i = 0; i < 60000; ++i) x = x * 1664525 + 1013904223 + (x >> 13);\n"
											"	Out[id.x & 65535] = x;\n"
											"}\n";
			winrt::com_ptr<ID3DBlob> code, said;
			if (FAILED(D3DCompile(kText, sizeof(kText) - 1, "KeepBusy", nullptr, nullptr, "main", "cs_5_0", 0, 0, code.put(), said.put())))
				return false;
			const D3D11_BUFFER_DESC desc{ 65536 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0 };
			winrt::com_ptr<ID3D11Buffer> buffer;
			if (FAILED(a_device->CreateBuffer(&desc, nullptr, buffer.put())))
				return false;
			D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
			view.Format = DXGI_FORMAT_R32_UINT;
			view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
			view.Buffer.NumElements = 65536;
			if (FAILED(a_device->CreateUnorderedAccessView(buffer.get(), &view, out.put())))
				return false;
			return SUCCEEDED(a_device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, work.put()));
		}

		winrt::com_ptr<ID3D11ComputeShader> work;
		winrt::com_ptr<ID3D11UnorderedAccessView> out;
		bool tried = false;
	};
}
