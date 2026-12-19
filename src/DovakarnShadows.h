#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): sun shadow switches.
// Modified by the Dovakarn team, 2026-12-19. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Kept apart from DovakarnPerf.h so the shadow work merges cleanly with the other performance changes.
// Same file, same section:
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini
//   [Perf]
//   ShadowStats=0          ; debug: log sun shadow cascade costs and caster counts every 600 frames
//   FarCascadeCache=0      ; keep the far sun cascade's still casters in a cache, redraw only moving ones each frame
//   FarCascadeCacheSeconds=4 ; longest a cache is kept before a full redraw (also redrawn on any sun or big camera move)
//   FarCascadeMargin=0.15  ; the far cascade covers this much more ground each way, so the camera can move that far
//                          ; before a redraw (its shadows get that much coarser: 0.15 = 15% larger texels)
//   FarCascadeSunDegrees=0.25 ; how far the sun may turn before a redraw (the far cascade lags the near one by at most this)
//   FarCascadeCacheTrees=1 ; trees count as still casters (their far shadows then hold their wind sway between redraws)
// A missing file or key means the default shown. The file is re-read when it changes (checked every 30 frames),
// so a switch can be flipped while the game runs for an A/B in one run.

#include <Windows.h>

namespace DovakarnShadows
{
	struct Settings
	{
		bool shadowStats = false;
		bool logSunCullInput = false;  // tracing aid only: walks the scene every 600 frames (a hitch); never on in a reading
		bool farCascadeCache = false;
		float farCascadeCacheSeconds = 4.0f;
		float farCascadeMargin = 0.15f;
		float farCascadeSunDegrees = 0.25f;
		bool farCascadeCacheTrees = true;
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
		settings.logSunCullInput = GetPrivateProfileIntA("Perf", "LogSunCullInput", 0, kIniPath) != 0;
		settings.farCascadeCache = GetPrivateProfileIntA("Perf", "FarCascadeCache", 0, kIniPath) != 0;
		settings.farCascadeCacheSeconds = ReadFloat("FarCascadeCacheSeconds", "4", 0.1f, 60.0f, 4.0f);
		settings.farCascadeMargin = ReadFloat("FarCascadeMargin", "0.15", 0.02f, 0.5f, 0.15f);
		settings.farCascadeSunDegrees = ReadFloat("FarCascadeSunDegrees", "0.25", 0.01f, 2.0f, 0.25f);
		settings.farCascadeCacheTrees = GetPrivateProfileIntA("Perf", "FarCascadeCacheTrees", 1, kIniPath) != 0;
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
