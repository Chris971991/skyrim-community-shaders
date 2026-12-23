#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0): how long a type of grass is left to the game before its pieces go into the store
// (GrassJoin.cpp). Every type waits for itself: nothing that happens to one of them reaches another.
// No game code in here: tools/dovakarn-tests/grass-wait.py runs it.

#include <algorithm>
#include <cstdint>

namespace DovakarnGrassJoin::Rules
{
	struct Patience
	{
		static constexpr uint32_t kFirst = 3;      // so many frames a new type is only watched: each of its passes has then asked for its shader
		static constexpr uint32_t kAgain = 60;     // and so many after one of them had none
		static constexpr uint32_t kMost = 60000;   // a type that was joined and lost its shader waits longer every time, up to this

		uint32_t notBefore = 0, waits = kAgain;

		/** @brief In view for the first time. */
		void Seen(uint32_t a_frame) { notBefore = a_frame + kFirst; }

		/** @brief A pass of it had no joined shader. */
		void Missing(uint32_t a_frame) { notBefore = std::max(notBefore, a_frame + kAgain); }

		/** @brief ... and it was joined already: the game got all of its pieces back, which costs. */
		void HandedBack(uint32_t a_frame)
		{
			notBefore = a_frame + waits;
			waits = std::min(waits * 4, kMost);
		}

		bool Over(uint32_t a_frame) const { return a_frame >= notBefore; }
	};
}
