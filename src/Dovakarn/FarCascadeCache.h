#pragma once

// Dovakarn (GPL-3.0, 2026-12-19): cached far sun cascade. See FarCascadeCache.cpp for how it works.

namespace RE
{
	class BSRenderPass;
	class BSShadowDirectionalLight;
}

namespace DovakarnShadows::FarCascadeCache
{
	enum class PassAction : uint8_t
	{
		Draw,              // draw it as usual
		Skip,              // a still caster already in the cache: its depth is in the shadow map already
		DrawIntoCacheToo,  // refresh frame, still caster: draw it into the cache as well (BindCacheTarget, draw, BindShadowTarget, draw)
	};

	// a_prePassHooked: the shadow-casting pre-pass hook went in (without it the pre-pass would draw the far cascade
	// with a different camera than the main render, so the cache stays off).
	void Install(bool a_prePassHooked);
	// Decides this frame's mode and sets the far cascade camera; called before the cascade's first render of the frame
	// (the shadow-casting pre-pass when it runs, else the main render). a_newFrame: called from the pre-pass, which
	// runs once a frame, so the decision is always made again.
	void Prepare(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, bool a_newFrame);
	void BeginCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);
	// The shadow map render (AE 107604) has bound and cleared the slice and is about to draw: the cache is copied in here,
	// before any pass of any of the pass draw's callers.
	void OnAccumulateStart();
	// The [Perf] file was re-read: rebuild the cache on the next frame.
	void SettingsChanged();
	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);
	PassAction ActionFor(const RE::BSRenderPass* a_pass);
	void BindCacheTarget();
	void BindShadowTarget();
	void LogStats();
}
