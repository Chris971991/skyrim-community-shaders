#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): what the sun's gathers walk, looked through before the engine walks it, with nothing of the
// game's in it but the places of five numbers in its objects, so tools/dovakarn-tests/shadow-gather.cpp can try it without the
// game. Used by ShadowSchedule.cpp (the walk) and FarCascadeCache.cpp (the table).
//
// Why: every frame the engine goes through all the objects the sun can see once for each cascade, on the main thread: the
// object, its nodes, its shapes, each fetched from memory one after the other (about 250 ns a shape at the Whiterun forge,
// whatever is done with the shape afterwards). Most of them are outside the cascade, or a house that stands in the kept
// far shadow map exactly as it stood there when the map was drawn. Both can be told from the object alone.
//
// Nothing here decides more than it can be sure of: an object is left out when the engine's own test would drop it (with
// a unit to spare), or when everything under it is known to be in the kept map and it has not moved. The rest goes to the engine.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <vector>

namespace DovakarnShadows::Gather
{
	// Where the engine's objects keep them (NiAVObject; held against CommonLib's in ShadowSchedule.cpp).
	constexpr size_t kWorldAt = 0x7C, kWorldBytes = 0x34, kBoundAt = 0xE4, kFlagsAt = 0xF4;
	constexpr uint32_t kHidden = 1u << 0;         // left out by every walk
	constexpr uint32_t kAlwaysDraw = 1u << 11;    // taken in without a test
	constexpr uint32_t kPreProcessed = 1u << 12;  // tested by other rules

	template <class T>
	inline T Read(const void* a_object, size_t a_at)
	{
		T v;
		std::memcpy(&v, static_cast<const std::byte*>(a_object) + a_at, sizeof(T));
		return v;
	}

	// Rotation, place and scale, bit for bit.
	inline bool SameWorld(const std::byte* a_one, const std::byte* a_other)
	{
		const auto same = [&](size_t a_at) {
			return _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a_one + a_at)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(a_other + a_at)));
		};
		return _mm_movemask_epi8(_mm_and_si128(_mm_and_si128(same(0), same(16)), _mm_and_si128(same(32), same(kWorldBytes - 16)))) == 0xFFFF;
	}

	// ---- the table of what the kept map was made of ----

	enum Mark : uint32_t
	{
		kRegistered = 1,  // a shape the gather of the refresh handed to the engine
		kCached = 2,      // a shape whose picture is in the kept map
		kMoves = 4,       // a shape that was drawn at the refresh, but not kept: it moves, or may
		kWhole = 8,       // everything under this object is in the kept map, or never casts
		kLeave = 16,      // something in it has to be drawn every frame: the engine's, until the next refresh
		kOpen = 32,       // ... but what hangs under it can be told apart: looked at one by one
		kVerdict = kWhole | kLeave | kOpen
	};

	// Shapes and objects by address, each with where it stood. The addresses are only compared, never followed.
	class KeptTable
	{
	public:
		static constexpr uint32_t kBits = 16, kSize = 1u << kBits, kMost = kSize / 4 * 3;
		struct alignas(64) Entry
		{
			const void* what;
			std::byte world[kWorldBytes];
			uint32_t stamp : 26;
			uint32_t marks : 6;
		};
		static_assert(sizeof(Entry) == 64);

		void Clear()
		{
			fill = 0;
			if (++stamp >= (1u << 26)) {
				std::memset(static_cast<void*>(entries), 0, sizeof(entries));
				stamp = 1;
			}
		}
		Entry* Find(const void* a_what)
		{
			for (uint32_t i = Start(a_what);; i = (i + 1) & (kSize - 1)) {
				auto& e = entries[i];
				if (e.stamp != stamp)
					return nullptr;
				if (e.what == a_what)
					return &e;
			}
		}
		const Entry* Find(const void* a_what) const { return const_cast<KeptTable*>(this)->Find(a_what); }
		// Adds a_marks to a_what's, and writes down where it stands now. False: no room, or it stood elsewhere before.
		bool Add(const void* a_what, uint32_t a_marks)
		{
			const auto* world = static_cast<const std::byte*>(a_what) + kWorldAt;
			for (uint32_t i = Start(a_what);; i = (i + 1) & (kSize - 1)) {
				auto& e = entries[i];
				if (e.stamp != stamp) {
					if (fill >= kMost)
						return false;
					e.what = a_what;
					std::memcpy(e.world, world, kWorldBytes);
					e.stamp = stamp;
					e.marks = a_marks;
					++fill;
					return true;
				}
				if (e.what == a_what) {
					if (!SameWorld(e.world, world))
						return false;
					e.marks |= a_marks;
					return true;
				}
			}
		}
		// What was found out about an object, and that it stands where it stands now. The verdict before it is forgotten.
		void Put(const void* a_what, uint32_t a_verdict)
		{
			if (auto* e = Find(a_what)) {
				e->marks = (e->marks & ~kVerdict) | a_verdict;
				if (a_verdict == kWhole)
					std::memcpy(e->world, static_cast<const std::byte*>(a_what) + kWorldAt, kWorldBytes);
				return;
			}
			Add(a_what, a_verdict);
		}
		void Expect(const void* a_what) const { _mm_prefetch(reinterpret_cast<const char*>(&entries[Start(a_what)]), _MM_HINT_T0); }
		uint32_t Fill() const { return fill; }
		bool Full() const { return fill >= kMost; }

		static uint32_t Start(const void* a_what)
		{
			return static_cast<uint32_t>((reinterpret_cast<uint64_t>(a_what) * 0x9E3779B97F4A7C15ull) >> (64 - kBits));
		}

	private:
		Entry entries[kSize]{};
		uint32_t stamp = 1;
		uint32_t fill = 0;
	};

	// ---- the cascade's planes ----

	enum class Side
	{
		Outside,  // the engine would drop it
		Edge,     // too near to say: the engine's own test decides
		Inside    // the engine would take it in
	};

	// Six planes of (normal, distance), as the engine keeps them; a_mask: the ones it tests. An object is dropped when its ball
	// is wholly behind one of them.
	class Planes
	{
	public:
		static constexpr float kEdge = 1.0f;  // units left to the engine's own test, for the last bits of its arithmetic

		void Set(const float* a_planes, uint32_t a_mask)
		{
			alignas(16) float v[4][8];
			for (int p = 0; p < 8; ++p) {
				const bool on = p < 6 && a_mask & (1u << p);
				for (int c = 0; c < 3; ++c)
					v[c][p] = on ? a_planes[p * 4 + c] : 0.0f;
				v[3][p] = on ? a_planes[p * 4 + 3] : -1e30f;  // a plane that everything is in front of
			}
			for (int h = 0; h < 2; ++h) {
				x[h] = _mm_load_ps(v[0] + h * 4);
				y[h] = _mm_load_ps(v[1] + h * 4);
				z[h] = _mm_load_ps(v[2] + h * 4);
				d[h] = _mm_load_ps(v[3] + h * 4);
			}
			any = (a_mask & 0x3F) != 0;
		}
		void Clear() { any = false; }
		bool Any() const { return any; }
		Side Test(const void* a_object) const
		{
			const auto bound = Read<Ball>(a_object, kBoundAt);
			const __m128 cx = _mm_set1_ps(bound.x), cy = _mm_set1_ps(bound.y), cz = _mm_set1_ps(bound.z);
			const __m128 out = _mm_set1_ps(-bound.radius - kEdge), in = _mm_set1_ps(-bound.radius + kEdge);
			int outside = 0, inside = 0xF;
			for (int h = 0; h < 2; ++h) {
				const __m128 s = _mm_sub_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(x[h], cx), _mm_mul_ps(y[h], cy)), _mm_mul_ps(z[h], cz)), d[h]);
				outside |= _mm_movemask_ps(_mm_cmplt_ps(s, out));
				inside &= _mm_movemask_ps(_mm_cmpgt_ps(s, in));
			}
			return outside ? Side::Outside : inside == 0xF ? Side::Inside : Side::Edge;  // (no number: neither, so Edge)
		}

	private:
		struct Ball
		{
			float x, y, z, radius;
		};
		__m128 x[2], y[2], z[2], d[2];
		bool any = false;
	};

	// The same planes with a_room units more behind each of them ([Perf] FarCascadeRoom): what stands on the edge is dropped in one frame and
	// taken in the next, by the last bits of the view's place, so an image is made of a little more than any frame asks for.
	inline void GiveRoom(float* a_planes, uint32_t a_mask, float a_room)
	{
		for (int p = 0; p < 6; ++p)
			if (a_mask & (1u << p))
				a_planes[p * 4 + 3] -= a_room;
	}
	// For planes the engine writes most frames, not all (none while the sun is hidden): room once for each time they were written, never on top of room
	class RoomOnce
	{
	public:
		void Give(float* a_planes, uint32_t a_mask, float a_room)
		{
			if (!std::memcmp(a_planes, left, sizeof(left)))
				return;  // as we left them: nobody has written them since
			GiveRoom(a_planes, a_mask, a_room);
			std::memcpy(left, a_planes, sizeof(left));
		}

	private:
		float left[24]{};
	};
	// How far a ball lies behind the plane it is furthest behind: above 0 the engine drops it
	inline float Beyond(const float* a_planes, uint32_t a_mask, const float* a_ball)
	{
		float most = -1e30f;
		for (int p = 0; p < 6; ++p) {
			const float* pl = a_planes + p * 4;
			if (!(a_mask & (1u << p)))
				continue;
			const float behind = -(pl[0] * a_ball[0] + pl[1] * a_ball[1] + pl[2] * a_ball[2] - pl[3]) - a_ball[3];
			if (behind > most)
				most = behind;
		}
		return most;
	}

	// ---- what is known of an object ----

	struct Children
	{
		void* const* first = nullptr;
		uint32_t count = 0;
	};

	enum class Kind
	{
		Shape,
		Node,      // only holds what is under it
		FadeNode,  // the same, unless it is faded out
		Holder,    // also only holds, but the engine asks it something first: not to be opened by us
		Other      // does more
	};

	struct Shape
	{
		bool skinned = false;
		bool animated = false;    // something of its own changes it
		bool neverCasts = false;  // gets no pass in a sun shadow map, whatever the frame
		bool noShadow = false;    // is not to cast: drawn into the pre-pass every frame
	};

	enum Why : uint32_t
	{
		kNothing,        // all of it is in the kept map, or never casts
		kHiddenPart,     // it could be shown again
		kAnimated,       // a controller, or a behaviour graph
		kOtherNode,
		kSkinned,
		kNotThere,       // not in the gather the kept map was made of
		kMovedSince,
		kMovesOrMay,     // drawn at the refresh, but not kept
		kNoShadow,
		kNoPass,         // a shape that had none, for a reason that may pass
		kTooDeep,
		kWhyCount
	};
	constexpr const char* kWhyNames[kWhyCount] = { "", "a hidden part", "animated", "another kind of node", "skinned", "not in the kept gather", "moved",
		"not still", "casts no shadow", "had no pass", "too deep" };

	// Goes through an object once to find out. Scene: what the engine's object says of itself:
	//   Kind Of(void*); bool Animated(void*) (a node: something moves or switches what is under it); bool FadedOut(void*) (a FadeNode);
	//   Children Under(void*) (a node); Shape About(void*) (a shape); void ExpectOpen(const void*): fetch what the next two read
	template <class Scene>
	class Judge
	{
	public:
		// a_smallest: shapes of a smaller radius are left out of the cascade anyway
		Judge(const KeptTable* a_table, float a_smallest, Scene& a_scene) :
			table(a_table), smallest(a_smallest), scene(a_scene) {}

		uint32_t operator()(void* a_object)
		{
			const Why why = Look(a_object, 0);
			counts[why]++;
			if (why == kNothing)
				return kWhole;
			// Worth telling apart: more than one thing under it, nothing here that moves what is under it, and one of them is in the kept map
			// (or further down, for a node that holds others)
			const Kind kind = scene.Of(a_object);
			if ((kind != Kind::Node && kind != Kind::FadeNode) || scene.Animated(a_object))
				return kLeave;
			const Children under = scene.Under(a_object);
			if (under.count < 2)
				return kLeave;
			for (uint32_t i = 0; i < under.count; ++i)
				if (under.first[i] && (Look(under.first[i], 1) == kNothing || (kind == Kind::Node && scene.Of(under.first[i]) == Kind::Node)))
					return kOpen;
			return kLeave;
		}
		// What the engine would walk under an object this found to be kOpen
		Children Open(void* a_object) const { return scene.Of(a_object) == Kind::FadeNode && scene.FadedOut(a_object) ? Children{} : scene.Under(a_object); }

		static void ExpectOpen(const void* a_object) { Scene::ExpectOpen(a_object); }

		uint64_t counts[kWhyCount]{};

	private:
		Why Look(void* a_object, uint32_t a_depth) const
		{
			if (Read<uint32_t>(a_object, kFlagsAt) & kHidden)
				return kHiddenPart;
			const Kind kind = scene.Of(a_object);
			if (kind == Kind::Shape)
				return LookAtShape(a_object);
			if (kind == Kind::Other)
				return kOtherNode;
			if (a_depth > 24)
				return kTooDeep;
			if (scene.Animated(a_object))
				return kAnimated;
			const Children under = scene.Under(a_object);
			for (uint32_t i = 0; i < under.count; ++i)
				if (under.first[i])
					if (const Why why = Look(under.first[i], a_depth + 1); why != kNothing)
						return why;
			return kNothing;
		}
		Why LookAtShape(void* a_shape) const
		{
			const auto* entry = table->Find(a_shape);
			if (!entry || !(entry->marks & kRegistered))
				return kNotThere;
			if (!SameWorld(entry->world, static_cast<const std::byte*>(a_shape) + kWorldAt))
				return kMovedSince;
			if (entry->marks & kMoves)
				return kMovesOrMay;
			const Shape shape = scene.About(a_shape);
			if (shape.skinned)
				return kSkinned;
			if (entry->marks & kCached)
				return shape.animated ? kAnimated : kNothing;
			if (shape.neverCasts || Read<float>(a_shape, kBoundAt + 12) < smallest)
				return kNothing;
			return shape.noShadow ? kNoShadow : kNoPass;
		}

		const KeptTable* table;
		float smallest;
		Scene& scene;
	};

	// ---- the walk ----

	struct Tally
	{
		uint32_t seen = 0;     // objects looked at
		uint32_t outside = 0;  // hidden, empty or outside the cascade
		uint32_t whole = 0;    // in the kept map, all of it
		uint32_t opened = 0;   // what hangs under them was looked at one by one
		uint32_t judged = 0;   // walked through to find out
		uint32_t left = 0;     // handed to the engine
	};

	constexpr uint32_t kAhead = 12;    // objects this far ahead are fetched from memory while the ones before them are looked at
	constexpr uint32_t kAgain = 64;    // an object found whole is gone through again every this many frames
	constexpr uint32_t kDeepest = 8;

	inline void Expect(const void* a_object, const KeptTable* a_kept)
	{
		if (!a_object)
			return;
		const char* o = static_cast<const char*>(a_object);
		_mm_prefetch(o + kWorldAt, _MM_HINT_T0);
		_mm_prefetch(o + kWorldAt + kWorldBytes - 1, _MM_HINT_T0);
		_mm_prefetch(o + kBoundAt, _MM_HINT_T0);
		_mm_prefetch(o + kFlagsAt, _MM_HINT_T0);
		if (a_kept)
			a_kept->Expect(a_object);
	}

	// Room that is used again every frame: one level is what hung under the opened objects of the level above.
	struct Room
	{
		std::vector<void*> level[kDeepest + 1];
		std::vector<void*> opened;
		std::vector<Children> under;
	};

	// The objects the engine still has to walk are added to a_out.
	// a_kept: what the kept map was made of, or null (then only the planes are asked). a_turn: counts frames.
	template <class Scene>
	void Choose(void* const* a_objects, uint32_t a_count, const Planes& a_planes, KeptTable* a_kept, uint32_t a_turn, Judge<Scene>& a_judge, Room& a_room, std::vector<void*>& a_out, Tally& a_tally, uint32_t a_depth = 0)
	{
		a_room.opened.clear();
		for (uint32_t i = 0; i < a_count && i < kAhead; ++i)
			Expect(a_objects[i], a_kept);
		for (uint32_t i = 0; i < a_count; ++i) {
			if (i + kAhead < a_count)
				Expect(a_objects[i + kAhead], a_kept);
			void* const object = a_objects[i];
			if (!object)
				continue;
			a_tally.seen++;
			const uint32_t flags = Read<uint32_t>(object, kFlagsAt);
			if (flags & kHidden || (Read<uint32_t>(object, kBoundAt + 12) == 0 && !(flags & kAlwaysDraw))) {
				a_tally.outside++;
				continue;
			}
			uint32_t marks = 0;
			if (a_kept) {
				if (const auto* entry = a_kept->Find(object)) {
					marks = entry->marks;
					if (marks & (kWhole | kCached) && !(marks & (kLeave | kOpen)) && (KeptTable::Start(object) + a_turn) % kAgain != 0 &&
						SameWorld(entry->world, static_cast<const std::byte*>(object) + kWorldAt)) {
						a_tally.whole++;
						continue;
					}
				}
			}
			if (a_planes.Any() && !(flags & (kAlwaysDraw | kPreProcessed)) && a_planes.Test(object) == Side::Outside) {
				a_tally.outside++;
				continue;
			}
			if (a_kept) {
				// Nothing known, moved, or its turn to be gone through again
				if (!(marks & (kLeave | kOpen)) && (marks || !a_kept->Full())) {
					marks = a_judge(object);
					a_kept->Put(object, marks);
					a_tally.judged++;
				}
				if (marks == kWhole) {
					a_tally.whole++;
					continue;
				}
				if (marks & kOpen && !(flags & kPreProcessed) && a_depth < kDeepest) {
					a_room.opened.push_back(object);
					continue;
				}
			}
			a_out.push_back(object);
			a_tally.left++;
		}
		if (a_room.opened.empty())
			return;

		// What hangs under the opened ones, all of it as one list: fetched ahead like the first
		auto& opened = a_room.opened;
		auto& under = a_room.under;
		auto& level = a_room.level[a_depth + 1];
		under.clear();
		level.clear();
		for (size_t i = 0; i < opened.size(); ++i) {
			if (i + kAhead < opened.size())
				a_judge.ExpectOpen(opened[i + kAhead]);
			const Children c = a_judge.Open(opened[i]);
			if (!c.count)
				continue;  // faded out, or emptied since: the engine would find nothing in it either
			_mm_prefetch(reinterpret_cast<const char*>(c.first), _MM_HINT_T0);
			under.push_back(c);
			a_tally.opened++;
		}
		for (const auto& c : under)
			level.insert(level.end(), c.first, c.first + c.count);
		if (!level.empty())
			Choose(level.data(), static_cast<uint32_t>(level.size()), a_planes, a_kept, a_turn, a_judge, a_room, a_out, a_tally, a_depth + 1);
	}
}
