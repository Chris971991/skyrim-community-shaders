// Dovakarn: AMD's own FSR 3 (the libraries the DLL is linked with) on this PC without the game, for the one change the look makes to it: FSR
// writes its picture into a texture of its own without its last step, and Look/SharpenCS.hlsl does that step. Run by look-test.py.
#include "../../src/Dovakarn/LookAir.h"
#include "gpu.h"

#include <FidelityFX/host/backends/dx11/ffx_dx11.h>
#include <FidelityFX/host/ffx_fsr3.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <random>

using namespace DovakarnLook;

static constexpr UINT kWide = 640, kHigh = 360;
static constexpr float kSharpness = 0.4f;  // the preset Epic's

struct Fsr
{
	std::vector<char> scratch;
	FfxFsr3Context context{};

	Fsr()
	{
		scratch.resize(ffxGetScratchMemorySizeDX11(1));
		FfxInterface face{};
		if (ffxGetInterfaceDX11(&face, ffxGetDeviceDX11_Fsr31(device.Get()), scratch.data(), scratch.size(), 1) != FFX_OK)
			std::printf("FAIL no FSR\n"), std::exit(2);
		FfxFsr3ContextDescription d{};
		d.maxRenderSize = d.maxUpscaleSize = d.displaySize = { kWide, kHigh };
		d.flags = FFX_FSR3_ENABLE_UPSCALING_ONLY | FFX_FSR3_ENABLE_AUTO_EXPOSURE;
		d.backBufferFormat = FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
		d.backendInterfaceUpscaling = face;
		if (const auto wrong = ffxFsr3ContextCreate(&context, &d); wrong != FFX_OK)
			std::printf("FAIL FSR does not start: %08X\n", unsigned(wrong)), std::exit(2);
	}
	~Fsr() { ffxFsr3ContextDestroy(&context); }

	static FfxResource Give(const Texture& t)
	{
		FfxResource r{};
		r.resource = t.texture.Get();
		r.state = FFX_RESOURCE_STATE_PIXEL_COMPUTE_READ;
		r.description = GetFfxResourceDescriptionDX11(t.texture.Get());
		return r;
	}

	// As FidelityFX::Upscale hands it over
	bool Upscale(const Texture& scene, const Texture& depth, const Texture& motion, const Texture& mask, float sharpness, const Texture* unsharpened)
	{
		FfxFsr3DispatchUpscaleDescription p{};
		p.commandList = ffxGetCommandListDX11(::context.Get());
		p.color = Give(scene), p.depth = Give(depth), p.motionVectors = Give(motion);
		p.reactive = Give(mask), p.transparencyAndComposition = Give(mask);
		p.upscaleOutput = Give(unsharpened ? *unsharpened : scene);
		p.motionVectorScale = { float(kWide), float(kHigh) };
		p.renderSize = { kWide, kHigh };
		p.frameTimeDelta = 16;
		p.cameraNear = 15, p.cameraFar = 353840;
		p.enableSharpening = !unsharpened;
		p.sharpness = sharpness;
		p.cameraFovAngleVertical = 1;
		p.viewSpaceToMetersFactor = 0.01428222656f;
		p.preExposure = 1;
		return ffxFsr3ContextDispatchUpscale(&context, &p) == FFX_OK;
	}
};

int main(int, char** words)
{
	shaders = words[1];
	if (!StartGpu(true))
		return std::printf("FAIL no renderer\n"), 2;

	// A day's picture: leaves above, a smooth sky with an edge below, over 16 frames
	std::mt19937 dice(5);
	std::uniform_real_distribution<float> one(0, 1);
	std::vector<float> light;
	for (UINT y = 0; y < kHigh; ++y)
		for (UINT x = 0; x < kWide; ++x) {
			const float leaf = 0.12f + 0.5f * one(dice) * one(dice), v = y < kHigh / 2 ? leaf : x < kWide / 2 ? 0.3f : 0.55f;
			light.insert(light.end(), { v * 0.9f, v, v * 1.1f, 1 });
		}
	const Camera camera({ 0, 0, 0 }, 0, 0, 1, 1, 15, 353840, 1);
	const std::vector<float> nearDepth(kWide * kHigh, camera.Depth(1500)), farDepth(kWide * kHigh, camera.Depth(40000)), still(kWide * kHigh * 2, 0);
	const std::vector<unsigned char> none(kWide * kHigh, 0);
	const Texture depthNear = MakeTexture(kWide, kHigh, DXGI_FORMAT_R32_FLOAT, nearDepth.data(), 4), depthFar = MakeTexture(kWide, kHigh, DXGI_FORMAT_R32_FLOAT, farDepth.data(), 4),
				  motion = MakeTexture(kWide, kHigh, DXGI_FORMAT_R32G32_FLOAT, still.data(), 8), mask = MakeTexture(kWide, kHigh, DXGI_FORMAT_R8_UNORM, none.data(), 1);
	const auto step = Compute("Look/SharpenCS.hlsl");
	Moment m;
	m.grade = true;
	const GpuLook built = Fill(m, {});

	// Today: FSR sharpens by itself, back into the picture. Ours: it leaves its picture beside, our pass writes it back
	const auto run = [&](bool ours, const Texture& depth, bool step2, float sharpness = kSharpness) {
		const auto fsr = std::make_unique<Fsr>();  // megabytes: too much for the stack
		const Texture scene = MakeTexture(kWide, kHigh, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16), beside = MakeTexture(kWide, kHigh, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16);
		for (int frame = 0; frame < 16; ++frame) {
			context->ClearState();
			context->UpdateSubresource(scene.texture.Get(), 0, nullptr, light.data(), kWide * 16, 0);
			if (!fsr->Upscale(scene, depth, motion, mask, kSharpness, ours ? &beside : nullptr))
				std::printf("FAIL FSR refuses\n"), std::exit(1);
			if (ours && step2) {
				const float numbers[4]{ std::exp2(2 * sharpness - 2), 0.4f, 0, 0 };
				const auto b0 = Constants(numbers, sizeof(numbers)), b13 = Constants(&built, sizeof(built));
				Dispatch(step.Get(), scene, { { 0, &beside }, { 1, &depth } }, { { 0, b0.Get() }, { 13, b13.Get() } });
			}
		}
		return ReadBack(ours && !step2 ? beside : scene);
	};
	const auto soft = run(true, depthNear, false), today = run(false, depthNear, true), near_ = run(true, depthNear, true), planted = run(true, depthNear, true, 0.8f);
	const auto farSoft = run(true, depthFar, false), farToday = run(false, depthFar, true), far_ = run(true, depthFar, true);

	const auto mean = [&](const std::vector<float>& a, const std::vector<float>& b) {
		double sum = 0, count = 0;
		for (UINT y = 2; y < kHigh - 2; ++y)
			for (UINT x = 2; x < kWide - 2; ++x)
				for (int i = 0; i < 3; ++i, ++count)
					sum += std::abs(a[(std::size_t(y) * kWide + x) * 4 + i] - b[(std::size_t(y) * kWide + x) * 4 + i]);
		return 255 * sum / count;
	};
	const double own = mean(soft, today), apart = mean(near_, today), farOwn = mean(farSoft, farToday), left = mean(farSoft, far_);
	std::printf("     FSR 3 at full size, sharpness 0.4: its own last step changes a dot by %.2f steps of 255; ours near by differs from it by %.2f; far it was %.2f and is %.2f\n", own, apart, farOwn, left);
	const bool sound = own > 0.5 && std::isfinite(apart) && apart < own * 0.2, eased = left > farOwn * 0.2 && left < farOwn * 0.5;
	std::printf("%s FSR without its last step, and ours in its place: the same picture near by\n%s far things get a third of it\n", sound ? "ok  " : "FAIL", eased ? "ok  " : "FAIL");
	const double seen = mean(planted, today);
	const bool caught = seen > own * 0.2;
	std::printf("%s planted: our step at twice the sharpness is found (%.2f)\n", caught ? "ok  " : "FAIL", seen);
	return sound && eased && caught ? 0 : 1;
}
