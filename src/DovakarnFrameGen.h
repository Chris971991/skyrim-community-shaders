#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): frame generation switches, all off by default.
// Modified by the Dovakarn team, 2026-12-19. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini
//   [Upscale]
//   FrameGenSkipLatencyWait=0   ; 1: with frame generation on, the main thread does not wait on the swap chain's latency
//                               ;    object after Present (FidelityFX's present thread paces the frames alone)
//   FrameGenNoHalfRefreshCap=0  ; 1: with frame generation on, the frame limiter does not hold real frames to half the
//                               ;    refresh rate (no busy-wait)
//   FrameGenOverride=-1         ; measuring aid: -1 the player's setting, 0 frame generation off, 1 on (only where the
//                               ; D3D12 proxy was made at start, i.e. frame generation was on at start)
// A missing file or key means the default shown. With LiveReload=1 ([Perf]) the keys are read again when the file changes.
//
// Why: with frame generation, Upscaling::FrameLimiter waits on FidelityFX's latency object, which fires only once the
// previous frame (its generated and its real present) is on screen, then busy-waits real frames down to half the refresh
// rate. Both run on the game's main thread, Dovakarn's bottleneck (local-tools/rea-findings/cs-perf-2026-12-18.md, 16a).
// No maximum-latency key: FidelityFX's swap chain applies SetMaximumFrameLatency only without interpolation; with it, the
// latency object always waits for the previous frame (FrameInterpolationSwapchainDX12.cpp 1183-1185 against 1230).

#include <Windows.h>

namespace DovakarnFrameGen
{
	struct Settings
	{
		bool skipLatencyWait = false;
		bool noHalfRefreshCap = false;
		int forced = -1;
	};

	inline Settings settings{};

	inline void Load()
	{
		constexpr auto ini = ".\\Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini";
		settings.skipLatencyWait = GetPrivateProfileIntA("Upscale", "FrameGenSkipLatencyWait", 0, ini) != 0;
		settings.noHalfRefreshCap = GetPrivateProfileIntA("Upscale", "FrameGenNoHalfRefreshCap", 0, ini) != 0;
		const int ov = GetPrivateProfileIntA("Upscale", "FrameGenOverride", -1, ini);
		settings.forced = (ov == 0 || ov == 1) ? ov : -1;
	}

	inline std::string Describe()
	{
		return std::format("FrameGenSkipLatencyWait={} FrameGenNoHalfRefreshCap={} FrameGenOverride={}",
			settings.skipLatencyWait, settings.noHalfRefreshCap, settings.forced);
	}
}
