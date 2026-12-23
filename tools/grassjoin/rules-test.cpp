// Dovakarn (GPL-3.0, 2026-12-23): tries what joined grass is worked out with (src/Dovakarn/GrassJoinRules.h) without the game, each
// rule beside a slow and simple one, and each check again with a fault planted in it, which it has to see.
//   cl /nologo /std:c++20 /DNOMINMAX /EHsc /W4 /O2 /I src tools\grassjoin\rules-test.cpp /Fe:rules-test.exe

#include "Dovakarn/GrassJoinRules.h"

#include <DirectXPackedVector.h>

#include <array>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

using namespace DovakarnGrassJoin::Rules;

namespace
{
	int failed = 0, checked = 0;
	std::mt19937 dice(1223);

	void Say(bool a_ok, const std::string& a_what)
	{
		++checked;
		failed += !a_ok;
		std::printf("%s %s\n", a_ok ? "ok  " : "FAIL", a_what.c_str());
	}
	float Between(float a, float b) { return std::uniform_real_distribution<float>(a, b)(dice); }
	uint32_t Below(uint32_t a_end) { return std::uniform_int_distribution<uint32_t>(0, a_end - 1)(dice); }

	// ---- which runs are free ----

	struct Kept
	{
		uint32_t start, runs;
	};

	// Takes and gives at random beside a plain list of who has which run. The number of things that went wrong
	std::size_t TryGaps(bool a_forgetful)
	{
		std::size_t wrong = 0;
		Gaps gaps;
		std::vector<int> owner;
		std::vector<Kept> kept;
		uint32_t used = 0;
		int name = 0;
		const auto grow = [&](uint32_t a_size) { gaps.Grow(a_size); owner.resize(std::max<std::size_t>(owner.size(), a_size), 0); };
		grow(1000);
		for (int step = 0; step < 60000; ++step) {
			if (step % 9000 == 8999)
				grow(static_cast<uint32_t>(owner.size()) + 700);
			const bool take = kept.empty() || Below(1000) < (step / 4000 % 2 ? 420u : 560u);
			if (take) {
				const uint32_t runs = 1 + Below(Below(4) ? 24 : 90);
				const auto start = gaps.Take(runs);
				if (!start) {
					// Rightly so only if there is no such gap
					uint32_t free = 0;
					for (const int who : owner) {
						free = who ? 0 : free + 1;
						if (free >= runs) {
							++wrong;
							break;
						}
					}
					continue;
				}
				++name;
				for (uint32_t i = *start; i < *start + runs; ++i) {
					if (i >= owner.size() || owner[i]) {
						++wrong;
						break;
					}
					owner[i] = name;
				}
				used += runs;
				kept.push_back({ *start, runs });
			} else {
				const uint32_t which = Below(static_cast<uint32_t>(kept.size()));
				const Kept gone = kept[which];
				kept[which] = kept.back();
				kept.pop_back();
				wrong += !gaps.Give(gone.start, gone.runs - (a_forgetful && gone.runs > 1 && step % 500 == 0));
				std::fill_n(owner.begin() + gone.start, gone.runs, 0);
				used -= gone.runs;
				// Given twice, or never taken: refused, and nothing changes
				wrong += gaps.Give(gone.start, gone.runs) && !a_forgetful;
				wrong += gaps.Give(gaps.Size() - 1, 2);
			}
			wrong += gaps.Used() != used;
			if (step % 200 == 0) {
				std::size_t islands = 0;
				for (std::size_t i = 0; i < owner.size(); ++i)
					islands += !owner[i] && (!i || owner[i - 1]);
				wrong += gaps.Count() != islands;  // gaps beside each other are one
			}
		}
		for (const auto& k : kept)
			gaps.Give(k.start, k.runs);
		wrong += gaps.Used() != 0 || gaps.Count() != 1 || !gaps.Take(gaps.Size());
		return wrong;
	}

	// ---- in view ----

	// The engine's own way: a box is out if all its corners lie outside one plane
	bool Corners(const float (&a_planes)[6][4], uint32_t a_active, const float (&c)[3], const float (&h)[3], float& a_nearest)
	{
		bool in = true;
		for (int p = 0; p < 6; ++p) {
			if (!(a_active >> p & 1))
				continue;
			float best = -1e30f;
			for (int corner = 0; corner < 8; ++corner) {
				float sum = -a_planes[p][3];
				for (int axis = 0; axis < 3; ++axis)
					sum += a_planes[p][axis] * (c[axis] + (corner >> axis & 1 ? h[axis] : -h[axis]));
				best = std::max(best, sum);
			}
			a_nearest = std::min(a_nearest, std::fabs(best));
			in &= best >= 0;
		}
		return in;
	}

	std::size_t TryBoxes(float a_shrunk, std::size_t& a_seen, std::size_t& a_all)
	{
		std::size_t wrong = 0;
		for (int round = 0; round < 3000; ++round) {
			const uint32_t count = Below(70), had = Below(70);
			std::vector<std::array<float, 6>> plain(count);
			Boxes boxes;
			boxes.Resize(had);
			for (uint32_t i = 0; i < had; ++i)
				boxes.Set(i, { 0, 0, 0 }, { 1e6f, 1e6f, 1e6f });  // what stood there before
			boxes.Resize(count);
			const float where[3]{ Between(-180000, 180000), Between(-120000, 120000), Between(-3000, 15000) };
			for (uint32_t i = 0; i < count; ++i) {
				const float c[3]{ where[0] + Between(-9000, 9000), where[1] + Between(-9000, 9000), where[2] + Between(-900, 900) };
				const float h[3]{ Between(1, 1100), Between(1, 1100), Between(1, 500) };
				plain[i] = { c[0], c[1], c[2], h[0], h[1], h[2] };
				boxes.Set(i, c, { h[0] * a_shrunk, h[1] * a_shrunk, h[2] * a_shrunk });
			}
			float planes[6][4];
			for (auto& plane : planes) {
				float length = 0;
				for (int axis = 0; axis < 3; ++axis)
					plane[axis] = Between(-1, 1), length += plane[axis] * plane[axis];
				length = std::sqrt(length);
				plane[3] = 0;
				for (int axis = 0; axis < 3; ++axis)
					plane[axis] /= length, plane[3] += plane[axis] * (where[axis] - plane[axis] * Between(-1000, 7000));
			}
			const uint32_t active = round % 5 ? 63 : Below(64);
			std::vector<uint16_t> out;
			boxes.InView(planes, active, out);
			std::size_t at = 0;
			for (uint32_t i = 0; i < count; ++i) {
				float nearest = 1e30f;
				const bool in = Corners(planes, active, { plain[i][0], plain[i][1], plain[i][2] }, { plain[i][3], plain[i][4], plain[i][5] }, nearest);
				const bool said = at < out.size() && out[at] == i;
				at += said;
				a_seen += in;
				++a_all;
				if (in != said && nearest > 0.25f)  // a quarter unit at 180,000 is what floats can tell
					++wrong;
			}
			wrong += at != out.size();  // out of turn, twice, or a place past the end
		}
		return wrong;
	}

	// ---- faded out ----

	struct Look
	{
		float clip[4][4];
	};

	// The game's WorldViewProj (rows): world units, the camera far from the origin, 16:9 to 32:9
	Look MakeLook(const float (&a_eye)[3])
	{
		const float yaw = Between(0, 6.283f), pitch = Between(-1.2f, 0.9f), wide = Between(0.5f, 2.3f), tall = wide * Between(1.7f, 3.6f), near_ = 15, far_ = 353840;
		const float ahead[3]{ std::cos(yaw) * std::cos(pitch), std::sin(yaw) * std::cos(pitch), std::sin(pitch) }, right[3]{ std::sin(yaw), -std::cos(yaw), 0 };
		const float up[3]{ right[1] * ahead[2] - right[2] * ahead[1], right[2] * ahead[0] - right[0] * ahead[2], right[0] * ahead[1] - right[1] * ahead[0] };
		Look look{};
		for (int axis = 0; axis < 3; ++axis) {
			look.clip[0][axis] = right[axis] * wide;
			look.clip[1][axis] = up[axis] * tall;
			look.clip[2][axis] = ahead[axis] * (far_ / (far_ - near_));
			look.clip[3][axis] = ahead[axis];
		}
		for (auto& row : look.clip)
			row[3] = -(row[0] * a_eye[0] + row[1] * a_eye[1] + row[2] * a_eye[2]);
		look.clip[2][3] -= near_ * far_ / (far_ - near_);
		return look;
	}

	// Boxes the rule calls gone, looked at blade by blade with the shader's own sum. a_early: units it is made to say so too soon
	std::size_t TryFade(float a_early, std::size_t& a_gone, std::size_t& a_faded, std::size_t& a_all)
	{
		std::size_t wrong = 0;
		for (int round = 0; round < 4000; ++round) {
			const float eye[3]{ Between(-180000, 180000), Between(-120000, 120000), Between(-3000, 15000) };
			const Look look = MakeLook(eye);
			Fade fade{};
			std::copy_n(&look.clip[0][0], 12, &fade.clip[0][0]);
			fade.start = Between(1000, 24000), fade.range = Between(0, 12000), fade.cut = round % 9 ? Between(0.05f, 0.9f) : 0;
			const float start = fade.start, range = fade.range;
			fade.start -= a_early;
			for (int i = 0; i < 12; ++i) {
				const float away = Between(0.2f, 1.6f) * (start + range), round_ = Between(0, 6.283f);
				const float c[3]{ eye[0] + std::cos(round_) * away, eye[1] + std::sin(round_) * away, eye[2] + Between(-3000, 1500) };
				const float h[3]{ Between(20, 1100), Between(20, 1100), Between(20, 600) };
				const bool gone = fade.Gone(c, h);
				float most = -1;
				for (int blade = 0; blade < 400; ++blade) {
					// Corners first, then anywhere, and pushed out of the box as wind and feet do
					double at[3], length = 0;
					for (int axis = 0; axis < 3; ++axis)
						at[axis] = c[axis] + h[axis] * (blade < 8 ? (blade >> axis & 1 ? 1.0 : -1.0) : Between(-1, 1)) + (blade % 2 ? Between(-20, 20) : 0);
					for (int r = 0; r < 3; ++r) {
						const double v = static_cast<double>(look.clip[r][0]) * at[0] + static_cast<double>(look.clip[r][1]) * at[1] + static_cast<double>(look.clip[r][2]) * at[2] + look.clip[r][3];
						length += v * v;
					}
					const double left = 1 - std::clamp((std::sqrt(length) - start) / std::max(range, 1e-6f), 0.0, 1.0);
					most = std::max(most, static_cast<float>(left));
				}
				const bool faded = fade.cut > 0 && most < fade.cut;
				++a_all, a_gone += gone, a_faded += faded;
				wrong += gone && !faded;
			}
		}
		return wrong;
	}
}

int main()
{
	Say(RunsFor(0) == 0 && RunsFor(1) == 1 && RunsFor(32) == 1 && RunsFor(33) == 2 && RunsFor(700) == 22 && RunsFor(0xFFFFFFFF) == 0x8000000, "runs for a number of tufts");
	bool packed = true;
	for (const uint32_t run : { 0u, 1u, 77777u, kMostRuns - 1 })
		for (const uint32_t group : { 0u, 1u, 511u, kMostGroups - 1 }) {
			const uint32_t both = PackRun(run, group);
			packed &= (both & (kMostRuns - 1)) == run && both >> kRunBits == group;
		}
	Say(packed, "a run and its group in one number, and out again");

	const std::size_t gaps = TryGaps(false), forgetful = TryGaps(true);
	Say(!gaps, "60,000 times taken and given, the store grown on the way: never a run given to two, never a gap missed, all one gap in the end (" + std::to_string(gaps) + " wrong)");
	Say(forgetful, "  planted: a run less given back than taken, now and then: seen " + std::to_string(forgetful) + " times");

	std::size_t seen = 0, all = 0, none = 0;
	const std::size_t boxes = TryBoxes(1, seen, all);
	Say(!boxes && seen > all / 20 && seen < all * 19 / 20, "boxes in view as the game's corners say: " + std::to_string(all) + " boxes, " + std::to_string(seen) + " in view, " + std::to_string(boxes) + " wrong");
	const std::size_t shrunk = TryBoxes(0.98f, none, none);
	Say(shrunk, "  planted: boxes 2 percent small: seen " + std::to_string(shrunk) + " times");

	std::size_t gone = 0, faded = 0;
	all = 0;
	const std::size_t fades = TryFade(0, gone, faded, all);
	Say(!fades && gone > faded * 6 / 10, "nothing called gone still shows a blade: " + std::to_string(all) + " boxes, " + std::to_string(faded) + " wholly faded, " + std::to_string(gone) + " called so, " + std::to_string(fades) + " wrongly");
	std::size_t a = 0, b = 0, c = 0;
	const std::size_t early = TryFade(400, a, b, c);
	Say(early, "  planted: gone 400 units too soon: seen " + std::to_string(early) + " times");

	// ---- thinned ----
	const Spread spread;
	std::vector<std::uint16_t> tufts(1500 * 16);
	const auto half = [](float v) { return DirectX::PackedVector::XMConvertFloatToHalf(v); };
	std::size_t strays = 0, places = 0;
	for (float v = -65000; v < 65000; v += 3.7f) {
		const float kept = DirectX::PackedVector::XMConvertHalfToFloat(half(v));
		const auto place = static_cast<int32_t>(Spread::PlaceOf(half(v)));
		strays += place != static_cast<int32_t>(std::trunc(std::fabs(kept) / Spread::kPlace)) * 1 && kept >= 0;
		strays += kept < 0 && place != ~static_cast<int32_t>(std::trunc(std::fabs(kept) / Spread::kPlace));
		++places;
	}
	Say(!strays, "the place along the land read off a half float: " + std::to_string(places) + " tried, " + std::to_string(strays) + " wrong");
	double even = 0, random = 0;
	std::size_t notAll = 0, changed = 0;
	for (int round = 0; round < 40; ++round) {
		const float corner[2]{ Below(12) * 2048.0f - 12288, Below(12) * 2048.0f - 12288 };
		for (std::size_t t = 0; t < 1500; ++t)
			tufts[t * 16] = half(corner[0] + Between(0, 2048)), tufts[t * 16 + 1] = half(corner[1] + Between(0, 2048));
		std::vector<uint32_t> order, again;
		const uint32_t kind = dice();
		spread.Order(tufts.data(), 1500, kind, order);
		spread.Order(tufts.data(), 1500, kind, again);
		changed += order != again;
		std::vector<bool> there(1500);
		for (const auto t : order)
			there[t] = true;
		notAll += order.size() != 1500 || std::count(there.begin(), there.end(), false);
		// How far from any spot of the land to the nearest of the quarter that is left: the holes
		const auto holes = [&](const std::vector<uint32_t>& a_order) {
			double sum = 0;
			for (int spot = 0; spot < 300; ++spot) {
				const float x = corner[0] + Between(200, 1848), y = corner[1] + Between(200, 1848);
				float best = 1e30f;
				for (std::size_t n = 0; n < 1500 / 4; ++n) {
					const float dx = DirectX::PackedVector::XMConvertHalfToFloat(tufts[a_order[n] * 16]) - x, dy = DirectX::PackedVector::XMConvertHalfToFloat(tufts[a_order[n] * 16 + 1]) - y;
					best = std::min(best, dx * dx + dy * dy);
				}
				sum += best;
			}
			return sum;
		};
		even += holes(order);
		std::shuffle(again.begin(), again.end(), dice);
		random += holes(again);
	}
	Say(!notAll && !changed, "every tuft has its one place in the order, the same each time");
	Say(even < random * 0.85, "a quarter of the tufts, evenly spread: the holes are " + std::to_string(static_cast<int>(even / random * 100)) + " percent of what chance leaves");

	const auto TryThin = [&](float a_from, float a_soft, std::size_t& a_left) {
		std::size_t wrong = 0;
		for (int round = 0; round < 60000; ++round) {
			Thin thin{ { Between(-180000, 180000), Between(-120000, 120000), Between(-3000, 9000) }, Between(500, 9000), Between(0.02f, 1) };
			const float h[3]{ Between(5, 1100), Between(5, 1100), Between(5, 500) }, away = Between(0, 30000), way = Between(0, 6.283f);
			const float c[3]{ thin.eye[0] + std::cos(way) * away, thin.eye[1] + std::sin(way) * away, thin.eye[2] + Between(-900, 900) };
			const uint32_t count = 1 + Below(2000);
			Thin told = thin;
			told.from *= a_from;
			const uint32_t drawn = told.Drawn(told.Nearest(c, h), count);
			a_left += drawn < count;
			// The tuft right behind the last one drawn, at the box's nearest corner to the eye, as the shader has it
			if (drawn >= count)
				continue;
			double sum = 0;
			for (int axis = 0; axis < 3; ++axis) {
				const double near_ = std::clamp<double>(thin.eye[axis], c[axis] - h[axis] - 30.0, c[axis] + h[axis] + 30.0) - thin.eye[axis];
				sum += near_ * near_;
			}
			const float rank = DirectX::PackedVector::XMConvertHalfToFloat(half((static_cast<float>(drawn) + 0.5f) / static_cast<float>(count)));
			const float share = std::clamp(thin.from * thin.from / std::max(static_cast<float>(sum), 1.0f), thin.least, 1.0f);
			wrong += share * (1 + a_soft) - rank > 0;
		}
		return wrong;
	};
	std::size_t thinned = 0, other = 0;
	const std::size_t missed = TryThin(1, Thin::kSoft, thinned);
	Say(!missed && thinned > 20000, "no tuft left out of a far group that the shader would still show: " + std::to_string(thinned) + " groups thinned, " + std::to_string(missed) + " wrong");
	Say(TryThin(0.97f, Thin::kSoft, other) > 0 && TryThin(1, Thin::kSoft * 1.2f, other) > 0, "  planted: 3 percent too near, a softer edge in the shader than here: both seen");

	std::printf("%d checks, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
