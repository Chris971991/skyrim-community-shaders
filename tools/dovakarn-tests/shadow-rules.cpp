// Dovakarn (GPL-3.0, 2026-12-23): tries the kept shadows' rules without the game. Built and run by itself:
//   cl /nologo /std:c++20 /DNOMINMAX /EHsc /W4 /I src tools\dovakarn-tests\shadow-rules.cpp /Fe:shadow-rules.exe
// in an empty folder: it writes its own Data\SKSE\Plugins\*.ini there. Exit code 0: all held.

#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "Dovakarn/ShadowRules.h"
#include "DovakarnShadows.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace DovakarnShadows;
using Rules::V3;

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
	void Write(const char* a_path, const std::string& a_text)
	{
		std::filesystem::create_directories(std::filesystem::path(a_path).parent_path());
		if (a_text.empty()) {
			std::filesystem::remove(a_path);
			return;
		}
		std::ofstream(a_path, std::ios::binary) << a_text;
	}
	bool AllOff()
	{
		const auto& s = settings;
		return !s.keptShadows && !s.farCascadeCache && !s.farCascadeSkipEarly && !s.farCascadeSkipObjects && !s.farCascadeTurnWait && !s.sunGatherFirst && !s.leafShadows && !s.prePassSorted && !s.skylightingEven && s.farCascadeEvery == 1 && s.farCascadeMinTexels == 0 && !s.farCascadeCacheTrees && !s.farCascadeTrunks && s.farCascadeFrom == 0 && s.farCascadeRoom == 0 && s.localShadowEvery == 1 && s.localShadowStillEvery == 1 && s.skylightingEvery == 1;
	}
	bool TheSet()
	{
		const auto& s = settings;
		return s.keptShadows && s.farCascadeCache && s.farCascadeSkipEarly && s.farCascadeSkipObjects && s.farCascadeTurnWait && !s.sunGatherFirst && !s.leafShadows && !s.prePassSorted && !s.skylightingEven && s.farCascadeEvery == 1 && s.farCascadeMinTexels == 2 && !s.farCascadeCacheTrees && s.farCascadeTrunks && s.farCascadeFrom == 1900 && s.farCascadeRoom == 64 && s.localShadowEvery == 1 && s.localShadowStillEvery == 8 && s.skylightingEvery == 4;
	}
	void Files(const std::string& a_own, const std::string& a_server)
	{
		Write(kIniPath, a_own);
		Write(kServerIniPath, a_server);
		Load();
	}

	// ---- who decides what is on ----
	void Switches()
	{
		const std::string launcher = "[Perf]\r\nParticleLightShaderGate=1\r\nPrefetchNextPass=1\r\nProfilerOnlyWhenVisible=1\r\nPrefetchPassObjects=1\r\nGrassCollisionCache=1\r\n";
		const std::string rowOff = "[Perf]\r\nParticleLightShaderGate=0\r\nPrefetchNextPass=0\r\nProfilerOnlyWhenVisible=0\r\nPrefetchPassObjects=0\r\nGrassCollisionCache=0\r\n";
		const std::string on = "[Perf]\r\nKeptShadows=1\r\n", off = "[Perf]\r\nKeptShadows=0\r\nFarCascadeCache=1\r\nFarCascadeEvery=2\r\n";

		Files("", "");
		Check(AllOff(), "no files at all: off");
		Files(launcher, "");
		Check(AllOff(), "a player's file, no server's file (an older server): off");
		Files(launcher, off);
		Check(AllOff(), "the server's file says KeptShadows=0: off, whatever else it names");
		Files(launcher, on);
		Check(TheSet(), "the server's file turns the set on");
		Files("", on);
		Check(TheSet(), "a player without a file of their own gets it too");
		Files(rowOff, on);
		Check(AllOff(), "Faster rendering off in the launcher: off");
		Files(rowOff + "KeptShadows=1\r\n", on);
		Check(TheSet(), "... unless the player's own file asks for it by name");
		Files(launcher + "KeptShadows=0\r\n", on);
		Check(AllOff(), "the player's own KeptShadows=0 wins");
		Files(launcher + "KeptShadows=1\r\n", off);
		Check(AllOff(), "a player cannot turn on what the server has off");
		Files(launcher + "FarCascadeCache=1\r\nFarCascadeEvery=3\r\n", off);
		Check(settings.farCascadeCache && settings.farCascadeEvery == 3 && !settings.keptShadows, "a switch named in the player's own file works without the server (the trial tool)");
		Files(launcher + "FarCascadeCache=0\r\n", on);
		Check(!settings.farCascadeCache && settings.skylightingEvery == 4, "... and wins over the set");
		Files(launcher, on + "FarCascadeEvery=2\r\nLocalShadowStillEvery=1\r\n");
		Check(settings.farCascadeCache && settings.farCascadeEvery == 2 && settings.localShadowStillEvery == 1 && settings.skylightingEvery == 4, "one part taken out of the set in the server's file");
		Files(launcher, on + "FarCascadeEvery=99\r\nLocalShadowStillEvery=-3\r\nFarCascadeMinTexels=500\r\nFarCascadeCacheSeconds=0\r\n");
		Check(settings.farCascadeEvery == 4 && settings.localShadowStillEvery == 1 && settings.farCascadeMinTexels == 0 && settings.farCascadeCacheSeconds == 4, "nonsense stays in bounds");
		Files(launcher, on + "FarCascadeFrom=0\r\nFarCascadeRoom=0\r\nFarCascadeTrunks=0\r\nFarCascadeCacheTrees=1\r\n");
		Check(settings.farCascadeCache && settings.farCascadeFrom == 0 && settings.farCascadeRoom == 0 && !settings.farCascadeTrunks && settings.farCascadeCacheTrees, "each of the newer parts by its own key");
		Files(launcher, on + "FarCascadeFrom=-5\r\nFarCascadeRoom=9000\r\n");
		Check(settings.farCascadeFrom == 0 && settings.farCascadeRoom == 0, "nonsense there: as if off");
		Files(launcher + "ShadowStats=2\r\nShadowVerify=60\r\n", on);
		Check(settings.shadowStats && settings.shadowCasters && settings.shadowVerify == 60, "the measuring aids are read from the player's own file");
		Files(launcher, on + "ShadowStats=1\r\nShadowVerify=60\r\n");
		Check(!settings.shadowStats && settings.shadowVerify == 0, "... and never from the server's");
		// SunGatherFirst stands by itself
		Files(launcher, off + "SunGatherFirst=1\r\n");
		Check(settings.sunGatherFirst && !settings.keptShadows && !settings.farCascadeSkipObjects, "SunGatherFirst needs no kept shadows");
		Files(rowOff, off + "SunGatherFirst=1\r\n");
		Check(!settings.sunGatherFirst, "... goes with Faster rendering");
		Files(rowOff + "SunGatherFirst=1\r\n", off);
		Check(settings.sunGatherFirst, "... unless the player's own file names it");
		Files(launcher + "SunGatherFirst=0\r\n", off + "SunGatherFirst=1\r\n");
		Check(!settings.sunGatherFirst, "... which wins either way");
		Files(launcher, off + "LeafShadows=1\r\n");
		Check(settings.leafShadows && !settings.keptShadows && !settings.sunGatherFirst, "LeafShadows stands by itself too");
		Files(rowOff, off + "LeafShadows=1\r\n");
		Check(!settings.leafShadows, "... and goes with Faster rendering");
		Files(launcher, off + "PrePassSorted=1\r\n");
		Check(settings.prePassSorted && !settings.keptShadows && !settings.leafShadows, "PrePassSorted stands by itself too");
		Files(rowOff, off + "PrePassSorted=1\r\n");
		Check(!settings.prePassSorted, "... and goes with Faster rendering");
		// SkylightingEvery is one of the set, and counts without it when the server's file names it
		Files(launcher, off + "SkylightingEvery=4\r\nSkylightingEven=1\r\n");
		Check(settings.skylightingEvery == 4 && settings.skylightingEven && !settings.keptShadows && !settings.farCascadeCache, "the height map's pace needs no kept shadows");
		Files(rowOff, off + "SkylightingEvery=4\r\nSkylightingEven=1\r\n");
		Check(AllOff(), "... goes with Faster rendering");
		Files(rowOff + "KeptShadows=1\r\n", on + "SkylightingEvery=2\r\n");
		Check(settings.skylightingEvery == 2, "... unless the player asks for the set by name: then the server's value");
		Files(launcher + "SkylightingEvery=1\r\n", on + "SkylightingEvery=4\r\n");
		Check(settings.skylightingEvery == 1 && settings.farCascadeCache, "... and the player's own value wins");
		Files(launcher, off + "SkylightingEvery=40\r\n");
		Check(settings.skylightingEvery == 8, "nonsense stays in bounds here too");
		Files(launcher, off + "SkylightingEvery=0\r\n");
		Check(settings.skylightingEvery == 1, "... at the low end as well");
	}

	void Reading()
	{
		Files("[Perf]\r\nFarCascadeCache=0\r\n", "");
		const auto poll = [] {
			bool any = false;
			for (int i = 0; i < 30; ++i)
				any |= Poll();
			return any;
		};
		Check(!poll(), "the first look only learns the files");
		Check(!poll(), "nothing changed: nothing is read again");
		Write(kServerIniPath, "[Perf]\r\nKeptShadows=1\r\n");
		Check(poll() && settings.keptShadows && settings.skylightingEvery == 4, "a server's file that arrives is read");
		std::filesystem::remove(kServerIniPath);
		Check(poll() && !settings.keptShadows && settings.skylightingEvery == 1, "one that goes too");
		Check(!poll(), "and then all is quiet");
	}

	// ---- a view that turns ----
	// a_life: how many frames an image can be shown after the one it is made in, for each frame of the run
	struct Turning
	{
		int images = 0, unseen = 0, shown = 0, plain = 0;
	};
	template <class Life>
	Turning Turn(int a_frames, Life a_life)
	{
		Rules::Patience p;
		Turning t;
		int madeAt = -1;
		bool showed = false;
		for (int f = 0; f < a_frames; ++f) {
			if (p.Plain()) {
				t.plain++;
				continue;
			}
			if (madeAt >= 0 && f - madeAt > a_life(madeAt)) {
				t.unseen += !showed;
				madeAt = -1;
				if (p.Left() && p.Plain()) {
					t.plain++;
					continue;
				}
			}
			if (madeAt < 0) {
				p.Made();
				t.images++;
				madeAt = f;
				showed = false;
			} else {
				p.Shown();
				t.shown++;
				showed = true;
			}
		}
		return t;
	}
	void Views()
	{
		const auto still = Turn(600, [](int) { return 1000; });
		Check(still.images == 1 && still.shown == 599 && still.plain == 0, "a view that stands still: one image, shown every frame");
		const auto fast = Turn(600, [](int) { return 0; });
		Check(fast.images < 45 && fast.shown == 0 && fast.plain > 550, "a view that turns fast: hardly any images nobody sees (" + std::to_string(fast.images) + " in 600 frames)");
		const auto slow = Turn(600, [](int) { return 1; });
		Check(slow.plain == 0 && slow.shown == 300, "an image that is shown once is worth making");
		const auto stops = Turn(600, [](int f) { return f < 300 ? 0 : 1000; });
		Check(stops.shown >= 300 - 1 - static_cast<int>(Rules::Patience::kLongest), "the turn is over: the image is back within 16 frames (" + std::to_string(stops.shown) + " of 300 shown)");
		const auto twice = Turn(100, [](int f) { return f < 30 ? 0 : f < 60 ? 20 : 0; });
		Check(twice.shown > 0 && twice.plain > 40, "it waits again when the view turns again");
	}

	// ---- what stands still, and where keeping it pays ----
	void Paying()
	{
		using Rules::StandsStill;
		Check(StandsStill(false, false, false, false), "a house stands still, whatever the switches say");
		Check(!StandsStill(true, true, false, true) && !StandsStill(true, true, false, false), "leaves are drawn every frame, trunks kept or not");
		Check(!StandsStill(false, true, false, true), "so is what sways and is no tree to the game");
		Check(StandsStill(true, false, false, true), "a trunk is kept while its leaves move");
		Check(!StandsStill(true, false, false, false), "... not with FarCascadeTrunks=0");
		Check(StandsStill(true, true, true, false) && StandsStill(true, false, true, false), "FarCascadeCacheTrees=1 in no wind: all of a tree");

		using Rules::Worth;
		constexpr uint32_t epic = 8192;
		const uint32_t from = Worth::From(1900, epic);
		Check(from == 1900 && Worth::From(1900, 4096) == 475 && Worth::From(1900, 1024) == Worth::kLeast, "from how many: by the map's texels, never below the least");
		Check(Worth::From(0, epic) == 0 && Worth::From(-1, epic) == 0, "0: no line at all");
		// the places of 23/12/2026 and whether keeping paid there
		const struct
		{
			const char* what;
			uint32_t still;
			bool pays;
		} places[] = { { "the woods", 771, false }, { "Markarth", 1505, false }, { "Solitude's forge", 2048, true }, { "Whiterun's gate", 2537, true }, { "Whiterun", 3363, true }, { "Windhelm's forge", 5171, true } };
		for (const auto& p : places) {
			Worth w;
			Check(!w.Keep(from) && w.Look(), std::string(p.what) + ": the first frame counts");
			w.Counted(p.still, from);
			Check(w.Keep(from) == p.pays, std::string(p.what) + ": " + (p.pays ? "kept" : "not kept"));
			Check(w.Last() == p.still, std::string(p.what) + ": the count is told");
		}
		Worth w;
		Check(w.Keep(0), "no line: kept before anything is counted");
		w.Counted(from - 1, from);
		Check(!w.Keep(from), "one too few: not begun");
		w.Counted(from, from);
		Check(w.Keep(from), "enough: begun");
		w.Counted(from - from / 8, from);
		Check(w.Keep(from), "a little below: goes on");
		w.Counted(from - from / 8 - 1, from);
		Check(!w.Keep(from), "an eighth below: ended");
		w.Counted(from - 1, from);
		Check(!w.Keep(from), "and not begun again before the line");
		// a view on the line, a little more and a little less in turn
		int flips = 0;
		bool was = w.Keep(from);
		for (int i = 0; i < 1000; ++i) {
			w.Counted(from + (i % 2 ? 90 : -90), from);
			flips += std::exchange(was, w.Keep(from)) != w.Keep(from);
		}
		Check(flips == 1, "a view on the line makes up its mind once (" + std::to_string(flips) + ")");
		int looks = 0;
		w.Counted(10, from);
		for (int f = 0; f < 610; ++f)
			if (w.Look()) {
				++looks;
				w.Counted(10, from);
			}
		Check(looks == 10, "while it does not pay: one count in " + std::to_string(Worth::kLook) + " frames (" + std::to_string(looks) + " in 610)");
		w.Counted(5000, from);
		w.Forget();
		Check(!w.Keep(from) && w.Look(), "new settings: counted at once");
	}

	// ---- how fast things go ----
	struct Run
	{
		int keeps = 0, draws = 0;
		float worst = 0;  // how far the thing was from its image on a kept frame
	};
	// a_speed units a second at a_fps, the schedule of FarCascadeEvery=a_every, for five seconds.
	Run Walk(float a_speed, float a_fps, uint32_t a_every, float a_stopAfter = 1e9f)
	{
		Rules::MoverWatch w;
		Run r{};
		int key = 0;
		uint32_t inRow = 0;
		float drawnAt = 0;
		const float x0 = 50000.0f;
		for (int f = 1; f < static_cast<int>(a_fps * 5); ++f) {
			const double t = f / static_cast<double>(a_fps);
			const float x = x0 + a_speed * std::min(static_cast<float>(t), a_stopAfter);
			const bool may = f % a_every != 0 && inRow + 1 < a_every && w.MayKeep(t);
			if (may) {
				++inRow;
				++r.keeps;
				r.worst = std::max(r.worst, x - drawnAt);
				continue;
			}
			inRow = 0;
			++r.draws;
			w.BeginDraw(t);
			w.See(&key, { x, 0, 0 });
			w.See(&key, { x, 0, 0 });  // two passes of one shape
			drawnAt = x;
		}
		return r;
	}

	void Movers()
	{
		const float bias = 23.0f;  // units a far caster may be off before it shades itself (100 steps of a 16 bit depth over 15,300 units)
		const struct
		{
			const char* what;
			float speed, fps;
			bool keeps;
		} cases[] = {
			{ "someone standing, 60 FPS", 0, 60, true },
			{ "someone walking, 30 FPS", 90, 30, true },
			{ "someone running, 99 FPS", 400, 99, true },
			{ "someone running, 60 FPS", 400, 60, true },
			{ "someone running, 30 FPS", 400, 30, false },
			{ "a sprint, 60 FPS", 600, 60, false },
			{ "a horse at a gallop, 60 FPS", 900, 60, false },
			{ "a horse at a gallop, 144 FPS", 900, 144, true },
			{ "a dragon, 99 FPS", 2500, 99, false },
		};
		for (const auto& c : cases)
			for (uint32_t every = 2; every <= 4; ++every) {
				const auto r = Walk(c.speed, c.fps, every);
				Check(r.worst <= Rules::MoverWatch::kMaxLag * 1.05f, std::string(c.what) + ": its shadow trailed by " + std::to_string(r.worst) + " units at every " + std::to_string(every));
				Check(r.worst < bias, std::string(c.what) + ": wears its own old shadow");
				if (every == 2)
					Check(c.keeps ? r.keeps > r.draws / 2 : r.keeps == 0, std::string(c.what) + ": kept " + std::to_string(r.keeps) + " of " + std::to_string(r.keeps + r.draws));
			}
		const auto stops = Walk(900, 60, 2, 2.0f);
		Check(stops.keeps > 60, "kept again once it stands");

		Rules::MoverWatch w;
		int a = 0, b = 0;
		Check(!w.MayKeep(1), "nothing drawn yet: not kept");
		w.BeginDraw(1.0);
		w.See(&a, {});
		Check(!w.MayKeep(1.01), "one draw: no speed known, not kept");
		w.BeginDraw(1.01);
		w.See(&a, {});
		w.See(&b, { 9000, 0, 0 });
		Check(w.MayKeep(1.02), "a newcomer has no speed yet");
		w.BeginDraw(1.02);
		w.See(&a, {});
		w.See(&b, { 9100, 0, 0 });
		Check(!w.MayKeep(1.03), "... at the next draw it has");
		w.BeginDraw(3.0);
		w.See(&a, {});
		Check(!w.MayKeep(3.01), "a long gap between two draws says nothing: drawn");
		w.BeginDraw(3.01);
		w.See(&a, {});
		Check(w.MayKeep(3.02), "and then it goes on");
		w.Forget();
		Check(!w.MayKeep(3.03), "forgotten: not kept");
		// more shapes than there is room for
		std::vector<int> many(5000);
		for (int turn = 0; turn < 2; ++turn) {
			w.BeginDraw(4.0 + turn * 0.01);
			for (auto& m : many)
				w.See(&m, {});
		}
		Check(!w.MayKeep(4.02), "a table that is full: not kept");
		for (int turn = 0; turn < 2; ++turn) {
			w.BeginDraw(4.1 + turn * 0.01);
			for (int i = 0; i < 2500; ++i)
				w.See(&many[i], {});
		}
		Check(w.MayKeep(4.12), "2500 still ones are fine");
	}

	// ---- does the frozen box hold the ground this frame wants? ----
	V3 Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
	V3 Unit(const V3& a) { return Rules::Scale(a, 1.0f / Rules::Length(a)); }
	struct Frame
	{
		V3 forward, right, up, at;
	};
	Frame Look(const V3& a_sun, const V3& a_at)
	{
		Frame f;
		f.forward = Unit(a_sun);
		f.right = Unit(Cross(f.forward, { 0, 0, 1 }));  // the engine's: a fixed world up, never turned with the view
		f.up = Cross(f.right, f.forward);
		f.at = a_at;
		return f;
	}

	void Ground()
	{
		std::mt19937 rng(20261223);
		const auto r = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
		int held = 0, refused = 0, rolled = 0;
		float worst = 0;
		for (int n = 0; n < 200000; ++n) {
			const V3 sun0 = Unit({ r(-1, 1), r(-1, 1), r(-1.0f, -0.15f) });
			const float turn = r(0, 1) < 0.5f ? 0.0f : r(0, 0.3f) * 0.01745329f;
			const V3 sun = Unit(Rules::Sub(sun0, Rules::Scale({ r(-1, 1), r(-1, 1), r(-1, 1) }, -turn * 0.6f)));
			const float half = r(1500, 11000), far_ = r(14000, 18000);
			const Rules::Box now{ -half * r(0.3f, 1), half * r(0.3f, 1), half * r(0.3f, 1), -half * r(0.3f, 1), 10, far_ };
			Rules::Box frozen{ -half, half, half, -half, 10, far_ };
			const float grow = 1.15f, c = (frozen.front + frozen.back) / 2, h = (frozen.back - frozen.front) / 2 * grow;
			frozen = { -half * grow, half * grow, half * grow, -half * grow, c - h, c + h };
			const float reach = r(0, 1) < 0.5f ? 300.0f : 3000.0f;
			const V3 at0{ r(-90000, 90000), r(-90000, 90000), r(-9000, 9000) }, move{ r(-reach, reach), r(-reach, reach), r(-reach, reach) };
			const Frame a = Look(sun0, at0), b = Look(sun, { at0.x + move.x, at0.y + move.y, at0.z + move.z });
			const auto square = [](const V3& v) { return Rules::Dot(v, v); };
			const float turned = 2 * std::asin(std::min(1.0f, std::sqrt((square(Rules::Sub(a.right, b.right)) + square(Rules::Sub(a.up, b.up)) + square(Rules::Sub(a.forward, b.forward))) / 8)));
			if (turned > 0.25f * 0.01745329f) {  // FarCascadeSunDegrees: drawn again without asking
				++rolled;
				continue;
			}
			if (!Rules::Contained(now, frozen, move, sun0, turned)) {
				++refused;
				continue;
			}
			++held;
			// the eight corners of what this frame wants, seen from the frozen camera
			for (int k = 0; k < 8; ++k) {
				const float x = k & 1 ? now.left : now.right, y = k & 2 ? now.top : now.bottom, z = k & 4 ? now.front : now.back;
				const V3 p{ b.at.x + b.right.x * x + b.up.x * y + b.forward.x * z, b.at.y + b.right.y * x + b.up.y * y + b.forward.y * z, b.at.z + b.right.z * x + b.up.z * y + b.forward.z * z };
				const V3 d = Rules::Sub(p, a.at);
				const float px = Rules::Dot(d, a.right), py = Rules::Dot(d, a.up), pz = Rules::Dot(d, a.forward);
				const float out = std::max({ frozen.left - px, px - frozen.right, frozen.bottom - py, py - frozen.top, frozen.front - pz, pz - frozen.back });
				worst = std::max(worst, out);
			}
		}
		// (a unit of the world is 1.4 cm; floats at 90,000 are good to a hundredth)
		Check(worst <= 1.0f, "ground outside the frozen box although it was said to hold it: by " + std::to_string(worst) + " units");
		Check(held > 20000 && refused > 20000, "both answers were tried: held " + std::to_string(held) + ", refused " + std::to_string(refused) + ", turned too far " + std::to_string(rolled));
	}

	// ---- comparing two images ----
	void Images()
	{
		const uint32_t w = 64, h = 32;
		const size_t pitchA = w * 2 + 16, pitchB = w * 2;
		std::vector<std::byte> a(pitchA * h), b(pitchB * h);
		const auto at = [](std::vector<std::byte>& v, size_t pitch, uint32_t x, uint32_t y) -> uint16_t& { return reinterpret_cast<uint16_t*>(v.data() + pitch * y)[x]; };
		for (uint32_t y = 0; y < h; ++y)
			for (uint32_t x = 0; x < w; ++x)
				at(a, pitchA, x, y) = at(b, pitchB, x, y) = x < 32 ? 30000 : 65535;
		const auto read = [](const std::byte* a_row, uint32_t a_x) { return static_cast<float>(reinterpret_cast<const uint16_t*>(a_row)[a_x]) / 65535.0f; };
		const auto compare = [&] { return Rules::Compare(a.data(), b.data(), pitchA, pitchB, w, h, 100.0f / 65535.0f, read); };
		auto d = compare();
		Check(d.texels == w * h && d.covered == 32 * h && d.ghosts == 0 && d.lacking == 0, "the same image twice");
		at(a, pitchA, 1, 1) = 30050;
		Check(compare().lacking == 0 && compare().ghosts == 0, "less than the bias is no difference");
		at(a, pitchA, 40, 5) = 20000;  // a caster in the kept image that is not there any more
		at(a, pitchA, 2, 9) = 65535;   // one that is there now and was not
		d = compare();
		Check(d.ghosts == 1 && d.lacking == 1 && std::fabs(d.worstGhost - 45535.0f / 65535.0f) < 1e-4f, "one ghost, one lacking");
	}

	// ---- skylighting's height map: how often, and in which direction ----
	void HeightMap()
	{
		using Rules::SkyPace;
		{
			SkyPace p;
			int drawn = 0;
			for (uint32_t f = 0; f < SkyPace::kWarmUp; ++f)
				drawn += p.Draw(4, f, {});
			Check(drawn == static_cast<int>(SkyPace::kWarmUp), "a new place: every frame draws the height map at first");
			bool right = true;
			for (uint32_t f = SkyPace::kWarmUp; f < 1000; ++f)
				right &= p.Draw(4, f, {}) == (f % 4 == 3);
			Check(right, "standing still: every 4th frame, the one before the far shadow map's");
			right = true;
			for (uint32_t f = 1000; f < 1040; ++f)
				right &= p.Draw(1, f, {});
			Check(right, "every frame when the switch says 1");
			p.Restart();
			drawn = 0;
			for (uint32_t f = 1000; f < 1400; ++f)
				drawn += p.Draw(4, f, {});
			Check(drawn == static_cast<int>(SkyPace::kWarmUp) + 25, "a loading screen starts it anew");
			drawn = 0;
			for (uint32_t f = 1400; f < 1800; ++f)
				drawn += p.Draw(4, f, { 0, 20000, 0 });
			Check(drawn == static_cast<int>(SkyPace::kWarmUp) + 25, "so does a jump without one");
		}
		// However fast one goes, ground from the edge (5,000 units off) has had its 416 drawings, a quarter of them for each quarter, or one a frame
		for (const float step : { 0.5f, 2.0f, 4.1f, 6.2f, 9.0f, 11.9f, 15.0f, 40.0f, 120.0f }) {
			for (const int every : { 2, 4, 8 }) {
				SkyPace p;
				float x = 0, unseen = 0, longest = 0;
				uint32_t f = 0;
				for (; f < SkyPace::kWarmUp; ++f)
					p.Draw(every, f, { x += step, 0, 0 });
				int drawn = 0, frames = 0;
				for (const float from = x; x < from + 5000; ++f, ++frames) {
					unseen += step;
					if (p.Draw(every, f, { x += step, 0, 0 })) {
						++drawn;
						unseen = 0;
					}
					longest = std::max(longest, unseen);
				}
				const std::string at = std::to_string(step) + " units a frame, every " + std::to_string(every);
				Check(longest < 12, at + ": never 12 units without a drawing (" + std::to_string(longest) + ")");
				Check(drawn >= std::min(static_cast<int>(5000 / (SkyPace::kStep + step)), frames), at + ": enough looks before one stands there (" + std::to_string(drawn) + ")");
				Check(drawn <= frames / every + 5000 / SkyPace::kStep + 2, at + ": and no more than that");
			}
		}
		// The directions one quarter of the map (so one probe) sees, as the game makes them: how far from the horizon to the zenith the
		// widest unseen part of the sky is after 15 looks, and how evenly they lie round the compass
		const auto widest = [](bool a_even, uint32_t a_quarter, uint32_t a_first, float a_step) {
			std::vector<float> seen{ 0, 1 };
			for (uint32_t look = 0; look < 15; ++look) {
				const float v = Rules::SkyPoint((a_first + look) * 4 + a_quarter, a_even) * a_step;
				seen.push_back(v - std::floor(v));
			}
			std::sort(seen.begin(), seen.end());
			float gap = 0;
			for (size_t i = 1; i < seen.size(); ++i)
				gap = std::max(gap, seen[i] - seen[i - 1]);
			return gap;
		};
		float evenGap = 0, oldGap = 1;
		for (uint32_t quarter = 0; quarter < 4; ++quarter)
			for (uint32_t first = 0; first < 200; ++first) {
				evenGap = std::max({ evenGap, widest(true, quarter, first, 0.245122333753f), widest(true, quarter, first, 0.430159709002f) });
				oldGap = std::min(oldGap, widest(false, quarter, first, 0.245122333753f));
			}
		Check(evenGap < 0.25f, "one point for all four quarters: after 15 looks no quarter of the sky is unseen (" + std::to_string(evenGap) + ")");
		Check(oldGap > 0.35f, "a point for each: always a wide part of it (" + std::to_string(oldGap) + ")");
		bool same = true, own = true;
		for (uint32_t i = 0; i < 1000; ++i) {
			same &= Rules::SkyPoint(i, true) == Rules::SkyPoint(i / 4 * 4, true) && Rules::SkyPoint(i + 4, true) == Rules::SkyPoint(i, true) + 1;
			own &= Rules::SkyPoint(i, false) == i;
		}
		Check(same, "the four quarters look the same way, the next four one point on");
		Check(own, "switched off: a point for each drawing, as Community Shaders has it");
	}
}

int main()
{
	Switches();
	Reading();
	Views();
	Paying();
	Movers();
	Ground();
	Images();
	HeightMap();
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
