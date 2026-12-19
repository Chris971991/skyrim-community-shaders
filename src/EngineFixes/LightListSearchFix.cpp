#include "LightListSearchFix.h"

#include "DovakarnPerf.h"
#include "Utils/PointerSearch.h"

namespace
{
	// Prologue through the lightListFence load, identical on SE, AE and VR (read on 1.6.1170 at 0x1414fcb20, id 107777).
	// When the fence is -1 the engine scans the whole list one entry at a time and, on a hit, returns with nothing
	// changed (1.6.1170 +0xE6..+0x10F); on a miss it appends the light and sets lightListChanged.
	constexpr std::uint8_t AddLightPrologue[] = {
		0x48, 0x89, 0x54, 0x24, 0x10, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x50, 0x48, 0xC7, 0x44, 0x24, 0x30, 0xFE, 0xFF, 0xFF, 0xFF, 0x48,
		0x89, 0x5C, 0x24, 0x60, 0x48, 0x89, 0x74, 0x24, 0x70, 0x48, 0x89, 0x7C, 0x24, 0x78, 0x48, 0x8B, 0xFA, 0x48, 0x8B, 0xD9, 0x44,
		0x8B, 0x51, 0x18
	};
	// Engine sentinel for "not rebuilding": AddLight then only appends lights it does not find.
	constexpr std::int32_t FenceUnset = -1;

	struct AddLight
	{
		static void thunk(RE::BSShaderPropertyLightData* a_this, RE::BSLight* a_light)
		{
			if (DovakarnPerf::settings.lightListSearchFix && a_this->lightListFence == FenceUnset) {
				const auto& lights = a_this->lights;
				if (Util::ContainsPointer(reinterpret_cast<const void* const*>(lights.data()), lights.size(), a_light))
					return;
			}
			func(a_this, a_light);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void LightListSearchFix::Install()
{
	const REL::RelocationID addLight(100990, 107777);
	if (std::memcmp(reinterpret_cast<const void*>(addLight.address()), AddLightPrologue, sizeof(AddLightPrologue)) != 0) {
		logger::warn("[Engine Fixes] {} not applied: unexpected code at BSShaderPropertyLightData::AddLight (another mod or an unverified runtime)", GetName());
		return;
	}
	stl::detour_thunk<AddLight>(addLight);
}
