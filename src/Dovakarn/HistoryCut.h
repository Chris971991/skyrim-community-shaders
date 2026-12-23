#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): when DLSS or FSR has to forget the pictures before. No game code in it, so
// tools/dovakarn-tests/history.cpp runs it as it is.
//
// An upscaler makes its picture out of the last dozens. It must forget them when the new picture has nothing to do with them, and
// must not at any other time: a picture made of one alone is the small one blown up, with stairs on every leaf, twig and roof.
//
// The first try (2026-12-23) measured the camera's jump by the copy of the last per-frame buffer the game had filled. That buffer
// is filled for every camera in turn, the shadows' and the first person's too, so in play the camera "jumped" on most frames and the
// upscaler forgot everything 600 times in 1,000 pictures. Hence two things here: the camera asked is always the main one
// (MainCamera.h), and what the upscaler is really told is counted, and said in the log when it is too often.

#include <cstdint>

namespace DovakarnHistory
{
	class Cut
	{
	public:
		// Farther than this from one picture to the next is no movement: a dragon at full speed covers about 200 units in a frame of
		// 100 ms, and the change between first and third person is less than 700
		static constexpr float kFar = 1000.0f;

		// Once a frame before anything of it is drawn. a_menu: the main menu or a loading screen is open; a_load: the frame before
		// took so long that a whole move was done in it, with no menu seen
		void Frame(bool a_menu, bool a_load)
		{
			// Once into the loading screen and once out of it. A load inside one frame counts once too: when that very frame showed
			// the new place already, the jump of the camera has said so
			if (a_menu != menu || (a_load && !a_menu && !cut))
				arrival = true;
			menu = a_menu;
		}

		// A picture was drawn without the upscaler: what it remembers is older than the last picture
		void Missed() { arrival = true; }

		// Once a picture the upscaler draws; a_at: where the main camera is, a_known: whether that is known. True: forget
		bool Picture(bool a_known, const float (&a_at)[3])
		{
			bool jumped = false;
			if (a_known) {
				const float x = a_at[0] - at[0], y = a_at[1] - at[1], z = a_at[2] - at[2];
				jumped = known && x * x + y * y + z * z > kFar * kFar;
				if (jumped)
					for (int i = 0; i < 3; ++i)
						from[i] = at[i], to[i] = a_at[i];
				for (int i = 0; i < 3; ++i)
					at[i] = a_at[i];
				known = true;
			}
			// The second forgetting in a row is nobody's arrival
			expected = arrival && !cut;
			cut = arrival || jumped;
			arrival = false;
			return cut;
		}

		// Whether the last picture's answer was an arrival's, which is no fault however often a player travels
		bool Expected() const { return expected; }

		float from[3]{}, to[3]{};  // the last jump

	private:
		bool arrival = true, menu = false, known = false, cut = false, expected = false;
		float at[3]{};
	};

	// Counts what the upscaler was really told, not what somebody meant to tell it
	class Count
	{
	public:
		static constexpr uint32_t kWindow = 1000, kFine = 2;

		// Once for every picture handed to DLSS or FSR. True: a thousand are full, and in more of them than two it had to forget
		// though nobody had arrived anywhere; Over() says how many. Said for the 1st, 2nd, 4th, 8th ... such thousand, not for each
		bool Told(bool a_forget, bool a_expected)
		{
			++pictures;
			forgotten += a_forget;
			window += a_forget && !a_expected;
			if (++filled < kWindow)
				return false;
			over = window;
			filled = window = 0;
			if (over <= kFine)
				return false;
			++bad;
			return (bad & (bad - 1)) == 0;
		}

		uint32_t Over() const { return over; }
		uint32_t Bad() const { return bad; }

		uint32_t pictures = 0, forgotten = 0;  // since the start

	private:
		uint32_t filled = 0, window = 0, over = 0, bad = 0;
	};
}
