#include "Dovakarn/FsrDx12.h"

#ifndef _WINDOWS
#	define _WINDOWS  // AMD's loader header asks for it
#endif
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <winrt/base.h>

#include "FidelityFX-2.4/api/include/dx12/ffx_api_dx12.h"
#include "FidelityFX-2.4/api/include/ffx_api.h"
#include "FidelityFX-2.4/api/include/ffx_api_loader.h"
#include "FidelityFX-2.4/upscalers/include/ffx_upscale.h"

#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <vector>

namespace DovakarnFsr12
{
	namespace
	{
		constexpr uint32_t kRing = 3;  // pictures the card may still be at while the next is written

		// The game's depth is 24 bits beside a stencil, which no two devices can share: its red goes into 32 bits
		constexpr char kDepth[] = "Texture2D<float> From : register(t0); RWTexture2D<float> To : register(u0);"
		                          "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { To[id.xy] = From[id.xy]; }";

		// A texture that both sides see
		struct Shared
		{
			winrt::com_ptr<ID3D11Texture2D> on11;
			winrt::com_ptr<ID3D12Resource> on12;
			DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
		};

		// What AMD's DLL breaks must not take the game with it. (A function with __try may hold nothing that has to be cleaned up)
		constexpr ffxReturnCode_t kCrashed = 0xC0DE;
		ffxReturnCode_t Ask(PfnFfxDispatch a_dispatch, ffxContext* a_context, const ffxDispatchDescHeader* a_desc)
		{
			__try {
				return a_dispatch(a_context, a_desc);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return kCrashed;
			}
		}
	}

	struct Bridge::Inside
	{
		winrt::com_ptr<ID3D11Device5> device11;
		winrt::com_ptr<ID3D12Device> device12;
		winrt::com_ptr<ID3D12CommandQueue> queue;
		winrt::com_ptr<ID3D12CommandAllocator> allocators[kRing];
		winrt::com_ptr<ID3D12GraphicsCommandList> list;
		winrt::com_ptr<ID3D11Fence> fence11;
		winrt::com_ptr<ID3D12Fence> fence12;
		winrt::com_ptr<ID3D12QueryHeap> clocks;
		winrt::com_ptr<ID3D12Resource> clockValues;
		winrt::com_ptr<ID3D11ComputeShader> copyDepth;
		winrt::com_ptr<ID3D11UnorderedAccessView> depthTo;
		Shared colour, depth, motion, flies, to;
		HANDLE waited = nullptr;
		uint64_t value = 0, busy[kRing]{};
		uint32_t turn = 0, width = 0, height = 0, mostWidth = 0, mostHeight = 0;
		HMODULE upscaler = nullptr, loader = nullptr;
		ffxFunctions ffx{};
		ffxContext context = nullptr;
		bool ready = false, notForThisCard = false;
		double milliseconds = 0;
		uint64_t bytes = 0;
		std::string what, why, offered;

		bool Fail(std::string a_why)
		{
			why = std::move(a_why);
			ready = false;
			return false;
		}

		bool Failed(HRESULT a_result, const char* a_what)
		{
			if (SUCCEEDED(a_result))
				return false;
			Fail(std::format("{}: {:08X}", a_what, uint32_t(a_result)));
			return true;
		}

		bool Share(Shared& a_texture, DXGI_FORMAT a_format)
		{
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = width, desc.Height = height, desc.MipLevels = desc.ArraySize = 1, desc.SampleDesc.Count = 1;
			desc.Format = a_texture.format = a_format;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
			a_texture.on11 = nullptr, a_texture.on12 = nullptr;
			if (Failed(device11->CreateTexture2D(&desc, nullptr, a_texture.on11.put()), "a shared texture"))
				return false;
			HANDLE handle = nullptr;
			winrt::com_ptr<IDXGIResource1> resource;
			if (Failed(a_texture.on11->QueryInterface(IID_PPV_ARGS(resource.put())), "its handle") || Failed(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &handle), "its handle"))
				return false;
			const HRESULT opened = device12->OpenSharedHandle(handle, IID_PPV_ARGS(a_texture.on12.put()));
			CloseHandle(handle);
			return !Failed(opened, "opening it in DirectX 12");
		}

		// The card the game draws on, before anything is made or loaded for it
		bool MadeBy(ID3D11Device* a_device, uint32_t a_maker)
		{
			winrt::com_ptr<IDXGIDevice> dxgi;
			winrt::com_ptr<IDXGIAdapter> card;
			DXGI_ADAPTER_DESC desc{};
			if (Failed(a_device->QueryInterface(IID_PPV_ARGS(dxgi.put())), "DXGI") || Failed(dxgi->GetAdapter(card.put()), "the card") || Failed(card->GetDesc(&desc), "the card's name"))
				return false;
			if (desc.VendorId == a_maker)
				return true;
			notForThisCard = true;
			return Fail("the card is no Radeon");
		}

		bool Device(ID3D11Device* a_device)
		{
			if (Failed(a_device->QueryInterface(IID_PPV_ARGS(device11.put())), "DirectX 11.4"))
				return false;
			winrt::com_ptr<IDXGIDevice> dxgi;
			winrt::com_ptr<IDXGIAdapter> card;
			if (Failed(device11->QueryInterface(IID_PPV_ARGS(dxgi.put())), "DXGI") || Failed(dxgi->GetAdapter(card.put()), "the card") ||
				Failed(D3D12CreateDevice(card.get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(device12.put())), "DirectX 12"))
				return false;
			const D3D12_COMMAND_QUEUE_DESC desc{ D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_QUEUE_PRIORITY_NORMAL, D3D12_COMMAND_QUEUE_FLAG_NONE, 0 };
			if (Failed(device12->CreateCommandQueue(&desc, IID_PPV_ARGS(queue.put())), "its queue"))
				return false;
			for (auto& allocator : allocators)
				if (Failed(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.put())), "its lists' memory"))
					return false;
			if (Failed(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].get(), nullptr, IID_PPV_ARGS(list.put())), "its list"))
				return false;
			list->Close();

			HANDLE handle = nullptr;
			if (Failed(device12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(fence12.put())), "the fence") ||
				Failed(device12->CreateSharedHandle(fence12.get(), nullptr, GENERIC_ALL, nullptr, &handle), "the fence's handle"))
				return false;
			const HRESULT opened = device11->OpenSharedFence(handle, IID_PPV_ARGS(fence11.put()));
			CloseHandle(handle);
			if (Failed(opened, "the fence in DirectX 11"))
				return false;
			waited = CreateEventW(nullptr, FALSE, FALSE, nullptr);

			// Only to know what it costs: nothing hangs on it
			const D3D12_QUERY_HEAP_DESC heap{ D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kRing * 2, 0 };
			device12->CreateQueryHeap(&heap, IID_PPV_ARGS(clocks.put()));
			D3D12_HEAP_PROPERTIES where{};
			where.Type = D3D12_HEAP_TYPE_READBACK;
			D3D12_RESOURCE_DESC buffer{};
			buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, buffer.Width = kRing * 16, buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
			buffer.SampleDesc.Count = 1, buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			device12->CreateCommittedResource(&where, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(clockValues.put()));

			winrt::com_ptr<ID3DBlob> code, words;
			return !Failed(D3DCompile(kDepth, sizeof(kDepth) - 1, "FsrDx12 depth", nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), words.put()), "the depth's shader") &&
			       !Failed(device11->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, copyDepth.put()), "the depth's shader");
		}

		bool Upscaler(const wchar_t* a_folder, bool a_aboveWhite)
		{
			// By their full path, the DLL that draws first: AMD's loader takes the one it finds in the process
			wchar_t whole[1024]{};
			if (const DWORD length = GetFullPathNameW(a_folder, DWORD(std::size(whole)), whole, nullptr); !length || length >= std::size(whole))
				return Fail("AMD's folder has no path");
			const std::wstring folder = std::wstring(whole) + L"\\";
			upscaler = LoadLibraryExW((folder + L"amd_fidelityfx_upscaler_dx12.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
			loader = LoadLibraryExW((folder + L"amd_fidelityfx_loader_dx12.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
			if (!upscaler || !loader)
				return Fail(std::format("AMD's {} did not load ({})", upscaler ? "loader" : "upscaler", GetLastError()));
			ffxLoadFunctions(&ffx, loader);
			if (!ffx.CreateContext || !ffx.DestroyContext || !ffx.Query || !ffx.Dispatch)
				return Fail("AMD's loader is not the one it should be");

			uint64_t count = 0;
			ffxQueryDescGetVersions versions{};
			versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
			versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
			versions.device = device12.get();
			versions.outputCount = &count;
			if (ffx.Query(nullptr, &versions.header) == FFX_API_RETURN_OK && count) {
				std::vector<const char*> names(count);
				std::vector<uint64_t> ids(count);
				versions.versionNames = names.data(), versions.versionIds = ids.data();
				if (ffx.Query(nullptr, &versions.header) == FFX_API_RETURN_OK)
					for (uint64_t i = 0; i < count; ++i)
						offered += std::format("{}{}", i ? ", " : "", names[i] ? names[i] : "?");
			}

			ffxCreateContextDescUpscaleVersion builtFor{};
			builtFor.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
			builtFor.version = FFX_UPSCALER_VERSION;
			ffxCreateBackendDX12Desc backend{};
			backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
			backend.header.pNext = &builtFor.header;
			backend.device = device12.get();
			ffxCreateContextDescUpscale desc{};
			desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
			desc.header.pNext = &backend.header;
			desc.flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | (a_aboveWhite ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE : 0);
			desc.maxRenderSize = { mostWidth, mostHeight };
			desc.maxUpscaleSize = { width, height };
			if (const auto made = ffx.CreateContext(&context, &desc.header, nullptr); made != FFX_API_RETURN_OK) {
				context = nullptr;
				return Fail(std::format("AMD's upscaler could not be made ({})", made));
			}
			ffxQueryGetProviderVersion provider{};
			provider.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
			if (ffx.Query(&context, &provider.header) == FFX_API_RETURN_OK && provider.versionName)
				what = provider.versionName;
			FfxApiEffectMemoryUsage used{};
			ffxQueryDescUpscaleGetGPUMemoryUsage memory{};
			memory.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE;
			memory.gpuMemoryUsageUpscaler = &used;
			if (ffx.Query(&context, &memory.header) == FFX_API_RETURN_OK)
				bytes = used.totalUsageInBytes;
			return true;
		}

		// Everything given to DirectX 12 is done; false when it did not end in two seconds (a card that hangs)
		bool Finish()
		{
			if (!fence12 || !queue || fence12->GetCompletedValue() >= value)
				return true;
			if (FAILED(fence12->SetEventOnCompletion(value, waited)))
				return false;
			return WaitForSingleObject(waited, 2000) == WAIT_OBJECT_0;
		}
	};

	Bridge::Bridge() :
		inside(std::make_unique<Inside>()) {}
	Bridge::~Bridge() { (void)inside.release(); }

	bool Bridge::Ready() const { return inside->ready; }
	const std::string& Bridge::What() const { return inside->what; }
	const std::string& Bridge::Why() const { return inside->why; }
	const std::string& Bridge::Offered() const { return inside->offered; }
	bool Bridge::NotForThisCard() const { return inside->notForThisCard; }
	double Bridge::Milliseconds() const { return inside->milliseconds; }
	uint64_t Bridge::Bytes() const { return inside->bytes; }

	bool Bridge::Make(ID3D11Device* a_device, const wchar_t* a_folder, uint32_t a_width, uint32_t a_height, uint32_t a_mostWidth, uint32_t a_mostHeight, bool a_aboveWhite, uint32_t a_maker)
	{
		Release();
		auto& in = *inside;
		in.width = a_width, in.height = a_height, in.mostWidth = a_mostWidth, in.mostHeight = a_mostHeight;
		in.ready = (a_maker == kAnyCard || in.MadeBy(a_device, a_maker)) && in.Device(a_device) && in.Share(in.depth, DXGI_FORMAT_R32_FLOAT) &&
		           !in.Failed(in.device11->CreateUnorderedAccessView(in.depth.on11.get(), nullptr, in.depthTo.put()), "the depth's view") && in.Upscaler(a_folder, a_aboveWhite);
		if (in.ready && a_maker != kAnyCard && std::atoi(in.what.c_str()) < 4) {
			in.notForThisCard = true;
			in.Fail(std::format("this Radeon has no FSR 4, only FSR {}", in.what.empty() ? "of an unknown age" : in.what));
		}
		if (!in.ready) {
			const std::string why = in.why;
			const bool card = in.notForThisCard;
			Release();
			inside->why = why, inside->notForThisCard = card;
		}
		return inside->ready;
	}

	bool Bridge::Draw(ID3D11DeviceContext* a_context, const Picture& a_picture)
	{
		auto& in = *inside;
		if (!in.ready || !a_picture.colour || !a_picture.depth || !a_picture.motion || !a_picture.to || !a_picture.width || !a_picture.height || a_picture.width > in.mostWidth || a_picture.height > in.mostHeight)
			return false;
		winrt::com_ptr<ID3D11DeviceContext4> context;
		if (in.Failed(a_context->QueryInterface(IID_PPV_ARGS(context.put())), "the context of DirectX 11.4"))
			return false;

		// The others have the format of what comes, made when it first does
		const auto fits = [&](Shared& a_shared, ID3D11Texture2D* a_from) {
			D3D11_TEXTURE2D_DESC desc{};
			a_from->GetDesc(&desc);
			return a_shared.format == desc.Format || in.Share(a_shared, desc.Format);
		};
		if (!fits(in.colour, a_picture.colour) || !fits(in.motion, a_picture.motion) || !fits(in.to, a_picture.to) || (a_picture.flies && !fits(in.flies, a_picture.flies)))
			return false;

		const uint32_t turn = in.turn = (in.turn + 1) % kRing;
		if (in.fence12->GetCompletedValue() < in.busy[turn])  // three pictures behind: only then does the processor wait
			if (FAILED(in.fence12->SetEventOnCompletion(in.busy[turn], in.waited)) || WaitForSingleObject(in.waited, 2000) != WAIT_OBJECT_0)
				return in.Fail("the card did not finish within two seconds");
		if (in.busy[turn] && in.clockValues) {
			uint64_t* clocks = nullptr;
			uint64_t frequency = 0;
			const D3D12_RANGE range{ turn * 16, turn * 16 + 16 }, none{};
			if (SUCCEEDED(in.queue->GetTimestampFrequency(&frequency)) && frequency && SUCCEEDED(in.clockValues->Map(0, &range, reinterpret_cast<void**>(&clocks)))) {
				in.milliseconds = double(clocks[turn * 2 + 1] - clocks[turn * 2]) * 1000 / double(frequency);
				in.clockValues->Unmap(0, &none);
			}
		}

		// There
		const D3D11_BOX box{ 0, 0, 0, a_picture.width, a_picture.height, 1 };
		context->CopySubresourceRegion(in.colour.on11.get(), 0, 0, 0, 0, a_picture.colour, 0, &box);
		context->CopySubresourceRegion(in.motion.on11.get(), 0, 0, 0, 0, a_picture.motion, 0, &box);
		if (a_picture.flies)
			context->CopySubresourceRegion(in.flies.on11.get(), 0, 0, 0, 0, a_picture.flies, 0, &box);
		ID3D11UnorderedAccessView* to = in.depthTo.get();
		context->CSSetUnorderedAccessViews(0, 1, &to, nullptr);
		context->CSSetShaderResources(0, 1, &a_picture.depth);
		context->CSSetShader(in.copyDepth.get(), nullptr, 0);
		context->Dispatch((a_picture.width + 7) / 8, (a_picture.height + 7) / 8, 1);
		ID3D11ShaderResourceView* noView = nullptr;
		to = nullptr;
		context->CSSetUnorderedAccessViews(0, 1, &to, nullptr);
		context->CSSetShaderResources(0, 1, &noView);
		context->CSSetShader(nullptr, nullptr, 0);

		// AMD's part
		if (in.Failed(in.allocators[turn]->Reset(), "the list's memory") || in.Failed(in.list->Reset(in.allocators[turn].get(), nullptr), "the list"))
			return false;
		const auto turnTo = [&](bool a_there) {
			D3D12_RESOURCE_BARRIER barriers[5]{};
			UINT count = 0;
			const auto one = [&](const Shared& a_shared, D3D12_RESOURCE_STATES a_state) {
				auto& b = barriers[count++];
				b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				b.Transition = { a_shared.on12.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a_there ? D3D12_RESOURCE_STATE_COMMON : a_state, a_there ? a_state : D3D12_RESOURCE_STATE_COMMON };
			};
			one(in.colour, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE), one(in.depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE), one(in.motion, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
			if (a_picture.flies)
				one(in.flies, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
			one(in.to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			in.list->ResourceBarrier(count, barriers);
		};
		turnTo(true);
		if (in.clocks)
			in.list->EndQuery(in.clocks.get(), D3D12_QUERY_TYPE_TIMESTAMP, turn * 2);
		ffxDispatchDescUpscale desc{};
		desc.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
		desc.commandList = in.list.get();
		desc.color = ffxApiGetResourceDX12(in.colour.on12.get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);
		desc.depth = ffxApiGetResourceDX12(in.depth.on12.get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);
		desc.motionVectors = ffxApiGetResourceDX12(in.motion.on12.get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);
		if (a_picture.flies)
			desc.reactive = ffxApiGetResourceDX12(in.flies.on12.get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);
		desc.output = ffxApiGetResourceDX12(in.to.on12.get(), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
		desc.jitterOffset = { a_picture.shiftX, a_picture.shiftY };
		desc.motionVectorScale = { float(a_picture.width), float(a_picture.height) };
		desc.renderSize = { a_picture.width, a_picture.height };
		desc.upscaleSize = { in.width, in.height };
		desc.enableSharpening = a_picture.sharpen;
		desc.sharpness = a_picture.sharpness;
		desc.frameTimeDelta = a_picture.milliseconds;
		desc.preExposure = 1;
		desc.reset = a_picture.forget;
		desc.cameraNear = a_picture.nearest;
		desc.cameraFar = a_picture.farthest;
		desc.cameraFovAngleVertical = a_picture.tall;
		desc.viewSpaceToMetersFactor = 0.01428222656f;
		const auto drawn = Ask(in.ffx.Dispatch, &in.context, &desc.header);
		if (drawn == kCrashed) {
			in.context = nullptr;  // never touched again, not even to give it back
			return in.Fail("AMD's upscaler crashed");
		}
		if (in.clocks && in.clockValues) {
			in.list->EndQuery(in.clocks.get(), D3D12_QUERY_TYPE_TIMESTAMP, turn * 2 + 1);
			in.list->ResolveQueryData(in.clocks.get(), D3D12_QUERY_TYPE_TIMESTAMP, turn * 2, 2, in.clockValues.get(), turn * 16);
		}
		turnTo(false);
		if (in.Failed(in.list->Close(), "closing the list"))
			return false;
		if (drawn != FFX_API_RETURN_OK)
			return in.Fail(std::format("AMD's upscaler did not take the picture ({})", drawn));

		// DirectX 12 starts when ours is there, and DirectX 11 goes on when it is done
		if (in.Failed(context->Signal(in.fence11.get(), ++in.value), "the fence, there"))
			return false;
		context->Flush();
		if (in.Failed(in.queue->Wait(in.fence12.get(), in.value), "the fence, there"))
			return false;
		ID3D12CommandList* lists[]{ in.list.get() };
		in.queue->ExecuteCommandLists(1, lists);
		if (in.Failed(in.queue->Signal(in.fence12.get(), ++in.value), "the fence, back"))
			return false;
		in.busy[turn] = in.value;
		if (in.Failed(context->Wait(in.fence11.get(), in.value), "the fence, back"))
			return false;

		// And back
		context->CopySubresourceRegion(a_picture.to, 0, 0, 0, 0, in.to.on11.get(), 0, nullptr);
		return true;
	}

	void Bridge::Release()
	{
		auto& in = *inside;
		const bool idle = in.Finish();
		if (in.context && in.ffx.DestroyContext && idle)
			in.ffx.DestroyContext(&in.context, nullptr);
		if (in.waited)
			CloseHandle(in.waited);
		// AMD's DLLs stay in the process: their threads may still be about
		inside = std::make_unique<Inside>();
	}
}
