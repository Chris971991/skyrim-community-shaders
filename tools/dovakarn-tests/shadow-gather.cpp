// Dovakarn (GPL-3.0, 2026-12-23): tries the sun's look through its lists without the game: a made up scene, Skyrim's own walk
// written down beside it, and the two compared frame by frame while things move, open, fade, come and go. Built and run by itself:
//   cl /nologo /std:c++20 /EHsc /O2 /W4 /I src tools\dovakarn-tests\shadow-gather.cpp /Fe:shadow-gather.exe
// Exit code 0: all held. --cost: what the look costs beside the walk, on this PC (offline, not the game).
// shadow-gather.py builds it, runs it, and then plants faults that it has to find.

#include "Dovakarn/ShadowGather.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>

using namespace DovakarnShadows::Gather;

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const std::string& a_what)
	{
		++checked;
		if (!a_held && ++failed <= 20)
			std::printf("FAILED: %s\n", a_what.c_str());
	}

	// One of Skyrim's objects, with the five numbers where the header looks for them and the rest behind
	struct Object
	{
		alignas(8) std::byte raw[0x140]{};
		Kind kind = Kind::Shape;
		std::vector<void*> under;
		bool animated = false, fadedOut = false;                          // a node
		bool skinned = false, moves = false, blend = false, noShadow = false;  // a shape
		bool fades = false;                                               // a shape: half faded, no pass today

		template <class T>
		T& At(size_t a_at) { return *reinterpret_cast<T*>(raw + a_at); }
		float* World() { return &At<float>(kWorldAt); }
		float* Bound() { return &At<float>(kBoundAt); }
		uint32_t& Flags() { return At<uint32_t>(kFlagsAt); }
	};

	struct Scene
	{
		static Object& O(void* a_object) { return *static_cast<Object*>(a_object); }
		static Kind Of(void* a_object) { return O(a_object).kind; }
		static bool Animated(void* a_object) { return O(a_object).animated; }
		static bool FadedOut(void* a_object) { return O(a_object).fadedOut; }
		static Children Under(void* a_object) { return { O(a_object).under.data(), static_cast<uint32_t>(O(a_object).under.size()) }; }
		static void ExpectOpen(const void* a_object) { _mm_prefetch(static_cast<const char*>(a_object) + offsetof(Object, kind), _MM_HINT_T0); }
		static Shape About(void* a_object)
		{
			const auto& o = O(a_object);
			return { o.skinned, o.animated, o.blend, o.noShadow };
		}
	};

	// Skyrim's walk (76561, 76553, 71083, 70307, 105485): the same arithmetic, in the same order
	struct Walk
	{
		float planes[24]{};
		uint32_t mask = 0;
		std::vector<Object*> found;  // the shapes it registers

		void Object_(Object& a_object)
		{
			if (a_object.Flags() & kHidden)
				return;
			const float* b = a_object.Bound();
			const bool always = a_object.Flags() & kAlwaysDraw;
			if (a_object.At<uint32_t>(kBoundAt + 12) == 0 && !always)
				return;
			const uint32_t before = mask;
			if (a_object.Flags() & kPreProcessed) {
				if (a_object.Flags() & (1u << 20))
					return;
			} else if (!always) {
				for (uint32_t p = 0; p < 6; ++p) {
					if (!(mask & (1u << p)))
						continue;
					const float* pl = planes + p * 4;
					const float d = (pl[1] * b[1] + pl[0] * b[0] + b[2] * pl[2]) - pl[3];
					if (d <= -b[3]) {
						mask = before;
						return;
					}
					if (b[3] <= d)
						mask &= ~(1u << p);
				}
			}
			if (a_object.kind == Kind::Shape)
				found.push_back(&a_object);
			else if (!(a_object.kind == Kind::FadeNode && a_object.fadedOut))
				for (auto* child : a_object.under)
					if (child)
						Object_(Scene::O(child));
			mask = before;
		}
		void List(const std::vector<void*>& a_list)
		{
			const uint32_t all = mask;
			found.clear();
			for (auto* o : a_list)
				if (o)
					Object_(Scene::O(o));
			mask = all;
		}
	};

	std::mt19937 rng{ 20261223 };
	float Rand(float a_lo, float a_hi) { return std::uniform_real_distribution<float>(a_lo, a_hi)(rng); }
	bool Chance(float a_of) { return Rand(0, 1) < a_of; }

	constexpr float kGround = 60000.0f;
	struct World
	{
		std::vector<std::unique_ptr<Object>> all;
		std::vector<void*> roots;
		float odd = 1.0f;  // how much of it is anything but a plain still thing

		Object* New(Kind a_kind)
		{
			all.push_back(std::make_unique<Object>());
			auto* o = all.back().get();
			o->kind = a_kind;
			return o;
		}
		static void Place(Object& a_object, float a_x, float a_y, float a_z, float a_radius)
		{
			float* w = a_object.World();
			for (int i = 0; i < 9; ++i)
				w[i] = Rand(-1, 1);
			w[9] = a_x, w[10] = a_y, w[11] = a_z, w[12] = 1.0f;
			float* b = a_object.Bound();
			b[0] = a_x + Rand(-5, 5), b[1] = a_y + Rand(-5, 5), b[2] = a_z, b[3] = a_radius;
		}
		Object* MakeShape(float a_x, float a_y, float a_z)
		{
			auto* s = New(Kind::Shape);
			Place(*s, a_x, a_y, a_z, Rand(4, 600));
			const float what = Rand(0, 1) / odd;
			s->skinned = what < 0.03f;
			s->moves = what < 0.06f;
			s->blend = what > 0.06f && what < 0.16f;
			s->noShadow = what > 0.16f && what < 0.20f;
			s->animated = what > 0.20f && what < 0.22f;
			s->fades = what > 0.22f && what < 0.24f;
			return s;
		}
		// Bounds of the nodes from what is under them, as the engine keeps them
		static void Grow(Object& a_node)
		{
			float lo[3]{ 1e30f, 1e30f, 1e30f }, hi[3]{ -1e30f, -1e30f, -1e30f };
			bool any = false;
			for (auto* c : a_node.under)
				if (c) {
					auto& child = Scene::O(c);
					if (child.kind != Kind::Shape)
						Grow(child);
					const float* b = child.Bound();
					if (b[3] == 0)
						continue;
					any = true;
					for (int i = 0; i < 3; ++i)
						lo[i] = std::min(lo[i], b[i] - b[3]), hi[i] = std::max(hi[i], b[i] + b[3]);
				}
			float* b = a_node.Bound();
			b[3] = 0;
			if (any) {
				for (int i = 0; i < 3; ++i)
					b[i] = (lo[i] + hi[i]) * 0.5f;
				b[3] = std::sqrt((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1]) + (hi[2] - lo[2]) * (hi[2] - lo[2])) * 0.5f + 1.0f;
			}
		}
		Object* MakeObject(float a_x, float a_y, float a_z, uint32_t a_depth = 0)
		{
			const float what = Rand(0, 1);
			auto* o = New(what < 0.05f * odd ? Kind::Other : what < 0.15f ? Kind::Holder : what < 0.4f ? Kind::Node : Kind::FadeNode);
			Place(*o, a_x, a_y, a_z, 0);
			o->animated = Chance(0.05f * odd);
			o->fadedOut = o->kind == Kind::FadeNode && Chance(0.03f * odd);
			const int n = static_cast<int>(Rand(1, 7));
			for (int i = 0; i < n; ++i) {
				if (Chance(0.05f))
					o->under.push_back(nullptr);
				const float x = a_x + Rand(-300, 300), y = a_y + Rand(-300, 300);
				o->under.push_back(a_depth < 3 && Chance(0.2f) ? MakeObject(x, y, a_z, a_depth + 1) : MakeShape(x, y, a_z));
			}
			if (Chance(0.02f * odd))
				o->Flags() |= kAlwaysDraw;
			if (Chance(0.02f * odd))
				o->Flags() |= kPreProcessed | (Chance(0.5f) ? 1u << 20 : 0);
			if (Chance(0.02f * odd))
				o->Flags() |= kHidden;
			return o;
		}
		void Fill(int a_objects)
		{
			for (int i = 0; i < a_objects; ++i) {
				const float x = Rand(-kGround, kGround), y = Rand(-kGround, kGround), z = Rand(-3000, 3000);
				roots.push_back(Chance(0.1f) ? MakeShape(x, y, z) : MakeObject(x, y, z));
			}
			// the far land: one node, blocks under it, shapes under them
			auto* land = New(Kind::Node);
			Place(*land, 0, 0, 0, 0);
			for (int i = 0; i < 40; ++i)
				land->under.push_back(MakeObject(Rand(-kGround, kGround), Rand(-kGround, kGround), 0));
			roots.push_back(land);
			Bounds();
		}
		void Bounds()
		{
			for (auto* r : roots)
				if (r && Scene::O(r).kind != Kind::Shape)
					Grow(Scene::O(r));
		}
	};

	// Six planes round a box that lies anywhere, turned: a cascade's
	void Box(float (&a_planes)[24], float a_x, float a_y, float a_turn, float a_half, float a_deep)
	{
		const float c = std::cos(a_turn), s = std::sin(a_turn);
		const float axes[3][3]{ { c, s, 0 }, { -s, c, 0 }, { 0, 0, 1 } };
		for (int a = 0; a < 3; ++a) {
			const float at = axes[a][0] * a_x + axes[a][1] * a_y, half = a == 2 ? a_deep : a_half;
			for (int side = 0; side < 2; ++side) {
				float* p = a_planes + (a * 2 + side) * 4;
				const float sign = side ? -1.0f : 1.0f;
				for (int i = 0; i < 3; ++i)
					p[i] = axes[a][i] * sign;
				p[3] = at * sign - half;
			}
		}
	}

	Planes ToPlanes(const Walk& a_walk)
	{
		Planes p;
		p.Set(a_walk.planes, a_walk.mask);
		return p;
	}

	Scene scene;
	Room room;

	// Taking out what lies outside changes nothing that is found, nor its order
	void OutsideOnly()
	{
		uint64_t objects = 0, left = 0, needed = 0;
		for (int round = 0; round < 60; ++round) {
			World w;
			w.Fill(400);
			// bounds a hair before, on and behind a plane
			Walk walk;
			Box(walk.planes, Rand(-30000, 30000), Rand(-30000, 30000), Rand(0, 6.28f), Rand(1500, 26000), 9000);
			walk.mask = Chance(0.8f) ? 0x3F : static_cast<uint32_t>(Rand(0, 63.9f));
			for (int i = 0; i < 200; ++i) {
				auto* s = w.MakeShape(0, 0, 0);
				const float* p = walk.planes + static_cast<int>(Rand(0, 5.99f)) * 4;
				const float r = Rand(1, 300), away = (i % 2 ? Rand(-0.02f, 0.02f) : Rand(-3, 3)) - r;
				float* b = s->Bound();
				for (int k = 0; k < 3; ++k)
					b[k] = p[k] * (p[3] + away);
				b[3] = r;
				w.roots.push_back(s);
			}
			if (round % 3 == 0)
				w.roots[5] = nullptr;
			walk.List(w.roots);
			const auto all = walk.found;
			std::vector<void*> out;
			Tally t;
			Judge<Scene> judge{ nullptr, 0.0f, scene };
			Choose(w.roots.data(), static_cast<uint32_t>(w.roots.size()), ToPlanes(walk), nullptr, round, judge, room, out, t);
			walk.List(out);
			Check(walk.found == all, "outside only: the walk finds something else (round " + std::to_string(round) + ")");
			Check(t.judged == 0 && t.opened == 0 && t.whole == 0, "outside only: objects were gone through");
			Check(t.left == out.size(), "outside only: the count of what is left");
			// whatever is well behind one of its planes is gone, whichever plane that is
			for (auto* what : out) {
				auto* o = static_cast<Object*>(what);
				if (Read<uint32_t>(o, kFlagsAt) & (kAlwaysDraw | kPreProcessed))
					continue;
				for (int p = 0; p < 6; ++p) {
					const float *pl = walk.planes + p * 4, *b = o->Bound();
					if (walk.mask & (1u << p) && pl[0] * b[0] + pl[1] * b[1] + pl[2] * b[2] - pl[3] < -b[3] - 2.0f)
						Check(false, "outside only: an object behind plane " + std::to_string(p) + " was left in");
				}
			}
			for (auto* o : w.roots) {
				if (!o)
					continue;
				Walk one = walk;
				one.List({ o });
				needed += !one.found.empty();
			}
			objects += t.seen;
			left += out.size();
		}
		std::printf("outside only: %llu objects, %llu left, %llu have something in the cascade\n", static_cast<unsigned long long>(objects), static_cast<unsigned long long>(left), static_cast<unsigned long long>(needed));
		Check(left < objects * 7 / 10, "outside only: hardly anything was taken out");
	}

	// The kept map: made in one frame, shown in the next ones, while the scene goes on
	struct Shown
	{
		KeptTable& table;
		std::unordered_map<Object*, std::vector<std::byte>> image;  // the shapes in it, and where they stood
		std::unordered_set<Object*> gathered;

		static std::vector<std::byte> Where(Object& a_object) { return { a_object.raw + kWorldAt, a_object.raw + kWorldAt + kWorldBytes }; }
		static bool Passes(const Object& a_shape) { return !a_shape.blend && !a_shape.noShadow && !a_shape.fades; }

		void Refresh(Walk& a_walk, const std::vector<void*>& a_roots)
		{
			table.Clear();
			image.clear();
			gathered.clear();
			a_walk.List(a_roots);
			for (auto* s : a_walk.found) {
				table.Add(s, kRegistered);
				gathered.insert(s);
			}
			for (auto* s : a_walk.found) {
				if (!Passes(*s))
					continue;
				if (s->skinned || s->moves) {
					table.Add(s, kMoves);
				} else if (table.Add(s, kCached)) {
					image[s] = Where(*s);
				}
			}
		}
		bool Holds(Object* a_shape) const
		{
			const auto it = image.find(a_shape);
			return it != image.end() && it->second == Where(*a_shape);
		}
	};

	void KeptMap()
	{
		auto table = std::make_unique<KeptTable>();
		uint64_t frames = 0, plain = 0, plainLeft = 0, walkedAll = 0, walkedLeft = 0, judged = 0, seen = 0, opened = 0;
		uint32_t latest = 0;
		for (int round = 0; round < 25; ++round) {
			World w;
			w.odd = round % 2 ? 0.1f : 1.0f;
			w.Fill(500);
			Walk walk;
			float x = Rand(-20000, 20000), y = Rand(-20000, 20000), turn = Rand(0, 6.28f);
			Box(walk.planes, x, y, turn, 26000, 9000);
			walk.mask = 0x3F;
			Shown shown{ *table, {}, {} };
			shown.Refresh(walk, w.roots);
			std::unordered_map<Object*, uint32_t> late;  // shapes that ought to be drawn anew, and since when they are not
			const uint32_t start = static_cast<uint32_t>(Rand(0, 1000));
			for (uint32_t frame = 0; frame < 200; ++frame) {
				// The view goes on a little, and turns
				x += Rand(-20, 20), y += Rand(-20, 20), turn += Rand(-0.002f, 0.002f);
				Box(walk.planes, x, y, turn, 26000, 9000);
				if (frame > 2 && frame < 120) {
					for (int i = 0; i < 3; ++i) {
						auto& o = Scene::O(w.roots[static_cast<size_t>(Rand(0, static_cast<float>(w.roots.size()) - 0.01f))]);
						const float what = Rand(0, 1);
						auto move = [](Object& a_o, auto& a_self) -> void {
							a_o.World()[9] += 3.0f;
							a_o.Bound()[0] += 3.0f;
							for (auto* c : a_o.under)
								if (c)
									a_self(Scene::O(c), a_self);
						};
						if (what < 0.3f)
							move(o, move);  // all of it goes
						else if (what < 0.5f && !o.under.empty() && o.under.back())
							move(Scene::O(o.under.back()), move);  // a part of it does, and nothing says so
						else if (what < 0.6f)
							o.Flags() ^= kHidden;
						else if (what < 0.7f && o.kind != Kind::Shape)
							o.under.push_back(w.MakeShape(o.World()[9], o.World()[10], o.World()[11]));  // something new on it
						else if (what < 0.8f && o.kind == Kind::FadeNode)
							o.fadedOut = !o.fadedOut;
						else if (what < 0.9f)
							w.roots.push_back(w.MakeObject(Rand(-kGround, kGround), Rand(-kGround, kGround), 0));
						else
							o.World()[static_cast<int>(Rand(0, 8.99f))] += 1e-4f;  // turned by a hair (its shapes not: only they count)
					}
					w.Bounds();
				}
				walk.List(w.roots);
				const auto all = walk.found;
				std::vector<void*> out;
				Tally t;
				Judge<Scene> judge{ table.get(), 0.0f, scene };
				Choose(w.roots.data(), static_cast<uint32_t>(w.roots.size()), ToPlanes(walk), table.get(), start + frame, judge, room, out, t);
				walk.List(out);
				const std::unordered_set<Object*> got(walk.found.begin(), walk.found.end()), want(all.begin(), all.end());
				bool extra = false, noBit = false;
				for (auto* s : got)
					extra |= !want.contains(s);
				uint32_t lost = 0;
				std::erase_if(late, [&](const auto& l) { return !want.contains(l.first); });
				for (auto* s : all) {
					if (got.contains(s) || shown.Holds(s)) {
						late.erase(s);
						continue;
					}
					if (s->blend) {  // casts nothing, but has to have been in the kept gather to get its bit
						noBit |= !shown.gathered.contains(s) && frame - late.try_emplace(s, frame).first->second > kAgain;
						continue;
					}
					// Moved or new under an object that has not moved: seen when the object's turn comes, never later
					const uint32_t since = late.try_emplace(s, frame).first->second;
					latest = std::max(latest, frame - since);
					lost += frame - since > kAgain || frame == 0;
				}
				Check(!extra, "kept map: something is drawn that Skyrim would not (round " + std::to_string(round) + ", frame " + std::to_string(frame) + ")");
				Check(!noBit, "kept map: a shape that casts nothing lost its bit");
				Check(lost == 0, "kept map: " + std::to_string(lost) + " shadows are missing (round " + std::to_string(round) + ", frame " + std::to_string(frame) + ")");
				// Whatever is drawn into the pre-pass every frame stays with the engine
				for (auto* s : all)
					if (s->noShadow && !got.contains(s) && frame == 0)
						Check(false, "kept map: a shape of the pre-pass was left out");
				++frames;
				walkedAll += all.size();
				walkedLeft += walk.found.size();
				plain += round % 2 ? all.size() : 0;
				plainLeft += round % 2 ? walk.found.size() : 0;
				if (frame) {
					judged += t.judged;
					seen += t.seen;
					opened += t.opened;
				}
			}
		}
		std::printf("kept map: %.0f shapes in the cascade a frame, %.0f of them left to the engine; %.1f of %.0f objects gone through again a frame, %.1f opened; a part that moved by itself waited %u frames at most\n",
			static_cast<double>(walkedAll) / frames, static_cast<double>(walkedLeft) / frames, static_cast<double>(judged) / frames, static_cast<double>(seen) / frames, static_cast<double>(opened) / frames, latest);
		Check(plainLeft * 5 < plain * 2, "kept map: too much of a plain scene is left to the engine: " + std::to_string(plainLeft * 100 / plain) + " in 100");
		Check(judged * 25 < seen, "kept map: too much is gone through again");
	}

	// Small ones, each by itself: what has to be handed to the engine, and as what
	void Cases()
	{
		auto table = std::make_unique<KeptTable>();
		World w;
		w.odd = 0.0f;
		Walk walk;
		Box(walk.planes, 0, 0, 0, 10000, 9000);
		walk.mask = 0x3F;
		const auto shape = [&](float a_x) {
			auto* s = w.MakeShape(a_x, 0, 0);
			s->Bound()[3] = 100;
			return s;
		};
		const auto node = [&](Kind a_kind, std::vector<void*> a_under) {
			auto* o = w.New(a_kind);
			World::Place(*o, 0, 0, 0, 0);
			o->under = std::move(a_under);
			World::Grow(*o);
			return o;
		};
		// The kept map is made with the object as it is; then a_change; then what is left of it for the engine
		const auto left = [&](Object* a_object, auto a_change) {
			const std::vector<void*> roots{ a_object };
			Shown shown{ *table, {}, {} };
			shown.Refresh(walk, roots);
			a_change();
			std::vector<void*> out;
			Tally t;
			Judge<Scene> judge{ table.get(), 0.0f, scene };
			// (a turn that is not the object's own: nothing is gone through again in it)
			Choose(roots.data(), 1, ToPlanes(walk), table.get(), KeptTable::Start(a_object) + 1, judge, room, out, t);
			out.clear();
			Choose(roots.data(), 1, ToPlanes(walk), table.get(), KeptTable::Start(a_object) * 63 + 1, judge, room, out, t);
			return out;
		};
		using Out = std::vector<void*>;
		const auto nothing = [] {};
		{
			auto* o = node(Kind::FadeNode, { shape(0), shape(300) });
			Check(left(o, nothing).empty(), "a plain still thing is left to the engine");
		}
		{
			auto* moving = shape(300);
			moving->moves = true;
			auto* o = node(Kind::FadeNode, { shape(0), moving, shape(600) });
			Check(left(o, nothing) == Out{ moving }, "a house with one moving part: only the part is the engine's");
			o->animated = true;
			Check(left(o, nothing) == Out{ o }, "an animated node is the engine's, whole");
			o->animated = false;
			o->kind = Kind::Holder;
			Check(left(o, nothing) == Out{ o }, "a node the engine asks something first is the engine's, whole");
			o->kind = Kind::Node;
			Check(left(o, [&] { o->Flags() |= kPreProcessed | 1u << 20; }) == Out{ o }, "a node tested by other rules is the engine's, whole");
			o->Flags() = 0;
		}
		{
			auto* o = node(Kind::Other, { shape(0), shape(300) });
			Check(left(o, nothing) == Out{ o }, "another kind of node is the engine's, whole");
			auto* below = node(Kind::FadeNode, { shape(0), node(Kind::Other, { shape(300) }) });
			Check(left(below, nothing) == Out{ below->under[1] }, "another kind of node under a plain one is the engine's");
		}
		{
			auto* part = shape(300);
			auto* o = node(Kind::FadeNode, { shape(0), part });
			Check(left(o, [&] { part->Flags() |= kHidden; }).empty(), "a hidden part is drawn");
			part->Flags() = 0;
			Check(left(o, [&] { o->World()[9] += 1; part->World()[9] += 1; }) == Out{ part }, "a part that went with its house is not drawn anew");
		}
		{
			// nodes in nodes, further down than it goes: what is left there is the engine's, whole
			auto* part = shape(300);
			part->moves = true;
			std::vector<Object*> chain{ node(Kind::Node, { shape(0), part }) };
			for (uint32_t i = 0; i < kDeepest + 3; ++i)
				chain.push_back(node(Kind::Node, { shape(0), chain.back() }));
			Check(left(chain.back(), nothing) == Out{ chain[3] }, "nodes in nodes: it goes as deep as it says, and no deeper");
			Check(left(chain[kDeepest - 1], nothing) == Out{ part }, "nodes in nodes: down to the part that moves");
		}
		{
			auto* small = shape(300);
			small->Bound()[3] = 1;
			small->fades = true;  // no pass at the refresh: for the engine this comes of its size
			auto* o = node(Kind::Holder, { shape(0), small });
			Check(left(o, nothing) == Out{ o }, "a shape without a pass is the engine's");
			std::vector<void*> out;
			Tally t;
			Judge<Scene> judge{ table.get(), 2.0f, scene };
			table->Put(o, 0);
			void* const roots[]{ o };
			Choose(roots, 1, ToPlanes(walk), table.get(), 0, judge, room, out, t);
			Check(out.empty(), "a shape too small for the cascade keeps its house in the engine's hands");
		}
		{
			// Outside every plane, but taken in without a test, or by other rules
			for (const uint32_t flag : { kAlwaysDraw, kPreProcessed }) {
				auto* o = shape(90000);
				o->Flags() |= flag;
				std::vector<void*> out;
				Tally t;
				Judge<Scene> judge{ nullptr, 0.0f, scene };
				void* const roots[]{ o };
				Choose(roots, 1, ToPlanes(walk), nullptr, 0, judge, room, out, t);
				Check(out == Out{ o }, "what is not to be tested was tested");
			}
		}
	}

	// Some room behind the planes: nothing is lost by it, what stands on the edge is in it whatever the last bits say, and what is told of an
	// object beyond them is what the engine does with it
	void RoomRound()
	{
		uint32_t dropped = 0, taken = 0, edge = 0;
		for (int round = 0; round < 40; ++round) {
			Walk frame;
			Box(frame.planes, Rand(-9000, 9000), Rand(-9000, 9000), Rand(0, 6.28f), Rand(1500, 9000), Rand(2000, 9000));
			frame.mask = round % 4 ? 0x3F : 0x2B;
			constexpr float kRoom = 64;
			Walk image = frame, list = frame, none = frame;
			GiveRoom(image.planes, image.mask, kRoom);
			GiveRoom(list.planes, list.mask, 2 * kRoom);
			GiveRoom(none.planes, none.mask, 0);
			Check(!std::memcmp(none.planes, frame.planes, sizeof(none.planes)), "no room: the planes as they were");
			// the engine writes the planes in one frame, in the next two it does not, then the same ones again, then others
			RoomOnce once;
			float planes[24];
			std::memcpy(planes, frame.planes, sizeof(planes));
			for (int f = 0; f < 3; ++f) {
				once.Give(planes, frame.mask, 2 * kRoom);
				Check(!std::memcmp(planes, list.planes, sizeof(planes)), "room given once, frame " + std::to_string(f));
			}
			std::memcpy(planes, frame.planes, sizeof(planes));
			once.Give(planes, frame.mask, 2 * kRoom);
			Check(!std::memcmp(planes, list.planes, sizeof(planes)), "the same planes written again: room again");
			std::memcpy(planes, image.planes, sizeof(planes));
			once.Give(planes, frame.mask, kRoom);
			Check(std::memcmp(planes, image.planes, sizeof(planes)) != 0, "others: room for those");
			for (int p = 0; p < 6; ++p)
				if (!(frame.mask & (1u << p)))
					Check(!std::memcmp(image.planes + p * 4, frame.planes + p * 4, 16), "a plane that is off is left alone");
			const auto takes = [](Walk& a_walk, Object& a_object) {
				a_walk.List({ &a_object });
				return !a_walk.found.empty();
			};
			for (int i = 0; i < 400; ++i) {
				Object o;
				World::Place(o, Rand(-20000, 20000), Rand(-20000, 20000), Rand(-6000, 6000), Rand(4, 600));
				float* b = o.Bound();
				if (i % 2) {  // put on the edge of one plane, give or take a unit
					const int p = i / 2 % 6;
					const float* pl = frame.planes + p * 4;
					const float off = pl[0] * b[0] + pl[1] * b[1] + pl[2] * b[2] - pl[3] + b[3] + Rand(-1, 1);
					for (int c = 0; c < 3; ++c)
						b[c] -= pl[c] * off;
				}
				const bool now = takes(frame, o), inImage = takes(image, o), inList = takes(list, o);
				const float beyond = Beyond(frame.planes, frame.mask, b);
				(now ? taken : dropped)++;
				if (std::fabs(beyond) > 0.02f)
					Check(now == (beyond < 0), "beyond the planes by " + std::to_string(beyond) + ", and the engine " + (now ? "takes it" : "drops it"));
				Check(!now || inImage, "room lost an object");
				Check(!inImage || inList, "the list has less than the image asks for");
				if (std::fabs(beyond) < 1.5f) {
					++edge;
					Check(inImage && inList, "on the edge, and not in the image");
				}
				if (beyond > kRoom + 1)
					Check(!inImage, "further off than the room, and in the image");
			}
		}
		Check(dropped > 1000 && taken > 1000 && edge > 1000, "all kinds were tried: " + std::to_string(taken) + " taken, " + std::to_string(dropped) + " dropped, " + std::to_string(edge) + " on the edge");
	}

	void Table()
	{
		auto table = std::make_unique<KeptTable>();
		std::vector<std::unique_ptr<Object>> objects;
		for (int i = 0; i < 60000; ++i) {
			objects.push_back(std::make_unique<Object>());
			World::Place(*objects.back(), static_cast<float>(i), 0, 0, 1);
		}
		uint32_t in = 0;
		for (auto& o : objects)
			in += table->Add(o.get(), kRegistered);
		Check(in == KeptTable::kMost && table->Full(), "the table takes as many as it says");
		bool found = true, foreign = false;
		for (uint32_t i = 0; i < objects.size(); ++i) {
			const auto* e = table->Find(objects[i].get());
			found &= (e != nullptr) == (i < in);
			foreign |= e && e->what != objects[i].get();
		}
		Check(found && !foreign, "the table finds what is in it, and nothing else");
		Check(table->Add(objects[0].get(), kCached) && table->Find(objects[0].get())->marks == (kRegistered | kCached), "marks add up");
		// Every one of the numbers of where it stands counts
		bool all = true;
		for (size_t bit = 0; bit < kWorldBytes * 8; ++bit) {
			auto& o = *objects[1];
			o.raw[kWorldAt + bit / 8] ^= static_cast<std::byte>(1 << bit % 8);
			all &= !SameWorld(table->Find(&o)->world, o.raw + kWorldAt) && !table->Add(&o, kCached);
			o.raw[kWorldAt + bit / 8] ^= static_cast<std::byte>(1 << bit % 8);
			all &= SameWorld(table->Find(&o)->world, o.raw + kWorldAt);
		}
		Check(all, "a single bit of where it stands is seen");
		table->Put(objects[2].get(), kWhole);
		Check(table->Find(objects[2].get())->marks == (kRegistered | kWhole), "a verdict leaves the other marks");
		table->Put(objects[2].get(), kLeave);
		Check(table->Find(objects[2].get())->marks == (kRegistered | kLeave), "a verdict takes the last one's place");
		table->Clear();
		bool empty = table->Fill() == 0;
		for (auto& o : objects)
			empty &= !table->Find(o.get());
		Check(empty, "an empty table is empty");
	}

	void Cost(size_t a_other, const char* a_what)
	{
		using Clock = std::chrono::steady_clock;
		rng.seed(5);
		World w;
		w.odd = 0.3f;
		w.Fill(6000);
		std::shuffle(w.roots.begin(), w.roots.end(), rng);
		Walk walk;
		Box(walk.planes, 0, 0, 0.4f, 40000, 9000);
		walk.mask = 0x3F;
		auto table = std::make_unique<KeptTable>();
		Shown shown{ *table, {}, {} };
		shown.Refresh(walk, w.roots);
		std::vector<std::byte> other(a_other);
		const auto cold = [&] {
			for (size_t i = 0; i < other.size(); i += 64)
				other[i] = static_cast<std::byte>(std::to_integer<int>(other[i]) + 1);
		};
		double look[3]{}, engine[3]{};
		size_t left = 0, shapes = 0;
		std::vector<void*> out;
		for (int run = 0; run < 12; ++run) {
			for (int way = 0; way < 3; ++way) {  // the walk alone; what lies outside taken out; the kept map
				cold();
				out.clear();
				Tally t;
				Judge<Scene> judge{ table.get(), 0.0f, scene };
				const auto a = Clock::now();
				if (way)
					Choose(w.roots.data(), static_cast<uint32_t>(w.roots.size()), ToPlanes(walk), way == 2 ? table.get() : nullptr, run, judge, room, out, t);
				const auto b = Clock::now();
				walk.List(way ? out : w.roots);
				const auto c = Clock::now();
				if (run >= 2) {
					look[way] += std::chrono::duration<double, std::milli>(b - a).count() / 10;
					engine[way] += std::chrono::duration<double, std::milli>(c - b).count() / 10;
				}
				if (!way)
					shapes = walk.found.size();
				left = out.size();
				if (way == 2 && run == 11)
					std::printf("the kept map's look: %u seen, %u outside, %u whole, %u opened, %u judged, %u left\n", t.seen, t.outside, t.whole, t.opened, t.judged, t.left);
			}
		}
		std::printf("cost, offline, %s: %zu objects, %zu shapes in the cascade: the walk alone %.3f ms; outside taken out %.3f + %.3f; kept map %.3f + %.3f (%zu objects left)\n",
			a_what, w.roots.size(), shapes, engine[0], look[1], engine[1], look[2], engine[2], left);
	}
}

int main(int a_count, char** a_words)
{
	Table();
	Cases();
	RoomRound();
	OutsideOnly();
	KeptMap();
	if (a_count > 1 && std::string(a_words[1]) == "--cost") {
		Cost(512u << 20, "nothing in the processor's memory");
		Cost(2u << 20, "all of it in the large shared one");
	}
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
