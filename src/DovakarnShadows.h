#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): sun shadow switches.
// Modified by the Dovakarn team, 2026-12-19. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Kept apart from DovakarnPerf.h so the shadow work merges cleanly with the other performance changes.
// Two files, one section each ([Perf]):
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini        the player's own (the launcher writes it from their choices)
//   Data\SKSE\Plugins\CommunityShaders_DovakarnServer.ini  the server's, the same for everyone
// Kept shadow maps as one thing (2026-12-23): KeptShadows=1 in the SERVER's file turns the set below on for everyone,
// each switch at the value the server's file gives it, or without one at the set's own value (in brackets):
//   FarCascadeCache (1), FarCascadeSkipEarly (1), FarCascadeSkipObjects (1), FarCascadeTurnWait (1),
//   FarCascadeMinTexels (2), FarCascadeEvery (1), LocalShadowStillEvery (8), SkylightingEvery (4),
//   FarCascadeTrunks (1), FarCascadeFrom (1900), FarCascadeRoom (64)
// Not for a player whose own file says KeptShadows=0, or, with no KeptShadows there, PrefetchNextPass=0 (the launcher's
// "Faster rendering" is off). A switch named in the player's own file is always what that file says.
// Without KeptShadows=1 in the server's file, all is as below: a switch is off unless the player's own file names it.
//   ShadowStats=0          ; debug, 1: log what the frame goes on, named parts and shader types, the slowest frame of each block
//                          ; with its split (Dovakarn/ShadowGroups.h); 2: also what the sun's casters are, every 600 frames
//                          ; (a table lookup a caster, so the shadow rows read high with it)
//   FarCascadeCache=0      ; keep the far sun cascade's still casters in a cache, redraw only moving ones each frame
//   FarCascadeCacheSeconds=4 ; longest a cache is kept before a full redraw (also redrawn on any sun or big camera move)
//   FarCascadeMargin=0.15  ; the far cascade covers this much more ground each way, so the camera can move that far
//                          ; before a redraw (its shadows get that much coarser: 0.15 = 15% larger texels)
//   FarCascadeSunDegrees=0.25 ; how far the sun may turn before a redraw (the far cascade lags the near one by at most this)
//   FarCascadeEvery=1      ; with FarCascadeCache=1: gather and draw the far cascade only every Nth frame (1-4); between
//                          ; them its shadow map stays as it is, but never while something in it moves more than 8 units
//                          ; between two draws (Dovakarn/ShadowRules.h, MoverWatch)
//   FarCascadeSkipEarly=0  ; with FarCascadeCache=1: a still caster already in the cache costs a lookup, no passes at all
//   FarCascadeSkipObjects=0 ; with FarCascadeCache=1: a whole object (a house with all its parts) that is in the cache costs one look
//                          ; from outside; what is under it is looked through once after each redraw and about once a second
//                          ; (Dovakarn/SunGather.cpp)
//   FarCascadeTurnWait=0   ; with FarCascadeCache=1: while the view turns so fast that no frame can show a cache, none is made: the
//                          ; far cascade is drawn the engine's way for 2 to 16 frames, then tried again
//   FarCascadeMinTexels=0  ; leave casters smaller than this many shadow map texels across out of the far cascade (0 = off;
//                          ; never one of more than 8 units' radius, however coarse the map)
//   LocalShadowEvery=1     ; draw each shadow-casting light's map only every Nth frame (1-4), one light after the other
//   LocalShadowStillEvery=1 ; ... every Nth frame while the light and everything in its map stand still (1-30); works alone:
//                          ; LocalShadowEvery=1 with this at 8 changes nothing for a light with anything moving in it;
//                          ; at most a tenth of a second at any frame rate
//   LocalShadowMaxMove=8   ; ... but at once when the light moved more than this many units since its map was drawn
//   SkylightingEvery=1     ; draw skylighting's height map only every Nth frame (1-8), and at once when the eye has come 12 units further (its
//                          ; probes gather over many frames; every frame for 300 frames after a new place). Counts without the set too:
//                          ; from the server's file unless the player has "Faster rendering" off
//   FarCascadeCacheTrees=0 ; 1: leaves count as still casters while the wind is weak ([Wind] KeptShadowsUpTo): their far shadows then stand still
//                          ; between redraws, and in a light wind already that shows. 0: whatever sways is drawn every frame
//   FarCascadeTrunks=0     ; 1: what of a tree does not sway (trunk, bare branches) is kept, whatever its leaves do
//   FarCascadeFrom=0       ; kept only where this many casters stand still (for a map of 8192 texels each way; a quarter of it for one half as
//                          ; wide), dropped an eighth below; the copy costs the card more than fewer save. 0: everywhere
//   FarCascadeRoom=0       ; the kept map is gathered with this many units (0 to 512) of room round the view's own limits, so that what stands on
//                          ; the edge, which Skyrim drops in one frame and takes in the next, is always in it
//   ShadowVerify=0         ; test aid, N: every Nth frame the far cascade's still casters are drawn again through the kept
//                          ; camera and compared with the kept image, one log line each (stalls the frame; never on in a reading)
// Not of the set, and off without it too: SunGatherFirst, LeafShadows, SkylightingEven and PrePassSorted, in the player's own file, else in the server's unless the player has
// "Faster rendering" off (PrefetchNextPass=0):
//   SunGatherFirst=0       ; 1: what lies outside a sun cascade is taken out of its list before the engine walks it object by object;
//                          ; the same casters, the same picture (Dovakarn/SunGather.cpp)
//   LeafShadows=0          ; read the same way. 1: when a tree or plant is drawn into a shadow map, each dot takes one sample of the leaf's
//                          ; picture instead of up to sixteen (Dovakarn/LeafShadows.h)
//   SkylightingEven=0      ; read the same way. 1: the four quarters of skylighting's height map take the same direction of the sky one after
//                          ; the other, so a probe sees the whole sky evenly and settles in a half to a third of the looks (Dovakarn/ShadowRules.h)
//   PrePassSorted=0        ; read the same way. 1: what casts no shadow (ground, pieces of road) is drawn into the light shafts' map kind by kind
//                          ; instead of in the order it was found; the same map (Dovakarn/PassOrder.h)
// A missing file or key means the default shown. Both files are re-read when either changes (checked every 30 frames),
// so a switch can be flipped while the game runs for an A/B in one run.

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace DovakarnShadows
{
	struct Settings
	{
		bool shadowStats = false;
		bool shadowCasters = false;
		bool logSunCullInput = false;  // tracing aid only: walks the scene every 600 frames (a hitch); never on in a reading
		bool farCascadeCache = false;
		float farCascadeCacheSeconds = 4.0f;
		float farCascadeMargin = 0.15f;
		float farCascadeSunDegrees = 0.25f;
		bool farCascadeCacheTrees = false;
		bool farCascadeTrunks = false;
		int farCascadeFrom = 0;
		float farCascadeRoom = 0.0f;
		int farCascadeEvery = 1;
		bool farCascadeSkipEarly = false;
		bool farCascadeSkipObjects = false;
		bool farCascadeTurnWait = false;
		float farCascadeMinTexels = 0.0f;
		bool sunGatherFirst = false;
		bool leafShadows = false;
		bool prePassSorted = false;
		int localShadowEvery = 1;
		int localShadowStillEvery = 1;
		float localShadowMaxMove = 8.0f;
		int skylightingEvery = 1;
		bool skylightingEven = false;
		int shadowVerify = 0;
		bool keptShadows = false;  // the server's set is on for this player
	};

	inline Settings settings{};

	// How often the files were read again since the start: for a feature that keeps a section of its own in them (our wind)
	inline uint32_t rereads = 0;

	// Set by whatever makes trees sway so far that a shadow map kept for seconds shows it (our wind): while it is true trees
	// count as moving casters in the far cascade's cache, drawn every time. Any thread; a change redraws the cache.
	inline std::atomic<bool> treesMove{ false };

	inline constexpr auto kIniPath = ".\\Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini";
	inline constexpr auto kServerIniPath = ".\\Data\\SKSE\\Plugins\\CommunityShaders_DovakarnServer.ini";

	// One read of both files.
	struct Reader
	{
		bool kept = false;

		static bool Named(const char* a_path, const char* a_key, char (&a_value)[32])
		{
			GetPrivateProfileStringA("Perf", a_key, "", a_value, sizeof(a_value), a_path);
			return a_value[0] != 0;
		}
		static int Whole(const char* a_path, const char* a_key, int a_missing)
		{
			char v[32]{};
			return Named(a_path, a_key, v) ? std::atoi(v) : a_missing;
		}

		// For what changes nothing in the picture and stands by itself: the player's own file, else the server's, unless
		// "Faster rendering" is off for this player.
		static int Fast(const char* a_key, int a_missing)
		{
			return Whole(kIniPath, a_key, Whole(kIniPath, "PrefetchNextPass", 1) != 0 ? Whole(kServerIniPath, a_key, a_missing) : a_missing);
		}

		Reader()
		{
			const int wanted = Whole(kIniPath, "KeptShadows", Whole(kIniPath, "PrefetchNextPass", 1));
			kept = wanted != 0 && Whole(kServerIniPath, "KeptShadows", 0) != 0;
		}
		// The player's own file, else (kept shadows on) the server's, else the set's own value; without them a_off.
		float Number(const char* a_key, float a_off, float a_set, float a_min, float a_max) const
		{
			char v[32]{};
			float value = kept ? a_set : a_off;
			if (Named(kIniPath, a_key, v) || (kept && Named(kServerIniPath, a_key, v)))
				value = static_cast<float>(std::atof(v));
			return value >= a_min && value <= a_max ? value : a_off;  // nonsense: as if off
		}
		float Number(const char* a_key, float a_default, float a_min, float a_max) const { return Number(a_key, a_default, a_default, a_min, a_max); }
		bool On(const char* a_key, bool a_off, bool a_set) const { return Number(a_key, a_off, a_set, -1e9f, 1e9f) != 0; }
		int Count(const char* a_key, int a_set, int a_max) const
		{
			const float v = Number(a_key, 1.0f, static_cast<float>(a_set), -1e9f, 1e9f);
			return v < 1.0f ? 1 : v > static_cast<float>(a_max) ? a_max : static_cast<int>(v);
		}
		// ... for one of the set that also counts without it when the server's file names it
		int CountAlone(const char* a_key, int a_set, int a_max) const
		{
			const bool servers = kept || Whole(kIniPath, "PrefetchNextPass", 1) != 0;
			const int v = Whole(kIniPath, a_key, servers ? Whole(kServerIniPath, a_key, kept ? a_set : 1) : 1);
			return v < 1 ? 1 : v > a_max ? a_max : v;
		}
	};

	inline void Load()
	{
		const Reader r;
		Settings s;
		s.keptShadows = r.kept;
		const int stats = Reader::Whole(kIniPath, "ShadowStats", 0);
		s.shadowStats = stats != 0;
		s.shadowCasters = stats >= 2;
		s.logSunCullInput = Reader::Whole(kIniPath, "LogSunCullInput", 0) != 0;
		s.shadowVerify = Reader::Whole(kIniPath, "ShadowVerify", 0);
		if (s.shadowVerify < 0)
			s.shadowVerify = 0;
		s.farCascadeCache = r.On("FarCascadeCache", false, true);
		s.farCascadeCacheSeconds = r.Number("FarCascadeCacheSeconds", 4.0f, 0.1f, 60.0f);
		s.farCascadeMargin = r.Number("FarCascadeMargin", 0.15f, 0.02f, 0.5f);
		s.farCascadeSunDegrees = r.Number("FarCascadeSunDegrees", 0.25f, 0.01f, 2.0f);
		s.farCascadeCacheTrees = r.On("FarCascadeCacheTrees", false, false);
		s.farCascadeTrunks = r.On("FarCascadeTrunks", false, true);
		s.farCascadeFrom = static_cast<int>(r.Number("FarCascadeFrom", 0.0f, 1900.0f, 0.0f, 1e6f));
		s.farCascadeRoom = r.Number("FarCascadeRoom", 0.0f, 64.0f, 0.0f, 512.0f);
		s.farCascadeEvery = r.Count("FarCascadeEvery", 1, 4);
		s.farCascadeSkipEarly = r.On("FarCascadeSkipEarly", false, true);
		s.farCascadeSkipObjects = r.On("FarCascadeSkipObjects", false, true);
		s.farCascadeTurnWait = r.On("FarCascadeTurnWait", false, true);
		s.farCascadeMinTexels = r.Number("FarCascadeMinTexels", 0.0f, 2.0f, 0.0f, 16.0f);
		s.localShadowEvery = r.Count("LocalShadowEvery", 1, 4);
		s.localShadowStillEvery = r.Count("LocalShadowStillEvery", 8, 30);
		s.localShadowMaxMove = r.Number("LocalShadowMaxMove", 8.0f, 0.0f, 256.0f);
		s.skylightingEvery = r.CountAlone("SkylightingEvery", 4, 8);
		s.skylightingEven = Reader::Fast("SkylightingEven", 0) != 0;
		s.sunGatherFirst = Reader::Fast("SunGatherFirst", 0) != 0;
		s.leafShadows = Reader::Fast("LeafShadows", 0) != 0;
		s.prePassSorted = Reader::Fast("PrePassSorted", 0) != 0;
		settings = s;
	}

	// Re-reads the files when the write time of either changes, a file that comes or goes included. Call once a frame from the
	// render thread.
	inline bool Poll()
	{
		static uint32_t frames = 0;
		static FILETIME seen[2]{};
		static bool loaded = false;
		if (++frames % 30 != 0)
			return false;
		FILETIME now[2]{};
		const char* const paths[2] = { kIniPath, kServerIniPath };
		for (int i = 0; i < 2; ++i) {
			WIN32_FILE_ATTRIBUTE_DATA data{};
			if (GetFileAttributesExA(paths[i], GetFileExInfoStandard, &data))
				now[i] = data.ftLastWriteTime;
		}
		if (loaded && std::memcmp(now, seen, sizeof(now)) == 0)
			return false;
		const bool first = !loaded;
		loaded = true;
		std::memcpy(seen, now, sizeof(now));
		Load();
		rereads += !first;
		return !first;
	}
}
