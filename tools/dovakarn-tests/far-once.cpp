// Dovakarn (GPL-3.0, 2026-12-23): tries the rules of src/Dovakarn/FarOnce.h without the game: a small copy of what the engine does with a
// shape (depth pass, lit pass, the three ways it tests depth) over every kind of shape, and the depth shader on Windows' own software card.
// far-once.py builds and runs it, and then plants faults that it has to find. Exit code 0: all held.

#define NOMINMAX
#include <Windows.h>

#include "Dovakarn/FarOnce.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <string>
#include <vector>
#include <winrt/base.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

using namespace DovakarnFarOnce;
using winrt::com_ptr;

namespace
{
	int failed = 0, checked = 0;
	void Fail(const std::string& a_what)
	{
		if (++failed <= 20)
			std::printf("FAILED: %s\n", a_what.c_str());
	}
// (a macro: the words are only put together when something failed, there are millions of checks)
#define Check(a_held, a_what) \
	do { \
		++checked; \
		if (!(a_held)) \
			Fail(a_what); \
	} while (0)

	// ---- the engine's side, from AE 106516 and 106517 (read with Ghidra, written anew) ----

	struct World  // what else can be about a shape
	{
		bool dither = false;       // it fades with a dot pattern, which is drawn into the depth too (the engine's second way to fade)
		bool lit = false;          // lights with shadows reach it: only a shape that receives shadows keeps the mark 0 then
		uint32_t technique = 1;    // its lit shader's flags
	};
	struct Pass
	{
		uint8_t mark;
		uint32_t number;
		bool operator==(const Pass&) const = default;
	};

	// Does the depth pass draw it (render mode 0xC). An alpha test cuts its holes there.
	bool EngineDepth(const Shape& a_s, const World& a_w)
	{
		return (a_s.alpha >= 1.0f || a_w.dither) && !(a_s.flags & kRefracts) && !(a_s.alphaFlags & kAlphaBlend) && !a_s.overlay;
	}
	// Its lit pass, just made; 9 stands for every way that tests depth for itself and blends. The lit shader cuts holes only then.
	Pass EnginePass(const Shape& a_s, const World& a_w)
	{
		const bool through = a_s.alpha < 1.0f || (a_s.alphaFlags & kAlphaBlend);
		const uint32_t cut = through && (a_s.alphaFlags & kAlphaTest) ? kCutsHoles : 0;
		const uint32_t number = kLitBase + (a_w.technique | cut);
		if (a_s.flags & kRefracts)
			return { 4, number };
		if (a_s.flags & kDecals)
			return { static_cast<uint8_t>(through ? 3 : 2), number };
		const uint8_t plain = a_s.flags & kTrees ? 11 : a_w.lit && (a_s.flags & kReceivesShadows) ? 0 : 15;
		if (through)
			return { a_w.dither && !(a_s.alphaFlags & kAlphaBlend) ? plain : uint8_t{ 9 }, number };
		if (a_s.flags & (kLand | kObjects))
			return { static_cast<uint8_t>(a_s.flags & kLand ? 6 : 7), number };
		return { plain, number };
	}
	// Is it in the picture, are its holes cut, is its depth there afterwards, and was it there when the shadow mask was made
	struct Seen
	{
		bool drawn, holes, depth, twice, early;
	};
	// One frame, in the order of the two hooks in FarOnce.cpp
	Seen Frame(Mode a_mode, const Shape& a_s, const World& a_w, Pass& a_kept, bool a_look = false)
	{
		const bool pre = EngineDepth(a_s, a_w) && !LeaveOut(a_mode, a_s);
		if (Stale(a_mode, a_s, a_kept.mark) || LookStale(a_look, a_mode, a_s, a_kept.number))
			a_kept = EnginePass(a_s, a_w);
		if (Chosen(a_mode, a_s)) {
			a_kept.mark = Mark(a_mode, a_s, a_kept.mark);
			if (a_kept.mark == kMarkOwnDepth)
				a_kept.number = Number(a_mode, a_s, a_kept.number);
		}
		if (ForLook(a_mode, a_s))
			a_kept.number = LookNumber(a_look, a_mode, a_s, a_kept.number);
		const uint8_t m = a_kept.mark;
		const bool late = (a_s.flags & kBlendsLate) != 0;  // Terrain Blending draws it later, with "equal"
		const bool writes = m == 6 && !late;               // group 0: "test and write"
		const bool equal = late || (m != 6 && m != 9 && m != 4 && m != 3 && m != 2);
		// The switch for the holes: up for the lists by shader; the plain list (group 0) finds it as the list before left it, here down
		bool up = !writes;
		uint32_t changed = 0;
		if (writes && a_mode != Mode::Off)
			CutHoles(up, changed);
		if (writes && a_mode != Mode::Off)
			Check(up && changed == 0x100, "the engine is told that the switch for the holes has moved");
		const bool cuts = !(a_s.alphaFlags & kAlphaTest) || ((a_kept.number - kLitBase & kCutsHoles) && up) || (equal && pre);
		return { equal ? pre : true, cuts, pre || writes, pre && writes, pre };
	}

	std::vector<Shape> Shapes()
	{
		std::vector<Shape> out;
		const uint64_t bits[] = { 1ull << 33, 1ull << 34, 1ull << 63, 1ull << 26, 1ull << 27, 1ull << 2, 1ull << 15, 1ull << 54, 1ull << 61, 1ull << 8 };
		for (uint32_t m = 0; m < 1u << 10; ++m)
			for (const uint16_t alpha : std::initializer_list<uint16_t>{ 0, 1, 512, 513, 0x10EC, 0x12ED, 0x12EC })
				for (const bool overlay : { false, true })
					for (const bool block : { false, true })
						for (const float fade : { 0.0f, 0.5f, 0.999f, 1.0f }) {
							Shape s{ 0x80000001ull, alpha, overlay, fade, block };  // (some ordinary bits, always there)
							for (int b = 0; b < 10; ++b)
								if (m >> b & 1)
									s.flags |= bits[b];
							out.push_back(s);
						}
		return out;
	}
	std::string Say(const Shape& a_s, const World& a_w, Mode a_before, Mode a_mode)
	{
		char t[240];
		std::snprintf(t, sizeof(t), "mode %d (before: %d), flags %016llX, alpha %04X, overlay %d, block %d, fade %.3f, dots %d, lights %d, technique %08X", static_cast<int>(a_mode), static_cast<int>(a_before),
			static_cast<unsigned long long>(a_s.flags), a_s.alphaFlags, a_s.overlay, a_s.block, a_s.alpha, a_w.dither, a_w.lit, a_w.technique);
		return t;
	}

	uint32_t looked = 0;  // passes the look's shader was asked for, though drawn twice
	// FarTreesLook in this mode, after every other state of both switches
	void Looks(const Shape& a_s, const World& a_w, const Pass& a_made, const Pass& a_without, Mode a_mode)
	{
		Pass fresh = a_made;
		const Seen got = Frame(a_mode, a_s, a_w, fresh, true);
		Pass without = a_made;
		const Seen want = Frame(a_mode, a_s, a_w, without);
		const auto say = [&](const char* a_what) { return a_what + Say(a_s, a_w, a_mode, a_mode); };
		const bool plant = a_s.block && (a_s.alphaFlags & kAlphaTest) && !(a_s.alphaFlags & kAlphaBlend) && !(a_s.flags & ~0x80000001ull) && !a_s.overlay && a_s.alpha >= 1.0f && a_w.technique == 1;
		Check(fresh.mark == without.mark && got.drawn == want.drawn && got.depth == want.depth && got.twice == want.twice && got.early == want.early && (got.holes || !want.holes),
			say("the look changes nothing but the shader: "));
		Check(!plant || fresh.number == kLitBase + (1u | kCutsHoles), say("a whole far tree has the look's shader: "));
		Check(plant || fresh.number == without.number, say("nothing but a whole far tree gets it: "));
		looked += plant && fresh.number != without.number;
		if (!a_s.block || a_s.alphaFlags != kBlockAlpha)
			return;
		for (const Mode before : { Mode::Off, Mode::Land, Mode::Objects, Mode::All })
			for (const bool lookBefore : { false, true })
				for (const bool look : { false, true }) {
					Pass kept = a_made;
					Frame(before, a_s, a_w, kept, lookBefore);
					Frame(a_mode, a_s, a_w, kept, look);
					Check(kept == (look ? fresh : a_without), "a kept pass is what a new one would be, the look switched: " + Say(a_s, a_w, before, a_mode));
				}
	}

	void Rules()
	{
		constexpr Mode kModes[] = { Mode::Off, Mode::Land, Mode::Objects, Mode::All };
		// Plain, far rock with snow, far HD; the last one is made so that adding the base carries into the flag for holes
		constexpr uint32_t kTechniques[] = { 0x00000001, 0x0D008001, 0x0F000039, 0x000FFFF9 };
		uint32_t left = 0;
		for (uint32_t n = 0; const auto& s : Shapes()) {
			++n;
			const World w{ n / 3 % 2 != 0, n / 7 % 2 != 0, kTechniques[n / 5 % 4] };  // (goes round against the fades, blocks and overlays)
			const Pass made = EnginePass(s, w);
			Pass plain = made;
			const Seen want = Frame(Mode::Off, s, w, plain);
			Check(plain == made, "off leaves the engine's pass alone: " + Say(s, w, Mode::Off, Mode::Off));
			for (const Mode mode : kModes) {
				Pass fresh = made;
				Frame(mode, s, w, fresh);
				Check(((fresh.number - kLitBase) & ~kCutsHoles) == ((made.number - kLitBase) & ~kCutsHoles), "only the flag for holes changes in a pass's number: " + Say(s, w, mode, mode));
				Check(!(s.flags & kLand) || fresh.number == made.number, "far land keeps its shader, it has none that cuts: " + Say(s, w, mode, mode));
				// A pass the engine has just made, and one kept from a frame in another mode
				for (const Mode before : kModes) {
					Pass kept = made;
					Frame(before, s, w, kept);
					const Seen got = Frame(mode, s, w, kept);
					const auto say = [&](const char* a_what) { return a_what + Say(s, w, before, mode); };
					Check(got.drawn == want.drawn, say("it is drawn as before: "));
					Check(got.holes || !want.holes || (s.flags & kLand), say("its holes are cut as before: "));
					Check(got.depth || !want.depth, say("its depth is there as before: "));
					Check(got.early || !want.early || !(s.flags & kReceivesShadows) || (s.flags & (kLand | kObjects)), say("what reads the shadow mask is in the depth it is made from: "));
					Check(kept == fresh, say("a kept pass is what a new one would be: "));
					if (mode == Mode::Off)
						Check(got.twice == want.twice && !LeaveOut(mode, s), say("off is off: "));
				}
				left += LeaveOut(mode, s);
				Looks(s, w, made, fresh, mode);
			}
		}

		// The shapes of the finished blocks, as their files and the engine have them
		struct Real
		{
			const char* name;
			uint64_t flags;
			uint16_t alpha;
			bool block;
			Mode from;
		};
		const Real reals[] = {
			{ "far land", kLand | 0x80000000ull, 0, false, Mode::Land },
			{ "far land with an alpha test", kLand | 0x80000000ull, 0x12EC, false, Mode::Land },
			{ "far rock (obj, 25)", 0x2580000300ull, kBlockAlpha, true, Mode::Objects },
			{ "far rock with snow (objSnowHD, 80000021)", 0x8000002180000300ull, kBlockAlpha, true, Mode::Objects },
			{ "far trees and grass (treepassthru, grasspassthru, 21)", 0x2180000000ull, kBlockAlpha, true, Mode::All },
			{ "far leaves (31)", 0x3180000000ull, kBlockAlpha, true, Mode::All },
			{ "a near leaf (31, receives shadows)", 0x3180000300ull, 0x12EC, false, Mode::Count },
			{ "a near rock", 0x2180000300ull, 0, false, Mode::Count },
			{ "a near thing that receives no shadows", 0x2180000000ull, 0x12EC, false, Mode::Count },
		};
		uint32_t once = 0;
		for (const auto& r : reals)
			for (const Mode mode : kModes) {
				const Shape s{ r.flags, r.alpha, false, 1.0f, r.block };
				const World w{};
				Pass pass = EnginePass(s, w);
				const Seen seen = Frame(mode, s, w, pass);
				const bool should = mode != Mode::Off && mode >= r.from;
				once += should && !seen.twice && !seen.early;
				Check(seen.drawn && seen.depth && (seen.holes || (s.flags & kLand)), std::string(r.name) + " is there, with its holes, in mode " + std::to_string(static_cast<int>(mode)));
				Check(seen.early == !should, std::string(r.name) + (should ? " is drawn once" : " keeps its depth pass") + " in mode " + std::to_string(static_cast<int>(mode)));
			}
		std::printf("left out of the depth pass in %u of the cases; the real shapes are drawn once in %u of 12 places\n", left, once);
		Check(left > 0 && once == 12, "something is left out at all");
		// Only the plain lit shader has a part for them: every other kind of far block shape keeps its own
		for (const uint32_t technique : kTechniques)
			for (const Mode mode : kModes) {
				const World w{ .technique = technique };
				const Shape s{ 0x2180000000ull, kBlockAlpha, false, 1.0f, true };
				Pass with = EnginePass(s, w), without = with;
				Frame(mode, s, w, with, true);
				Frame(mode, s, w, without);
				Check((with.number != without.number) == (technique == 1 && mode != Mode::All), "the look asks only for a shader that has it: " + Say(s, w, mode, mode));
			}
		std::printf("the look's shader for far trees that are drawn twice: %u cases\n", looked);
		Check(looked > 0, "far trees get the look's shader at all");
	}

	// ---- near ones first ----

	void Order()
	{
		struct Fake
		{
			Fake* passGroupNext = nullptr;
			uint32_t passEnum = 0;
			float nearest = 0;
		};
		std::vector<Place> places;
		uint32_t seed = 12345, moved = 0;
		const auto next = [&] { return (seed = seed * 1664525u + 1013904223u) >> 8; };
		for (uint32_t round = 0; round < 2000; ++round) {
			std::vector<Fake> all(round < 4 ? round : next() % 400);
			for (auto& f : all) {
				f.passEnum = kLitBase + next() % 3;
				f.nearest = static_cast<float>(next() % 9 ? next() % 400000 : 0) - (next() % 5 ? 0.0f : 3000.0f);  // (inside one: less than nothing)
			}
			for (size_t i = 0; i + 1 < all.size(); ++i)
				all[i].passGroupNext = &all[i + 1];
			Fake *first = all.empty() ? nullptr : &all.front(), *last = all.empty() ? nullptr : &all.back(), *const before = first;
			NearFirst(first, last, places, [](const Fake& f) { return f.nearest; });
			moved += first != before;
			std::vector<bool> met(all.size());
			size_t n = 0;
			const Fake* end = nullptr;
			for (const Fake* f = first; f && n <= all.size(); end = f, f = f->passGroupNext, ++n) {
				met[f - all.data()] = true;
				if (!end)
					continue;
				Check(f->nearest * 1.2501f >= end->nearest || end->nearest <= 1280.0f, "none comes after one that is a quarter farther: " + std::to_string(end->nearest) + " before " + std::to_string(f->nearest));
				Check(Ring(f->nearest) != Ring(end->nearest) || f->passEnum > end->passEnum || (f->passEnum == end->passEnum && f > end), "in a ring the same shader together, else the engine's order");
			}
			Check(n == all.size() && std::count(met.begin(), met.end(), true) == static_cast<std::ptrdiff_t>(all.size()), "every pass is still there, once: " + std::to_string(n) + " of " + std::to_string(all.size()));
			Check(end == last, "the list's end is its last one");
		}
		Check(moved > 1000, "something is put in order at all");
	}

	// ---- the depth pictures, on WARP ----

	void Fill()
	{
		com_ptr<ID3D11Device> device;
		com_ptr<ID3D11DeviceContext> context;
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put()))) {
			Check(false, "Windows' software card");
			return;
		}
		com_ptr<ID3DBlob> code, said;
		if (FAILED(D3DCompile(kFillDepth, sizeof(kFillDepth) - 1, "FarOnce", nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, code.put(), said.put()))) {
			Check(false, std::string("the shader compiles: ") + (said ? static_cast<const char*>(said->GetBufferPointer()) : ""));
			return;
		}
		com_ptr<ID3D11ComputeShader> shader;
		device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, shader.put());

		constexpr uint32_t W = 24, H = 16;
		std::vector<float> blended(W * H), want(W * H);
		std::vector<uint16_t> blended16(W * H);
		std::vector<uint32_t> depth(W * H);  // R24G8
		const float befores[] = { 0.0f, 0.25f, 0.9f, 0.99f, 1.0f, 1.0f }, nows[] = { 0.0f, 0.25f, 0.5f, 0.9f, 0.995f, 0.999f, 1.0f };
		for (uint32_t i = 0; i < W * H; ++i) {
			blended[i] = befores[i % 6];
			blended16[i] = static_cast<uint16_t>(blended[i] * 65535.0f + 0.5f);
			const uint32_t d = static_cast<uint32_t>(nows[(i / 6) % 7] * 16777215.0 + 0.5);
			depth[i] = d | (0xABu << 24);
			const float now = static_cast<float>(d / 16777215.0);
			want[i] = now < blended[i] ? now : blended[i];
		}
		const auto make = [&](DXGI_FORMAT a_format, UINT a_bind, const void* a_data, UINT a_pitch) {
			D3D11_TEXTURE2D_DESC d{ W, H, 1, 1, a_format, { 1, 0 }, D3D11_USAGE_DEFAULT, a_bind, 0, 0 };
			D3D11_SUBRESOURCE_DATA s{ a_data, a_pitch, 0 };
			com_ptr<ID3D11Texture2D> t;
			device->CreateTexture2D(&d, &s, t.put());
			return t;
		};
		auto a = make(DXGI_FORMAT_R32_FLOAT, D3D11_BIND_UNORDERED_ACCESS, blended.data(), W * 4), b = make(DXGI_FORMAT_R16_UNORM, D3D11_BIND_UNORDERED_ACCESS, blended16.data(), W * 2);
		auto m = make(DXGI_FORMAT_R24G8_TYPELESS, D3D11_BIND_SHADER_RESOURCE, depth.data(), W * 4);
		com_ptr<ID3D11UnorderedAccessView> ua, ub;
		com_ptr<ID3D11ShaderResourceView> sm;
		device->CreateUnorderedAccessView(a.get(), nullptr, ua.put());
		device->CreateUnorderedAccessView(b.get(), nullptr, ub.put());
		D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
		sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sd.Texture2D.MipLevels = 1;
		device->CreateShaderResourceView(m.get(), &sd, sm.put());
		if (!ua || !ub || !sm || !shader) {
			Check(false, "the pictures are made");
			return;
		}
		ID3D11UnorderedAccessView* uavs[2] = { ua.get(), ub.get() };
		ID3D11ShaderResourceView* srv = sm.get();
		context->CSSetShader(shader.get(), nullptr, 0);
		context->CSSetShaderResources(0, 1, &srv);
		context->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
		context->Dispatch((W + 7) / 8, (H + 7) / 8, 1);
		const auto read = [&](ID3D11Texture2D* a_from, UINT a_size) {
			D3D11_TEXTURE2D_DESC d;
			a_from->GetDesc(&d);
			d.Usage = D3D11_USAGE_STAGING;
			d.BindFlags = 0;
			d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			com_ptr<ID3D11Texture2D> t;
			device->CreateTexture2D(&d, nullptr, t.put());
			context->CopyResource(t.get(), a_from);
			std::vector<uint8_t> out(W * H * a_size);
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (SUCCEEDED(context->Map(t.get(), 0, D3D11_MAP_READ, 0, &mapped))) {
				for (uint32_t y = 0; y < H; ++y)
					std::memcpy(out.data() + y * W * a_size, static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch, W * a_size);
				context->Unmap(t.get(), 0);
			}
			return out;
		};
		const auto full = read(a.get(), 4), half = read(b.get(), 2);
		for (uint32_t i = 0; i < W * H; ++i) {
			float f;
			uint16_t h;
			std::memcpy(&f, &full[i * 4], 4);
			std::memcpy(&h, &half[i * 2], 2);
			const float diff = f - want[i];
			Check(diff < 1e-6f && diff > -1e-6f, "the nearer of the two: " + std::to_string(f) + " for " + std::to_string(want[i]));
			const float diff16 = h / 65535.0f - want[i];
			Check(diff16 < 2e-5f && diff16 > -2e-5f, "and in the small picture: " + std::to_string(h / 65535.0f) + " for " + std::to_string(want[i]));
		}
	}
}

int main()
{
	Rules();
	Order();
	Fill();
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
