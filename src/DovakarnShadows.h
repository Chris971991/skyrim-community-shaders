#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): sun shadow switches.
// Modified by the Dovakarn team, 2026-12-19. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Kept apart from DovakarnPerf.h so the shadow work merges cleanly with the other performance changes.
// Same file, same section:
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini
//   [Perf]
//   ShadowStats=0          ; debug, 1: log what the frame goes on, named parts and shader types, the slowest frame of each block
//                          ; with its split (Dovakarn/ShadowGroups.h); 2: also what the sun's casters are, every 600 frames
//                          ; (a table lookup a caster, so the shadow rows read high with it)
//   FarCascadeCache=0      ; keep the far sun cascade's still casters in a cache, redraw only moving ones each frame
//   FarCascadeCacheSeconds=4 ; longest a cache is kept before a full redraw (also redrawn on any sun or big camera move)
//   FarCascadeMargin=0.15  ; the far cascade covers this much more ground each way, so the camera can move that far
//                          ; before a redraw (its shadows get that much coarser: 0.15 = 15% larger texels)
//   FarCascadeSunDegrees=0.25 ; how far the sun may turn before a redraw (the far cascade lags the near one by at most this)
//   FarCascadeEvery=1      ; with FarCascadeCache=1: gather and draw the far cascade only every Nth frame (1-4); between
//                          ; them its shadow map stays as it is, so far moving shadows step at that rate
//   FarCascadeSkipEarly=0  ; with FarCascadeCache=1: a still caster already in the cache costs a lookup, no passes at all
//   FarCascadeMinTexels=0  ; leave casters smaller than this many shadow map texels across out of the far cascade (0 = off)
//   LocalShadowEvery=1     ; draw each shadow-casting light's map only every Nth frame (1-4), one light after the other
//   LocalShadowStillEvery=1 ; ... every Nth frame while the light and everything in its map stand still (1-30); works alone:
//                          ; LocalShadowEvery=1 with this at 8 changes nothing for a light with anything moving in it
//   LocalShadowMaxMove=8   ; ... but at once when the light moved more than this many units since its map was drawn
//   SkylightingEvery=1     ; draw skylighting's height map only every Nth frame (1-8); its probes gather over many frames,
//                          ; so they settle that much more slowly (every frame for 300 frames after a new place)
//   FarCascadeCacheTrees=1 ; trees count as still casters (their far shadows then hold their wind sway between redraws)
// A missing file or key means the default shown. The file is re-read when it changes (checked every 30 frames),
// so a switch can be flipped while the game runs for an A/B in one run.

#include <Windows.h>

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
		bool farCascadeCacheTrees = true;
		int farCascadeEvery = 1;
		bool farCascadeSkipEarly = false;
		float farCascadeMinTexels = 0.0f;
		int localShadowEvery = 1;
		int localShadowStillEvery = 1;
		float localShadowMaxMove = 8.0f;
		int skylightingEvery = 1;
	};

	inline float ReadFloat(const char* a_key, const char* a_default, float a_min, float a_max, float a_fallback)
	{
		char buf[32]{};
		GetPrivateProfileStringA("Perf", a_key, a_default, buf, sizeof(buf), ".\\Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini");
		const float v = static_cast<float>(std::atof(buf));
		return (v >= a_min && v <= a_max) ? v : a_fallback;
	}

	inline Settings settings{};

	inline constexpr auto kIniPath = ".\\Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini";

	inline void Load()
	{
		settings.shadowStats = GetPrivateProfileIntA("Perf", "ShadowStats", 0, kIniPath) != 0;
		settings.shadowCasters = GetPrivateProfileIntA("Perf", "ShadowStats", 0, kIniPath) >= 2;
		settings.logSunCullInput = GetPrivateProfileIntA("Perf", "LogSunCullInput", 0, kIniPath) != 0;
		settings.farCascadeCache = GetPrivateProfileIntA("Perf", "FarCascadeCache", 0, kIniPath) != 0;
		settings.farCascadeCacheSeconds = ReadFloat("FarCascadeCacheSeconds", "4", 0.1f, 60.0f, 4.0f);
		settings.farCascadeMargin = ReadFloat("FarCascadeMargin", "0.15", 0.02f, 0.5f, 0.15f);
		settings.farCascadeSunDegrees = ReadFloat("FarCascadeSunDegrees", "0.25", 0.01f, 2.0f, 0.25f);
		settings.farCascadeCacheTrees = GetPrivateProfileIntA("Perf", "FarCascadeCacheTrees", 1, kIniPath) != 0;
		const auto count = [](const char* a_key, int a_max) {
			const int v = static_cast<int>(GetPrivateProfileIntA("Perf", a_key, 1, kIniPath));
			return v < 1 ? 1 : (v > a_max ? a_max : v);
		};
		settings.farCascadeEvery = count("FarCascadeEvery", 4);
		settings.farCascadeSkipEarly = GetPrivateProfileIntA("Perf", "FarCascadeSkipEarly", 0, kIniPath) != 0;
		settings.farCascadeMinTexels = ReadFloat("FarCascadeMinTexels", "0", 0.0f, 16.0f, 0.0f);
		settings.localShadowEvery = count("LocalShadowEvery", 4);
		settings.localShadowStillEvery = count("LocalShadowStillEvery", 30);
		settings.localShadowMaxMove = ReadFloat("LocalShadowMaxMove", "8", 0.0f, 256.0f, 8.0f);
		settings.skylightingEvery = count("SkylightingEvery", 8);
	}

	// Re-reads the file when its write time changes. Call once a frame from the render thread.
	inline bool Poll()
	{
		static uint32_t frames = 0;
		static FILETIME lastWrite{};
		if (++frames % 30 != 0)
			return false;
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExA(kIniPath, GetFileExInfoStandard, &data))
			return false;
		if (CompareFileTime(&data.ftLastWriteTime, &lastWrite) == 0)
			return false;
		const bool first = lastWrite.dwLowDateTime == 0 && lastWrite.dwHighDateTime == 0;
		lastWrite = data.ftLastWriteTime;
		Load();
		return !first;
	}
}
