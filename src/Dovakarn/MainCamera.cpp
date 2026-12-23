#include "Dovakarn/MainCamera.h"

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0 with the Modding and Linking exceptions): see Dovakarn/MainCamera.h.

#include "Globals.h"

namespace DovakarnCamera
{
	namespace
	{
		Camera camera;
	}

	void Take()
	{
		const auto& list = globals::game::graphicsState->GetRuntimeData().cameraDataCacheA;
		const auto* entry = Find(reinterpret_cast<const Entry*>(list.data()), list.size(), RE::Main::WorldRootCamera());
		if (entry && Read(*entry, camera))
			return;
		camera.known = false;
		if (static bool said = false; !said) {
			said = true;
			logger::warn("[Dovakarn] The main camera is not in the engine's list ({} cameras): DLSS and FSR do without its place", list.size());
		}
	}

	const Camera& Now()
	{
		return camera;
	}
}
