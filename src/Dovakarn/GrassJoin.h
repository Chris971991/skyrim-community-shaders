#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): all grass of one type in one draw.
// Added by the Dovakarn team, 2026-12-23. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Skyrim keeps one shape for each grass type and 12 x 12 cells, but draws it piece by piece: a quarter of a cell at a time, each
// piece with a small buffer of its own, once for the depth and once for the picture. In open country that is 1,800 draws a frame,
// with long grass 5,000 and more, for 25 types. Here the pieces' tufts are copied once, bit for bit, into one store on the graphics
// card, and all of a shape's pieces in view are drawn with one call; what the shader is told, and the shader's own code, stay the
// same (package/Shaders/RunGrass.hlsl with GRASS_JOIN: GrassJoin/GrassJoin.hlsli), so the picture does too.
//
// That spares the processor. The graphics card spends its time on the tufts themselves, two million of them with long grass, most of
// them far away and a few dots high. So
// - 32 tufts are drawn as one instance, with a mesh that is the tuft's 32 times over (Bundles): a card takes instances one by one,
//   and one of a dozen corners costs it nearly as much as one of hundreds. The same picture, dot for dot;
// - far away only a share of the tufts is drawn, each wider (Thin...): as many on a patch of the screen as there are at ThinFrom.
//   Which ones is settled when they are stored, evenly over the land, and none comes or goes at once: it grows out of the ground
//   over some hundreds of units of walking;
// - near ones are drawn first, so that what stands behind them is thrown away early;
// - a piece that has wholly faded out with distance is not drawn at all.
//
// The idea of one store for all tufts, looked up by the vertex shader, is that of Community Shaders' own Grass Optimizations
// (version 1.9 and later, by the Community Shaders team), and reading it showed where Skyrim keeps what. None of its code is in here:
// it replaces the game's shapes and sorts tufts on the card; this leaves the game's shapes, passes and loading as they are.
//
// Whatever cannot be joined is drawn by the game as always: a piece not copied yet (a few hundred are copied a frame), a type
// whose tufts look unlike all others, all of it while the shaders are not compiled or Community Shaders' effects are off.
//
// It needs RunGrassJoin.hlsl (this fork's package\Shaders\RunGrass.hlsl under a name of its own) and GrassJoin\GrassJoin.hlsli in
// Data\Shaders, and is off unless one of these files says otherwise, section [GrassJoin]; the player's own wins:
//   Data\SKSE\Plugins\CommunityShaders_DovakarnServer.ini  the server's, the same for everyone
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini        the player's own
//   Enabled=0      ; 1: on. 0 or missing at the start: nothing is hooked, compiled or made
//   MostMB=512     ; the most the store may take on the card (32 to 1024). What does not fit is drawn by the game. The game's own
//                  ; buffers of the copied pieces are let go, so it takes no more of the card than before
//   CopiesAFrame=192 ; pieces copied into the store a frame (8 to 4096)
//   DropFaded=1    ; 0: pieces that have wholly faded out are drawn too, as the game does
//   Bundles=1      ; 0: every tuft an instance of its own, as the game does
//   ThinFrom=6000  ; from so many units on tufts are left out (70 to a metre; 0: never, then the picture is the game's own)
//   ThinLeast=25   ; so many of 100 are always drawn, however far (1 to 100). With 25 that is reached at twice ThinFrom
//   ThinWider=75   ; how much wider the others get: 0 not at all, 100 up to twice as wide with ThinLeast=25 (0 to 300)
//   Log=0          ; debug, 1: one line every 10 seconds (also with Log=1 in [Look] or [Wind])
// Both files are read again when one changes (DovakarnShadows::Poll), so all of it can be switched while the game runs.

#include <cstdint>

namespace RE
{
	class BSShader;
}

namespace DovakarnGrassJoin
{
	// Raise when RunGrass.hlsl's vertex shader or GrassJoin.hlsli changes: it is in the name of the compiled shaders' files
	inline constexpr int kShaderRevision = 1;

	// Beside the game's own descriptor bits of a grass vertex shader: the one that draws joined grass
	inline constexpr uint32_t kJoined = 1u << 30;

	/** @brief Before any shader is compiled: reads the switches and hooks the game if it is on. */
	void Load();

	/** @brief Once a frame from the render thread, before anything is drawn. */
	void Tick();

	/** @brief True while it is on and this shader has a joined twin that has to be compiled. */
	bool HasTwin(const RE::BSShader& a_shader);
}
