// Dovakarn (GPL-3.0, 2026-12-23): tries the reflection picture's pace without the game. Built and run by itself:
//   cl /nologo /std:c++20 /EHsc /W4 /I src tools\dovakarn-tests\reflection-pace.cpp /Fe:reflection-pace.exe
// Exit code 0: all held. reflection-pace.py builds it, runs it, and then plants faults that it has to find.

#include "Dovakarn/ReflectionPace.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <string>

using DovakarnReflections::Pace;

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const std::string& a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what.c_str());
		}
	}

	// Skyrim's side of it: two calls a frame (side n, side 5 - n, the second is the last), six while its menu is open
	struct Game
	{
		Pace pace{};
		double now = 100.0;
		float x = 0, y = 0, z = 0;
		uint32_t turn = 0;
		std::array<double, 6> drawnAt{};
		uint32_t twice = 0;  // sides drawn two times in one frame

		uint32_t Frame(double a_seconds, float a_rate, bool a_six = false)
		{
			now += a_seconds;
			uint32_t all = 0;
			const uint32_t calls = a_six ? 6 : 2;
			for (uint32_t i = 0; i < calls; ++i) {
				const uint32_t side = a_six ? i : i ? 5 - turn : turn;
				// The picture's camera stands where the eye is; the clock runs on between the two calls
				const uint32_t got = pace.Call(1u << side, i + 1 == calls, now + i * 1e-5, x, y, z, a_rate);
				twice += std::popcount(all & got);
				all |= got;
			}
			turn = (turn + 1) % 3;
			for (uint32_t s = 0; s < 6; ++s)
				if (all >> s & 1)
					drawnAt[s] = now;
			return all;
		}
		double Oldest() const { return now - *std::ranges::min_element(drawnAt); }
	};
	uint32_t Fill(Game& a_game, double a_seconds, float a_rate)
	{
		uint32_t all = 0;
		for (int i = 0; i < 3; ++i)
			all |= a_game.Frame(a_seconds, a_rate);
		return all;
	}

	void Off()
	{
		Pace p;
		bool same = true;
		for (uint32_t i = 0; i < 100; ++i)
			same &= p.Call(1u << i % 6, i % 2, i * 0.01, 0, 0, 0, 0.0f) == 1u << i % 6;
		Check(same, "off: every call gets what Skyrim asked for");
		Check(p.Call(4, false, 1, 0, 0, 0, -3.0f) == 4 && p.Call(4, true, 1, 0, 0, 0, std::nanf("")) == 4, "a nonsense switch is off");
	}

	void Steady()
	{
		for (const double fps : { 24.0, 25.0, 40.0, 60.0, 90.0, 144.0, 240.0 })
			for (const float rate : { 12.0f, 24.0f, 60.0f }) {
				Game g;
				const std::string at = " at " + std::to_string(int(fps)) + " frames and " + std::to_string(int(rate)) + " sides a second";
				Check(Fill(g, 1 / fps, rate) == 63, "all six sides stand after three frames" + at);
				int drawn = 0, most = 0;
				double oldest = 0;
				const int frames = static_cast<int>(fps * 20);
				for (int i = 0; i < frames; ++i) {
					const int n = std::popcount(g.Frame(1 / fps, rate));
					drawn += n;
					most = std::max(most, n);
					oldest = std::max(oldest, g.Oldest());
				}
				const double want = std::min<double>(rate, 2 * fps) * 20;
				Check(std::abs(drawn - want) <= want * 0.02 + 2, "the pace is kept" + at + ": " + std::to_string(drawn) + " of " + std::to_string(want));
				Check(most <= 2, "never more than two in a frame" + at);
				Check(oldest <= 6 / std::min<double>(rate, 2 * fps) + 2 / fps, "no side is left behind" + at + ": " + std::to_string(oldest));
				Check(g.twice == 0, "no side twice in a frame" + at);
			}
	}

	void SlowPc()
	{
		Game g;
		Fill(g, 0.1, 60);
		bool two = true;
		for (int i = 0; i < 50; ++i)
			two &= std::popcount(g.Frame(0.1, 60)) == 2;
		Check(two, "10 frames a second: two a frame, as Skyrim itself does, no more");
		int burst = 0;
		g.Frame(0.45, 60);  // one long frame, shorter than a gap
		for (int i = 0; i < 6; ++i)
			burst += std::popcount(g.Frame(0.001, 60));
		Check(burst <= 1, "a long frame is not paid back afterwards");
	}

	void Anew()
	{
		Game g;
		for (int i = 0; i < 500; ++i)
			g.Frame(1.0 / 200, 24);
		g.now += 30;  // indoors
		Check(Fill(g, 1.0 / 200, 24) == 63, "back outside: all six within three frames");
		for (int i = 0; i < 100; ++i)
			g.Frame(1.0 / 200, 24);
		g.x += 50000;
		Check(Fill(g, 1.0 / 200, 24) == 63, "after a teleport: all six within three frames");
		int walking = 0;
		for (int i = 0; i < 400; ++i) {
			g.x += 8;  // 1,600 units a second, twice a gallop
			walking += std::popcount(g.Frame(1.0 / 200, 24));
		}
		Check(walking >= 46 && walking <= 50, "a ride is not a teleport: " + std::to_string(walking) + " sides in two seconds");
		g.x = std::nanf("");
		Check(std::popcount(g.Frame(1.0 / 200, 24)) == 2, "a position that is no number: drawn as Skyrim does");
		Game back;
		Fill(back, 1.0 / 60, 24);
		back.now -= 50;  // a clock that went back
		Check(Fill(back, 1.0 / 60, 24) == 63, "a clock that goes back starts anew");
	}

	void Menu()
	{
		Game g;
		for (int i = 0; i < 77; ++i)
			g.Frame(1.0 / 60, 24);
		for (int i = 0; i < 20; ++i)
			Check(g.Frame(1.0 / 60, 24, true) == 63, "six calls: the whole picture in that frame");
		Check(g.twice == 0, "six calls: no side twice");
		int after = 0;
		for (int i = 0; i < 120; ++i)
			after += std::popcount(g.Frame(1.0 / 60, 24));
		Check(after >= 46 && after <= 50, "and back to the pace after it: " + std::to_string(after));
		for (int before = 0; before < 40; ++before) {  // whatever side is next when the menu opens
			Game open;
			for (int i = 0; i < before; ++i)
				open.Frame(1.0 / 60, 24);
			open.x += 50000;  // and with sides due in that very frame
			Check(open.Frame(1.0 / 60, 24, true) == 63 && open.twice == 0, "six calls after " + std::to_string(before) + " frames: every side once");
		}
	}

	void OneCall()
	{
		Pace p;
		int drawn = 0;
		for (int i = 0; i < 603; ++i)
			drawn += std::popcount(p.Call(1, true, i / 60.0, 0, 0, 0, 24));
		Check(drawn >= 244 && drawn <= 248, "a camera called once a frame keeps the pace too: " + std::to_string(drawn));
	}

	void Uneven()
	{
		std::mt19937 dice(7);
		std::uniform_real_distribution<double> frame(0.004, 0.040);
		Game g;
		Fill(g, 0.02, 24);
		const double from = g.now;
		int drawn = 0;
		double oldest = 0;
		for (int i = 0; i < 20000; ++i) {
			drawn += std::popcount(g.Frame(frame(dice), 24));
			oldest = std::max(oldest, g.Oldest());
		}
		const double want = (g.now - from) * 24;
		Check(std::abs(drawn - want) <= want * 0.01 + 2, "uneven frames keep the pace: " + std::to_string(drawn) + " of " + std::to_string(want));
		Check(oldest <= 0.25 + 0.08, "uneven frames leave no side behind: " + std::to_string(oldest));
	}

	void Switched()
	{
		Game g;
		for (int i = 0; i < 50; ++i)
			g.Frame(1.0 / 60, 0);
		Check(Fill(g, 1.0 / 60, 24) == 63, "switched on in the game: starts with the whole picture");
		for (int i = 0; i < 50; ++i)
			g.Frame(1.0 / 60, 24);
		bool two = true;
		for (int i = 0; i < 50; ++i)
			two &= std::popcount(g.Frame(1.0 / 60, 0)) == 2;
		Check(two, "switched off in the game: two a frame again");
	}
}

int main()
{
	Off();
	Steady();
	SlowPc();
	Anew();
	Menu();
	OneCall();
	Uneven();
	Switched();
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
