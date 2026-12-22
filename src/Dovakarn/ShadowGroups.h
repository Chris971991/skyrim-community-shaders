#pragma once

// Dovakarn (GPL-3.0, 2026-12-22): where the frame's Utility draws and their main-thread time go. The overlay's
// "Utility" row counts every depth-only draw (sun cascades, focus shadows, local shadow lights, the depth pre-pass,
// shadow masks, the rain and skylighting height maps) as one number, and charges the time since the previous draw,
// waits and scene culls included, to it. Here each part of the frame has its own row: draws and main-thread time.
// Render thread only. Measured while [Perf] ShadowStats=1; one branch a draw when off.

#include <cstdint>

namespace DovakarnShadows::Groups
{
	enum class Group : uint8_t
	{
		Rest,          // everything not named below: game update, water, sky, interface, post effects, present
		CullSetup,     // world cull set-up and waits (AE 107132), without the rows below
		GatherNear,    // sun near cascade: cull its casters again and build their passes
		GatherFar,     // sun far cascade, the same
		GatherFocus,   // focus shadows (the player and the nearest actors), the same
		LocalSetup,    // local shadow lights: which are active, their camera, attaching them to shapes
		GatherLocal,   // local shadow lights: cull their casters and build their passes
		MapPrePass,    // sun shadow-casting pre-pass (both cascades)
		MapNear,       // sun near cascade: draw
		MapFar,        // sun far cascade: draw
		MapFocus,      // the sun's focus shadows: draw
		MapLocal,      // local shadow lights: draw (all faces)
		MapsOther,     // the rest of the shadow map step: main scene registration waits, CS early compute passes
		DepthPrePass,  // the main view's depth pre-pass
		ShadowMasks,   // screen-space shadow masks
		RainMask,      // rain and snow height map
		Skylighting,   // skylighting's height map: whole scene cull, passes and draws
		World,         // the lit scene
		Count
	};

	inline bool active = false;  // set once a frame
	inline Group current = Group::Rest;
	inline uint32_t draws[static_cast<size_t>(Group::Count)]{};
	inline uint32_t utilityDraws[static_cast<size_t>(Group::Count)]{};

	void Switch(Group a_to);

	struct Scope
	{
		explicit Scope(Group a_group) :
			on(active), previous(current)
		{
			if (on)
				Switch(a_group);
		}
		~Scope()
		{
			if (on)
				Switch(previous);
		}
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

		bool on;
		Group previous;
	};

	// Every BSGraphics draw state update (State::Draw).
	inline void CountDraw(bool a_utility)
	{
		draws[static_cast<size_t>(current)]++;
		if (a_utility)
			utilityDraws[static_cast<size_t>(current)]++;
	}

	// Start of the frame's render work (AE 107132). Logs and starts over every kLogFrames frames.
	void FrameStart();
	// Forget what was summed (the switches changed): the next log covers one setting only.
	void Reset();

	// One local shadow light's row.
	void LocalGathered(const void* a_light, int64_t a_ticks, bool a_held);
	void LocalDrawn(RE::BSShadowLight* a_light, int64_t a_ticks, uint32_t a_draws, uint32_t a_faces, bool a_still);
	int64_t Ticks();
}
