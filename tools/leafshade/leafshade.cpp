// Dovakarn (GPL-3.0, 2026-12-23): see leafshade.py. Draws the scene it is given into a shadow map in several ways, one after the other within
// every round, and prints each way's time on the card and how many dots of the map differ from the first way's.
#define NOMINMAX
#include <Windows.h>

#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

using winrt::com_ptr;

namespace
{
	constexpr UINT kSide = 8192;

	[[noreturn]] void Stop(const std::string& a_why)
	{
		std::printf("STOPPED: %s\n", a_why.c_str());
		std::exit(2);
	}
	void Must(HRESULT a_result, const char* a_what)
	{
		if (FAILED(a_result))
			Stop(std::string(a_what) + " " + std::to_string(static_cast<unsigned>(a_result)));
	}
	std::string File(const std::string& a_path)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f)
			Stop("no file " + a_path);
		return { std::istreambuf_iterator<char>(f), {} };
	}

	// The game's own sum for a leaf in a shadow map (package/Shaders/Utility.hlsl, RENDER_SHADOWMAP with ALPHA_TEST), without what a tree's sway adds.
	constexpr const char* kShader = R"(
struct V { float4 at : SV_Position; float4 uv : TEXCOORD2; };
V vs(float3 p : POSITION, float2 uv : TEXCOORD) { V v; v.at = float4(p, 1); v.uv = float4(p.z, 1, uv); return v; }
Texture2D<float4> leaf : register(t0); SamplerState how : register(s0);
cbuffer C : register(b0) { float cut, bias; float2 none; }
float4 ps(V v) : SV_Target { float4 c = leaf.SampleBias(how, v.uv.zw, bias); if (c.w - cut < 0) discard; return float4(v.uv.xxx / v.uv.yyy, c.w); }
void psShort(V v) { if (leaf.SampleBias(how, v.uv.zw, bias).w - cut < 0) discard; }
float4 psSolid(V v) : SV_Target { return 1; }
)";
	com_ptr<ID3DBlob> Compile(const char* a_entry, const char* a_target)
	{
		com_ptr<ID3DBlob> code, wrong;
		if (FAILED(D3DCompile(kShader, std::strlen(kShader), "leaf", nullptr, nullptr, a_entry, a_target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), wrong.put())))
			Stop(static_cast<const char*>(wrong->GetBufferPointer()));
		return code;
	}

	struct Draw
	{
		UINT first, count;
		int picture;
		float cut;
		int twoSided;
		float nearest;  // to the sun
	};
	bool Block(DXGI_FORMAT f) { return f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM || f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB; }
	UINT Bytes(DXGI_FORMAT f) { return f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC1_UNORM_SRGB || f >= DXGI_FORMAT_BC4_TYPELESS && f <= DXGI_FORMAT_BC4_SNORM ? 8 : Block(f) ? 16 : 4; }
}

int main(int a_count, char** a_words)
{
	if (a_count < 4)
		return 2;
	const std::string folder = std::string(a_words[1]) + "\\";
	const float bias = static_cast<float>(std::atof(a_words[2]));
	const int runs = std::atoi(a_words[3]);

	com_ptr<ID3D11Device> device;
	com_ptr<ID3D11DeviceContext> context;
	Must(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put()), "a device");

	std::vector<com_ptr<ID3D11ShaderResourceView>> pictures;
	std::vector<Draw> draws;
	std::istringstream scene(File(folder + "scene.txt"));
	for (std::string line; std::getline(scene, line);) {
		std::istringstream l(line);
		std::string word;
		l >> word;
		if (word == "draw") {
			Draw d{};
			l >> d.first >> d.count >> d.picture >> d.cut >> d.twoSided >> d.nearest;
			draws.push_back(d);
			continue;
		}
		UINT format, w, h, mips;
		std::string name;
		l >> format >> w >> h >> mips >> name;
		const auto bytes = File(folder + name);
		const auto f = static_cast<DXGI_FORMAT>(format);
		std::vector<D3D11_SUBRESOURCE_DATA> levels;
		size_t at = 0;
		for (UINT m = 0; m < mips; ++m) {
			const UINT mw = std::max(1u, w >> m), mh = std::max(1u, h >> m), row = Block(f) ? (mw + 3) / 4 * Bytes(f) : mw * 4, size = row * (Block(f) ? (mh + 3) / 4 : mh);
			if (at + size > bytes.size())
				break;
			levels.push_back({ bytes.data() + at, row, 0 });
			at += size;
		}
		const D3D11_TEXTURE2D_DESC desc{ w, h, static_cast<UINT>(levels.size()), 1, f, { 1, 0 }, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		com_ptr<ID3D11Texture2D> t;
		Must(device->CreateTexture2D(&desc, levels.data(), t.put()), "a picture");
		Must(device->CreateShaderResourceView(t.get(), nullptr, pictures.emplace_back().put()), "a picture's view");
	}
	com_ptr<ID3D11Buffer> buffers[3], constants;  // the triangles of each draw as in the model; nearest the sun first; the model's top first
	for (int b = 0; b < 3; ++b) {
		const auto corners = File(folder + (b == 0 ? "corners.bin" : b == 1 ? "corners-sun.bin" : "corners-top.bin"));
		const D3D11_BUFFER_DESC desc{ static_cast<UINT>(corners.size()), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
		const D3D11_SUBRESOURCE_DATA data{ corners.data(), 0, 0 };
		Must(device->CreateBuffer(&desc, &data, buffers[b].put()), "the corners");
	}
	{
		const D3D11_BUFFER_DESC c{ 16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
		Must(device->CreateBuffer(&c, nullptr, constants.put()), "constants");
	}
	const auto vsCode = Compile("vs", "vs_5_0"), psCode = Compile("ps", "ps_5_0"), shortCode = Compile("psShort", "ps_5_0"), solidCode = Compile("psSolid", "ps_5_0");
	com_ptr<ID3D11VertexShader> vs;
	com_ptr<ID3D11PixelShader> ps, psShort, psSolid;
	Must(device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, vs.put()), "vs");
	Must(device->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, ps.put()), "ps");
	Must(device->CreatePixelShader(shortCode->GetBufferPointer(), shortCode->GetBufferSize(), nullptr, psShort.put()), "psShort");
	Must(device->CreatePixelShader(solidCode->GetBufferPointer(), solidCode->GetBufferSize(), nullptr, psSolid.put()), "psSolid");
	com_ptr<ID3D11InputLayout> layout;
	const D3D11_INPUT_ELEMENT_DESC elements[] = { { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }, { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
	Must(device->CreateInputLayout(elements, 2, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), layout.put()), "layout");

	// The map as the game has it: 16 bit depth
	com_ptr<ID3D11Texture2D> map, read;
	com_ptr<ID3D11DepthStencilView> view;
	{
		D3D11_TEXTURE2D_DESC desc{ kSide, kSide, 1, 1, DXGI_FORMAT_R16_TYPELESS, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		Must(device->CreateTexture2D(&desc, nullptr, map.put()), "the map");
		const D3D11_DEPTH_STENCIL_VIEW_DESC v{ DXGI_FORMAT_D16_UNORM, D3D11_DSV_DIMENSION_TEXTURE2D, 0, {} };
		Must(device->CreateDepthStencilView(map.get(), &v, view.put()), "the map's view");
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		Must(device->CreateTexture2D(&desc, nullptr, read.put()), "the copy");
	}
	com_ptr<ID3D11RasterizerState> sides[2];
	for (int two = 0; two < 2; ++two) {
		D3D11_RASTERIZER_DESC r{ D3D11_FILL_SOLID, two ? D3D11_CULL_NONE : D3D11_CULL_NONE, FALSE, 0, 0, 0, FALSE, FALSE, FALSE, FALSE };
		Must(device->CreateRasterizerState(&r, sides[two].put()), "sides");
	}
	com_ptr<ID3D11DepthStencilState> depth;
	{
		D3D11_DEPTH_STENCIL_DESC d{ TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS_EQUAL, FALSE, 0, 0, {}, {} };
		Must(device->CreateDepthStencilState(&d, depth.put()), "depth");
	}
	const auto sampler = [&](D3D11_FILTER a_filter, UINT a_aniso, float a_bias) {
		com_ptr<ID3D11SamplerState> s;
		const D3D11_SAMPLER_DESC d{ a_filter, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, a_bias, a_aniso, D3D11_COMPARISON_NEVER, {}, 0, D3D11_FLOAT32_MAX };
		Must(device->CreateSamplerState(&d, s.put()), "sampler");
		return s;
	};
	std::vector<int> asGiven(draws.size()), byDepth, solidFirst;
	for (size_t i = 0; i < draws.size(); ++i)
		asGiven[i] = static_cast<int>(i);
	byDepth = solidFirst = asGiven;
	std::stable_sort(byDepth.begin(), byDepth.end(), [&](int a, int b) { return draws[a].nearest < draws[b].nearest; });
	std::stable_sort(solidFirst.begin(), solidFirst.end(), [&](int a, int b) { return (draws[a].picture < 0) > (draws[b].picture < 0); });

	struct Way
	{
		const char* name;
		com_ptr<ID3D11SamplerState> how;
		float bias;
		const std::vector<int>* order;
		ID3D11PixelShader* leaf;
		int what;  // 0 all, 1 only solid, 2 leaves without the test, 3 all, into a map that has them already
		int corners = 0;
	};
	const auto a8 = sampler(D3D11_FILTER_ANISOTROPIC, 8, 0), a4 = sampler(D3D11_FILTER_ANISOTROPIC, 4, 0), a2 = sampler(D3D11_FILTER_ANISOTROPIC, 2, 0), tri = sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR, 1, 0), bi = sampler(D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT, 1, 0);
	const std::vector<Way> ways = {
		{ "as the game: 8 times aniso, the upscaler's bias", a8, bias, &asGiven, ps.get(), 0 },
		{ "no bias", a8, 0, &asGiven, ps.get(), 0 },
		{ "aniso 4, bias", a4, bias, &asGiven, ps.get(), 0 },
		{ "aniso 2, bias", a2, bias, &asGiven, ps.get(), 0 },
		{ "aniso 2, no bias", a2, 0, &asGiven, ps.get(), 0 },
		{ "trilinear, bias", tri, bias, &asGiven, ps.get(), 0 },
		{ "bilinear, bias", bi, bias, &asGiven, ps.get(), 0 },
		{ "bilinear, no bias", bi, 0, &asGiven, ps.get(), 0 },
		{ "trilinear, bias 0", tri, 0, &asGiven, ps.get(), 0 },
		{ "bilinear, bias -1.5", bi, -1.5f, &asGiven, ps.get(), 0 },
		{ "bilinear, bias -2", bi, -2, &asGiven, ps.get(), 0 },
		{ "bilinear, bias -3", bi, -3, &asGiven, ps.get(), 0 },
		{ "aniso 2, bias -1.5", a2, -1.5f, &asGiven, ps.get(), 0 },
		{ "aniso 8, bias -1.58 (DLSS Quality)", a8, -1.58f, &asGiven, ps.get(), 0 },
		{ "aniso 8, bias -2", a8, -2, &asGiven, ps.get(), 0 },
		{ "a shorter shader", a8, bias, &asGiven, psShort.get(), 0 },
		{ "nearest the sun first", a8, bias, &byDepth, ps.get(), 0 },
		{ "each tree's triangles nearest the sun first", a8, bias, &asGiven, ps.get(), 0, 1 },
		{ "... and the trees too", a8, bias, &byDepth, ps.get(), 0, 1 },
		{ "each tree's triangles from its top down", a8, bias, &asGiven, ps.get(), 0, 2 },
		{ "... and the trees nearest the sun first", a8, bias, &byDepth, ps.get(), 0, 2 },
		{ "into a map that has them already", a8, bias, &asGiven, ps.get(), 3 },
		{ "solid first", a8, bias, &solidFirst, ps.get(), 0 },
		{ "only what is solid", a8, bias, &asGiven, ps.get(), 1 },
		{ "leaves without their holes", a8, bias, &asGiven, ps.get(), 2 },
		{ "as the game, again", a8, bias, &asGiven, ps.get(), 0 },
	};

	com_ptr<ID3D11Query> disjoint, from, to, pixels;
	const D3D11_QUERY_DESC qd{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, qt{ D3D11_QUERY_TIMESTAMP, 0 }, qp{ D3D11_QUERY_PIPELINE_STATISTICS, 0 };
	Must(device->CreateQuery(&qd, disjoint.put()), "query");
	Must(device->CreateQuery(&qt, from.put()), "query");
	Must(device->CreateQuery(&qt, to.put()), "query");
	Must(device->CreateQuery(&qp, pixels.put()), "query");
	const auto wait = [&](ID3D11Query* a_query, void* a_data, UINT a_size) {
		while (context->GetData(a_query, a_data, a_size, 0) == S_FALSE)
			SwitchToThread();
	};

	D3D11_VIEWPORT port{ 0, 0, kSide, kSide, 0, 1 };
	const auto draw = [&](const Way& w, bool a_count) {
		ID3D11Buffer* vb = buffers[w.corners].get();
		const UINT stride = 20, offset = 0;
		context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
		context->IASetInputLayout(layout.get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(vs.get(), nullptr, 0);
		context->RSSetViewports(1, &port);
		context->OMSetDepthStencilState(depth.get(), 0);
		if (w.what != 3)
			context->ClearDepthStencilView(view.get(), D3D11_CLEAR_DEPTH, 1, 0);
		context->OMSetRenderTargets(0, nullptr, view.get());
		ID3D11SamplerState* s = w.how.get();
		context->PSSetSamplers(0, 1, &s);
		ID3D11Buffer* cb = constants.get();
		context->PSSetConstantBuffers(0, 1, &cb);
		if (a_count)
			context->Begin(pixels.get());
		context->Begin(disjoint.get());
		context->End(from.get());
		for (const int i : *w.order) {
			const auto& d = draws[i];
			const bool leaf = d.picture >= 0;
			if (w.what == 1 && leaf)
				continue;
			if (leaf) {
				D3D11_MAPPED_SUBRESOURCE m;
				context->Map(constants.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
				const float c[4] = { d.cut, w.bias, 0, 0 };
				std::memcpy(m.pData, c, sizeof(c));
				context->Unmap(constants.get(), 0);
				ID3D11ShaderResourceView* v = pictures[d.picture].get();
				context->PSSetShaderResources(0, 1, &v);
			}
			context->RSSetState(sides[d.twoSided].get());
			context->PSSetShader(leaf && w.what != 2 ? w.leaf : nullptr, nullptr, 0);
			context->Draw(d.count, d.first);
		}
		context->End(to.get());
		context->End(disjoint.get());
		if (a_count)
			context->End(pixels.get());
		context->Flush();
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
		UINT64 a = 0, b = 0;
		wait(disjoint.get(), &dj, sizeof(dj));
		wait(from.get(), &a, sizeof(a));
		wait(to.get(), &b, sizeof(b));
		return dj.Disjoint ? -1.0 : static_cast<double>(b - a) * 1000.0 / static_cast<double>(dj.Frequency);
	};
	const auto image = [&] {
		context->CopyResource(read.get(), map.get());
		D3D11_MAPPED_SUBRESOURCE m;
		Must(context->Map(read.get(), 0, D3D11_MAP_READ, 0, &m), "the copy");
		std::vector<uint16_t> out(static_cast<size_t>(kSide) * kSide);
		for (UINT y = 0; y < kSide; ++y)
			std::memcpy(out.data() + static_cast<size_t>(y) * kSide, static_cast<const std::byte*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, kSide * 2);
		context->Unmap(read.get(), 0);
		return out;
	};

	std::vector<std::vector<double>> times(ways.size());
	for (int run = 0; run < runs; ++run)
		for (size_t w = 0; w < ways.size(); ++w)
			if (const double t = draw(ways[w], false); t >= 0 && run > 2)
				times[w].push_back(t);
	// What really hangs over each dot: 36 pictures a sixth of a dot apart, from the finest leaf pictures, and how much of the sun they let through
	std::vector<float> truth(static_cast<size_t>(kSide) * kSide);
	{
		const Way fine{ "", bi, -8, &asGiven, ps.get(), 0 };
		constexpr int kSteps = 6;
		for (int j = 0; j < kSteps * kSteps; ++j) {
			port.TopLeftX = (j % kSteps + 0.5f) / kSteps - 0.5f;
			port.TopLeftY = (j / kSteps + 0.5f) / kSteps - 0.5f;
			draw(fine, false);
			const auto one = image();
			for (size_t i = 0; i < one.size(); ++i)
				truth[i] += one[i] == 0xFFFF ? 1.0f / (kSteps * kSteps) : 0.0f;
		}
		port.TopLeftX = port.TopLeftY = 0;
	}
	// The light that comes through, over as many dots a side as the game's soft edge takes in
	const auto soft = [&](std::vector<float> a_open) {
		constexpr int kAcross = 5;
		std::vector<float> line(kSide);
		for (int pass = 0; pass < 2; ++pass)
			for (UINT y = 0; y < kSide; ++y) {
				const auto at = [&](UINT x) -> float& { return pass ? a_open[static_cast<size_t>(x) * kSide + y] : a_open[static_cast<size_t>(y) * kSide + x]; };
				float sum = 0;
				for (UINT x = 0; x < kSide; ++x) {
					line[x] = at(x);
					sum += line[x] - (x >= kAcross ? line[x - kAcross] : 0);
					if (x >= kAcross - 1)
						at(x - kAcross / 2) = sum / kAcross;
				}
			}
		return a_open;
	};
	truth = soft(std::move(truth));
	std::vector<uint16_t> first;
	std::printf("%-52s %8s %8s   %s\n", "way", "least", "median", "light let through against what is there, after the soft edge: by how much off, on the whole (hundredths) | dots that differ from the first way (of a thousand covered)");
	for (size_t w = 0; w < ways.size(); ++w) {
		draw(ways[w], true);
		D3D11_QUERY_DATA_PIPELINE_STATISTICS st{};
		wait(pixels.get(), &st, sizeof(st));
		const auto now = image();
		if (!w)
			first = now;
		uint64_t covered = 0, filled = 0, opened = 0, other = 0;
		for (size_t i = 0; i < now.size(); ++i) {
			covered += first[i] != 0xFFFF;
			if (now[i] == first[i])
				continue;
			if (first[i] == 0xFFFF)
				filled++;
			else if (now[i] == 0xFFFF)
				opened++;
			else
				other++;
		}
		std::vector<float> open(now.size());
		for (size_t i = 0; i < now.size(); ++i)
			open[i] = now[i] == 0xFFFF ? 1.0f : 0.0f;
		open = soft(std::move(open));
		double off = 0, whole = 0;
		uint64_t under = 0;
		for (size_t i = 0; i < now.size(); ++i)
			if (truth[i] < 0.999f || open[i] < 0.999f) {
				off += std::fabs(open[i] - truth[i]);
				whole += open[i] - truth[i];
				under++;
			}
		auto& t = times[w];
		std::sort(t.begin(), t.end());
		std::printf("%-52s %8.3f %8.3f   %5.2f %+5.2f | filled %.1f opened %.1f other depth %.1f   (%.0f million dots gone through, %.0f %% of the map covered)\n", ways[w].name, t.front(), t[t.size() / 2], off * 100 / under, whole * 100 / under, filled * 1000.0 / covered, opened * 1000.0 / covered, other * 1000.0 / covered,
			st.PSInvocations / 1e6, covered * 100.0 / now.size());
	}
	return 0;
}
