#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): where the graphics card's time goes. ShadowGroups.* says it for the main thread; this says it for
// the card, for the same parts of the frame, split by what is drawn (grass, far land, far objects, trees, people ...), with Community
// Shaders' own passes and the full-screen steps by their names. One time stamp is put into the card's work at every change of part, so
// the parts lie end to end and add up to the whole frame.
// Where the main thread is slower than the card, the card waits for its work in the middle of the frame, and that wait lies in whatever part
// is open just then (0.01 ms of work read 2.04 ms so). [Perf] CardFull=1 gives the card work of its own at the start of each frame, just enough
// that it never waits, and leaves it out of the numbers (KeepBusy.h): every part then reads what it costs, and the game runs slower.
// Only while [Perf] ShadowStats=1 (a test aid, never served): without it there is no query, no hook, and one branch in each scope below.
// The thread that renders only.

#include "Dovakarn/ShadowGroups.h"

#include <string>

namespace DovakarnShadows::Gpu
{
	// What is being drawn
	enum class Kind : uint8_t
	{
		None,        // no draw yet: clears, copies, compute passes without a name
		Grass,       //
		FarLand,     // far terrain (.btr)
		FarObjects,  // far rocks and buildings (.bto, with the far flag)
		FarPlants,   // the rest of the far blocks (.bto): the generator's trees and flat grass, which have no flag of their own
		FarFlat,     // far trees of the game's own flat kind (.btt)
		Ground,      // near land
		Plants,      // near trees and plants
		People,      // anything with bones
		Things,      // every other near thing
		Effects,     //
		Water,       //
		Sky,         //
		Particles,   //
		FullScreen,  // shadow masks and other full-screen draws without a name
		Other,       //
		Count
	};

	// One draw is about to go out (from Groups::CountDraw)
	void Draw(uint32_t a_type);
	// The frame's part changed (from Groups::Switch)
	void Part(Groups::Group a_group);

	// A pass with a name of its own. They may lie inside each other.
	void Begin(const std::string& a_name);
	void End();

	// NamedScope scope([&] { return name; });    the name is only asked for while measuring
	struct NamedScope
	{
		template <class F>
		explicit NamedScope(F&& a_name) :
			on(Groups::active)
		{
			if (on)
				Begin(a_name());
		}
		~NamedScope()
		{
			if (on)
				End();
		}
		NamedScope(const NamedScope&) = delete;
		NamedScope& operator=(const NamedScope&) = delete;

		bool on;
	};

	// Between two frames (from Groups::PresentDone). a_waitedMs: how long the main thread stood in Present.
	void FrameEnd(double a_waitedMs);
	void FrameBegin();
	// The frame going on, and what is still under way on the card, count for nothing (a switch or the kind of place changed)
	void Forget();
	bool Going();  // a frame is being measured
	// What was summed since the last Clear, as a block in the log
	void Log(const std::string& a_what, const std::string& a_where);
	void Clear();
}
