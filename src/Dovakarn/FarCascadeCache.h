#pragma once

#include <cstdint>

// Dovakarn (GPL-3.0, 2026-12-19): cached far sun cascade. See FarCascadeCache.cpp for how it works.

namespace RE
{
	class BSGeometry;
	class BSRenderPass;
	class BSShadowDirectionalLight;
	class NiAVObject;
}

namespace DovakarnShadows::Gather
{
	class KeptTable;
}

namespace DovakarnShadows::FarCascadeCache
{
	// The pass draw (AE 107644) or whatever a hooked call site calls next.
	using DrawFn = void (*)(RE::BSRenderPass*, uint32_t, bool, uint32_t);

	// a_prePassHooked: the shadow-casting pre-pass and shadow map render hooks went in (without them the cache stays off).
	void Install(bool a_prePassHooked);
	enum class Decision : uint8_t
	{
		Off,      // the cache does nothing this frame
		Refresh,  // everything is drawn, the still casters are kept
		Reuse,    // the still casters come from the cache
		Keep      // nothing is gathered or drawn: last frame's shadow map stays ([Perf] FarCascadeEvery)
	};
	// Made when the far cascade is gathered, before its camera is frozen or anything is drawn, and binding for the rest of the
	// frame: what is left out of the gather must be in the cached image. a_frame: the frame count, for FarCascadeEvery.
	// a_view: the world camera. a_mayKeep: it stands where it stood at the last gather, so a kept map lacks nobody's casters
	// (kept only while nothing far moves too fast for it as well). a_width: the shadow map's, in texels.
	Decision Decide(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, uint32_t a_frame, const RE::NiAVObject* a_view, bool a_mayKeep, uint32_t a_width);
	// Around the far cascade's gather, for an image that is about to be made: its cull planes (culler +0xAC, six of four numbers, and their mask) with
	// [Perf] FarCascadeRoom; for ShadowVerify those the kept image was gathered with.
	void ImagePlanes(float* a_planes, uint32_t& a_mask);
	// This cascade is the far one and was kept this frame: neither its pre-pass nor its draw may run.
	bool KeptThisFrame(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade);
	// This frame reuses the cache, and the shape is in its image, exactly where it was. Only while the far cascade is
	// gathered with [Perf] FarCascadeSkipEarly on.
	bool CachedAndUnmoved(const RE::BSGeometry* a_geometry);
	// The far cascade's gather has come to this shape (only written down when the image is about to be made anew).
	void NoteGathered(const RE::BSGeometry* a_geometry);
	// What the kept image was made of, when this frame shows it and whole objects may be left out of the gather for it
	// ([Perf] FarCascadeSkipObjects); else null.
	Gather::KeptTable* Kept();
	// The shape was in the gather the kept image was made from. Any thread, between a gather and the next.
	bool GatheredForKept(const RE::BSGeometry* a_geometry);
	// Decides this frame's mode (or takes Decide's) and sets the far cascade camera; called before the cascade's first render of the frame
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
