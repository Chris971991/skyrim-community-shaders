#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): shade on the far world.
// Added by the Dovakarn team, 2026-12-23. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Real shadows and Skylighting end a few thousand units from the player, and Terrain Shadows' height map holds only the bare
// land, so no mountain, cliff or wood far off threw shade or had a dark foot. This reads one map a world, baked from the very
// meshes of the distant views (tools/farshade/bake.py): how high the world stands with its mountains, rocks and houses in it, how
// tall and how close its trees stand, and how much of the sky each place sees.
//   FarShadow  a compute shader walks from every point of the map to the sun, a few points a frame, and writes the texture Terrain
//              Shadows' own lookup (t60) reads: no lit shader is compiled again for it
//   FarSky     our own copy of the deferred composite takes the sky's light down past Skylighting's reach
//
// [Look] in CommunityShaders_DovakarnServer.ini, or for a trial in the player's own CommunityShaders_Dovakarn.ini, which wins:
//   FarShadow=0       ; 0 to 1, how dark. 0 or missing: off, as Community Shaders has it, to the bit
//   FarSky=0          ; 0 to 3, 1 = as Skylighting near the player, more = darker folds. 0 or missing: off
//   FarWoods=1        ; 0 to 3, how much of both the trees take away
//   FarOpen=0.7       ; 0 to 1, how much of the half that Skylighting takes from upright walls is given back with distance (6,000 to 22,000 units)
//   FarSoft=1         ; degrees, half the width of the sun as shadow edges see it (0.2 to 4)
//   FarMap=128        ; units a point of the map: 128 or 64 (<world>.64.far, else the other one)
//   FarShadowFrames=256 ; frames for one round over the whole map
// Read again while the game runs, like the rest of the file.
// Without a map for the world, or with Terrain Shadows (the launcher's "Mountain shadows") off, nothing here runs.

#include "Buffer.h"
#include "Features/TerrainShadows.h"

namespace DovakarnFarShade
{
	// Once a frame from the render thread, before anything is drawn: switches, the world we are in, its map
	void Tick();

	// Ours is what t60 holds this frame
	bool ShadowActive();
	// The far composite is what runs this frame
	bool SkyActive();

	// What the lookup needs for our texture (only while ShadowActive)
	TerrainShadows::PerFrame ShadowData();
	// Walks this frame's points; a_land is Terrain Shadows' own texture or null, a_landData its numbers
	void UpdateShadow(ID3D11ShaderResourceView* a_land, const TerrainShadows::PerFrame& a_landData);
	void BindShadow();

	// Before and after the far composite's dispatch
	void BindSky();
	void UnbindSky();

	void ClearShaderCache();
}
