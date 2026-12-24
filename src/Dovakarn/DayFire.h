#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0 with the Modding and Linking exceptions): lamps and fires by day.
// Written by the Dovakarn team, 2026-12-23. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
// Skyrim switched its fires' lights off at dawn. Ours burn by day (local-tools/lodgen/lamps), and their lights are as strong as the night needs
// them: Windhelm's forge turned its whole yard orange at noon. Here each light that Light Limit Fix hands to the card is taken down by how much
// daylight it stands against (LampByDay in LookAir.h, no game code in it): a glow close round the flames in the sun, all of it in a dark arch, at
// night and indoors. The flames themselves, their glow pictures and their colour stay.
//
// How much sky a lamp sees is found with 16 rays upwards from it, looked at again now and then. One that sees little asks from four points round it as
// well (SkyLook in LookAir.h): the lantern under a market stall's little roof, or low behind its counter, stands in a sunny square and
// gives way, a torch in a gate's arch does not.
// Every player's game has the same walls, lamps, hour and weather, so all of them see the same light.
//
// What does what by day:
//   lamps, torches on walls, braziers, forges, hearths, camp fires   give way, by the sky they see
//   the glow round flames that lights things ("particle lights")     the same, from where it hangs
//   a torch in somebody's hand                                       the same, from where they stand: full in a cave or under an arch
//   dwemer lamps, magic lamps and orbs that stand somewhere          the same: the sun drowns them no less
//   lit windows                                                      go off with their own glow at dawn, so nothing is left to take down
//   spells (in the hand, in flight, where they strike), creatures    as they were: over in seconds, or cast to see by
//   things lit in a menu                                             as they were
// Without Community Shaders nothing of this runs: Skyrim lights a thing with its few nearest lamps, by day as by night. With it Light Limit Fix cannot be
// off, so there is no other way in.
//
// [Look] in CommunityShaders_DovakarnServer.ini, or for a trial in the player's own CommunityShaders_Dovakarn.ini, which wins; read while the game runs:
//   DayFire=1          ; 0 (as strong as at night) to 1
//   DayFireGlow=0.35   ; 0.05 to 4: how bright the strongest is in full sun (a torch by night is about 1 to 2, a forge 4)
//   DayFireReach=130   ; 20 to 2000 units: how far it reaches then (70 are a metre)
//   DayFireShade=0.2  ; 0 to 0.9: the share of open sky up to which a place is dark enough for all of a lamp's light
//   DayFireRound=1    ; 0 to 1: how far the sky round a lamp counts when it sees little of it itself
// Needs the look on ([Look] Enabled). With Log=1 a line every 600 frames says how many were taken down, and the strongest ones by name.

#include "Features/LightLimitFix.h"

namespace DovakarnDayFire
{
	/** @brief Between two frames, on the thread that draws: looks for the sky from one lamp, if one is due. */
	void Tick(bool a_log);

	/** @brief What daylight leaves of one of the game's lights, before it goes to the card. */
	void TurnDown(LightLimitFix::LightData& a_light, RE::NiLight* a_lamp);
	/** @brief The same for the light of a flame's glow; a_id only tells one from another. */
	void TurnDown(LightLimitFix::LightData& a_light, const void* a_id, const RE::NiPoint3& a_at, bool a_spell);

	/** @brief True for the light of a spell or a creature: it hangs on somebody or on something that flies, and is no torch. a_record: its LIGH, 0 for a glow. */
	bool IsSpell(const RE::NiAVObject* a_light, RE::FormID a_record);
}
