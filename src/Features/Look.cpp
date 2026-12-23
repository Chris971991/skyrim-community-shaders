#include "Features/Look.h"

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): see Features/Look.h for what this is
// and its switches.
//
// Everything it needs is in the game's sky already: the hour, the weather, the horizon's colour, the sun. Every player's game
// works the same picture out of the same sky, so two people side by side see the same haze.

#include "Buffer.h"
#include "Dovakarn/DayFire.h"
#include "Dovakarn/MainCamera.h"
#include "Dovakarn/Sunlight.h"
#include "DovakarnShadows.h"
#include "Features/ScreenSpaceGI.h"
#include "Features/Skylighting.h"
#include "Globals.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/Game.h"

namespace
{
	constexpr UINT kSlot = 13;       // of the pixel shaders; the wind's is the vertex shaders'
	constexpr UINT kVertexSlot = 3;  // for the grass's vertex shader: no vertex shader of the game's or ours has anything there
	constexpr UINT kDepthSlot = 17;  // SharedData::DepthTexture
	constexpr UINT kRoofSlot = 102, kRoofSamplerSlot = 13, kRoofNumbersSlot = 10;  // Look/DeepRoof.hlsli; nobody else's in the last pass
	constexpr uint32_t kSlabs = 8, kRoofGrid[3]{ 128, 128, 64 };                    // one for every second probe of Skylighting

	// The game's folder must hold all of it: a shader compiled without its half would be kept for good
	constexpr const wchar_t* kFiles[] = { L"Data/Shaders/Look/Look.hlsli", L"Data/Shaders/Look/Clouds.hlsli", L"Data/Shaders/ISHDRLook.hlsl", L"Data/Shaders/ISSAOCompositeLook.hlsl",
		L"Data/Shaders/ISTemporalAALook.hlsl", L"Data/Shaders/SkyLook.hlsl", L"Data/Shaders/LightingLook.hlsl", L"Data/Shaders/RunGrassLook.hlsl",
		L"Data/Shaders/EffectLook.hlsl", L"Data/Shaders/Look/SharpenCS.hlsl", L"Data/Shaders/Look/DeepRoof.hlsli", L"Data/Shaders/Look/DeepRoofCS.hlsl" };

	// The types with a shader in ChangesShader
	constexpr RE::BSShader::Type kTypes[] = { RE::BSShader::Type::ImageSpace, RE::BSShader::Type::Sky, RE::BSShader::Type::Lighting, RE::BSShader::Type::Grass,
		RE::BSShader::Type::Effect };

	using Colour = RE::TESWeather::ColorTypes;

	DovakarnLook::Rgb ToRgb(const RE::NiColor& a) { return { a.red, a.green, a.blue }; }

	DovakarnLook::Fog FogOf(const RE::Sky& a_sky)
	{
		return { a_sky.fogNear, a_sky.fogFar, a_sky.fogPower, a_sky.fogClamp, ToRgb(a_sky.skyColor[Colour::kFogNear]), ToRgb(a_sky.skyColor[Colour::kFogFar]) };
	}

	void Leave(RE::Sky& a_sky, const DovakarnLook::Fog& a_fog)
	{
		a_sky.fogNear = a_fog.from;
		a_sky.fogFar = a_fog.to;
		a_sky.fogPower = a_fog.power;
		a_sky.fogClamp = a_fog.most;
		a_sky.skyColor[Colour::kFogNear] = { a_fog.nearColour[0], a_fog.nearColour[1], a_fog.nearColour[2] };
		a_sky.skyColor[Colour::kFogFar] = { a_fog.farColour[0], a_fog.farColour[1], a_fog.farColour[2] };
	}

	bool Same(const DovakarnLook::Fog& a, const DovakarnLook::Fog& b)
	{
		return a.from == b.from && a.to == b.to && a.power == b.power && a.most == b.most && a.nearColour == b.nearColour && a.farColour == b.farColour;
	}

	DovakarnLook::Kind KindOf(const RE::TESWeather* a_weather)
	{
		using Flag = RE::TESWeather::WeatherDataFlag;
		DovakarnLook::Kind kind;
		if (a_weather) {
			const auto& flags = a_weather->data.flags;
			kind.cloudy = flags.any(Flag::kCloudy) ? 1.0f : 0.0f;
			kind.rain = flags.any(Flag::kRainy) ? 1.0f : 0.0f;
			kind.snow = flags.any(Flag::kSnow) ? 1.0f : 0.0f;
			kind.reach = DovakarnLook::ReachWeather(a_weather->GetFormID()) ? 1.0f : 0.0f;  // (Skyrim.esm is always the first file)
		}
		return kind;
	}
}

Look::Switches Look::Read()
{
	// The player's own file (a trial), else the server's, else the default; nonsense is the default too
	const auto number = [](const char* a_key, float a_default, float a_min, float a_max) {
		for (const char* path : { DovakarnShadows::kIniPath, DovakarnShadows::kServerIniPath }) {
			char text[32]{};
			GetPrivateProfileStringA("Look", a_key, "", text, sizeof(text), path);
			char* end = text;
			const float value = std::strtof(text, &end);
			if (end != text)
				return value >= a_min && value <= a_max ? value : a_default;
		}
		return a_default;
	};
	Switches read;
	read.enabled = number("Enabled", 0, -1e6f, 1e6f) != 0;
	read.log = GetPrivateProfileIntA("Look", "Log", 0, DovakarnShadows::kIniPath) != 0;
	auto& t = read.tuning;
	t.curve = number("Curve", 1, 0, 1.5f);
	t.night = number("Night", 1, 0, 1);
	t.moon = number("Moon", 1.5f, 0, 3);
	t.shade = number("Shade", 1, 0, 2);
	t.deepShade = number("DeepShade", 1, 0, 2);
	t.fogLight = number("FogLight", 1, 0, 1.5f);
	t.land = number("Land", 1, 0, 1.5f);
	t.air = number("Air", 1, 0, 1);
	t.airThick = number("AirThick", 1, 0, 4);
	t.airHeight = number("AirHeight", 1, 0.1f, 10);
	t.airReach = number("AirReach", 1, 0, 1);
	t.sunGlow = number("SunGlow", 1, 0, 4);
	t.farLeaves = number("FarLeaves", 1, 0, 2);
	t.farSharpen = number("FarSharpen", 1, 0, 1);
	t.farSnow = number("FarSnow", 1, 0, 1);
	t.grass = number("Grass", 1, 0, 1.5f);
	t.sky = number("Sky", 1, 0, 1);
	t.clouds = number("Clouds", 1, 0, 1);
	t.mist = number("Mist", 1, 0, 1);
	t.grade = number("Grade", 0, 0, 1);
	t.field = number("Field", 1, 0, 1);
	t.fieldKind = number("FieldKind", 1, 0, 4);
	t.fieldTall = number("FieldTall", 1, 0, 3);
	t.fieldSpare = number("FieldSpare", 0, -1e6f, 1e6f);
	t.flame = number("Flame", 1, 0, 1);
	t.dayFire = number("DayFire", 1, 0, 1);
	t.dayFireGlow = number("DayFireGlow", 0.35f, 0.05f, 4);
	t.dayFireReach = number("DayFireReach", 130, 20, 2000);
	t.dayFireShade = number("DayFireShade", 0.2f, 0, 0.9f);
	return read;
}

void Look::Take(const Switches& a_switches)
{
	switches = a_switches;
	const auto& t = switches.tuning;
	logger::info("[Dovakarn look] {}: Curve={} Night={} Moon={} Shade={} DeepShade={} FogLight={} Land={} Air={} AirThick={} AirHeight={} AirReach={} SunGlow={} FarLeaves={} FarSharpen={} FarSnow={} Grass={} Sky={} Clouds={} Mist={} Grade={} Field={} FieldKind={} FieldTall={} FieldSpare={} Flame={} DayFire={} DayFireGlow={} DayFireReach={} DayFireShade={} Log={}",
		switches.enabled ? "on" : "installed, off", t.curve, t.night, t.moon, t.shade, t.deepShade, t.fogLight, t.land, t.air, t.airThick, t.airHeight, t.airReach, t.sunGlow, t.farLeaves, t.farSharpen, t.farSnow, t.grass, t.sky, t.clouds, t.mist, t.grade,
		t.field, t.fieldKind, t.fieldTall, t.fieldSpare, t.flame, t.dayFire, t.dayFireGlow, t.dayFireReach, t.dayFireShade,
		switches.log);
}

void Look::PostPostLoad()
{
	// Only called when Look.ini is there and fits
	available = true;
	for (const auto* file : kFiles) {
		std::error_code ec;
		if (!std::filesystem::exists(file, ec)) {
			logger::warn("[Dovakarn look] off: {} is not there", std::filesystem::path(file).string());
			available = false;
		}
	}
	Take(Read());
	loaded = available && switches.enabled;
}

void Look::CompileOwn()
{
	deepRoof.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\Look\\DeepRoofCS.hlsl", {}, "cs_5_0")));
	slabs = 0;
	sharpen.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\Look\\SharpenCS.hlsl", {}, "cs_5_0")));
	if (!sharpenNumbers)
		sharpenNumbers = std::make_unique<ConstantBuffer>(ConstantBufferDesc<SharpenNumbers>(), "Look::SharpenNumbers");
}

void Look::ClearShaderCache()
{
	DovakarnSunlight::ClearShaderCache();
	if (loaded)
		CompileOwn();
}

void Look::PollSwitches()
{
	if (seenRereads == DovakarnShadows::rereads)
		return;
	seenRereads = DovakarnShadows::rereads;
	if (!available)
		return;
	Take(Read());
	cost = {};
	if (switches.enabled == loaded)
		return;

	loaded = switches.enabled;
	if (loaded) {
		CompileOwn();
	} else {
		PutBack(globals::game::sky);
		ID3D11Buffer* none = nullptr;
		globals::d3d::context->PSSetConstantBuffers(kSlot, 1, &none);
		globals::d3d::context->VSSetConstantBuffers(kVertexSlot, 1, &none);
		buffer.reset();
		now = shown = {};
		land = {};
	}
	// The compiled shaders of these types were built the other way: they come back from the other way's cache files
	for (const auto type : kTypes)
		globals::shaderCache->Clear(type);
	globals::features::screenSpaceGI.ForgetWhileCompiling();
}

// Must cover every permutation whose code changes with LOOK
bool Look::ChangesShader(const RE::BSShader& a_shader, uint32_t a_descriptor) const
{
	if (!loaded)
		return false;
	using Flags = SIE::ShaderCache::LightingShaderFlags;
	using Techniques = SIE::ShaderCache::LightingShaderTechniques;
	const auto bit = [](auto a_flag) { return static_cast<uint32_t>(a_flag); };
	switch (a_shader.shaderType.get()) {
	case RE::BSShader::Type::Sky:
		{
			using Sky = SIE::ShaderCache::SkyShaderTechniques;
			const uint32_t technique = a_descriptor & 255;
			return technique == bit(Sky::SunGlare) || technique == bit(Sky::Sky) || technique == bit(Sky::Clouds) || technique == bit(Sky::CloudsLerp) ||
			       technique == bit(Sky::CloudsFade);
		}
	case RE::BSShader::Type::Grass:
		return true;  // both halves and the depth drawn first: a blade moved in one and not in the others has holes
	case RE::BSShader::Type::Lighting:
		{
			const uint32_t technique = (a_descriptor >> 24) & 0x3F;
			// Far trees (the distant views' own): plain, with holes, nothing else
			if (technique == bit(Techniques::None))
				return (a_descriptor & ~bit(Flags::Deferred)) == (bit(Flags::VC) | bit(Flags::DoAlphaTest));
			// Far rock and mountains with snow on them, not those of the world map
			if (technique == bit(Techniques::LODObjects) || technique == bit(Techniques::LODObjectHD))
				return (a_descriptor & bit(Flags::ProjectedUV)) && !(a_descriptor & (bit(Flags::WorldMap) | bit(Flags::TruePbr)));
			return false;
		}
	case RE::BSShader::Type::Effect:
		{
			// The mist round mountains: Effect.hlsl's own IS_VOLUMETRIC_FOG, seen (not its motion)
			using Effect = SIE::ShaderCache::EffectShaderFlags;
			constexpr uint32_t kHas = bit(Effect::Soft) | bit(Effect::Normals) | bit(Effect::Texture) | bit(Effect::Falloff) | bit(Effect::Vc);
			constexpr uint32_t kHasNot = bit(Effect::Lighting) | bit(Effect::Particles) | bit(Effect::StripParticles) | bit(Effect::Blood) | bit(Effect::Membrane) |
			                             bit(Effect::AddBlend) | bit(Effect::MultBlend) | bit(Effect::MultBlendDecal) | bit(Effect::AlphaTest) | bit(Effect::Deferred) |
			                             bit(Effect::Skinned) | bit(Effect::MotionVectorsNormals);
			return (a_descriptor & (kHas | kHasNot)) == kHas;
		}
	case RE::BSShader::Type::ImageSpace:
		{
			const std::string_view name = a_shader.fxpFilename ? a_shader.fxpFilename : "";
			return name == "ISHDRTonemapBlendCinematic" || name == "ISHDRTonemapBlendCinematicFade" || name == "ISSAOCompositeFog" ||
			       name == "ISSAOCompositeSAOFog" || name == "ISTemporalAA";
		}
	default:
		return false;
	}
}

bool Look::Outside(const RE::Sky* a_sky)
{
	const auto* player = globals::game::player;
	if (!a_sky || !player || a_sky->mode != RE::Sky::Mode::kFull)
		return outside = false;
	const auto* cell = player->GetParentCell();
	const auto* world = player->GetWorldspace();
	if (cell && cell->IsInteriorCell())
		return outside = false;
	if (!world)  // between two cells: where it was a frame ago
		return outside;
	while (world->parentWorld && world->parentUseFlags.any(RE::TESWorldSpace::ParentUseFlag::kUseLODData))
		world = world->parentWorld;
	const std::string_view name = world->editorID.c_str() ? world->editorID.c_str() : "";
	return outside = name == "Tamriel" || name == "DLC2SolstheimWorld" || name == "DLC01FalmerValley";
}

void Look::SeeFlames(const RE::Sky* a_sky)
{
	const auto* state = globals::state;
	moment.flames = !state->IsMainOrLoadingMenuOpen() && !state->isMapMenuOpen;
	if (a_sky && a_sky->mode == RE::Sky::Mode::kFull && a_sky->currentClimate) {
		const auto& timing = a_sky->currentClimate->timing;  // tens of minutes
		const float up = DovakarnLook::HourOf(a_sky->currentGameHour, timing.sunrise.begin / 6.0f, timing.sunrise.end / 6.0f, timing.sunset.begin / 6.0f, timing.sunset.end / 6.0f).day;
		const auto light = ToRgb(a_sky->skyColor[Colour::kSunlight]);
		moment.daylight = DovakarnLook::Daylight(up, light);  // (behind the map too: a lamp must not flare up in the frame the map closes)
		if (moment.flames)
			moment.sunUp = up, moment.sunlight = light;
	}
	if (!moment.flames)
		return;
	if (globals::game::cameraNear && globals::game::cameraFar) {
		moment.cameraNear = *globals::game::cameraNear;
		moment.cameraFar = *globals::game::cameraFar;
	}
}

void Look::PutBack(RE::Sky* a_sky)
{
	if (written && a_sky && Same(FogOf(*a_sky), ours))
		Leave(*a_sky, game);
	written = false;
}

void Look::OnSkyUpdateColors(RE::Sky* a_sky)
{
	if (!loaded || !a_sky)
		return;
	LARGE_INTEGER start{};
	if (switches.log)
		QueryPerformanceCounter(&start);

	// The game works its fog out anew each time; should it ever leave ours standing, ours is not taken for its own
	PutBack(a_sky);

	const auto* state = globals::state;
	const bool here = Outside(a_sky) && !state->IsMainOrLoadingMenuOpen() && !state->isMapMenuOpen;
	moment = {};
	moment.grade = here;
	moment.air = here && !a_sky->flags.any(RE::Sky::Flags::kHideSky);
	SeeFlames(a_sky);
	if (here) {
		game = FogOf(*a_sky);
		moment.fog = game;
		moment.horizon = ToRgb(a_sky->skyColor[Colour::kHorizon]);
		moment.skyLower = ToRgb(a_sky->skyColor[Colour::kSkyLower]);
		moment.ambient = ToRgb(a_sky->skyColor[Colour::kAmbient]);
		if (a_sky->sun && a_sky->sun->root) {
			RE::NiPoint3 sun = a_sky->sun->root->local.translate;
			if (sun.Unitize() > 1e-3f)
				moment.sun = { sun.x, sun.y, sun.z };
		}

		const auto coming = KindOf(a_sky->currentWeather);
		const auto leaving = a_sky->lastWeather ? KindOf(a_sky->lastWeather) : coming;
		const float changed = a_sky->lastWeather ? std::clamp(a_sky->currentWeatherPct, 0.0f, 1.0f) : 1.0f;
		moment.kind = { DovakarnLook::Mix(leaving.cloudy, coming.cloudy, changed), DovakarnLook::Mix(leaving.rain, coming.rain, changed),
			DovakarnLook::Mix(leaving.snow, coming.snow, changed), DovakarnLook::Mix(leaving.reach, coming.reach, changed) };

		if (const auto* climate = a_sky->currentClimate) {
			const auto& timing = climate->timing;  // tens of minutes
			moment.hour = DovakarnLook::HourOf(a_sky->currentGameHour, timing.sunrise.begin / 6.0f, timing.sunrise.end / 6.0f, timing.sunset.begin / 6.0f, timing.sunset.end / 6.0f);
		}

		const auto* camera = RE::PlayerCamera::GetSingleton();
		moment.cameraHeight = camera && camera->cameraRoot ? camera->cameraRoot->world.translate.z : Util::GetEyePosition().z;
	}

	now = DovakarnLook::Fill(moment, switches.tuning);
	// The engine works both out anew before the next call; the sky's light is taken where it is handed on (SkyLight)
	land = DovakarnLook::Land(moment, switches.tuning);
	auto& sunlight = a_sky->skyColor[Colour::kSunlight];
	sunlight.red *= land.sun;
	sunlight.green *= land.sun;
	sunlight.blue *= land.sun;
	if (now.airShape[2] > 0) {
		Leave(*a_sky, DovakarnLook::Follow(now, game));
		ours = FogOf(*a_sky);
		written = true;
	}

	if (switches.log) {
		LARGE_INTEGER end;
		QueryPerformanceCounter(&end);
		cost.ticks += end.QuadPart - start.QuadPart;
		++cost.updates;
	}
}

const DovakarnLook::LandLight* Look::SkyLight(const void* a_cube) const
{
	const auto* sky = globals::game::sky;
	return loaded && sky && a_cube == &sky->directionalAmbientColors && !land.SkyAsItIs() ? &land : nullptr;
}

void Look::Reset()
{
	// (State::Reset reads the open menus once a frame, after this; one frame old is soon enough)
	auto* sky = globals::game::sky;
	const auto* state = globals::state;
	if (!Outside(sky) || state->IsMainOrLoadingMenuOpen() || state->isMapMenuOpen) {
		PutBack(sky);
		moment = {};
		SeeFlames(sky);
		now = DovakarnLook::Fill(moment, switches.tuning);
		land = {};
	}
	Bind();
	DovakarnDayFire::Tick(switches.log);

	if (switches.log && ++cost.frames >= 600) {
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		const auto& m = moment;
		const auto through = [&](float a_distance) { return (1 - DovakarnLook::Through(now, a_distance)[1] * (1 - game.Hidden(DovakarnLook::kStart))) * 100; };
		logger::info("[Dovakarn look] {}; main thread {:.1f} microseconds each of {} times in {} frames; hour: dawn {:.2f} day {:.2f} dusk {:.2f} night {:.2f}; cloudy {:.2f} "
					 "rain {:.2f} snow {:.2f}; day grade {:.2f}; shade at noon {:.2f}, light under deep roofs {:.2f}; the Reach {:.2f}; fire {:.2f}, sun up {:.2f}; of the sun's light {:.2f}, of the sky's {:.2f}, in a white fog's colour {:.2f}; the game's fog {:.0f} to {:.0f}, power {:.2f}, most {:.2f}, ours for water {:.0f} to {:.0f}, power {:.2f}; "
					 "green hidden at 25,000 {:.0f}% (game {:.0f}%), 46,000 {:.0f}% ({:.0f}%), 100,000 {:.0f}% ({:.0f}%); horizon {:.2f} {:.2f} {:.2f}; camera at {:.0f}",
			m.air ? "outside" : "as it was here", cost.updates ? static_cast<double>(cost.ticks) * 1e6 / static_cast<double>(frequency.QuadPart) / cost.updates : 0.0, cost.updates, cost.frames,
			m.hour.dawn, m.hour.day, m.hour.dusk, m.hour.night, m.kind.cloudy, m.kind.rain, m.kind.snow, now.grade[0], now.mist[3], slabs >= kSlabs ? DovakarnLook::RoofLight(m, switches.tuning) : 0.0f, m.kind.reach, now.fire[0], now.fire[3], land.sun, land.sky, land.inFog, game.from, game.to, game.power, game.most, ours.from,
			ours.to, ours.power, through(25000), game.Hidden(25000) * 100, through(46000), game.Hidden(46000) * 100, through(100000), game.Hidden(100000) * 100, m.horizon[0],
			m.horizon[1], m.horizon[2], m.cameraHeight);
		cost = {};
	}
}

bool Look::EasesSharpening() const
{
	return loaded && sharpen && buffer && shown.sharpen[3] > 0;
}

void Look::Sharpen(ID3D11ShaderResourceView* a_picture, ID3D11UnorderedAccessView* a_out, float a_strength, float a_exposure)
{
	auto* context = globals::d3d::context;
	const auto& depth = globals::game::renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];
	globals::profiler->BeginPass("Look::Sharpen");
	globals::state->BeginPerfEvent("Look Sharpen");

	sharpenNumbers->Update(SharpenNumbers{ a_strength, a_exposure });
	ID3D11Buffer* numbers = sharpenNumbers->CB();
	ID3D11Buffer* look = buffer->CB();
	context->CSSetConstantBuffers(0, 1, &numbers);
	context->CSSetConstantBuffers(kSlot, 1, &look);
	ID3D11ShaderResourceView* views[]{ a_picture, depth.depthSRV };
	context->CSSetShaderResources(0, ARRAYSIZE(views), views);
	context->CSSetUnorderedAccessViews(0, 1, &a_out, nullptr);
	context->CSSetShader(sharpen.get(), nullptr, 0);

	const auto& screen = *globals::game::graphicsState;
	context->Dispatch((screen.screenWidth + 7) / 8, (screen.screenHeight + 7) / 8, 1);

	ID3D11Buffer* noBuffer = nullptr;
	ID3D11ShaderResourceView* noViews[ARRAYSIZE(views)]{};
	ID3D11UnorderedAccessView* noOut = nullptr;
	context->CSSetConstantBuffers(0, 1, &noBuffer);
	context->CSSetConstantBuffers(kSlot, 1, &noBuffer);
	context->CSSetShaderResources(0, ARRAYSIZE(noViews), noViews);
	context->CSSetUnorderedAccessViews(0, 1, &noOut, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);

	globals::state->EndPerfEvent();
	globals::profiler->EndPass();
}

void Look::Bind()
{
	if (!loaded)
		return;
	if (!buffer) {
		buffer = std::make_unique<ConstantBuffer>(ConstantBufferDesc<DovakarnLook::GpuLook>(), "Look::Buffer");
		buffer->Update(now);
		shown = now;
	} else if (std::memcmp(&now, &shown, sizeof(now)) != 0) {
		buffer->Update(now);
		shown = now;
	}
	ID3D11Buffer* bound = buffer->CB();
	globals::d3d::context->PSSetConstantBuffers(kSlot, 1, &bound);
	globals::d3d::context->VSSetConstantBuffers(kVertexSlot, 1, &bound);
}

void Look::BeginPicture()
{
	Bind();
	pictureHasDepth = loaded && (now.fire[0] > 0 || now.airColour[3] > 0 || now.mist[3] > 0 || (slabs >= kSlabs && DovakarnLook::RoofLight(moment, switches.tuning) > 0));
	if (!pictureHasDepth)
		return;
	// The engine takes the depth off its targets before it finishes the picture (Main_PostProcessing), so it can be read here; behind an upscaler it is as big as the picture by now.
	// Should it still be one, D3D would hand the shader nothing without a word, so it goes; this pass sets targets of its own next
	auto* context = globals::d3d::context;
	ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
	ID3D11DepthStencilView* depthTarget = nullptr;
	context->OMGetRenderTargets(ARRAYSIZE(targets), targets, &depthTarget);
	if (depthTarget) {
		context->OMSetRenderTargets(ARRAYSIZE(targets), targets, nullptr);
		depthTarget->Release();
	}
	for (auto* target : targets)
		if (target)
			target->Release();
	ID3D11ShaderResourceView* depth = globals::game::renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].depthSRV;
	context->PSSetShaderResources(kDepthSlot, 1, &depth);
	BindDeepRoofs();
}

void Look::FindDeepRoofs()
{
	const auto& sky = globals::features::skylighting;
	if (!loaded || !deepRoof || !sky.loaded || !sky.texProbeArray || DovakarnLook::RoofLight(moment, switches.tuning) <= 0) {
		slabs = 0;
		return;
	}
	auto* context = globals::d3d::context;
	if (!deepRoofs) {
		const D3D11_TEXTURE3D_DESC desc{ kRoofGrid[0], kRoofGrid[1], kRoofGrid[2], 1, DXGI_FORMAT_R8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
		D3D11_SHADER_RESOURCE_VIEW_DESC seen{ .Format = desc.Format, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D };
		seen.Texture3D = { 0, 1 };
		D3D11_UNORDERED_ACCESS_VIEW_DESC writes{ .Format = desc.Format, .ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D };
		writes.Texture3D = { 0, 0, desc.Depth };
		deepRoofs = std::make_unique<Texture3D>(desc, "Look::DeepRoofs");
		deepRoofs->CreateSRV(seen);
		deepRoofs->CreateUAV(writes);
		slab = std::make_unique<ConstantBuffer>(ConstantBufferDesc<Slab>(), "Look::Slab");
		roofNumbers = std::make_unique<ConstantBuffer>(ConstantBufferDesc<DovakarnLook::GpuRoof>(), "Look::RoofNumbers");
		D3D11_SAMPLER_DESC sampler{};
		sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sampler.MaxLOD = D3D11_FLOAT32_MAX;
		DX::ThrowIfFailed(globals::d3d::device->CreateSamplerState(&sampler, wraps.put()));
	}

	globals::profiler->BeginPass("Look::DeepRoofs");
	slab->Update(Slab{ { 0, 0, slabs % kSlabs * (kRoofGrid[2] / kSlabs), 0 } });
	ID3D11Buffer* from = slab->CB();
	ID3D11ShaderResourceView* probes = sky.texProbeArray->srv.get();
	ID3D11UnorderedAccessView* out = deepRoofs->uav.get();
	context->CSSetConstantBuffers(0, 1, &from);
	context->CSSetShaderResources(0, 1, &probes);
	context->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
	context->CSSetShader(deepRoof.get(), nullptr, 0);
	context->Dispatch(kRoofGrid[0] / 8, kRoofGrid[1] / 8, kRoofGrid[2] / kSlabs / 8);
	from = nullptr, probes = nullptr, out = nullptr;
	context->CSSetConstantBuffers(0, 1, &from);
	context->CSSetShaderResources(0, 1, &probes);
	context->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
	context->CSSetShader(nullptr, nullptr, 0);
	globals::profiler->EndPass();
	slabs = slabs + 1 < 2 * kSlabs ? slabs + 1 : kSlabs;
}

void Look::BindDeepRoofs()
{
	const auto& camera = DovakarnCamera::Now();
	if (slabs < kSlabs || !camera.known)
		return;
	const auto numbers = DovakarnLook::FillRoof(DovakarnLook::RoofLight(moment, switches.tuning), camera.at, camera.right, camera.up, camera.ahead, camera.back);
	if (numbers.eye[3] <= 0)
		return;
	roofNumbers->Update(numbers);
	auto* context = globals::d3d::context;
	ID3D11Buffer* camera_ = roofNumbers->CB();
	ID3D11ShaderResourceView* seen = deepRoofs->srv.get();
	ID3D11SamplerState* sampler = wraps.get();
	context->PSSetConstantBuffers(kRoofNumbersSlot, 1, &camera_);
	context->PSSetShaderResources(kRoofSlot, 1, &seen);
	theirSampler = nullptr;
	context->PSGetSamplers(kRoofSamplerSlot, 1, theirSampler.put());  // (the engine remembers what it put in each of the sixteen and does not put it there twice)
	context->PSSetSamplers(kRoofSamplerSlot, 1, &sampler);
	roofsBound = true;
}

void Look::EndPicture()
{
	if (!pictureHasDepth)
		return;
	ID3D11ShaderResourceView* depth = Util::GetCurrentSceneDepthSRV(true);  // what State::UpdateSharedData puts there
	globals::d3d::context->PSSetShaderResources(kDepthSlot, 1, &depth);
	if (std::exchange(roofsBound, false)) {
		ID3D11Buffer* noBuffer = nullptr;
		ID3D11ShaderResourceView* noView = nullptr;
		ID3D11SamplerState* sampler = theirSampler.get();
		globals::d3d::context->PSSetConstantBuffers(kRoofNumbersSlot, 1, &noBuffer);
		globals::d3d::context->PSSetShaderResources(kRoofSlot, 1, &noView);
		globals::d3d::context->PSSetSamplers(kRoofSamplerSlot, 1, &sampler);
		theirSampler = nullptr;
	}
}
