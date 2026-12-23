// Dovakarn (GPL-3.0, 2026-12-23): tries the rule that says when DLSS may draw, without the game. Built and run by itself:
//   cl /nologo /std:c++20 /DNOMINMAX /EHsc /W4 /WX /I src tools\dovakarn-tests\settle.cpp /Fe:settle.exe
// Exit code 0: all held.

#include "Dovakarn/Settle.h"

#include <cstdio>

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const char* a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what);
		}
	}

	struct Game
	{
		DovakarnSettle::Settle settle;
		double now = 1000.0, minimum = 5.0;
		bool Frame(double a_ms, bool a_menu = false) { return settle.Frame(now += a_ms / 1000.0, a_menu, minimum); }
		// Frames of this length for so many seconds: how many seconds of them DLSS had to wait
		double Run(double a_seconds, double a_ms, bool a_menu = false)
		{
			double waited = 0.0;
			for (const double end = now + a_seconds; now < end;)
				waited += Frame(a_ms, a_menu) ? a_ms / 1000.0 : 0.0;
			return waited;
		}
	};
	bool Near(double a_value, double a_wanted, double a_within) { return a_value > a_wanted - a_within && a_value < a_wanted + a_within; }
}

int main()
{
	{
		Game g;
		Check(g.settle.Waiting(), "before the first frame DLSS waits");
		Check(g.Frame(16), "and in the first frame");
		Check(Near(g.Run(60, 16, true), 60, 0.1), "it waits as long as the main menu is up");
		Check(Near(g.Run(20, 16), 5, 0.1), "five seconds after the menu it may draw");
		Check(!g.settle.Waiting(), "and goes on drawing");
		Check(g.Run(600, 16) == 0.0, "for as long as nothing happens");
	}
	{
		// The game of 16:39: 11 s of fine frames in the start world, one frame of 15.6 s, then the new world. Windows reset the
		// card about 6 s after the arrival, so it stood from 2 to 3 s after it: that is what must be behind us
		Game g;
		g.Run(30, 16, true);
		g.Run(11, 12);
		Check(!g.settle.Waiting(), "the start world settles");
		Check(g.Frame(15600), "the very frame of a load waits, with no menu seen at all");
		for (int i = 0; i < 6; ++i)
			g.Run(0.4, 20), g.Frame(300);  // 4 s of hitches while the new place is made ready
		Check(g.settle.Waiting(), "it waits while the hitches go on");
		Check(Near(g.Run(20, 20), 2, 0.8), "and two seconds more");
		Check(!g.settle.Waiting(), "then it may draw");
	}
	{
		Game g;
		g.Run(20, 16);
		Check(g.Frame(16, true), "a loading screen that lasts one short frame counts");
		Check(Near(g.Run(20, 16), 5, 0.1), "five seconds after it too");
		Check(g.Run(0.3, 300) == 0.0 && !g.settle.Waiting(), "a hitch of 0.3 s in play is no arrival");
		Check(g.Frame(1200), "a frame of more than a second is");
	}
	{
		Game g;
		Check(Near(g.Run(60, 90), 5, 0.3), "a PC that always runs at 11 frames a second does not wait longer");
	}
	{
		Game g;
		double waited = 0.0;
		for (int i = 0; i < 60; ++i)
			waited += g.Run(0.9, 16), waited += g.Frame(400) ? 0.4 : 0.0;
		Check(Near(waited, 30, 1.5), "a game that never gets calm waits 30 seconds and no longer");
	}
	{
		Game g;
		g.minimum = 0.0;
		g.Run(5, 16, true);
		Check(!g.Frame(16), "SettleSeconds=0: only the loading screen itself");
		Check(Near(g.Run(1, 16, true), 1, 0.1) && !g.Frame(16), "again and again");
	}
	{
		Game g;
		g.minimum = 60.0;
		Check(Near(g.Run(100, 16), 60, 0.1), "SettleSeconds longer than the latest is still kept");
	}
	{
		Game g;
		g.Frame(16);
		g.Run(10, 10);
		const double at = g.now;
		g.Frame(16, true);
		g.Run(3, 10);
		Check(Near(g.settle.SinceArrival(g.now), g.now - at, 0.1), "the time since the arrival is counted from the last frame of the loading screen");
	}
	std::printf("%d checks, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
