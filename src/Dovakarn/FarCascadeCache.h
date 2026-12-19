#pragma once

// Dovakarn (GPL-3.0, 2026-12-19): cached far sun cascade. See FarCascadeCache.cpp for how it works.

namespace RE
{
	class BSRenderPass;
	class BSShadowDirectionalLight;
}

namespace DovakarnShadows::FarCascadeCache
{
	// The pass draw (AE 107644) or whatever a hooked call site calls next.
	using DrawFn = void (*)(RE::BSRenderPass*, uint32_t, bool, uint32_t);

	// a_prePassHooked: the shadow-casting pre-pass and shadow map render hooks went in (without them the cache stays off).
	void Install(bool a_prePassHooked);
	// Decides this frame's mode and sets the far cascade camera; called before the cascade's first render of the frame
	// (the shadow-casting pre-pass when it runs, else the main render). a_newFrame: called from the pre-pass, which
	// runs once a frame, so the decision is always made again.
	void Prepare(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, bool a_newFrame);
	void BeginCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);
	// The shadow map render (AE 107604) has bound and cleared the slice and is about to run the accumulator: the cache is
	// copied in here (reuse frames), before any pass of any of the pass draw's callers.
	void OnAccumulateStart(void* a_accumulator);
	// The [Perf] file was re-read: rebuild the cache on the next frame.
	void SettingsChanged();
	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);
	// Called for every sun cascade pass at a hooked call site. True: the cache has taken the pass (a still caster already
	// in the cache image, skipped; or, on a refresh frame, a moving caster held back and drawn later with a_draw), so the
	// caller must not draw it. False: draw it as usual.
	bool TakePass(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags, DrawFn a_draw);
	void LogStats();
}
