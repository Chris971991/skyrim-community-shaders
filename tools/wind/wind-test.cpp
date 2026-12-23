// Dovakarn: runs the wind's own code without the game. The gust bookkeeping (src/Dovakarn/WindSources.h) feeds the real
// grass vertex shader (package/Shaders/RunGrass.hlsl with WIND), drawn by Windows' software renderer, and the numbers
// that come out are checked. Built and started by tools/wind/wind-test.py.
//   wind-test.exe <Shaders folder> <folder for the pictures>
#include "../../src/Dovakarn/ClothWind.h"
#include "../../src/Dovakarn/WindSources.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <string>

using Microsoft::WRL::ComPtr;
using namespace DovakarnWind;

static int failures = 0, checks = 0;
static void Check(bool ok, const char* what, double value = 0, double limit = 0)
{
	++checks;
	if (!ok)
		++failures;
	std::printf("%s %s (%.5g, limit %.5g)\n", ok ? "ok  " : "FAIL", what, value, limit);
}
static void Must(HRESULT hr, const char* what)
{
	if (FAILED(hr)) {
		std::printf("FAIL %s: %08lX\n", what, hr);
		std::exit(2);
	}
}

struct Vertex
{
	float position[4], uv[2], normal[4], color[4];
};
struct Instance
{
	float d1[4], d2[4], d3[4], d4[4];
};
struct PerGeometry
{
	float worldViewProj[16], worldView[16], world[16], previousWorld[16];
	float fogNear[4], windVector[3], windTimer, light[3], previousWindTimer, lightColor[3], alpha1, ambient[3], alpha2, scaleMask[3], shadowClamp;
};
static_assert(sizeof(PerGeometry) == 22 * 16);
struct PerFrame
{
	float rows[45][4];
};
struct Out
{
	float clip[4], world[4], previous[4], normal[4];
};

static std::filesystem::path shaders;
static ComPtr<ID3D11Device> device;
static ComPtr<ID3D11DeviceContext> context;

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

static ComPtr<ID3DBlob> Compile(const std::string& source, const char* name, const char* profile, std::vector<D3D_SHADER_MACRO> defines)
{
	defines.push_back({ nullptr, nullptr });
	Include include;
	ComPtr<ID3DBlob> code, errors;
	const HRESULT hr = D3DCompile(source.data(), source.size(), name, defines.data(), &include, "main", profile,
		D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(hr)) {
		std::printf("FAIL %s: %s\n", name, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
		std::exit(2);
	}
	return code;
}

template <class T>
static ComPtr<ID3D11Buffer> Constant()
{
	D3D11_BUFFER_DESC desc{ (sizeof(T) + 15u) & ~15u, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
	ComPtr<ID3D11Buffer> buffer;
	Must(device->CreateBuffer(&desc, nullptr, &buffer), "constant buffer");
	return buffer;
}

struct Grass
{
	ComPtr<ID3D11VertexShader> vs;
	ComPtr<ID3D11GeometryShader> stream;
	ComPtr<ID3D11InputLayout> layout;
};

static Grass MakeGrass(bool wind)
{
	std::ifstream in(shaders / "RunGrass.hlsl", std::ios::binary);
	std::string text((std::istreambuf_iterator<char>(in)), {});
	std::vector<D3D_SHADER_MACRO> defines{ { "VSHADER", "" }, { "GRASS_LIGHTING", "" } };
	if (wind)
		defines.push_back({ "WIND", "" });
	const auto code = Compile(text, "RunGrass.hlsl", "vs_5_0", defines);
	Grass grass;
	Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &grass.vs), "vertex shader");
	const D3D11_SO_DECLARATION_ENTRY out[] = { { 0, "SV_POSITION", 0, 0, 4, 0 }, { 0, "POSITION", 1, 0, 4, 0 }, { 0, "POSITION", 2, 0, 4, 0 }, { 0, "POSITION", 4, 0, 4, 0 } };
	const UINT stride = sizeof(Out);
	Must(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(), code->GetBufferSize(), out, 4, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &grass.stream), "stream output");
	const auto F4 = DXGI_FORMAT_R32G32B32A32_FLOAT;
	const D3D11_INPUT_ELEMENT_DESC input[] = {
		{ "POSITION", 0, F4, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL", 0, F4, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "COLOR", 0, F4, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 4, F4, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 }, { "TEXCOORD", 5, F4, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 6, F4, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 }, { "TEXCOORD", 7, F4, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1 }
	};
	Must(device->CreateInputLayout(input, 8, code->GetBufferPointer(), code->GetBufferSize(), &grass.layout), "input layout");
	return grass;
}

static Grass on, off;
static ComPtr<ID3D11Buffer> cbGeometry, cb7, cb8, cbFrame, cbWind;

struct Scene
{
	Vec3 camera{ 0, 0, 100 }, previousCamera{ 0, 0, 100 };
	Vec3 cell{};                 // where the grass block's own space starts
	float cellTurn = 0;          // the block turned round, radians
	float timer = 0, previousTimer = 0;
	float vanilla = 20;          // the game's own sway
	float viewProj[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	GpuWind wind{};
};

static void Multiply(const float (&a)[16], const float (&b)[16], float (&out)[16])  // rows, column vectors
{
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c) {
			out[r * 4 + c] = 0;
			for (int k = 0; k < 4; ++k)
				out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
		}
}

static void Bind(const Scene& scene)
{
	const float c = std::cos(scene.cellTurn), s = std::sin(scene.cellTurn);
	const auto place = [&](const Vec3& camera, float (&to)[16]) {
		const float m[16] = { c, -s, 0, scene.cell.x - camera.x, s, c, 0, scene.cell.y - camera.y, 0, 0, 1, scene.cell.z - camera.z, 0, 0, 0, 1 };
		std::memcpy(to, m, sizeof(m));
	};
	PerGeometry g{};
	place(scene.camera, g.world);
	place(scene.previousCamera, g.previousWorld);
	std::memcpy(g.worldView, g.world, sizeof(g.world));
	Multiply(scene.viewProj, g.world, g.worldViewProj);
	// The game's wind blows along the world's +Y, given in the block's own space
	g.windVector[0] = s, g.windVector[1] = c, g.windVector[2] = scene.vanilla;
	g.windTimer = scene.timer, g.previousWindTimer = scene.previousTimer;
	g.alpha1 = 1e6f, g.alpha2 = 1;
	context->UpdateSubresource(cbGeometry.Get(), 0, nullptr, &g, 0, 0);
	PerFrame f{};
	f.rows[40][0] = scene.camera.x, f.rows[40][1] = scene.camera.y, f.rows[40][2] = scene.camera.z;
	context->UpdateSubresource(cbFrame.Get(), 0, nullptr, &f, 0, 0);
	context->UpdateSubresource(cbWind.Get(), 0, nullptr, &scene.wind, 0, 0);
	ID3D11Buffer* two = cbGeometry.Get();
	context->VSSetConstantBuffers(2, 1, &two);
	ID3D11Buffer* seven[] = { cb7.Get(), cb8.Get() };
	context->VSSetConstantBuffers(7, 2, seven);
	ID3D11Buffer* twelve[] = { cbFrame.Get(), cbWind.Get() };
	context->VSSetConstantBuffers(12, 2, twelve);
}

static ComPtr<ID3D11Buffer> Buffer(const void* data, std::size_t bytes, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT cpu = 0)
{
	D3D11_BUFFER_DESC desc{ static_cast<UINT>(bytes), usage, bind, cpu };
	D3D11_SUBRESOURCE_DATA init{ data };
	ComPtr<ID3D11Buffer> buffer;
	Must(device->CreateBuffer(&desc, data ? &init : nullptr, &buffer), "buffer");
	return buffer;
}

static constexpr float kHeight = 50;

// Three vertices up a stem for every place: root, middle, tip
// painted: how much of the sway the model gives its tip (its vertex colour's alpha)
static std::vector<Out> Run(const Grass& grass, const Scene& scene, const std::vector<Vec3>& roots, float painted = 1)
{
	std::vector<Vertex> vertices;
	for (const float w : { 0.0f, 0.5f, 1.0f })
		vertices.push_back({ { 0, 0, kHeight * w, 1 }, { 0, 0 }, { 0.5f, 0.5f, 1, 0 }, { 1, 1, 1, w * painted } });
	std::vector<Instance> instances;
	for (const auto& r : roots)
		instances.push_back({ { r.x, r.y, r.z, 1 }, { 1, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 0, 0, 0 } });
	const auto vb = Buffer(vertices.data(), vertices.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);
	const auto ib = Buffer(instances.data(), instances.size() * sizeof(Instance), D3D11_BIND_VERTEX_BUFFER);
	const std::size_t bytes = roots.size() * 3 * sizeof(Out);
	const auto so = Buffer(nullptr, bytes, D3D11_BIND_STREAM_OUTPUT);
	const auto read = Buffer(nullptr, bytes, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
	Bind(scene);
	ID3D11Buffer* buffers[] = { vb.Get(), ib.Get() };
	const UINT strides[] = { sizeof(Vertex), sizeof(Instance) }, offsets[] = { 0, 0 };
	context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
	context->IASetInputLayout(grass.layout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
	context->VSSetShader(grass.vs.Get(), nullptr, 0);
	context->GSSetShader(grass.stream.Get(), nullptr, 0);
	context->PSSetShader(nullptr, nullptr, 0);
	const UINT zero = 0;
	context->SOSetTargets(1, so.GetAddressOf(), &zero);
	context->DrawInstanced(3, static_cast<UINT>(instances.size()), 0, 0);
	context->SOSetTargets(0, nullptr, nullptr);
	context->GSSetShader(nullptr, nullptr, 0);
	context->CopyResource(read.Get(), so.Get());
	D3D11_MAPPED_SUBRESOURCE mapped{};
	Must(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped), "read back");
	std::vector<Out> out(roots.size() * 3);
	std::memcpy(out.data(), mapped.pData, bytes);
	context->Unmap(read.Get(), 0);
	return out;
}

static double Distance(const float (&a)[4], const float (&b)[4])
{
	return std::sqrt(std::pow(a[0] - b[0], 2) + std::pow(a[1] - b[1], 2) + std::pow(a[2] - b[2], 2));
}
static bool Finite(const std::vector<Out>& out)
{
	for (const auto& o : out)
		for (int i = 0; i < 4; ++i)
			if (!std::isfinite(o.clip[i]) || !std::isfinite(o.world[i]) || !std::isfinite(o.previous[i]) || !std::isfinite(o.normal[i]))
				return false;
	return true;
}
static std::vector<Vec3> Square(int side, float step, Vec3 centre = {})
{
	std::vector<Vec3> roots;
	for (int y = 0; y < side; ++y)
		for (int x = 0; x < side; ++x)
			roots.push_back({ centre.x + (x - side / 2) * step, centre.y + (y - side / 2) * step, centre.z });
	return roots;
}

// Runs a_frames frames and hands each one's shader output over
static void Play(Field& field, Scene& scene, const std::vector<Vec3>& roots, int a_frames, const std::function<void(int, const std::vector<Out>&)>& a_each,
	const std::function<void(int)>& a_before = {}, float dt = 1 / 60.0f)
{
	for (int i = 0; i < a_frames; ++i) {
		if (a_before)
			a_before(i);
		scene.previousTimer = scene.timer;
		scene.timer += dt;
		field.Step(dt);
		field.Fill(scene.wind, scene.camera);
		a_each(i, Run(on, scene, roots));
		scene.previousCamera = scene.camera;
	}
}

static void Perspective(Scene& scene, float yaw, float pitch, float fov, float aspect);

static void Tests()
{
	const auto roots = Square(41, 60);
	{
		Field field;
		field.SetWeather(0, kPi / 2);
		field.Step(1 / 60.0f);
		Scene scene;
		scene.timer = 3, scene.previousTimer = 2.98f;
		field.Fill(scene.wind, scene.camera);
		const auto a = Run(on, scene, roots), b = Run(off, scene, roots);
		double worst = 0, sway = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			worst = std::max({ worst, Distance(a[i].world, b[i].world), Distance(a[i].previous, b[i].previous), Distance(a[i].normal, b[i].normal) });
			sway = std::max(sway, std::abs(static_cast<double>(b[i].world[1]) - (roots[i / 3].y)));
		}
		Check(worst < 1e-3, "no wind and no gust: the grass is the game's own", worst, 1e-3);
		Check(sway > 1, "(and the game's own sway was really there)", sway, 1);
	}
	{
		Field field;
		field.SetWeather(1, 0.7f);
		Scene scene;
		double root = 0, low = 1e9, most = 0, covered = 0, leanX = 0, leanY = 0, normal = 0;
		int samples = 0;
		scene.vanilla = 0;
		const auto ground = Square(61, 100);
		Play(field, scene, ground, 90, [&](int, const std::vector<Out>& out) {
			for (std::size_t i = 0; i < ground.size(); ++i) {
				const auto &r = out[i * 3], &tip = out[i * 3 + 2];
				const float want[4] = { ground[i].x, ground[i].y, ground[i].z - 100, 0 };
				root = std::max(root, Distance(r.world, want));
				const double dx = tip.world[0] - r.world[0], dy = tip.world[1] - r.world[1], dz = tip.world[2] - r.world[2];
				low = std::min(low, dz);
				const double angle = std::atan2(std::hypot(dx, dy), dz);
				most = std::max(most, angle);
				covered += angle > 0.5;
				leanX += dx, leanY += dy;
				normal = std::max(normal, std::abs(1.0 - std::sqrt(tip.normal[0] * tip.normal[0] + tip.normal[1] * tip.normal[1] + tip.normal[2] * tip.normal[2])));
				++samples;
			}
		});
		Check(root < 0.01, "storm: a root never moves", root, 0.01);
		Check(most <= 1.311 && low > 0, "storm: no stem leans past 75 degrees or into the ground", most * 180 / kPi, 75.1);
		Check(std::abs(std::atan2(leanY, leanX) - 0.7) < 0.02, "storm: grass leans where the wind blows to", std::atan2(leanY, leanX), 0.7);
		Check(covered / samples > 0.3 && covered / samples < 0.95, "storm: gusts and gaps between them (share leaning over 29 degrees)", covered / samples, 0.95);
		Check(normal < 1e-3, "storm: normals keep their length", normal, 1e-3);
	}
	{  // The gust over somebody's cloak (ClothWind.h, on the processor) is the one over the grass at their feet (the shader)
		Field field;
		field.SetWeather(0.55f, 0.7f);
		Scene scene;
		scene.vanilla = 0;
		scene.camera = scene.previousCamera = { 20900, -46800, -3400 };
		const auto ground = Square(41, 60, { 21000, -47000, -3500 });
		double x = 0, y = 0, xx = 0, yy = 0, xy = 0;
		int samples = 0;
		Play(field, scene, ground, 120, [&](int i, const std::vector<Out>& out) {
			if (i % 20)
				return;
			for (std::size_t j = 0; j < ground.size(); ++j) {
				const auto &r = out[j * 3], &tip = out[j * 3 + 2];
				const double lean = std::atan2(std::hypot(tip.world[0] - r.world[0], tip.world[1] - r.world[1]), tip.world[2] - r.world[2]);
				const double gust = ClothGust(scene.wind, ground[j].x - scene.wind.windOrigin[0], ground[j].y - scene.wind.windOrigin[1]);
				x += gust, y += lean, xx += gust * gust, yy += lean * lean, xy += gust * lean;
				++samples;
			}
		});
		const double together = (samples * xy - x * y) / std::sqrt((samples * xx - x * x) * (samples * yy - y * y));
		Check(together > 0.9, "storm: a cloak is in the very gust that leans the grass beside it (1: always)", together, 0.9);
	}
	// Motion: what the shader calls last frame is what it drew last frame, and nothing jumps. One case with a flying
	// camera, far from the world's middle; one with a wind that turns round; one with every kind of gust.
	const auto steady = [&](const char* name, Field& field, Scene& scene, const std::vector<Vec3>& places, int frames, double previousLimit, double jumpLimit,
							const std::function<void(int)>& before, float dt = 1 / 60.0f) {
		std::vector<Out> last;
		Vec3 lastCamera;
		double previous = 0, jump = 0, moved = 0;
		bool finite = true;
		int worstFrame = 0;
		Play(field, scene, places, frames, [&](int frame, const std::vector<Out>& out) {
			finite = finite && Finite(out);
			if (!last.empty()) {
				for (std::size_t i = 0; i < out.size(); ++i) {
					previous = std::max(previous, Distance(out[i].previous, last[i].world));
					const float now[4] = { out[i].world[0] + scene.camera.x, out[i].world[1] + scene.camera.y, out[i].world[2] + scene.camera.z, 0 };
					const float was[4] = { last[i].world[0] + lastCamera.x, last[i].world[1] + lastCamera.y, last[i].world[2] + lastCamera.z, 0 };
					const double d = Distance(now, was);
					if (d > jump)
						jump = d, worstFrame = frame;
					moved = std::max(moved, d);
				}
			}
			last = out;
			lastCamera = scene.camera;
		}, before, dt);
		char text[200];
		std::snprintf(text, sizeof(text), "%s: every number is a number", name);
		Check(finite, text);
		std::snprintf(text, sizeof(text), "%s: last frame's place is where it was drawn last frame", name);
		Check(previous < previousLimit, text, previous, previousLimit);
		std::snprintf(text, sizeof(text), "%s: nothing jumps between two frames (worst at frame %d)", name, worstFrame);
		Check(jump < jumpLimit && moved > 0.05, text, jump, jumpLimit);
	};
	{
		Field field;
		field.SetWeather(1, 2);
		Scene scene;
		scene.vanilla = 0;
		const Vec3 edge{ -187000, 94000, 3000 };
		scene.cell = edge;
		scene.camera = scene.previousCamera = { edge.x, edge.y, edge.z + 100 };
		steady("storm, camera flying, edge of the world", field, scene, Square(31, 80), 200, 0.35, 6, [&](int) { scene.camera.x += 12, scene.camera.y -= 7; });
	}
	{
		Field field;
		field.SetWeather(1, 0);
		Scene scene;
		scene.vanilla = 0;
		steady("the wind turns round", field, scene, roots, 400, 0.35, 6, [&](int i) { field.SetWeather(i < 60 ? 1.0f : 0.6f, i < 60 ? 0.0f : 3.0f); });
	}
	{
		Field field;
		field.SetWeather(1, 0);
		Scene scene;
		scene.vanilla = 0;
		field.Step(0);
		for (int i = 0; i < 40000; ++i)  // long enough for every offset to pass its seam
			field.Step(1 / 60.0f);
		steady("after eleven minutes", field, scene, roots, 60, 0.35, 6, {});
	}
	{  // Chris, 23/12/2026: "not moving the grass as drastically as the promo video showed". Players' grass is painted 0.2 to 0.5 at its tips
		Field field;
		field.SetWeather(0, 0);
		Scene scene;
		scene.vanilla = 0;
		field.Add(ConeGust({ 0, 0, 100 }, { 0, 1, 0 }, 10000, 1500, 15));  // the third word as its record has it
		const std::vector<Vec3> places{ { 0, 150, 0 }, { 0, 800, 0 }, { 340, 730, 0 }, { -340, 730, 0 }, { 0, -400, 0 } };
		const auto tilt = [&](const std::vector<Out>& out, std::size_t i) -> double {
			const auto &r = out[i * 3], &tip = out[i * 3 + 2];
			return std::atan2(std::hypot(tip.world[0] - r.world[0], tip.world[1] - r.world[1]), tip.world[2] - r.world[2]) * 180 / kPi;
		};
		double flat[5]{}, litter = 0, down = 0, later = 0;
		for (int i = 0; i < 260; ++i) {
			field.Step(1 / 60.0f);
			field.Fill(scene.wind, scene.camera);
			const auto grass = Run(on, scene, places, 0.35f), low = Run(on, scene, places, 0);
			for (std::size_t p = 0; p < places.size(); ++p) {
				flat[p] = std::max(flat[p], tilt(grass, p));
				litter = std::max(litter, tilt(low, p));
			}
			down += tilt(grass, 1) > 30 ? 1 / 60.0 : 0;
			if (i > 230)
				later = std::max(later, tilt(grass, 1));
		}
		Check(flat[0] > 40 && flat[1] > 55, "a full shout lays the players' own grass down (degrees, 800 units ahead)", flat[1], 55);
		Check(flat[2] > 35 && flat[3] > 35, "...in a wide swathe, not a line (25 degrees to a side)", std::min(flat[2], flat[3]), 35);
		Check(down > 0.45 && down < 1.2, "...long enough to be seen (seconds over 30 degrees)", down, 0.45);
		Check(later < 2, "...and it stands again within four seconds", later, 2);
		Check(flat[4] < 1, "...none of it behind the shouter", flat[4], 1);
		Check(litter < 0.01, "what its model holds still, litter and low flowers, stays still", litter);
	}
	const struct
	{
		const char* name;
		Gust gust;
	} gusts[] = {
		{ "a shout", ConeGust({ 0, 0, 100 }, { 0, 1, 0 }, 2800, 2100, 10) },
		{ "a small shout at one's own feet", ConeGust({ 0, 0, 60 }, { 0, 0, -1 }, 1000, 1500, 0) },
		{ "an explosion on a stem", BlastGust({ 0, 0, 0 }, 600) },
		{ "a wing beat right above", WingBeat({ 0, 0, 500 }, { 0, 900, 0 }) },
		{ "a heavy landing", Landing({ 0, 0, 0 }, true) },
	};
	for (const auto& test : gusts) {
		Field field;
		field.SetWeather(0, 0);
		Scene scene;
		scene.vanilla = 0;
		field.Add(test.gust);
		const int frames = static_cast<int>((test.gust.range / test.gust.speed + kWaveTail) * 60) + 4;
		steady(test.name, field, scene, roots, frames, 0.05, 32, {});
		Check(field.Waves() == 0 && field.Used() == 0, "  and it ends", static_cast<double>(field.Waves()), 0);
		const auto after = Run(on, scene, roots), still = Run(off, scene, roots);
		double left = 0;
		for (std::size_t i = 0; i < after.size(); ++i)
			left = std::max(left, Distance(after[i].world, still[i].world));
		Check(left < 1e-3, "  and leaves the grass standing", left, 1e-3);
		// Where it reaches, frozen in the middle of its life: strong inside, nothing past its range
		Field frozen;
		frozen.SetWeather(0, 0);
		frozen.Add(test.gust);
		double inside = 0, outside = 0;
		auto wide = Square(81, 120);
		for (const auto& close : Square(21, 15))
			wide.push_back(close);
		Play(frozen, scene, wide, frames, [&](int, const std::vector<Out>& out) {
			for (std::size_t i = 0; i < wide.size(); ++i) {
				const double moved = std::hypot(out[i * 3 + 2].world[0] - out[i * 3].world[0], out[i * 3 + 2].world[1] - out[i * 3].world[1]);
				const double away = std::hypot(wide[i].x - test.gust.origin.x, wide[i].y - test.gust.origin.y);
				(away > test.gust.range ? outside : inside) = std::max(away > test.gust.range ? outside : inside, moved);
			}
		});
		Check(inside > 5, "  it moves the grass it reaches", inside, 5);
		Check(outside == 0, "  and none past its range", outside, 0);
	}
	{
		Field field;
		field.SetWeather(0, 0);
		Scene scene;
		scene.vanilla = 0;
		steady("a dragon flying over", field, scene, roots, 360, 0.05, 12, [&](int i) {
			if (i < 180)
				field.SetFlow(7, { 0, -2700 + i * 30.0f, 450 }, { 0, 1800, 0 });
		});
		Check(field.Flows() == 0, "  its wind dies when it is gone", static_cast<double>(field.Flows()), 0);
	}
	{
		Field field;
		field.SetWeather(1, 0);
		Scene scene;
		scene.vanilla = 0;
		field.Add(Landing({ 12000, 0, 0 }, true));
		field.Step(0.05f);
		field.Fill(scene.wind, scene.camera);
		std::vector<Vec3> beyond;
		for (int i = 0; i < 400; ++i)
			beyond.push_back({ 10300 + i * 20.0f, i * 3.0f, 0 });
		const auto a = Run(on, scene, beyond), b = Run(off, scene, beyond);
		double worst = 0;
		for (std::size_t i = 0; i < a.size(); ++i)
			worst = std::max(worst, Distance(a[i].world, b[i].world));
		Check(worst == 0, "far grass stands still, in a storm and beside a landing", worst, 0);
	}
	{
		// What the server's file can cut
		const auto differ = [&](const std::function<void(Tuning&)>& a_cut, float a_from) {
			std::vector<Out> out[2];
			std::vector<Vec3> roots;
			for (int i = 0; i < 400; ++i)
				roots.push_back({ a_from + i * 3.0f, i * 1.0f, 0 });
			for (int cut = 0; cut < 2; ++cut) {
				Field field;
				if (cut)
					a_cut(field.tuning);
				field.SetWeather(0.8f, 0);
				field.Step(0.05f);
				Scene scene;
				field.Fill(scene.wind, scene.camera);
				out[cut] = Run(on, scene, roots);
			}
			double most = 0;
			for (std::size_t i = 0; i < out[0].size(); ++i)
				most = std::max(most, Distance(out[0][i].world, out[1][i].world));
			return most;
		};
		const auto reach = [](Tuning& a) { a.reach = 2000; };
		const double far_away = differ(reach, 3400), close = differ(reach, 300);
		Check(far_away > 5 && close == 0, "a shorter reach stills the far grass and leaves the near as it was", close, 0);
		const double ripples = differ([](Tuning& a) { a.fineShare = 0; }, 300);
		Check(ripples > 0.5 && ripples < 40, "without the fine gusts the broad ones are still there", ripples, 40);
	}
	{
		Field field;
		field.SetWeather(1, 0.5f);
		Scene scene;
		scene.vanilla = 0;
		field.Add(BlastGust({ 100, 0, 0 }, 600));
		for (int i = 0; i < 20; ++i)
			field.Step(1 / 60.0f), field.Fill(scene.wind, scene.camera);
		field.Step(0);
		field.Fill(scene.wind, scene.camera);
		double worst = 0;
		for (const auto& o : Run(on, scene, roots))
			worst = std::max(worst, Distance(o.world, o.previous));
		Check(worst < 1e-3, "the game stands still: so does the grass", worst, 1e-3);
		// The same moment from another camera, and in a block of grass that is turned round
		const auto here = Run(on, scene, roots);
		Scene other = scene;
		other.camera = other.previousCamera = { 900, -700, 400 };
		field.Fill(other.wind, other.camera);
		const auto there = Run(on, other, roots);
		double camera = 0;
		for (std::size_t i = 0; i < here.size(); ++i) {
			const float a[4] = { here[i].world[0] + scene.camera.x, here[i].world[1] + scene.camera.y, here[i].world[2] + scene.camera.z, 0 };
			const float b[4] = { there[i].world[0] + other.camera.x, there[i].world[1] + other.camera.y, there[i].world[2] + other.camera.z, 0 };
			camera = std::max(camera, Distance(a, b));
		}
		Check(camera < 0.02, "the wind belongs to the world, not to the camera", camera, 0.02);
		Scene stale = scene;  // drawn for a camera that has moved on since the buffer was filled
		stale.camera = stale.previousCamera = { 60, 25, 130 };
		const auto later = Run(on, stale, roots);
		camera = 0;
		for (std::size_t i = 0; i < here.size(); ++i) {
			const float a[4] = { here[i].world[0] + scene.camera.x, here[i].world[1] + scene.camera.y, here[i].world[2] + scene.camera.z, 0 };
			const float b[4] = { later[i].world[0] + stale.camera.x, later[i].world[1] + stale.camera.y, later[i].world[2] + stale.camera.z, 0 };
			camera = std::max(camera, Distance(a, b));
		}
		Check(camera < 0.02, "  also when the camera moved after the buffer was filled", camera, 0.02);
		Scene turned = scene;
		turned.cellTurn = 1.1f;
		std::vector<Vec3> same;
		for (const auto& r : roots)
			same.push_back({ r.x * std::cos(1.1f) + r.y * std::sin(1.1f), -r.x * std::sin(1.1f) + r.y * std::cos(1.1f), r.z });
		const auto round = Run(on, turned, same);
		double turn = 0;
		for (std::size_t i = 2; i < here.size(); i += 3) {
			// A tuft's own stiffness goes by its place in its block, so compare the way it leans, not how far
			const double ax = here[i].world[0] - here[i - 2].world[0], ay = here[i].world[1] - here[i - 2].world[1];
			const double bx = round[i].world[0] - round[i - 2].world[0], by = round[i].world[1] - round[i - 2].world[1];
			if (std::hypot(ax, ay) > 5)
				turn = std::max(turn, std::abs(std::remainder(std::atan2(ay, ax) - std::atan2(by, bx), 2.0 * kPi)));
		}
		Check(turn < 0.12, "a turned block of grass leans the same way in the world", turn, 0.12);
	}
	{
		Field field;
		field.SetWeather(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity());
		const float bad = std::numeric_limits<float>::quiet_NaN();
		field.Add(ConeGust({ bad, 0, 0 }, { 0, 0, 0 }, bad, bad, bad));
		field.Add(BlastGust({ 0, 0, bad }, bad));
		field.SetFlow(1, { bad, 0, 0 }, { 0, 0, 0 });
		field.Step(bad);
		Check(field.Waves() == 0 && field.Flows() == 0 && field.Wind() == 0, "broken numbers from the game are not taken in");
		field.Add(ConeGust({}, {}, bad, bad, bad));
		for (int i = 0; i < 40; ++i)
			field.Add(BlastGust({ i * 10.0f, 0, 0 }, 100.0f + i));
		field.SetFlow(1, { 0, 0, 300 }, { 0, 2000, 0 });
		field.SetFlow(2, { 0, 100, 300 }, { 0, 2000, 0 });
		field.Step(0.016f);
		Scene scene;
		field.Fill(scene.wind, scene.camera);
		Check(field.Waves() <= kMaxWaves && field.Used() == kMaxSources, "forty gusts at once: eight go to the shader", static_cast<double>(field.Used()), kMaxSources);
		Check(Finite(Run(on, scene, roots)), "  and every number is a number");
		field.SetFlow(3, { 0, 0, 300 }, { 0, 0, 0 });
		field.Step(5000);
		field.Fill(scene.wind, scene.camera);
		Check(Finite(Run(on, scene, roots)), "a five thousand second frame does no harm");
	}
}

// Leaves: the depth pass (Utility.hlsl) and the lit pass (Lighting.hlsl) must put every vertex on the very same spot, or
// the crowns flicker
static void TreeTests()
{
	struct Leaf
	{
		float position[4], uv[2], normal[4], bitangent[4], color[4];
	};
	const auto make = [](const char* file, std::vector<D3D_SHADER_MACRO> defines, bool world, Grass& to) {
		std::ifstream in(shaders / file, std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(in)), {});
		const auto code = Compile(text, file, "vs_5_0", defines);
		Must(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &to.vs), file);
		const D3D11_SO_DECLARATION_ENTRY out[] = { { 0, "SV_POSITION", 0, 0, 4, 0 }, { 0, "POSITION", 1, 0, 4, 0 }, { 0, "POSITION", 2, 0, 4, 0 } };
		const UINT stride = world ? 48 : 16;
		Must(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(), code->GetBufferSize(), out, world ? 3 : 1, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &to.stream), file);
		const auto F4 = DXGI_FORMAT_R32G32B32A32_FLOAT;
		const D3D11_INPUT_ELEMENT_DESC input[] = { { "POSITION", 0, F4, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "NORMAL", 0, F4, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "BINORMAL", 0, F4, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "COLOR", 0, F4, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
		Must(device->CreateInputLayout(input, 5, code->GetBufferPointer(), code->GetBufferSize(), &to.layout), file);
	};
	Grass lit, plain, depthPass, plainDepth;
	make("Lighting.hlsl", { { "VSHADER", "" }, { "VC", "" }, { "TREE_ANIM", "" }, { "DEFERRED", "" }, { "WIND", "" } }, true, lit);
	make("Lighting.hlsl", { { "VSHADER", "" }, { "VC", "" }, { "TREE_ANIM", "" }, { "DEFERRED", "" } }, true, plain);
	make("Utility.hlsl", { { "VSHADER", "" }, { "VC", "" }, { "NORMALS", "" }, { "TEXTURE", "" }, { "TREE_ANIM", "" }, { "RENDER_DEPTH", "" }, { "ALPHA_TEST", "" }, { "WIND", "" } }, false, depthPass);
	make("Utility.hlsl", { { "VSHADER", "" }, { "VC", "" }, { "NORMALS", "" }, { "TEXTURE", "" }, { "TREE_ANIM", "" }, { "RENDER_DEPTH", "" }, { "ALPHA_TEST", "" } }, false, plainDepth);

	std::vector<Leaf> leaves;
	unsigned seed = 7;
	const auto random = [&] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
	for (int i = 0; i < 4000; ++i)
		leaves.push_back({ { random() * 400 - 200, random() * 400 - 200, 200 + random() * 500, 0.5f }, { random(), random() }, { random(), random(), random(), 0.5f }, { random(), random(), random(), 0.5f },
			{ 1, 1, 1, i % 4 == 0 ? 0 : random() } });
	const auto vb = Buffer(leaves.data(), leaves.size() * sizeof(Leaf), D3D11_BIND_VERTEX_BUFFER);
	const auto cb2 = Constant<float[16][4]>();
	const auto run = [&](const Grass& shader, bool world) {
		const std::size_t bytes = leaves.size() * (world ? 48 : 16);
		const auto so = Buffer(nullptr, bytes, D3D11_BIND_STREAM_OUTPUT);
		const auto read = Buffer(nullptr, bytes, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
		const UINT stride = sizeof(Leaf), zero = 0;
		context->IASetVertexBuffers(0, 1, vb.GetAddressOf(), &stride, &zero);
		context->IASetInputLayout(shader.layout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
		context->VSSetShader(shader.vs.Get(), nullptr, 0);
		context->GSSetShader(shader.stream.Get(), nullptr, 0);
		context->SOSetTargets(1, so.GetAddressOf(), &zero);
		context->Draw(static_cast<UINT>(leaves.size()), 0);
		context->SOSetTargets(0, nullptr, nullptr);
		context->GSSetShader(nullptr, nullptr, 0);
		context->CopyResource(read.Get(), so.Get());
		D3D11_MAPPED_SUBRESOURCE mapped{};
		Must(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped), "read leaves");
		std::vector<float> out(bytes / 4);
		std::memcpy(out.data(), mapped.pData, bytes);
		context->Unmap(read.Get(), 0);
		return out;
	};

	const Vec3 camera{ 45210.3f, -88120.7f, 3300.2f };
	Scene view;
	Perspective(view, 0.4f, 0.1f, 1.1f, 2);
	PerFrame frame{};
	std::memcpy(frame.rows[8], view.viewProj, sizeof(view.viewProj));
	frame.rows[40][0] = camera.x, frame.rows[40][1] = camera.y, frame.rows[40][2] = camera.z;
	context->UpdateSubresource(cbFrame.Get(), 0, nullptr, &frame, 0, 0);
	Field field;
	field.SetWeather(0.9f, 2.2f);
	const float turn = 0.8f, scale = 1.17f, c = std::cos(turn) * scale, s = std::sin(turn) * scale;
	const Vec3 tree{ camera.x + 700, camera.y + 1500, camera.z - 250 };
	field.Add(Landing({ tree.x - 400, tree.y, tree.z }, true));
	const float world[12] = { c, -s, 0, tree.x - camera.x, s, c, 0, tree.y - camera.y, 0, 0, scale, tree.z - camera.z };
	// The sun's shadow maps are drawn from a camera of their own, far back along the sun: World and c40 are then that one's
	const Vec3 sun{ camera.x - 9000, camera.y + 6000, camera.z + 10500 };
	double shadow = 0, treesOff = 0;
	int different = 0;
	double most = 0, previous = 0, stem = 0, plainPrevious = 0;
	int worst = 0;
	std::vector<float> last, lastPlain;
	bool plainSame = true;
	for (int i = 0; i < 90; ++i) {
		field.Step(1 / 60.0f);
		GpuWind wind;
		field.Fill(wind, camera);
		context->UpdateSubresource(cbWind.Get(), 0, nullptr, &wind, 0, 0);
		ID3D11Buffer* twelve[] = { cbFrame.Get(), cbWind.Get() };
		context->VSSetConstantBuffers(12, 2, twelve);
		context->VSSetConstantBuffers(2, 1, cb2.GetAddressOf());
		const float time = 100 + i / 60.0f, before = time - 1 / 60.0f;
		float g[16][4]{};
		std::memcpy(g[0], world, sizeof(world));
		std::memcpy(g[3], world, sizeof(world));
		const float tp[4] = { time, 1.3f, 4, 2 };
		std::memcpy(g[8], tp, sizeof(tp));
		g[9][0] = time, g[9][1] = before;
		context->UpdateSubresource(cb2.Get(), 0, nullptr, g, 0, 0);
		const auto a = run(lit, true), a0 = run(plain, true);
		std::memset(g, 0, sizeof(g));
		std::memcpy(g[1], world, sizeof(world));
		g[4][3] = 1;
		std::memcpy(g[7], tp, sizeof(tp));
		context->UpdateSubresource(cb2.Get(), 0, nullptr, g, 0, 0);
		const auto b = run(depthPass, false), b0 = run(plainDepth, false);
		{
			PerFrame fromSun{};
			for (int row = 0; row < 4; ++row)
				fromSun.rows[8 + row][row] = 1;  // what comes out is the place itself, from the sun's camera
			fromSun.rows[40][0] = sun.x, fromSun.rows[40][1] = sun.y, fromSun.rows[40][2] = sun.z;
			context->UpdateSubresource(cbFrame.Get(), 0, nullptr, &fromSun, 0, 0);
			g[1][3] = tree.x - sun.x, g[2][3] = tree.y - sun.y, g[3][3] = tree.z - sun.z;
			context->UpdateSubresource(cb2.Get(), 0, nullptr, g, 0, 0);
			const auto dark = run(depthPass, false);
			for (std::size_t v = 0; v < leaves.size(); ++v)
				shadow = std::max(shadow, static_cast<double>(std::hypot(std::hypot(dark[v * 4] + (sun.x - camera.x) - a[v * 12 + 4], dark[v * 4 + 1] + (sun.y - camera.y) - a[v * 12 + 5]), dark[v * 4 + 2] + (sun.z - camera.z) - a[v * 12 + 6])));
			context->UpdateSubresource(cbFrame.Get(), 0, nullptr, &frame, 0, 0);
		}
		for (std::size_t v = 0; v < leaves.size(); ++v) {
			different += std::memcmp(&a[v * 12], &b[v * 4], 16) != 0;
			plainSame = plainSame && std::memcmp(&a0[v * 12], &b0[v * 4], 16) == 0;
			const double moved = std::sqrt(std::pow(a[v * 12 + 4] - a0[v * 12 + 4], 2) + std::pow(a[v * 12 + 5] - a0[v * 12 + 5], 2) + std::pow(a[v * 12 + 6] - a0[v * 12 + 6], 2));
			(leaves[v].color[3] == 0 ? stem : most) = std::max(leaves[v].color[3] == 0 ? stem : most, moved);
			const auto away = [&](const std::vector<float>& now, const std::vector<float>& was) {
				return static_cast<double>(std::hypot(std::hypot(now[v * 12 + 8] - was[v * 12 + 4], now[v * 12 + 9] - was[v * 12 + 5]), now[v * 12 + 10] - was[v * 12 + 6]));
			};
			if (!last.empty()) {
				if (away(a, last) > previous)
					previous = away(a, last), worst = i;
				plainPrevious = std::max(plainPrevious, away(a0, lastPlain));
			}
		}
		if (i == 60) {  // Trees=0 in the server's file: the game's own rustle and nothing else
			field.tuning.leaves = false;
			field.Fill(wind, camera);
			field.tuning.leaves = true;
			context->UpdateSubresource(cbWind.Get(), 0, nullptr, &wind, 0, 0);
			std::memset(g, 0, sizeof(g));
			std::memcpy(g[0], world, sizeof(world));
			std::memcpy(g[3], world, sizeof(world));
			std::memcpy(g[8], tp, sizeof(tp));
			g[9][0] = time, g[9][1] = before;
			context->UpdateSubresource(cb2.Get(), 0, nullptr, g, 0, 0);
			const auto still = run(lit, true);
			for (std::size_t v = 0; v < leaves.size(); ++v)
				treesOff = std::max(treesOff, static_cast<double>(std::hypot(std::hypot(still[v * 12 + 4] - a0[v * 12 + 4], still[v * 12 + 5] - a0[v * 12 + 5]), still[v * 12 + 6] - a0[v * 12 + 6])));
		}
		last = a;
		lastPlain = a0;
	}
	std::printf("     (without wind the game's two passes %s to the bit)\n", plainSame ? "agree" : "do not agree");
	Check(different == 0, "leaves: the depth pass and the lit pass agree to the bit", different, 0);
	Check(shadow < 0.05, "leaves: the sun's shadow map has the crown where it is lit", shadow, 0.05);
	Check(most > 4 && most < 45, "leaves: a storm and a landing move them, within reason", most, 45);
	Check(treesOff < 1e-3, "leaves: with trees switched off they only rustle as the game has them", treesOff, 1e-3);
	Check(stem == 0, "leaves: what the tree's maker held still stays still", stem, 0);
	std::printf("     (frame %d is the worst for last frame's place; without wind %.5g)\n", worst, plainPrevious);
	Check(previous < 0.1, "leaves: last frame's place is where they were drawn last frame", previous, 0.1);
}

// ---- Pictures: a field of tufts drawn with the real vertex shader ----

// The weather's gusts on the clock every game has (Field::SetShared): the same place in all of them, however long each has run
static void SharedTests()
{
	constexpr double kStart = 1.7981e9;  // seconds since 1970
	struct Turn
	{
		double at;
		float speed, angle, lasts;
	};
	// A clear day, rain from another side, a storm, clear again: changes of 36 seconds, 5 and 15 minutes
	const Turn turns[] = { { kStart - 5000, 0.31f, 0.4f, 0 }, { kStart + 300, 0.6f, 2.9f, 36 }, { kStart + 1500, 1, -2.2f, 300 }, { kStart + 2700, 0.31f, 1.2f, 900 } };
	const auto weather = [&](double t) {
		std::size_t i = std::size(turns) - 1;
		while (i > 0 && t < turns[i].at)
			--i;
		const auto &now = turns[i], &before = turns[i ? i - 1 : 0];
		return SharedWeather{ now.speed, now.angle, before.speed, before.angle, now.lasts, now.at, t };
	};
	// As the sky hands it to Wind.cpp: the speed goes over with the change, the angle turns as it begins
	const auto run = [&](Field& field, double t, float seconds) {
		const auto w = weather(t);
		const float share = w.lasts > 0 ? std::min(static_cast<float>((t - w.began) / w.lasts), 1.0f) : 1.0f;
		field.SetWeather(w.speedBefore + (w.speed - w.speedBefore) * share, w.angle);
		field.SetShared(w);
		field.Step(seconds);
	};
	const auto apart = [](Field& a, Field& b, const Vec3& camera) {
		GpuWind x, y;
		a.Fill(x, camera), b.Fill(y, camera);
		double most = 0;
		for (int i = 0; i < 4; ++i) {
			const double d = static_cast<double>(x.gustOffset[i]) - y.gustOffset[i];
			most = std::max(most, std::fabs(d - std::round(d / 256) * 256) * (i < 2 ? 409 : 155));
		}
		return most;
	};
	// One since the start at 60 frames a second; one at 37 that joins in the middle of the second change; one that ran half an hour by itself
	// first, and one whose clock is 80 ms off
	Field one, joined, alone, late;
	for (int i = 0; i < 60 * 1800; ++i) {
		alone.SetWeather(0.7f, 1);
		alone.Step(1 / 60.0f);
	}
	double joinedAt = kStart + 1650, joinedTime = joinedAt, worst = 0, worstLate = 0, worstJoined = 0, fastest = 0, met = 0;
	const Vec3 camera{ 12000, -34000, 900 };
	for (int i = 0; i < 60 * 4000; ++i) {
		const double t = kStart + i / 60.0;
		GpuWind was, is;
		one.Fill(was, camera);
		run(one, t, 1 / 60.0f);
		one.Fill(is, camera);
		if (i)
			fastest = std::max(fastest, std::hypot(is.gustStep[0], is.gustStep[1]) * 409.0 * 60);
		run(alone, t, 1 / 60.0f);
		run(late, t + 0.08, 1 / 60.0f);
		while (joinedTime <= t) {
			run(joined, joinedTime, 1 / 37.0f);
			joinedTime += 1 / 37.0;
		}
		if (apart(one, alone, camera) > 5 && i > 0)
			met = i / 60.0;
		worstLate = std::max(worstLate, apart(one, late, camera));
		if (t > joinedAt)
			worstJoined = std::max(worstJoined, apart(one, joined, camera));
		// The place is the clock's alone, not what this game has added up
		Field fresh;
		if (i % 600 == 0) {
			run(fresh, t, 1 / 60.0f);
			worst = std::max(worst, apart(one, fresh, camera));
		}
	}
	Check(worst < 1, "a game that has run for an hour and one that just came: the gusts are at the same place (units apart)", worst, 1);
	Check(worstJoined < 12, "another frame rate, joined in the middle of a change", worstJoined, 12);
	Check(worstLate < 40, "a clock 80 ms off is a step off, no more", worstLate, 40);
	Check(met < 300, "one that ran by itself is there after (seconds)", met, 300);
	Check(fastest < 268 + 300 + 5, "and the pattern never jumps on the way: units a second at the most", fastest, 573);

	Field still;
	run(still, kStart, 1 / 60.0f);
	GpuWind before, after;
	still.Fill(before, camera);
	run(still, kStart + 30, 0);
	still.Fill(after, camera);
	Check(!std::memcmp(before.gustOffset, after.gustOffset, sizeof(before.gustOffset)) && after.gustStep[0] == 0 && after.gustStep[3] == 0,
		"a game that stands still stands still");

	// Not told, or told nonsense: exactly as without it
	Field plain, nonsense;
	auto wrong = weather(kStart);
	wrong.seconds = std::numeric_limits<double>::quiet_NaN();
	bool same = true;
	for (int i = 0; i < 600; ++i) {
		for (Field* field : { &plain, &nonsense })
			field->SetWeather(0.5f, 1);
		nonsense.SetShared(wrong);
		plain.Step(1 / 60.0f), nonsense.Step(1 / 60.0f);
		same = same && apart(plain, nonsense, camera) == 0;
	}
	Check(same, "a clock that is no number counts as none");
}

static void Perspective(Scene& scene, float yaw, float pitch, float fov, float aspect)
{
	const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
	const float forward[3] = { sy * cp, cy * cp, sp }, right[3] = { cy, -sy, 0 }, up[3] = { -sy * sp, -cy * sp, cp };
	const float n = 10, f = 40000, h = 1 / std::tan(fov / 2), q = f / (f - n);
	const float m[16] = { right[0] * h / aspect, right[1] * h / aspect, right[2] * h / aspect, 0, up[0] * h, up[1] * h, up[2] * h, 0,
		forward[0] * q, forward[1] * q, forward[2] * q, -n * q, forward[0], forward[1], forward[2], 0 };
	std::memcpy(scene.viewProj, m, sizeof(m));
}

static void Picture(const std::filesystem::path& file, const Grass& grass, Scene scene)
{
	constexpr UINT W = 1280, H = 640;
	static ComPtr<ID3D11PixelShader> ps;
	static ComPtr<ID3D11Buffer> vb, ib;
	static UINT vertexCount = 0, instanceCount = 0;
	static ComPtr<ID3D11Texture2D> colour, depth, read;
	static ComPtr<ID3D11RenderTargetView> rtv;
	static ComPtr<ID3D11DepthStencilView> dsv;
	static ComPtr<ID3D11RasterizerState> raster;
	if (!ps) {
		const auto code = Compile(R"(
struct I { float4 p : SV_POSITION0; float4 c : COLOR0; float m : COLOR1; float3 t : TEXCOORD0; float3 v : TEXCOORD1; float4 w : POSITION1; float4 q : POSITION2; float4 n : POSITION4; };
float4 main(I i) : SV_Target {
	float light = 0.35 + 0.75 * saturate(dot(normalize(i.n.xyz), normalize(float3(-0.5, -0.55, 0.65))));
	float3 colour = lerp(float3(0.10, 0.13, 0.05), float3(0.52, 0.58, 0.24), i.n.w) * light * (0.85 + 0.3 * i.c.x);
	float fog = saturate(length(i.w.xyz) / 9000);
	return float4(sqrt(lerp(colour, float3(0.42, 0.47, 0.52), fog * fog)), 1); })", "picture", "ps_5_0", {});
		Must(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &ps), "pixel shader");
		std::vector<Vertex> v;
		for (int blade = 0; blade < 5; ++blade) {
			const float a = blade * 2.4f, x = std::cos(a) * 9, y = std::sin(a) * 9, dx = -std::sin(a) * 1.6f, dy = std::cos(a) * 1.6f;
			const float h = 42.0f + 7 * (blade % 3);
			const auto at = [&](float w, float side) {
				const float thin = 1 - w * 0.85f;
				return Vertex{ { x + dx * side * thin, y + dy * side * thin, h * w, 1 }, { 0, 0 }, { 0.5f + 0.2f * std::cos(a), 0.5f + 0.2f * std::sin(a), 0.95f, 0 }, { blade / 5.0f, 1, 1, w } };
			};
			for (int s = 0; s < 4; ++s) {
				const float a0 = s / 4.0f, a1 = (s + 1) / 4.0f;
				for (const auto& p : { at(a0, -1), at(a0, 1), at(a1, 1), at(a0, -1), at(a1, 1), at(a1, -1) })
					v.push_back(p);
			}
		}
		std::vector<Instance> instances;
		unsigned seed = 1;
		const auto random = [&] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
		for (int y = 0; y < 190; ++y)
			for (int x = -95; x < 95; ++x) {
				const float px = x * 26.0f + random() * 22, py = y * 26.0f + random() * 22 - 100, turn = random() * 6.28f, c = std::cos(turn), s = std::sin(turn);
				instances.push_back({ { px, py, 0, 1 }, { c, -s, 0, 0 }, { s, c, 0, 1 }, { 0, random() * 0.3f, 0, 0 } });
			}
		vertexCount = static_cast<UINT>(v.size()), instanceCount = static_cast<UINT>(instances.size());
		vb = Buffer(v.data(), v.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);
		ib = Buffer(instances.data(), instances.size() * sizeof(Instance), D3D11_BIND_VERTEX_BUFFER);
		D3D11_TEXTURE2D_DESC desc{ W, H, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET };
		Must(device->CreateTexture2D(&desc, nullptr, &colour), "picture");
		Must(device->CreateRenderTargetView(colour.Get(), nullptr, &rtv), "picture view");
		desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		Must(device->CreateTexture2D(&desc, nullptr, &read), "picture copy");
		desc.Usage = D3D11_USAGE_DEFAULT, desc.CPUAccessFlags = 0, desc.BindFlags = D3D11_BIND_DEPTH_STENCIL, desc.Format = DXGI_FORMAT_D32_FLOAT;
		Must(device->CreateTexture2D(&desc, nullptr, &depth), "depth");
		Must(device->CreateDepthStencilView(depth.Get(), nullptr, &dsv), "depth view");
		D3D11_RASTERIZER_DESC r{ D3D11_FILL_SOLID, D3D11_CULL_NONE };
		r.DepthClipEnable = TRUE;
		Must(device->CreateRasterizerState(&r, &raster), "raster");
	}
	Bind(scene);
	const float sky[4] = { 0.65f, 0.69f, 0.72f, 1 };
	context->ClearRenderTargetView(rtv.Get(), sky);
	context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
	context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
	const D3D11_VIEWPORT port{ 0, 0, W, H, 0, 1 };
	context->RSSetViewports(1, &port);
	context->RSSetState(raster.Get());
	ID3D11Buffer* buffers[] = { vb.Get(), ib.Get() };
	const UINT strides[] = { sizeof(Vertex), sizeof(Instance) }, offsets[] = { 0, 0 };
	context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
	context->IASetInputLayout(grass.layout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(grass.vs.Get(), nullptr, 0);
	context->PSSetShader(ps.Get(), nullptr, 0);
	context->DrawInstanced(vertexCount, instanceCount, 0, 0);
	context->CopyResource(read.Get(), colour.Get());
	D3D11_MAPPED_SUBRESOURCE mapped{};
	Must(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped), "read picture");
	std::ofstream out(file, std::ios::binary);
	out << "P6\n" << W << " " << H << "\n255\n";
	for (UINT y = 0; y < H; ++y)
		for (UINT x = 0; x < W; ++x)
			out.write(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch + x * 4, 3);
	context->Unmap(read.Get(), 0);
}

static void Pictures(const std::filesystem::path& folder)
{
	const auto draw = [&](const char* name, float weather, const std::function<void(Field&, int)>& gust, std::vector<int> frames, float pitch = -0.16f, float height = 260) {
		Field field;
		field.SetWeather(weather, 0.35f);
		Scene scene;
		scene.vanilla = 5 + 55 * weather;
		scene.camera = scene.previousCamera = { 0, -200, height };
		Perspective(scene, 0, pitch, 1.1f, 2);
		for (int i = 0; i <= frames.back(); ++i) {
			if (gust)
				gust(field, i);
			scene.previousTimer = scene.timer;
			scene.timer += 1 / 60.0f;
			field.Step(1 / 60.0f);
			field.Fill(scene.wind, scene.camera);
			if (std::find(frames.begin(), frames.end(), i) != frames.end())
				Picture(folder / (std::string(name) + "-" + std::to_string(i) + ".ppm"), on, scene);
		}
		Picture(folder / (std::string(name) + "-off.ppm"), off, scene);
	};
	draw("calm", 0.12f, {}, { 60 });
	draw("breeze", 0.4f, {}, { 60, 90 });
	draw("storm", 1, {}, { 60, 75, 90 });
	draw("shout", 0.12f, [](Field& f, int i) { if (i == 5) f.Add(ConeGust({ 0, 0, 110 }, { 0, 1, 0 }, 2800, 2100, 10)); }, { 25, 45, 75 }, -0.35f, 600);
	draw("blast", 0.12f, [](Field& f, int i) { if (i == 5) f.Add(BlastGust({ 0, 1300, 0 }, 600)); }, { 15, 30, 50 }, -0.35f, 600);
	draw("dragon", 0.12f, [](Field& f, int i) {
		const Vec3 at{ -2600 + i * 30.0f, 1500, 450 };
		f.SetFlow(1, at, { 1800, 0, 0 });
		if (i % 54 == 20) f.Add(WingBeat(at, { 1800, 0, 0 })); }, { 70, 90, 110 }, -0.35f, 600);
}

int main(int argc, char** argv)
{
	if (argc < 3)
		return 2;
	shaders = argv[1];
	Must(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "software renderer");
	on = MakeGrass(true);
	off = MakeGrass(false);
	cbGeometry = Constant<PerGeometry>();
	cb7 = Constant<float[4]>();
	cb8 = Constant<float[240][4]>();
	cbFrame = Constant<PerFrame>();
	cbWind = Constant<GpuWind>();
	Tests();
	TreeTests();
	SharedTests();
	Pictures(argv[2]);
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
