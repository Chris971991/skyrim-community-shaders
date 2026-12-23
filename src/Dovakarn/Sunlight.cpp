#include "Dovakarn/Sunlight.h"

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0 with the Modding and Linking exceptions): see Dovakarn/Sunlight.h for what this is and
// its switches. Every player's game works it out of the sky, the hour and the weather that all of them share.

#include "Buffer.h"
#include "Dovakarn/MainCamera.h"
#include "DovakarnShadows.h"
#include "Features/CloudShadows.h"
#include "Features/Look.h"
#include "Globals.h"
#include "Profiler.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/Moon.h"

namespace DovakarnSunlight
{
	namespace
	{
		constexpr UINT kPictureSlot = 101, kSamplerSlot = 12;  // of the game's last pass (Sunlight.hlsli)
		constexpr const wchar_t* kFiles[] = { L"Data\\Shaders\\Sunlight\\SunMaskCS.hlsl", L"Data\\Shaders\\Sunlight\\SunSeenCS.hlsl", L"Data\\Shaders\\Sunlight\\SunBlurCS.hlsl",
			L"Data\\Shaders\\Sunlight\\SunTurnCS.hlsl", L"Data\\Shaders\\Sunlight\\SunLightCS.hlsl", L"Data\\Shaders\\Sunlight\\SunNumbers.hlsli", L"Data\\Shaders\\Sunlight\\Sunlight.hlsli" };

		using Colour = RE::TESWeather::ColorTypes;

		uint32_t seenRereads = ~0u;
		bool filesThere = false;
		bool log = false;
		Tuning tuning;
		Sky now;  // as the sky was last worked out

		struct Shaders
		{
			winrt::com_ptr<ID3D11ComputeShader> mask, seen, blur, turn, light;
			bool tried = false;
			explicit operator bool() const { return mask && seen && blur && turn && light; }
		} shaders;

		struct Pictures
		{
			std::unique_ptr<Texture2D> ways[3];  // how open the way to the sun is; in the end the first: with soft edges, the last: on the whole, round it
			std::unique_ptr<Texture2D> light;
			std::unique_ptr<ConstantBuffer> numbers, which[3];
			winrt::com_ptr<ID3D11Buffer> eye;  // what was seen of the sun, from frame to frame
			winrt::com_ptr<ID3D11ShaderResourceView> eyeSRV;
			winrt::com_ptr<ID3D11UnorderedAccessView> eyeUAV;
			winrt::com_ptr<ID3D11SamplerState> smooth, border;
			uint32_t width = 0, height = 0;
		};
		std::unique_ptr<Pictures> pictures;

		bool shown = false;       // our picture is bound for the game's last pass
		bool drewBefore = false;  // the frame before this one had one too, of the same light
		bool moonBefore = false;
		winrt::com_ptr<ID3D11ShaderResourceView> theirPicture;
		winrt::com_ptr<ID3D11SamplerState> theirSampler;

		RE::NiColor glareLeft{};  // what we left in the sky, should the engine not work it out anew
		bool glareTaken = false;

		// Skyrim's own lens flare, off while ours is drawn. Its setting is put back within the same frame: the game saves its settings to the
		// player's own file when it closes
		bool flareHidden = false;
		void HideEngineFlare(bool a_hide)
		{
			static RE::Setting* setting = globals::game::iniPrefSettingCollection ? globals::game::iniPrefSettingCollection->GetSetting("bLensFlare:ImageSpace") : nullptr;
			if (!setting || a_hide == flareHidden)
				return;
			if (a_hide && !setting->data.b)
				return;
			setting->data.b = !a_hide;
			flareHidden = a_hide;
		}

		Tuning Read()
		{
			// The player's own file (a trial), else the server's, else off; nonsense is off too
			const auto number = [](const char* a_key) {
				for (const char* path : { DovakarnShadows::kIniPath, DovakarnShadows::kServerIniPath }) {
					char text[32]{};
					GetPrivateProfileStringA("Look", a_key, "", text, sizeof(text), path);
					char* end = text;
					const float value = std::strtof(text, &end);
					if (end != text)
						return value >= 0 && value <= 2 ? value : 0.0f;
				}
				return 0.0f;
			};
			return { number("SunRays"), number("SunFlare") };
		}

		bool On() { return filesThere && globals::features::look.loaded && (tuning.rays > 0 || tuning.flare > 0); }

		void Compile()
		{
			shaders = {};
			shaders.tried = true;
			const auto one = [](winrt::com_ptr<ID3D11ComputeShader>& a_shader, const wchar_t* a_file) {
				a_shader.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(a_file, {}, "cs_5_0")));
			};
			one(shaders.mask, kFiles[0]);
			one(shaders.seen, kFiles[1]);
			one(shaders.blur, kFiles[2]);
			one(shaders.turn, kFiles[3]);
			one(shaders.light, kFiles[4]);
			if (!shaders)
				logger::error("[Dovakarn sunlight] off: a shader does not compile");
		}

		std::unique_ptr<Texture2D> Picture(uint32_t a_width, uint32_t a_height, DXGI_FORMAT a_format, const char* a_name)
		{
			const D3D11_TEXTURE2D_DESC desc{ a_width, a_height, 1, 1, a_format, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
			auto picture = std::make_unique<Texture2D>(desc, a_name);
			picture->CreateSRV(CD3D11_SHADER_RESOURCE_VIEW_DESC(D3D11_SRV_DIMENSION_TEXTURE2D, a_format, 0, 1));
			picture->CreateUAV(CD3D11_UNORDERED_ACCESS_VIEW_DESC(D3D11_UAV_DIMENSION_TEXTURE2D, a_format));
			return picture;
		}

		void Make(uint32_t a_width, uint32_t a_height)
		{
			auto* device = globals::d3d::device;
			if (!pictures) {
				pictures = std::make_unique<Pictures>();
				auto& p = *pictures;
				p.numbers = std::make_unique<ConstantBuffer>(ConstantBufferDesc<GpuSun>(), "Sunlight::Numbers");
				for (uint32_t i = 0; i < 3; ++i) {
					p.which[i] = std::make_unique<ConstantBuffer>(ConstantBufferDesc<float4>(), "Sunlight::Pass");
					const uint32_t which[4]{ i };
					p.which[i]->Update(which, sizeof(which));
				}

				const float nothing[4]{};
				const D3D11_SUBRESOURCE_DATA from{ nothing, 0, 0 };
				const D3D11_BUFFER_DESC desc{ sizeof(nothing), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(nothing) };
				DX::ThrowIfFailed(device->CreateBuffer(&desc, &from, p.eye.put()));
				DX::ThrowIfFailed(device->CreateShaderResourceView(p.eye.get(), nullptr, p.eyeSRV.put()));
				DX::ThrowIfFailed(device->CreateUnorderedAccessView(p.eye.get(), nullptr, p.eyeUAV.put()));

				D3D11_SAMPLER_DESC sampler{};
				sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
				sampler.MaxLOD = D3D11_FLOAT32_MAX;
				sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
				DX::ThrowIfFailed(device->CreateSamplerState(&sampler, p.smooth.put()));
				sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;  // nothing, past the edge
				DX::ThrowIfFailed(device->CreateSamplerState(&sampler, p.border.put()));
			}
			auto& p = *pictures;
			if (p.width == a_width && p.height == a_height)
				return;
			p.width = a_width, p.height = a_height;
			for (auto& way : p.ways)
				way = Picture(a_width, a_height, DXGI_FORMAT_R16G16_FLOAT, "Sunlight::Way");
			p.light = Picture(a_width, a_height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Sunlight::Light");
		}

		Rgb ToRgb(const RE::NiColor& a) { return { a.red, a.green, a.blue }; }

		// The brighter of the two moons that stand in the sky
		void ReadMoons(Sky& a_out, const RE::Sky& a_sky)
		{
			for (const auto* moon : { a_sky.masser, a_sky.secunda }) {
				if (!moon || !moon->root || moon->root->GetFlags().any(RE::NiAVObject::Flag::kHidden))
					continue;
				const auto to = Util::Moon::GetDirection(moon, globals::state->moonAndStarsLoaded);
				const auto light = Util::Moon::GetBlendColor(moon, { 1, 1, 1, 1 });
				const float bright = std::clamp(std::max({ light.x, light.y, light.z }), 0.0f, 1.0f) * Smooth(0, 0.1f, to.z);
				if (bright > a_out.moonlight)
					a_out.moonlight = bright, a_out.moon = { to.x, to.y, to.z };
			}
		}
	}

	void Tick()
	{
		if (seenRereads != DovakarnShadows::rereads) {
			const bool first = seenRereads == ~0u;
			seenRereads = DovakarnShadows::rereads;
			if (first) {
				filesThere = true;
				for (const auto* file : kFiles) {
					std::error_code ec;
					if (!std::filesystem::exists(file, ec)) {
						logger::info("[Dovakarn sunlight] off: {} is not there", std::filesystem::path(file).string());
						filesThere = false;
					}
				}
			}
			const auto read = Read();
			log = GetPrivateProfileIntA("Look", "Log", 0, DovakarnShadows::kIniPath) != 0;
			if (first || read.rays != tuning.rays || read.flare != tuning.flare)
				logger::info("[Dovakarn sunlight] SunRays={} SunFlare={}", read.rays, read.flare);
			tuning = read;
		}

		if (!On()) {
			pictures.reset();
			now = {};
			HideEngineFlare(false);
			return;
		}
		if (!shaders.tried)
			Compile();
		HideEngineFlare(tuning.flare > 0 && now.on && shaders);
	}

	void ClearShaderCache()
	{
		if (On())
			Compile();
		else
			shaders = {};
	}

	void OnSkyUpdateColors(RE::Sky* a_sky)
	{
		if (!a_sky || !On() || !shaders)
			return;
		const auto& moment = globals::features::look.Now();
		now = {};
		now.on = moment.air;
		if (!now.on)
			return;
		now.kind = moment.kind;
		now.hour = moment.hour;
		now.sun = moment.sun;
		now.sunlight = moment.sunlight;
		now.disc = ToRgb(a_sky->skyColor[Colour::kSun]);
		now.stars = ToRgb(a_sky->skyColor[Colour::kStars]);
		if (now.hour.night > 0)
			ReadMoons(now, *a_sky);

		// The engine works the colour out anew before the next call; should it ever leave ours standing, it is not taken down twice
		auto& glare = a_sky->skyColor[Colour::kSunGlare];
		if (const float left = EngineGlareLeft(tuning); left < 1 && !(glareTaken && glare == glareLeft)) {
			glare.red *= left, glare.green *= left, glare.blue *= left;
			glareLeft = glare;
			glareTaken = true;
		}
	}

	bool InShader(const RE::BSShader& a_shader)
	{
		if (!filesThere || a_shader.shaderType.get() != RE::BSShader::Type::ImageSpace)
			return false;
		const std::string_view name = a_shader.fxpFilename ? a_shader.fxpFilename : "";
		return name == "ISHDRTonemapBlendCinematic" || name == "ISHDRTonemapBlendCinematicFade";
	}

	void Draw()
	{
		shown = false;
		const auto* sky = globals::game::sky;
		const auto* water = RE::TESWaterSystem::GetSingleton();
		if (!now.on || !On() || !shaders || !sky || globals::state->IsMainOrLoadingMenuOpen() || globals::state->isMapMenuOpen || (water && water->playerUnderwater)) {
			drewBefore = false;
			return;
		}
		if (sky->sun && sky->sun->root && sky->root) {  // where it is in this very frame
			RE::NiPoint3 to = sky->sun->root->world.translate - sky->root->world.translate;
			if (to.Unitize() > 1e-3f)
				now.sun = { to.x, to.y, to.z };
		}
		const auto source = Choose(now, tuning);

		const auto& screen = *globals::game::graphicsState;
		const auto& camera = DovakarnCamera::Now();  // (the last per-frame buffer is a shadow's camera on many frames)
		View view;
		for (int i = 0; i < 3; ++i)
			view.right[i] = camera.right[i], view.up[i] = camera.up[i], view.ahead[i] = camera.ahead[i];
		if (!camera.known || std::abs(camera.lens[0][0]) < 1e-4f || std::abs(camera.lens[1][1]) < 1e-4f)
			return;
		view.wide = 1 / camera.lens[0][0], view.high = 1 / camera.lens[1][1];
		if (globals::game::cameraNear && globals::game::cameraFar)
			view.nearest = *globals::game::cameraNear, view.farthest = *globals::game::cameraFar;
		view.width = screen.screenWidth, view.height = screen.screenHeight;

		auto& cloudShadows = globals::features::cloudShadows;
		auto* clouds = cloudShadows.loaded && cloudShadows.texCubemapCloudOccCopy ? cloudShadows.texCubemapCloudOccCopy->srv.get() : nullptr;
		const float seconds = drewBefore && moonBefore == source.moon && globals::game::deltaTime ? *globals::game::deltaTime : 0.0f;
		const auto numbers = Fill(source, view, clouds != nullptr, seconds);
		drewBefore = numbers.at[2] > 0;
		moonBefore = source.moon;
		if (static uint32_t frames = 0; log && ++frames % 600 == 0)
			logger::info("[Dovakarn sunlight] {}: beams {:.2f}, glare {:.2f}, at {:.2f} {:.2f} of the picture, {:.2f} of it left; colour {:.2f} {:.2f} {:.2f}; clouds {}", source.moon ? "the moon" : "the sun",
				source.rays, source.glow, numbers.at[0], numbers.at[1], numbers.at[2], source.colour[0], source.colour[1], source.colour[2], clouds ? "known" : "not known");
		if (!drewBefore)
			return;

		globals::profiler->BeginPass("Dovakarn::Sunlight");
		globals::state->BeginPerfEvent("Dovakarn sunlight");
		Make(Small(view.width), Small(view.height));
		auto& p = *pictures;
		auto* context = globals::d3d::context;

		// The depth must not be a target while it is read
		ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
		ID3D11DepthStencilView* depthTarget = nullptr;
		context->OMGetRenderTargets(ARRAYSIZE(targets), targets, &depthTarget);
		context->OMSetRenderTargets(0, nullptr, nullptr);

		p.numbers->Update(numbers);
		ID3D11Buffer* buffers[2]{ p.numbers->CB(), nullptr };
		ID3D11SamplerState* samplers[2]{ p.smooth.get(), p.border.get() };
		ID3D11SamplerState* theirs[2]{};
		context->CSGetSamplers(0, 2, theirs);
		context->CSSetConstantBuffers(0, 1, buffers);
		context->CSSetSamplers(0, 2, samplers);

		auto* depth = globals::game::renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].depthSRV;
		const auto pass = [&](ID3D11ComputeShader* a_shader, std::array<ID3D11ShaderResourceView*, 4> a_views, ID3D11UnorderedAccessView* a_to, UINT a_x, UINT a_y) {
			ID3D11UnorderedAccessView* nowhere = nullptr;
			context->CSSetUnorderedAccessViews(0, 1, &nowhere, nullptr);
			context->CSSetShaderResources(0, 4, a_views.data());
			context->CSSetUnorderedAccessViews(0, 1, &a_to, nullptr);
			context->CSSetShader(a_shader, nullptr, 0);
			context->Dispatch(a_x, a_y, 1);
		};
		const UINT x = (p.width + 7) / 8, y = (p.height + 7) / 8;
		const bool beams = numbers.view[3] > 0;
		if (beams)
			pass(shaders.mask.get(), { depth, clouds }, p.ways[0]->uav.get(), x, y);
		pass(shaders.seen.get(), { depth, clouds }, p.eyeUAV.get(), 1, 1);
		if (beams) {
			for (int i = 0; i < 3; ++i) {
				buffers[1] = p.which[i]->CB();
				context->CSSetConstantBuffers(1, 1, &buffers[1]);
				pass(shaders.blur.get(), { p.ways[i % 2]->srv.get() }, p.ways[1 - i % 2]->uav.get(), x, y);
			}
			for (int i = 0; i < 2; ++i) {
				buffers[1] = p.which[i]->CB();
				context->CSSetConstantBuffers(1, 1, &buffers[1]);
				pass(shaders.turn.get(), { p.ways[i ? 0 : 1]->srv.get() }, p.ways[i ? 2 : 0]->uav.get(), x, y);
			}
		}
		pass(shaders.light.get(), { depth, beams ? p.ways[0]->srv.get() : nullptr, beams ? p.ways[2]->srv.get() : nullptr, p.eyeSRV.get() }, p.light->uav.get(), x, y);

		ID3D11Buffer* noBuffers[2]{};
		ID3D11ShaderResourceView* noViews[4]{};
		ID3D11UnorderedAccessView* nowhere = nullptr;
		context->CSSetUnorderedAccessViews(0, 1, &nowhere, nullptr);
		context->CSSetShaderResources(0, 4, noViews);
		context->CSSetConstantBuffers(0, 2, noBuffers);
		context->CSSetSamplers(0, 2, theirs);
		context->CSSetShader(nullptr, nullptr, 0);
		context->OMSetRenderTargets(ARRAYSIZE(targets), targets, depthTarget);
		for (auto* sampler : theirs)
			if (sampler)
				sampler->Release();
		for (auto* target : targets)
			if (target)
				target->Release();
		if (depthTarget)
			depthTarget->Release();

		theirPicture = nullptr;
		theirSampler = nullptr;
		context->PSGetShaderResources(kPictureSlot, 1, theirPicture.put());
		context->PSGetSamplers(kSamplerSlot, 1, theirSampler.put());
		auto* picture = p.light->srv.get();
		context->PSSetShaderResources(kPictureSlot, 1, &picture);
		context->PSSetSamplers(kSamplerSlot, 1, samplers);
		shown = true;

		globals::state->EndPerfEvent();
		globals::profiler->EndPass();
	}

	void Done()
	{
		HideEngineFlare(false);
		if (!shown)
			return;
		shown = false;
		auto* picture = theirPicture.get();
		auto* sampler = theirSampler.get();
		globals::d3d::context->PSSetShaderResources(kPictureSlot, 1, &picture);
		globals::d3d::context->PSSetSamplers(kSamplerSlot, 1, &sampler);
		theirPicture = nullptr;
		theirSampler = nullptr;
	}
}
