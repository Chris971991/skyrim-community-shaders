#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): the rules that say how long a kept shadow map may stand, with nothing of the game's in
// them, so tools/dovakarn-tests/shadow-rules.cpp can try them without it. Used by FarCascadeCache.cpp.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace DovakarnShadows::Rules
{
	struct V3
	{
		float x = 0, y = 0, z = 0;
	};
	inline V3 Sub(const V3& a, const V3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline V3 Scale(const V3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	inline float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline float Length(const V3& a) { return std::sqrt(Dot(a, a)); }

	// The six sides of an orthographic view, in units of the world.
	struct Box
	{
		float left = 0, right = 0, top = 0, bottom = 0, front = 0, back = 0;
	};

	// [a, b] moved by up to a_slack either way still inside [fa, fb] (either order of the ends).
	inline bool Inside(float a_a, float a_b, float a_fa, float a_fb, float a_slack)
	{
		return std::min(a_a, a_b) - a_slack >= std::min(a_fa, a_fb) && std::max(a_a, a_b) + a_slack <= std::max(a_fa, a_fb);
	}

	// The ground the engine wants this frame (its own box from its own camera position) still inside the frozen box. The
	// engine's camera moved by a_move since the freeze: in the frozen camera's frame that shifts the wanted box by the
	// move's part along the sun in depth and by its part across the sun sideways (in an unknown direction across, so all
	// four sides allow the whole of it). A camera that turned, by less than the redraw angle, shifts it by at most that angle
	// times the box's reach: the whole of its turn, not the sun's alone, for near the zenith a small step of the sun turns
	// the camera about its own axis a good deal further. a_sun0: the sun at the freeze, of length 1; a_turn: in radians.
	inline bool Contained(const Box& a_now, const Box& a_frozen, const V3& a_move, const V3& a_sun0, float a_turn)
	{
		const float along = Dot(a_move, a_sun0);
		const float across = Length(Sub(a_move, Scale(a_sun0, along)));
		const float reach = std::max(std::fabs(a_now.front), std::fabs(a_now.back)) +
		                    std::max({ std::fabs(a_now.left), std::fabs(a_now.right), std::fabs(a_now.top), std::fabs(a_now.bottom) });
		const float turn = a_turn * reach;
		return Inside(a_now.left, a_now.right, a_frozen.left, a_frozen.right, across + turn) &&
		       Inside(a_now.bottom, a_now.top, a_frozen.bottom, a_frozen.top, across + turn) &&
		       Inside(a_now.front, a_now.back, a_frozen.front, a_frozen.back, std::fabs(along) + turn);
	}

	// Skylighting's height map, 10,000 units wide round the eye: which frames draw it ([Perf] SkylightingEvery). Its probes average what they
	// are shown, so the frames between are not missed; but ground that comes in at the edge has to have been looked at often enough
	// by the time one sees it well. So the way since the last drawing counts too: 12 units, which is every 2nd frame at a run and 60 frames a second,
	// every one at a gallop or in a fall. With SkylightingEven new ground is then lit rightly as soon as with a drawing every frame before
	// (tools/dovakarn-tests/sky-row.py: light off by 10, 7 and 4 hundredths after 200, 300 and 400 frames, before 4, 9 and 3).
	class SkyPace
	{
	public:
		static constexpr uint32_t kWarmUp = 300;  // frames after a new place that all draw it
		static constexpr float kStep = 12.0f, kNewPlace = 1000.0f;

		void Restart() { warm = 0; }
		// Once a frame, with the eye's place and a frame count (the far shadow map draws on its multiples, this on the frames before)
		bool Draw(int a_every, uint32_t a_frame, const V3& a_eye)
		{
			if (Length(Sub(a_eye, last)) > kNewPlace)
				warm = 0;  // moved there without a loading screen
			way += Length(Sub(a_eye, last));
			last = a_eye;
			if (warm < kWarmUp)
				++warm;
			else if (const auto every = static_cast<uint32_t>(a_every); a_every > 1 && a_frame % every != every - 1 && way < kStep)
				return false;
			way = 0;
			return true;
		}

	private:
		V3 last;
		float way = 0;
		uint32_t warm = 0;
	};

	// Which point of its row of directions a drawing of that map takes ([Perf] SkylightingEven). Each drawing covers one quarter of the map, in
	// turn, so with a new point for each a probe sees every 4th only, and those lie badly: they creep from the horizon to the zenith in 51 steps,
	// and new ground is lit by one part of the sky first. With one point for all four quarters a probe walks the row as it is meant.
	inline uint32_t SkyPoint(uint32_t a_drawing, bool a_even) { return a_even ? a_drawing / 4 : a_drawing; }

	// An image of the far map is worth making only when a later frame shows it. Epic's far map reaches 50,000 units out, so a view
	// that turns quickly is off its ground by the next frame: every frame would make an image, copy it, and throw it away. After an
	// image no frame has shown, the map is drawn the plain way for 2 frames, then 4, 8 and 16, before the next try.
	class Patience
	{
	public:
		static constexpr uint32_t kLongest = 16;

		// An image was drawn / a frame showed it
		void Made() { shown = 0; }
		void Shown()
		{
			++shown;
			wait = 0;
		}
		// The view has left the image's ground: whether to draw plainly for a while
		bool Left()
		{
			if (shown)
				return false;
			wait = wait ? (wait * 2 < kLongest ? wait * 2 : kLongest) : 2;
			left = wait;
			return true;
		}
		// Once a frame while there is no image: this frame is one of the plain ones
		bool Plain()
		{
			if (!left)
				return false;
			--left;
			return true;
		}
		void Forget() { shown = wait = left = 0; }

	private:
		uint32_t shown = 0, wait = 0, left = 0;
	};

	// Whether a shape of the land, a static or a tree is the same in every frame. a_sways: the shader moves its corners in the wind; a_calm: trees may be
	// kept as they stand ([Perf] FarCascadeCacheTrees, and no wind); a_trunks: what of a tree does not sway counts as a static ([Perf] FarCascadeTrunks).
	inline bool StandsStill(bool a_tree, bool a_sways, bool a_calm, bool a_trunks)
	{
		return a_sways ? a_calm : !a_tree || a_calm || a_trunks;
	}

	// Whether a kept far map pays here ([Perf] FarCascadeFrom). It costs the card one copy of the whole map a frame, whatever is in it, and saves what
	// its still casters cost to gather and draw. Measured on 24/12/2026 (RTX 4090, Epic's map of 8192 texels each way: the copy 0.3 ms), still casters
	// and frames a second without and with: Windhelm 5171, 96 and 120; Riften 2940, 99 and 99; Whiterun's gate 2537, 105 and 115; Solitude 2048,
	// 81 and 87; Markarth 1505, 106 and 105; the woods 771, 82 and 81. So the line lies between 1505 and 2048 for that map; the copy goes by the
	// map's texels, so for one half as wide it lies at a quarter of that. An eighth of slack, so that a view on the line does not change its mind.
	class Worth
	{
	public:
		static constexpr uint32_t kLook = 60;  // frames between two counts while no map is kept
		static constexpr uint32_t kLeast = 100;

		// The still casters from which a map this wide is kept; a_from is for one of 8192 texels, 0: always kept
		static uint32_t From(int a_from, uint32_t a_width)
		{
			if (a_from <= 0)
				return 0;
			const double share = a_width / 8192.0;
			return std::max(kLeast, static_cast<uint32_t>(a_from * share * share));
		}
		// What an image, or a count, came to
		void Counted(uint32_t a_still, uint32_t a_from)
		{
			last = a_still;
			wait = kLook;
			if (a_still >= a_from)
				keep = true;
			else if (a_still < a_from - a_from / 8)
				keep = false;
		}
		bool Keep(uint32_t a_from) const { return keep || a_from == 0; }
		// Once a frame while no map is kept: this frame's still casters are to be counted
		bool Look()
		{
			if (wait) {
				--wait;
				return false;
			}
			return true;
		}
		// Other numbers to go by: count at once
		void Forget()
		{
			keep = false;
			wait = 0;
		}
		uint32_t Last() const { return last; }

	private:
		bool keep = false;
		uint32_t wait = 0, last = 0;
	};

	// How fast the quickest far caster goes, told by where each stood at the last two draws of the far map. A map may be
	// kept (FarCascadeEvery) only while nothing in it can have moved more than kMaxLag since it was drawn: further, and a body
	// would wear its own old shadow on its lit side (the far cascade's depth bias, 100 steps of a 16 bit depth, is about 23
	// units along the sun, so 8 leaves room) and its shadow would trail it by more than a shadow map texel or two. In units,
	// not in frames, so a slow PC, a gallop or a dragon goes back to a map drawn every frame by itself.
	// The keys are only compared, never followed.
	class MoverWatch
	{
	public:
		static constexpr float kMaxLag = 8.0f;

		// The far map is about to be drawn. a_seconds: any clock that runs on.
		void BeginDraw(double a_seconds)
		{
			if (!tables)
				tables = std::make_unique<Table[]>(2);
			current ^= 1;
			auto& t = tables[current];
			t.fill = 0;
			if (++t.stamp == 0) {
				std::memset(static_cast<void*>(t.entries), 0, sizeof(t.entries));
				t.stamp = 1;
			}
			interval = a_seconds - drawnAt;
			comparable = drawn && interval > 0.0 && interval < 0.5;
			drawnAt = a_seconds;
			fastest = 0;
			full = false;
			drawn = true;
		}
		// One shape of the map that is not still, once a pass.
		void See(const void* a_key, const V3& a_at)
		{
			if (!tables || full)
				return;
			auto& now = tables[current];
			if (!now.Add(a_key, a_at, full) || !comparable)
				return;
			if (const V3* before = tables[current ^ 1].Find(a_key))
				fastest = std::max(fastest, Length(Sub(a_at, *before)) / static_cast<float>(interval));
			// (a shape that was not in the last map: its speed is known at the next draw)
		}
		// Units nothing in the map has gone beyond by now.
		float Lag(double a_seconds) const
		{
			return !drawn || !comparable || full ? 1e9f : fastest * static_cast<float>(std::max(0.0, a_seconds - drawnAt));
		}
		bool MayKeep(double a_seconds) const { return Lag(a_seconds) <= kMaxLag; }
		float Fastest() const { return fastest; }
		void Forget() { drawn = comparable = false; }

	private:
		static constexpr uint32_t kBits = 12, kSize = 1u << kBits;
		struct Entry
		{
			const void* key;
			V3 at;
			uint32_t stamp;
		};
		struct Table
		{
			Entry entries[kSize]{};
			uint32_t stamp = 0;
			uint32_t fill = 0;

			static uint32_t Start(const void* a_key) { return static_cast<uint32_t>((reinterpret_cast<uint64_t>(a_key) * 0x9E3779B97F4A7C15ull) >> (64 - kBits)); }
			// False: it was in already, or there is no more room (a_full).
			bool Add(const void* a_key, const V3& a_at, bool& a_full)
			{
				for (uint32_t i = Start(a_key);; i = (i + 1) & (kSize - 1)) {
					auto& e = entries[i];
					if (e.stamp != stamp) {
						if (fill >= kSize / 4 * 3) {
							a_full = true;
							return false;
						}
						e = { a_key, a_at, stamp };
						++fill;
						return true;
					}
					if (e.key == a_key)
						return false;
				}
			}
			const V3* Find(const void* a_key) const
			{
				if (stamp == 0)
					return nullptr;
				for (uint32_t i = Start(a_key);; i = (i + 1) & (kSize - 1)) {
					const auto& e = entries[i];
					if (e.stamp != stamp)
						return nullptr;
					if (e.key == a_key)
						return &e.at;
				}
			}
		};
		std::unique_ptr<Table[]> tables;
		uint32_t current = 0;
		double drawnAt = 0, interval = 0;
		float fastest = 0;
		bool drawn = false, comparable = false, full = false;
	};

	// Two images of the same still casters through the same camera, texel by texel ([Perf] ShadowVerify): what the kept
	// one shows that is not there any more (a ghost), and what is there that it lacks.
	struct ImageDifference
	{
		uint64_t texels = 0, covered = 0, ghosts = 0, lacking = 0;
		float worstGhost = 0;  // how far (in shares of the depth range) the kept image's caster stands before what is there now
	};
	// a_read(row pointer, x) -> depth 0..1, 1 = nothing there. a_step: differences up to this are the same depth.
	template <class Read>
	ImageDifference Compare(const std::byte* a_kept, const std::byte* a_fresh, size_t a_keptPitch, size_t a_freshPitch, uint32_t a_width, uint32_t a_height, float a_step, Read a_read)
	{
		ImageDifference d;
		d.texels = static_cast<uint64_t>(a_width) * a_height;
		for (uint32_t y = 0; y < a_height; ++y) {
			const auto* k = a_kept + y * a_keptPitch;
			const auto* f = a_fresh + y * a_freshPitch;
			for (uint32_t x = 0; x < a_width; ++x) {
				const float kept = a_read(k, x), fresh = a_read(f, x);
				d.covered += fresh < 1.0f;
				if (kept < fresh - a_step) {
					d.ghosts++;
					d.worstGhost = std::max(d.worstGhost, fresh - kept);
				} else if (fresh < kept - a_step) {
					d.lacking++;
				}
			}
		}
		return d;
	}
}
