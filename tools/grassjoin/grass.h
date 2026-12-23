#pragma once
// Dovakarn (GPL-3.0, 2026-12-23): the game's side of a grass draw for the tests of joined grass, without the game: what its vertex buffers
// and constants hold, a camera, and the real grass vertex shaders. Used by join-test.cpp and field.cpp.
#include "../../src/Dovakarn/GrassJoinStore.h"
#include "../../src/Dovakarn/WindSources.h"
#include "../look/gpu.h"

#include <cmath>
#include <random>

using namespace DovakarnGrassJoin;
using namespace DovakarnGrassJoin::Rules;

static std::mt19937 dice(1223);
static float Between(float a, float b) { return std::uniform_real_distribution<float>(a, b)(dice); }

// ---- the game's side of a draw ----

struct Vertex
{
	float position[4], uv[2], normal[4], color[4];
};
struct PerGeometry
{
	float worldViewProj[4][4], worldView[4][4], world[4][4], previousWorld[4][4];
	float fogNear[4], windVector[3], windTimer, light[3], previousWindTimer, lightColor[3], start, ambient[3], range, scaleMask[3], shadowClamp;
};
static_assert(sizeof(PerGeometry) == 22 * 16);

static ComPtr<ID3D11Buffer> Make(const void* data, std::size_t bytes, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT cpu = 0)
{
	const D3D11_BUFFER_DESC desc{ static_cast<UINT>(bytes), usage, bind, cpu, 0, 0 };
	const D3D11_SUBRESOURCE_DATA init{ data, 0, 0 };
	ComPtr<ID3D11Buffer> buffer;
	Must(device->CreateBuffer(&desc, data ? &init : nullptr, &buffer), "buffer");
	return buffer;
}

struct Look
{
	PerGeometry geometry{};
	float frame[45][4]{};
	DovakarnWind::GpuWind wind{};
	float collision[4][4]{};
	float eye[3]{};
};

static ComPtr<ID3D11Buffer> cbGeometry, cbGroup, cbFades, cbFrame, cbWind, cbCollision, cbLook;
static ComPtr<ID3D11ShaderResourceView> trodden;

static void MakeConstants()
{
	cbGeometry = Make(nullptr, sizeof(PerGeometry), D3D11_BIND_CONSTANT_BUFFER);
	cbGroup = Make(nullptr, 16, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
	std::vector<float> fades(960);
	for (std::size_t f = 0; f < fades.size(); ++f)
		fades[f] = f % 3 ? 1.0f : 0.3f + 0.0007f * static_cast<float>(f);  // still fading in, each its own
	cbFades = Make(fades.data(), fades.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
	cbFrame = Make(nullptr, sizeof(Look::frame), D3D11_BIND_CONSTANT_BUFFER);
	cbWind = Make(nullptr, (sizeof(DovakarnWind::GpuWind) + 15) & ~15, D3D11_BIND_CONSTANT_BUFFER);
	cbCollision = Make(nullptr, sizeof(Look::collision), D3D11_BIND_CONSTANT_BUFFER);
	float numbers[14][4]{};  // the look's own for vertex shaders (features/Look): only its last line is for them, how fields differ
	numbers[13][0] = numbers[13][1] = numbers[13][2] = 1;
	cbLook = Make(numbers, sizeof(numbers), D3D11_BIND_CONSTANT_BUFFER);
	std::vector<float> paths(512 * 512 * 4);
	for (std::size_t p = 0; p < paths.size(); p += 4) {
		const float height = Between(0.49f, 0.53f);
		paths[p] = height, paths[p + 1] = height - Between(0, 0.02f), paths[p + 2] = height + Between(-0.002f, 0.002f), paths[p + 3] = paths[p + 1];
	}
	trodden = MakeTexture(512, 512, DXGI_FORMAT_R32G32B32A32_FLOAT, paths.data(), 16).view;
}

static void Times(const float (&a)[4][4], const float (&b)[4][4], float (&out)[4][4])
{
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c) {
			out[r][c] = 0;
			for (int k = 0; k < 4; ++k)
				out[r][c] += a[r][k] * b[k][c];
		}
}

// The camera as the game has it: the world far from its origin, World brings it to the camera. heading in radians from east; wide and tall:
// one over the tangent of half the angle seen
static Look MakeLook(const float (&eye)[3], float heading, float pitch, float wide, float tall, float start, float range)
{
	Look look;
	std::memcpy(look.eye, eye, 12);
	const float near_ = 15, far_ = 353840;
	const float ahead[3]{ std::cos(heading) * std::cos(pitch), std::sin(heading) * std::cos(pitch), std::sin(pitch) }, right[3]{ std::sin(heading), -std::cos(heading), 0 };
	const float up[3]{ right[1] * ahead[2] - right[2] * ahead[1], right[2] * ahead[0] - right[0] * ahead[2], right[0] * ahead[1] - right[1] * ahead[0] };
	float viewProj[4][4]{}, view[4][4]{};
	for (int axis = 0; axis < 3; ++axis) {
		viewProj[0][axis] = right[axis] * wide, viewProj[1][axis] = up[axis] * tall, viewProj[2][axis] = ahead[axis] * (far_ / (far_ - near_)), viewProj[3][axis] = ahead[axis];
		view[0][axis] = right[axis], view[1][axis] = up[axis], view[2][axis] = ahead[axis];
	}
	viewProj[2][3] = -near_ * far_ / (far_ - near_), view[3][3] = 1;
	auto& g = look.geometry;
	for (int i = 0; i < 4; ++i)
		g.world[i][i] = g.previousWorld[i][i] = 1;
	for (int i = 0; i < 3; ++i)
		g.world[i][3] = -look.eye[i], g.previousWorld[i][3] = -look.eye[i] + (i == 1 ? 3.7f : 0.4f);
	Times(viewProj, g.world, g.worldViewProj);
	Times(view, g.world, g.worldView);
	g.fogNear[3] = 0.6f;
	g.windVector[0] = 0.6f, g.windVector[1] = 0.8f, g.windVector[2] = 24, g.windTimer = 731.25f, g.previousWindTimer = 731.21f;
	g.light[0] = 0.3f, g.light[1] = -0.5f, g.light[2] = 0.8f;
	for (int i = 0; i < 3; ++i)
		g.lightColor[i] = 0.8f - 0.1f * i, g.ambient[i] = 0.2f + 0.05f * i, g.scaleMask[i] = i == 2;
	g.start = start, g.range = range, g.shadowClamp = 0.3f;
	std::memcpy(look.frame[8], viewProj, sizeof(viewProj));
	std::memcpy(look.frame[40], look.eye, 12);
	DovakarnWind::Field field;
	field.SetWeather(0.7f, 0.9f);
	field.Add(DovakarnWind::BlastGust({ look.eye[0] + 300, look.eye[1] + 200, look.eye[2] - 100 }, 700));
	for (int i = 0; i < 24; ++i)
		field.Step(1 / 60.0f);
	field.Fill(look.wind, { look.eye[0], look.eye[1], look.eye[2] });
	const uint32_t origin[2]{ 37, 411 };
	std::memcpy(&look.collision[0][2], origin, 8);
	return look;
}

static void Bind(const Look& look)
{
	context->UpdateSubresource(cbGeometry.Get(), 0, nullptr, &look.geometry, 0, 0);
	context->UpdateSubresource(cbFrame.Get(), 0, nullptr, look.frame, 0, 0);
	std::vector<char> wind((sizeof(look.wind) + 15) & ~std::size_t(15));
	std::memcpy(wind.data(), &look.wind, sizeof(look.wind));
	context->UpdateSubresource(cbWind.Get(), 0, nullptr, wind.data(), 0, 0);
	context->UpdateSubresource(cbCollision.Get(), 0, nullptr, look.collision, 0, 0);
	context->VSSetConstantBuffers(2, 1, cbGeometry.GetAddressOf());
	context->VSSetConstantBuffers(3, 1, cbLook.GetAddressOf());
	context->VSSetConstantBuffers(5, 1, cbCollision.GetAddressOf());
	context->VSSetConstantBuffers(8, 1, cbFades.GetAddressOf());
	context->VSSetConstantBuffers(12, 1, cbFrame.GetAddressOf());
	context->VSSetConstantBuffers(13, 1, cbWind.GetAddressOf());
	context->VSSetShaderResources(100, 1, trodden.GetAddressOf());
}

// ---- the two shaders ----

struct Vs
{
	ComPtr<ID3D11VertexShader> shader;
	ComPtr<ID3D11GeometryShader> stream;
	ComPtr<ID3DBlob> code;
	UINT stride = 0;
	std::string outputs;
};

static Vs MakeVs(std::vector<D3D_SHADER_MACRO> defines, bool joined, const std::pair<std::string, std::string>& fault = {})
{
	defines.insert(defines.begin(), { "VSHADER", nullptr });
	if (joined)
		defines.push_back({ "GRASS_JOIN", nullptr });
	std::string source = ReadText(shaders / (joined ? "RunGrassJoin.hlsl" : "RunGrass.hlsl"));
	Include::fault = {};
	if (!fault.first.empty()) {
		if (const auto at = source.find(fault.first); at != std::string::npos)
			source.replace(at, fault.first.size(), fault.second), Include::spoilt = true;
		else
			Include::fault = fault;
	}
	Vs vs;
	vs.code = CompileBlob(source, joined ? "RunGrassJoin.hlsl" : "RunGrass.hlsl", defines, "vs_5_0");
	Include::fault = {};
	if (!fault.first.empty() && !std::exchange(Include::spoilt, false)) {
		std::printf("FAIL the planted fault finds nothing to spoil: %s\n", fault.first.c_str());
		std::exit(2);
	}
	Must(device->CreateVertexShader(vs.code->GetBufferPointer(), vs.code->GetBufferSize(), nullptr, &vs.shader), "vertex shader");
	ComPtr<ID3D11ShaderReflection> reflection;
	Must(D3DReflect(vs.code->GetBufferPointer(), vs.code->GetBufferSize(), IID_PPV_ARGS(&reflection)), "reflection");
	D3D11_SHADER_DESC desc;
	reflection->GetDesc(&desc);
	std::vector<D3D11_SO_DECLARATION_ENTRY> out;
	for (UINT i = 0; i < desc.OutputParameters; ++i) {
		D3D11_SIGNATURE_PARAMETER_DESC p;
		reflection->GetOutputParameterDesc(i, &p);
		BYTE first = 0, count = 0;
		while (!(p.Mask >> first & 1))
			++first;
		for (BYTE m = p.Mask; m; m &= m - 1)
			++count;
		out.push_back({ 0, p.SemanticName, p.SemanticIndex, 0, count, 0 });
		vs.outputs += std::string(p.SemanticName) + std::to_string(p.SemanticIndex) + "." + std::to_string(count) + " ";
		vs.stride += count * 4;
	}
	Must(device->CreateGeometryShaderWithStreamOutput(vs.code->GetBufferPointer(), vs.code->GetBufferSize(), out.data(), static_cast<UINT>(out.size()), &vs.stride, 1,
			 D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &vs.stream),
		"stream output");
	return vs;
}

// The game makes its layout for the shader it brought along, and CS's own shaders are drawn with it: so for both, the plain one's
static ComPtr<ID3D11InputLayout> MakeLayout(const Vs& plain)
{
	const auto half = DXGI_FORMAT_R16G16B16A16_FLOAT, whole = DXGI_FORMAT_R32G32B32A32_FLOAT;
	const D3D11_INPUT_ELEMENT_DESC input[] = {
		{ "POSITION", 0, whole, 0, offsetof(Vertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL", 0, whole, 0, offsetof(Vertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "COLOR", 0, whole, 0, offsetof(Vertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 4, half, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 }, { "TEXCOORD", 5, half, 1, 8, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 6, half, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 }, { "TEXCOORD", 7, half, 1, 24, D3D11_INPUT_PER_INSTANCE_DATA, 1 }
	};
	ComPtr<ID3D11InputLayout> layout;
	Must(device->CreateInputLayout(input, 8, plain.code->GetBufferPointer(), plain.code->GetBufferSize(), &layout), "input layout");
	return layout;
}
