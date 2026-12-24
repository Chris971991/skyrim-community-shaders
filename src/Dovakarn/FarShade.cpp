#include "Dovakarn/FarShade.h"

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): see Dovakarn/FarShade.h for what this is and its switches.

#include "Dovakarn/FarLamps.h"
#include "Dovakarn/FarShadeMap.h"
#include "DovakarnShadows.h"
#include "Features/Look.h"
#include "Features/Skylighting.h"
#include "Globals.h"
#include "State.h"
#include "Utils/D3D.h"

#include "RE/B/BSResourceNiBinaryStream.h"

#include <thread>

namespace DovakarnFarShade
{
	namespace
	{
		constexpr const wchar_t* kShadowShader = L"Data\\Shaders\\FarShade\\FarShadowCS.hlsl";
		constexpr const wchar_t* kFiles[] = { kShadowShader, L"Data\\Shaders\\FarShade\\FarCompositeCS.hlsl", L"Data\\Shaders\\FarShade\\FarShade.hlsli" };

		struct Switches
		{
			float shadow = 0;
			float sky = 0;
			float woods = 1;
			float soft = 1;
			float open = 0.7f;
			int map = 128;
			int frames = 256;
			bool operator==(const Switches&) const = default;
		};

		struct World
		{
			std::string name;
			int asked = 0;  // units a point wanted when it was loaded
			FarMapHead head{};
			winrt::com_ptr<ID3D11Texture2D> heights, trees, sky;
			winrt::com_ptr<ID3D11ShaderResourceView> heightsSRV, treesSRV, skySRV;
		};

		Switches switches;
		bool filesThere = false;
		uint32_t seenRereads = ~0u;

		std::mutex lock;                 // guards arrived
		std::shared_ptr<World> arrived;  // from the loading thread
		std::atomic<bool> loading{ false };
		std::shared_ptr<World> world;
		std::unordered_set<std::string> none;  // worlds without a map

		bool shadowActive = false;
		bool skyActive = false;

		std::unique_ptr<Texture2D> shade;
		std::unique_ptr<ConstantBuffer> shadowCB, skyCB;
		winrt::com_ptr<ID3D11ComputeShader> shadowShader;
		bool shadowShaderTried = false;
		winrt::com_ptr<ID3D11SamplerState> linear;

		uint32_t step = 0;      // where the round over the map stands
		uint32_t nearStep = 0;
		int hurry = 0;          // frames left of a quick round: a new world, or the sun has jumped
		bool fresh = true;      // nothing in the texture yet
		float3 sunNow{};        // the way to the sun this round works with
		float3 sunLast{};

		Switches Read()
		{
			// The player's own file, else the server's, else the default; nonsense is the default too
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
			Switches s;
			s.shadow = number("FarShadow", 0, 0, 1);
			s.sky = number("FarSky", 0, 0, 3);
			s.woods = number("FarWoods", 1, 0, 3);
			s.soft = number("FarSoft", 1, 0.2f, 4);
			s.open = number("FarOpen", 0.7f, 0, 1);
			s.map = number("FarMap", 128, 64, 128) < 100 ? 64 : 128;
			s.frames = static_cast<int>(number("FarShadowFrames", 256, 16, 4096));
			return s;
		}

		// The world whose ground and far views are drawn here: a walled town shows Tamriel's
		std::string WorldName()
		{
			auto* tes = globals::game::tes;
			auto* space = tes ? tes->GetRuntimeData2().worldSpace : nullptr;
			if (!space || tes->interiorCell)
				return {};
			while (space->parentWorld && space->parentUseFlags.all(RE::TESWorldSpace::ParentUseFlag::kUseLandData, RE::TESWorldSpace::ParentUseFlag::kUseLODData))
				space = space->parentWorld;
			const char* name = space->GetFormEditorID();
			return name ? name : "";
		}

		bool ReadFile(const std::string& a_path, std::vector<uint8_t>& a_bytes)
		{
			RE::BSResourceNiBinaryStream stream(a_path);  // loose, or out of an archive
			if (!stream.good())
				return false;
			FarMapHead head{};
			if (!stream.read(reinterpret_cast<char*>(&head), sizeof(head)) || !head.Fits()) {
				logger::error("[Dovakarn far shade] {} is not a map this version reads", a_path);
				return false;
			}
			a_bytes.resize(head.Bytes());
			std::memcpy(a_bytes.data(), &head, sizeof(head));
			const auto rest = static_cast<uint32_t>(a_bytes.size() - sizeof(head));
			if (!stream.read(reinterpret_cast<char*>(a_bytes.data() + sizeof(head)), rest)) {
				logger::error("[Dovakarn far shade] {} is cut short", a_path);
				return false;
			}
			return true;
		}

		winrt::com_ptr<ID3D11Texture2D> Make(const uint8_t* a_data, uint32_t a_width, uint32_t a_height, uint32_t a_mips, DXGI_FORMAT a_format,
			winrt::com_ptr<ID3D11ShaderResourceView>& a_view, const char* a_name)
		{
			std::vector<D3D11_SUBRESOURCE_DATA> parts(a_mips);
			for (uint32_t m = 0; m < a_mips; ++m) {
				const uint32_t w = std::max(1u, a_width >> m), h = std::max(1u, a_height >> m);
				parts[m] = { a_data, FarMapHead::RowBytes(w, a_format != DXGI_FORMAT_R16_UNORM), 0 };
				a_data += FarMapHead::LevelBytes(w, h, a_format != DXGI_FORMAT_R16_UNORM);
			}
			D3D11_TEXTURE2D_DESC desc{ .Width = a_width, .Height = a_height, .MipLevels = a_mips, .ArraySize = 1, .Format = a_format, .SampleDesc = { .Count = 1 },
				.Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE };
			winrt::com_ptr<ID3D11Texture2D> texture;
			DX::ThrowIfFailed(globals::d3d::device->CreateTexture2D(&desc, parts.data(), texture.put()));
			DX::ThrowIfFailed(globals::d3d::device->CreateShaderResourceView(texture.get(), nullptr, a_view.put()));
			Util::SetResourceName(texture.get(), a_name);
			return texture;
		}

		void Load(std::string a_name, int a_asked)
		{
			auto got = std::make_shared<World>();
			got->name = a_name;
			got->asked = a_asked;
			const auto begun = std::chrono::steady_clock::now();
			try {
				std::vector<uint8_t> bytes;
				std::string path;
				bool there = false;
				for (const int fine : { a_asked, a_asked == 64 ? 128 : 64 }) {
					path = std::format("textures\\dovakarn\\farshade\\{}.{}.far", a_name, fine);
					if ((there = ReadFile(path, bytes)))
						break;
				}
				if (there) {
					std::memcpy(&got->head, bytes.data(), sizeof(FarMapHead));
					const auto& h = got->head;
					const uint8_t* at = bytes.data() + sizeof(FarMapHead);
					got->heights = Make(at, h.width, h.height, h.mips, DXGI_FORMAT_R16_UNORM, got->heightsSRV, "DovakarnFarShade::Heights");
					at += h.HeightBytes();
					got->trees = Make(at, h.width, h.height, h.treeMips, DXGI_FORMAT_BC5_UNORM, got->treesSRV, "DovakarnFarShade::Trees");
					at += h.TreeBytes();
					got->sky = Make(at, h.skyWidth, h.skyHeight, 1, DXGI_FORMAT_BC7_UNORM, got->skySRV, "DovakarnFarShade::Sky");
					logger::info("[Dovakarn far shade] {}: {} x {} points, {} units a point, {:.0f} MB, read in {:.0f} ms", path, h.width, h.height, h.unitsPerPoint,
						bytes.size() / 1048576.0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
				} else {
					logger::info("[Dovakarn far shade] no map for {}", a_name);
				}
			} catch (const std::exception& e) {
				logger::error("[Dovakarn far shade] {}: {}", a_name, e.what());
				got->heights = nullptr;
			}
			{
				std::lock_guard guard(lock);
				arrived = std::move(got);
			}
			loading = false;
		}

		bool MakeShade()
		{
			const auto& h = world->head;
			shade.reset();
			D3D11_TEXTURE2D_DESC desc{ .Width = h.width, .Height = h.height, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R16G16_UNORM, .SampleDesc = { .Count = 1 },
				.Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS };
			try {
				shade = std::make_unique<Texture2D>(desc, "DovakarnFarShade::Shade");
				shade->CreateSRV({ .Format = desc.Format, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = { .MostDetailedMip = 0, .MipLevels = 1 } });
				shade->CreateUAV({ .Format = desc.Format, .ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D, .Texture2D = { .MipSlice = 0 } });
				if (!shadowCB)
					shadowCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<ShadowCB>(), "DovakarnFarShade::ShadowCB");
			} catch (const std::exception& e) {
				logger::error("[Dovakarn far shade] no room for the shade of {}: {}", world->name, e.what());
				shade.reset();
				return false;
			}
			fresh = true;
			step = nearStep = 0;
			return true;
		}

		float RealShadowEnd()
		{
			static RE::Setting* setting = nullptr;
			if (!setting)
				if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton())
					setting = prefs->GetSetting("fShadowDistance:Display");
			if (!setting)
				if (auto* ini = RE::INISettingCollection::GetSingleton())
					setting = ini->GetSetting("fShadowDistance:Display");
			const float v = setting ? setting->GetFloat() : 8000.0f;
			return v > 500.0f && v < 100000.0f ? v : 8000.0f;
		}

		ID3D11SamplerState* Linear()
		{
			if (!linear) {
				D3D11_SAMPLER_DESC desc{ .Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
					.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .MaxAnisotropy = 1, .MaxLOD = D3D11_FLOAT32_MAX };
				DX::ThrowIfFailed(globals::d3d::device->CreateSamplerState(&desc, linear.put()));
			}
			return linear.get();
		}

		// The way to the light that lights the world now (the sun, by night a moon), as Terrain Shadows takes it
		bool ToSun(float3& a_to)
		{
			auto* accumulator = *globals::game::currentAccumulator.get();
			auto* node = accumulator ? accumulator->GetRuntimeData().activeShadowSceneNode : nullptr;
			auto* light = node && node->GetRuntimeData().sunLight ? skyrim_cast<RE::NiDirectionalLight*>(node->GetRuntimeData().sunLight->light.get()) : nullptr;
			if (!light)
				return false;
			const auto& d = light->GetWorldDirection();
			a_to = { -d.x, -d.y, -d.z };
			if (a_to.z < 0)
				a_to = -a_to;
			if (a_to.LengthSquared() < 0.25f)
				return false;
			a_to.Normalize();
			return true;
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
						logger::info("[Dovakarn far shade] off: {} is not there", std::filesystem::path(file).string());
						filesThere = false;
					}
				}
			}
			const auto read = Read();
			if (first || !(read == switches)) {
				switches = read;
				hurry = 64;
				none.clear();
				logger::info("[Dovakarn far shade] FarShadow={} FarSky={} FarWoods={} FarOpen={} FarSoft={} FarMap={} FarShadowFrames={}", switches.shadow, switches.sky, switches.woods,
					switches.open, switches.soft, switches.map, switches.frames);
			}
		}

		shadowActive = skyActive = false;
		const auto& terrain = globals::features::terrainShadows;
		if (!filesThere || (switches.shadow <= 0 && switches.sky <= 0) || !terrain.loaded || !terrain.settings.EnableTerrainShadow) {
			if (world && !loading) {
				world.reset();
				shade.reset();
			}
			return;
		}

		{
			std::lock_guard guard(lock);
			if (arrived) {
				if (arrived->heights) {
					world = std::move(arrived);
					shade.reset();
				} else {
					none.insert(arrived->name);
				}
				arrived.reset();
			}
		}

		const auto name = WorldName();
		if (name.empty())
			return;
		if (!world || world->name != name || world->asked != switches.map) {
			if (!none.contains(name) && !loading.exchange(true))
				std::thread(Load, name, switches.map).detach();
			if (!world || world->name != name)
				return;
		}
		skyActive = switches.sky > 0;
		shadowActive = switches.shadow > 0 && (shade || MakeShade());
		if (!shadowActive && switches.shadow <= 0)
			shade.reset();
	}

	bool ShadowActive() { return shadowActive; }
	bool SkyActive() { return skyActive; }

	TerrainShadows::PerFrame ShadowData()
	{
		const auto& h = world->head;
		const float2 size{ h.width * h.unitsPerPoint, h.height * h.unitsPerPoint };
		TerrainShadows::PerFrame data{ .EnableTerrainShadow = !fresh };
		data.Scale = { 1 / size.x, 1 / size.y, 1 };
		data.Offset = { -h.originX / size.x, -h.originY / size.y };
		data.ZRange = { ShadeLow(h), ShadeHigh(h) };
		return data;
	}

	void UpdateShadow(ID3D11ShaderResourceView* a_land, const TerrainShadows::PerFrame& a_landData)
	{
		ZoneScoped;
		if (!shadowActive)
			return;
		if (!shadowShader && !shadowShaderTried) {
			shadowShaderTried = true;
			shadowShader.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(kShadowShader, {}, "cs_5_0")));
		}
		float3 toSun;
		if (!shadowShader || !ToSun(toSun))
			return;

		auto* context = globals::d3d::context;
		TracyD3D11Zone(globals::state->tracyCtx, "Dovakarn far shadow");

		// Every point works with one sun for a whole round, so neighbours never stand in different light. A jump (a wait, a new
		// place, sun to moon) is caught up at once.
		constexpr uint32_t kEvery = 8, kOffsets = kEvery * kEvery;
		if (fresh || sunLast.Dot(toSun) < 0.9994f)  // 2 degrees since the last frame
			hurry = kOffsets;
		sunLast = toSun;

		const auto& h = world->head;
		const auto camera = Util::GetEyePosition();
		ShadowCB data{};
		SetMap(data, h);
		data.camera[0] = camera.x;
		data.camera[1] = camera.y;
		data.realShadowEnd = RealShadowEnd();
		data.strength = switches.shadow;
		data.woods = switches.woods;
		data.hasLand = a_land && a_landData.EnableTerrainShadow;
		data.landScale[0] = a_landData.Scale.x;
		data.landScale[1] = a_landData.Scale.y;
		data.landOffset[0] = a_landData.Offset.x;
		data.landOffset[1] = a_landData.Offset.y;
		data.landRange[0] = a_landData.ZRange.x;
		data.landRange[1] = a_landData.ZRange.y;

		// Bands of the map: one of the 64 places of an 8 x 8 square in one band a frame
		const uint32_t bands = std::clamp<uint32_t>(switches.frames / kOffsets, 1, 64);
		const uint32_t round = kOffsets * bands;
		const uint32_t runs = hurry > 0 ? 4 * bands : 1;
		if (step % round == 0 || hurry == static_cast<int>(kOffsets) || fresh)
			sunNow = toSun;

		SetSun(data, &sunNow.x, switches.soft);

		ID3D11ShaderResourceView* unbound = nullptr;
		context->PSSetShaderResources(60, 1, &unbound);
		context->CSSetShaderResources(60, 1, &unbound);
		ID3D11ShaderResourceView* srvs[3]{ world->heightsSRV.get(), world->treesSRV.get(), a_land };
		ID3D11UnorderedAccessView* uav = shade->uav.get();
		ID3D11SamplerState* sampler = Linear();
		ID3D11Buffer* buffer = shadowCB->CB();
		context->CSSetShaderResources(0, 3, srvs);
		context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
		context->CSSetSamplers(0, 1, &sampler);
		context->CSSetConstantBuffers(0, 1, &buffer);
		context->CSSetShader(shadowShader.get(), nullptr, 0);
		globals::profiler->BeginPass("DovakarnFarShade::Shadow");

		const auto groups = [](uint32_t a_points, uint32_t a_every) { return (a_points + a_every * 8 - 1) / (a_every * 8); };
		// A scattered order, so a round never sweeps over the picture as a line
		const auto place = [](uint32_t a_i, uint32_t a_side) {
			const uint32_t n = a_side * a_side, k = (a_i % n) * (a_side == 8 ? 37 : 7) % n;
			return std::pair{ k % a_side, k / a_side };
		};
		const uint32_t perBand = (h.height + kEvery * 8 * bands - 1) / (kEvery * 8 * bands) * kEvery * 8;
		data.every = kEvery;
		data.blend = hurry > 0 ? 1.0f : 0.5f;
		for (uint32_t r = 0; r < (fresh ? round : runs); ++r) {
			const auto [x, y] = place(step / bands, kEvery);
			const uint32_t band = step % bands;
			data.first[0] = x;
			data.first[1] = band * perBand + y;
			step = (step + 1) % round;
			if (band * perBand < h.height) {
				shadowCB->Update(data);
				context->Dispatch(groups(h.width, kEvery), groups(std::min(perBand, h.height - band * perBand), kEvery), 1);
			}
		}
		if (hurry > 0)
			hurry -= 4;
		fresh = false;

		// Round the camera, where ours gives way to real shadows: every point once in 16 frames, as the camera moves
		{
			constexpr uint32_t kNear = 4;
			const float half = data.realShadowEnd * 0.8f + 1024;
			const auto from = [&](float a_at, float a_origin) { return static_cast<int>(std::floor((a_at - half - a_origin) / h.unitsPerPoint / kNear)) * static_cast<int>(kNear); };
			const int x0 = std::max(from(camera.x, h.originX), 0), y0 = std::max(from(camera.y, h.originY), 0);
			const auto side = static_cast<uint32_t>(2 * half / h.unitsPerPoint) + kNear;
			if (x0 < static_cast<int>(h.width) && y0 < static_cast<int>(h.height)) {
				const auto [x, y] = place(nearStep++, kNear);
				data.every = kNear;
				data.first[0] = x0 + x;
				data.first[1] = y0 + y;
				shadowCB->Update(data);
				context->Dispatch(groups(side, kNear), groups(side, kNear), 1);
			}
		}
		globals::profiler->EndPass();

		ID3D11ShaderResourceView* noViews[3]{};
		ID3D11UnorderedAccessView* noUav = nullptr;
		ID3D11Buffer* noBuffer = nullptr;
		context->CSSetShaderResources(0, 3, noViews);
		context->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
		context->CSSetConstantBuffers(0, 1, &noBuffer);
		context->CSSetShader(nullptr, nullptr, 0);
	}

	void BindShadow()
	{
		if (!shadowActive)
			return;
		ID3D11ShaderResourceView* srv = shade->srv.get();
		globals::d3d::context->PSSetShaderResources(60, 1, &srv);
		globals::d3d::context->CSSetShaderResources(60, 1, &srv);
	}

	void BindSky()
	{
		auto* context = globals::d3d::context;
		if (!skyCB)
			skyCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<SkyCB>(), "DovakarnFarShade::SkyCB");
		SkyCB data{};
		ID3D11ShaderResourceView* srvs[3]{};
		if (skyActive) {  // (the composite also runs for the lamps alone: a strength of 0 leaves the sky's light as it is)
			const float asSet = globals::features::skylighting.settings.MinDiffuseVisibility;
			float strength = switches.sky, darkest = asSet;
			AtNight(strength, darkest, globals::features::look.LeastSkyLight(asSet), DovakarnFarLamps::Night());
			SetSky(data, world->head, strength, switches.woods, switches.open, darkest);
			srvs[0] = world->heightsSRV.get();
			srvs[1] = world->treesSRV.get();
			srvs[2] = world->skySRV.get();
		}
		skyCB->Update(data);
		ID3D11SamplerState* sampler = Linear();
		ID3D11Buffer* buffer = skyCB->CB();
		context->CSSetShaderResources(20, 3, srvs);
		context->CSSetSamplers(1, 1, &sampler);
		context->CSSetConstantBuffers(7, 1, &buffer);
	}

	void UnbindSky()
	{
		auto* context = globals::d3d::context;
		ID3D11ShaderResourceView* srvs[3]{};
		ID3D11Buffer* buffer = nullptr;
		context->CSSetShaderResources(20, 3, srvs);
		context->CSSetConstantBuffers(7, 1, &buffer);
	}

	void ClearShaderCache()
	{
		shadowShader = nullptr;
		shadowShaderTried = false;
	}
}
