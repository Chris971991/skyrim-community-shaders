// Dovakarn: runs the far shade's real shaders on this PC without the game (built and called by far.py). Opens no window.
//   far-gpu <Shaders> shadow <map.far> <numbers.f32> <shade.rg16> [times | land.rg16]   FarShadowCS over the whole map, as FarShade.cpp
//      fills it; land.rg16: what Terrain Shadows' own texture says there, same points and same range as the shade
//   far-gpu <Shaders> light <map.far> <numbers.f32> <shade.rg16> <points.f32> <out.f32>
//      points: x y z, units from the camera, nx ny nz 0 for each place; out: Terrain Shadows' own lookup on that shade, FarShade::Visibility
//   far-gpu <Shaders> composite <map.far> <numbers.f32> <width> <height> <reach> <defines,...>
//      the official composite and ours on the same made-up targets, every dot within 1.7 x reach units of the camera: the time of
//      both, and how many dots differ
// numbers.f32: sun x y z, camera x y, end of real shadows, softness, strength, woods, sky strength, open lift
#include "../../src/Dovakarn/FarShadeMap.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace DovakarnFarShade;

ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
std::filesystem::path shaders;

void Must(HRESULT hr, const char* what)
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

ComPtr<ID3D11ComputeShader> Compile(const std::string& source, const char* name, std::vector<D3D_SHADER_MACRO> defines, ComPtr<ID3DBlob>* kept = nullptr)
{
	defines.push_back({ "COMPUTESHADER", "" });
	defines.push_back({ nullptr, nullptr });
	Include include;
	ComPtr<ID3DBlob> code, errors;
	const HRESULT hr = D3DCompile(source.data(), source.size(), name, defines.data(), &include, "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
	if (FAILED(hr)) {
		std::printf("FAIL %s: %s\n", name, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
		std::exit(2);
	}
	ComPtr<ID3D11ComputeShader> shader;
	Must(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), name);
	if (kept)
		*kept = code;
	return shader;
}

template <class T>
std::vector<T> Bytes(const char* path)
{
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	if (!in) {
		std::printf("FAIL no %s\n", path);
		std::exit(2);
	}
	std::vector<T> out(static_cast<size_t>(in.tellg()) / sizeof(T));
	in.seekg(0);
	in.read(reinterpret_cast<char*>(out.data()), out.size() * sizeof(T));
	return out;
}

std::string Text(const char* file)
{
	std::ifstream in(shaders / file, std::ios::binary);
	return { (std::istreambuf_iterator<char>(in)), {} };
}

struct Map
{
	FarMapHead head{};
	ComPtr<ID3D11ShaderResourceView> heights, trees, sky;

	static ComPtr<ID3D11ShaderResourceView> Make(const uint8_t*& at, uint32_t w, uint32_t h, uint32_t mips, DXGI_FORMAT format)
	{
		const bool blocks = format != DXGI_FORMAT_R16_UNORM;
		std::vector<D3D11_SUBRESOURCE_DATA> parts(mips);
		for (uint32_t m = 0; m < mips; ++m) {
			const uint32_t a = std::max(1u, w >> m), b = std::max(1u, h >> m);
			parts[m] = { at, FarMapHead::RowBytes(a, blocks), 0 };
			at += FarMapHead::LevelBytes(a, b, blocks);
		}
		D3D11_TEXTURE2D_DESC desc{ w, h, mips, 1, format, { 1, 0 }, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		ComPtr<ID3D11Texture2D> t;
		ComPtr<ID3D11ShaderResourceView> v;
		Must(device->CreateTexture2D(&desc, parts.data(), &t), "map texture");
		Must(device->CreateShaderResourceView(t.Get(), nullptr, &v), "map view");
		return v;
	}
	explicit Map(const char* path)
	{
		const auto bytes = Bytes<uint8_t>(path);
		if (bytes.size() < sizeof(head) || (std::memcpy(&head, bytes.data(), sizeof(head)), !head.Fits()) || head.Bytes() != bytes.size()) {
			std::printf("FAIL %s is not a whole map\n", path);
			std::exit(2);
		}
		const uint8_t* at = bytes.data() + sizeof(head);
		heights = Make(at, head.width, head.height, head.mips, DXGI_FORMAT_R16_UNORM);
		trees = Make(at, head.width, head.height, head.treeMips, DXGI_FORMAT_BC5_UNORM);
		sky = Make(at, head.skyWidth, head.skyHeight, 1, DXGI_FORMAT_BC7_UNORM);
	}
};

ComPtr<ID3D11Buffer> Constants(const void* data, UINT bytes)
{
	D3D11_BUFFER_DESC desc{ (bytes + 15) / 16 * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	std::vector<uint8_t> whole(desc.ByteWidth);
	std::memcpy(whole.data(), data, bytes);
	D3D11_SUBRESOURCE_DATA init{ whole.data(), 0, 0 };
	ComPtr<ID3D11Buffer> b;
	Must(device->CreateBuffer(&desc, &init, &b), "constants");
	return b;
}

struct Target
{
	ComPtr<ID3D11Texture2D> texture;
	ComPtr<ID3D11ShaderResourceView> srv;
	ComPtr<ID3D11UnorderedAccessView> uav;
	D3D11_TEXTURE2D_DESC desc{};

	Target(uint32_t w, uint32_t h, DXGI_FORMAT format, const void* data = nullptr, UINT row = 0)
	{
		desc = { w, h, 1, 1, format, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
		D3D11_SUBRESOURCE_DATA init{ data, row, 0 };
		Must(device->CreateTexture2D(&desc, data ? &init : nullptr, &texture), "target");
		Must(device->CreateShaderResourceView(texture.Get(), nullptr, &srv), "target srv");
		Must(device->CreateUnorderedAccessView(texture.Get(), nullptr, &uav), "target uav");
	}
	void Save(const char* path, UINT pointBytes) const
	{
		auto d = desc;
		d.Usage = D3D11_USAGE_STAGING;
		d.BindFlags = 0;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Texture2D> s;
		Must(device->CreateTexture2D(&d, nullptr, &s), "staging");
		context->CopyResource(s.Get(), texture.Get());
		D3D11_MAPPED_SUBRESOURCE m{};
		Must(context->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m), "read back");
		std::ofstream out(path, std::ios::binary);
		for (UINT y = 0; y < d.Height; ++y)
			out.write(static_cast<const char*>(m.pData) + size_t(y) * m.RowPitch, std::streamsize(d.Width) * pointBytes);
		context->Unmap(s.Get(), 0);
	}
};

// Milliseconds on the graphics card of one go of a_draw, the middle of a_times
template <class F>
double Time(int a_times, F&& a_draw)
{
	D3D11_QUERY_DESC stamp{ D3D11_QUERY_TIMESTAMP, 0 }, whole{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
	std::vector<double> all;
	for (int i = 0; i < a_times; ++i) {
		ComPtr<ID3D11Query> a, b, d;
		device->CreateQuery(&stamp, &a);
		device->CreateQuery(&stamp, &b);
		device->CreateQuery(&whole, &d);
		context->Begin(d.Get());
		context->End(a.Get());
		a_draw();
		context->End(b.Get());
		context->End(d.Get());
		context->Flush();
		UINT64 t0 = 0, t1 = 0;
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT f{};
		while (context->GetData(d.Get(), &f, sizeof(f), 0) != S_OK)
			Sleep(0);
		while (context->GetData(a.Get(), &t0, 8, 0) != S_OK || context->GetData(b.Get(), &t1, 8, 0) != S_OK)
			Sleep(0);
		if (!f.Disjoint)
			all.push_back(double(t1 - t0) / double(f.Frequency) * 1000);
	}
	std::sort(all.begin(), all.end());
	return all.empty() ? -1 : all[all.size() / 2];
}

// The constants of a compiled shader, set by name
struct Filled
{
	struct Buffer { UINT slot; std::vector<uint8_t> bytes; };
	std::vector<Buffer> buffers;
	ComPtr<ID3D11ShaderReflection> look;

	explicit Filled(ID3DBlob* a_code)
	{
		Must(D3DReflect(a_code->GetBufferPointer(), a_code->GetBufferSize(), IID_PPV_ARGS(&look)), "reflect");
		D3D11_SHADER_DESC sh{};
		look->GetDesc(&sh);
		for (UINT i = 0; i < sh.ConstantBuffers; ++i) {
			D3D11_SHADER_BUFFER_DESC bd{};
			D3D11_SHADER_INPUT_BIND_DESC bind{};
			look->GetConstantBufferByIndex(i)->GetDesc(&bd);
			Must(look->GetResourceBindingDescByName(bd.Name, &bind), bd.Name);
			buffers.push_back({ bind.BindPoint, std::vector<uint8_t>((bd.Size + 15) / 16 * 16) });
		}
	}
	// a_name ends the variable's name (they stand in namespaces); a_member: of a struct
	template <class T>
	void Set(const std::string& a_name, const T& a_value, const char* a_member = nullptr)
	{
		D3D11_SHADER_DESC sh{};
		look->GetDesc(&sh);
		for (UINT i = 0; i < sh.ConstantBuffers; ++i) {
			auto* buffer = look->GetConstantBufferByIndex(i);
			D3D11_SHADER_BUFFER_DESC bd{};
			buffer->GetDesc(&bd);
			for (UINT v = 0; v < bd.Variables; ++v) {
				D3D11_SHADER_VARIABLE_DESC one{};
				auto* variable = buffer->GetVariableByIndex(v);
				variable->GetDesc(&one);
				if (!std::string(one.Name).ends_with(a_name))
					continue;
				UINT at = one.StartOffset;
				if (a_member) {
					D3D11_SHADER_TYPE_DESC type{};
					Must(variable->GetType()->GetMemberTypeByName(a_member)->GetDesc(&type), a_member);
					at += type.Offset;
				}
				std::memcpy(buffers[i].bytes.data() + at, &a_value, sizeof(T));
				return;
			}
		}
		std::printf("FAIL no constant %s\n", a_name.c_str());
		std::exit(2);
	}
	void Bind() const
	{
		for (const auto& b : buffers) {
			const auto made = Constants(b.bytes.data(), static_cast<UINT>(b.bytes.size()));
			context->CSSetConstantBuffers(b.slot, 1, made.GetAddressOf());
		}
	}
};

int main(int argc, char** argv)
{
	if (argc < 6)
		return 2;
	shaders = argv[1];
	const std::string mode = argv[2];
	Must(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "device");
	const Map map(argv[3]);
	const auto& h = map.head;
	const auto n = Bytes<float>(argv[4]);
	if (n.size() != 11)
		return 2;
	D3D11_SAMPLER_DESC sd{ D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {}, 0, D3D11_FLOAT32_MAX };
	ComPtr<ID3D11SamplerState> linear;
	Must(device->CreateSamplerState(&sd, &linear), "sampler");
	ID3D11SamplerState* samplers[2]{ linear.Get(), linear.Get() };
	context->CSSetSamplers(0, 2, samplers);

	if (mode == "shadow") {
		ShadowCB cb{};
		SetMap(cb, h);
		SetSun(cb, n.data(), n[6]);
		cb.camera[0] = n[3];
		cb.camera[1] = n[4];
		cb.realShadowEnd = n[5];
		cb.strength = n[7];
		cb.woods = n[8];
		cb.every = 1;
		cb.blend = 1;
		Target shade(h.width, h.height, DXGI_FORMAT_R16G16_UNORM);
		ComPtr<ID3D11ShaderResourceView> landView;
		const bool timed = argc > 6 && std::atoi(argv[6]) > 0;
		if (argc > 6 && !timed) {
			const auto land = Bytes<uint8_t>(argv[6]);
			if (land.size() != size_t(h.width) * h.height * 4)
				return 2;
			landView = Target(h.width, h.height, DXGI_FORMAT_R16G16_UNORM, land.data(), h.width * 4).srv;
			cb.hasLand = 1;
			cb.landScale[0] = cb.mapInvSize[0];
			cb.landScale[1] = cb.mapInvSize[1];
			cb.landOffset[0] = -h.originX * cb.mapInvSize[0];
			cb.landOffset[1] = -h.originY * cb.mapInvSize[1];
			cb.landRange[0] = ShadeLow(h);
			cb.landRange[1] = ShadeHigh(h);
		}
		const auto cs = Compile(Text("FarShade/FarShadowCS.hlsl"), "FarShadowCS", {});
		ID3D11ShaderResourceView* srvs[3]{ map.heights.Get(), map.trees.Get(), landView.Get() };
		context->CSSetShaderResources(0, 3, srvs);
		context->CSSetUnorderedAccessViews(0, 1, shade.uav.GetAddressOf(), nullptr);
		context->CSSetShader(cs.Get(), nullptr, 0);
		const auto buffer = Constants(&cb, sizeof(cb));
		context->CSSetConstantBuffers(0, 1, buffer.GetAddressOf());
		const auto all = [&] { context->Dispatch((h.width + 7) / 8, (h.height + 7) / 8, 1); };
		all();
		if (timed)
			std::printf("whole map %.3f ms\n", Time(std::atoi(argv[6]), all));
		if (timed) {  // one place of an 8 x 8 square in one of 4 bands: what a frame does
			cb.every = 8;
			const auto part = Constants(&cb, sizeof(cb));
			context->CSSetConstantBuffers(0, 1, part.GetAddressOf());
			std::printf("one frame's part %.4f ms\n", Time(200, [&] { context->Dispatch((h.width + 63) / 64, (h.height / 4 + 63) / 64, 1); }));
		}
		if (!timed)
			shade.Save(argv[5], 4);
		return 0;
	}
	if (mode == "light" && argc > 7) {
		const auto points = Bytes<float>(argv[6]);
		const UINT count = static_cast<UINT>(points.size() / 8);
		const auto stored = Bytes<uint8_t>(argv[5]);
		if (stored.size() != size_t(h.width) * h.height * 4)
			return 2;
		Target shade(h.width, h.height, DXGI_FORMAT_R16G16_UNORM, stored.data(), h.width * 4);
		const std::string source = R"(
#include "Common/SharedData.hlsli"
#include "TerrainShadows/TerrainShadows.hlsli"
#include "FarShade/FarShade.hlsli"
StructuredBuffer<float4> Points : register(t0);
RWStructuredBuffer<float2> Out : register(u0);
SamplerState Lin : register(s0);
[numthreads(256, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {
	uint i = id.x + id.y * 65536;
	uint n, s; Points.GetDimensions(n, s);
	if (i * 2 >= n) return;
	Out[i] = float2(TerrainShadows::GetTerrainShadow(Points[i * 2].xyz, Lin), FarShade::Visibility(Points[i * 2].xyz, Points[i * 2 + 1].xyz, Points[i * 2].w));
})";
		ComPtr<ID3DBlob> code;
		const auto cs = Compile(source, "light", {}, &code);
		// Where terraOccSettings sits in the shared constants is asked of the shader itself
		ComPtr<ID3D11ShaderReflection> look;
		Must(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&look)), "reflect");
		D3D11_SHADER_DESC sh{};
		look->GetDesc(&sh);
		D3D11_SHADER_BUFFER_DESC bd{};
		D3D11_SHADER_VARIABLE_DESC vd{};
		for (UINT i = 0; i < sh.ConstantBuffers && !vd.Size; ++i) {
			auto* buffer = look->GetConstantBufferByIndex(i);
			Must(buffer->GetDesc(&bd), "shared constants");
			for (UINT v = 0; v < bd.Variables && !vd.Size; ++v) {
				D3D11_SHADER_VARIABLE_DESC one{};
				buffer->GetVariableByIndex(v)->GetDesc(&one);
				if (std::string(one.Name).ends_with("terraOccSettings"))
					vd = one;
			}
		}
		if (vd.Size != 32) {
			std::printf("FAIL terraOccSettings is not where it was\n");
			return 2;
		}
		std::vector<uint8_t> feature(bd.Size);
		struct { uint32_t on; float scale[3], range[2], offset[2]; } terrain{ 1, { 1 / (h.width * h.unitsPerPoint), 1 / (h.height * h.unitsPerPoint), 1 }, { ShadeLow(h), ShadeHigh(h) },
			{ -h.originX / (h.width * h.unitsPerPoint), -h.originY / (h.height * h.unitsPerPoint) } };
		std::memcpy(feature.data() + vd.StartOffset, &terrain, sizeof(terrain));
		SkyCB sky{};
		SetSky(sky, h, n[9], n[8], n[10], 0.04f);
		const auto fb = Constants(feature.data(), static_cast<UINT>(feature.size())), sb = Constants(&sky, sizeof(sky));
		context->CSSetConstantBuffers(6, 1, fb.GetAddressOf());
		context->CSSetConstantBuffers(7, 1, sb.GetAddressOf());

		const auto structured = [&](UINT stride, UINT num, const void* data, UINT bind) {
			D3D11_BUFFER_DESC d{ stride * num, D3D11_USAGE_DEFAULT, bind, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride };
			D3D11_SUBRESOURCE_DATA init{ data, 0, 0 };
			ComPtr<ID3D11Buffer> b;
			Must(device->CreateBuffer(&d, data ? &init : nullptr, &b), "buffer");
			return b;
		};
		const auto in = structured(16, count * 2, points.data(), D3D11_BIND_SHADER_RESOURCE), out = structured(8, count, nullptr, D3D11_BIND_UNORDERED_ACCESS);
		ComPtr<ID3D11ShaderResourceView> inView;
		ComPtr<ID3D11UnorderedAccessView> outView;
		Must(device->CreateShaderResourceView(in.Get(), nullptr, &inView), "in");
		Must(device->CreateUnorderedAccessView(out.Get(), nullptr, &outView), "out");
		context->CSSetShaderResources(0, 1, inView.GetAddressOf());
		context->CSSetShaderResources(60, 1, shade.srv.GetAddressOf());
		ID3D11ShaderResourceView* maps[3]{ map.heights.Get(), map.trees.Get(), map.sky.Get() };
		context->CSSetShaderResources(20, 3, maps);
		context->CSSetUnorderedAccessViews(0, 1, outView.GetAddressOf(), nullptr);
		context->CSSetShader(cs.Get(), nullptr, 0);
		context->Dispatch(256, (count + 65535) / 65536, 1);
		D3D11_BUFFER_DESC d{};
		out->GetDesc(&d);
		d.Usage = D3D11_USAGE_STAGING;
		d.BindFlags = 0;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Buffer> s;
		Must(device->CreateBuffer(&d, nullptr, &s), "staging");
		context->CopyResource(s.Get(), out.Get());
		D3D11_MAPPED_SUBRESOURCE m{};
		Must(context->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m), "read back");
		std::ofstream(argv[7], std::ios::binary).write(static_cast<const char*>(m.pData), std::streamsize(count) * 8);
		return 0;
	}
	if (mode == "composite" && argc > 7) {
		const UINT w = std::atoi(argv[5]), t = std::atoi(argv[6]);
		const float reach = static_cast<float>(std::atof(argv[7]));
		std::vector<std::string> names;
		for (std::string rest = argc > 8 ? argv[8] : ""; !rest.empty();) {
			const auto cut = rest.find(',');
			names.push_back(rest.substr(0, cut));
			rest = cut == std::string::npos ? "" : rest.substr(cut + 1);
		}
		std::vector<D3D_SHADER_MACRO> defines;
		for (const auto& name : names)
			defines.push_back({ name.c_str(), "" });
		std::mt19937 dice(5);
		std::vector<uint16_t> depths;
		const auto made = [&](DXGI_FORMAT a_format, UINT a_numbers) {
			std::vector<uint16_t> data(size_t(w) * t * a_numbers);
			for (auto& v : data)
				v = static_cast<uint16_t>(dice() % 65000);  // never 1: that is the sky's depth
			if (a_numbers == 1)
				depths = data;
			return Target(w, t, a_format, data.data(), w * a_numbers * 2);
		};
		std::vector<Target> in;
		for (int i = 0; i < 14; ++i)
			in.push_back(i == 4 ? made(DXGI_FORMAT_R16_UNORM, 1) : made(DXGI_FORMAT_R16G16B16A16_UNORM, 4));
		std::vector<std::vector<uint8_t>> seen;
		// The last one: Skylighting's least light raised near by, as the look does it at noon
		for (const auto& [file, least] : { std::pair{ "DeferredCompositeCS.hlsl", 0.04f }, std::pair{ "FarShade/FarCompositeCS.hlsl", 0.04f }, std::pair{ "FarShade/FarCompositeCS.hlsl", 0.15f } }) {
			ComPtr<ID3DBlob> code;
			const auto before = std::chrono::steady_clock::now();
			const auto cs = Compile(Text(file), file, defines, &code);
			const double compile = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
			Filled filled(code.Get());
			const float inverse[16]{ reach, 0, 0, 0, 0, reach, 0, 0, 0, 0, reach, 0, 0, 0, 0, 1 }, same[16]{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
			const float dim[4]{ float(w), float(t), 1.0f / w, 1.0f / t }, one[4]{ 1, 1, 1, 1 }, camera[4]{ n[3], n[4], 1000, 0 };
			filled.Set("CameraViewProjInverse", inverse);
			filled.Set("CameraViewInverse", same);
			filled.Set("BufferDim", dim);
			filled.Set("DynamicResolutionParams2", one);
			if (std::string(file).starts_with("Far"))
				filled.Set("CameraPosAdjust", camera);
			const float red[4]{ 1.2f, 0, 0, 0.2f }, green[4]{ 1.4f, 0, 0, 0.2f }, blue[4]{ 1.7f, 0, 0, 0.2f };
			filled.Set("AmbientSHR", red);
			filled.Set("AmbientSHG", green);
			filled.Set("AmbientSHB", blue);
			if (std::ranges::find(names, "SKYLIGHTING") != names.end())
				filled.Set("skylightingSettings", least, "MinDiffuseVisibility");
			filled.Bind();
			SkyCB sky{};
			SetSky(sky, h, n[9], n[8], n[10], 0.04f);
			const auto sb = Constants(&sky, sizeof(sky));
			context->CSSetConstantBuffers(7, 1, sb.GetAddressOf());
			std::vector<ID3D11ShaderResourceView*> views;
			for (size_t i = 0; i < in.size(); ++i)
				views.push_back(i >= 6 && i <= 8 ? nullptr : in[i].srv.Get());  // t6, t7 cubes, t8 Skylighting's probes: nothing there reads 0
			context->CSSetShaderResources(0, static_cast<UINT>(views.size()), views.data());
			ID3D11ShaderResourceView* maps[3]{ map.heights.Get(), map.trees.Get(), map.sky.Get() };
			context->CSSetShaderResources(20, 3, maps);
			Target normals(w, t, DXGI_FORMAT_R16G16B16A16_FLOAT), motion(w, t, DXGI_FORMAT_R16G16_FLOAT);
			// The same light for both to begin with
			std::vector<float> light(size_t(w) * t * 4);
			std::mt19937 again(9);
			for (auto& v : light)
				v = float(again() % 1000) / 1000;
			Target whole(w, t, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), w * 16);
			ID3D11UnorderedAccessView* uavs[3]{ whole.uav.Get(), normals.uav.Get(), motion.uav.Get() };
			context->CSSetUnorderedAccessViews(0, 3, uavs, nullptr);
			context->CSSetShader(cs.Get(), nullptr, 0);
			const auto all = [&] { context->Dispatch((w + 7) / 8, (t + 7) / 8, 1); };
			all();
			whole.Save("composite.tmp", 16);
			seen.push_back(Bytes<uint8_t>("composite.tmp"));
			std::filesystem::remove("composite.tmp");
			std::printf("%s: %.3f ms, compiled in %.1f s\n", file, Time(60, all), compile);
		}
		const auto *a = reinterpret_cast<const float*>(seen[0].data()), *b = reinterpret_cast<const float*>(seen[1].data()), *raised = reinterpret_cast<const float*>(seen[2].data());
		size_t other = 0, bad = 0, moved[2]{};
		for (size_t i = 0; i < size_t(w) * t; ++i) {
			const float x = 2 * (i % w + 0.5f) / w - 1, y = 2 * (i / w + 0.5f) / t - 1, z = depths[i] / 65535.0f, away = std::sqrt(x * x + y * y + z * z) * reach;
			if (away < 9000 || away > 14050)
				moved[away > 9000] += std::memcmp(b + i * 4, raised + i * 4, 16) != 0;
		}
		double before = 0, after = 0, most = 0;
		for (size_t i = 0; i < size_t(w) * t; ++i, a += 4, b += 4) {
			other += std::memcmp(a, b, 16) != 0;
			bad += !(std::isfinite(b[0]) && std::isfinite(b[1]) && std::isfinite(b[2]) && b[0] >= 0 && b[1] >= 0 && b[2] >= 0);
			before += a[0] + a[1] + a[2];
			most = std::max({ most, std::abs(double(a[0]) - b[0]), std::abs(double(a[1]) - b[1]), std::abs(double(a[2]) - b[2]) });
			after += b[0] + b[1] + b[2];
		}
		std::printf("more light in the shade near by: %zu dots within 9,000 units change, %zu past 14,000\n", moved[0], moved[1]);
		std::printf("dots that differ: %.4f%%, by at most %.7f of 255 steps, not a number or below nothing: %zu, light %.3f of the official\n", 100.0 * other / (size_t(w) * t), most * 255, bad, after / before);
		return 0;
	}
	return 2;
}
