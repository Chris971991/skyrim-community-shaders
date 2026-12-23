#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): work of the graphics card that nobody sees, left out.
// Added by the Dovakarn team, 2026-12-23. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// [Perf] in the player's own CommunityShaders_Dovakarn.ini, else in CommunityShaders_DovakarnServer.ini, else the value shown here.
// Read again while the game runs, like the rest of these files.
//   IblOnlyWhenOn=1    ; Image Based Lighting gathers the sky's light each frame only while something reads it (0: always, as Community Shaders does)
// No game code here: tools/dovakarn-tests/card-cuts.cpp tries it.

#include "DovakarnShadows.h"

namespace DovakarnCardCuts
{
	struct Switches
	{
		bool iblOnlyWhenOn = true;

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
}
