#pragma once

#include <cstdint>

#include "Dovakarn/ShadowGather.h"

// Dovakarn (GPL-3.0, 2026-12-23): the sun's lists, looked through before the engine walks them for a cascade. See SunGather.cpp.
// Render thread only.

namespace DovakarnShadows::SunGather
{
	// For as long as it lives, the lists of what the sun sees hold only what the engine still has to walk for this cascade.
	class Lists
	{
	public:
		// a_cullers: the light's array of cullers, whose lists the engine is about to walk.
		// a_kept: what the kept far map was made of, when this frame shows it: what is in there is left out. a_smallest: shapes of
		// a smaller radius are left out of the far cascade anyway.
		Lists(RE::BSShadowLight::ShadowmapDescriptor& a_descriptor, void* a_cullers, bool a_far, Gather::KeptTable* a_kept = nullptr, float a_smallest = 0);
		~Lists();
		Lists(const Lists&) = delete;
		Lists& operator=(const Lists&) = delete;

	private:
		void* cullers;
		uint32_t changed = 0;  // a bit for each culler whose list is ours for now
	};

	void Install();
	void FrameStart();  // of the cull and gather step
	void LogStats();
	void ResetStats();
}
