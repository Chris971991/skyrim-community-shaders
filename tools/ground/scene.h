#pragma once
// Dovakarn: what ground-picture.cpp and ground-test.cpp share: a .dds as the game loads it, and the piece of ground of scene.hlsl drawn once.
#include "../look/gpu.h"

#include "../../src/Dovakarn/GroundDepthRules.h"

#include <cmath>
#include <numbers>

inline Texture LoadDds(const std::filesystem::path& path)
{
	const std::string bytes = ReadText(path);
	if (bytes.size() < 148 || bytes.compare(0, 4, "DDS "))
		std::printf("FAIL not a picture: %s\n", path.string().c_str()), std::exit(2);
	const auto word = [&](std::size_t at) { UINT v; std::memcpy(&v, bytes.data() + at, 4); return v; };
	UINT height = word(12), width = word(16), mips = std::max(word(28), 1u);
	const std::string code = bytes.substr(84, 4);
	std::size_t at = 128;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	UINT block = 16;
	if (code == "DX10")
		format = static_cast<DXGI_FORMAT>(word(128)), at = 148;
	else if (code == "DXT1")
		format = DXGI_FORMAT_BC1_UNORM;
	else if (code == "DXT5")
		format = DXGI_FORMAT_BC3_UNORM;
	else if (code == "ATI2" || code == "BC5U")
		format = DXGI_FORMAT_BC5_UNORM;
	if (format == DXGI_FORMAT_BC1_UNORM || format == DXGI_FORMAT_BC1_UNORM_SRGB || format == DXGI_FORMAT_BC4_UNORM)
		block = 8;
	const bool blocks = format >= DXGI_FORMAT_BC1_TYPELESS && (format <= DXGI_FORMAT_BC5_SNORM || format >= DXGI_FORMAT_BC6H_TYPELESS);
	if (!blocks)
		std::printf("FAIL a kind of picture this tool does not read (%s, %d): %s\n", code.c_str(), format, path.string().c_str()), std::exit(2);
	std::vector<D3D11_SUBRESOURCE_DATA> parts;
	for (UINT m = 0; m < mips; ++m) {
		const UINT w = std::max(width >> m, 1u), h = std::max(height >> m, 1u), row = (w + 3) / 4 * block, size = row * ((h + 3) / 4);
		if (at + size > bytes.size())
			break;
		parts.push_back({ bytes.data() + at, row, 0 });
		at += size;
	}
	Texture t;
	t.width = width, t.height = height;
	const D3D11_TEXTURE2D_DESC desc{ width, height, static_cast<UINT>(parts.size()), 1, format, { 1, 0 }, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	Must(device->CreateTexture2D(&desc, parts.data(), &t.texture), path.string().c_str());
	Must(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view), "view");
	return t;
}

struct Look
{
	float eye[3]{ 0, 0, 120 };                       // 120 units over the ground: a grown person's eyes
	float yaw = 0, pitch = -14, wide = 80;           // degrees
	float sunHeight = 55, sunSide = 110, sun = 1.0f;  // degrees up, and clockwise from where the eye looks
	float sky[3]{ 0.36f, 0.42f, 0.50f };
	float slope[3]{ 0, 0, 1 };
	bool shadows = false, second = false, still = false;
	int out = 0;
	DovakarnGroundDepth::Switches on;
	uint32_t layers = 3;
	float mipBias = 0;
};

struct Pictures
{
	const Texture *colour[2], *normal[2], *height[2];
};

/** @brief One frame of the piece of ground, or many with the eye's dot moved within itself and averaged, as a player's picture is made of many frames. */
inline std::vector<float> DrawGround(ID3D11PixelShader* pixel, const Look& look, const Pictures& pictures, UINT width, UINT height, int frames)
{
	const float turn = std::numbers::pi_v<float> / 180;
	const float yaw = look.yaw * turn, pitch = look.pitch * turn, tanX = std::tan(look.wide * turn / 2), tanY = tanX * height / width;
	const float a[3]{ std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch) };
	const float r[3]{ std::cos(yaw), -std::sin(yaw), 0 };
	const float u[3]{ r[1] * a[2] - r[2] * a[1], r[2] * a[0] - r[0] * a[2], r[0] * a[1] - r[1] * a[0] };
	const float sunYaw = (look.yaw + look.sunSide) * turn, sunUp = look.sunHeight * turn;
	std::vector<float> all;
	static ComPtr<ID3D11SamplerState> wrap;
	if (!wrap) {
		D3D11_SAMPLER_DESC desc{};
		desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		desc.MaxLOD = D3D11_FLOAT32_MAX;
		Must(device->CreateSamplerState(&desc, &wrap), "sampler");
	}
	for (int f = 0; f < frames; ++f) {
		const float scene[8][4]{ { look.eye[0], look.eye[1], look.eye[2], frames > 1 ? f + 1.0f : 0.0f }, { a[0], a[1], a[2], tanX }, { r[0], r[1], r[2], tanY }, { u[0], u[1], u[2], float(look.out) },
			{ std::sin(sunYaw) * std::cos(sunUp), std::cos(sunYaw) * std::cos(sunUp), std::sin(sunUp), look.sun }, { look.sky[0], look.sky[1], look.sky[2], look.shadows ? 1.0f : 0.0f },
			{ look.second ? 1.0f : 0.0f, 0, look.still ? 1.0f : 0.0f, 0 }, { look.slope[0], look.slope[1], look.slope[2], 0 } };
		const uint32_t told[8]{ 0, 0, 0, DovakarnGroundDepth::Pack(look.on, look.layers), 0, 0, 0, 0 };
		static std::vector<float> shared(4096);
		shared[MIP_BIAS_AT] = look.mipBias;
		const auto b0 = Constants(scene, sizeof(scene)), b4 = Constants(told, sizeof(told)), b5 = Constants(shared.data(), shared.size() * 4);
		static ComPtr<ID3D11VertexShader> vertex;
		if (!vertex) {
			const auto code = CompileBlob("struct O { float4 p : SV_POSITION0; float2 t : TEXCOORD0; }; O main(uint i : SV_VertexID) { O o; o.t = float2((i << 1) & 2, i & 2); o.p = float4(o.t * float2(2, -2) + float2(-1, 1), 0, 1); return o; }", "triangle", {}, "vs_5_0");
			Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex), "vertex shader");
		}
		Texture out = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16);
		const D3D11_VIEWPORT port{ 0, 0, float(width), float(height), 0, 1 };
		context->ClearState();
		context->RSSetViewports(1, &port);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vertex.Get(), nullptr, 0);
		context->PSSetShader(pixel, nullptr, 0);
		for (UINT i = 0; i < 2; ++i)
			context->PSSetSamplers(i, 1, wrap.GetAddressOf());
		const std::map<UINT, const Texture*> slots{ { 0, pictures.colour[0] }, { 1, pictures.colour[1] }, { 2, pictures.normal[0] }, { 3, pictures.normal[1] }, { 92, pictures.height[0] }, { 93, pictures.height[1] } };
		for (const auto& [slot, texture] : slots)
			if (texture)
				context->PSSetShaderResources(slot, 1, texture->view.GetAddressOf());
		ID3D11Buffer* buffers[]{ b0.Get(), b4.Get(), b5.Get() };
		context->PSSetConstantBuffers(0, 1, &buffers[0]);
		context->PSSetConstantBuffers(4, 1, &buffers[1]);
		context->PSSetConstantBuffers(5, 1, &buffers[2]);
		context->OMSetRenderTargets(1, out.target.GetAddressOf(), nullptr);
		context->Draw(3, 0);
		const auto one = ReadBack(out);
		if (all.empty())
			all.resize(one.size());
		for (std::size_t i = 0; i < one.size(); ++i)
			all[i] += one[i] / frames;
	}
	return all;
}
