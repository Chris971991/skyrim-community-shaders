#pragma once

// Dovakarn (GPL-3.0, 2026-12-22): where the frame's Utility draws and their main-thread time go. The overlay's
// "Utility" row counts every depth-only draw (sun cascades, focus shadows, local shadow lights, the depth pre-pass,
// shadow masks, the rain and skylighting height maps) as one number, and charges the time since the previous draw,
// waits and scene culls included, to it. Here each part of the frame has its own row: draws and main-thread time.
// Beside them the overlay's own table (every shader type: draws, and the time since the previous draw charged to the
// type of the draw that follows it), and the slowest frame of each block with its whole split, so a hitch names its
// cause. A frame goes from one Present to the next, so loading screens and full-screen menus count too; a block never
// mixes the world, a menu and a loading screen.
// Render thread only. Measured while [Perf] ShadowStats=1; one branch a draw when off.

#include <cstdint>
#include <intrin.h>

namespace DovakarnShadows::Gpu
{
	void Draw(uint32_t a_type);  // GpuParts.h: the same parts on the graphics card
}

namespace DovakarnShadows::Groups
{
	enum class Group : uint8_t
	{
		Rest,          // whatever is not named below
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
		AfterScene,    // after the lit scene until the interface: water, sky, effects, post effects
		Interface,     // the interface, until Present
		Present,       // Present and what CS does in it: a full queue to the graphics card or the frame cap waits here
		GameUpdate,    // from Present until the world's render work: the game's own update, plugins, waits for its jobs
		Count
	};

	constexpr uint32_t kTypes = 12;  // RE::BSShader::Type, 0 = no shader set (the overlay leaves those out)

	inline bool active = false;  // set once a frame
	inline Group current = Group::Rest;
	inline uint32_t draws[static_cast<size_t>(Group::Count)]{};
	inline uint32_t utilityDraws[static_cast<size_t>(Group::Count)]{};
	inline uint32_t typeDraws[kTypes]{};
	inline uint64_t typeTsc[kTypes]{};  // time stamp counter: a third of the cost of the performance counter, read once a draw
	inline uint64_t lastDraw = 0;       // 0 = none yet this frame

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
	inline void CountDraw(uint32_t a_type)
	{
		constexpr uint32_t kUtility = 8;
		const uint32_t type = a_type < kTypes ? a_type : 0;
		draws[static_cast<size_t>(current)]++;
		if (type == kUtility)
			utilityDraws[static_cast<size_t>(current)]++;
		const uint64_t now = __rdtsc();
		if (lastDraw)
			typeTsc[type] += now - lastDraw;  // (the frame's first draw is charged nothing, as in the overlay)
		lastDraw = now;
		typeDraws[type]++;
		Gpu::Draw(type);
	}

	// Start of the frame's world render work (AE 107132).
	void FrameStart();
	// The lit scene is drawn; the interface begins.
	void SceneDone();
	void InterfaceStart();
	// Round the swap chain's Present (from the start of the engine's end-of-frame call, where a frame limiter waits). The end
	// of it is the end of the frame: summed, and logged once a block.
	void PresentStart();
	void PresentDone();
	// Forget what was summed (the switches changed): the next log covers one setting only.
	void Reset();

	// One local shadow light's row.
	void LocalGathered(const void* a_light, int64_t a_ticks, bool a_held);
	void LocalDrawn(RE::BSShadowLight* a_light, int64_t a_ticks, uint32_t a_draws, uint32_t a_faces, bool a_still);
	int64_t Ticks();
}
