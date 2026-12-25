// Dovakarn (GPL-3.0, 2026-12-23): tries the way to AMD's DirectX 12 upscaler and back (Dovakarn/FsrDx12.cpp, the very file) without the game and without a
// file of AMD's: fsr12-fake.cpp stands in for theirs. On Windows' software card, or on a real one: the environment variable CARD, part of its name.
// Built and run with planted faults by fsr12.py beside it. FAKE_FSR: the folder of the two stand-ins; FAKE_NONE: a folder without them.
// Exit code 0: all held.
#define _CRT_SECURE_NO_WARNINGS
#define NOMINMAX
#include "Dovakarn/FsrDx12.cpp"

#include <DirectXPackedVector.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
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

	constexpr UINT W = 96, H = 64, kDrawn[2]{ 60, 44 };
	ID3D11Device* device;
	ID3D11DeviceContext* context;

	struct Tex
	{
		ID3D11Texture2D* t = nullptr;
		ID3D11ShaderResourceView* s = nullptr;
	};

	Tex Make(DXGI_FORMAT a_format, const void* a_dots, UINT a_each, DXGI_FORMAT a_view = DXGI_FORMAT_UNKNOWN, UINT a_bind = D3D11_BIND_SHADER_RESOURCE)
	{
		const D3D11_TEXTURE2D_DESC desc{ W, H, 1, 1, a_format, { 1, 0 }, D3D11_USAGE_DEFAULT, a_bind, 0, 0 };
		const D3D11_SUBRESOURCE_DATA from{ a_dots, W * a_each, 0 };
		Tex x;
		device->CreateTexture2D(&desc, a_dots ? &from : nullptr, &x.t);
		D3D11_SHADER_RESOURCE_VIEW_DESC view{};
		view.Format = a_view, view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, view.Texture2D.MipLevels = 1;
		device->CreateShaderResourceView(x.t, a_view != DXGI_FORMAT_UNKNOWN ? &view : nullptr, &x.s);
		return x;
	}

	// One dot of a picture of four 32-bit numbers
	std::vector<float> Fetch(ID3D11Texture2D* a_from)
	{
		D3D11_TEXTURE2D_DESC desc{};
		a_from->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ID3D11Texture2D* read = nullptr;
		device->CreateTexture2D(&desc, nullptr, &read);
		context->CopyResource(read, a_from);
		D3D11_MAPPED_SUBRESOURCE map{};
		std::vector<float> dots(size_t(W) * H * 4);
		if (SUCCEEDED(context->Map(read, 0, D3D11_MAP_READ, 0, &map)))
			for (UINT y = 0; y < H; ++y)
				std::memcpy(&dots[size_t(y) * W * 4], static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch, W * 16);
		context->Unmap(read, 0);
		read->Release();
		return dots;
	}

	bool Open()
	{
		D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
		const char* want = std::getenv("CARD");
		if (!want)
			return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context));
		IDXGIFactory6* factory = nullptr;
		IDXGIAdapter1* card = nullptr;
		CreateDXGIFactory1(IID_PPV_ARGS(&factory));
		for (UINT i = 0; factory->EnumAdapters1(i, &card) == S_OK; ++i) {
			DXGI_ADAPTER_DESC1 desc{};
			card->GetDesc1(&desc);
			if (std::wstring(desc.Description).find(std::wstring(want, want + std::strlen(want))) != std::wstring::npos)
				return SUCCEEDED(D3D11CreateDevice(card, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context));
		}
		return false;
	}
}

int main()
{
	SetUnhandledExceptionFilter([](EXCEPTION_POINTERS*) -> LONG {
		Check(false, "nothing crashes");
		std::printf("%d checked, %d failed\n", checked, failed);
		std::fflush(stdout);
		TerminateProcess(GetCurrentProcess(), 1);
		return EXCEPTION_EXECUTE_HANDLER;
	});
	if (!Open()) {
		Check(false, "a card opens");
		std::printf("%d checked, %d failed\n", checked, failed);
		return 1;
	}
	const auto wide = [](const char* a_name) { const std::string s = std::getenv(a_name) ? std::getenv(a_name) : ""; return std::wstring(s.begin(), s.end()); };
	const auto fakes = wide("FAKE_FSR"), none = wide("FAKE_NONE");
	DovakarnFsr12::Bridge bridge;
	Check(!bridge.Make(device, none.c_str(), W, H, W, H, true) && !bridge.Ready() && bridge.Why().find("did not load") != std::string::npos, "without AMD's files it says so and stays out");
	Check(!bridge.Draw(context, {}), "and draws nothing");

	const HMODULE fake = LoadLibraryW((fakes + L"\\amd_fidelityfx_loader_dx12.dll").c_str());
	if (!fake) {
		Check(false, "the stand-in is there");
		std::printf("%d checked, %d failed\n", checked, failed);
		return 1;
	}
	const auto fail = reinterpret_cast<void (*)(int)>(GetProcAddress(fake, "FakeFail"));
	const auto last = reinterpret_cast<const ffxDispatchDescUpscale* (*)()>(GetProcAddress(fake, "FakeLast"));
	const auto saw = reinterpret_cast<bool (*)(int, UINT, UINT, void*, UINT)>(GetProcAddress(fake, "FakeSaw"));
	const auto number = [&](const char* a_name) { return reinterpret_cast<uint32_t (*)()>(GetProcAddress(fake, a_name))(); };

	// Only a card of one maker, and only for a 4 or later. (Windows' software card is Microsoft's)
	IDXGIDevice* dxgi = nullptr;
	IDXGIAdapter* adapter = nullptr;
	DXGI_ADAPTER_DESC mine{};
	device->QueryInterface(IID_PPV_ARGS(&dxgi)), dxgi->GetAdapter(&adapter), adapter->GetDesc(&mine);
	const uint32_t another = mine.VendorId == DovakarnFsr12::kRadeon ? 0x10DE : DovakarnFsr12::kRadeon;
	Check(!bridge.Make(device, fakes.c_str(), W, H, W, H, true, another) && !bridge.Ready() && bridge.NotForThisCard() && number("FakeMade") == 0, "a card of another maker: nothing of AMD's is made");
	Check(!bridge.Make(device, none.c_str(), W, H, W, H, true, mine.VendorId) && !bridge.NotForThisCard() && bridge.Why().find("did not load") != std::string::npos, "the right card without the files: that is said, and not the card's fault");
	fail(4);
	Check(!bridge.Make(device, fakes.c_str(), W, H, W, H, true, mine.VendorId) && bridge.NotForThisCard() && bridge.Why().find("3.2.1") != std::string::npos && number("FakeAlive") == 0, "the right maker with an old FSR: the built-in one stays, and nothing is left behind");
	Check(bridge.Make(device, fakes.c_str(), W, H, W, H, true) && bridge.What() == "3.2.1", "a test may have the old one all the same");
	fail(0);
	Check(bridge.Make(device, fakes.c_str(), W, H, W, H, true, mine.VendorId) && bridge.Ready() && !bridge.NotForThisCard(), "the right maker with a new one: made");

	fail(1);
	Check(!bridge.Make(device, fakes.c_str(), W, H, W, H, true) && !bridge.Ready() && !bridge.Why().empty(), "an upscaler that cannot be made is not used");
	fail(0);
	Check(bridge.Make(device, fakes.c_str(), W, H, W, H, true) && bridge.Ready(), "made");
	if (!bridge.Ready())
		std::printf("%s\n", bridge.Why().c_str());
	Check(bridge.What() == "9.8.7", "it says which FSR draws");
	Check(bridge.Offered() == "9.8.7, 3.2.1", "and which there are");
	Check(number("FakeBuiltFor") == FFX_UPSCALER_VERSION, "AMD's DLL is told what we were built for");
	Check((number("FakeFlags") & FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE) && (number("FakeFlags") & FFX_UPSCALE_ENABLE_AUTO_EXPOSURE), "above white, and it finds the exposure itself");

	// Pictures of numbers: every dot another one, and other ones in every picture
	const auto colourOf = [](UINT x, UINT y, int i, int c) { return float(x) + float(y) * 0.25f + float(i) * 1000 + float(c) * 0.0625f; };
	const Tex to = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0);
	bool drew = true, same = true, deep = true, moved = true, flew = true, outside = true, numbers = true;
	for (int i = 0; i < 8; ++i) {
		std::vector<float> colour;
		std::vector<uint16_t> motion;
		std::vector<uint32_t> depth;
		std::vector<uint8_t> flies;
		for (UINT y = 0; y < H; ++y)
			for (UINT x = 0; x < W; ++x) {
				for (int c = 0; c < 4; ++c)
					colour.push_back(colourOf(x, y, i, c));
				motion.push_back(DirectX::PackedVector::XMConvertFloatToHalf(float(x) / 64 + float(i))), motion.push_back(DirectX::PackedVector::XMConvertFloatToHalf(-float(y) / 64));
				depth.push_back(0xAB000000u | ((x * 70001u + y * 1313u + uint32_t(i) * 77u) & 0xFFFFFFu));
				flies.push_back(uint8_t(x + y * 2 + UINT(i)));
			}
		const Tex c = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, colour.data(), 16), m = Make(DXGI_FORMAT_R16G16_FLOAT, motion.data(), 4), f = Make(DXGI_FORMAT_R8_UNORM, flies.data(), 1),
				  d = Make(DXGI_FORMAT_R24G8_TYPELESS, depth.data(), 4, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL);
		DovakarnFsr12::Picture p;
		p.colour = c.t, p.depth = d.s, p.motion = m.t, p.flies = f.t;
		p.to = i % 2 ? c.t : to.t;  // the game has it both ways: into another texture, and back into the picture itself
		p.width = kDrawn[0], p.height = kDrawn[1], p.shiftX = 0.25f, p.shiftY = -0.125f, p.milliseconds = 8, p.nearest = 15, p.farthest = 353840, p.tall = 1.25f, p.sharpen = i == 3, p.sharpness = 0.5f, p.forget = i == 0;
		drew = drew && bridge.Draw(context, p);
		const auto out = Fetch(p.to);
		for (UINT y = 0; y < kDrawn[1]; ++y)
			for (UINT x = 0; x < kDrawn[0]; ++x) {
				same = same && out[(size_t(y) * W + x) * 4] == colourOf(x, y, i, 0) && out[(size_t(y) * W + x) * 4 + 3] == colourOf(x, y, i, 3);
				float z = 0;
				uint16_t v[2]{};
				uint8_t k = 0;
				saw(0, x, y, &z, 4), saw(1, x, y, v, 4), saw(2, x, y, &k, 1);
				deep = deep && std::abs(z - float(depth[size_t(y) * W + x] & 0xFFFFFFu) / 16777215.f) < 1e-6f;
				moved = moved && v[0] == motion[(size_t(y) * W + x) * 2] && v[1] == motion[(size_t(y) * W + x) * 2 + 1];
				flew = flew && k == flies[size_t(y) * W + x];
			}
		uint16_t beyond[2]{};
		saw(1, kDrawn[0] + 1, 3, beyond, 4);
		outside = outside && beyond[0] != motion[(size_t(3) * W + kDrawn[0] + 1) * 2];
		const auto& l = *last();
		numbers = numbers && l.renderSize.width == kDrawn[0] && l.renderSize.height == kDrawn[1] && l.upscaleSize.width == W && l.upscaleSize.height == H && l.motionVectorScale.x == float(kDrawn[0]) &&
		          l.motionVectorScale.y == float(kDrawn[1]) && l.jitterOffset.x == 0.25f && l.jitterOffset.y == -0.125f && l.frameTimeDelta == 8 && l.cameraNear == 15 && l.cameraFar == 353840 &&
		          l.cameraFovAngleVertical == 1.25f && l.reset == (i == 0) && l.enableSharpening == (i == 3) && l.sharpness == 0.5f && l.preExposure == 1;
	}
	Check(drew, "eight pictures one after the other");
	if (!drew)
		std::printf("%s\n", bridge.Why().c_str());
	Check(same, "each comes back, its own and not the one before");
	Check(deep, "the depth arrives, 24 bits of it and nothing of the stencil");
	Check(moved, "the motion arrives");
	Check(flew, "the mask of what flies arrives");
	Check(outside, "what is not drawn stays at home");
	Check(numbers, "the camera, the shift, the sizes and the reset are the picture's own");

	ID3D11UnorderedAccessView* left = nullptr;
	ID3D11ShaderResourceView* seen = nullptr;
	ID3D11ComputeShader* shader = nullptr;
	context->CSGetUnorderedAccessViews(0, 1, &left), context->CSGetShaderResources(0, 1, &seen), context->CSGetShader(&shader, nullptr, nullptr);
	Check(!left && !seen && !shader, "nothing stays bound");
	Check(bridge.Milliseconds() >= 0 && bridge.Milliseconds() < 1000, "it knows what it costs");

	std::vector<uint16_t> fours;
	for (UINT i = 0; i < W * H * 4; ++i)
		fours.push_back(uint16_t(0x3000 + i % 5000));
	const Tex big = Make(DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 0), half = Make(DXGI_FORMAT_R16G16B16A16_FLOAT, fours.data(), 8), deepest = Make(DXGI_FORMAT_R32_FLOAT, nullptr, 0);
	DovakarnFsr12::Picture p;
	p.colour = big.t, p.depth = deepest.s, p.motion = half.t, p.to = big.t, p.width = W + 1, p.height = H;
	Check(!bridge.Draw(context, p) && bridge.Ready(), "a picture larger than the screen is not taken, and it goes on");
	p.width = W;
	Check(bridge.Draw(context, p), "another kind of motion, and no mask");
	Fetch(big.t);  // (the card is done with it)
	uint16_t four[4]{};
	Check(saw(1, 20, 5, four, 8) && !std::memcmp(four, &fours[(size_t(5) * W + 20) * 4], 8), "and that motion arrives too");
	Check(last()->reactive.resource == nullptr, "no mask is told as none");
	fail(2);
	Check(!bridge.Draw(context, p) && !bridge.Ready() && !bridge.Why().empty(), "an upscaler that fails is left, and says why");
	fail(0);
	Check(!bridge.Draw(context, p), "and not asked again");
	SetCurrentDirectoryW((fakes + L"\\..").c_str());
	Check(bridge.Make(device, L"fakes", W, H, W, H, false) && !(number("FakeFlags") & FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE) && bridge.Draw(context, p), "made anew it draws again, from a folder named as the game names its own");
	Check(bridge.Make(device, fakes.c_str(), W, H, W / 2, H / 2, true) && !bridge.Draw(context, p) && bridge.Ready(), "nor one larger than was said");
	bridge.Release();
	Check(number("FakeAlive") == 0, "all it made of AMD's is given back");
	Check(bridge.Make(device, fakes.c_str(), W, H, W, H, true) && bridge.Draw(context, p), "and it can be had again");
	fail(3);
	Check(!bridge.Draw(context, p) && !bridge.Ready() && bridge.Why().find("crashed") != std::string::npos, "an upscaler that crashes does not take the game with it");
	bridge.Release();
	Check(number("FakeAlive") == 1, "and is not touched again");
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
