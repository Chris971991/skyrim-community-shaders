// Dovakarn (GPL-3.0, 2026-12-23): stands in for AMD's two DLLs in fsr12.cpp, so that the way there and back can be tried on any PC, also on Windows'
// software card and without a file of AMD's. It "upscales" by copying the picture as it is, and keeps what else it was given to be looked at.
#define NOMINMAX
#define _WINDOWS
#include <windows.h>
#include "FidelityFX-2.4/api/include/dx12/ffx_api_dx12.h"
#include "FidelityFX-2.4/upscalers/include/ffx_upscale.h"
#include <cstring>

#pragma comment(lib, "d3d12.lib")

namespace
{
	struct Kept
	{
		ID3D12Resource* buffer = nullptr;
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT print{};
		UINT64 bytes = 0;
	};
	ID3D12Device* device = nullptr;
	Kept kept[3];  // depth, motion, flies
	ffxDispatchDescUpscale last{};
	int fail = 0, alive = 0, made = 0;
	uint32_t builtFor = 0, flags = 0;

	void Turn(ID3D12GraphicsCommandList* a_list, ID3D12Resource* a_what, D3D12_RESOURCE_STATES a_from, D3D12_RESOURCE_STATES a_to)
	{
		D3D12_RESOURCE_BARRIER b{};
		b.Transition = { a_what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a_from, a_to };
		a_list->ResourceBarrier(1, &b);
	}

	D3D12_TEXTURE_COPY_LOCATION Whole(ID3D12Resource* a_what)
	{
		D3D12_TEXTURE_COPY_LOCATION at{};
		at.pResource = a_what, at.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		return at;
	}
}

extern "C" {
__declspec(dllexport) void FakeFail(int a_how) { fail = a_how; }  // 1: the context is refused; 2: the picture is; 3: it crashes; 4: it has only an old one
__declspec(dllexport) const ffxDispatchDescUpscale* FakeLast() { return &last; }
__declspec(dllexport) uint32_t FakeBuiltFor() { return builtFor; }
__declspec(dllexport) uint32_t FakeFlags() { return flags; }
__declspec(dllexport) int FakeAlive() { return alive; }
__declspec(dllexport) int FakeMade() { return made; }

// The bytes at a dot of the depth (0), the motion (1) or the mask (2) that came with the last picture
__declspec(dllexport) bool FakeSaw(int a_which, UINT a_x, UINT a_y, void* a_to, UINT a_bytes)
{
	const auto& k = kept[a_which];
	uint8_t* at = nullptr;
	if (!k.buffer || FAILED(k.buffer->Map(0, nullptr, reinterpret_cast<void**>(&at))))
		return false;
	std::memcpy(a_to, at + size_t(a_y) * k.print.Footprint.RowPitch + size_t(a_x) * a_bytes, a_bytes);
	k.buffer->Unmap(0, nullptr);
	return true;
}

__declspec(dllexport) ffxReturnCode_t ffxCreateContext(ffxContext* a_context, ffxCreateContextDescHeader* a_desc, const ffxAllocationCallbacks*)
{
	if (fail == 1)
		return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
	device = nullptr, builtFor = 0;
	for (auto* h = a_desc; h; h = h->pNext) {
		if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12)
			device = reinterpret_cast<ffxCreateBackendDX12Desc*>(h)->device;
		if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION)
			builtFor = reinterpret_cast<ffxCreateContextDescUpscaleVersion*>(h)->version;
		if (h->type == FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE)
			flags = reinterpret_cast<ffxCreateContextDescUpscale*>(h)->flags;
	}
	*a_context = &last;
	++alive, ++made;
	return device ? FFX_API_RETURN_OK : FFX_API_RETURN_ERROR_PARAMETER;
}

__declspec(dllexport) ffxReturnCode_t ffxDestroyContext(ffxContext* a_context, const ffxAllocationCallbacks*)
{
	for (auto& k : kept) {
		if (k.buffer)
			k.buffer->Release();
		k = {};
	}
	*a_context = nullptr;
	--alive;
	return FFX_API_RETURN_OK;
}

__declspec(dllexport) ffxReturnCode_t ffxConfigure(ffxContext*, const ffxConfigureDescHeader*) { return FFX_API_RETURN_OK; }

__declspec(dllexport) ffxReturnCode_t ffxQuery(ffxContext*, ffxQueryDescHeader* a_desc)
{
	if (a_desc->type == FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION) {
		reinterpret_cast<ffxQueryGetProviderVersion*>(a_desc)->versionName = fail == 4 ? "3.2.1" : "9.8.7";
		return FFX_API_RETURN_OK;
	}
	if (a_desc->type == FFX_API_QUERY_DESC_TYPE_GET_VERSIONS) {
		auto* q = reinterpret_cast<ffxQueryDescGetVersions*>(a_desc);
		if (q->versionNames)
			q->versionNames[0] = "9.8.7", q->versionNames[1] = "3.2.1";
		*q->outputCount = 2;
		return FFX_API_RETURN_OK;
	}
	return FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
}

__declspec(dllexport) ffxReturnCode_t ffxDispatch(ffxContext*, const ffxDispatchDescHeader* a_desc)
{
	if (fail == 3)
		*static_cast<volatile int*>(nullptr) = 1;
	if (fail == 2)
		return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
	last = *reinterpret_cast<const ffxDispatchDescUpscale*>(a_desc);
	auto* list = static_cast<ID3D12GraphicsCommandList*>(last.commandList);
	const auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, source = D3D12_RESOURCE_STATE_COPY_SOURCE;
	const FfxApiResource* given[3]{ &last.depth, &last.motionVectors, &last.reactive };
	for (int i = 0; i < 3; ++i) {
		auto* what = static_cast<ID3D12Resource*>(given[i]->resource);
		if (!what)
			continue;
		auto& k = kept[i];
		const auto desc = what->GetDesc();
		if (k.buffer && k.print.Footprint.Format != desc.Format)
			k = {};  // (the card may still be at the old one)
		if (!k.buffer) {
			device->GetCopyableFootprints(&desc, 0, 1, 0, &k.print, nullptr, nullptr, &k.bytes);
			D3D12_HEAP_PROPERTIES where{};
			where.Type = D3D12_HEAP_TYPE_READBACK;
			D3D12_RESOURCE_DESC b{};
			b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, b.Width = k.bytes, b.Height = b.DepthOrArraySize = b.MipLevels = 1, b.SampleDesc.Count = 1, b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			if (FAILED(device->CreateCommittedResource(&where, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&k.buffer))))
				return FFX_API_RETURN_ERROR_RUNTIME_ERROR;
		}
		Turn(list, what, read, source);
		D3D12_TEXTURE_COPY_LOCATION to{};
		to.pResource = k.buffer, to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, to.PlacedFootprint = k.print;
		const auto from = Whole(what);
		list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
		Turn(list, what, source, read);
	}
	auto *colour = static_cast<ID3D12Resource*>(last.color.resource), *out = static_cast<ID3D12Resource*>(last.output.resource);
	Turn(list, colour, read, source);
	Turn(list, out, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
	const auto from = Whole(colour), to = Whole(out);
	list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
	Turn(list, colour, source, read);
	Turn(list, out, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	return FFX_API_RETURN_OK;
}
}
