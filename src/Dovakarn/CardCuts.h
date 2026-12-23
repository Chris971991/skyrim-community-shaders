#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): work of the graphics card that nobody sees, left out.
// Added by the Dovakarn team, 2026-12-23. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// [Perf] in the player's own CommunityShaders_Dovakarn.ini, else in CommunityShaders_DovakarnServer.ini, else the value shown here.
// Read again while the game runs, like the rest of these files.
//   SsgiLess=1         ; Screen Space GI's light pass is Dovakarn's own (giDovakarn.cs.hlsl): the same picture with less work (0: Community Shaders')
//   SsgiFarSlices=4    ; and from SsgiFarFrom on it goes down to that many directions a dot, all of them at one and a half times that (0: as near by)
//   SsgiFarFrom=12000  ; units
//   SoftShadowLess=1   ; the soft copy of the sun's shadow map (smoke, water, far things) is made from a half and a quarter of the map (0: all of it)
//   IblOnlyWhenOn=1    ; Image Based Lighting gathers the sky's light each frame only while something reads it (0: always, as Community Shaders does)
// No game code here: tools/dovakarn-tests/card-cuts.cpp tries it.

#include "DovakarnShadows.h"

#include <algorithm>

namespace DovakarnCardCuts
{
	struct Switches
	{
		bool iblOnlyWhenOn = true;
		bool ssgiLess = true;
		int ssgiFarSlices = 4;
		int ssgiFarFrom = 12000;
		bool softShadowLess = true;

		bool operator==(const Switches&) const = default;
	};

	inline Switches on{};

	inline Switches Read(const char* a_own = DovakarnShadows::kIniPath, const char* a_server = DovakarnShadows::kServerIniPath)
	{
		const auto whole = [&](const char* a_key, int a_missing) {
			return DovakarnShadows::Reader::Whole(a_own, a_key, DovakarnShadows::Reader::Whole(a_server, a_key, a_missing));
		};
		Switches s;
		s.iblOnlyWhenOn = whole("IblOnlyWhenOn", 1) != 0;
		s.ssgiLess = whole("SsgiLess", 1) != 0;
		s.ssgiFarSlices = std::clamp(whole("SsgiFarSlices", 4), 0, 64);
		s.ssgiFarFrom = std::clamp(whole("SsgiFarFrom", 12000), 1000, 50000);
		s.softShadowLess = whole("SoftShadowLess", 1) != 0;
		return s;
	}

	// Once a frame from the render thread, before anything is drawn. True when a switch changed (and the first time).
	inline bool Tick()
	{
		static uint32_t seen = UINT32_MAX;
		if (seen == DovakarnShadows::rereads)
			return false;
		const bool first = seen == UINT32_MAX;
		seen = DovakarnShadows::rereads;
		const auto now = Read();
		if (!first && now == on)
			return false;
		on = now;
		return true;
	}

	// Has the sky's light to be gathered this frame? a_on: the feature's own switch. a_effects: ENB effects run; their light rays read it whatever
	// that switch says, and they can turn the feature on by themselves.
	inline bool IblNeeded(bool a_on, bool a_effects)
	{
		return a_on || a_effects || !on.iblOnlyWhenOn;
	}

	// giDovakarn.cs.hlsl knows one way to run: the denoiser and the light on, no light in mirrors, every dot, one radius for hollows and light, and no
	// more light from afar. That is Epic. With any other setting Community Shaders' own pass runs.
	inline bool SsgiFits(bool a_denoiser, bool a_light, bool a_mirrors, int a_resolution, float a_hollowsRadius, float a_lightRadius, float a_fromAfar)
	{
		return a_denoiser && a_light && !a_mirrors && a_resolution == 0 && a_hollowsRadius == a_lightRadius && a_fromAfar == 0.0f;
	}

	// DownsampleShadowDovakarn.hlsl knows one size: a dot of the 512 is 16 x 16 texels. That is Epic's map of 8192; a smaller one costs a quarter at most.
	inline bool SoftShadowFits(uint32_t a_width, uint32_t a_height, uint32_t a_dots)
	{
		return on.softShadowLess && a_width == a_height && a_width == a_dots * 16;
	}

	struct Distant
	{
		float slices, from;
	};
	// Never more directions far off than near by
	inline Distant SsgiFar(uint32_t a_near)
	{
		const auto close = static_cast<float>(a_near), wanted = static_cast<float>(on.ssgiFarSlices);
		return { wanted > 0.0f && wanted < close ? wanted : close, static_cast<float>(on.ssgiFarFrom) };
	}
}
