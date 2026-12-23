#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): how often the sides of the reflection picture are drawn. The rules alone, without the
// game (tools/dovakarn-tests/reflection-pace.cpp tries them); the hook and the switch are in ReflectionPace.cpp.
//
// Outdoors Skyrim draws two of the six sides of the sky-and-far-land picture again in every frame, whatever the frame rate
// and whether any water is in view. The engine calls the camera's render function twice a frame, one side each time, the
// second call marked as the last; while one of its menus is open it calls it six times, the sixth marked as the last.

#include <cstdint>

namespace DovakarnReflections
{
	inline constexpr uint32_t kSides = 6;
	inline constexpr uint32_t kMostAFrame = 2;    // what the engine itself draws: never more than that
	inline constexpr double kGapSeconds = 0.5;    // not drawn for this long (indoors, a loading screen): all six anew
	inline constexpr float kJump = 2000.0f;       // moved this far between two frames (a teleport): all six anew

	class Pace
	{
	public:
		// One call of the engine's: which sides to draw in it, as bits. a_engineSides is what the engine asked for, a_last
		// marks the frame's last call, a_perSecond is the switch (0 or less: the engine's own answer, untouched).
		uint32_t Call(uint32_t a_engineSides, bool a_last, double a_now, float a_x, float a_y, float a_z, float a_perSecond)
		{
			if (!(a_perSecond > 0.0f)) {
				*this = Pace{};
				return a_engineSides;
			}

			uint32_t sides = 0;
			if (call == 0) {
				const bool anew = !(lastFrame >= 0.0) || a_now - lastFrame > kGapSeconds || a_now < lastFrame || Far(a_x, a_y, a_z);
				if (anew) {
					fill = kSides;
					credit = 0.0;
				}
				uint32_t due;
				if (fill) {
					due = fill < kMostAFrame ? fill : kMostAFrame;
					fill -= due;
				} else {
					credit += (a_now - lastFrame) * a_perSecond;
					if (credit > kMostAFrame)
						credit = kMostAFrame;  // a slow frame owes no more than the engine would have drawn
					due = static_cast<uint32_t>(credit);
					credit -= due;
				}
				lastFrame = a_now;
				x = a_x;
				y = a_y;
				z = a_z;
				rest = due;
				firstAsked = a_engineSides;
				sides = a_last ? Take(rest) : Take(rest ? 1u : 0u);
				firstDrawn = sides;
			} else if (call == 1 && a_last) {
				sides = Take(rest);
			} else {
				// Six calls: a menu with a view of its own is open. All of them, and what the first call left out.
				sides = (a_engineSides | (call == 1 ? firstAsked : 0u)) & ~firstDrawn;
				rest = 0;
				fill = 0;
				credit = 0.0;
			}
			call = a_last ? 0 : call + 1;
			return sides;
		}

	private:
		uint32_t Take(uint32_t a_count)
		{
			uint32_t bits = 0;
			for (uint32_t i = 0; i < a_count && rest; ++i, --rest) {
				bits |= 1u << next;
				next = (next + 1) % kSides;
			}
			return bits;
		}
		bool Far(float a_x, float a_y, float a_z) const
		{
			const float dx = a_x - x, dy = a_y - y, dz = a_z - z;
			return !(dx * dx + dy * dy + dz * dz <= kJump * kJump);  // not a number counts as far
		}

		double lastFrame = -1.0;
		double credit = 0.0;
		float x = 0.0f, y = 0.0f, z = 0.0f;
		uint32_t next = 0;
		uint32_t fill = 0;
		uint32_t rest = 0;
		uint32_t call = 0;
		uint32_t firstAsked = 0;
		uint32_t firstDrawn = 0;
	};
}

namespace DovakarnReflections
{
	// Puts the hook in, outside Deferred's. Once, after Deferred::Hooks::Install.
	void Install();
}
