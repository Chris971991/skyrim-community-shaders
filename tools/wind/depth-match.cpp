// Dovakarn: do the leaves' depth and their lit pass land on the same place, to the last bit? The game draws a leaf's colour
// only where its depth is EQUAL to what the depth pass wrote; one bit off and the leaf is a hole in the picture (batch 85,
// 2026-12-23: the depth shaders were compiled without the wind, and every bush was a white shape). The switches come from
// the plugin's own code: depth-match.py cuts GetUtilityShaderDefines out of src/ShaderCache.cpp into defines.inc.
//   depth-match.exe <Shaders folder> [warp]
#include "../../src/Dovakarn/WindSources.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <span>
#include <string>
#include <vector>

#include "defines.inc"

using Microsoft::WRL::ComPtr;
using namespace DovakarnWind;

static ComPtr<ID3D11Device> device;
static ComPtr<ID3D11DeviceContext> context;
static std::filesystem::path shaders;
static int failures = 0;

static void Must(HRESULT hr, const char* what)
{
	if (FAILED(hr)) {
		std::printf("FAIL %s: %08lX\n", what, hr);
		std::exit(2);
	}
}

struct Include : ID3DInclude
{
	HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
	{
		std::ifstream in(shaders / name, std::ios::binary);
		if (!in)
			return E_FAIL;
		std::string text((std::istreambuf_iterator<char>(in)), {});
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

struct Vertex
{
	float position[4], uv[2];
	std::uint8_t normal[4], bitangent[4], color[4];  // as the game's own vertices have them
};

struct Vs
{
	ComPtr<ID3D11VertexShader> shader;
	ComPtr<ID3D11GeometryShader> stream;
	ComPtr<ID3D11InputLayout> layout;
	bool wind = false;
};

static Vs Compile(const char* file, std::vector<D3D_SHADER_MACRO> defines)
{
	defines.insert(defines.begin(), { "VSHADER", nullptr });
	defines.push_back({ nullptr, nullptr });
	std::ifstream in(shaders / file, std::ios::binary);
	std::string source((std::istreambuf_iterator<char>(in)), {});
	Include include;
	ComPtr<ID3DBlob> code, errors;
	const HRESULT hr = D3DCompile(source.data(), source.size(), file, defines.data(), &include, "main", "vs_5_0",
		D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(hr)) {
		std::printf("FAIL %s does not compile:\n%s\n", file, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
		std::exit(2);
	}
	Vs vs;
	Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs.shader), "vertex shader");
	const D3D11_SO_DECLARATION_ENTRY out{ 0, "SV_POSITION", 0, 0, 4, 0 };
	const UINT stride = 16;
	Must(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(), code->GetBufferSize(), &out, 1, &stride, 1,
			 D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &vs.stream),
		"stream output");
	ComPtr<ID3D11ShaderReflection> reflection;
	Must(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&reflection)), "reflection");
	D3D11_SHADER_INPUT_BIND_DESC bound;
	for (UINT i = 0; SUCCEEDED(reflection->GetResourceBindingDesc(i, &bound)); ++i)
		vs.wind |= bound.Type == D3D_SIT_CBUFFER && bound.BindPoint == 13;  // Wind.hlsli's own buffer
	const D3D11_INPUT_ELEMENT_DESC input[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Vertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "BINORMAL", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Vertex, bitangent), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Vertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	Must(device->CreateInputLayout(input, 5, code->GetBufferPointer(), code->GetBufferSize(), &vs.layout), "input layout");
	return vs;
}

static ComPtr<ID3D11Buffer> Make(const void* data, std::size_t bytes, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT access = 0)
{
	const D3D11_BUFFER_DESC desc{ static_cast<UINT>((bytes + 15) & ~std::size_t(15)), usage, bind, access, 0, 0 };
	std::vector<char> padded(desc.ByteWidth);
	if (data)
		std::memcpy(padded.data(), data, bytes);
	const D3D11_SUBRESOURCE_DATA from{ padded.data(), 0, 0 };
	ComPtr<ID3D11Buffer> buffer;
	Must(device->CreateBuffer(&desc, usage == D3D11_USAGE_STAGING || (bind & D3D11_BIND_STREAM_OUTPUT) ? nullptr : &from, &buffer), "buffer");
	return buffer;
}

struct Clip
{
	std::uint32_t bits[4];
};

static std::vector<Clip> Run(const Vs& vs, ID3D11Buffer* vertices, UINT count, const std::array<ID3D11Buffer*, 14>& constants)
{
	auto out = Make(nullptr, count * sizeof(Clip), D3D11_BIND_STREAM_OUTPUT);
	auto read = Make(nullptr, count * sizeof(Clip), 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
	const UINT stride = sizeof(Vertex), offset = 0;
	context->IASetVertexBuffers(0, 1, &vertices, &stride, &offset);
	context->IASetInputLayout(vs.layout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
	context->VSSetShader(vs.shader.Get(), nullptr, 0);
	context->GSSetShader(vs.stream.Get(), nullptr, 0);
	context->VSSetConstantBuffers(0, 14, constants.data());
	context->SOSetTargets(1, out.GetAddressOf(), &offset);
	context->Draw(count, 0);
	ID3D11Buffer* none = nullptr;
	context->SOSetTargets(1, &none, &offset);
	context->CopyResource(read.Get(), out.Get());
	D3D11_MAPPED_SUBRESOURCE map;
	Must(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &map), "read back");
	std::vector<Clip> result(count);
	std::memcpy(result.data(), map.pData, count * sizeof(Clip));
	context->Unmap(read.Get(), 0);
	return result;
}

int main(int argc, char** argv)
{
	if (argc < 2)
		return 2;
	shaders = argv[1];
	const bool warp = argc > 2 && std::string(argv[2]) == "warp";
	Must(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context),
		"renderer");

	std::mt19937 random(85);
	const auto between = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); };
	constexpr UINT kVertices = 4096;
	std::vector<Vertex> mesh(kVertices);
	for (auto& v : mesh) {
		v = {};
		for (int i = 0; i < 3; ++i)
			v.position[i] = between(i == 2 ? 0.0f : -250.0f, i == 2 ? 600.0f : 250.0f);
		v.position[3] = between(-1, 1);
		v.uv[0] = between(0, 1);
		v.uv[1] = between(0, 1);
		for (int i = 0; i < 4; ++i) {
			v.normal[i] = static_cast<std::uint8_t>(random());
			v.bitangent[i] = static_cast<std::uint8_t>(random());
			v.color[i] = static_cast<std::uint8_t>(random());
		}
	}
	auto vertices = Make(mesh.data(), mesh.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);

	// What the game compiles for leaves: the lit pass, and the depth and shadow passes seen in a player's cache
	const auto lit = [](bool wind) {
		std::vector<D3D_SHADER_MACRO> d{ { "TREE_ANIM", nullptr }, { "VC", nullptr }, { "DEFERRED", nullptr } };
		if (wind)
			d.push_back({ "WIND", nullptr });
		return Compile("Lighting.hlsl", d);
	};
	const auto depth = [](std::uint32_t descriptor, bool wind) {
		std::array<D3D_SHADER_MACRO, 64> all{};
		windOn = wind;
		GetUtilityShaderDefines(descriptor, all);
		std::vector<D3D_SHADER_MACRO> d;
		for (const auto& macro : all) {
			if (!macro.Name)
				break;
			d.push_back(macro);
		}
		return Compile("Utility.hlsl", d);
	};
	const Vs litOff = lit(false), litOn = lit(true);

	struct Pass
	{
		std::uint32_t descriptor;
		bool main;  // drawn from the player's own camera, before the lit pass
	};
	for (const Pass& pass : { Pass{ 0x400209B, true }, Pass{ 0x400201B, true }, Pass{ 0x400C09B, false }, Pass{ 0x401409B, false } }) {
		const Vs off = depth(pass.descriptor, false), on = depth(pass.descriptor, true);
		std::printf("%s depth shader %X has the wind in it when it blows, and not when it is off\n", on.wind && !off.wind ? "ok  " : "FAIL", pass.descriptor);
		failures += !(on.wind && !off.wind);
		if (!pass.main)
			continue;

		std::size_t compared = 0, still = 0, moved = 0, wrong = 0, wrongStill = 0, oneSided = 0;
		for (int scene = 0; scene < 120; ++scene) {
			// A tree somewhere round the camera, turned and scaled, as Skyrim places one: far from the world's origin
			const Vec3 camera{ between(-190000, 190000), between(-120000, 120000), between(-4000, 12000) };
			const float yaw = between(0, 6.28f), scale = between(0.6f, 1.7f), away = scene % 4 == 3 ? between(5000, 11000) : between(100, 5000), round = between(0, 6.28f);
			const float c = std::cos(yaw) * scale, s = std::sin(yaw) * scale;
			const float world[12] = { c, -s, 0, std::cos(round) * away, s, c, 0, std::sin(round) * away, 0, 0, scale, between(-400, 200) };

			Field field;
			field.SetWeather(scene % 5 == 0 ? 0.0f : between(0.05f, 1), between(0, 6.28f));
			for (int i = 0; i < scene % 7; ++i)
				field.Add(BlastGust({ camera.x + between(-900, 900), camera.y + between(-900, 900), camera.z }, between(200, 900)));
			for (int i = 0; i < 40; ++i)
				field.Step(1 / 60.0f);
			GpuWind wind;
			field.Fill(wind, camera);

			float frame[45][4] = {};
			const float turn = round + between(-0.6f, 0.6f), near_ = 15, far_ = 353840, f = 1.3f;
			// view times projection, row by row, the camera at the origin looking along `turn`
			const float ahead[3] = { std::cos(turn), std::sin(turn), 0 }, right[3] = { std::sin(turn), -std::cos(turn), 0 };
			for (int i = 0; i < 3; ++i) {
				frame[8][i] = right[i] * f / 2.389f;
				frame[9][i] = i == 2 ? f : 0;
				frame[10][i] = ahead[i] * (far_ / (far_ - near_));
				frame[11][i] = ahead[i];
			}
			frame[10][3] = -near_ * far_ / (far_ - near_);
			frame[40][0] = camera.x, frame[40][1] = camera.y, frame[40][2] = camera.z;

			const float tree[4] = { between(0, 900), between(0.5f, 2), scene % 11 == 0 ? 0.0f : between(0.5f, 9), between(0.2f, 3) };  // time, wind magnitude, amplitude, leaf frequency
			float litGeometry[15][4] = {}, depthGeometry[8][4] = {};
			std::memcpy(litGeometry[0], world, sizeof(world));
			std::memcpy(litGeometry[3], world, sizeof(world));
			std::memcpy(litGeometry[8], tree, sizeof(tree));
			litGeometry[9][0] = tree[0], litGeometry[9][1] = tree[0] - 0.016f;
			std::memcpy(depthGeometry[1], world, sizeof(world));
			depthGeometry[4][3] = 1;
			std::memcpy(depthGeometry[7], tree, sizeof(tree));
			const float ones[4][4] = { { 0, 0, 1, 1 }, { 0, 0, 1, 1 }, { 0, 0, 1, 1 }, { 0, 0, 1, 1 } };

			auto technique = Make(ones, sizeof(ones), D3D11_BIND_CONSTANT_BUFFER), material = Make(ones, sizeof(ones), D3D11_BIND_CONSTANT_BUFFER);
			auto forLit = Make(litGeometry, sizeof(litGeometry), D3D11_BIND_CONSTANT_BUFFER), forDepth = Make(depthGeometry, sizeof(depthGeometry), D3D11_BIND_CONSTANT_BUFFER);
			auto perFrame = Make(frame, sizeof(frame), D3D11_BIND_CONSTANT_BUFFER), blowing = Make(&wind, sizeof(wind), D3D11_BIND_CONSTANT_BUFFER);
			std::array<ID3D11Buffer*, 14> a{}, b{};
			a[0] = technique.Get(), a[1] = material.Get(), a[2] = forLit.Get(), a[12] = perFrame.Get(), a[13] = blowing.Get();
			b = a;
			b[2] = forDepth.Get();
			const auto litThere = Run(litOn, vertices.Get(), kVertices, a), depthThere = Run(on, vertices.Get(), kVertices, b);
			const auto litStill = Run(litOff, vertices.Get(), kVertices, a), depthStill = Run(off, vertices.Get(), kVertices, b);
			for (UINT i = 0; i < kVertices; ++i) {
				++compared;
				wrong += std::memcmp(&litThere[i], &depthThere[i], sizeof(Clip)) != 0;
				wrongStill += std::memcmp(&litStill[i], &depthStill[i], sizeof(Clip)) != 0;
				moved += std::memcmp(&litThere[i], &litStill[i], sizeof(Clip)) != 0;
				oneSided += std::memcmp(&litThere[i], &depthStill[i], sizeof(Clip)) != 0;
				still += std::memcmp(&litStill[i], &litStill[0], sizeof(Clip)) == 0;
			}
		}
		std::printf("%s depth %X: the lit pass and the depth pass put the same leaf in the same place, to the last bit: %zu of %zu differ\n", wrong ? "FAIL" : "ok  ", pass.descriptor, wrong, compared);
		std::printf("%s depth %X: the same with the wind off (the game's own two shaders): %zu differ\n", wrongStill ? "FAIL" : "ok  ", pass.descriptor, wrongStill);
		// That this test would see the fault it is here for: the wind moves the leaves, and a depth pass without it is somewhere else
		std::printf("%s depth %X: the wind moves the leaves (%zu of %zu), and a depth pass without it misses them (%zu)\n", moved > compared / 2 && oneSided > compared / 2 ? "ok  " : "FAIL", pass.descriptor, moved, compared, oneSided);
		failures += (wrong != 0) + (wrongStill != 0) + !(moved > compared / 2 && oneSided > compared / 2);
		if (still > compared / 10)
			++failures, std::printf("FAIL the test's own mesh is flat\n");
	}
	std::printf("%s: %d failed\n", warp ? "software renderer" : "graphics card", failures);
	return failures ? 1 : 0;
}
