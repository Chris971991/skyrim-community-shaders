// Dovakarn (GPL-3.0, 2026-12-23): tries what AMD's FSR is told, without the game: the camera's lens and which of the game's drawings count
// (Dovakarn/FsrInputs.h), and the mask of what flies (features/Look/Shaders/Look/FliesCS.hlsl, the very file, on Windows' software card).
// Built and run with planted faults by fsr.py beside it. Which shader file: the environment variable FLIES_HLSL.
// Exit code 0: all held.

#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include "Dovakarn/FsrInputs.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const char* a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what);
		}
	}
	bool Near(double a_value, double a_wanted, double a_within) { return std::abs(a_value - a_wanted) <= a_within; }

	// ---- the lens -------------------------------------------------------------------------------------------------------------------
	void Lens()
	{
		// As they stood in a running game (first person, walking, indoors, 2026-12-23 00:08; tools/dovakarn-tests/history.cpp has the whole entries)
		constexpr float kWorld[4][4]{ { 0.571035922f, 0, 0, 0 }, { 0, 1.36413682f, 0, 0 }, { 0, 0, 1.00146699f, 1 }, { 0, 0, -15.0220041f, 0 } };
		constexpr float kHands[4][4]{ { 0.571035922f, 0, 0, 0 }, { 0, 1.36413682f, 0, 0 }, { 0, 0, 1.00048852f, 1 }, { 0, 0, -5.00244284f, 0 } };
		static DovakarnFsr::Lens (*volatile lensOf)(const float (&)[4][4]) = &DovakarnFsr::LensOf;  // (so that the compiler cannot work it out beforehand)
		const auto world = lensOf(kWorld), hands = lensOf(kHands);
		Check(world.known && Near(world.nearest, 15, 0.01), "the world is drawn from 15 units on");
		Check(Near(world.farthest, 10240, 10), "indoors to 10,240");
		Check(Near(world.tall * 180 / 3.14159265, 72.5, 0.1), "72.5 degrees tall");
		Check(hands.known && Near(hands.nearest, 5, 0.01), "the first person's from 5");
		constexpr float kOutside[4][4]{ { 0.571035922f, 0, 0, 0 }, { 0, 1.36413682f, 0, 0 }, { 0, 0, 1.0000424f, 1 }, { 0, 0, -15.000636f, 0 } };
		const auto outside = lensOf(kOutside);
		Check(outside.known && Near(outside.farthest / 353840, 1, 0.01), "outside to 353,840");
		constexpr float kNothing[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } }, kFlat[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1.01f, 0 }, { 0, 0, -1, 1 } };
		Check(!lensOf(kNothing).known, "an empty lens is not believed");
		Check(!lensOf(kFlat).known, "nor one without depth");
		constexpr float kUnset[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 1 }, { 0, 0, 0, 0 } };
		Check(!lensOf(kUnset).known, "nor one that was never set");
		constexpr float kEndless[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 1 }, { 0, 0, -15, 0 } }, kBehind[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 0.5f, 1 }, { 0, 0, -1, 0 } };
		constexpr float kNoHeight[4][4]{ { 1, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 1.01f, 1 }, { 0, 0, -15, 0 } }, kFromTheEye[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1.01f, 1 }, { 0, 0, 0, 0 } };
		Check(!lensOf(kEndless).known, "nor one that ends nowhere");
		Check(!lensOf(kBehind).known, "nor one that ends behind the eye");
		Check(!lensOf(kFromTheEye).known, "nor one that begins in it");
		Check(!lensOf(kNoHeight).known, "nor one without a height");
	}

	// ---- which drawings count ------------------------------------------------------------------------------------------------------
	void Watching()
	{
		DovakarnFsr::Watch watch;
		Check(watch.Take(0) == -1, "nothing seen yet, nothing to say");
		Check(!watch.Before(1, true, false), "a reflection's picture is not the world's");
		Check(!watch.Before(1, false, true), "nobody wants it");
		Check(watch.Take(1) == -1, "nobody looked");
		Check(watch.Before(2, true, true) && watch.First() && watch.Put() == 0, "the world's effects");
		Check(watch.Take(2) == 0, "the answer of one");
		Check(watch.Take(2) == -1, "asked once a picture");
		Check(!watch.Before(2, true, true), "a thing in a menu, after the picture is made, is not looked at");
		Check(watch.Before(3, true, true) && watch.First() && watch.Put() == 0 && watch.Before(3, true, true) && !watch.First() && watch.Put() == 1, "the first person's come second, into the other");
		Check(watch.Take(3) == 1, "the last has it all");
		Check(watch.Before(4, true, true) && watch.Put() == 0 && watch.Take(5) == -1, "never the picture before's");
		uint32_t looked = 0;
		for (int i = 0; i < 100; ++i)
			if (watch.Before(6, true, true))
				++looked, watch.Put();
		Check(looked == DovakarnFsr::Watch::kMost, "a hundred in one picture are not all looked at");
	}

	// ---- the mask ------------------------------------------------------------------------------------------------------------------------
	constexpr UINT W = 64, H = 40, kDrawn[2]{ 60, 36 };  // drawn at less than the whole
	struct Rgb { float r, g, b; };
	using Picture = std::function<Rgb(int, int)>;

	struct Card
	{
		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		ID3D11ComputeShader *look = nullptr, *tell = nullptr;

		bool Open()
		{
			D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
			if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context)))
				return false;
			const char* file = std::getenv("FLIES_HLSL");
			const std::string at = file ? file : "";
			const std::wstring path(at.begin(), at.end());
			for (int i = 0; i < 2; ++i) {
				const D3D_SHADER_MACRO tells[]{ { "TELL", "" }, {} };
				ID3DBlob *code = nullptr, *words = nullptr;
				if (FAILED(D3DCompileFromFile(path.c_str(), i ? tells : nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &code, &words))) {
					std::printf("%s\n", words ? static_cast<const char*>(words->GetBufferPointer()) : "no shader file");
					return false;
				}
				device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, i ? &tell : &look);
			}
			return look && tell;
		}

		ID3D11ShaderResourceView* In(DXGI_FORMAT a_format, const std::vector<float>& a_dots, UINT a_each)
		{
			const D3D11_TEXTURE2D_DESC desc{ W, H, 1, 1, a_format, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			const D3D11_SUBRESOURCE_DATA from{ a_dots.data(), W * a_each * 4, 0 };
			ID3D11Texture2D* texture = nullptr;
			ID3D11ShaderResourceView* view = nullptr;
			device->CreateTexture2D(&desc, &from, &texture);
			device->CreateShaderResourceView(texture, nullptr, &view);
			return view;
		}

		ID3D11Texture2D* Both(const std::vector<float>& a_dots)
		{
			const D3D11_TEXTURE2D_DESC desc{ W, H, 1, 1, DXGI_FORMAT_R32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
			const D3D11_SUBRESOURCE_DATA from{ a_dots.data(), W * 4, 0 };
			ID3D11Texture2D* texture = nullptr;
			device->CreateTexture2D(&desc, &from, &texture);
			return texture;
		}

		// What the shader writes; dots it leaves alone stay at 1. a_held: what the caller still has bound to write to, as Upscale() has both masks
		std::vector<float> Run(ID3D11ComputeShader* a_shader, std::vector<ID3D11ShaderResourceView*> a_in, float a_share, float a_rain, ID3D11UnorderedAccessView* a_held = nullptr)
		{
			D3D11_TEXTURE2D_DESC desc{ W, H, 1, 1, DXGI_FORMAT_R8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
			ID3D11Texture2D *out = nullptr, *read = nullptr;
			ID3D11UnorderedAccessView* view = nullptr;
			device->CreateTexture2D(&desc, nullptr, &out);
			device->CreateUnorderedAccessView(out, nullptr, &view);
			const float ones[4]{ 1, 1, 1, 1 };
			context->ClearUnorderedAccessViewFloat(view, ones);
			const struct { UINT w, h; float share, rain; } numbers{ kDrawn[0], kDrawn[1], a_share, a_rain };
			const D3D11_BUFFER_DESC of{ sizeof(numbers), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
			const D3D11_SUBRESOURCE_DATA from{ &numbers, 0, 0 };
			ID3D11Buffer* buffer = nullptr;
			device->CreateBuffer(&of, &from, &buffer);
			a_in.resize(3);
			ID3D11ShaderResourceView* const in[3]{ a_in[0], a_in[1], a_in[2] };
			ID3D11UnorderedAccessView* const held[2]{ view, a_held };
			context->CSSetUnorderedAccessViews(0, 2, held, nullptr);
			DovakarnFsr::Draw(context, buffer, a_shader, W, H, in, view);
			ID3D11UnorderedAccessView* left = nullptr;
			ID3D11ShaderResourceView* seen = nullptr;
			context->CSGetUnorderedAccessViews(0, 1, &left);
			context->CSGetShaderResources(0, 1, &seen);
			Check(!left && !seen, "nothing stays bound");
			desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			device->CreateTexture2D(&desc, nullptr, &read);
			context->CopyResource(read, out);
			D3D11_MAPPED_SUBRESOURCE map{};
			context->Map(read, 0, D3D11_MAP_READ, 0, &map);
			std::vector<float> answer(size_t(W) * H);
			for (UINT y = 0; y < H; ++y)
				for (UINT x = 0; x < W; ++x)
					answer[size_t(y) * W + x] = static_cast<const uint8_t*>(map.pData)[y * map.RowPitch + x] / 255.f;
			context->Unmap(read, 0);
			return answer;
		}

		std::vector<float> Look(const Picture& a_before, const Picture& a_after, float a_share = 1, const std::vector<float>* a_soFar = nullptr)
		{
			std::vector<float> dots[2];
			for (int i = 0; i < 2; ++i)
				for (UINT y = 0; y < H; ++y)
					for (UINT x = 0; x < W; ++x) {
						const auto c = (i ? a_after : a_before)(int(x), int(y));
						dots[i].insert(dots[i].end(), { c.r, c.g, c.b, 1 });
					}
			return Run(look, { In(DXGI_FORMAT_R32G32B32A32_FLOAT, dots[0], 4), In(DXGI_FORMAT_R32G32B32A32_FLOAT, dots[1], 4), a_soFar ? In(DXGI_FORMAT_R32_FLOAT, *a_soFar, 1) : nullptr }, a_share, 1);
		}
	};

	void Mask()
	{
		Card card;
		if (!card.Open()) {
			Check(false, "the shader compiles and a card runs it");
			return;
		}
		const auto at = [](const std::vector<float>& a_mask, int x, int y) { return a_mask[size_t(y) * W + x]; };
		// Leaves before a bright sky, a twig one dot thick: what is behind
		const Picture leaves = [](int x, int y) { return x == 30 ? Rgb{ 0.07f, 0.05f, 0.04f } : (x / 5 + y / 4) % 2 ? Rgb{ 0.2f, 0.3f, 0.08f } : Rgb{ 1.6f, 1.8f, 2.0f }; };
		const Picture night = [](int x, int y) { return (x / 5 + y / 4) % 2 ? Rgb{ 0.01f, 0.012f, 0.008f } : Rgb{ 0.02f, 0.02f, 0.03f }; };
		const auto add = [](const Picture& a_to, auto a_what) -> Picture { return [=](int x, int y) { auto c = a_to(x, y); const Rgb m = a_what(x, y); return Rgb{ c.r + m.r, c.g + m.g, c.b + m.b }; }; };
		const auto most = [&](const std::vector<float>& a_mask) { float m = 0; for (UINT y = 0; y < kDrawn[1]; ++y) for (UINT x = 0; x < kDrawn[0]; ++x) m = std::fmax(m, at(a_mask, int(x), int(y))); return m; };

		auto mask = card.Look(leaves, leaves);
		Check(most(mask) == 0, "nothing added, nothing flies, not at one leaf's edge");
		Check(at(mask, 61, 10) == 1 && at(mask, 10, 38) == 1, "what is not drawn is not touched");

		const auto ember = [](int x, int y) { return x == 20 && y == 12 ? Rgb{ 9, 3.5f, 0.8f } : Rgb{}; };
		mask = card.Look(leaves, add(leaves, ember));
		Check(at(mask, 20, 12) > 0.8f, "an ember flies");
		Check(at(mask, 20, 12) <= 0.905f, "and never more than 0.9 of it is told");
		Check(at(mask, 21, 12) == 0 && at(mask, 20, 13) == 0 && at(mask, 23, 12) == 0, "the dots beside it do not");

		const auto spark = [](int x, int y) { return x == 20 && y == 12 ? Rgb{ 0.2f, 0.1f, 0.05f } : Rgb{}; };
		mask = card.Look(night, add(night, spark));
		Check(at(mask, 20, 12) > 0.8f, "a dim spark at night does too");

		const auto fire = [](int x, int y) { return x > 8 && x < 40 && y > 5 && y < 30 ? Rgb{ 3.2f, 1.5f, 0.35f } : Rgb{}; };
		mask = card.Look(leaves, add(leaves, fire));
		Check(at(mask, 22, 18) > 0.55f && at(mask, 26, 18) > 0.55f, "the middle of a fire, as wide as it is");

		// Mist: two fifths of a soft white over all of it. The game blends it, so a dark leaf gets lighter and the sky hardly
		const Picture mist = [&](int x, int y) { auto c = leaves(x, y); return Rgb{ c.r * 0.6f + 0.44f, c.g * 0.6f + 0.48f, c.b * 0.6f + 0.52f }; };
		mask = card.Look(leaves, mist);
		int told = 0;
		for (UINT y = 0; y < kDrawn[1]; ++y)
			for (UINT x = 0; x < kDrawn[0]; ++x)
				told += at(mask, int(x), int(y)) > 0.1f;
		Check(told < 3, "leaves behind mist keep the pictures before");

		const auto half = card.Look(leaves, add(leaves, ember), 0.5f);
		Check(Near(at(half, 20, 12), 0.45, 0.06), "Flies=0.5 tells half");

		std::vector<float> soFar(size_t(W) * H, 0.f);
		soFar[size_t(12) * W + 20] = 0.3f, soFar[size_t(20) * W + 40] = 0.7f;
		mask = card.Look(leaves, add(leaves, ember), 1, &soFar);
		Check(at(mask, 20, 12) > 0.8f && Near(at(mask, 40, 20), 0.7, 0.01), "the first person's come on top of the world's");

		// With the game's own mask: half a dot's cover in rain, what is seen through in the other half
		std::vector<float> flies(size_t(W) * H, 0.f), game(size_t(W) * H * 2, 0.f);
		flies[size_t(3) * W + 3] = 0.6f;
		const auto cover = [&](int x, int y, float a_glass, float a_rain) { game[(size_t(y) * W + x) * 2] = a_glass, game[(size_t(y) * W + x) * 2 + 1] = a_rain; };
		cover(3, 3, 0, 0.2f), cover(5, 5, 0, 0.35f), cover(7, 7, 1, 0), cover(9, 9, 0, 1);
		auto* flying = card.In(DXGI_FORMAT_R32_FLOAT, flies, 1);
		auto* games = card.In(DXGI_FORMAT_R32G32_FLOAT, game, 2);
		mask = card.Run(card.tell, { flying, games }, 1, 1);
		Check(Near(at(mask, 3, 3), 0.6, 0.01), "the stronger of the two is told");
		Check(Near(at(mask, 5, 5), 0.35, 0.01), "rain counts as much as it covers");
		Check(Near(at(mask, 7, 7), 0.1, 0.01), "glass a tenth, as before");
		Check(Near(at(mask, 9, 9), 0.9, 0.01), "never over 0.9");
		Check(at(mask, 11, 11) == 0 && at(mask, 61, 10) == 1, "nothing else, and nothing outside what is drawn");
		// Upscale() has both masks bound to write to when it asks, and one of them is where the answer lies
		auto* both = card.Both(flies);
		ID3D11ShaderResourceView* answer = nullptr;
		card.device->CreateShaderResourceView(both, nullptr, &answer);
		ID3D11UnorderedAccessView* held = nullptr;
		card.device->CreateUnorderedAccessView(both, nullptr, &held);
		mask = card.Run(card.tell, { answer, games }, 1, 1, held);
		Check(Near(at(mask, 3, 3), 0.6, 0.01), "the answer is read though it was still bound to be written");
		mask = card.Run(card.tell, { flying, games }, 1, 2);
		Check(Near(at(mask, 5, 5), 0.7, 0.01) && Near(at(mask, 7, 7), 0.1, 0.01), "FliesRain=2 counts the rain twice and nothing else");
	}
}

int main()
{
	Lens();
	Watching();
	Mask();
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
