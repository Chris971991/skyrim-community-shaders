#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions), 2026-12-23: tells AMD's FSR which dots show
// something that flies: embers, sparks, flames, magic.
//
// The game blends those over the world and writes no motion for them, so FSR takes the world's motion there, finds nothing like them in
// the pictures before and leaves out about half of their light. AMD asks for a mask of them (the reactive mask, the cover of what is
// blended, never more than 0.9). Skyrim has one for rain and snow only; what its effects leave in the other mask is a by-product of its screen
// reflections: the blue of their light, and with the reflections off nothing at all.
//
// So the picture is kept right before the game blends its effects (BSShaderAccumulator, id 106585) and compared right after: what light
// was added is what flies (features/Look/Shaders/Look/FliesCS.hlsl). Wide soft mist and smoke count little, for the leaves behind them need the
// pictures before. Only while FSR draws: DLSS was tried with the same masks and its picture did not change by a single dot.
//
// No textures of its own while only the world has effects: the picture is kept where FSR puts its answer later in the frame, and the mask where
// Community Shaders' transparency mask goes. [Upscale] Flies=1 (0 to 1, how much; 0: as Community Shaders does it), FliesRain=1 (how many times
// its own cover rain and snow count). Offline: local-tools/perf/upscale/dlss-probe/fsr-leaves.cpp.

struct ID3D11ShaderResourceView;

namespace DovakarnFlies
{
	void Install();
	// The shaders are made when FSR is, behind a loading screen or a menu, not at the first ember
	void Compile();
	void ClearShaderCache();
	// Both masks for FSR in one step, in place of Community Shaders' own. False: there is nothing to tell, so do that one
	bool Tell(uint32_t a_width, uint32_t a_height, ID3D11ShaderResourceView* a_gameMask);
	// The upscaler was put away
	void Release();
}
