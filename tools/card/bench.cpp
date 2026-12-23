// Dovakarn (GPL-3.0, 2026-12-23): runs compiled compute shaders on this PC's graphics card without the game, times each pass and writes out
// what they wrote. What to make, bind and run comes from a text file, one command a line (bench.py writes them):
//   texture <name> <1d|2d|array|3d|cube> <width> <height> <depth or slices> <mips> <format> [file: the first mip, tight]
//   constants <name> <file>            list <name> <bytes an entry> <file>       a structured buffer
//   sampler <name> <point|linear|less> <clamp|wrap|border>
//   shader <name> <file.cso>
//   pass <label> <shader> <x> <y> <z>  then, for this pass: t<slot> <texture>[@mip], u<slot> <texture>[@mip], b<slot> <constants>, s<slot> <sampler>
//   run <frames>                       all passes in order, each frame; prints "time <label> <median ms> <least> <nine in ten>"
//   forget                             the passes, not the textures
//   save <texture> <mip> <file>        tight, slices one after the other
//   swap <texture> <texture>           two names change places
// Exit code 0: all done.

#define NOMINMAX
#include <Windows.h>

#include <d3d11_1.h>
#include <winrt/base.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")

using winrt::com_ptr;

namespace
{
	[[noreturn]] void Stop(const std::string& a_why)
	{
		std::printf("STOPPED: %s\n", a_why.c_str());
		std::exit(2);
	}
	std::string File(const std::string& a_path)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f)
			Stop("no file " + a_path);
		return { std::istreambuf_iterator<char>(f), {} };
	}

	struct Format
	{
		DXGI_FORMAT code;
		uint32_t bytes;
	};
	const std::map<std::string, Format> kFormats = {
		{ "r8", { DXGI_FORMAT_R8_UNORM, 1 } },
		{ "rg8", { DXGI_FORMAT_R8G8_UNORM, 2 } },
		{ "rgba8", { DXGI_FORMAT_R8G8B8A8_UNORM, 4 } },
		{ "rgb10", { DXGI_FORMAT_R10G10B10A2_UNORM, 4 } },
		{ "rg11b10", { DXGI_FORMAT_R11G11B10_FLOAT, 4 } },
		{ "r16f", { DXGI_FORMAT_R16_FLOAT, 2 } },
		{ "rg16f", { DXGI_FORMAT_R16G16_FLOAT, 4 } },
		{ "rgba16f", { DXGI_FORMAT_R16G16B16A16_FLOAT, 8 } },
		{ "r16", { DXGI_FORMAT_R16_UNORM, 2 } },
		{ "rg16", { DXGI_FORMAT_R16G16_UNORM, 4 } },
		{ "r32f", { DXGI_FORMAT_R32_FLOAT, 4 } },
		{ "rg32f", { DXGI_FORMAT_R32G32_FLOAT, 8 } },
		{ "rgba32f", { DXGI_FORMAT_R32G32B32A32_FLOAT, 16 } },
	};

	com_ptr<ID3D11Device> device;
	com_ptr<ID3D11DeviceContext> context;

	struct Texture
	{
		std::string kind;
		uint32_t w = 0, h = 0, d = 0, mips = 0;
		Format format{};
		com_ptr<ID3D11Resource> resource;
		com_ptr<ID3D11ShaderResourceView> all;
		std::vector<com_ptr<ID3D11ShaderResourceView>> read;
		std::vector<com_ptr<ID3D11UnorderedAccessView>> write;
	};
	std::map<std::string, Texture> textures;
	std::map<std::string, com_ptr<ID3D11Buffer>> constants;
	std::map<std::string, com_ptr<ID3D11ShaderResourceView>> lists;
	std::map<std::string, com_ptr<ID3D11SamplerState>> samplers;
	std::map<std::string, com_ptr<ID3D11ComputeShader>> shaders;

	struct Bind
	{
		char what;
		uint32_t slot;
		std::string name;
		int mip;  // -1: all of it
	};
	struct Pass
	{
		std::string label, shader;
		uint32_t x, y, z;
		std::vector<Bind> binds;
	};
	std::vector<Pass> passes;

	void Must(HRESULT a_result, const std::string& a_what)
	{
		if (FAILED(a_result)) {
			char code[16];
			std::snprintf(code, sizeof(code), "%08lX", a_result);
			Stop(a_what + " " + code);
		}
	}

	void MakeTexture(std::istringstream& a_line)
	{
		std::string name, format, file;
		Texture t;
		a_line >> name >> t.kind >> t.w >> t.h >> t.d >> t.mips >> format >> file;
		if (!kFormats.contains(format))
			Stop("no format " + format);
		t.format = kFormats.at(format);
		const bool writes = t.kind != "cube" && t.kind != "1d";
		const UINT flags = D3D11_BIND_SHADER_RESOURCE | (writes ? D3D11_BIND_UNORDERED_ACCESS : 0);
		if (t.kind == "3d") {
			const D3D11_TEXTURE3D_DESC desc{ t.w, t.h, t.d, t.mips, t.format.code, D3D11_USAGE_DEFAULT, flags, 0, 0 };
			com_ptr<ID3D11Texture3D> made;
			Must(device->CreateTexture3D(&desc, nullptr, made.put()), name);
			t.resource = made;
		} else if (t.kind == "1d") {
			const D3D11_TEXTURE1D_DESC desc{ t.w, t.mips, 1, t.format.code, D3D11_USAGE_DEFAULT, flags, 0, 0 };
			com_ptr<ID3D11Texture1D> made;
			Must(device->CreateTexture1D(&desc, nullptr, made.put()), name);
			t.resource = made;
		} else {
			const D3D11_TEXTURE2D_DESC desc{ t.w, t.h, t.mips, t.d, t.format.code, { 1, 0 }, D3D11_USAGE_DEFAULT, flags, 0, t.kind == "cube" ? static_cast<UINT>(D3D11_RESOURCE_MISC_TEXTURECUBE) : 0u };
			com_ptr<ID3D11Texture2D> made;
			Must(device->CreateTexture2D(&desc, nullptr, made.put()), name);
			t.resource = made;
		}
		const auto view = [&](uint32_t a_from, uint32_t a_count, ID3D11ShaderResourceView** a_out) {
			D3D11_SHADER_RESOURCE_VIEW_DESC v{};
			v.Format = t.format.code;
			if (t.kind == "3d") {
				v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
				v.Texture3D = { a_from, a_count };
			} else if (t.kind == "1d") {
				v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE1D;
				v.Texture1D = { a_from, a_count };
			} else if (t.kind == "cube") {
				v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
				v.TextureCube = { a_from, a_count };
			} else if (t.kind == "array") {
				v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
				v.Texture2DArray = { a_from, a_count, 0, t.d };
			} else {
				v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				v.Texture2D = { a_from, a_count };
			}
			Must(device->CreateShaderResourceView(t.resource.get(), &v, a_out), name);
		};
		view(0, t.mips, t.all.put());
		t.read.resize(t.mips);
		t.write.resize(t.mips);
		for (uint32_t m = 0; m < t.mips; ++m) {
			view(m, 1, t.read[m].put());
			if (!writes)
				continue;
			D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
			u.Format = t.format.code;
			if (t.kind == "3d") {
				u.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
				u.Texture3D = { m, 0, UINT(-1) };
			} else if (t.kind == "array") {
				u.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
				u.Texture2DArray = { m, 0, t.d };
			} else {
				u.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
				u.Texture2D = { m };
			}
			Must(device->CreateUnorderedAccessView(t.resource.get(), &u, t.write[m].put()), name);
			const float zero[4]{};
			context->ClearUnorderedAccessViewFloat(t.write[m].get(), zero);
		}
		if (!file.empty()) {
			const auto data = File(file);
			const size_t slice = static_cast<size_t>(t.w) * t.h * t.format.bytes;
			if (data.size() != slice * t.d)
				Stop(name + ": the file has " + std::to_string(data.size()) + " bytes, not " + std::to_string(slice * t.d));
			if (t.kind == "3d")
				context->UpdateSubresource(t.resource.get(), 0, nullptr, data.data(), t.w * t.format.bytes, t.w * t.h * t.format.bytes);
			else
				for (uint32_t s = 0; s < t.d; ++s)
					context->UpdateSubresource(t.resource.get(), D3D11CalcSubresource(0, s, t.mips), nullptr, data.data() + slice * s, t.w * t.format.bytes, 0);
		}
		textures[name] = std::move(t);
	}

	void Save(std::istringstream& a_line)  // (not of a 1d one)
	{
		std::string name, file;
		uint32_t mip = 0;
		a_line >> name >> mip >> file;
		if (!textures.contains(name))
			Stop("no texture " + name);
		const auto& t = textures.at(name);
		com_ptr<ID3D11Resource> copy;
		if (t.kind == "3d") {
			D3D11_TEXTURE3D_DESC desc{ t.w, t.h, t.d, t.mips, t.format.code, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
			com_ptr<ID3D11Texture3D> made;
			Must(device->CreateTexture3D(&desc, nullptr, made.put()), "copy of " + name);
			copy = made;
		} else {
			D3D11_TEXTURE2D_DESC desc{ t.w, t.h, t.mips, t.d, t.format.code, { 1, 0 }, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, t.kind == "cube" ? static_cast<UINT>(D3D11_RESOURCE_MISC_TEXTURECUBE) : 0u };
			com_ptr<ID3D11Texture2D> made;
			Must(device->CreateTexture2D(&desc, nullptr, made.put()), "copy of " + name);
			copy = made;
		}
		context->CopyResource(copy.get(), t.resource.get());
		std::ofstream out(file, std::ios::binary);
		const uint32_t w = std::max(1u, t.w >> mip), h = std::max(1u, t.h >> mip), d = t.kind == "3d" ? std::max(1u, t.d >> mip) : 1;
		for (uint32_t s = 0; s < (t.kind == "3d" ? 1 : t.d); ++s) {
			D3D11_MAPPED_SUBRESOURCE m{};
			const UINT at = D3D11CalcSubresource(mip, s, t.mips);
			Must(context->Map(copy.get(), at, D3D11_MAP_READ, 0, &m), "reading " + name);
			for (uint32_t z = 0; z < d; ++z)
				for (uint32_t y = 0; y < h; ++y)
					out.write(static_cast<const char*>(m.pData) + static_cast<size_t>(m.DepthPitch) * z + static_cast<size_t>(m.RowPitch) * y, static_cast<std::streamsize>(w) * t.format.bytes);
			context->Unmap(copy.get(), at);
		}
	}

	void MakeSampler(std::istringstream& a_line)
	{
		std::string name, how, edge;
		a_line >> name >> how >> edge;
		const auto address = edge == "wrap" ? D3D11_TEXTURE_ADDRESS_WRAP : edge == "border" ? D3D11_TEXTURE_ADDRESS_BORDER : D3D11_TEXTURE_ADDRESS_CLAMP;
		D3D11_SAMPLER_DESC desc{};
		desc.Filter = how == "point" ? D3D11_FILTER_MIN_MAG_MIP_POINT : how == "less" ? D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		desc.AddressU = desc.AddressV = desc.AddressW = address;
		desc.ComparisonFunc = how == "less" ? D3D11_COMPARISON_LESS_EQUAL : D3D11_COMPARISON_NEVER;
		desc.MaxAnisotropy = 1;
		desc.MaxLOD = D3D11_FLOAT32_MAX;
		Must(device->CreateSamplerState(&desc, samplers[name].put()), name);
	}

	void Go(const Pass& a_pass)
	{
		ID3D11ShaderResourceView* noRead[24]{};
		ID3D11UnorderedAccessView* noWrite[8]{};
		context->CSSetShaderResources(0, 24, noRead);
		context->CSSetUnorderedAccessViews(0, 8, noWrite, nullptr);
		if (!shaders.contains(a_pass.shader))
			Stop("no shader " + a_pass.shader);
		context->CSSetShader(shaders.at(a_pass.shader).get(), nullptr, 0);
		for (const auto& b : a_pass.binds) {
			if (b.what == 'b') {
				if (!constants.contains(b.name))
					Stop("no constants " + b.name);
				auto* c = constants.at(b.name).get();
				context->CSSetConstantBuffers(b.slot, 1, &c);
			} else if (b.what == 's') {
				if (!samplers.contains(b.name))
					Stop("no sampler " + b.name);
				auto* s = samplers.at(b.name).get();
				context->CSSetSamplers(b.slot, 1, &s);
			} else if (b.what == 't' && lists.contains(b.name)) {
				auto* v = lists.at(b.name).get();
				context->CSSetShaderResources(b.slot, 1, &v);
			} else {
				if (!textures.contains(b.name))
					Stop("no texture " + b.name);
				const auto& t = textures.at(b.name);
				if (b.what == 't') {
					auto* v = b.mip < 0 ? t.all.get() : t.read.at(b.mip).get();
					context->CSSetShaderResources(b.slot, 1, &v);
				} else {
					auto* v = t.write.at(std::max(0, b.mip)).get();
					context->CSSetUnorderedAccessViews(b.slot, 1, &v, nullptr);
				}
			}
		}
		context->Dispatch(a_pass.x, a_pass.y, a_pass.z);
	}

	void Run(uint32_t a_frames)
	{
		constexpr uint32_t kUnderWay = 4;
		struct Slot
		{
			com_ptr<ID3D11Query> clock;
			std::vector<com_ptr<ID3D11Query>> marks;
			bool used = false;
		} slots[kUnderWay];
		const D3D11_QUERY_DESC c{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, q{ D3D11_QUERY_TIMESTAMP, 0 };
		for (auto& s : slots) {
			device->CreateQuery(&c, s.clock.put());
			s.marks.resize(passes.size() + 1);
			for (auto& m : s.marks)
				device->CreateQuery(&q, m.put());
		}
		std::map<std::string, std::vector<double>> times;
		std::vector<std::string> order;
		const auto take = [&](Slot& a_slot) {
			if (!a_slot.used)
				return;
			a_slot.used = false;
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
			while (context->GetData(a_slot.clock.get(), &clock, sizeof(clock), 0) == S_FALSE)
				YieldProcessor();
			std::vector<uint64_t> at(a_slot.marks.size());
			for (size_t i = 0; i < at.size(); ++i)
				while (context->GetData(a_slot.marks[i].get(), &at[i], 8, 0) == S_FALSE)
					YieldProcessor();
			if (clock.Disjoint)
				return;
			std::map<std::string, double> sums;
			for (size_t i = 0; i < passes.size(); ++i)
				sums[passes[i].label] += (at[i + 1] - at[i]) * 1000.0 / clock.Frequency;
			for (const auto& [label, ms] : sums)
				times[label].push_back(ms);
		};
		for (const auto& p : passes)
			if (std::ranges::find(order, p.label) == order.end())
				order.push_back(p.label);
		for (uint32_t n = 0; n < a_frames; ++n) {
			auto& s = slots[n % kUnderWay];
			take(s);
			context->Begin(s.clock.get());
			context->End(s.marks[0].get());
			for (size_t i = 0; i < passes.size(); ++i) {
				Go(passes[i]);
				context->End(s.marks[i + 1].get());
			}
			context->End(s.clock.get());
			context->Flush();
			s.used = true;
		}
		for (uint32_t n = 0; n < kUnderWay; ++n)
			take(slots[(a_frames + n) % kUnderWay]);
		for (const auto& label : order) {
			auto v = times[label];
			if (v.empty())
				Stop("no times");
			v.erase(v.begin(), v.begin() + v.size() / 5);  // (the card wakes up)
			std::ranges::sort(v);
			std::printf("time %s %.5f %.5f %.5f\n", label.c_str(), v[v.size() / 2], v.front(), v[v.size() * 9 / 10]);
		}
	}
}

int main(int a_count, char** a_words)
{
	if (a_count < 2)
		Stop("which file?");
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
	Must(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, device.put(), nullptr, context.put()), "no graphics card");
	std::ifstream script(a_words[1]);
	if (!script)
		Stop("no script");
	for (std::string text; std::getline(script, text);) {
		std::istringstream line(text);
		std::string what;
		if (!(line >> what))
			continue;
		if (what == "texture")
			MakeTexture(line);
		else if (what == "constants") {
			std::string name, file;
			line >> name >> file;
			auto data = File(file);
			data.resize((data.size() + 15) / 16 * 16);
			const D3D11_BUFFER_DESC desc{ static_cast<UINT>(data.size()), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
			const D3D11_SUBRESOURCE_DATA from{ data.data(), 0, 0 };
			constants[name] = nullptr;
			Must(device->CreateBuffer(&desc, &from, constants[name].put()), name);
		} else if (what == "list") {
			std::string name, file;
			uint32_t stride = 0;
			line >> name >> stride >> file;
			const auto data = File(file);
			const D3D11_BUFFER_DESC desc{ static_cast<UINT>(data.size()), D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride };
			const D3D11_SUBRESOURCE_DATA from{ data.data(), 0, 0 };
			com_ptr<ID3D11Buffer> buffer;
			Must(device->CreateBuffer(&desc, &from, buffer.put()), name);
			lists[name] = nullptr;
			Must(device->CreateShaderResourceView(buffer.get(), nullptr, lists[name].put()), name);
		} else if (what == "sampler")
			MakeSampler(line);
		else if (what == "shader") {
			std::string name, file;
			line >> name >> file;
			const auto code = File(file);
			shaders[name] = nullptr;
			Must(device->CreateComputeShader(code.data(), code.size(), nullptr, shaders[name].put()), name);
		} else if (what == "pass") {
			Pass p;
			line >> p.label >> p.shader >> p.x >> p.y >> p.z;
			passes.push_back(p);
		} else if (what == "run") {
			uint32_t frames = 0;
			line >> frames;
			Run(frames);
		} else if (what == "forget")
			passes.clear();
		else if (what == "save")
			Save(line);
		else if (what == "swap") {
			std::string a, b;
			line >> a >> b;
			std::swap(textures.at(a), textures.at(b));
		} else if (what.size() > 1 && std::string("tubs").contains(what[0]) && !passes.empty()) {
			Bind b{ what[0], static_cast<uint32_t>(std::stoi(what.substr(1))), {}, -1 };
			line >> b.name;
			if (const auto at = b.name.find('@'); at != std::string::npos) {
				b.mip = std::stoi(b.name.substr(at + 1));
				b.name.resize(at);
			}
			passes.back().binds.push_back(b);
		} else
			Stop("what is this: " + text);
	}
	return 0;
}
