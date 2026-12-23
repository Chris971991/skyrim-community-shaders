#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): relief in the ground near the player.
// Added by the Dovakarn team, 2026-12-23. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Skyrim's ground is a flat picture on a coarse net: a stone in it is paint. Community Shaders can shift the picture by a height
// (terrain parallax), but takes the height from the picture's own alpha, which our pictures do not have, or with Terrain Helper from a
// slot that a plugin of its own fills. Here the height picture is found by name, as Skyrim's own artists name them: beside
// <name>.dds lies <name>_p.dds. No record, no plugin, and the picture itself is not touched: Skyrim without Community Shaders, the
// distant views and the grass cache see what they always saw. A picture without heights stays as flat as today.
//
// The walk through the relief is package\Shaders\Ground\Ground.hlsli, in Lighting.hlsl with GROUND set, which is served as
// LightingGround.hlsl: only the land's own pixel shaders are compiled from it (some 16), the official file keeps its age.
//
// Whether a player sees it is the launcher's "Surface depth" row, as for stones and walls: off, on, on with small shadows of its own
// ([Extended Materials] EnableParallax and EnableShadows). It needs both shader files in Data\Shaders and one of these files saying
// so, section [Ground]; the player's own wins:
//   Data\SKSE\Plugins\CommunityShaders_DovakarnServer.ini  the server's, the same for everyone
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini        the player's own
//   Enabled=0      ; 1: on. 0 or missing at the start: nothing is hooked, compiled or loaded
//   Depth=80       ; hundredths: how deep (0 to 200; 0: flat). At 100 nothing stands more than 8.5 units, 12 centimetres, over or under the ground
//   Far=3072       ; so far from the eye it is flat again, half of it on the way (512 to 7936 units, 70 to a metre)
//   Steps=8        ; the most steps of the walk (4 to 32, in fours), before the last one is split twice
//   Flat=          ; pictures that stay flat, a comma between two: file names or ends of paths without .dds
//   Log=0          ; debug, 1: a line for every height picture as it is found
// All but Enabled are read again when a file changes (DovakarnShadows::Poll). It stands down where Terrain Helper is loaded.

#include <cstdint>

namespace DovakarnGroundDepth
{
	// Raise when Lighting.hlsl's land or Ground.hlsli changes: it is in the name of the compiled shaders' files
	inline constexpr int kShaderRevision = 1;

	/** @brief Before any shader is compiled: reads the switches and hooks the game if it is on. */
	void Load();

	/** @brief Once a frame from the render thread, before anything is drawn. */
	void Tick();

	/** @brief Is this pixel shader of Lighting.hlsl one with our ground in it? */
	bool ChangesShader(uint32_t a_descriptor);
}
