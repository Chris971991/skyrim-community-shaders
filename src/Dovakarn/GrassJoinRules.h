#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): what joined grass is worked out with, nothing of the game's in it, so that
// tools/grassjoin/rules-test.cpp can try it without the game. Used by GrassJoin.cpp.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include <immintrin.h>

namespace DovakarnGrassJoin::Rules
{
	// A tuft is what the game's own instance buffer holds: 16 half floats. They lie in the store in runs of 32, a group's (one grass
	// type in a quarter of a cell) one behind the other, the last run filled up with zeros, which the shader draws nothing for.
	// GrassJoin.hlsli has the same numbers.
	inline constexpr uint32_t kTuftBytes = 32;
	inline constexpr uint32_t kTuftsInRun = 32;
	inline constexpr uint32_t kRunBytes = kTuftBytes * kTuftsInRun;

	// What the shader reads for every run it draws: which one, and the group it belongs to (the game's table of how far each group
	// has faded in goes by it, and holds 960)
	inline constexpr uint32_t kRunBits = 22;
	inline constexpr uint32_t kMostRuns = 1u << kRunBits;
	inline constexpr uint32_t kMostGroups = 960;
	inline constexpr uint32_t PackRun(uint32_t a_run, uint32_t a_group) { return a_run | (a_group << kRunBits); }
	static_assert(kMostGroups <= (1u << (32 - kRunBits)));

	inline constexpr uint32_t RunsFor(uint32_t a_tufts) { return a_tufts / kTuftsInRun + (a_tufts % kTuftsInRun != 0); }

	// Which runs of the store are free. The smallest gap that fits is taken; gaps beside each other become one.
	class Gaps
	{
	public:
		uint32_t Size() const { return size; }
		uint32_t Used() const { return used; }
		std::size_t Count() const { return byStart.size(); }

		void Grow(uint32_t a_size)
		{
			if (a_size <= size)
				return;
			const uint32_t start = size;
			size = a_size;
			Add(start, a_size - start);
		}
		void Clear()
		{
			byStart.clear();
			byLength.clear();
			size = used = 0;
		}
		std::optional<uint32_t> Take(uint32_t a_runs)
		{
			if (!a_runs)
				return std::nullopt;
			const auto fit = byLength.lower_bound({ a_runs, 0 });
			if (fit == byLength.end())
				return std::nullopt;
			const auto [length, start] = *fit;
			byLength.erase(fit);
			byStart.erase(start);
			if (length > a_runs) {
				byStart.emplace(start + a_runs, length - a_runs);
				byLength.emplace(length - a_runs, start + a_runs);
			}
			used += a_runs;
			return start;
		}
		// False, and nothing done, for runs that are not all taken
		bool Give(uint32_t a_start, uint32_t a_runs)
		{
			if (!a_runs || a_start >= size || a_runs > size - a_start || a_runs > used)
				return false;
			const auto next = byStart.lower_bound(a_start);
			if (next != byStart.end() && next->first < a_start + a_runs)
				return false;
			if (next != byStart.begin()) {
				const auto before = std::prev(next);
				if (before->first + before->second > a_start)
					return false;
			}
			used -= a_runs;
			Add(a_start, a_runs);
			return true;
		}

	private:
		void Add(uint32_t a_start, uint32_t a_runs)
		{
			auto next = byStart.lower_bound(a_start);
			if (next != byStart.end() && next->first == a_start + a_runs) {
				a_runs += next->second;
				byLength.erase({ next->second, next->first });
				next = byStart.erase(next);
			}
			if (next != byStart.begin()) {
				const auto before = std::prev(next);
				if (before->first + before->second == a_start) {
					byLength.erase({ before->second, before->first });
					before->second += a_runs;
					byLength.emplace(before->second, before->first);
					return;
				}
			}
			byStart.emplace(a_start, a_runs);
			byLength.emplace(a_runs, a_start);
		}

		std::map<uint32_t, uint32_t> byStart;
		std::set<std::pair<uint32_t, uint32_t>> byLength;
		uint32_t size = 0, used = 0;
	};

	// The boxes of a shape's groups, four side by side, for the test against the view
	class Boxes
	{
	public:
		struct alignas(16) Four
		{
			float centre[3][4];
			float half[3][4];
		};

		void Resize(uint32_t a_count)
		{
			const auto had = static_cast<uint32_t>(fours.size()) * 4;
			fours.resize((a_count + 3) / 4);
			for (uint32_t i = had; i < fours.size() * 4; ++i)
				Forget(i);
			count = a_count;
		}
		void Set(uint32_t a_index, const float (&a_centre)[3], const float (&a_half)[3])
		{
			for (int axis = 0; axis < 3; ++axis) {
				fours[a_index / 4].centre[axis][a_index % 4] = a_centre[axis];
				fours[a_index / 4].half[axis][a_index % 4] = a_half[axis];
			}
		}
		void Forget(uint32_t a_index) { Set(a_index, { 0, 0, 0 }, { 0, 0, 0 }); }

		// The game's own test (BSMultiBoundAABB against NiFrustumPlanes, 0x140E09B10 in 1.6.1170): in view unless every corner lies
		// outside one of the planes switched on in a_active. a_planes: unit normal, constant. Writes the indices in view.
		void InView(const float (&a_planes)[6][4], uint32_t a_active, std::vector<uint16_t>& a_out) const
		{
			const __m128 sign = _mm_set1_ps(-0.0f);
			for (uint32_t f = 0; f < fours.size(); ++f) {
				const Four& four = fours[f];
				__m128 in = _mm_castsi128_ps(_mm_set1_epi32(-1));
				for (int p = 0; p < 6; ++p) {
					if (!(a_active >> p & 1))
						continue;
					__m128 reach = _mm_setzero_ps();
					for (int axis = 0; axis < 3; ++axis) {
						const __m128 normal = _mm_set1_ps(a_planes[p][axis]);
						reach = _mm_add_ps(reach, _mm_mul_ps(normal, _mm_load_ps(four.centre[axis])));
						reach = _mm_add_ps(reach, _mm_mul_ps(_mm_andnot_ps(sign, normal), _mm_load_ps(four.half[axis])));
					}
					in = _mm_and_ps(in, _mm_cmpge_ps(_mm_sub_ps(reach, _mm_set1_ps(a_planes[p][3])), _mm_setzero_ps()));
				}
				const int mask = _mm_movemask_ps(in);
				for (uint32_t i = 0; mask >> i; ++i)
					if ((mask >> i & 1) && f * 4 + i < count)
						a_out.push_back(static_cast<uint16_t>(f * 4 + i));
			}
		}

	private:
		std::vector<Four> fours;
		uint32_t count = 0;
	};

	// In which order the tufts of a group are let go with distance: whatever share of them is left, it stands evenly spread, with
	// no holes and no rows. From a table of 32 x 32 places, repeated over the land, in which every number is far from its nearest
	// neighbours in value ("blue noise", filled greedily: the next number always goes where the most room is).
	class Spread
	{
	public:
		static constexpr uint32_t kSide = 32;   // places along a side of the table
		static constexpr uint32_t kPlace = 64;  // game units along a side of a place
		static constexpr uint32_t kPlaces = kSide * kSide;

		Spread()
		{
			std::vector<float> crowd(kPlaces), push(kPlaces);
			uint32_t dice = 1223;
			for (uint32_t i = 0; i < kPlaces; ++i) {
				dice = dice * 1664525u + 1013904223u;
				crowd[i] = static_cast<float>(dice >> 16) * 1e-7f;  // so that the first ones do not fall into rows
				const auto away = [](uint32_t a) { return static_cast<float>(std::min(a, kSide - a)); };
				const float x = away(i % kSide), y = away(i / kSide);
				push[i] = std::exp(-(x * x + y * y) / 4.5f);
			}
			for (uint32_t n = 0; n < kPlaces; ++n) {
				const auto at = static_cast<uint32_t>(std::min_element(crowd.begin(), crowd.end()) - crowd.begin());
				table[at] = static_cast<uint16_t>(n);
				for (uint32_t i = 0; i < kPlaces; ++i) {
					const uint32_t x = (i + kSide - at % kSide) % kSide, y = (i / kSide + kSide - at / kSide) % kSide;
					crowd[i] += push[y * kSide + x];
				}
				crowd[at] = 1e9f;
			}
		}

		// a_order[n] is the tuft to stand at place n; the last of them goes first. a_type: another for every grass type, so that they do
		// not all go in the same spots
		void Order(const uint16_t* a_tufts, uint32_t a_count, uint32_t a_type, std::vector<uint32_t>& a_order) const
		{
			uint16_t inPlace[kPlaces]{};
			uint32_t starts[kPlaces + 1]{};
			keys.resize(a_count);
			a_order.resize(a_count);
			for (uint32_t i = 0; i < a_count; ++i) {
				const uint32_t x = PlaceOf(a_tufts[i * 16]) + (a_type & 0xFFFF), y = PlaceOf(a_tufts[i * 16 + 1]) + (a_type >> 16);
				const uint32_t place = y % kSide * kSide + x % kSide;
				// More than one in a place: spread over the whole order too
				keys[i] = static_cast<uint16_t>((table[place] + 633u * inPlace[place]++) % kPlaces);
				++starts[keys[i] + 1];
			}
			for (uint32_t k = 0; k < kPlaces; ++k)
				starts[k + 1] += starts[k];
			for (uint32_t i = 0; i < a_count; ++i)
				a_order[starts[keys[i]]++] = i;
		}

		// A half float's place along the land
		static uint32_t PlaceOf(uint16_t a_half)
		{
			const uint32_t power = a_half >> 10 & 31, place = power < 31 ? (0x400u | (a_half & 0x3FFu)) >> (31 - power) : 0;
			return a_half & 0x8000 ? ~place : place;
		}

	private:
		uint16_t table[kPlaces]{};
		mutable std::vector<uint16_t> keys;
	};

	// Thinned with distance. Seen from far, tufts stand ever closer beside each other on the screen: past `from` only a share of them
	// is drawn, as much smaller as the square of the distance is greater, but never less than `least`. That keeps about as many on a
	// patch of the screen as there are at `from`. The ones that stay are drawn wider by up to the square root of that. A tuft does not
	// vanish at once: it shrinks into the ground while its place in the order comes near the share. GrassJoin.hlsli does the same.
	struct Thin
	{
		float eye[3];
		float from;   // 0: all of them, everywhere
		float least;  // 0 to 1

		static constexpr float kSoft = 0.25f;   // of the share: so many more are still there, on their way in or out
		static constexpr float kSpare = 64;     // units a tuft may stand outside its group's box

		// Of a group of a_count tufts in this box, so many (the first ones) can show at all
		uint32_t Drawn(float a_nearest, uint32_t a_count) const
		{
			const float distance = a_nearest - kSpare;
			if (!(from > 0) || !(distance > from))
				return a_count;
			const float share = std::max(from * from / (distance * distance), least) * (1 + kSoft);
			return share >= 1 ? a_count : std::min(a_count, static_cast<uint32_t>(share * static_cast<float>(a_count)) + 2);
		}
		float Nearest(const float (&a_centre)[3], const float (&a_half)[3]) const
		{
			float sum = 0;
			for (int axis = 0; axis < 3; ++axis) {
				const float away = std::max(std::fabs(a_centre[axis] - eye[axis]) - a_half[axis], 0.0f);
				sum += away * away;
			}
			return std::sqrt(sum);
		}
	};

	// How the grass shader fades a blade with distance: 1 - saturate((length(WorldViewProj * position).xyz - start) / range). That
	// length is no distance on the ground: the sides of a wide picture count for less, its top and bottom for more.
	struct Fade
	{
		float clip[3][4];  // the first three rows of WorldViewProj
		float start, range;
		float cut;  // what the pixel shader's alpha test asks for: with less left of a blade than this, no dot of it is drawn

		// Wind and feet push a blade this far out of its group's box at the most, near enough to where it matters
		static constexpr float kSwing = 128;

		// The least that length can be for any point of the box, or a little under it
		float Nearest(const float (&a_centre)[3], const float (&a_half)[3]) const
		{
			float at[3], length = 0;
			for (int r = 0; r < 3; ++r) {
				at[r] = clip[r][0] * a_centre[0] + clip[r][1] * a_centre[1] + clip[r][2] * a_centre[2] + clip[r][3];
				length += at[r] * at[r];
			}
			length = std::sqrt(length);
			if (!(length > 1))
				return 0;
			float reach = 0;
			for (int axis = 0; axis < 3; ++axis)
				reach += std::fabs(at[0] * clip[0][axis] + at[1] * clip[1][axis] + at[2] * clip[2][axis]) / length * a_half[axis];
			return length - reach;
		}
		// Nothing of a group in this box can show
		bool Gone(const float (&a_centre)[3], const float (&a_half)[3]) const
		{
			if (!(cut > 0) || !(range >= 0) || !(start >= 0))
				return false;
			return Nearest(a_centre, a_half) > start + range * (1 - std::min(cut, 1.0f)) + kSwing;
		}
	};
}
