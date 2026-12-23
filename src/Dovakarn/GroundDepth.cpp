// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): relief in the ground near the player. See GroundDepth.h.

#include "GroundDepth.h"

#include "DovakarnShadows.h"
#include "Features/ExtendedMaterials.h"
#include "Features/TerrainHelper.h"
#include "Globals.h"
#include "GroundDepthRules.h"
#include "RE/B/BSResourceNiBinaryStream.h"
#include "ShaderCache.h"
#include "State.h"

namespace DovakarnGroundDepth
{
	namespace
	{
		constexpr const wchar_t* kFiles[] = { L"Data/Shaders/LightingGround.hlsl", L"Data/Shaders/Ground/Ground.hlsli" };
		constexpr uint32_t kFirstSlot = 92;  // Terrain Helper's places in Lighting.hlsl, t92 to t97
		constexpr uint32_t kLeast = 16;      // dots: smaller ones are the neutral pictures that stand in for missing files

		struct Height
		{
			RE::BSFixedString picture;       // kept, so that its text stays where it is: that is what it is found by
			RE::NiSourceTexturePtr texture;  // none: there is no such file, or it stays flat
			std::string name;
		};

		bool on = false;
		bool logs = false;
		bool drawn = false;  // any land with heights so far
		Switches switches;
		uint32_t seenRereads = 0;

		std::shared_mutex lock;
		std::unordered_map<const char*, Height> heights;  // by the picture's name

		Switches Read()
		{
			const auto text = [](const char* a_key) {
				for (const char* path : { DovakarnShadows::kIniPath, DovakarnShadows::kServerIniPath }) {
					char value[512]{};
					if (GetPrivateProfileStringA("Ground", a_key, "", value, sizeof(value), path))
						return std::string(value);
				}
				return std::string();
			};
			const auto number = [&](const char* a_key, int a_default, int a_min, int a_max) {
				const std::string value = text(a_key);
				char* end = nullptr;
				const long n = std::strtol(value.c_str(), &end, 10);
				return end != value.c_str() && n >= a_min && n <= a_max ? static_cast<int>(n) : a_default;
			};
			const Switches defaults;
			Switches read;
			read.enabled = number("Enabled", 0, 0, 1) != 0;
			read.depth = number("Depth", defaults.depth, 0, 200);
			read.reach = number("Far", defaults.reach, 512, 7936);
			read.steps = number("Steps", defaults.steps, 4, 32);
			read.flat = text("Flat");
			logs = number("Log", 0, 0, 1) != 0;
			return read;
		}

		/** @brief A picture, not the small neutral one that stands in for a file that would not load. The card is asked: BSGraphics::Texture's own width and height stay 0. */
		bool IsPicture(const RE::NiSourceTexture& a_texture)
		{
			if (!a_texture.rendererTexture || !a_texture.rendererTexture->resourceView)
				return false;
			winrt::com_ptr<ID3D11Resource> resource;
			a_texture.rendererTexture->resourceView->GetResource(resource.put());
			D3D11_TEXTURE2D_DESC desc{};
			if (const auto picture = resource.try_as<ID3D11Texture2D>())
				picture->GetDesc(&desc);
			return desc.Width >= kLeast && desc.Height >= kLeast;
		}

		RE::NiSourceTexturePtr Find(const std::string& a_name)
		{
			if (a_name.empty() || !RE::BSResourceNiBinaryStream(a_name).good())  // loose, or out of an archive
				return nullptr;
			RE::NiPointer<RE::NiTexture> texture;
			RE::BSShaderManager::GetTexture(("Data\\" + a_name).c_str(), true, texture, false);
			if (!texture || texture->GetRTTI() != globals::rtti::NiSourceTextureRTTI.get())
				return nullptr;
			auto* found = static_cast<RE::NiSourceTexture*>(texture.get());
			return IsPicture(*found) ? RE::NiSourceTexturePtr(found) : nullptr;
		}

		/** @brief The height picture that belongs to a picture of the ground, looked for the first time it is seen. */
		RE::NiSourceTexture* HeightOf(const RE::NiSourceTexture* a_picture)
		{
			if (!a_picture || a_picture->name.empty())
				return nullptr;
			const char* key = a_picture->name.c_str();
			{
				const std::shared_lock guard(lock);
				if (const auto found = heights.find(key); found != heights.end())
					return found->second.texture.get();
			}
			Height height{ a_picture->name, nullptr, HeightName(key) };
			bool flat;
			{
				const std::shared_lock guard(lock);
				flat = StaysFlat(height.name, switches.flat);
			}
			if (!flat)
				height.texture = Find(height.name);
			if (logs)
				logger::info("[Dovakarn ground] {}: {}", key, flat ? "stays flat" : height.texture ? height.name : "no heights");
			const std::unique_lock guard(lock);
			return heights.try_emplace(key, std::move(height)).first->second.texture.get();
		}

		const RE::BSLightingShaderMaterialLandscape* AsLand(const RE::BSShaderMaterial* a_material)
		{
			static const auto kLand = REL::Relocation<std::uintptr_t>(RE::VTABLE_BSLightingShaderMaterialLandscape[0]).address();
			// The very class: Community Shaders' own PBR land is built otherwise and brings heights of its own
			return a_material && *reinterpret_cast<const std::uintptr_t*>(a_material) == kLand ? static_cast<const RE::BSLightingShaderMaterialLandscape*>(a_material) : nullptr;
		}

		RE::NiSourceTexture* Picture(const RE::BSLightingShaderMaterialLandscape& a_land, uint32_t a_layer)
		{
			return a_layer ? a_land.landscapeDiffuseTexture[a_layer - 1].get() : a_land.diffuseTexture.get();
		}

		// A piece of land is made (a loading thread): its height pictures are loaded there, not while a frame is drawn
		struct Land_SetupMaterial
		{
			static bool thunk(RE::TESObjectLAND* a_land)
			{
				const bool result = func(a_land);
				if (!result || !a_land || !a_land->loadedData || switches.depth <= 0)
					return result;
				for (auto* mesh : a_land->loadedData->mesh) {
					if (!mesh || mesh->GetChildren().empty())
						continue;
					auto* geometry = mesh->GetChildren()[0] ? mesh->GetChildren()[0]->AsGeometry() : nullptr;
					const auto* property = geometry ? geometry->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
					const auto* land = property ? AsLand(static_cast<const RE::BSShaderProperty*>(property)->material) : nullptr;
					for (uint32_t layer = 0; land && layer < 6; ++layer)
						HeightOf(Picture(*land, layer));
				}
				return result;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// A piece of land is about to be drawn: its height pictures and what the shader has to know of them
		struct Shader_SetupMaterial
		{
			static void thunk(RE::BSLightingShader* a_shader, const RE::BSLightingShaderMaterialBase* a_material)
			{
				func(a_shader, a_material);
				const auto* land = AsLand(a_material);
				if (!land)
					return;
				ID3D11ShaderResourceView* views[6]{};
				uint32_t layers = 0;
				if (switches.depth > 0) {
					for (uint32_t layer = 0; layer < 6; ++layer) {
						const auto* height = HeightOf(Picture(*land, layer));
						const auto* texture = height ? height->rendererTexture : nullptr;
						if (texture && texture->resourceView) {
							views[layer] = texture->resourceView;
							layers |= 1u << layer;
						}
					}
				}
				if (layers) {
					globals::d3d::context->PSSetShaderResources(kFirstSlot, 6, views);
					if (!drawn) {
						drawn = true;
						logger::info("[Dovakarn ground] the first land with relief is drawn");  // a check of the game run looks for it
					}
				}
				auto& flags = globals::state->permutationData.ExtraFeatureDescriptor;
				flags = (flags & ~kMine) | Pack(switches, layers);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		void Say()
		{
			logger::info("[Dovakarn ground] Depth={} Far={} Steps={} Flat={}", switches.depth, switches.reach, switches.steps, switches.flat);
		}
	}

	void Load()
	{
		switches = Read();
		if (!switches.enabled)
			return;
		for (const auto* file : kFiles) {
			std::error_code ec;
			if (!std::filesystem::exists(file, ec)) {
				logger::warn("[Dovakarn ground] off: {} is not there", std::filesystem::path(file).string());
				return;
			}
		}
		if (globals::features::terrainHelper.loaded) {
			logger::info("[Dovakarn ground] off: Terrain Helper does the ground's heights");
			return;
		}
		if (!globals::features::extendedMaterials.loaded) {
			logger::warn("[Dovakarn ground] off: Extended Materials is not loaded");
			return;
		}
		stl::detour_thunk<Land_SetupMaterial>(REL::RelocationID(18368, 18791));
		stl::write_vfunc<0x4, Shader_SetupMaterial>(RE::VTABLE_BSLightingShader[0]);
		on = true;
		Say();
	}

	void Tick()
	{
		if (!on || seenRereads == DovakarnShadows::rereads)
			return;
		seenRereads = DovakarnShadows::rereads;
		const Switches read = Read();
		if (read == switches)
			return;
		const std::unique_lock guard(lock);
		if (read.flat != switches.flat)
			heights.clear();
		switches = read;
		Say();
	}

	bool ChangesShader(uint32_t a_descriptor)
	{
		using Techniques = SIE::ShaderCache::LightingShaderTechniques;
		const uint32_t technique = (a_descriptor >> 24) & 0x3F;
		return on && (technique == static_cast<uint32_t>(Techniques::MTLand) || technique == static_cast<uint32_t>(Techniques::MTLandLODBlend)) &&
		       !(a_descriptor & static_cast<uint32_t>(SIE::ShaderCache::LightingShaderFlags::TruePbr));
	}
}
