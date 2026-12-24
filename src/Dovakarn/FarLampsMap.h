#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): the file one world's far lamps are read from, written by tools/farshade/lamps.py, and every sum
// that says which of them burn, how brightly, and which one lights a place. No game code in it, so the offline tests run the same lines
// (tools/farshade/lamps-gpu.cpp). Added by the Dovakarn team, 2026-12-24.
//
// After the head: the names of the worlds (64 bytes each, the file's own world first), the names of the plugins (the same), the colours of the regions
// some lamps burn by, the lamps, the points of light. Lamps and points are sorted by place, 1,024 units a step.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace DovakarnFarLamps
{
	struct Head
	{
		char magic[8];  // "DOVLMP01"
		uint32_t lamps, points, worlds, plugins, regions;
		uint32_t flags;  // 1: nothing here, the lamps are in the file of the world named first
		uint32_t lampTwins, pointTwins;
		uint32_t pad[6];

		static constexpr uint32_t kSee = 1;
		bool Fits() const
		{
			return std::memcmp(magic, "DOVLMP01", 8) == 0 && lamps <= 100000 && points <= 100000 && worlds >= 1 && worlds <= 64 && plugins <= 4096 && regions <= 4096;
		}
		size_t Bytes() const;
	};
	static_assert(sizeof(Head) == 64);

	struct Name
	{
		char text[64];
		std::string String() const { return { text, strnlen(text, sizeof(text)) }; }
	};

	struct Region  // what it gives its lamps at dawn, by day, at dusk and by night
	{
		float colour[4][3];
	};

	enum Flags : uint16_t
	{
		kNeverFades = 1,   // near by it burns as far as its cell is loaded
		kRoadLantern = 2,  // the graphics row "Road lanterns" switches it
		kWindow = 4,
		kShadow = 8
	};

	struct Lamp
	{
		float at[3], reach;
		float light[3];  // its colour times its strength, as the game hands them to the card
		float amount, period;  // how far its flame goes down and how fast it does
		uint16_t region;       // 0xFFFF: burns at every hour
		uint16_t world;        // which of the file's worlds it burns in
		uint32_t form;         // its number in its plugin
		uint16_t plugin, flags;
		float unused[3];
		int32_t twin;  // the same number: one lamp, standing in two worlds
	};
	static_assert(sizeof(Lamp) == 64);

	struct Point
	{
		float at[3], size;
		float colour[3];
		int32_t lamp;  // whose flame it is, or -1
		uint32_t form;
		uint16_t plugin, world, flags, pad;
		int32_t twin;
	};
	static_assert(sizeof(Point) == 48);

	inline size_t Head::Bytes() const
	{
		return sizeof(Head) + (size_t(worlds) + plugins) * sizeof(Name) + regions * sizeof(Region) + lamps * sizeof(Lamp) + points * sizeof(Point);
	}

	struct File
	{
		Head head{};
		std::vector<Name> worlds, plugins;
		std::vector<Region> regions;
		std::vector<Lamp> lamps;
		std::vector<Point> points;

		bool Read(const uint8_t* a_bytes, size_t a_size)
		{
			if (a_size < sizeof(Head) || (std::memcpy(&head, a_bytes, sizeof(Head)), !head.Fits()) || head.Bytes() != a_size)
				return false;
			const uint8_t* at = a_bytes + sizeof(Head);
			const auto take = [&at](auto& a_to, uint32_t a_count) {
				using T = typename std::remove_reference_t<decltype(a_to)>::value_type;
				a_to.resize(a_count);
				if (a_count)
					std::memcpy(a_to.data(), at, a_count * sizeof(T));
				at += a_count * sizeof(T);
			};
			take(worlds, head.worlds);
			take(plugins, head.plugins);
			take(regions, head.regions);
			take(lamps, head.lamps);
			take(points, head.points);
			// Nothing in it may point outside it
			const auto fine = [&](const auto& a_one) {
				return a_one.world < head.worlds && a_one.plugin < head.plugins && std::isfinite(a_one.at[0]) && std::isfinite(a_one.at[1]) && std::isfinite(a_one.at[2]);
			};
			for (const auto& l : lamps)
				if (!fine(l) || !(l.reach >= 1 && l.reach <= 16384) || (l.region != 0xFFFF && l.region >= head.regions) || l.twin >= static_cast<int32_t>(head.lampTwins))
					return false;
			for (const auto& p : points)
				if (!fine(p) || p.lamp >= static_cast<int32_t>(head.lamps) || p.twin >= static_cast<int32_t>(head.pointTwins))
					return false;
			return true;
		}
		int World(const std::string& a_name) const
		{
			for (size_t i = 0; i < worlds.size(); ++i)
				if (worlds[i].String() == a_name)
					return static_cast<int>(i);
			return -1;
		}
	};

	// Of a lamp that stands in two worlds only one burns: the one of the world we are in, which is the one the game may light itself, else the first
	template <class T>
	std::vector<uint32_t> Choose(const std::vector<T>& a_all, uint32_t a_twins, int a_here)
	{
		constexpr uint32_t kNone = 0xFFFF;
		std::vector<uint32_t> of(a_twins, kNone), out;
		for (const auto& one : a_all)
			if (one.twin >= 0)
				if (auto& best = of[one.twin]; best != static_cast<uint32_t>(a_here) && (one.world == a_here || one.world < best))
					best = one.world;
		out.reserve(a_all.size());
		for (uint32_t i = 0; i < a_all.size(); ++i)
			if (a_all[i].twin < 0 || of[a_all[i].twin] == a_all[i].world)
				out.push_back(i);
		return out;
	}

	// Which lamps can reach a place: one number for each square of 256 units, 0 where none can (512: half as many again to walk through in Windhelm)
	struct Grid
	{
		static constexpr float kSquare = 256;
		static constexpr uint32_t kMost = 255;  // lamps a square

		float origin[2]{};
		uint32_t width = 0, height = 0;
		std::vector<uint32_t> squares;  // where its lamps start in the list, times 256, and how many
		std::vector<uint32_t> list;
		uint32_t most = 0, over = 0;

		void Build(const std::vector<Lamp>& a_all, const std::vector<uint32_t>& a_burning)
		{
			*this = {};
			if (a_burning.empty())
				return;
			float low[2]{ 1e30f, 1e30f }, high[2]{ -1e30f, -1e30f };
			for (const auto i : a_burning)
				for (int k = 0; k < 2; ++k) {
					low[k] = std::min(low[k], a_all[i].at[k] - a_all[i].reach);
					high[k] = std::max(high[k], a_all[i].at[k] + a_all[i].reach);
				}
			origin[0] = std::floor(low[0] / kSquare) * kSquare;
			origin[1] = std::floor(low[1] / kSquare) * kSquare;
			width = static_cast<uint32_t>((high[0] - origin[0]) / kSquare) + 1;
			height = static_cast<uint32_t>((high[1] - origin[1]) / kSquare) + 1;
			if (width > 4096 || height > 4096) {
				*this = {};
				return;
			}
			std::vector<std::vector<uint32_t>> in(size_t(width) * height);
			for (uint32_t n = 0; n < a_burning.size(); ++n) {
				const auto& l = a_all[a_burning[n]];
				const auto square = [&](float a_at, int a_way, uint32_t a_side) { return std::clamp(static_cast<int>((a_at - origin[a_way]) / kSquare), 0, static_cast<int>(a_side) - 1); };
				for (int y = square(l.at[1] - l.reach, 1, height); y <= square(l.at[1] + l.reach, 1, height); ++y)
					for (int x = square(l.at[0] - l.reach, 0, width); x <= square(l.at[0] + l.reach, 0, width); ++x) {
						const float left = origin[0] + x * kSquare, down = origin[1] + y * kSquare;
						const float dx = l.at[0] - std::clamp(l.at[0], left, left + kSquare), dy = l.at[1] - std::clamp(l.at[1], down, down + kSquare);
						if (dx * dx + dy * dy <= l.reach * l.reach)
							in[size_t(y) * width + x].push_back(n);
					}
			}
			squares.resize(in.size());
			for (size_t i = 0; i < in.size(); ++i) {
				auto& q = in[i];
				most = std::max(most, static_cast<uint32_t>(q.size()));
				if (q.size() > kMost) {  // the weakest stay out
					over += static_cast<uint32_t>(q.size()) - kMost;
					const auto worth = [&](uint32_t a) { const auto& l = a_all[a_burning[a]]; return std::max({ l.light[0], l.light[1], l.light[2] }) * l.reach; };
					std::nth_element(q.begin(), q.begin() + kMost, q.end(), [&](uint32_t a, uint32_t b) { return worth(a) > worth(b); });
					q.resize(kMost);
				}
				if (!q.empty())
					squares[i] = static_cast<uint32_t>(list.size()) << 8 | static_cast<uint32_t>(q.size());
				list.insert(list.end(), q.begin(), q.end());
			}
		}
	};

	// How far the game itself has a lamp of a loaded cell burn: 1 near by, 0 past the end of its fade (SkyrimSE 1.6.1170, 0x141508eb0: the distance's
	// square less that of its reach, against two numbers that are squares as well)
	inline float NearShare(float a_distanceSquared, float a_reach, float a_startSquared, float a_endSquared, bool a_neverFades)
	{
		const float d = a_distanceSquared - a_reach * a_reach;
		if (a_neverFades || d < a_startSquared || a_endSquared == 0 || a_endSquared <= a_startSquared)
			return 1;
		return d <= a_endSquared ? 1 - (d - a_startSquared) / (a_endSquared - a_startSquared) : 0;
	}

	// Its own time and its own beat, out of its number: no two neighbours go up and down together, and every player sees the same
	inline void OwnTime(uint32_t a_form, uint32_t a_plugin, float& a_phase, float& a_beat)
	{
		const uint32_t n = (a_form + a_plugin * 7919u) * 2654435761u;
		a_phase = (n >> 16) * (6.2831853f / 65536);
		a_beat = 1 + ((n >> 8) & 0xFF) * (0.5f / 255);
	}

	// A flame far off goes up and down slowly, each at its own time, and is as strong as the lamp near by on average over a while. Near by the game's own
	// flicker stops at 8,192 units with the lamp at its full strength, so ours comes in from there
	inline float Flicker(const Lamp& a_lamp, float a_seconds, float a_distance)
	{
		if (a_lamp.amount <= 0)
			return 1;
		const float in = std::clamp((a_distance - 10000) / 6000, 0.0f, 1.0f);
		if (in <= 0)
			return 1;
		float phase, beat;
		OwnTime(a_lamp.form, a_lamp.plugin, phase, beat);
		const float wave = 0.6f * std::sin(a_seconds * 1.7f * beat + phase) + 0.4f * std::sin(a_seconds * 3.9f * beat + 2.3f * phase);
		return 1 + in * 0.3f * a_lamp.amount * wave;
	}

	// The colours of a region at an hour: a_hour is how much of dawn, day, dusk and night it is
	inline void ByHour(const Region& a_region, const float (&a_hour)[4], float (&a_out)[3])
	{
		for (int c = 0; c < 3; ++c) {
			a_out[c] = 0;
			for (int t = 0; t < 4; ++t)
				a_out[c] += a_hour[t] * a_region.colour[t][c];
		}
	}

	// The constants of FarLamps.hlsli
	struct alignas(16) LampsCB
	{
		float origin[2]{};
		uint32_t size[2]{};  // squares; 0: no lamp burns
		float perUnit = 1 / Grid::kSquare;
		float night = 0;
		float unused[2]{};
	};
	static_assert(sizeof(LampsCB) == 32);

	// What the shader reads of a lamp: one buffer that stands and one that is written as the lamps change
	struct LampPlace
	{
		float at[3], reach;
	};
	struct LampLight
	{
		float light[3]{}, perReachSquared = 0;  // 0: it does not burn
	};

	// One lamp's light now. a_share: how much of it the game does not have; a_left and a_leftReach: what daylight leaves of it
	inline LampLight Shine(const Lamp& a_lamp, float a_share, const float (&a_tint)[3], float a_left, float a_leftReach)
	{
		LampLight out;
		const float reach = a_lamp.reach * a_leftReach;
		float most = 0;
		for (int c = 0; c < 3; ++c)
			most = std::max(most, out.light[c] = a_lamp.light[c] * a_tint[c] * a_share * a_left);
		if (most < 1.0f / 512 || reach < 1)
			return {};
		out.perReachSquared = 1 / (reach * reach);
		return out;
	}

	// The sum the shader makes, for the tests: the light on a place that faces a_normal, as Light Limit Fix sums the lamps near by
	inline void LightAt(const std::vector<LampPlace>& a_places, const std::vector<LampLight>& a_lights, const float (&a_at)[3], const float (&a_normal)[3], float (&a_out)[3])
	{
		a_out[0] = a_out[1] = a_out[2] = 0;
		for (size_t i = 0; i < a_places.size(); ++i) {
			const float to[3]{ a_places[i].at[0] - a_at[0], a_places[i].at[1] - a_at[1], a_places[i].at[2] - a_at[2] };
			const float square = to[0] * to[0] + to[1] * to[1] + to[2] * to[2], left = 1 - square * a_lights[i].perReachSquared;
			if (a_lights[i].perReachSquared <= 0 || left <= 0 || square <= 0)
				continue;
			const float faces = (to[0] * a_normal[0] + to[1] * a_normal[1] + to[2] * a_normal[2]) / std::sqrt(square);
			for (int c = 0; c < 3; ++c)
				a_out[c] += a_lights[i].light[c] * left * std::max(faces, 0.0f);
		}
	}

	// The numbers of FarLampPoints.hlsl
	struct alignas(16) PointsCB
	{
		float strength = 1;  // [Look] FarLampPoints, less by daylight
		float seconds = 0;
		float dot = 0;  // how high a dot of the picture is, of the 2 the whole picture is high
		float unused = 0;
		float fog[4]{ 0, 0, 1, 0 };  // from, 1 / the way to where it is full, power, most
	};
	static_assert(sizeof(PointsCB) == 32);

	struct PointLight  // one point as the card reads it
	{
		float at[3], size;
		float colour[3], full;       // the distance from which on it is drawn in full
		float amount, phase, beat, unused;  // of its flicker
	};
	static_assert(sizeof(PointLight) == 48);
}
