#include "Dovakarn/SunGather.h"

#include "Dovakarn/ShadowGroups.h"
#include "DovakarnShadows.h"

// Dovakarn (GPL-3.0, 2026-12-23): the engine's part of ShadowGather.h.
//
// Engine facts used (SkyrimSE 1.6.1170, read in Ghidra; AE only):
//   Once a frame jobs cull the world for the sun (108492), one culler each (light +0x580, a BSTArray; the culler's list +0x128, a BSTArray).
//     These cullers do not go down into what they find (+0x301D4 is 0), so the lists hold whole objects: a reference's 3D, a piece of
//     land, and two nodes with all of the far land's blocks under them.
//   Then, for each cascade, on the main thread (107602), every object of every list is walked again, its nodes and shapes with it
//     (76561: the first through Process2, which sets the culler's planes, the rest through Process1), and every shape that is
//     inside gets a pass and the cascade's bit (106567). 76561 reads the list's address and size and nothing else, and nobody empties it
//     before the next frame's cull. So for the length of 107602 the list may be another one, of the same objects.
//   Process1 (76553) leaves out an object with radius 0, or wholly behind one of the culler's planes (the cascade's own, descriptor's
//     culler +0xAC, mask +0x10C, when +0x11F is set), unless its flag says to take it in without a test. An object that hangs under a
//     node is put through the same by the node's OnVisible (70307; a BSFadeNode's, 105485, first asks whether it is faded out).
//     None of it writes anything for a shadow map's culler.
//   Which shapes never get a pass in a sun shadow map: the shader property's vtable slot 0x2B says so. The base one (water,
//     sky, particles) and the effect shader's (106877, only for render mode 0xC) return nothing; the lighting one (106517) nothing for
//     refraction, nor for a blended shape that is no blended decal of the kind that writes depth. A lighting shape without
//     the flag for casting shadows does get one, for the pre-pass, every frame: those stay with the engine.

namespace DovakarnShadows::SunGather
{
	namespace
	{
		using namespace Gather;

		template <class T>
		inline T& At(void* a_base, std::ptrdiff_t a_offset)
		{
			return *reinterpret_cast<T*>(static_cast<std::byte*>(a_base) + a_offset);
		}

		static_assert(offsetof(RE::NiAVObject, world) == kWorldAt && sizeof(RE::NiTransform) == kWorldBytes);
		static_assert(offsetof(RE::NiAVObject, worldBound) == kBoundAt);
		static_assert(static_cast<uint32_t>(RE::NiAVObject::Flag::kHidden) == kHidden);

		constexpr std::ptrdiff_t kCullerPlanes = 0xAC, kCullerPlaneMask = 0x10C, kCullerOwnPlanes = 0x11F, kCullerList = 0x128;
		constexpr std::ptrdiff_t kChildren = 0x118, kChildCount = 0x122;           // NiNode
		constexpr std::ptrdiff_t kFadeAmount = 0x100, kCurrentFade = 0x130;        // BSFadeNode
		constexpr std::ptrdiff_t kAlphaFlags = 0x30;                               // NiAlphaProperty: bit 0, blended
		constexpr std::ptrdiff_t kTreeBones[2] = { 0x198, 0x1B0 };                 // BSTreeNode: how many of each

		// A BSTArray as the engine reads it
		struct List
		{
			void** data;
			uint32_t capacity, pad0C;
			uint32_t size, pad14;
		};
		static_assert(sizeof(List) == 0x18);

		constexpr uint32_t kMostCullers = 32;
		List own[kMostCullers]{};                  // the engine's list while ours is in its place
		std::vector<void*>* walked = nullptr;      // ours, one for each culler
		Room* room = nullptr;

		struct Vtables
		{
			std::uintptr_t node = RE::VTABLE_NiNode[0].address();
			std::uintptr_t fade = RE::VTABLE_BSFadeNode[0].address();
			std::uintptr_t leaf = RE::VTABLE_BSLeafAnimNode[0].address();
			std::uintptr_t tree = RE::VTABLE_BSTreeNode[0].address();
			std::uintptr_t multiBound = RE::VTABLE_BSMultiBoundNode[0].address();
			std::uintptr_t ordered = RE::VTABLE_BSOrderedNode[0].address();
			std::uintptr_t lighting = RE::VTABLE_BSLightingShaderProperty[0].address();
			std::uintptr_t effect = RE::VTABLE_BSEffectShaderProperty[0].address();
			std::uintptr_t water = RE::VTABLE_BSWaterShaderProperty[0].address();
			std::uintptr_t sky = RE::VTABLE_BSSkyShaderProperty[0].address();
			std::uintptr_t particle = RE::VTABLE_BSParticleShaderProperty[0].address();
		};
		const Vtables& Kinds()
		{
			static const Vtables kinds;
			return kinds;
		}
		std::uintptr_t KindOf(const void* a_object) { return *static_cast<const std::uintptr_t*>(a_object); }

		// What the engine's objects say of themselves
		struct Scene
		{
			static Gather::Kind Of(void* a_object)
			{
				if (static_cast<RE::NiAVObject*>(a_object)->AsGeometry())
					return Kind::Shape;
				const auto kind = KindOf(a_object);
				const auto& kinds = Kinds();
				if (kind == kinds.fade)
					return Kind::FadeNode;
				if (kind == kinds.node)
					return Kind::Node;
				if (kind == kinds.leaf || kind == kinds.multiBound || kind == kinds.ordered)
					return Kind::Holder;
				// A tree whose branches bend has bones
				return kind == kinds.tree && !At<uint32_t>(a_object, kTreeBones[0]) && !At<uint32_t>(a_object, kTreeBones[1]) ? Kind::Holder : Kind::Other;
			}
			static bool Animated(void* a_node)
			{
				static const RE::BSFixedString behaviour{ "BGED" };
				const auto* node = static_cast<RE::NiAVObject*>(a_node);
				return node->controllers || node->HasExtraData(behaviour);
			}
			static bool FadedOut(void* a_node) { return !(At<float>(a_node, kCurrentFade) > 0.0f) || At<float>(a_node, kFadeAmount) == 0.0f; }
			static Children Under(void* a_node) { return { At<void**>(a_node, kChildren), At<uint16_t>(a_node, kChildCount) }; }
			static void ExpectOpen(const void* a_node)
			{
				_mm_prefetch(static_cast<const char*>(a_node), _MM_HINT_T0);
				_mm_prefetch(static_cast<const char*>(a_node) + kFadeAmount, _MM_HINT_T0);
				_mm_prefetch(static_cast<const char*>(a_node) + kCurrentFade, _MM_HINT_T0);
			}
			static Shape About(void* a_shape)
			{
				using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
				auto* shape = static_cast<RE::NiAVObject*>(a_shape)->AsGeometry();
				const auto& data = shape->GetGeometryRuntimeData();
				auto* property = data.shaderProperty.get();
				Shape about;
				about.skinned = data.skinInstance != nullptr;
				about.animated = shape->controllers != nullptr;
				if (!property)
					return about;
				about.noShadow = !property->flags.any(Flag::kCastShadows);
				// (the facts at the top)
				const auto kind = KindOf(property);
				const auto& kinds = Kinds();
				if (kind == kinds.effect || kind == kinds.water || kind == kinds.sky || kind == kinds.particle) {
					about.neverCasts = true;
				} else if (kind == kinds.lighting) {
					auto* alpha = data.alphaProperty.get();
					const bool blended = alpha && At<uint8_t>(alpha, kAlphaFlags) & 1;
					about.neverCasts = property->flags.any(Flag::kTempRefraction, Flag::kRefraction) ||
					                   (blended && !(property->flags.any(Flag::kHairTint) && property->flags.any(Flag::kDecal, Flag::kDynamicDecal)));
				}
				return about;
			}
		};

		// ---- numbers for the log ----
		struct Sums
		{
			uint64_t seen = 0, outside = 0, whole = 0, opened = 0, judged = 0, left = 0;
			int64_t ticks = 0, worst = 0;
			uint64_t frames = 0;
		};
		Sums sums[3];  // near; far, drawn anew; far, from the kept map
		constexpr const char* kSumNames[3] = { "near", "far drawn anew", "far kept" };
		uint64_t why[kWhyCount]{};
		uint32_t fill = 0;

		// The main scene's own cull jobs, which the main thread waits for after the gathers
		std::atomic<int64_t> jobFirst{ 0 }, jobLast{ 0 }, jobLongest{ 0 }, jobAll{ 0 };
		std::atomic<uint32_t> jobs{ 0 };
		int64_t frameStart = 0;
		struct JobSums
		{
			double first = 0, last = 0, longest = 0, all = 0;
			uint64_t jobs = 0, frames = 0;
		};
		JobSums jobSums;

		void Most(std::atomic<int64_t>& a_of, int64_t a_value)
		{
			for (int64_t was = a_of.load(std::memory_order_relaxed); was < a_value && !a_of.compare_exchange_weak(was, a_value, std::memory_order_relaxed);) {}
		}

		// AE 106924, from the first job (107134) and from the others (107135)
		template <int Site>
		struct Main_CullJob
		{
			static void thunk(void* a_work)
			{
				if (!Groups::active) {
					func(a_work);
					return;
				}
				const int64_t start = Groups::Ticks();
				func(a_work);
				const int64_t end = Groups::Ticks();
				int64_t none = 0;
				jobFirst.compare_exchange_strong(none, start, std::memory_order_relaxed);
				Most(jobLast, end);
				Most(jobLongest, end - start);
				jobAll.fetch_add(end - start, std::memory_order_relaxed);
				jobs.fetch_add(1, std::memory_order_relaxed);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	Lists::Lists(RE::BSShadowLight::ShadowmapDescriptor& a_descriptor, void* a_cullers, bool a_far, Gather::KeptTable* a_kept, float a_smallest) :
		cullers(a_cullers)
	{
		if (!a_cullers)
			return;
		const auto& all = *static_cast<const List*>(a_cullers);
		if (!all.data || all.size == 0 || all.size > kMostCullers)
			return;
		const int64_t start = Groups::active ? Groups::Ticks() : 0;

		Planes planes;
		planes.Clear();
		if (auto* culler = a_descriptor.cullingProcess; culler && At<uint8_t>(culler, kCullerOwnPlanes))
			planes.Set(&At<float>(culler, kCullerPlanes), At<uint32_t>(culler, kCullerPlaneMask));
		if (!planes.Any() && !a_kept)
			return;

		if (!walked)
			walked = new std::vector<void*>[kMostCullers], room = new Room();
		static uint32_t turn = 0;
		if (a_kept)
			++turn;
		Scene scene;
		Judge<Scene> judge{ a_kept, a_smallest, scene };
		Tally tally;
		for (uint32_t i = 0; i < all.size; ++i) {
			auto& list = At<List>(all.data[i], kCullerList);
			if (!list.data || list.size == 0)
				continue;
			auto& ours = walked[i];
			ours.clear();
			Choose(list.data, list.size, planes, a_kept, turn, judge, *room, ours, tally);
			own[i] = list;
			list.data = ours.data();
			list.size = static_cast<uint32_t>(ours.size());
			changed |= 1u << i;
		}

		if (Groups::active) {
			auto& s = sums[!a_far ? 0 : a_kept ? 2 : 1];
			const int64_t took = Groups::Ticks() - start;
			s.frames++;
			s.ticks += took;
			s.worst = std::max(s.worst, took);
			s.seen += tally.seen;
			s.outside += tally.outside;
			s.whole += tally.whole;
			s.opened += tally.opened;
			s.judged += tally.judged;
			s.left += tally.left;
			for (uint32_t w = 0; w < kWhyCount; ++w)
				why[w] += judge.counts[w];
			if (a_kept)
				fill = a_kept->Fill();
		}
	}

	Lists::~Lists()
	{
		for (uint32_t i = 0; changed; ++i, changed >>= 1) {
			if (!(changed & 1))
				continue;
			auto& list = At<List>(static_cast<const List*>(cullers)->data[i], kCullerList);
			list.data = own[i].data;
			list.size = own[i].size;
		}
	}

	void FrameStart()
	{
		if (!Groups::active)
			return;
		// the frame before this one
		if (const uint32_t n = jobs.exchange(0, std::memory_order_relaxed); n && frameStart) {
			jobSums.frames++;
			jobSums.jobs += n;
			jobSums.first += static_cast<double>(jobFirst.load(std::memory_order_relaxed) - frameStart);
			jobSums.last += static_cast<double>(jobLast.load(std::memory_order_relaxed) - frameStart);
			jobSums.longest += static_cast<double>(jobLongest.load(std::memory_order_relaxed));
			jobSums.all += static_cast<double>(jobAll.load(std::memory_order_relaxed));
		}
		jobFirst.store(0, std::memory_order_relaxed);
		jobLast.store(0, std::memory_order_relaxed);
		jobLongest.store(0, std::memory_order_relaxed);
		jobAll.store(0, std::memory_order_relaxed);
		frameStart = Groups::Ticks();
	}

	void LogStats()
	{
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		const double ms = 1000.0 / static_cast<double>(frequency.QuadPart);
		for (int i = 0; i < 3; ++i) {
			const auto& s = sums[i];
			if (!s.frames)
				continue;
			const double f = static_cast<double>(s.frames);
			logger::info("[Dovakarn shadows] sun's lists, {} ({} frames): looked through in {:.3f} ms (worst {:.3f}), {:.0f} objects a frame: outside {:.0f}, in the kept map {:.0f}, "
						 "opened {:.0f}, left to the engine {:.0f}; walked through to find out {:.1f}",
				kSumNames[i], s.frames, s.ticks * ms / f, s.worst * ms, s.seen / f, s.outside / f, s.whole / f, s.opened / f, s.left / f, s.judged / f);
		}
		if (sums[2].frames) {
			std::string reasons;
			for (uint32_t w = 1; w < kWhyCount; ++w)
				if (why[w])
					reasons += fmt::format("{}{} {}", reasons.empty() ? "" : ", ", kWhyNames[w], why[w]);
			logger::info("[Dovakarn shadows] objects walked through since the last line: {} wholly in the kept map; not, for the first thing found: {}; the table holds {} of {}",
				why[kNothing], reasons.empty() ? "none" : reasons, fill, KeptTable::kMost);
		}
		if (jobSums.frames) {
			const double f = static_cast<double>(jobSums.frames);
			logger::info("[Dovakarn shadows] the main scene's cull, {:.0f} jobs: the first began {:.3f} ms into the cull and gather step, the last ended at {:.3f}; the longest {:.3f}, all together {:.3f}",
				jobSums.jobs / f, jobSums.first * ms / f, jobSums.last * ms / f, jobSums.longest * ms / f, jobSums.all * ms / f);
		}
	}

	void ResetStats()
	{
		for (auto& s : sums)
			s = Sums{};
		std::fill(std::begin(why), std::end(why), 0ull);
		jobSums = JobSums{};
		jobs.store(0, std::memory_order_relaxed);
		frameStart = 0;
	}

	void Install()
	{
		const std::uintptr_t first = REL::ID(107134).address() + 0x15, others = REL::ID(107135).address() + 0x9;
		for (const auto site : { first, others }) {
			if (*reinterpret_cast<const uint8_t*>(site) != 0xE8) {
				logger::warn("[Dovakarn shadows] the main scene's cull jobs are not timed: the call at {:X} is not a call", site - REL::Module::get().base());
				return;
			}
		}
		stl::write_thunk_call<Main_CullJob<0>>(first);
		stl::write_thunk_call<Main_CullJob<1>>(others);
	}
}
