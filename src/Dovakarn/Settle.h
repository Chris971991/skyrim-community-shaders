#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): when DLSS may draw. No game code in it, so tools/dovakarn-tests/settle.cpp runs it as it is.
//
// Twice on 2026-12-23 Windows reset the graphics card (nvlddmkm 153) in a game that had DLSS on when it first arrived in the
// world: two to three seconds after the arrival, while everything new was still being loaded and made ready by the driver. With
// DLSS off at that moment and switched on later, and with every arrival after that, it never happened. What in the card or the
// driver stops is not known. So DLSS never works in the main menu, in a loading screen, or while the game still settles after
// one: the frame is drawn at its full size with Skyrim's own smoothing (TAA) until then, and DLSS is made anew for the new place.
//
// Settled: SettleSeconds after the arrival, and two seconds without a hitch. At the latest after kLatest, however rough it runs.

#include <algorithm>

namespace DovakarnSettle
{
	class Settle
	{
	public:
		static constexpr double kGap = 1.0;       // a frame this long was a load, whatever the menus say
		static constexpr double kCalm = 2.0;      // seconds without a hitch
		static constexpr double kLatest = 30.0;   // and never longer than this after the arrival

		// Once a frame, before anything of it is drawn. a_now: a clock in seconds; a_menu: the main menu or a loading screen is
		// open; a_minimum: SettleSeconds. True: DLSS has to wait
		bool Frame(double a_now, bool a_menu, double a_minimum)
		{
			const double frame = started ? a_now - last : 0.0;
			last = a_now;
			anew = !started || a_menu || frame >= kGap;
			if (anew) {
				started = true;
				waiting = true;
				arrived = calmSince = a_now;
				average = 0.0;
				return true;
			}
			if (!waiting)
				return false;

			// A hitch is a frame far longer than the ones before it: a PC that always runs at 15 frames a second is calm too
			if (average > 0.0 && frame > std::max(0.08, average * 3.0))
				calmSince = a_now;
			average = average > 0.0 ? average * 0.95 + frame * 0.05 : frame;

			const double since = a_now - arrived;
			if ((since >= a_minimum && a_now - calmSince >= std::min(kCalm, a_minimum)) || since >= std::max(kLatest, a_minimum))
				waiting = false;
			return waiting;
		}

		bool Waiting() const { return waiting; }
		bool Anew() const { return anew; }  // the last Frame() was itself an arrival: a menu, or a frame as long as a load
		double SinceArrival(double a_now) const { return a_now - arrived; }

	private:
		bool started = false, anew = true;
		bool waiting = true;
		double last = 0.0, arrived = 0.0, calmSince = 0.0;
		double average = 0.0;
	};
}
