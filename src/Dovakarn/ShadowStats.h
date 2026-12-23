#pragma once

// Dovakarn (GPL-3.0, 2026-12-19): sun shadow cascade measurements and the caster classifier the far
// cascade cache uses. All entry points are called on the render thread only.

namespace RE
{
	class BSRenderPass;
	class BSShadowDirectionalLight;
}

namespace DovakarnShadows
{
	// Which sun cascade is being drawn right now (-1 outside the sun cascades). Set by the cascade render hook.
	inline int currentCascade = -1;

	enum class CasterKind : uint8_t
	{
		Static,    // a STAT reference: never moves by itself
		Tree,      // a TREE reference: moves only with wind sway
		NoRef,     // no reference above it: land, object and tree LOD, some effects
		Actor,     // an actor and everything attached to it
		OtherRef,  // any other reference: doors, activators, furniture, flora, havok clutter, lights, ...
		Skinned,   // any skinned shape (checked first)
		Count
	};

	CasterKind Classify(const RE::BSRenderPass* a_pass);

	// The index of a cascade's ShadowmapDescriptor in the light's array (the cascade render's first argument after the
	// light); a_fallback when it is not one of them.
	uint32_t CascadeIndexOf(RE::BSShadowDirectionalLight* a_light, const void* a_descriptor, uint32_t a_fallback);

	// Re-reads the switches when the file changed. Once a frame, before any shadow work.
	void PollSettings();

	// Cascade render hook (ShadowmapCascadeRasterizerFix): around each cascade's render call. False: this cascade's shadow map
	// is kept from the last frame, so the render call must not run (count its map instead: a_count of the render call + 1).
	bool BeginCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);
	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);

	// Render pass hooks: a_site is which call site the pass came through (1-3 LightLimitFix, 4 geometry groups).
	void CountPass(const RE::BSRenderPass* a_pass, uint32_t a_technique, int a_site);

	// What the sun pre-pass's time went on, one log line for the frames since the last ([Perf] ShadowStats=1)
	void LogPrePass(uint64_t a_frames);

	// The geometry-group call site (BSBatchRenderer geometry group render, AE 107630 +0xFD) that no other hook sees.
	void InstallGroupSiteHook();
}
