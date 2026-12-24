#include "Dovakarn/ShadowSchedule.h"

#include "Dovakarn/ClothWindFsmp.h"
#include "Dovakarn/FarCascadeCache.h"
#include "Dovakarn/ShadowGather.h"
#include "Dovakarn/ShadowGroups.h"
#include "Dovakarn/ShadowStats.h"
#include "Dovakarn/LeafShadows.h"
#include "Dovakarn/SunGather.h"
#include "Dovakarn/ShadowRules.h"
#include "DovakarnShadows.h"
#include "Util.h"

// Dovakarn (GPL-3.0, 2026-12-22): shadow maps drawn every Nth frame, and still casters skipped before the engine builds
// passes for them. All off by default ([Perf], DovakarnShadows.h).
//
// Why: every shadow map costs the main thread twice, once to gather its casters (cull them again, make a BSRenderPass
// for each, sort it in) and once to draw them, and the engine does both for every map every frame.
//
// Engine facts used (SkyrimSE 1.6.1170, read in Ghidra; AE only):
//   Main_RenderPlayerView 36559: +0x1C4 cull and gather (107132), +0x2EC shadow maps (107133), +0x395 depth pre-pass
//     (107139), +0x39C shadow masks (107140), +0x841 the lit scene.
//   107132 +0x3B1 -> 107137: the sun's Accumulate (108488; +0xA8 gathers one cascade, 107602), the focus shadows'
//     (+0x80, 107603), then for each local shadow light (at most 4 with the sun): UpdateCamera, attach to shapes, take the
//     next place in the active list, Accumulate (vtable 0x09). The place's number is the light's bit.
//   107133: starts the jobs that register the main scene, then calls each active light's Render (vtable 0x0A). Both
//     Accumulate and Render add the light's number of maps to a running count: the next light is found with it.
//   BSShaderAccumulator RegisterObject 106567: builds a shape's passes, then for a shadow map's accumulator ORs the map's
//     bit (+0x164) into the shape's light data (+0x1C); the main scene's (+0x160 == 0xFFFF) reads those bits to pick the
//     shape's shadow lights, then clears them. So a map that is not gathered this frame must still leave its bit.
//   107604 draws one map; it takes a free slice (bit mask 391715) when the light has none, and writes the map's
//     world-to-shadow matrix. The mask pass 107140 draws the light's screen mask from that slice and matrix, then gives the
//     slices back (ReturnShadowmaps, vtable 0x0C; the sun's also marks slice 0 free).
//
// Local shadow lights ([Perf] LocalShadowEvery=N, LocalShadowStillEvery=M): a light keeps its slice and matrix, and is
// gathered and drawn every Nth frame (1: every frame), one light after the other; a light with nothing moving in its map
// (no skinned shape or swaying tree, every other shape and the light itself exactly where they were) every Mth. It is
// drawn at once when it moves more than LocalShadowMaxMove units, turns more than a degree, changes radius or place in the active list, was not
// active the frame before, or (a still one) when a skinned shape the main scene draws has come into its reach.
// Which shapes a light reaches is decided by its gather alone (the engine tests nothing else but land), so each gather's
// shapes are written down and a kept map's bit goes to exactly those: a hemisphere or a wall keeps its meaning.
//
// Far sun cascade ([Perf] FarCascadeEvery=N, needs FarCascadeCache=1): between draws the whole cascade is left alone:
// its camera is frozen by the cache already, so its slice and matrix stay right for everything that stands still. Only
// while the view stands still too (ViewHeldSinceFarGather): a turning view brings in ground the last gather had no
// casters for, so then the cascade is gathered and drawn every frame (still ones from the cache as ever).
// What stays: a moving body beyond the near cascade wears its shadow, and its own shade on itself, up to N-1 frames old, and
// never one it has moved more than 8 units from (ShadowRules.h, MoverWatch): then every frame is drawn.
// [Perf] FarCascadeSkipEarly=1: a still caster in the cache gets its bit and nothing else (no passes built, none drawn).
// Known limit: should the cache find at the draw that it cannot use its image after all (its texture has to be made
// again, a self-check switches it off), the casters left out here are missing from the far shadows for that one frame.
// [Perf] FarCascadeSkipObjects=1: an object that is in the cache with all it is made of is not even looked into (SunGather.cpp);
// its shapes get their bit when the main scene registers them, as with a kept cascade.
// [Perf] SunGatherFirst=1: objects outside a cascade are taken out of its list before the engine walks it (SunGather.cpp).
// [Perf] FarCascadeMinTexels=T: casters under T texels across are left out of the far cascade.

namespace DovakarnShadows::Schedule
{
	namespace
	{
		template <class T>
		inline T& At(void* a_base, std::ptrdiff_t a_offset)
		{
			return *reinterpret_cast<T*>(static_cast<std::byte*>(a_base) + a_offset);
		}

		constexpr uint32_t kSlots = 8;
		constexpr uint32_t kMaxBit = 8;            // the property's remembered light bits are its low byte

		// The shapes a light's last gather took in. Filled on the render thread during the gather, read by the main
		// scene's register jobs after it.
		struct ShapeSet
		{
			static constexpr uint32_t kBits = 12;
			static constexpr uint32_t kSize = 1u << kBits;
			struct Entry
			{
				const RE::BSGeometry* geometry;
				uint32_t stamp;
			};
			Entry entries[kSize]{};
			uint32_t stamp = 0;
			uint32_t fill = 0;

			static uint32_t Start(const RE::BSGeometry* a_geometry)
			{
				return static_cast<uint32_t>((reinterpret_cast<uint64_t>(a_geometry) * 0x9E3779B97F4A7C15ull) >> (64 - kBits));
			}
			void Clear()
			{
				fill = 0;
				if (++stamp == 0) {
					std::fill(std::begin(entries), std::end(entries), Entry{});
					stamp = 1;
				}
			}
			bool Add(const RE::BSGeometry* a_geometry)
			{
				for (uint32_t i = Start(a_geometry);; i = (i + 1) & (kSize - 1)) {
					auto& e = entries[i];
					if (e.stamp != stamp) {
						if (fill >= kSize / 4 * 3)
							return false;
						e = { a_geometry, stamp };
						++fill;
						return true;
					}
					if (e.geometry == a_geometry)
						return true;
				}
			}
			bool Contains(const RE::BSGeometry* a_geometry) const
			{
				for (uint32_t i = Start(a_geometry);; i = (i + 1) & (kSize - 1)) {
					const auto& e = entries[i];
					if (e.stamp != stamp)
						return false;
					if (e.geometry == a_geometry)
						return true;
				}
			}
		};

		struct LocalSlot
		{
			RE::NiPointer<RE::BSShadowLight> light;  // our reference: its slice must be given back by us
			uint32_t index = 0;
			uint32_t maps = 0;
			uint32_t usedFrame = 0;
			uint32_t drawnFrame = 0;
			int64_t drawnTicks = 0;
			uint32_t slice = 0;
			bool ownsSlice = false;  // the engine did not take the slice back after the last mask pass
			bool drawn = false;      // its map holds this light's image
			bool held = false;       // this frame
			bool still = false;      // nothing moved between its last two draws, and nothing in it can
			bool listed = false;     // its ShapeSet holds every shape its last gather took in
			RE::NiPoint3 pos{};
			RE::NiMatrix3 rotate{};
			float radius = 0;
			uint64_t signature = 0;
			std::vector<std::pair<const void*, uint64_t>> seen;  // only with ShadowStats: each shape of the last draw and where it stood
			std::string why;                                     // ... and the first one that kept this map from counting as still
		};
		// Never destroyed: the lights they hold belong to the engine, whose memory is gone when the game exits.
		std::array<LocalSlot, kSlots>& slots = *new std::array<LocalSlot, kSlots>();
		std::array<ShapeSet, kSlots>* shapeSets = nullptr;  // made when a local switch is first on (half a megabyte)
		std::atomic<bool> entered[kSlots]{};                // a skinned shape was seen in a kept light's reach, not in its list

		// The local light being gathered and listed: its accumulators, its list, and the thread that may write it.
		std::atomic<ShapeSet*> gatherSet{ nullptr };
		void* gatherAccumulators[2]{};
		uint32_t gatherThread = 0;
		std::atomic<bool> gatherIncomplete{ false };

		// What a kept map's bit is given to: read by the main scene's register jobs, written before they start.
		struct KeptLight
		{
			uint32_t bit;
			const ShapeSet* shapes;
			std::atomic<bool>* entered;
			RE::NiPoint3 pos;
			float radius;
		};
		struct Kept
		{
			uint32_t lights = 0;
			KeptLight light[kSlots]{};
			uint32_t farBit = 0;
			bool farGathered = false;  // only the shapes of the gather the kept map was made from; else all inside the planes
			uint32_t farPlaneMask = 0;
			float farPlanes[24]{};
		};
		Kept kept;
		std::atomic<bool> anyKept{ false };

		// The far cascade's accumulator while it is gathered and something may be left out of it.
		std::atomic<void*> farAccumulator{ nullptr };
		float farMinRadius = 0;
		bool farNoting = false;  // the kept map is about to be made anew: what is gathered for it is written down
		// FarCascadeMinTexels never leaves out a caster of a larger radius than this, in units: a head, a shield or a hand is a
		// shape of its own, and a coarse map (a small one, or a far shadow distance) must not take them off a body's shadow.
		constexpr float kFarMinRadius = 8.0f;

		bool installed = false;
		bool inMaskPass = false;
		Rules::SkyPace skyPace;

		// this light's draw
		bool noteMoving = false;
		uint64_t noteSignature = 0;
		uint32_t notePasses = 0;
		uint32_t noteMovers = 0;  // only with ShadowStats, as the two below
		const RE::BSGeometry* noteMover = nullptr;
		std::vector<std::pair<const RE::BSGeometry*, uint64_t>> noteSeen;

		std::string NameOf(const RE::BSGeometry* a_geometry)
		{
			std::string name = a_geometry && a_geometry->name.c_str() ? a_geometry->name.c_str() : "?";
			for (const RE::NiNode* up = a_geometry ? a_geometry->parent : nullptr; up; up = up->parent)
				if (up->GetUserData()) {
					name += std::format(" of {:08X}", up->GetUserData()->GetFormID());
					break;
				}
			return name;
		}

		// Why this draw does not count as still, in words for the log
		std::string WhyNotStill(const LocalSlot& a_slot)
		{
			if (noteMover)
				return std::format("{} of {} shapes can move by themselves, the first {} ({})", noteMovers, notePasses, NameOf(noteMover),
					noteMover->GetGeometryRuntimeData().skinInstance ? "skinned" : "sways");
			uint32_t changed = 0;
			const RE::BSGeometry* first = nullptr;
			for (const auto& [shape, hash] : noteSeen)
				if (std::ranges::find(a_slot.seen, std::pair<const void*, uint64_t>{ shape, hash }) == a_slot.seen.end()) {
					first = first ? first : shape;
					changed++;
				}
			return std::format("{} of {} shapes stood elsewhere or were new, the first {}; {} the time before", changed, noteSeen.size(), NameOf(first), a_slot.seen.size());
		}

		// statistics since the last log
		uint64_t statFrames = 0, statFarKept = 0, statFarTurned = 0, statFarEarly = 0, statFarSmall = 0, statLocalKept = 0, statLocalDrawn = 0, statSkyDrawn = 0, statSkyKept = 0;
		uint64_t statRedraw[6]{};  // why a light was drawn: new or place changed, moved, radius, due, not keepable, something came in

		uint32_t* FreeSlices()
		{
			static REL::Relocation<uint32_t*> mask{ REL::ID(391715) };
			return mask.get();
		}

		LocalSlot* Find(const RE::BSShadowLight* a_light)
		{
			for (auto& s : slots)
				if (s.light && s.light.get() == a_light)
					return &s;
			return nullptr;
		}

		// How far apart two rotations are: twice the square of the angle between them (radians, small angles). From the
		// entries' differences, so it is exactly 0 for the same rotation and holds for hundredths of a degree.
		float TurnSquared(const RE::NiMatrix3& a_from, const RE::NiMatrix3& a_to)
		{
			float sum = 0;
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c) {
					const float d = a_from.entry[r][c] - a_to.entry[r][c];
					sum += d * d;
				}
			return sum;
		}
		constexpr float TurnLimit(float a_degrees) { return 2.0f * (a_degrees * 0.01745329252f) * (a_degrees * 0.01745329252f); }
		bool SameRotation(const RE::NiMatrix3& a_from, const RE::NiMatrix3& a_to)
		{
			return std::memcmp(a_from.entry, a_to.entry, sizeof(a_from.entry)) == 0;
		}

		// The far cascade's gather takes in casters for the view of its own frame only (its cull planes go round the view's
		// far part), so a kept map has none for ground that has since come into view. Kept while the view has turned and
		// moved no further than this since the last gather: under 5 pixels at the edge of a 3440 wide screen.
		constexpr float kFarKeepTurn = TurnLimit(0.1f);
		constexpr float kFarKeepMove = 24.0f;  // units: a gallop at 30 frames a second
		RE::NiAVObject* viewCamera = nullptr;  // this frame's, only while the frame is culled
		RE::NiMatrix3 farGatherRotate{};
		RE::NiPoint3 farGatherPos{};
		bool farGathered = false;

		bool ViewHeldSinceFarGather()
		{
			return farGathered && viewCamera && TurnSquared(farGatherRotate, viewCamera->world.rotate) <= kFarKeepTurn &&
			       (viewCamera->world.translate - farGatherPos).SqrLength() <= kFarKeepMove * kFarKeepMove;
		}

		// The longest a local light's map is kept, whatever the frame rate: something in it that starts to move (a door, a thing
		// picked up) is seen at its next draw, a tenth of a second at most.
		int64_t KeepTicks()
		{
			static const int64_t ticks = [] {
				LARGE_INTEGER f;
				QueryPerformanceFrequency(&f);
				return f.QuadPart / 10;
			}();
			return ticks;
		}

		constexpr float kLocalTurn = TurnLimit(1.0f);  // a light turned this far on the spot (a spotlight, a half dome) is drawn at once

		bool LocalKeepOn() { return settings.localShadowEvery > 1 || settings.localShadowStillEvery > 1; }

		uint32_t MapsOf(RE::BSShadowLight* a_light) { return a_light->shadowMapCount; }

		// The light still has the slice its image is in (the engine marks a light without one with target -1).
		bool HasItsSlice(const LocalSlot& a_slot)
		{
			const auto& descriptors = a_slot.light->GetRuntimeData().shadowmapDescriptors;
			return a_slot.ownsSlice && !descriptors.empty() && static_cast<int32_t>(descriptors[0].renderTarget) != -1 && descriptors[0].shadowmapIndex == a_slot.slice;
		}

		// Gives a light's slices back the engine's way and forgets it.
		void Release(LocalSlot& a_slot)
		{
			if (a_slot.light && a_slot.ownsSlice)
				a_slot.light->ReturnShadowmaps();  // through the vtable: our hook lets it pass outside the mask pass
			a_slot = LocalSlot{};
		}

		// The light's Accumulate is about to run. True: keep last frame's map (nothing is gathered).
		bool KeepLocal(RE::BSShadowLight* a_light, uint32_t* a_count, uint32_t a_channel)
		{
			auto* slot = Find(a_light);
			if (!LocalKeepOn()) {
				if (slot) {
					slot->usedFrame = frame;  // forgotten when the maps are drawn (Main_ShadowMaps)
					slot->held = false;
				}
				return false;
			}
			if (!shapeSets)
				shapeSets = new std::array<ShapeSet, kSlots>();
			const uint32_t maps = MapsOf(a_light);
			auto* ni = a_light->light.get();
			const uint32_t index = *a_count;
			if (!ni || maps < 1 || maps > 2 || a_light->GetRuntimeData().shadowmapDescriptors.size() < maps || index + maps > kMaxBit ||
				a_light->GetRuntimeData().drawFocusShadows) {
				if (slot) {
					slot->held = false;
					slot->drawn = false;
					slot->listed = false;
					slot->still = false;
					slot->usedFrame = frame;
				}
				statRedraw[4]++;
				return false;
			}
			const RE::NiPoint3 pos = ni->world.translate;
			const float radius = ni->GetLightRuntimeData().radius.x;
			const bool cameIn = slot && entered[slot - slots.data()].exchange(false, std::memory_order_relaxed);
			bool keep = false;
			if (slot && slot->drawn && HasItsSlice(*slot) && slot->usedFrame + 1 == frame && slot->index == index && slot->maps == maps) {
				const uint32_t every = static_cast<uint32_t>(settings.localShadowEvery);
				const bool still = slot->still && !cameIn && pos == slot->pos && SameRotation(ni->world.rotate, slot->rotate);
				const uint32_t limit = std::max(every, still ? static_cast<uint32_t>(settings.localShadowStillEvery) : 1u);
				if (!slot->listed)
					statRedraw[4]++;
				else if (radius != slot->radius)
					statRedraw[2]++;
				else if ((pos - slot->pos).SqrLength() > settings.localShadowMaxMove * settings.localShadowMaxMove ||
						 TurnSquared(slot->rotate, ni->world.rotate) > kLocalTurn)
					statRedraw[1]++;
				else if (frame - slot->drawnFrame >= limit || (frame + a_channel) % limit == 0 || Groups::Ticks() - slot->drawnTicks > KeepTicks())
					statRedraw[cameIn && slot->still ? 5 : 3]++;
				else
					keep = true;
			} else {
				statRedraw[0]++;
			}
			if (!slot) {
				for (auto& s : slots) {
					if (!s.light) {
						slot = &s;
						break;
					}
				}
				if (!slot)
					return false;
				slot->light.reset(a_light);
			}
			slot->usedFrame = frame;
			slot->index = index;
			slot->maps = maps;
			slot->held = keep;
			if (!keep) {
				slot->drawn = false;  // until its Render has run
				slot->listed = false;
				return false;
			}
			*a_count += maps;
			const auto n = slot - slots.data();
			kept.light[kept.lights++] = { 1u << index, &(*shapeSets)[n], &entered[n], pos, radius };
			anyKept.store(true, std::memory_order_release);
			statLocalKept++;
			return true;
		}

		// Around a light's gather: every shape registered with one of its accumulators goes into its list.
		void BeginListing(RE::BSShadowLight* a_light)
		{
			auto* slot = LocalKeepOn() ? Find(a_light) : nullptr;
			if (!slot || !shapeSets || slot->usedFrame != frame || slot->held)
				return;
			auto& descriptors = a_light->GetRuntimeData().shadowmapDescriptors;
			gatherAccumulators[0] = descriptors.size() > 0 ? descriptors[0].shaderAccumulator.get() : nullptr;
			gatherAccumulators[1] = descriptors.size() > 1 ? descriptors[1].shaderAccumulator.get() : nullptr;
			gatherThread = GetCurrentThreadId();
			gatherIncomplete.store(false, std::memory_order_relaxed);
			auto& set = (*shapeSets)[slot - slots.data()];
			set.Clear();
			gatherSet.store(&set, std::memory_order_release);
		}

		void EndListing(RE::BSShadowLight* a_light)
		{
			if (!gatherSet.exchange(nullptr, std::memory_order_acq_rel))
				return;
			if (auto* slot = Find(a_light))
				slot->listed = !gatherIncomplete.load(std::memory_order_relaxed);
		}

		inline uint64_t MixHash(uint64_t a_hash, uint64_t a_value)
		{
			a_hash = (a_hash ^ a_value) * 0x9E3779B97F4A7C15ull;
			return a_hash ^ (a_hash >> 29);
		}

		// Bits of the maps kept this frame, on a shape the main scene is about to register: the shapes the map's own gather
		// would have marked (the light's last list; the far cascade's cull planes, which are this frame's own).
		void MarkKept(RE::BSGeometry* a_geometry)
		{
			auto* property = a_geometry->GetGeometryRuntimeData().shaderProperty.get();
			auto* data = property ? property->lightData : nullptr;
			if (!data)
				return;
			const auto& bound = a_geometry->worldBound;
			uint32_t bits = 0;
			for (uint32_t i = 0; i < kept.lights; ++i) {
				const auto& l = kept.light[i];
				const float distance = (bound.center - l.pos).Length() - bound.radius;
				if (distance > l.radius * 1.75f)
					continue;  // past the corners of any light's cull
				if (l.shapes->Contains(a_geometry))
					bits |= l.bit;
				else if (distance <= l.radius && a_geometry->GetGeometryRuntimeData().skinInstance)
					l.entered->store(true, std::memory_order_relaxed);
			}
			if (kept.farBit) {
				bool inside = true;
				for (uint32_t p = 0; p < 6 && inside; ++p) {
					if (!(kept.farPlaneMask & (1u << p)))
						continue;
					const float* pl = kept.farPlanes + p * 4;
					inside = pl[0] * bound.center.x + pl[1] * bound.center.y + pl[2] * bound.center.z - pl[3] > -bound.radius;
				}
				if (inside && (!kept.farGathered || FarCascadeCache::GatheredForKept(a_geometry)))
					bits |= kept.farBit;
			}
			At<uint32_t>(data, 0x1C) |= bits;
		}

		// A shape the far cascade is about to take in. True: only leave its bit.
		bool SkipInFar(void* a_accumulator, RE::BSGeometry* a_geometry)
		{
			const bool tiny = a_geometry->worldBound.radius < farMinRadius;
			if (!tiny && !FarCascadeCache::CachedAndUnmoved(a_geometry))
				return false;
			auto* property = a_geometry->GetGeometryRuntimeData().shaderProperty.get();
			if (!property)
				return false;
			if (auto* data = property->lightData)
				At<uint32_t>(data, 0x1C) |= At<uint32_t>(a_accumulator, 0x164);
			if (tiny)
				statFarSmall++;
			else
				statFarEarly++;
			return true;
		}

		struct Accumulator_RegisterObject
		{
			static uint64_t thunk(void* a_accumulator, RE::BSGeometry* a_geometry, void* a_arg2)
			{
				if (anyKept.load(std::memory_order_acquire)) {
					if (a_geometry && At<uint32_t>(a_accumulator, 0x160) == 0xFFFF)
						MarkKept(a_geometry);
				}
				if (a_accumulator == farAccumulator.load(std::memory_order_relaxed) && a_accumulator && a_geometry) {
					if (farNoting)
						FarCascadeCache::NoteGathered(a_geometry);
					if (SkipInFar(a_accumulator, a_geometry))
						return 1;
				}
				if (auto* set = gatherSet.load(std::memory_order_acquire); set && a_geometry && a_accumulator &&
					(a_accumulator == gatherAccumulators[0] || a_accumulator == gatherAccumulators[1])) {
					if (GetCurrentThreadId() != gatherThread || !set->Add(a_geometry))
						gatherIncomplete.store(true, std::memory_order_relaxed);  // not a list to go by: drawn every frame
				}
				return func(a_accumulator, a_geometry, a_arg2);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		uint32_t ShadowMapWidth()
		{
			static const uint32_t resolution = [] {
				RE::Setting* setting = nullptr;
				if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton())
					setting = prefs->GetSetting("iShadowMapResolution:Display");
				if (!setting)
					if (auto* ini = RE::INISettingCollection::GetSingleton())
						setting = ini->GetSetting("iShadowMapResolution:Display");
				return setting && setting->GetInteger() > 0 ? static_cast<uint32_t>(setting->GetInteger()) : 2048u;
			}();
			return resolution;
		}

		float FarTexel(const RE::BSShadowLight::ShadowmapDescriptor& a_descriptor)
		{
			const auto& frustum = a_descriptor.camera->GetRuntimeData2().viewFrustum;
			return std::fabs(frustum.fRight - frustum.fLeft) / static_cast<float>(ShadowMapWidth());
		}

		// The main scene's shapes get the far cascade's bit from us (MarkKept) as far as its gather does not come to them.
		void GiveFarBit(RE::BSShadowLight::ShadowmapDescriptor& a_descriptor, uint32_t a_bit, bool a_onlyGathered)
		{
			auto* culler = a_descriptor.cullingProcess;
			kept.farPlaneMask = 0;  // no planes: every shape gets the bit
			if (culler && At<uint8_t>(culler, 0x11F)) {  // the cascade's own planes are what its gather culls with
				std::memcpy(kept.farPlanes, &At<float>(culler, 0xAC), sizeof(kept.farPlanes));
				kept.farPlaneMask = At<uint32_t>(culler, 0x10C);
			}
			kept.farGathered = a_onlyGathered;
			kept.farBit = a_bit;
			anyKept.store(true, std::memory_order_release);
		}

		// A culler's own planes, put back at the end
		constexpr std::ptrdiff_t kPlanes = 0xAC, kPlaneMask = 0x10C, kOwnPlanes = 0x11F;
		struct PlanesAsWere
		{
			void* culler;
			float planes[24];
			uint32_t mask;

			explicit PlanesAsWere(void* a_culler) :
				culler(a_culler), mask(At<uint32_t>(a_culler, kPlaneMask))
			{
				std::memcpy(planes, &At<float>(a_culler, kPlanes), sizeof(planes));
			}
			PlanesAsWere(const PlanesAsWere&) = delete;
			PlanesAsWere& operator=(const PlanesAsWere&) = delete;
			~PlanesAsWere()
			{
				std::memcpy(&At<float>(culler, kPlanes), planes, sizeof(planes));
				At<uint32_t>(culler, kPlaneMask) = mask;
			}
		};

		// The sun's cameras and cull planes for this frame (AE 108496, vtable 0x10, from 107132 just before the jobs of 108492 list the objects the sun can
		// see). Each job's culler gets some room behind its planes: each cascade's gather asks every listed object again with planes of its own,
		// so nothing more is drawn, but an image can be gathered with room of its own (FarCascadeCache::ImagePlanes). While the sun's light is hidden 108496
		// writes no planes.
		struct Sun_UpdateCamera
		{
			static bool thunk(RE::BSShadowDirectionalLight* a_light, const RE::NiCamera* a_view)
			{
				const bool result = func(a_light, a_view);
				if (settings.farCascadeCache && settings.farCascadeRoom > 0) {
					static Gather::RoomOnce given[64];
					auto** cullers = At<void**>(a_light, 0x580);
					for (uint32_t i = 0, count = cullers ? std::min<uint32_t>(At<uint32_t>(a_light, 0x590), static_cast<uint32_t>(std::size(given))) : 0; i < count; ++i)
						if (cullers[i] && At<uint8_t>(cullers[i], kOwnPlanes))
							given[i].Give(&At<float>(cullers[i], kPlanes), At<uint32_t>(cullers[i], kPlaneMask), 2.0f * settings.farCascadeRoom);
				}
				return result;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// One sun cascade is gathered (AE 107602 from 108488 +0xA8).
		struct Sun_GatherCascade
		{
			static void thunk(RE::BSShadowDirectionalLight* a_light, RE::BSShadowLight::ShadowmapDescriptor* a_descriptor, uint32_t* a_count, void* a_cullers, uint32_t a_cullKind)
			{
				const uint32_t cascades = a_light->GetRuntimeData().shadowmapDescriptors.size();
				const uint32_t cascade = CascadeIndexOf(a_light, a_descriptor, UINT32_MAX);
				const bool far_ = cascades >= 2 && cascade == cascades - 1;
				Groups::Scope scope(far_ ? Groups::Group::GatherFar : Groups::Group::GatherNear);
				std::optional<SunGather::Lists> lists;
				if (!far_) {
					if (settings.sunGatherFirst)
						lists.emplace(*a_descriptor, a_cullers, false);
					func(a_light, a_descriptor, a_count, a_cullers, a_cullKind);
					return;
				}
				const bool viewHeld = ViewHeldSinceFarGather();
				if (!viewHeld)
					statFarTurned++;
				const auto decision = FarCascadeCache::Decide(a_light, cascade, frame, viewCamera, viewHeld, ShadowMapWidth());
				if (decision == FarCascadeCache::Decision::Keep) {
					GiveFarBit(*a_descriptor, 1u << *a_count, false);
					++*a_count;
					statFarKept++;
					return;
				}
				if (viewCamera) {
					farGatherRotate = viewCamera->world.rotate;
					farGatherPos = viewCamera->world.translate;
				}
				farGathered = viewCamera != nullptr;
				farMinRadius = (settings.farCascadeMinTexels > 0 && a_descriptor->camera) ? std::min(kFarMinRadius, settings.farCascadeMinTexels * FarTexel(*a_descriptor) * 0.5f) : 0.0f;
				farNoting = settings.farCascadeSkipObjects && decision == FarCascadeCache::Decision::Refresh;
				// An image is gathered with some room round the view's limits (Sun_UpdateCamera has given the objects' lists twice as much)
				std::optional<PlanesAsWere> planes;
				if (auto* culler = a_descriptor->cullingProcess; culler && decision == FarCascadeCache::Decision::Refresh && At<uint8_t>(culler, kOwnPlanes)) {
					planes.emplace(culler);
					FarCascadeCache::ImagePlanes(&At<float>(culler, kPlanes), At<uint32_t>(culler, kPlaneMask));
				}
				if (auto* map = FarCascadeCache::Kept()) {
					GiveFarBit(*a_descriptor, At<uint32_t>(a_descriptor->shaderAccumulator.get(), 0x164), true);
					lists.emplace(*a_descriptor, a_cullers, true, map, farMinRadius);
				} else if (settings.sunGatherFirst) {
					lists.emplace(*a_descriptor, a_cullers, true);
				}
				if (farMinRadius > 0 || farNoting || (settings.farCascadeSkipEarly && decision == FarCascadeCache::Decision::Reuse))
					farAccumulator.store(a_descriptor->shaderAccumulator.get(), std::memory_order_relaxed);
				func(a_light, a_descriptor, a_count, a_cullers, a_cullKind);
				farAccumulator.store(nullptr, std::memory_order_relaxed);
				farNoting = false;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// BSShadowParabolicLight and BSShadowFrustumLight, vtable 0x09, 0x0A and 0x0C.
		template <int Kind>
		struct Local_Accumulate
		{
			static void thunk(RE::BSShadowLight* a_light, uint32_t* a_count, uint32_t a_channel, void* a_scene, uint8_t a_flag)
			{
				Groups::Scope scope(Groups::Group::GatherLocal);
				const int64_t start = Groups::active ? Groups::Ticks() : 0;
				const bool keep = KeepLocal(a_light, a_count, a_channel);
				if (!keep) {
					BeginListing(a_light);
					func(a_light, a_count, a_channel, a_scene, a_flag);
					EndListing(a_light);
				}
				if (Groups::active)
					Groups::LocalGathered(a_light, Groups::Ticks() - start, keep);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		template <int Kind>
		struct Local_Render
		{
			static void thunk(RE::BSShadowLight* a_light, uint32_t* a_index)
			{
				Groups::Scope scope(Groups::Group::MapLocal);
				auto* slot = Find(a_light);
				if (slot && slot->held && slot->usedFrame == frame) {
					a_light->GetRuntimeData().sceneAccumArray.clear();  // what the map's draw does first: this frame's list is spent
					*a_index += slot->maps;
					return;
				}
				const bool noting = slot && slot->usedFrame == frame && settings.localShadowStillEvery > settings.localShadowEvery;
				const bool keepOn = LocalKeepOn();
				if (noting) {
					noteMoving = false;
					noteSignature = 0;
					notePasses = noteMovers = 0;
					noteMover = nullptr;
					noteSeen.clear();
					notingPasses = true;
				}
				const int64_t start = Groups::active ? Groups::Ticks() : 0;
				const uint32_t drawsBefore = Groups::draws[static_cast<size_t>(Groups::Group::MapLocal)];
				func(a_light, a_index);
				notingPasses = false;
				if (slot && keepOn && slot->usedFrame == frame && a_light->GetRuntimeData().shadowmapDescriptors.size() > 0) {
					const auto& descriptor = a_light->GetRuntimeData().shadowmapDescriptors[0];
					const bool wasDrawn = slot->drawnFrame != 0;
					slot->drawn = true;
					slot->drawnFrame = frame;
					slot->drawnTicks = Groups::Ticks();
					slot->slice = descriptor.shadowmapIndex;
					if (auto* ni = a_light->light.get()) {
						slot->pos = ni->world.translate;
						slot->rotate = ni->world.rotate;
						slot->radius = ni->GetLightRuntimeData().radius.x;
					}
					const uint64_t signature = MixHash(noteSignature, notePasses);
					slot->still = noting && wasDrawn && !noteMoving && signature == slot->signature;
					if (Groups::active && noting) {
						if (!slot->still)
							slot->why = WhyNotStill(*slot);
						slot->seen.assign(noteSeen.begin(), noteSeen.end());
					}
					slot->signature = signature;
					statLocalDrawn++;
				}
				if (Groups::active)
					Groups::LocalDrawn(a_light, Groups::Ticks() - start, Groups::draws[static_cast<size_t>(Groups::Group::MapLocal)] - drawsBefore,
						MapsOf(a_light), slot && slot->still);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		template <int Kind>
		struct Local_ReturnShadowmaps
		{
			static void thunk(RE::BSShadowLight* a_light)
			{
				auto* slot = Find(a_light);
				if (slot && inMaskPass && LocalKeepOn() && slot->drawn && slot->usedFrame == frame) {
					slot->ownsSlice = true;  // its map stays for the next frame
					return;
				}
				func(a_light);
				if (slot) {
					slot->ownsSlice = false;
					slot->drawn = false;
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// The cull and gather step: the first shadow work of the frame.
		struct Main_CullAndGather
		{
			static void thunk(void* a_arg)
			{
				if (++frame == 0)
					frame = 1;
				PollSettings();
				DovakarnClothWind::BeforeDrawing();
				Groups::FrameStart();
				SunGather::FrameStart();
				if (Groups::active)
					statFrames++;
				kept.lights = 0;
				kept.farBit = 0;
				anyKept.store(false, std::memory_order_relaxed);
				Groups::Scope scope(Groups::Group::CullSetup);
				viewCamera = static_cast<RE::NiAVObject*>(a_arg);  // 107132's one argument is the world camera
				func(a_arg);
				viewCamera = nullptr;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_LocalShadowLights
		{
			static void thunk()
			{
				Groups::Scope scope(Groups::Group::LocalSetup);
				func();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		template <int Site>
		struct Focus_Gather
		{
			static void thunk(RE::BSShadowLight* a_light)
			{
				Groups::Scope scope(Groups::Group::GatherFocus);
				func(a_light);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Sun_RenderFocus
		{
			static void thunk(RE::BSShadowLight* a_light, void* a_descriptor, uint32_t* a_index, uint32_t a_flags)
			{
				Groups::Scope scope(Groups::Group::MapFocus);
				func(a_light, a_descriptor, a_index, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_ShadowMaps
		{
			static void thunk()
			{
				Groups::Scope scope(Groups::Group::MapsOther);
				// Lights we kept a slice for that are not active this frame, or that are no longer kept: give it back
				// before any light looks for a free one.
				for (auto& s : slots) {
					if (!s.light)
						continue;
					if (s.usedFrame != frame)
						Release(s);
					else if (!LocalKeepOn())
						s = LocalSlot{};  // active: its slice goes back with this frame's mask pass
				}
				func();
				kept.lights = 0;  // the main scene is registered
				kept.farBit = 0;
				anyKept.store(false, std::memory_order_relaxed);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_DepthPrePass
		{
			static void thunk(bool a_arg0, bool a_arg1)
			{
				Groups::Scope scope(Groups::Group::DepthPrePass);
				func(a_arg0, a_arg1);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_ShadowMasks
		{
			static void thunk(bool a_arg)
			{
				Groups::Scope scope(Groups::Group::ShadowMasks);
				inMaskPass = true;
				func(a_arg);
				inMaskPass = false;
				// The sun gives back slice 0 of the shared slices every frame, whoever holds it: ours stay taken.
				for (const auto& s : slots)
					if (s.light && HasItsSlice(s))
						*FreeSlices() &= ~(1u << (s.slice & 0x1F));
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Main_World
		{
			static void thunk(bool a_arg)
			{
				{
					Groups::Scope scope(Groups::Group::World);
					func(a_arg);
				}
				Groups::SceneDone();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		bool IsCall(std::uintptr_t a_site) { return *reinterpret_cast<const uint8_t*>(a_site) == 0xE8; }
	}

	void NotePass(const RE::BSRenderPass* a_pass)
	{
		if (!a_pass || !a_pass->geometry)
			return;
		auto* geometry = a_pass->geometry;
		notePasses++;
		if (noteMoving && !Groups::active)
			return;
		if (geometry->GetGeometryRuntimeData().skinInstance ||
			(a_pass->shaderProperty && a_pass->shaderProperty->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim))) {
			noteMoving = true;
			noteMovers++;
			noteMover = noteMover ? noteMover : geometry;
			return;
		}
		static_assert(sizeof(RE::NiTransform) == 0x34);
		uint64_t words[7]{};
		std::memcpy(words, &geometry->world, sizeof(RE::NiTransform));
		uint64_t h = reinterpret_cast<uint64_t>(geometry);
		for (const auto w : words)
			h = MixHash(h, w);
		noteSignature += h;  // the order passes come in does not matter
		if (Groups::active)
			noteSeen.emplace_back(geometry, h);
	}

	bool DrawSkylightingThisFrame(bool a_reset)
	{
		if (a_reset)
			skyPace.Restart();
		const auto eye = Util::GetEyePosition();
		const bool draw = skyPace.Draw(installed ? settings.skylightingEvery : 1, frame, { eye.x, eye.y, eye.z });
		(draw ? statSkyDrawn : statSkyKept)++;
		return draw;
	}

	void LogStats()
	{
		if (!statFrames)
			return;
		const double f = static_cast<double>(statFrames);
		logger::info("[Dovakarn shadows] kept maps over {} frames: far cascade kept {} (the view had moved in {}); far casters skipped before their passes {:.0f} a frame, too small {:.0f}; "
					 "local maps drawn {}, kept {} (drawn because: new or other place {}, moved {}, radius changed {}, due {}, someone came in {}, not keepable {}); skylighting drawn {}, kept {}",
			statFrames, statFarKept, statFarTurned, statFarEarly / f, statFarSmall / f, statLocalDrawn, statLocalKept, statRedraw[0], statRedraw[1], statRedraw[2], statRedraw[3], statRedraw[5], statRedraw[4],
			statSkyDrawn, statSkyKept);
		for (auto& slot : slots)
			if (slot.light && !slot.why.empty()) {
				logger::info("[Dovakarn shadows] the lamp at ({:.0f}, {:.0f}, {:.0f}) was last drawn with something moving: {}", slot.pos.x, slot.pos.y, slot.pos.z, slot.why);
				slot.why.clear();
			}
		SunGather::LogStats();
		Leaves::LogStats();
		LogPrePass(statFrames);
		ResetStats();
	}

	void ResetStats()
	{
		statFrames = statFarKept = statFarTurned = statFarEarly = statFarSmall = statLocalKept = statLocalDrawn = statSkyDrawn = statSkyKept = 0;
		std::fill(std::begin(statRedraw), std::end(statRedraw), 0ull);
		SunGather::ResetStats();
	}

	void Install()
	{
		if (!REL::Module::IsAE())
			return;
		const auto view = REL::ID(36559).address();
		const auto cull = REL::ID(107132).address();
		const auto lights = REL::ID(107137).address();
		const auto sunGather = REL::ID(108488).address() + 0xA8;
		const auto sunFocus = REL::ID(108489).address() + 0x12B;
		const std::uintptr_t sites[] = { view + 0x1C4, view + 0x2EC, view + 0x395, view + 0x39C, view + 0x841, cull + 0x3B1, lights + 0x80, lights + 0x239, sunGather, sunFocus };
		for (const auto site : sites) {
			if (!IsCall(site)) {
				logger::warn("[Dovakarn shadows] the call at {:X} is not a call: shadow maps are drawn every frame and frame parts are not counted", site - REL::Module::get().base());
				return;
			}
		}
		stl::write_thunk_call<Main_CullAndGather>(view + 0x1C4);
		stl::write_thunk_call<Main_ShadowMaps>(view + 0x2EC);
		stl::write_thunk_call<Main_DepthPrePass>(view + 0x395);
		stl::write_thunk_call<Main_ShadowMasks>(view + 0x39C);
		stl::write_thunk_call<Main_World>(view + 0x841);
		stl::write_thunk_call<Main_LocalShadowLights>(cull + 0x3B1);
		stl::write_thunk_call<Focus_Gather<0>>(lights + 0x80);
		stl::write_thunk_call<Focus_Gather<1>>(lights + 0x239);
		stl::write_thunk_call<Sun_GatherCascade>(sunGather);
		stl::write_thunk_call<Sun_RenderFocus>(sunFocus);
		if (const auto slot = RE::VTABLE_BSShadowDirectionalLight[0].address() + 0x10 * sizeof(void*); *reinterpret_cast<const std::uintptr_t*>(slot) == REL::ID(108496).address())
			stl::write_vfunc<0x10, Sun_UpdateCamera>(RE::VTABLE_BSShadowDirectionalLight[0]);
		else
			logger::warn("[Dovakarn shadows] FarCascadeRoom does without room in the objects' lists: the sun's camera function is not where it was");
		stl::write_vfunc<0x09, Local_Accumulate<0>>(RE::VTABLE_BSShadowParabolicLight[0]);
		stl::write_vfunc<0x0A, Local_Render<0>>(RE::VTABLE_BSShadowParabolicLight[0]);
		stl::write_vfunc<0x0C, Local_ReturnShadowmaps<0>>(RE::VTABLE_BSShadowParabolicLight[0]);
		stl::write_vfunc<0x09, Local_Accumulate<1>>(RE::VTABLE_BSShadowFrustumLight[0]);
		stl::write_vfunc<0x0A, Local_Render<1>>(RE::VTABLE_BSShadowFrustumLight[0]);
		stl::write_vfunc<0x0C, Local_ReturnShadowmaps<1>>(RE::VTABLE_BSShadowFrustumLight[0]);
		stl::detour_thunk<Accumulator_RegisterObject>(REL::RelocationID(0, 106567));
		SunGather::Install();
		installed = true;
		logger::info("[Dovakarn shadows] frame parts and kept maps hooked");
	}
}
