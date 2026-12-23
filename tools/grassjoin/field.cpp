// Dovakarn (GPL-3.0, 2026-12-23): draws the real grass round a spot without the game (see field.py, which gathers it and starts this):
// what it costs this PC's graphics card pass by pass, how much of the ground it hides by distance, and pictures.
//   field.exe <Shaders folder> <scene.bin> <folder for pictures> <pictures to lay over each other> <from:least:wider> ...
#include "grass.h"

#include <chrono>
#include <functional>
#include <memory>

static UINT W, H;

struct Group
{
	float centre[3], half[3];
	uint32_t count;
	const std::uint16_t* tufts;
};
struct Type
{
	std::string model;
	float cut;
	UINT corners, indices;
	ComPtr<ID3D11Buffer> vertices, order;
	ComPtr<ID3D11ShaderResourceView> texture;
	std::vector<Group> groups;
	std::vector<ComPtr<ID3D11Buffer>> buffers;
	std::vector<uint32_t> first;
	std::vector<std::uint16_t> inView;
	std::unique_ptr<Mesh> bundle = std::make_unique<Mesh>();
	ComPtr<ID3D11Buffer> cbCut;
};

static std::vector<char> file;
static std::size_t at = 0;
template <class T>
static T Take()
{
	T v;
	std::memcpy(&v, file.data() + at, sizeof(T));
	at += sizeof(T);
	return v;
}
static const char* Bytes(std::size_t n) { return at += n, file.data() + at - n; }

// A .dds as the game loads it
static ComPtr<ID3D11ShaderResourceView> Load(const char* dds, std::size_t bytes)
{
	const auto word = [&](std::size_t o) { uint32_t v; std::memcpy(&v, dds + o, 4); return v; };
	UINT h = word(12), w = word(16), mips = std::max(1u, word(28)), start = 128;
	DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM;
	switch (word(84)) {
	case '1TXD': format = DXGI_FORMAT_BC1_UNORM; break;
	case '3TXD': format = DXGI_FORMAT_BC2_UNORM; break;
	case '5TXD': format = DXGI_FORMAT_BC3_UNORM; break;
	case '01XD': format = static_cast<DXGI_FORMAT>(word(128)), start = 148; break;
	}
	const bool blocks = format >= DXGI_FORMAT_BC1_TYPELESS && format != DXGI_FORMAT_B8G8R8A8_UNORM && format != DXGI_FORMAT_B8G8R8X8_UNORM;
	const UINT each = !blocks ? 4 : format == DXGI_FORMAT_BC1_UNORM || format == DXGI_FORMAT_BC1_UNORM_SRGB ? 8 : 16;
	std::vector<D3D11_SUBRESOURCE_DATA> levels;
	std::size_t o = start;
	for (UINT m = 0, x = w, y = h; m < mips; ++m, x = std::max(1u, x / 2), y = std::max(1u, y / 2)) {
		const UINT row = blocks ? (x + 3) / 4 * each : x * each, rows = blocks ? (y + 3) / 4 : y;
		if (o + static_cast<std::size_t>(row) * rows > bytes)
			break;
		levels.push_back({ dds + o, row, 0 });
		o += static_cast<std::size_t>(row) * rows;
	}
	const D3D11_TEXTURE2D_DESC desc{ w, h, static_cast<UINT>(levels.size()), 1, format, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	ComPtr<ID3D11Texture2D> texture;
	ComPtr<ID3D11ShaderResourceView> view;
	Must(device->CreateTexture2D(&desc, levels.data(), &texture), "a grass texture");
	Must(device->CreateShaderResourceView(texture.Get(), nullptr, &view), "a grass texture");
	return view;
}

struct Way
{
	bool joined = false;
	float from = 0, least = 1, wider = 0;
	bool dropFaded = false, nearFirst = false, hidden = false, single = false;
	float onceFrom = 1e9f;  // groups from so far on are drawn in the colour pass alone, which then cuts the holes itself
};

int main(int argc, char** argv)
{
	shaders = argv[1];
	Must(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "renderer");
	{
		std::ifstream in(argv[2], std::ios::binary);
		file.assign(std::istreambuf_iterator<char>(in), {});
	}
	const int layers = std::atoi(argv[4]);
	float eye[3];
	for (float& v : eye)
		v = Take<float>();
	const float heading = Take<float>(), pitch = Take<float>(), wide = Take<float>(), start = Take<float>(), range = Take<float>();
	W = Take<uint32_t>(), H = Take<uint32_t>();
	const float landX = Take<float>(), landY = Take<float>(), fine = Take<float>();
	const auto side = Take<uint32_t>();
	const auto* ground = reinterpret_cast<const float*>(Bytes(side * side * 4ull));

	Store store;
	store.Open(device.Get(), context.Get());
	std::vector<Type> types;
	for (;;) {
		const float cut = Take<float>();
		if (cut < 0)
			break;
		Type t;
		t.cut = cut;
		t.corners = Take<uint32_t>(), t.indices = Take<uint32_t>();
		const auto bytes = Take<uint32_t>(), groups = Take<uint32_t>();
		t.model = Bytes(64);
		const char* corners = Bytes(t.corners * sizeof(Vertex));
		const char* indices = Bytes(t.indices * 2ull);
		t.vertices = Make(corners, t.corners * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);
		t.order = Make(indices, t.indices * 2ull, D3D11_BIND_INDEX_BUFFER);
		if (!t.bundle->Make(device.Get(), corners, sizeof(Vertex), t.corners, reinterpret_cast<const uint16_t*>(indices), t.indices))
			std::printf("%s cannot be bundled\n", t.model.c_str());
		t.texture = Load(Bytes(bytes), bytes);
		const float value[4]{ cut, 0, 0, 0 };
		t.cbCut = Make(value, 16, D3D11_BIND_CONSTANT_BUFFER);
		uint32_t kind = 2166136261u;
		for (const char c : t.model)
			kind = (kind ^ static_cast<uint8_t>(c)) * 16777619u;
		for (uint32_t i = 0; i < groups; ++i) {
			Group g;
			std::memcpy(&g, Bytes(28), 28);
			g.tufts = reinterpret_cast<const std::uint16_t*>(Bytes(g.count * 32ull));
			if (t.groups.size() >= kMostGroups)
				continue;
			t.buffers.push_back(Make(g.tufts, g.count * 32ull, D3D11_BIND_VERTEX_BUFFER));
			t.first.push_back(*store.Put(g.tufts, g.count, kind));
			t.groups.push_back(g);
		}
		types.push_back(std::move(t));
	}

	// ---- the view ----
	MakeConstants();
	const std::vector<float> ones(960, 1);
	cbFades = Make(ones.data(), ones.size() * 4, D3D11_BIND_CONSTANT_BUFFER);
	const float east = (90 - heading) * 0.01745329f, up = pitch * 0.01745329f, cot = 1 / std::tan(wide * 0.00872665f);
	Look look = MakeLook(eye, east, up, cot, cot * W / H, start, range);
	look.collision[0][3] = 0;
	const auto& clip = look.geometry.worldViewProj;
	Fade fade{};
	std::memcpy(fade.clip, clip, sizeof(fade.clip));
	fade.start = start, fade.range = range;
	std::size_t groupsIn = 0, tuftsIn = 0;
	double cornersIn = 0;
	for (auto& t : types) {
		Boxes boxes;
		boxes.Resize(static_cast<uint32_t>(t.groups.size()));
		for (uint32_t i = 0; i < t.groups.size(); ++i)
			boxes.Set(i, t.groups[i].centre, t.groups[i].half);
		float planes[6][4]{};
		for (int p = 0; p < 4; ++p) {  // left, right, bottom, top out of the matrix; behind; the end of the grass
			float length = 0;
			for (int a = 0; a < 3; ++a)
				planes[p][a] = clip[3][a] + (p & 1 ? -1.0f : 1.0f) * clip[p / 2][a], length += planes[p][a] * planes[p][a];
			length = std::sqrt(length);
			planes[p][3] = -(clip[3][3] + (p & 1 ? -1.0f : 1.0f) * clip[p / 2][3]) / length;
			for (int a = 0; a < 3; ++a)
				planes[p][a] /= length;
		}
		for (int a = 0; a < 3; ++a)
			planes[4][a] = clip[3][a], planes[5][a] = -clip[3][a];
		planes[4][3] = -clip[3][3], planes[5][3] = clip[3][3] - (start + range);
		boxes.InView(planes, 63, t.inView);
		groupsIn += t.inView.size();
		for (const auto i : t.inView)
			tuftsIn += t.groups[i].count, cornersIn += static_cast<double>(t.groups[i].count) * t.corners;
	}
	std::printf("%zu shapes, %zu groups in view, %.2f million tufts, %.1f million corners, %u MB in the store\n", types.size(), groupsIn, tuftsIn / 1e6, cornersIn / 1e6, store.Used() / 1024);

	// ---- groups wholly behind hills: how far up the land stands before them, by direction ----
	constexpr int kWays = 720;
	constexpr float kStep = 128;
	const int steps = static_cast<int>((start + range) / kStep) + 1;
	std::vector<float> horizon(static_cast<std::size_t>(kWays) * steps);
	const auto landAt = [&](float x, float y) {
		const float gx = std::clamp((x - landX) / fine, 0.0f, side - 2.0f), gy = std::clamp((y - landY) / fine, 0.0f, side - 2.0f);
		const auto ix = static_cast<uint32_t>(gx), iy = static_cast<uint32_t>(gy);
		return std::min({ ground[iy * side + ix], ground[iy * side + ix + 1], ground[(iy + 1) * side + ix], ground[(iy + 1) * side + ix + 1] });
	};
	for (int d = 0; d < kWays; ++d) {
		float most = -1e9f;
		for (int s = 0; s < steps; ++s) {
			horizon[static_cast<std::size_t>(d) * steps + s] = most;
			const float away = (s + 1) * kStep, way = d * 6.2831853f / kWays;
			most = std::max(most, (landAt(eye[0] + std::cos(way) * away, eye[1] + std::sin(way) * away) - 24 - eye[2]) / away);
		}
	}
	const auto hidden = [&](const Group& g) {
		const float dx = g.centre[0] - eye[0], dy = g.centre[1] - eye[1], away = std::sqrt(dx * dx + dy * dy), reach = std::sqrt(g.half[0] * g.half[0] + g.half[1] * g.half[1]);
		if (away < reach * 1.5f)
			return false;
		const float near_ = away - reach, top = g.centre[2] + g.half[2] - eye[2], slope = top / (top > 0 ? near_ : away + reach);
		const int s = std::min(static_cast<int>(near_ / kStep) - 1, steps - 1);
		if (s < 0)
			return false;
		const float mid = std::atan2(dy, dx), spread = std::asin(std::min(1.0f, reach / away));
		for (int d = static_cast<int>(std::floor((mid - spread) / 6.2831853f * kWays)); d <= static_cast<int>(std::ceil((mid + spread) / 6.2831853f * kWays)); ++d)
			if (horizon[static_cast<std::size_t>((d + kWays) % kWays) * steps + s] < slope)
				return false;
		return true;
	};
	std::size_t hiddenGroups = 0, hiddenTufts = 0;
	for (const auto& t : types)
		for (const auto i : t.inView)
			if (hidden(t.groups[i]))
				++hiddenGroups, hiddenTufts += t.groups[i].count;
	std::printf("wholly behind hills: %zu groups, %.2f million tufts\n", hiddenGroups, hiddenTufts / 1e6);

	// ---- shaders ----
	const std::vector<D3D_SHADER_MACRO> served{ { "GRASS_LIGHTING", nullptr }, { "WIND", nullptr }, { "GRASS_COLLISION", nullptr }, { "LOOK", nullptr } };
	auto before = served;
	before.push_back({ "RENDER_DEPTH", nullptr }), before.push_back({ "DO_ALPHA_TEST", nullptr });
	const Vs plain = MakeVs(served, false), joined = MakeVs(served, true), plainDepth = MakeVs(before, false), joinedDepth = MakeVs(before, true);
	const auto layout = MakeLayout(plain);
	const auto depthPs = Pixel("RunGrass.hlsl", before);
	auto all = served;
	for (const char* name : { "DYNAMIC_CUBEMAPS", "CLOUD_SHADOWS", "LIGHT_LIMIT_FIX", "ISL", "LOD_BLENDING", "WETNESS_EFFECTS", "TERRAIN_BLENDING", "TERRAIN_SHADOWS", "SKYLIGHTING", "IBL", "SSS", "SCREEN_SPACE_SHADOWS" })
		all.push_back({ name, nullptr });
	const auto realPs = Pixel("RunGrass.hlsl", all);
	const auto realOncePs = Pixel("RunGrass.hlsl", all, { "baseColor.xyz = Color::Diffuse(baseColor.xyz);", "baseColor.xyz = Color::Diffuse(baseColor.xyz); if (input.Color.w * baseColor.w - AlphaTestRefRS < 0) discard;" });
	const auto code = CompileBlob(R"(
Texture2D<float4> T : register(t0); SamplerState S : register(s0); cbuffer C : register(b11) { float cut; };
struct I { float4 p : SV_POSITION0; float4 c : COLOR0; float m : COLOR1; float3 t : TEXCOORD0; float3 v : TEXCOORD1; float4 w : POSITION1; float4 q : POSITION2; float4 n : POSITION4; };
float4 main(I i) : SV_Target0 { float3 a = T.Sample(S, i.t.xy).rgb * i.c.rgb * i.m * 1.5; float3 n = normalize(i.n.xyz);
 float3 l = float3(1.3, 1.2, 1) * saturate(n.z * 0.6 + 0.4) + float3(0.25, 0.3, 0.4); return float4(lerp(a * l, float3(0.62, 0.72, 0.85), saturate(length(i.w.xyz) / 60000)), 1); })",
		"colour", {}, "ps_5_0");
	ComPtr<ID3D11PixelShader> simplePs, landPs;
	Must(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &simplePs), "pixel shader");
	const auto landVsCode = CompileBlob(R"(
Buffer<float> G : register(t0); cbuffer P : register(b2) { row_major float4x4 WVP; }; cbuffer L : register(b3) { float4 l; uint side; };
void main(uint i : SV_VertexID, out float4 p : SV_POSITION, out float3 w : W) { uint q = i / 6, c = i % 6; uint x = q % (side - 1) + (c == 1 || c == 2 || c == 4), y = q / (side - 1) + (c == 2 || c == 4 || c == 5);
 w = float3(l.x + x * l.z, l.y + y * l.z, G[y * side + x] - 4); p = mul(WVP, float4(w, 1)); })",
		"land", {}, "vs_5_0");
	const auto landPsCode = CompileBlob(R"(cbuffer L : register(b3) { float4 l; uint side; uint3 pad; float4 e; };
struct O { float4 c : SV_Target0; float4 far : SV_Target1; };
O main(float4 p : SV_POSITION, float3 w : W) { O o; float3 n = normalize(cross(ddx(w), ddy(w))); float d = length(w - e.xyz); o.c = float4(lerp(float3(0.21, 0.17, 0.12) * (0.4 + abs(n.z)), float3(0.62, 0.72, 0.85), saturate(d / 60000)), 0); o.far = d; return o; })",
		"land", {}, "ps_5_0");
	ComPtr<ID3D11VertexShader> landVs;
	Must(device->CreateVertexShader(landVsCode->GetBufferPointer(), landVsCode->GetBufferSize(), nullptr, &landVs), "land");
	Must(device->CreatePixelShader(landPsCode->GetBufferPointer(), landPsCode->GetBufferSize(), nullptr, &landPs), "land");
	const auto heights = Make(ground, side * side * 4ull, D3D11_BIND_SHADER_RESOURCE);
	ComPtr<ID3D11ShaderResourceView> heightView;
	const D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{ .Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER, .Buffer = { .FirstElement = 0, .NumElements = side * side } };
	Must(device->CreateShaderResourceView(heights.Get(), &viewDesc, &heightView), "land");
	const struct
	{
		float l[4];
		uint32_t side, pad[3];
		float e[4];
	} landData{ { landX, landY, fine, 0 }, side, {}, { eye[0], eye[1], eye[2], 0 } };
	const auto cbLand = Make(&landData, sizeof(landData), D3D11_BIND_CONSTANT_BUFFER);

	// ---- targets ----
	Texture colour[8];
	const DXGI_FORMAT formats[8]{ DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT };
	for (int i = 0; i < 8; ++i)
		colour[i] = MakeTexture(W, H, formats[i], nullptr, 0);
	Texture flat = MakeTexture(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16), distance = MakeTexture(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16);
	const D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_D32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0 };
	ComPtr<ID3D11Texture2D> depth;
	ComPtr<ID3D11DepthStencilView> depthView;
	Must(device->CreateTexture2D(&d, nullptr, &depth), "depth");
	Must(device->CreateDepthStencilView(depth.Get(), nullptr, &depthView), "depth");
	ComPtr<ID3D11DepthStencilState> writes, equal;
	D3D11_DEPTH_STENCIL_DESC ds{};
	ds.DepthEnable = TRUE, ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
	device->CreateDepthStencilState(&ds, &writes);
	ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, ds.DepthFunc = D3D11_COMPARISON_EQUAL;
	device->CreateDepthStencilState(&ds, &equal);
	D3D11_RASTERIZER_DESC rd{};
	rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
	ComPtr<ID3D11RasterizerState> raster;
	device->CreateRasterizerState(&rd, &raster);
	D3D11_SAMPLER_DESC sd{};
	sd.Filter = D3D11_FILTER_ANISOTROPIC, sd.MaxAnisotropy = 16, sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP, sd.MaxLOD = 99;
	ComPtr<ID3D11SamplerState> sampler;
	device->CreateSamplerState(&sd, &sampler);
	ID3D11SamplerState* samplers[16];
	std::fill_n(samplers, 16, sampler.Get());
	context->PSSetSamplers(0, 16, samplers);
	context->RSSetState(raster.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	const auto land = [&](bool pictured) {
		const float sky[4]{ 0.62f, 0.72f, 0.85f, 0 }, none[4]{ 1e9f };
		ID3D11RenderTargetView* targets[2]{ flat.target.Get(), distance.target.Get() };
		context->ClearRenderTargetView(targets[0], sky), context->ClearRenderTargetView(targets[1], none);
		context->ClearDepthStencilView(depthView.Get(), D3D11_CLEAR_DEPTH, 1, 0);
		context->OMSetRenderTargets(pictured ? 2 : 0, targets, depthView.Get());
		context->OMSetDepthStencilState(writes.Get(), 0);
		context->VSSetShader(landVs.Get(), nullptr, 0), context->PSSetShader(pictured ? landPs.Get() : nullptr, nullptr, 0);
		context->VSSetShaderResources(0, 1, heightView.GetAddressOf());
		context->VSSetConstantBuffers(3, 1, cbLand.GetAddressOf()), context->PSSetConstantBuffers(3, 1, cbLand.GetAddressOf());
		context->IASetInputLayout(nullptr);
		context->Draw((side - 1) * (side - 1) * 6, 0);
		context->VSSetConstantBuffers(3, 1, cbLook.GetAddressOf());
	};

	std::size_t drawnTufts = 0, drawnGroups = 0;
	const auto grass = [&](const Way& way, bool depthPass, bool once = false) {
		context->VSSetShader((way.joined ? (depthPass ? joinedDepth : joined) : (depthPass ? plainDepth : plain)).shader.Get(), nullptr, 0);
		drawnTufts = drawnGroups = 0;
		const Thin thin{ { eye[0], eye[1], eye[2] }, way.from, way.least };
		std::vector<uint32_t> runs;
		std::vector<std::pair<float, uint32_t>> order;
		for (auto& t : types) {
			context->PSSetShaderResources(0, 1, t.texture.GetAddressOf());
			context->PSSetConstantBuffers(11, 1, t.cbCut.GetAddressOf());
			const UINT strides[]{ sizeof(Vertex), kTuftBytes }, offsets[]{ 0, 0 };
			context->IASetIndexBuffer(t.order.Get(), DXGI_FORMAT_R16_UINT, 0);
			context->IASetInputLayout(layout.Get());
			fade.cut = t.cut;
			runs.clear(), order.clear();
			for (const auto i : t.inView) {
				const Group& g = t.groups[i];
				if ((way.dropFaded && fade.Gone(g.centre, g.half)) || (way.hidden && hidden(g)))
					continue;
				if (const float nearest = thin.Nearest(g.centre, g.half); (nearest >= way.onceFrom) == once)
					order.emplace_back(nearest, i);
			}
			if (way.nearFirst)
				std::ranges::sort(order);
			for (const auto& [nearest, i] : order) {
				const Group& g = t.groups[i];
				++drawnGroups;
				if (!way.joined) {
					D3D11_MAPPED_SUBRESOURCE map;
					context->Map(cbGroup.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
					*static_cast<uint32_t*>(map.pData) = i;
					context->Unmap(cbGroup.Get(), 0);
					context->VSSetConstantBuffers(7, 1, cbGroup.GetAddressOf());
					ID3D11Buffer* const buffers[]{ t.vertices.Get(), t.buffers[i].Get() };
					context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
					context->DrawIndexedInstanced(t.indices, g.count, 0, 0, 0);
					drawnTufts += g.count;
					continue;
				}
				const uint32_t n = RunsFor(thin.Drawn(nearest, g.count));
				for (uint32_t r = 0; r < n; ++r)
					runs.push_back(PackRun(t.first[i] + r, i));
				drawnTufts += std::min(n * kTuftsInRun, g.count);
			}
			if (runs.empty())
				continue;
			Store::Place place;
			store.List(runs, place);
			const bool bundled = !way.single && t.bundle->Corners();
			store.Bind(place, bundled ? t.bundle->Corners() : 0, way.from, way.least, way.wider);
			ID3D11Buffer* const buffers[]{ bundled ? t.bundle->Vertices() : t.vertices.Get(), store.Nothing() };
			context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
			if (bundled) {
				context->IASetIndexBuffer(t.bundle->Indices(), DXGI_FORMAT_R16_UINT, 0);
				context->DrawIndexedInstanced(t.indices * kTuftsInRun, static_cast<UINT>(runs.size()), 0, 0, 0);
			} else {
				context->DrawIndexedInstanced(t.indices, static_cast<UINT>(runs.size()) * kTuftsInRun, 0, 0, 0);
			}
		}
	};
	const D3D11_VIEWPORT port{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
	context->RSSetViewports(1, &port);

	// ---- costs ----
	D3D11_QUERY_DESC q{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
	ComPtr<ID3D11Query> whole, marks[4];
	device->CreateQuery(&q, &whole);
	q.Query = D3D11_QUERY_TIMESTAMP;
	for (auto& m : marks)
		device->CreateQuery(&q, &m);
	const auto time = [&](const char* name, const Way& way) {
		std::vector<double> parts[3];
		for (int i = 0; i < 25; ++i) {
			land(false);
			context->Begin(whole.Get());
			// The corners alone: a picture they all miss
			const D3D11_VIEWPORT none{ 0, 0, 0, 0, 0, 1 };
			context->RSSetViewports(1, &none);
			context->End(marks[0].Get());
			context->OMSetRenderTargets(0, nullptr, depthView.Get());
			context->PSSetShader(depthPs.Get(), nullptr, 0);
			grass(way, true);
			context->End(marks[1].Get());
			context->RSSetViewports(1, &port);
			grass(way, true);
			context->End(marks[2].Get());
			ID3D11RenderTargetView* targets[8];
			for (int c = 0; c < 8; ++c)
				targets[c] = colour[c].target.Get();
			context->OMSetRenderTargets(8, targets, depthView.Get());
			context->OMSetDepthStencilState(equal.Get(), 0);
			context->PSSetShader(realPs.Get(), nullptr, 0);
			grass(way, false);
			if (way.onceFrom < 1e9f) {
				context->OMSetDepthStencilState(writes.Get(), 0);
				context->PSSetShader(realOncePs.Get(), nullptr, 0);
				grass(way, false, true);
			}
			context->End(marks[3].Get());
			context->End(whole.Get());
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT about;
			UINT64 t[4];
			while (context->GetData(whole.Get(), &about, sizeof(about), 0) != S_OK) {}
			for (int m = 0; m < 4; ++m)
				while (context->GetData(marks[m].Get(), &t[m], 8, 0) != S_OK) {}
			for (int m = 0; m < 3; ++m)
				parts[m].push_back((t[m + 1] - t[m]) * 1000.0 / about.Frequency);
		}
		for (auto& p : parts)
			std::sort(p.begin(), p.end());
		std::printf("  %-44s %5zu groups %5.2f million tufts | depth %5.2f ms (its corners alone %5.2f), colour %5.2f ms, both %5.2f ms\n", name, drawnGroups, drawnTufts / 1e6, parts[1][12], parts[0][12], parts[2][12], parts[1][12] + parts[2][12]);
		std::fflush(stdout);
	};
	Bind(look);
	std::printf("on this PC's graphics card, %u x %u:\n", W, H);
	time("as the game draws it, group by group", {});
	time("at once, tuft by tuft", { .joined = true, .single = true });
	time("at once, in bundles of 32", { .joined = true });
	time("at once, faded groups left out", { .joined = true, .dropFaded = true });
	time("... and those behind hills", { .joined = true, .dropFaded = true, .hidden = true });
	time("at once, no faded ones, near ones first", { .joined = true, .dropFaded = true, .nearFirst = true });

	// ---- pictures and how much of the ground is hidden ----
	const auto picture = [&](const char* name, const Way& way) {
		std::vector<float> sum(static_cast<std::size_t>(W) * H * 4), one, away;
		double hides[8]{}, seen[8]{};
		for (int layer = 0; layer < layers; ++layer) {
			Look moved = look;
			const float dx = (std::fmod(layer * 0.7548777f + 0.5f, 1.0f) - 0.5f) * 2 / W, dy = (std::fmod(layer * 0.5698403f + 0.5f, 1.0f) - 0.5f) * 2 / H;
			for (int c = 0; c < 4; ++c)
				moved.geometry.worldViewProj[0][c] += dx * clip[3][c], moved.geometry.worldViewProj[1][c] += dy * clip[3][c];
			Bind(moved);
			land(true);
			context->OMSetRenderTargets(0, nullptr, depthView.Get());
			away = ReadBack(distance);
			context->OMSetRenderTargets(0, nullptr, depthView.Get());
			context->PSSetShader(depthPs.Get(), nullptr, 0);
			grass(way, true);
			context->OMSetRenderTargets(1, flat.target.GetAddressOf(), depthView.Get());
			context->OMSetDepthStencilState(equal.Get(), 0);
			context->PSSetShader(simplePs.Get(), nullptr, 0);
			grass(way, false);
			context->OMSetRenderTargets(0, nullptr, nullptr);
			one = ReadBack(flat);
			for (std::size_t i = 0; i < one.size(); ++i)
				sum[i] += one[i];
			for (std::size_t i = 0; i < one.size(); i += 4)
				if (away[i] < start + range) {
					const int ring = std::min(7, static_cast<int>(away[i] / 2000));
					seen[ring] += 1, hides[ring] += one[i + 3];
				}
		}
		std::printf("  %-28s ground hidden by grass, of 100, by the distance of the ground:", name);
		for (int ring = 0; ring < 8; ++ring)
			std::printf(" %d:%.1f", ring * 2000, seen[ring] ? hides[ring] / seen[ring] * 100 : 0.0);
		std::printf("\n");
		std::vector<unsigned char> out;
		for (std::size_t i = 0; i < sum.size(); i += 4)
			for (int c = 0; c < 3; ++c)
				out.push_back(static_cast<unsigned char>(std::clamp(std::pow(sum[i + c] / layers, 1 / 1.6f), 0.0f, 1.0f) * 255));
		std::ofstream file_(std::filesystem::path(argv[3]) / (std::string(name) + ".rgb"), std::ios::binary);
		file_.write(reinterpret_cast<const char*>(out.data()), out.size());
	};
	if (layers) picture("game", {});
	for (int i = 5; i < argc; ++i) {
		float from = 0, least = 0, wider = 0;
		if (sscanf_s(argv[i], "%f:%f:%f", &from, &least, &wider) != 3)
			return 2;
		Way way{ .joined = true, .from = from, .least = least / 100, .wider = wider / 100, .dropFaded = true, .nearFirst = true };
		std::string name = argv[i];
		std::replace(name.begin(), name.end(), ':', '-');
		Bind(look);
		time(("thinned " + name).c_str(), way);
		for (const float once : { 6000.0f, 3000.0f, 0.0f }) {
			way.onceFrom = once;
			time(("  drawn once from " + std::to_string(static_cast<int>(once))).c_str(), way);
		}
		way.onceFrom = 1e9f;
		picture(("thinned-" + name).c_str(), way);
	}
	return 0;
}
