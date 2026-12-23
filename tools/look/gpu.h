#pragma once
// Dovakarn: runs the picture's real pixel shaders on this PC without the game, for look-test.cpp and look-picture.cpp. Draws into
// textures only; opens no window.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;

inline ComPtr<ID3D11Device> device;
inline ComPtr<ID3D11DeviceContext> context;
inline std::filesystem::path shaders;

inline void Must(HRESULT hr, const char* what)
{
	if (FAILED(hr)) {
		std::printf("FAIL %s: %08lX\n", what, hr);
		std::exit(2);
	}
}

struct Include : ID3DInclude
{
	// A planted fault for a file that is included: its first place is spoilt
	inline static std::pair<std::string, std::string> fault;
	inline static bool spoilt = false;

	HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
	{
		std::ifstream in(shaders / name, std::ios::binary);
		if (!in)
			return E_FAIL;
		std::string text((std::istreambuf_iterator<char>(in)), {});
		if (const auto at = fault.first.empty() ? std::string::npos : text.find(fault.first); at != std::string::npos)
			text.replace(at, fault.first.size(), fault.second), spoilt = true;
		char* copy = new char[text.size()];
		std::memcpy(copy, text.data(), text.size());
		*data = copy;
		*bytes = static_cast<UINT>(text.size());
		return S_OK;
	}
	HRESULT __stdcall Close(LPCVOID data) override
	{
		delete[] static_cast<const char*>(data);
		return S_OK;
	}
};

inline ComPtr<ID3DBlob> CompileBlob(const std::string& source, const char* name, std::vector<D3D_SHADER_MACRO> defines, const char* profile)
{
	defines.push_back({ nullptr, nullptr });
	Include include;
	ComPtr<ID3DBlob> code, errors;
	const HRESULT hr = D3DCompile(source.data(), source.size(), name, defines.data(), &include, "main", profile,
		D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(hr)) {
		std::printf("FAIL %s does not compile:\n%s\n", name, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
		std::exit(2);
	}
	return code;
}

inline std::string ReadText(const std::filesystem::path& path)
{
	std::ifstream in(path, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(in)), {});
}

/** @brief A vertex shader of the test's own in front of one of the game's pixel shaders: `body` fills a VS_OUTPUT, the file's own struct, from `at` (0 to 1 over the picture). */
inline ComPtr<ID3D11VertexShader> Before(const char* file, const std::vector<D3D_SHADER_MACRO>& defines, const std::string& body)
{
	const std::string source = "#include \"" + std::string(file) + "\"\nVS_OUTPUT main(uint i : SV_VertexID) { VS_OUTPUT o = (VS_OUTPUT)0; float2 at = float2((i << 1) & 2, i & 2); "
	                           "float4 clip = float4(at * float2(2, -2) + float2(-1, 1), 0.5, 1); " + body + " return o; }";
	const auto code = CompileBlob(source, "before", defines, "vs_5_0");
	ComPtr<ID3D11VertexShader> shader;
	Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), "vertex shader");
	return shader;
}

/** @brief One of the game's shader files, with a planted fault in it or in what it includes. */
inline ComPtr<ID3DBlob> CompileFile(const char* file, const std::vector<D3D_SHADER_MACRO>& defines, const char* profile, const std::pair<std::string, std::string>& fault = {})
{
	std::string source = ReadText(shaders / file);
	if (!fault.first.empty()) {
		if (const auto at = source.find(fault.first); at != std::string::npos)
			source.replace(at, fault.first.size(), fault.second), Include::spoilt = true;
		else
			Include::fault = fault;
	}
	const auto code = CompileBlob(source, file, defines, profile);
	Include::fault = {};
	if (!fault.first.empty() && !std::exchange(Include::spoilt, false)) {
		std::printf("FAIL the planted fault finds nothing to spoil in %s\n", file);
		std::exit(2);
	}
	return code;
}

inline ComPtr<ID3D11ComputeShader> Compute(const char* file, const std::pair<std::string, std::string>& fault = {})
{
	const auto code = CompileFile(file, {}, "cs_5_0", fault);
	ComPtr<ID3D11ComputeShader> shader;
	Must(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), file);
	return shader;
}

inline ComPtr<ID3D11PixelShader> Pixel(const char* file, std::vector<D3D_SHADER_MACRO> defines, const std::pair<std::string, std::string>& fault = {})
{
	defines.insert(defines.begin(), { "PSHADER", nullptr });
	const auto code = CompileFile(file, defines, "ps_5_0", fault);
	ComPtr<ID3D11PixelShader> shader;
	Must(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), file);
	return shader;
}

inline ComPtr<ID3D11Buffer> Constants(const void* data, std::size_t bytes)
{
	const D3D11_BUFFER_DESC desc{ static_cast<UINT>((bytes + 15) & ~std::size_t(15)), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	std::vector<char> padded(desc.ByteWidth);
	std::memcpy(padded.data(), data, bytes);
	const D3D11_SUBRESOURCE_DATA from{ padded.data(), 0, 0 };
	ComPtr<ID3D11Buffer> buffer;
	Must(device->CreateBuffer(&desc, &from, &buffer), "constants");
	return buffer;
}

struct Texture
{
	ComPtr<ID3D11Texture2D> texture;
	ComPtr<ID3D11ShaderResourceView> view;
	ComPtr<ID3D11RenderTargetView> target;
	ComPtr<ID3D11UnorderedAccessView> written;
	UINT width = 0, height = 0;
};

inline Texture MakeTexture(UINT width, UINT height, DXGI_FORMAT format, const void* data, UINT pixelBytes)
{
	Texture t;
	t.width = width, t.height = height;
	const D3D11_TEXTURE2D_DESC desc{ width, height, 1, 1, format, { 1, 0 }, D3D11_USAGE_DEFAULT, UINT(D3D11_BIND_SHADER_RESOURCE | (data ? 0 : D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS)), 0, 0 };
	const D3D11_SUBRESOURCE_DATA from{ data, width * pixelBytes, 0 };
	Must(device->CreateTexture2D(&desc, data ? &from : nullptr, &t.texture), "texture");
	Must(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view), "texture view");
	if (!data) {
		Must(device->CreateRenderTargetView(t.texture.Get(), nullptr, &t.target), "target");
		Must(device->CreateUnorderedAccessView(t.texture.Get(), nullptr, &t.written), "written");
	}
	return t;
}

inline Texture Flat(float r, float g = 0, float b = 0, float a = 0)
{
	const float one[4]{ r, g, b, a };
	return MakeTexture(1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, one, 16);
}

inline std::vector<float> ReadBack(const Texture& t)
{
	D3D11_TEXTURE2D_DESC desc;
	t.texture->GetDesc(&desc);
	desc.Usage = D3D11_USAGE_STAGING;
	desc.BindFlags = 0;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> staging;
	Must(device->CreateTexture2D(&desc, nullptr, &staging), "staging");
	context->CopyResource(staging.Get(), t.texture.Get());
	D3D11_MAPPED_SUBRESOURCE map;
	Must(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "read back");
	std::vector<float> out(std::size_t(t.width) * t.height * 4);
	for (UINT y = 0; y < t.height; ++y)
		std::memcpy(&out[std::size_t(y) * t.width * 4], static_cast<const char*>(map.pData) + std::size_t(y) * map.RowPitch, std::size_t(t.width) * 16);
	context->Unmap(staging.Get(), 0);
	return out;
}

/** @brief One full-screen pass of a pixel shader, as the game draws its image space effects. */
inline Texture Draw(ID3D11PixelShader* pixel, UINT width, UINT height, const std::map<UINT, const Texture*>& textures, const std::map<UINT, ID3D11Buffer*>& buffers, ID3D11VertexShader* before = nullptr,
	const std::function<void()>& more = {})
{
	static ComPtr<ID3D11VertexShader> vertex;
	static ComPtr<ID3D11SamplerState> sampler;
	if (!vertex) {
		const auto code = CompileBlob("struct O { float4 p : SV_POSITION0; float2 t : TEXCOORD0; }; O main(uint i : SV_VertexID) { O o; o.t = float2((i << 1) & 2, i & 2); "
									  "o.p = float4(o.t * float2(2, -2) + float2(-1, 1), 0, 1); return o; }",
			"triangle", {}, "vs_5_0");
		Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex), "vertex shader");
		D3D11_SAMPLER_DESC desc{};
		desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		desc.MaxLOD = D3D11_FLOAT32_MAX;
		Must(device->CreateSamplerState(&desc, &sampler), "sampler");
	}
	Texture out = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16);
	const D3D11_VIEWPORT port{ 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
	context->ClearState();
	context->RSSetViewports(1, &port);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(before ? before : vertex.Get(), nullptr, 0);
	ComPtr<ID3D11RasterizerState> both;
	const D3D11_RASTERIZER_DESC raster{ D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE };
	Must(device->CreateRasterizerState(&raster, &both), "rasterizer");
	context->RSSetState(both.Get());
	context->PSSetShader(pixel, nullptr, 0);
	for (UINT i = 0; i < 16; ++i)
		context->PSSetSamplers(i, 1, sampler.GetAddressOf());
	for (const auto& [slot, texture] : textures)
		context->PSSetShaderResources(slot, 1, texture->view.GetAddressOf());
	for (const auto& [slot, buffer] : buffers)
		context->PSSetConstantBuffers(slot, 1, &buffer);
	if (more)
		more();
	context->OMSetRenderTargets(1, out.target.GetAddressOf(), nullptr);
	context->Draw(3, 0);
	return out;
}

/** @brief One pass of a compute shader of 8 by 8 dots over a picture. */
inline void Dispatch(ID3D11ComputeShader* shader, const Texture& out, const std::map<UINT, const Texture*>& textures, const std::map<UINT, ID3D11Buffer*>& buffers)
{
	context->ClearState();
	context->CSSetShader(shader, nullptr, 0);
	for (const auto& [slot, texture] : textures)
		context->CSSetShaderResources(slot, 1, texture->view.GetAddressOf());
	for (const auto& [slot, buffer] : buffers)
		context->CSSetConstantBuffers(slot, 1, &buffer);
	context->CSSetUnorderedAccessViews(0, 1, out.written.GetAddressOf(), nullptr);
	context->Dispatch((out.width + 7) / 8, (out.height + 7) / 8, 1);
	context->ClearState();
}

inline bool StartGpu(bool warp)
{
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;  // as the game's under Community Shaders
	return SUCCEEDED(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context));
}

/** @brief The game's per-frame buffer (b12) for a camera at `position` looking along `yaw` (radians from north, clockwise) and `pitch` (up), as Common/FrameBuffer.hlsli reads it. */
struct Camera
{
	float frame[45][4]{};
	float right[3], up[3], ahead[3];
	float tanX, tanY, near_, far_;

	Camera(const float (&position)[3], float yaw, float pitch, float halfWidth, float halfHeight, float a_near, float a_far, float gamma) :
		tanX(halfWidth), tanY(halfHeight), near_(a_near), far_(a_far)
	{
		const float a[3]{ std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch) };
		const float r[3]{ std::cos(yaw), -std::sin(yaw), 0 };
		for (int i = 0; i < 3; ++i)
			ahead[i] = a[i], right[i] = r[i];
		up[0] = r[1] * a[2] - r[2] * a[1], up[1] = r[2] * a[0] - r[0] * a[2], up[2] = r[0] * a[1] - r[1] * a[0];
		// inverse of view times projection, rows as the shader multiplies them: position = M * clip, camera at the origin
		const float over = (far_ - near_) / (near_ * far_);
		for (int i = 0; i < 3; ++i) {
			frame[32 + i][0] = right[i] * tanX;
			frame[32 + i][1] = up[i] * tanY;
			frame[32 + i][2] = 0;
			frame[32 + i][3] = ahead[i];
		}
		frame[35][2] = -over;
		frame[35][3] = 1 / near_;
		frame[40][0] = position[0], frame[40][1] = position[1], frame[40][2] = position[2];
		frame[42][0] = 1 / gamma;
		for (int i = 0; i < 4; ++i)
			frame[43][i] = 1;
		frame[44][0] = frame[44][1] = frame[44][2] = frame[44][3] = 1;
	}
	float Depth(float viewDepth) const { return far_ / (far_ - near_) * (1 - near_ / viewDepth); }
};
