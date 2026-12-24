#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): towns that glow from afar at night.
// Added by the Dovakarn team, 2026-12-24. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// The game burns a lamp only while its cell is loaded and it is near (fLightLODStartFade), and never one of a walled town seen from outside: the town is
// a world of its own. So a city was a black shape at night until one stood in it. Here every lamp that stands somewhere out of doors burns:
//   FarLamps       our copy of the deferred composite (Shaders/FarShade) adds the light of the lamps the game does not burn now, with the same sum as
//                  Light Limit Fix makes for those near by. A lamp the game fades out comes in by exactly the share that is gone, so nothing jumps and
//                  no lamp burns twice. And the sky's light is taken away from far walls no more than from near ones at night (FarShade.h, FarSky)
//   FarLampPoints  a small warm point at every open flame and lantern that is too far away to be drawn, drawn over the world in one go
//
// Where the lamps are comes from Data\textures\dovakarn\farshade\<World>.lamps, baked out of the load order by tools/farshade/lamps.py: which ones,
// how far and how strongly they shine, by which region's hours the windows are lit. The same file for everybody and for every graphics preset, and every
// player's game has the same hour and weather, so all of them see the same lights.
//
// [Look] in CommunityShaders_DovakarnServer.ini, or for a trial in the player's own CommunityShaders_Dovakarn.ini, which wins; read while the game runs:
//   FarLamps=0        ; 0: off, as it was, to the bit. 1: on
//   FarLampPoints=0   ; 0 to 2, how bright. 0: none are drawn
// Without a file for the world nothing here runs. A lamp somebody put out while its cell was loaded (the graphics row "Road lanterns", a quest) stays out
// from afar as well; of the road lanterns, one that is seen to be off puts all of them out.

namespace DovakarnFarLamps
{
	// Once a frame, between two frames: the switches, the world we are in, its lamps
	void Tick();

	// There are lamps to add this frame: our composite has to run
	bool Active();
	// How much of the far world's darkness is taken back now: 0 by day and with FarLamps off, 1 at night
	float Night();

	// Before and after the far composite's dispatch, whether there are lamps or not
	void Bind();
	void Unbind();

	// The points: after the game drew its effects
	void Install();

	void ClearShaderCache();
}
