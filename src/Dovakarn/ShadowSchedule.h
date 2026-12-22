#pragma once

// Dovakarn (GPL-3.0, 2026-12-22): not every shadow map has to be drawn every frame. See ShadowSchedule.cpp.
// Render thread only, except the register hook's reads of the kept-lights list (written before the jobs that read it).

namespace RE
{
	class BSRenderPass;
	class BSShadowLight;
}

namespace DovakarnShadows::Schedule
{
	// Hooks the frame's shadow steps (AE only). Called once, with the other shadow hooks.
	void Install();

	// Counts frames (AE 107132, once a frame). 0 while the hooks are not in.
	inline uint32_t frame = 0;

	// True while a local shadow light draws and its passes are looked at (moving or not).
	inline bool notingPasses = false;
	void NotePass(const RE::BSRenderPass* a_pass);

	// Whether skylighting's height map is drawn this frame ([Perf] SkylightingEvery). a_reset: its probes were just
	// cleared (a new place): drawn every frame for the first few seconds again.
	bool DrawSkylightingThisFrame(bool a_reset);

	void LogStats();
	void ResetStats();
}
