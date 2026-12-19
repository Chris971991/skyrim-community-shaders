#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): performance switches.
// Modified by the Dovakarn team, 2026-10-18, 2026-12-19 and 2026-12-20. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Each change can be turned off without a rebuild, for A/B measuring or if a problem shows up:
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini
//   [Perf]
//   ParticleLightShaderGate=1   ; skip the particle-light test for passes not drawn by the effect shader
//   PrefetchNextPass=1          ; prefetch the next render pass's property and geometry while this one draws
//   ProfilerOnlyWhenVisible=1   ; run the GPU/CPU pass profiler only while CS's menu or overlay is open
//   PrefetchPassObjects=1       ; prefetch this pass's mesh renderer data, material, alpha property and skin
//   ThirdRenderPassSite=0       ; AE: also run the pass hook on the third batch-renderer call site (upstream #2746)
//   LightListSearchFix=0        ; answer AddLight's "already listed" case with a vector search (upstream #3031)
//   LightAttachGate=0           ; skip the per-frame attach walk of unchanged dynamic lights (upstream #3032)
//   EmptyOverlayCull=0          ; draw nothing for RaceMenu overlay slots still on the transparent default (upstream #3050)
//   PixelShadersNoO3=0          ; compile Lighting and Effect pixel shaders without FXC /O3 (upstream #3196, #3380)
//   SkinWetnessOncePerFrame=0   ; Skin feature: work out each actor's wetness once a frame, not once a draw
//   GrassCollisionCache=0       ; grass collision: walk only the remembered path to each actor's collision objects each
//                               ; frame (full walk every GrassCollisionRefreshFrames frames, staggered, or at once when
//                               ; the remembered path no longer matches), and remember each shape's radius
//   GrassCollisionRefreshFrames=8 ; frames between an actor's full walks with GrassCollisionCache=1 (1-240)
//   LogParticleLights=0         ; debug: log particle lights queued per frame every 600 frames
//   LogGrassCollision=0         ; debug: log grass collision's main-thread time and counts every 600 frames
//   GrassCollisionVerify=0      ; debug: with GrassCollisionCache=1 and LogGrassCollision=1 also run the full walk every
//                               ; frame and count frames whose upload differs from it (costs a full walk, outside the timing)
//   LiveReload=0                ; debug: re-read this file when it changes, while the game runs (A/B in one run)
// A missing file or key means the default shown. The 2026-12-19 switches default off in the DLL: players' file is written
// by the launcher's Graphics "Faster rendering" row, which names each key it turns on (and off), so a switch reaches
// players only once it is measured, seen in game and added to that row.
// LiveReload copies the whole struct from the render thread between frames while hooks on other threads read single
// bools from it: a read during the copy sees the old or the new value of that bool, never anything else (debug only).

#include <Windows.h>

#include <algorithm>
#include <cstdint>

namespace DovakarnPerf
{
	struct Settings
	{
		bool particleLightShaderGate = true;
		bool prefetchNextPass = true;
		bool profilerOnlyWhenVisible = true;
		bool prefetchPassObjects = true;
		bool thirdRenderPassSite = false;
		bool lightListSearchFix = false;
		bool lightAttachGate = false;
		bool emptyOverlayCull = false;
		bool pixelShadersNoO3 = false;
		bool skinWetnessOncePerFrame = false;
		bool grassCollisionCache = false;
		int grassCollisionRefreshFrames = 8;
		bool logParticleLights = false;
		bool logGrassCollision = false;
		bool grassCollisionVerify = false;
		bool liveReload = false;

		bool operator==(const Settings&) const = default;
	};

	inline Settings settings{};

	inline constexpr auto kPath = ".\\Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini";

	inline Settings Read()
	{
		Settings s{};
		const auto get = [](const char* a_key, bool a_default) {
			return GetPrivateProfileIntA("Perf", a_key, a_default ? 1 : 0, kPath) != 0;
		};
		s.particleLightShaderGate = get("ParticleLightShaderGate", true);
		s.prefetchNextPass = get("PrefetchNextPass", true);
		s.profilerOnlyWhenVisible = get("ProfilerOnlyWhenVisible", true);
		s.prefetchPassObjects = get("PrefetchPassObjects", true);
		s.thirdRenderPassSite = get("ThirdRenderPassSite", false);
		s.lightListSearchFix = get("LightListSearchFix", false);
		s.lightAttachGate = get("LightAttachGate", false);
		s.emptyOverlayCull = get("EmptyOverlayCull", false);
		s.pixelShadersNoO3 = get("PixelShadersNoO3", false);
		s.skinWetnessOncePerFrame = get("SkinWetnessOncePerFrame", false);
		s.grassCollisionCache = get("GrassCollisionCache", false);
		s.grassCollisionRefreshFrames = std::clamp(static_cast<int>(GetPrivateProfileIntA("Perf", "GrassCollisionRefreshFrames", 8, kPath)), 1, 240);
		s.logParticleLights = get("LogParticleLights", false);
		s.logGrassCollision = get("LogGrassCollision", false);
		s.grassCollisionVerify = get("GrassCollisionVerify", false);
		s.liveReload = get("LiveReload", false);
		return s;
	}

	inline void Load() { settings = Read(); }

	// The switches as one line for the log
	inline std::string Describe(const Settings& s)
	{
		return std::format(
			"ParticleLightShaderGate={} PrefetchNextPass={} ProfilerOnlyWhenVisible={} PrefetchPassObjects={} ThirdRenderPassSite={} "
			"LightListSearchFix={} LightAttachGate={} EmptyOverlayCull={} PixelShadersNoO3={} SkinWetnessOncePerFrame={} "
			"GrassCollisionCache={} GrassCollisionRefreshFrames={} LogParticleLights={} LogGrassCollision={} GrassCollisionVerify={} LiveReload={}",
			s.particleLightShaderGate, s.prefetchNextPass, s.profilerOnlyWhenVisible, s.prefetchPassObjects, s.thirdRenderPassSite,
			s.lightListSearchFix, s.lightAttachGate, s.emptyOverlayCull, s.pixelShadersNoO3, s.skinWetnessOncePerFrame,
			s.grassCollisionCache, s.grassCollisionRefreshFrames, s.logParticleLights, s.logGrassCollision, s.grassCollisionVerify,
			s.liveReload);
	}

	// Debug (LiveReload=1): once every 30 frames, from the render thread between frames (State::Reset), look at the
	// file's last write time and read it again when it changed, so one game run can flip a switch back and forth for an
	// A/B. Returns true when the file changed (a_before = the settings that were in force before), so the caller can act on a switch
	// that needs more than a flag (PixelShadersNoO3 drops the compiled Lighting and Effect pixel shaders).
	inline bool Poll(Settings& a_before)
	{
		if (!settings.liveReload)
			return false;
		static std::uint32_t frames = 0;
		static FILETIME lastWrite{};
		if (++frames % 30 != 0)
			return false;
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExA(kPath, GetFileExInfoStandard, &data))
			return false;
		if (CompareFileTime(&data.ftLastWriteTime, &lastWrite) == 0)
			return false;
		lastWrite = data.ftLastWriteTime;
		// Every change of the file answers true, also when only another section changed (cs-upscale's [Upscale] reloads too)
		a_before = settings;
		settings = Read();
		return true;
	}
}
