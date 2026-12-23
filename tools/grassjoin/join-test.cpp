// Dovakarn (GPL-3.0, 2026-12-23): does a grass type drawn at once come out exactly as the game draws it, group by group? Runs the real
// grass shaders and the plugin's own store (src/Dovakarn/GrassJoinStore.h) on this PC's graphics card or Windows' software renderer,
// without the game, on tufts out of the real grass cache. Built and started by tools/grassjoin/join-test.py.
//   join-test.exe <Shaders folder> <warp|card> <cache file> ...
#include "grass.h"

#include <chrono>
#include <functional>

static int failures = 0, checks = 0;

static void Say(bool ok, const std::string& what)
{
	++checks;
	failures += !ok;
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
	std::fflush(stdout);
}

// ---- grass, as the cache holds it ----

struct Tufts
{
	float centre[3], half[3];
	std::vector<std::uint16_t> data;  // 16 half floats each
	uint32_t Count() const { return static_cast<uint32_t>(data.size() / 16); }
};

static std::map<std::string, std::vector<Tufts>> types;

static void ReadCache(const char* path)
{
	std::ifstream in(path, std::ios::binary);
	const auto number = [&] { uint32_t v = 0; in.read(reinterpret_cast<char*>(&v), 4); return v; };
	for (uint32_t kinds = number(); kinds; --kinds) {
		std::string model(number(), '\0');
		in.read(model.data(), model.size());
		in.ignore(11);
		for (uint32_t groups = number(); groups; --groups) {
			Tufts t;
			in.read(reinterpret_cast<char*>(t.centre), 24);
			number();
			const uint32_t count = number(), halves = number();
			if (halves != 16 || !in) {
				std::printf("FAIL %s: a tuft of %u halves\n", path, halves);
				std::exit(2);
			}
			t.data.resize(count * 16ull);
			in.read(reinterpret_cast<char*>(t.data.data()), t.data.size() * 2);
			if (count)
				types[model.c_str()].push_back(std::move(t));
		}
	}
	if (!in) {
		std::printf("FAIL %s cannot be read\n", path);
		std::exit(2);
	}
}

struct Shape
{
	std::vector<const Tufts*> groups;  // by number, nothing where the game has none
	std::vector<ComPtr<ID3D11Buffer>> buffers;
	std::vector<uint32_t> first;  // in the store
	uint32_t kind = 0x70012;
};

static Shape MakeShape(const std::vector<const Tufts*>& groups)
{
	Shape shape;
	shape.groups = groups;
	shape.first.resize(groups.size());
	for (const auto* g : groups)
		shape.buffers.push_back(g ? Make(g->data.data(), g->data.size() * 2, D3D11_BIND_VERTEX_BUFFER) : nullptr);
	return shape;
}

// The camera over a group
static Look MakeLook(const Tufts& at, float heading, float pitch, float start, float range)
{
	return MakeLook({ at.centre[0], at.centre[1], at.centre[2] + at.half[2] + 130 }, heading, pitch, 1 / 1.732f, 16 / 1.732f / 9, start, range);
}

static void PutAll(Store& store, Shape& shape)
{
	for (std::size_t i = 0; i < shape.groups.size(); ++i)
		if (shape.groups[i]) {
			const auto start = store.Put(shape.groups[i]->data.data(), shape.groups[i]->Count(), shape.kind);
			if (!start) {
				std::printf("FAIL no room\n");
				std::exit(2);
			}
			shape.first[i] = *start;
		}
}

// The runs that can show anything while the grass is thinned, as GrassJoin.cpp lists them
static std::vector<uint32_t> RunsOf(const Shape& shape, const Thin& thin)
{
	std::vector<uint32_t> runs;
	for (std::size_t i = 0; i < shape.groups.size(); ++i)
		if (const auto* g = shape.groups[i])
			for (uint32_t r = 0; r < RunsFor(thin.Drawn(thin.Nearest(g->centre, g->half), g->Count())); ++r)
				runs.push_back(PackRun(shape.first[i] + r, static_cast<uint32_t>(i)));
	return runs;
}

static std::vector<uint32_t> RunsOf(const Shape& shape, const std::function<bool(std::size_t)>& shown = [](std::size_t) { return true; })
{
	std::vector<uint32_t> runs;
	for (std::size_t i = 0; i < shape.groups.size(); ++i)
		if (shape.groups[i] && shown(i))
			for (uint32_t r = 0; r < RunsFor(shape.groups[i]->Count()); ++r)
				runs.push_back(PackRun(shape.first[i] + r, static_cast<uint32_t>(i)));
	return runs;
}

static Thin thinning{};  // from 0: all tufts, as the game draws them
static float wider = 0;

static ComPtr<ID3D11Buffer> meshVertices, meshIndices;
static UINT meshCount = 0, triangles = 0;
static Mesh bundle;          // the mesh 32 times over
static bool bundled = true;  // drawn with it

static void MakeMesh()
{
	// Three crossed leaves of two triangles, about what a tuft of the served grass has
	std::vector<Vertex> v;
	std::vector<std::uint16_t> i;
	for (int leaf = 0; leaf < 3; ++leaf) {
		const float a = leaf * 1.0472f, x = std::cos(a) * 22, y = std::sin(a) * 22;
		const auto base = static_cast<std::uint16_t>(v.size());
		for (int corner = 0; corner < 4; ++corner) {
			const float side = corner & 1 ? 1.0f : -1.0f, up = corner & 2 ? 1.0f : 0.0f;
			v.push_back({ { x * side, y * side, up * 46 - 2, 1 }, { side * 0.5f + 0.5f, 1 - up }, { 0.5f - y / 60, 0.5f + x / 60, 0.8f, 0 }, { 0.7f + 0.1f * leaf, 0.9f, 0.6f, up } });
		}
		for (const int n : { 0, 1, 2, 2, 1, 3 })
			i.push_back(static_cast<std::uint16_t>(base + n));
	}
	meshCount = static_cast<UINT>(i.size()), triangles = meshCount / 3;
	meshVertices = Make(v.data(), v.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);
	meshIndices = Make(i.data(), i.size() * 2, D3D11_BIND_INDEX_BUFFER);
	if (!bundle.Make(device.Get(), v.data(), sizeof(Vertex), static_cast<uint32_t>(v.size()), i.data(), static_cast<uint32_t>(i.size()))) {
		std::printf("FAIL no bundle\n");
		std::exit(2);
	}
	MakeConstants();
}

static bool SameInputs(const Vs& plain, const Vs& joined)
{
	ComPtr<ID3D11ShaderReflection> a, b;
	Must(D3DReflect(plain.code->GetBufferPointer(), plain.code->GetBufferSize(), IID_PPV_ARGS(&a)), "reflection");
	Must(D3DReflect(joined.code->GetBufferPointer(), joined.code->GetBufferSize(), IID_PPV_ARGS(&b)), "reflection");
	D3D11_SHADER_DESC da, db;
	a->GetDesc(&da), b->GetDesc(&db);
	bool same = db.InputParameters == da.InputParameters + 2;  // beside them its place in the draw and its corner
	for (UINT i = 0; same && i < da.InputParameters; ++i) {
		D3D11_SIGNATURE_PARAMETER_DESC pa, pb;
		a->GetInputParameterDesc(i, &pa), b->GetInputParameterDesc(i, &pb);
		same = !std::strcmp(pa.SemanticName, pb.SemanticName) && pa.SemanticIndex == pb.SemanticIndex && pa.Register == pb.Register && pa.Mask == pb.Mask && pa.ComponentType == pb.ComponentType;
	}
	return same;
}

// ---- both ways ----

static void BindMesh(ID3D11Buffer* tufts, ID3D11InputLayout* layout, bool many = false)
{
	ID3D11Buffer* const buffers[]{ many ? bundle.Vertices() : meshVertices.Get(), tufts };
	const UINT strides[]{ sizeof(Vertex), kTuftBytes }, offsets[]{ 0, 0 };
	context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
	context->IASetIndexBuffer(many ? bundle.Indices() : meshIndices.Get(), DXGI_FORMAT_R16_UINT, 0);
	context->IASetInputLayout(layout);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

static void DrawApart(const Shape& shape, ID3D11InputLayout* layout, const std::function<bool(std::size_t)>& shown = [](std::size_t) { return true; })
{
	for (std::size_t i = 0; i < shape.groups.size(); ++i) {
		if (!shape.groups[i] || !shown(i))
			continue;
		D3D11_MAPPED_SUBRESOURCE map;
		Must(context->Map(cbGroup.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "group number");
		*static_cast<uint32_t*>(map.pData) = static_cast<uint32_t>(i);
		context->Unmap(cbGroup.Get(), 0);
		context->VSSetConstantBuffers(7, 1, cbGroup.GetAddressOf());
		BindMesh(shape.buffers[i].Get(), layout);
		context->DrawIndexedInstanced(meshCount, shape.groups[i]->Count(), 0, 0, 0);
	}
}

static void DrawJoined(Store& store, const std::vector<uint32_t>& runs, Store::Place& place, ID3D11InputLayout* layout)
{
	if (runs.empty())
		return;
	if (!store.List(runs, place) || !store.Bind(place, bundled ? bundle.Corners() : 0, thinning.from, thinning.least, wider)) {
		std::printf("FAIL the list cannot be written\n");
		std::exit(2);
	}
	BindMesh(store.Nothing(), layout, bundled);
	if (bundled)
		context->DrawIndexedInstanced(meshCount * kTuftsInRun, static_cast<UINT>(runs.size()), 0, 0, 0);
	else
		context->DrawIndexedInstanced(meshCount, static_cast<UINT>(runs.size()) * kTuftsInRun, 0, 0, 0);
}

// Every corner of every triangle as the shader puts it out
static std::vector<float> Stream(const Vs& vs, std::size_t tufts, const std::function<void()>& draw)
{
	const std::size_t bytes = tufts * meshCount * vs.stride;
	const auto out = Make(nullptr, bytes, D3D11_BIND_STREAM_OUTPUT), read = Make(nullptr, bytes, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
	const UINT zero = 0;
	context->VSSetShader(vs.shader.Get(), nullptr, 0);
	context->GSSetShader(vs.stream.Get(), nullptr, 0);
	context->SOSetTargets(1, out.GetAddressOf(), &zero);
	draw();
	context->SOSetTargets(0, nullptr, nullptr);
	context->GSSetShader(nullptr, nullptr, 0);
	context->CopyResource(read.Get(), out.Get());
	D3D11_MAPPED_SUBRESOURCE map;
	Must(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &map), "read back");
	std::vector<float> result(bytes / 4);
	std::memcpy(result.data(), map.pData, bytes);
	context->Unmap(read.Get(), 0);
	return result;
}

struct Difference
{
	std::size_t tufts = 0, wrong = 0, filling = 0, notHidden = 0;
};

static Difference Compare(const Shape& shape, const Vs& vs, const std::vector<float>& apart, const std::vector<float>& joined)
{
	static const Spread spread;
	std::vector<uint32_t> order;
	Difference d;
	const std::size_t each = static_cast<std::size_t>(meshCount) * vs.stride / 4;
	std::size_t a = 0, j = 0;
	for (const auto* g : shape.groups) {
		if (!g)
			continue;
		const uint32_t count = g->Count(), places = RunsFor(count) * kTuftsInRun;
		spread.Order(g->data.data(), count, shape.kind, order);
		for (uint32_t t = 0; t < places; ++t, j += each) {
			if (t < count) {
				++d.tufts;
				d.wrong += std::memcmp(&apart[a + order[t] * each], &joined[j], each * 4) != 0;
				continue;
			}
			++d.filling;
			for (UINT corner = 1; corner < meshCount; ++corner)
				if (std::memcmp(&joined[j], &joined[j + corner * (vs.stride / 4)], 16) != 0) {  // not all in one point: something would show
					++d.notHidden;
					break;
				}
		}
		a += count * each;
	}
	d.wrong += j != joined.size() || a != apart.size();
	return d;
}

static std::size_t PlacesOf(const Shape& shape)
{
	std::size_t n = 0;
	for (const auto* g : shape.groups)
		n += g ? RunsFor(g->Count()) * kTuftsInRun : 0;
	return n;
}
static std::size_t TuftsOf(const Shape& shape)
{
	std::size_t n = 0;
	for (const auto* g : shape.groups)
		n += g ? g->Count() : 0;
	return n;
}

static std::string Names(const std::vector<D3D_SHADER_MACRO>& defines)
{
	std::string s;
	for (const auto& d : defines)
		s += std::string(s.empty() ? "" : " ") + d.Name;
	return s.empty() ? "nothing" : s;
}

static std::vector<std::vector<D3D_SHADER_MACRO>> Every(std::initializer_list<const char*> names)
{
	std::vector<std::vector<D3D_SHADER_MACRO>> all{ {} };
	for (const char* name : names)
		for (std::size_t i = 0, n = all.size(); i < n; ++i) {
			auto more = all[i];
			more.push_back({ name, nullptr });
			all.push_back(more);
		}
	return all;
}

// ---- a picture: depth first, the colour where the depth is the same, as the game does ----

struct Screen
{
	static constexpr UINT W = 1600, H = 900;
	Texture colour[3];
	ComPtr<ID3D11Texture2D> depth;
	ComPtr<ID3D11DepthStencilView> depthView;
	ComPtr<ID3D11ShaderResourceView> depthRead;
	ComPtr<ID3D11DepthStencilState> writes, equal;
	ComPtr<ID3D11RasterizerState> raster;
	ComPtr<ID3D11PixelShader> depthPs, colourPs;
	ComPtr<ID3D11SamplerState> sampler;
	Texture leaf;
	ComPtr<ID3D11Buffer> cut;

	Screen(const std::vector<D3D_SHADER_MACRO>& defines)
	{
		for (auto& c : colour)
			c = MakeTexture(W, H, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16);
		const D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, DXGI_FORMAT_D32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0 };
		Must(device->CreateTexture2D(&d, nullptr, &depth), "depth");
		Must(device->CreateDepthStencilView(depth.Get(), nullptr, &depthView), "depth view");
		D3D11_DEPTH_STENCIL_DESC s{};
		s.DepthEnable = TRUE, s.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, s.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
		Must(device->CreateDepthStencilState(&s, &writes), "depth state");
		s.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, s.DepthFunc = D3D11_COMPARISON_EQUAL;
		Must(device->CreateDepthStencilState(&s, &equal), "depth state");
		D3D11_RASTERIZER_DESC r{};
		r.FillMode = D3D11_FILL_SOLID, r.CullMode = D3D11_CULL_NONE, r.DepthClipEnable = TRUE;
		Must(device->CreateRasterizerState(&r, &raster), "raster");
		D3D11_SAMPLER_DESC l{};
		l.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, l.AddressU = l.AddressV = l.AddressW = D3D11_TEXTURE_ADDRESS_WRAP, l.MaxLOD = 99;
		Must(device->CreateSamplerState(&l, &sampler), "sampler");
		std::vector<float> texels(64 * 64 * 4);
		for (int y = 0; y < 64; ++y)
			for (int x = 0; x < 64; ++x) {
				float* t = &texels[(y * 64 + x) * 4];
				t[0] = 0.3f + 0.01f * (x % 9), t[1] = 0.5f, t[2] = 0.2f, t[3] = std::fabs(std::fmod(x / 8.0f, 1.0f) - 0.5f) * 2.2f * y / 64.0f + 0.1f;
			}
		leaf = MakeTexture(64, 64, DXGI_FORMAT_R32G32B32A32_FLOAT, texels.data(), 16);
		auto before = defines;
		before.push_back({ "RENDER_DEPTH", nullptr });
		before.push_back({ "DO_ALPHA_TEST", nullptr });
		depthPs = Pixel("RunGrass.hlsl", before);  // the real one: it throws away what has faded under the alpha test
		const float value[4]{ 50 / 255.0f, 0, 0, 0 };
		cut = Make(value, 16, D3D11_BIND_CONSTANT_BUFFER);
		const auto code = CompileBlob(R"(
struct I { float4 p : SV_POSITION0; float4 c : COLOR0; float m : COLOR1; float3 t : TEXCOORD0; float3 v : TEXCOORD1; float4 w : POSITION1; float4 q : POSITION2; float4 n : POSITION4; };
struct O { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; };
O main(I i) { O o; o.a = float4(i.c.xyz * i.m, i.c.w); o.b = float4(i.w.xyz - i.q.xyz, i.w.x); o.c = i.n; return o; })", "colour", {}, "ps_5_0");
		Must(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &colourPs), "pixel shader");
	}

	// Colour, way since the last frame and normal of every dot
	std::vector<float> Draw(const Vs& depthVs, const Vs& colourVs, const std::function<void()>& draw)
	{
		const float sky[4]{ 0.1f, 0.2f, 0.9f, -1 };
		ID3D11RenderTargetView* targets[3];
		for (int i = 0; i < 3; ++i)
			targets[i] = colour[i].target.Get(), context->ClearRenderTargetView(targets[i], sky);
		context->ClearDepthStencilView(depthView.Get(), D3D11_CLEAR_DEPTH, 1, 0);
		const D3D11_VIEWPORT port{ 0, 0, W, H, 0, 1 };
		context->RSSetViewports(1, &port);
		context->RSSetState(raster.Get());
		context->PSSetShaderResources(0, 1, leaf.view.GetAddressOf());
		context->PSSetSamplers(0, 1, sampler.GetAddressOf());
		context->PSSetConstantBuffers(11, 1, cut.GetAddressOf());
		context->OMSetRenderTargets(0, nullptr, depthView.Get());
		context->OMSetDepthStencilState(writes.Get(), 0);
		context->VSSetShader(depthVs.shader.Get(), nullptr, 0);
		context->PSSetShader(depthPs.Get(), nullptr, 0);
		draw();
		context->OMSetRenderTargets(3, targets, depthView.Get());
		context->OMSetDepthStencilState(equal.Get(), 0);
		context->VSSetShader(colourVs.shader.Get(), nullptr, 0);
		context->PSSetShader(colourPs.Get(), nullptr, 0);
		draw();
		context->OMSetRenderTargets(0, nullptr, nullptr);
		std::vector<float> all;
		for (auto& c : colour) {
			const auto one = ReadBack(c);
			all.insert(all.end(), one.begin(), one.end());
		}
		return all;
	}

	static std::size_t Grass(const std::vector<float>& picture)
	{
		std::size_t n = 0;
		for (std::size_t i = 0; i < static_cast<std::size_t>(W) * H; ++i)
			n += picture[i * 4 + 3] != -1;
		return n;
	}
	static std::size_t Different(const std::vector<float>& a, const std::vector<float>& b)
	{
		constexpr std::size_t dots = static_cast<std::size_t>(W) * H;
		std::size_t n = 0;
		for (std::size_t i = 0; i < dots; ++i) {
			bool same = true;
			for (std::size_t t = 0; t < 3; ++t)
				same &= !std::memcmp(&a[(t * dots + i) * 4], &b[(t * dots + i) * 4], 16);
			n += !same;
		}
		return n;
	}
};

int main(int argc, char** argv)
{
	std::set_terminate([] {
		try {
			if (const auto e = std::current_exception())
				std::rethrow_exception(e);
		} catch (const std::exception& e) {
			Say(false, std::string("stopped: ") + e.what());
		} catch (...) {
		}
		std::_Exit(3);
	});
	if (argc < 4)
		return 2;
	shaders = argv[1];
	const bool warp = std::string(argv[2]) == "warp";
	Must(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "renderer");
	for (int i = 3; i < argc; ++i)
		ReadCache(argv[i]);
	MakeMesh();

	// One type's groups out of the cache with some of their numbers empty, and groups of sizes that try the runs' ends
	const auto biggest = std::max_element(types.begin(), types.end(), [](const auto& a, const auto& b) { return a.second.size() < b.second.size(); });
	const auto& all = biggest->second;
	std::vector<Tufts> cutTo;
	for (const uint32_t count : { 1u, 31u, 32u, 33u, 64u, 65u }) {
		Tufts t = all[count % all.size()];
		if (t.Count() >= count)
			t.data.resize(count * 16ull), cutTo.push_back(std::move(t));
	}
	std::vector<const Tufts*> some, many;
	for (const auto& t : cutTo)
		some.push_back(&t), some.push_back(nullptr);
	for (std::size_t i = 0; i < all.size() && some.size() < (warp ? 24u : 60u); ++i)
		some.push_back(&all[i]);
	some.resize(954);
	some.push_back(some[12]);  // a number near the end of the table of fades, and near the camera
	for (const auto& t : all)
		if (many.size() < kMostGroups)
			many.push_back(&t);
	Shape few = MakeShape(some), field = MakeShape(many);
	std::printf("%s: %s, %zu groups of the real cache, %zu tufts; the small set %zu tufts\n", warp ? "software renderer" : "graphics card", biggest->first.c_str(), many.size(), TuftsOf(field), TuftsOf(few));

	Store store;
	if (!store.Open(device.Get(), context.Get()))
		return Say(false, "the store opens"), 1;
	PutAll(store, few);
	const Tufts& middle = *some[12];
	const Look look = MakeLook(middle, 0.7f, -0.15f, 900, 1800);
	Bind(look);

	// ---- every corner, to the last bit, in every kind of grass shader ----
	std::map<std::string, std::vector<float>> plainOnes;
	for (const auto& defines : Every({ "GRASS_LIGHTING", "WIND", "GRASS_COLLISION", "RENDER_DEPTH", "DO_ALPHA_TEST", "LOOK" })) {
		const Vs plain = MakeVs(defines, false), joined = MakeVs(defines, true);
		const auto layout = MakeLayout(plain);
		const auto runs = RunsOf(few);
		Store::Place place;
		const auto apart = Stream(plain, TuftsOf(few), [&] { DrawApart(few, layout.Get()); });
		const auto once = Stream(joined, PlacesOf(few), [&] { DrawJoined(store, runs, place, layout.Get()); });
		bundled = false;
		const auto single = Stream(joined, PlacesOf(few), [&] { DrawJoined(store, runs, place, layout.Get()); });
		bundled = true;
		Difference d = Compare(few, plain, apart, once);
		d.wrong += Compare(few, plain, apart, single).wrong;
		const bool inputs = SameInputs(plain, joined), outputs = plain.outputs == joined.outputs;
		Say(!d.wrong && !d.notHidden && d.filling && inputs && outputs, Names(defines) + ": " + std::to_string(d.tufts) + " tufts, " + std::to_string(d.wrong) + " differ in a bit; " + std::to_string(d.filling) + " places of filling, " +
																			std::to_string(d.notHidden) + " would show" + (inputs ? "" : "; INPUTS DIFFER") + (outputs ? "" : "; OUTPUTS DIFFER"));
		if (const auto kind = Names(defines); kind == "GRASS_LIGHTING" || kind == "GRASS_LIGHTING WIND" || kind == "GRASS_LIGHTING WIND GRASS_COLLISION")
			plainOnes[kind] = apart;  // (all 64 would be gigabytes)
	}
	Say(plainOnes["GRASS_LIGHTING"] != plainOnes["GRASS_LIGHTING WIND"] && plainOnes["GRASS_LIGHTING WIND"] != plainOnes["GRASS_LIGHTING WIND GRASS_COLLISION"], "  the wind and the feet in this test do move the grass");

	const std::vector<D3D_SHADER_MACRO> served{ { "GRASS_LIGHTING", nullptr }, { "WIND", nullptr }, { "GRASS_COLLISION", nullptr }, { "LOOK", nullptr } };
	const Vs plain = MakeVs(served, false), joined = MakeVs(served, true);
	const auto layout = MakeLayout(plain);
	const auto apart = Stream(plain, TuftsOf(few), [&] { DrawApart(few, layout.Get()); });
	const auto tryIt = [&](const Vs& vs, Store& from, const std::vector<uint32_t>& runs) {
		Store::Place place;
		return Compare(few, plain, apart, Stream(vs, PlacesOf(few), [&] { DrawJoined(from, runs, place, layout.Get()); }));
	};

	// ---- faults it must see ----
	{
		auto runs = RunsOf(few);
		for (auto& run : runs)
			if (run >> kRunBits == 954)
				run = PackRun(run & (kMostRuns - 1), 953);
		const auto d = tryIt(joined, store, runs);
		Say(d.wrong > 0 && d.wrong < d.tufts, "  planted: one group with its neighbour's number: " + std::to_string(d.wrong) + " tufts differ");
		runs = RunsOf(few);
		std::swap(runs[runs.size() / 2], runs[runs.size() / 2 + 1]);
		Say(tryIt(joined, store, runs).wrong > 0, "  planted: two runs changed over: seen");
		for (const auto& [what, from, to] : { std::tuple{ "a tuft's third part read as the second", "Tufts[at + 2]", "Tufts[at + 1]" }, std::tuple{ "the place in the run one too far", "a_place % kTuftsInRun", "(a_place + 1) % kTuftsInRun" },
				 std::tuple{ "the group's number not read", "return run >> kRunBits", "return 0" }, std::tuple{ "the filling drawn", "return vsout;", "" },
				 std::tuple{ "the corner a place off", "a_corner + 0.5", "a_corner + 1.5" } }) {
			const Vs bad = MakeVs(served, true, { from, to });
			const auto seen = tryIt(bad, store, RunsOf(few));
			Say(seen.wrong + seen.notHidden > 0, std::string("  planted: ") + what + ": " + std::to_string(seen.wrong) + " tufts differ, " + std::to_string(seen.notHidden) + " places of filling show");
		}
		Tufts odd = *some[12];
		odd.data[37] ^= 1;  // the last bit of one number of one tuft
		Store other;
		other.Open(device.Get(), context.Get());
		Shape copy = few;
		copy.groups[12] = &odd;
		PutAll(other, copy);
		const auto one = tryIt(joined, other, RunsOf(copy));
		Say(one.wrong == 1, "  planted: one bit of one tuft: " + std::to_string(one.wrong) + " tuft differs");
	}

	// ---- a long session of the store: loaded and left, grown, shrunk, the list begun anew many times ----
	{
		Store session;
		session.Open(device.Get(), context.Get());
		Shape live = few;
		std::vector<bool> in(live.groups.size());
		std::vector<std::pair<uint32_t, uint32_t>> others;
		for (int step = 0; step < 6000; ++step) {
			const std::size_t i = dice() % live.groups.size();
			if (live.groups[i]) {
				if (in[i])
					session.Give(live.first[i], RunsFor(live.groups[i]->Count()));
				else
					live.first[i] = *session.Put(live.groups[i]->data.data(), live.groups[i]->Count(), live.kind);
				in[i] = !in[i];
			}
			const std::size_t f = dice() % field.groups.size();
			if (others.size() < 2600 && step < 4500) {
				others.push_back({ *session.Put(field.groups[f]->data.data(), field.groups[f]->Count(), field.kind), RunsFor(field.groups[f]->Count()) });
			} else if (!others.empty()) {
				const std::size_t o = dice() % others.size();
				session.Give(others[o].first, others[o].second);
				others[o] = others.back();
				others.pop_back();
			}
		}
		while (others.size() > 40)
			session.Give(others.back().first, others.back().second), others.pop_back();
		for (std::size_t i = 0; i < live.groups.size(); ++i)
			if (live.groups[i] && !in[i])
				live.first[i] = *session.Put(live.groups[i]->data.data(), live.groups[i]->Count(), live.kind);
		const uint32_t size = session.Size(), used = session.Used(), moves = session.Moves();
		Say(!tryIt(joined, session, RunsOf(live)).wrong, "after 6,000 loads and leaves the same tufts, to the bit: store " + std::to_string(size / 1024) + " MB, made anew " + std::to_string(moves) + " times, " + std::to_string(used / 1024) + " MB in it");
		const auto stale = RunsOf(live);
		const bool wide = session.Wide();
		const bool shrunk = session.Shrink([&](auto&& move) {
			for (auto& o : others)
				move(o.first, o.second);
			for (std::size_t i = live.groups.size(); i--;)
				if (live.groups[i])
					move(live.first[i], RunsFor(live.groups[i]->Count()));
		});
		Say(wide && shrunk && session.Size() < size && session.Used() == used && session.Gaps() == 1 && !tryIt(joined, session, RunsOf(live)).wrong, "shrunk to " + std::to_string(session.Size() / 1024) + " MB: the same tufts");
		Say(tryIt(joined, session, stale).wrong > 0, "  planted: a list from before that: seen");
		const auto runs = RunsOf(live);
		std::vector<uint32_t> filler(70000, runs[0]);
		Store::Place kept;
		session.List(runs, kept);
		const uint32_t round = kept.round;
		bool same = session.List(runs, kept) && kept.round == round;
		for (int i = 0; i < 60; ++i) {
			Store::Place p;
			same &= session.List(filler, p);
		}
		same &= session.List(runs, kept) && kept.round != round;
		const auto d = Compare(live, plain, apart, Stream(joined, PlacesOf(live), [&] { DrawJoined(session, runs, kept, layout.Get()); }));
		Say(same && !d.wrong, "the list begun anew four times: what stood in it is written again, and right");
		std::vector<uint32_t> tooMany(Store::kList + 1, 0);
		Store::Place p;
		Say(!session.List(tooMany, p), "a list longer than there is room for is refused");
		Store little;
		little.most = Store::kFirstSize;
		little.Open(device.Get(), context.Get());
		std::size_t fits = 0;
		while (little.Put(field.groups[fits % field.groups.size()]->data.data(), field.groups[fits % field.groups.size()]->Count(), field.kind))
			++fits;
		Say(little.Refused() == Store::Trouble::Full && little.Size() == Store::kFirstSize && little.Used() > little.Size() * 9 / 10, "full at its limit after " + std::to_string(fits) + " groups, and says so");
		session.Drop();
		Say(!session.Size() && !session.Used() && session.Open(device.Get(), context.Get()), "let go, and there again");
	}

	// ---- pictures ----
	{
		Store big;
		big.Open(device.Get(), context.Get());
		PutAll(big, field);
		auto before = served;
		before.push_back({ "RENDER_DEPTH", nullptr });
		before.push_back({ "DO_ALPHA_TEST", nullptr });
		const Vs plainDepth = MakeVs(before, false), joinedDepth = MakeVs(before, true);
		Screen screen(served);
		std::size_t dots = 0, wrong = 0, holes = 0, dropped = 0, droppedWrong = 0, early = 0, apartDraws = 0;
		const int views = warp ? 3 : 16;
		// Where two tufts have a dot at the same depth, the last one drawn has it: for a fair comparison the separate draws have the store's order
		std::vector<Tufts> sorted;
		std::vector<const Tufts*> sortedOnes;
		{
			const Spread spread;
			std::vector<uint32_t> order;
			for (const auto* g : field.groups) {
				Tufts t = *g;
				spread.Order(g->data.data(), g->Count(), field.kind, order);
				for (uint32_t n = 0; n < g->Count(); ++n)
					std::memcpy(&t.data[n * 16ull], &g->data[order[n] * 16ull], kTuftBytes);
				sorted.push_back(std::move(t));
			}
			for (const auto& t : sorted)
				sortedOnes.push_back(&t);
		}
		const Shape apartField = MakeShape(sortedOnes);
		std::size_t ties = 0;
		for (int view = 0; view < views; ++view) {
			const Tufts& at = *field.groups[(view * 131u + 7) % field.groups.size()];
			const Look from = MakeLook(at, view * 1.1f, -0.1f - 0.02f * view, 1500.0f + 200 * (view % 5), view % 4 == 3 ? 0.0f : 1200.0f);
			Bind(from);
			const auto runs = RunsOf(field);
			Store::Place place;
			const auto a = screen.Draw(plainDepth, plain, [&] { DrawApart(apartField, layout.Get()); });
			ties += Screen::Different(a, screen.Draw(plainDepth, plain, [&] { DrawApart(field, layout.Get()); }));
			const auto b = screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, runs, place, layout.Get()); });
			dots += Screen::Grass(a), wrong += Screen::Different(a, b);
			// Where the colour's place were not the depth's, a dot would be missing: the depth alone says how many there should be
			const auto alone = screen.Draw(joinedDepth, joinedDepth, [&] { DrawJoined(big, runs, place, layout.Get()); });
			holes += Screen::Grass(alone) != Screen::Grass(b);
			// Without the groups that have wholly faded
			Fade fade{};
			std::memcpy(fade.clip, from.geometry.worldViewProj, sizeof(fade.clip));
			fade.start = from.geometry.start, fade.range = from.geometry.range, fade.cut = 50 / 255.0f;
			const auto shown = [&](std::size_t i) { return !fade.Gone(field.groups[i]->centre, field.groups[i]->half); };
			for (std::size_t i = 0; i < field.groups.size(); ++i)
				dropped += !shown(i), ++apartDraws;
			const auto less = RunsOf(field, shown);
			Store::Place lessPlace;
			droppedWrong += Screen::Different(a, screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, less, lessPlace, layout.Get()); }));
			fade.start -= 700;
			const auto tooFew = RunsOf(field, shown);
			Store::Place fewPlace;
			early += Screen::Different(a, screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, tooFew, fewPlace, layout.Get()); }));
		}
		Say(dots > 100000u * views && !wrong, std::to_string(views) + " pictures of 1600 x 900, " + std::to_string(dots) + " dots of grass: " + std::to_string(wrong) + " differ in colour, way since the last frame or normal (another order of tufts of the same depth changes " + std::to_string(ties) + ")");
		Say(!holes, "the colour lands on its own depth: no picture with a hole");
		Say(dropped && !droppedWrong, std::to_string(dropped) + " of " + std::to_string(apartDraws) + " groups left out as wholly faded: " + std::to_string(droppedWrong) + " dots differ");
		Say(early > 0, "  planted: left out 700 units too soon: " + std::to_string(early) + " dots differ");

		// ---- thinned with distance ----
		{
			std::size_t grass = 0, holed = 0, lost = 0, seen = 0, changed = 0, runsAll = 0, runsLeft = 0;
			for (int view = 0; view < views; ++view) {
				const Tufts& at = *field.groups[(view * 131u + 7) % field.groups.size()];
				const Look from = MakeLook(at, view * 1.1f, -0.1f - 0.02f * view, 9000, 2000);
				Bind(from);
				thinning = { { from.eye[0], from.eye[1], from.eye[2] }, 900.0f + 150 * (view % 5), view % 3 ? 0.25f : 0.06f }, wider = 0.5f * (view % 3);
				const auto whole = RunsOf(field), left = RunsOf(field, thinning);
				Thin tooSoon = thinning;
				tooSoon.from *= 0.7f;
				const auto fewer = RunsOf(field, tooSoon);
				Store::Place a, b, c, d;
				const auto pictureA = screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, whole, a, layout.Get()); });
				const auto pictureB = screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, left, b, layout.Get()); });
				const auto alone = screen.Draw(joinedDepth, joinedDepth, [&] { DrawJoined(big, left, b, layout.Get()); });
				seen += Screen::Different(pictureA, screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, fewer, c, layout.Get()); }));
				grass += Screen::Grass(pictureA), lost += Screen::Different(pictureA, pictureB), holed += Screen::Grass(alone) != Screen::Grass(pictureB);
				runsAll += whole.size(), runsLeft += left.size();
				thinning = {}, wider = 0;
				changed += Screen::Different(pictureA, screen.Draw(joinedDepth, joined, [&] { DrawJoined(big, whole, d, layout.Get()); }));
			}
			Say(runsLeft < runsAll * 6 / 10 && !lost && changed > grass / 20, "thinned: " + std::to_string(runsLeft * 100 / runsAll) + " of 100 runs handed over, the other tufts show nothing: " + std::to_string(lost) + " of " + std::to_string(grass) + " dots differ from all of them handed over");
			Say(!holed, "  the colour lands on its own depth there too");
			Say(seen > 0, "  planted: runs left out 30 percent too near: " + std::to_string(seen) + " dots differ");

			// Near enough for all: to the bit what it is without thinning (which is what the game draws)
			Bind(look);
			const auto runs = RunsOf(few);
			thinning = { { look.eye[0], look.eye[1], look.eye[2] }, 60000, 0.25f }, wider = 1;
			Say(!tryIt(joined, store, runs).wrong, "nearer than that no tuft is touched: the same bits");
			thinning = {}, wider = 0;
		}
		{
			// Walking up to it, 10 units a frame (a run is 6 at 60 frames a second): how far does a corner move on a picture 3440 dots wide
			// that it would not have moved without thinning?
			const Tufts& patch = *some[12];
			const Shape one = MakeShape({ &patch });
			Shape in = one;
			Store little;
			little.Open(device.Get(), context.Get());
			PutAll(little, in);
			const auto runs = RunsOf(in);
			const std::size_t places = PlacesOf(in), stride = joined.stride / 4;
			const auto jump = [&](const Vs& vs) {
				double worst = 0;
				std::vector<float> before;
				for (int step = 0; step < (warp ? 40 : 640); ++step) {
					const float away = (warp ? 5600 : 9500) - 10.0f * step;
					Look at = MakeLook(patch, 0.7f, -0.02f, 20000, 2000);
					Tufts moved;
					std::memcpy(moved.centre, patch.centre, 12), std::memcpy(moved.half, patch.half, 12);
					moved.centre[0] -= std::cos(0.7f) * away, moved.centre[1] -= std::sin(0.7f) * away;
					at = MakeLook(moved, 0.7f, -0.02f, 20000, 2000);
					Bind(at);
					std::vector<float> size(places * meshCount * 2);
					for (const bool thinned : { false, true }) {
						if (thinned)
							thinning = { { at.eye[0], at.eye[1], at.eye[2] }, 4000, 0.25f }, wider = 1;
						Store::Place place;
						const auto out = Stream(vs, places, [&] { DrawJoined(little, runs, place, layout.Get()); });
						thinning = {}, wider = 0;
						for (std::size_t c = 0; c < places * meshCount; ++c)
							for (int axis = 0; axis < 2; ++axis) {
								// A tuft that is not there is a point outside the picture: as small as it is, take it to stand at its root's place
								const float w = out[c * stride + 3], dots = out[c * stride + axis] / w * 1720;
								size[c * 2 + axis] = thinned ? (out[c * stride] == 2 ? NAN : dots - size[c * 2 + axis]) : dots;
							}
					}
					// The size of each leaf's edge, not its place: a tuft shrunk to a point has none
					if (!before.empty())
						for (std::size_t c = 0; c < size.size(); ++c)
							if (!std::isnan(size[c]) && !std::isnan(before[c]))
								worst = std::max(worst, static_cast<double>(std::fabs(size[c] - before[c])));
							else if (std::isnan(size[c]) != std::isnan(before[c]))
								worst = std::max(worst, 0.0);
					before = std::move(size);
				}
				return worst;
			};
			const double smooth = jump(joined);
			Say(smooth < 1, std::string("walking up from ") + (warp ? "5,600 to 5,200" : "9,500 to 3,100") + " units, 10 a step: thinning moves no corner by more than " + std::to_string(smooth) + " dots of 3,440 a step");
			const double hard = jump(MakeVs(served, true, { "saturate((share * (1 + kSoft) - a_rank) / (share * kSoft))", "(share > a_rank ? 1 : 0.01)" }));
			Say(hard > 2, "  planted: tufts that come all at once: " + std::to_string(hard) + " dots");
		}

		// ---- what it costs, on this PC and without the game: a hint, no promise ----
		if (!warp) {
			const Look from = MakeLook(*field.groups[7], 0.4f, -0.12f, 6000, 2000);
			Bind(from);
			const auto runs = RunsOf(field);
			D3D11_QUERY_DESC q{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
			ComPtr<ID3D11Query> whole, start, end;
			device->CreateQuery(&q, &whole);
			q.Query = D3D11_QUERY_TIMESTAMP;
			device->CreateQuery(&q, &start), device->CreateQuery(&q, &end);
			const auto time = [&](bool once, double& cpu, double& gpu) {
				std::vector<double> cpus, gpus;
				for (int i = 0; i < 60; ++i) {
					context->ClearDepthStencilView(screen.depthView.Get(), D3D11_CLEAR_DEPTH, 1, 0);
					context->OMSetRenderTargets(0, nullptr, screen.depthView.Get());
					context->OMSetDepthStencilState(screen.writes.Get(), 0);
					context->PSSetShader(screen.depthPs.Get(), nullptr, 0);
					context->VSSetShader((once ? joinedDepth : plainDepth).shader.Get(), nullptr, 0);
					context->Begin(whole.Get());
					context->End(start.Get());
					const auto t = std::chrono::steady_clock::now();
					Store::Place place;
					if (once)
						DrawJoined(big, runs, place, layout.Get());
					else
						DrawApart(field, layout.Get());
					cpus.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
					context->End(end.Get());
					context->End(whole.Get());
					D3D11_QUERY_DATA_TIMESTAMP_DISJOINT about;
					UINT64 a, b;
					while (context->GetData(whole.Get(), &about, sizeof(about), 0) != S_OK) {}
					while (context->GetData(start.Get(), &a, 8, 0) != S_OK) {}
					while (context->GetData(end.Get(), &b, 8, 0) != S_OK) {}
					gpus.push_back((b - a) * 1000.0 / about.Frequency);
				}
				std::sort(cpus.begin(), cpus.end()), std::sort(gpus.begin(), gpus.end());
				cpu = cpus[30], gpu = gpus[30];
			};
			double cpuA, gpuA, cpuB, gpuB;
			time(false, cpuA, gpuA);
			time(true, cpuB, gpuB);
			double cpuC, gpuC;
			bundled = false;
			time(true, cpuC, gpuC);
			bundled = true;
			std::printf("     cost of one pass of %zu groups, %zu tufts: apart %zu draws, %.3f ms handing over, %.3f ms on the card; at once 1 draw, %.3f ms and %.3f ms (tuft by tuft %.3f ms)\n", field.groups.size(), TuftsOf(field), field.groups.size(), cpuA, gpuA,
				cpuB, gpuB, gpuC);
		}
	}
	std::printf("%s: %d checks, %d failed\n", warp ? "software renderer" : "graphics card", checks, failures);
	return failures ? 1 : 0;
}
