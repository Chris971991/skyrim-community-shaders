#pragma once
// Dovakarn: the passes of the light round the sun (src/Dovakarn/Sunlight.cpp) run on this PC without the game, with the very shaders and
// numbers the plugin uses, for sunlight-test.cpp and sunlight-picture.cpp.
#include "../../src/Dovakarn/SunlightMath.h"
#include "../look/gpu.h"

#include <functional>

#undef small  // Windows' own word for char

using namespace DovakarnSunlight;

inline constexpr int kBufferDim = 34;  // the row of SharedData::BufferDim in b5 (sunlight-test.cpp holds it against the shader)

inline ComPtr<ID3D11SamplerState> Sampler(D3D11_TEXTURE_ADDRESS_MODE edge)
{
	D3D11_SAMPLER_DESC desc{};
	desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	desc.AddressU = desc.AddressV = desc.AddressW = edge;
	desc.MaxLOD = D3D11_FLOAT32_MAX;
	ComPtr<ID3D11SamplerState> sampler;
	Must(device->CreateSamplerState(&desc, &sampler), "sampler");
	return sampler;
}

/** @brief A cube of one number: +X -X +Y -Y +Z -Z, each side x side floats, as Direct3D lays the sides out. */
inline ComPtr<ID3D11ShaderResourceView> Cube(const float* data, UINT side)
{
	const D3D11_TEXTURE2D_DESC desc{ side, side, 1, 6, DXGI_FORMAT_R32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_TEXTURECUBE };
	D3D11_SUBRESOURCE_DATA from[6]{};
	for (UINT i = 0; i < 6; ++i)
		from[i] = { data + std::size_t(side) * side * i, side * 4, 0 };
	ComPtr<ID3D11Texture2D> texture;
	Must(device->CreateTexture2D(&desc, from, &texture), "cube");
	ComPtr<ID3D11ShaderResourceView> view;
	const CD3D11_SHADER_RESOURCE_VIEW_DESC as(D3D11_SRV_DIMENSION_TEXTURECUBE, DXGI_FORMAT_R32_FLOAT, 0, 1);
	Must(device->CreateShaderResourceView(texture.Get(), &as, &view), "cube view");
	return view;
}

struct SunPasses
{
	ComPtr<ID3D11ComputeShader> mask, seen, blur, turn, light;
	ComPtr<ID3D11SamplerState> smooth, border;
	ComPtr<ID3D11Buffer> numbers, which[3], eye;
	ComPtr<ID3D11UnorderedAccessView> eyeWritten;
	ComPtr<ID3D11ShaderResourceView> eyeView;
	Texture a, b, c, out;
	DXGI_FORMAT kept = DXGI_FORMAT_R16G16B16A16_FLOAT;  // the plugin's; the tests read whole floats back
	std::function<void(const char*)> after;  // called when a pass is done, for the clock

	using Fault = std::pair<std::string, std::string>;
	explicit SunPasses(const char* spoilt = "", const Fault& fault = {})
	{
		const auto make = [&](const char* file) { return Compute((std::string("Sunlight/") + file).c_str(), std::string_view(file) == spoilt ? fault : Fault{}); };
		mask = make("SunMaskCS.hlsl"), seen = make("SunSeenCS.hlsl"), blur = make("SunBlurCS.hlsl"), turn = make("SunTurnCS.hlsl"), light = make("SunLightCS.hlsl");
		smooth = Sampler(D3D11_TEXTURE_ADDRESS_CLAMP), border = Sampler(D3D11_TEXTURE_ADDRESS_BORDER);
		for (uint32_t i = 0; i < 3; ++i)
			which[i] = Constants(&i, 4);
		const D3D11_BUFFER_DESC desc{ 16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16 };
		Must(device->CreateBuffer(&desc, nullptr, &eye), "eye");
		Must(device->CreateUnorderedAccessView(eye.Get(), nullptr, &eyeWritten), "eye written");
		Must(device->CreateShaderResourceView(eye.Get(), nullptr, &eyeView), "eye view");
		const D3D11_BUFFER_DESC sized{ sizeof(GpuSun), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
		Must(device->CreateBuffer(&sized, nullptr, &numbers), "numbers");
	}

	static Texture Target(UINT width, UINT height, DXGI_FORMAT format)
	{
		return MakeTexture(width, height, format, nullptr, 0);
	}

	void Pass(const char* name, ID3D11ComputeShader* shader, std::initializer_list<ID3D11ShaderResourceView*> views, ID3D11UnorderedAccessView* to, UINT x, UINT y)
	{
		ID3D11UnorderedAccessView* nowhere = nullptr;
		context->CSSetUnorderedAccessViews(0, 1, &nowhere, nullptr);
		context->CSSetShaderResources(0, static_cast<UINT>(views.size()), views.begin());
		context->CSSetUnorderedAccessViews(0, 1, &to, nullptr);
		context->CSSetShader(shader, nullptr, 0);
		context->Dispatch(x, y, 1);
		if (after)
			after(name);
	}

	/** @brief As DovakarnSunlight::Draw does it. Null: nothing to put on the picture. */
	const Texture* Run(ID3D11ShaderResourceView* depth, ID3D11ShaderResourceView* clouds, const GpuSun& g)
	{
		if (g.at[2] <= 0)
			return nullptr;
		const UINT width = static_cast<UINT>(g.size[0]), height = static_cast<UINT>(g.size[1]);
		if (out.width != width || out.height != height) {
			a = Target(width, height, DXGI_FORMAT_R16G16_FLOAT), b = Target(width, height, DXGI_FORMAT_R16G16_FLOAT), c = Target(width, height, DXGI_FORMAT_R16G16_FLOAT);
			out = Target(width, height, kept);
		}
		context->ClearState();
		context->UpdateSubresource(numbers.Get(), 0, nullptr, &g, 0, 0);
		context->CSSetConstantBuffers(0, 1, numbers.GetAddressOf());
		ID3D11SamplerState* samplers[]{ smooth.Get(), border.Get() };
		context->CSSetSamplers(0, 2, samplers);
		const UINT x = (width + 7) / 8, y = (height + 7) / 8;
		const bool beams = g.view[3] > 0;
		if (beams)
			Pass("mask", mask.Get(), { depth, clouds }, a.written.Get(), x, y);
		Pass("seen", seen.Get(), { depth, clouds }, eyeWritten.Get(), 1, 1);
		if (beams) {
			for (int i = 0; i < 3; ++i) {
				context->CSSetConstantBuffers(1, 1, which[i].GetAddressOf());
				const Texture& from = i % 2 ? b : a;
				const Texture& to = i % 2 ? a : b;
				Pass("blur", blur.Get(), { from.view.Get(), nullptr }, to.written.Get(), x, y);
			}
			for (int i = 0; i < 2; ++i) {
				context->CSSetConstantBuffers(1, 1, which[i].GetAddressOf());
				Pass("turn", turn.Get(), { i ? a.view.Get() : b.view.Get(), nullptr }, (i ? c : a).written.Get(), x, y);
			}
		}
		Pass("light", light.Get(), { depth, beams ? a.view.Get() : nullptr, beams ? c.view.Get() : nullptr, eyeView.Get() }, out.written.Get(), x, y);
		context->ClearState();
		return &out;
	}

	std::vector<float> Eye()
	{
		D3D11_BUFFER_DESC desc{ 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
		ComPtr<ID3D11Buffer> staging;
		Must(device->CreateBuffer(&desc, nullptr, &staging), "staging");
		context->CopyResource(staging.Get(), eye.Get());
		D3D11_MAPPED_SUBRESOURCE map;
		Must(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "eye back");
		std::vector<float> v(4);
		std::memcpy(v.data(), map.pData, 16);
		context->Unmap(staging.Get(), 0);
		return v;
	}
};

/** @brief gpu.h's Draw with a smooth sampler in one slot, and a target of a kind of its own when timing. */
inline Texture DrawTone(ID3D11PixelShader* pixel, UINT width, UINT height, const std::map<UINT, const Texture*>& textures, const std::map<UINT, ID3D11Buffer*>& buffers, UINT smoothSlot,
	DXGI_FORMAT format = DXGI_FORMAT_R32G32B32A32_FLOAT, const Texture* into = nullptr)
{
	static ComPtr<ID3D11VertexShader> vertex;
	static ComPtr<ID3D11SamplerState> plain, smooth;
	static ComPtr<ID3D11RasterizerState> both;
	if (!vertex) {
		const auto code = CompileBlob("struct O { float4 p : SV_POSITION0; float2 t : TEXCOORD0; }; O main(uint i : SV_VertexID) { O o; o.t = float2((i << 1) & 2, i & 2); "
									  "o.p = float4(o.t * float2(2, -2) + float2(-1, 1), 0, 1); return o; }",
			"triangle", {}, "vs_5_0");
		Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex), "vertex shader");
		plain = smooth = Sampler(D3D11_TEXTURE_ADDRESS_CLAMP);
		const D3D11_RASTERIZER_DESC raster{ D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE };
		Must(device->CreateRasterizerState(&raster, &both), "rasterizer");
	}
	Texture out = into ? *into : MakeTexture(width, height, format, nullptr, 0);
	const D3D11_VIEWPORT port{ 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
	context->ClearState();
	context->RSSetViewports(1, &port);
	context->RSSetState(both.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(vertex.Get(), nullptr, 0);
	context->PSSetShader(pixel, nullptr, 0);
	for (UINT i = 0; i < 16; ++i)
		context->PSSetSamplers(i, 1, i == smoothSlot ? smooth.GetAddressOf() : plain.GetAddressOf());
	for (const auto& [slot, texture] : textures)
		if (texture)
			context->PSSetShaderResources(slot, 1, texture->view.GetAddressOf());
	for (const auto& [slot, buffer] : buffers)
		context->PSSetConstantBuffers(slot, 1, &buffer);
	context->OMSetRenderTargets(1, out.target.GetAddressOf(), nullptr);
	context->Draw(3, 0);
	return out;
}
