#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0 with the Modding and Linking exceptions): the light round the sun.
// Written by the Dovakarn team, 2026-12-23; our own maths and shaders. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
//   SunRays   beams from the sun past whatever stands before it: trees, mountains, broken clouds. Strongest with the sun low, gentle at
//             noon, faint and cool from a bright moon; none in rain, snow, storm or fog, none where the sky is wholly open or wholly
//             closed: they are only what differs from the light all round, so they lay no haze over the picture
//   SunFlare  the glare of a sun that is really seen, with a hot heart and a steep fall, warm while the sun is low, hidden bit by bit by
//             whatever stands before it, and four faint reflections in the lens. It takes the place of Skyrim's own two: the flat blob of its
//             glare picture goes down to a quarter, its lens flare is off meanwhile
//
// Out of the finished light and the depth of the whole picture, in a few passes of a sixteenth of its size, just before the game's own tone
// (ISHDR.hlsl puts it on with one look, Sunlight/Sunlight.hlsli). What the clouds hide comes from Community Shaders' own cloud shadows.
//
// [Look] in CommunityShaders_DovakarnServer.ini, or for a trial in the player's own CommunityShaders_Dovakarn.ini, which wins:
//   SunRays=0     ; 0 to 2, 1 as built. 0 or missing: off, nothing runs, the picture is the same to the bit
//   SunFlare=0    ; 0 to 2, likewise
// Read again while the game runs, like the rest of the file. Runs where the look runs (Features/Look.h), needs it on, and is off
// indoors, on the map, in the main menu and under water.

#include "SunlightMath.h"

namespace DovakarnSunlight
{
	// Raise when Sunlight.hlsli or the block in ISHDR.hlsl changes: it is in the name of the cached shaders that hold it
	inline constexpr int kShaderRevision = 1;

	/** @brief Once a frame from the render thread, before anything is drawn: takes up the switches. */
	void Tick();

	/** @brief After the look read the sky's colours: reads the sun's and turns Skyrim's own glare down. */
	void OnSkyUpdateColors(RE::Sky* a_sky);

	/** @brief True for the game's last pass (tone) while the look's version of it is what is compiled. */
	bool InShader(const RE::BSShader& a_shader);

	/** @brief Just before and just after the game's last pass. */
	void Draw();
	void Done();

	void ClearShaderCache();
}
