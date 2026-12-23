#include "Dovakarn/ShadowStats.h"

#include "DovakarnShadows.h"
#include "Dovakarn/FarCascadeCache.h"
#include "Dovakarn/LeafShadows.h"
#include "Dovakarn/PassOrder.h"
#include "Dovakarn/ShadowGroups.h"
#include "Dovakarn/ShadowSchedule.h"
#include "Features/LightLimitFix.h"

// Dovakarn (GPL-3.0, 2026-12-19). Measures what the sun shadow cascades cost the main thread and what they draw:
// per cascade, the time spent in its render call, the passes by call site and by kind of caster, and how often
// the same mesh repeats (the prize for instanced shadow casters). Logs averages every 600 frames when
// [Perf] ShadowStats=2. Costs one predictable branch per pass when off.
//
// Engine layout used (1.6.1170, read in Ghidra; AE only, the counters stay off on other runtimes):
//   BSShadowDirectionalLight +0x140 cascade count, +0x148 ShadowMapData array (0xF0 each), +0x560 sun direction.
//   ShadowMapData +0x00 world-to-shadow matrix (written by the cascade render), +0x40 cascade NiCamera,
//   +0x48 its BSShaderAccumulator, +0x54 render target, +0x58 slice, +0xCC texel scale, +0xD0..0xDC viewport,
//   +0xE0 the cascade's culler.
//   NiCamera +0x7C world rotate, +0xA0 world translate, +0xAC world scale, +0x150 frustum
//   (l, r, t, b, n, f, ortho), +0x174 port.

namespace DovakarnShadows
{
	namespace
	{
		constexpr uint32_t kMaxCascades = 3;
		constexpr uint32_t kLogFrames = 600;
		constexpr uint32_t kTableBits = 14;
		constexpr uint32_t kTableSize = 1u << kTableBits;
		constexpr uint32_t kTableMaxFill = kTableSize * 3 / 4;

		struct Slot
		{
			uint64_t key;
			uint32_t stamp;
			uint32_t count;
		};

		struct KeyTable
		{
			Slot slots[kTableSize];
			uint32_t fill = 0;

			// Returns the slot's count after this insert, or 0 when the table is full.
			uint32_t Add(uint64_t a_key, uint32_t a_stamp)
			{
				uint32_t i = static_cast<uint32_t>((a_key * 0x9E3779B97F4A7C15ull) >> (64 - kTableBits));
				for (;;) {
					auto& s = slots[i];
					if (s.stamp != a_stamp) {
						if (fill >= kTableMaxFill)
							return 0;
						s.stamp = a_stamp;
						s.key = a_key;
						s.count = 1;
						++fill;
						return 1;
					}
					if (s.key == a_key)
						return ++s.count;
					i = (i + 1) & (kTableSize - 1);
				}
			}
		};

		struct CascadeSums
		{
			double microseconds = 0;
			uint64_t frames = 0;
			uint64_t passes = 0;
			uint64_t bySite[5]{};
			uint64_t byKind[static_cast<size_t>(CasterKind::Count)]{};
			uint64_t distinctMeshes = 0;
			uint64_t distinctDraws = 0;
			uint64_t passesInRepeatedDraws = 0;       // passes whose (mesh, technique, material) repeats this frame
			uint64_t stillPassesInRepeatedDraws = 0;  // the same, Static and Tree only
			uint64_t tableFull = 0;
		};

		struct CascadeFrame
		{
			KeyTable meshes;
			KeyTable draws;
			uint32_t stamp = 0;
			LARGE_INTEGER start{};
		};

		CascadeSums sums[kMaxCascades];
		CascadeFrame* frames = nullptr;  // allocated on first use (about 1.5 MB)
		double prePassMicroseconds[kMaxCascades]{};
		uint64_t prePassCalls[kMaxCascades]{};
		uint32_t loggedFrames = 0;
		double qpcToMicroseconds = 0;
		bool runtimeOk = false;

		inline uint64_t Mix(uint64_t a_hash, uint64_t a_value)
		{
			a_hash ^= a_value + 0x9E3779B97F4A7C15ull + (a_hash << 6) + (a_hash >> 2);
			return a_hash;
		}

		template <class T>
		inline T& At(void* a_base, std::ptrdiff_t a_offset)
		{
			return *reinterpret_cast<T*>(static_cast<std::byte*>(a_base) + a_offset);
		}

		void LogCamera(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
		{
			auto* data = At<std::byte*>(a_light, 0x148) + a_cascade * 0xF0;
			auto* camera = At<RE::NiCamera*>(data, 0x40);
			if (!camera)
				return;
			const float* frustum = &At<float>(camera, 0x150);
			const float* translate = &At<float>(camera, 0xA0);
			const float* port = &At<float>(camera, 0x174);
			const float* m = &At<float>(data, 0x00);
			const float* sun = &At<float>(a_light, 0x560);
			logger::info("[Dovakarn shadows] cascade {} camera at ({:.0f}, {:.0f}, {:.0f}) scale {:.3f}; frustum l {:.3f} r {:.3f} t {:.3f} b {:.3f} n {:.1f} f {:.1f} ortho {}; "
						 "port {:.3f} {:.3f} {:.3f} {:.3f}; texel scale {:.3f}; viewport {} {} {} {}; target {} slice {}; "
						 "sun ({:.4f}, {:.4f}, {:.4f}); matrix rows ({:.6f} {:.6f} {:.6f} {:.3f}) ({:.6f} {:.6f} {:.6f} {:.3f}) ({:.8f} {:.8f} {:.8f} {:.5f})",
				a_cascade, translate[0], translate[1], translate[2], At<float>(camera, 0xAC),
				frustum[0], frustum[1], frustum[2], frustum[3], frustum[4], frustum[5], At<uint8_t>(camera, 0x168),
				port[0], port[1], port[2], port[3], At<float>(data, 0xCC),
				At<uint32_t>(data, 0xD0), At<uint32_t>(data, 0xD4), At<uint32_t>(data, 0xD8), At<uint32_t>(data, 0xDC),
				At<int32_t>(data, 0x54), At<int32_t>(data, 0x58),
				sun[0], sun[1], sun[2],
				m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
		}

		// What the sun's caster cull starts from, for the time-change drop (a staff time change left 13-43 passes until a
		// cell reload, 20/12). Engine layout (1.6.1170, Ghidra 108492/107132/76553/108496):
		//   415016 job-thread count; 415017 per-thread root lists (BSTArray, 0x18 each) that both the sun cull and the
		//   main cull walk; light +0x47 cull mode bit (mode 3 + bit), +0x580 cullers (one per thread), +0x590 count;
		//   culler +0x3C NiFrustumPlanes (planes, active mask +0x9C), +0xAC custom planes (mask +0x10C), +0x11C..+0x11F
		//   flags, +0x30198 cull mode, +0x301A0 compound frustum. NiAVObject +0xE4 world bound centre, +0xF0 radius,
		//   +0xF4 flags.
		struct CullWalk
		{
			const float* planes = nullptr;  // 6 planes of (normal, constant)
			uint32_t mask = 0;
			uint64_t nodes = 0, shapes = 0, hidden = 0, zeroRadius = 0, outside = 0, castFlag = 0, castInside = 0, flag12 = 0, flag20 = 0;
		};

		bool InsidePlanes(const CullWalk& a_walk, const float* a_center, float a_radius)
		{
			if (!a_walk.planes || !a_walk.mask)
				return true;
			for (uint32_t p = 0; p < 6; ++p) {
				if (!(a_walk.mask & (1u << p)))
					continue;
				const float* pl = a_walk.planes + p * 4;
				if (pl[0] * a_center[0] + pl[1] * a_center[1] + pl[2] * a_center[2] - pl[3] <= -a_radius)
					return false;
			}
			return true;
		}

		void Walk(CullWalk& a_walk, RE::NiAVObject* a_object, uint32_t a_depth)
		{
			if (!a_object || a_depth > 24 || a_walk.nodes + a_walk.shapes > 400000)
				return;
			const auto flags = At<uint32_t>(a_object, 0xF4);
			if (flags & 1) {
				++a_walk.hidden;
				return;
			}
			if (flags & (1u << 12))
				++a_walk.flag12;
			if (flags & (1u << 20))
				++a_walk.flag20;
			const float* center = &At<float>(a_object, 0xE4);
			const float radius = At<float>(a_object, 0xF0);
			if (auto* geometry = a_object->AsGeometry()) {
				++a_walk.shapes;
				if (radius == 0.0f)
					++a_walk.zeroRadius;
				const bool inside = InsidePlanes(a_walk, center, radius);
				if (!inside)
					++a_walk.outside;
				auto* property = geometry->GetGeometryRuntimeData().shaderProperty.get();
				if (property && property->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kCastShadows)) {
					++a_walk.castFlag;
					if (inside)
						++a_walk.castInside;
				}
				return;
			}
			if (auto* node = a_object->AsNode()) {
				++a_walk.nodes;
				for (auto& child : node->GetChildren())
					Walk(a_walk, child.get(), a_depth + 1);
			}
		}

		void LogCullInput(RE::BSShadowDirectionalLight* a_light)
		{
			static REL::Relocation<uint32_t*> threadCount{ REL::ID(415016) };
			// 415017 holds a POINTER to the lists (36643 indexes "DAT + i * 3" as longlong*); in game 20/12 reading the
			// variable itself as the array crashed on a junk root (0x100)
			static REL::Relocation<std::byte**> rootListsVar{ REL::ID(415017) };
			std::byte* rootLists = *rootListsVar;
			if (!rootLists) {
				logger::info("[Dovakarn shadows] sun cull input: no root lists this frame");
				return;
			}
			const auto plausible = [](const void* a_p) { return reinterpret_cast<std::uintptr_t>(a_p) > 0x10000 && (reinterpret_cast<std::uintptr_t>(a_p) & 0x7) == 0; };
			auto** cullers = At<std::byte**>(a_light, 0x580);
			const uint32_t cullerCount = At<uint32_t>(a_light, 0x590);
			std::byte* culler = (cullers && cullerCount) ? cullers[0] : nullptr;
			const uint32_t lists = std::min<uint32_t>(*threadCount, 64);
			uint64_t roots = 0, rootsInside = 0, rootsZero = 0;
			CullWalk walk;
			if (culler) {
				walk.planes = &At<float>(culler, 0xAC);
				walk.mask = At<uint32_t>(culler, 0x10C);
			}
			for (uint32_t i = 0; i < lists; ++i) {
				auto* list = rootLists + i * 0x18;
				auto** data = At<RE::NiAVObject**>(list, 0x00);
				const uint32_t size = At<uint32_t>(list, 0x10);
				if (size == 0)
					continue;
				if (!plausible(data) || size > At<uint32_t>(list, 0x08)) {
					logger::info("[Dovakarn shadows] sun cull input: list {} does not look like an array (data {}, size {}, capacity {}): stopped",
						i, static_cast<const void*>(data), size, At<uint32_t>(list, 0x08));
					return;
				}
				for (uint32_t j = 0; j < size && j < 100000; ++j) {
					auto* root = data[j];
					if (!plausible(root))
						continue;
					++roots;
					const float radius = At<float>(root, 0xF0);
					if (radius == 0.0f)
						++rootsZero;
					if (InsidePlanes(walk, &At<float>(root, 0xE4), radius))
						++rootsInside;
					Walk(walk, root, 0);
				}
			}
			logger::info("[Dovakarn shadows] sun cull input: light mode bit {} flag558 {} cullers {} sunUpdate {:.3f} moved {}; "
						 "culler mode {} compound {} active {:#x} custom mask {:#x}/{:#x} flags {} {} {} {}; lists {} roots {} (inside custom planes {}, radius 0 {}); "
						 "under them nodes {} shapes {} hidden {} radius-0 shapes {} shapes outside {} cast-shadow shapes {} (inside {}) flag12 {} flag20 {}",
				At<uint8_t>(a_light, 0x47), At<uint8_t>(a_light, 0x558), cullerCount, At<float>(a_light, 0x5B0), At<uint32_t>(a_light, 0x5B4),
				culler ? At<uint32_t>(culler, 0x30198) : 0, static_cast<const void*>(culler ? At<void*>(culler, 0x301A0) : nullptr),
				culler ? At<uint32_t>(culler, 0x9C) : 0, culler ? At<uint32_t>(culler, 0x10C) : 0, culler ? At<uint32_t>(culler, 0x110) : 0,
				culler ? At<uint8_t>(culler, 0x11C) : 0, culler ? At<uint8_t>(culler, 0x11D) : 0, culler ? At<uint8_t>(culler, 0x11E) : 0, culler ? At<uint8_t>(culler, 0x11F) : 0,
				lists, roots, rootsInside, rootsZero,
				walk.nodes, walk.shapes, walk.hidden, walk.zeroRadius, walk.outside, walk.castFlag, walk.castInside, walk.flag12, walk.flag20);
			if (culler) {
				const float* p = &At<float>(culler, 0xAC);
				const float* q = &At<float>(culler, 0x3C);
				logger::info("[Dovakarn shadows] sun cull planes: custom ({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}) "
							 "({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}); camera planes ({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}) "
							 "({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f}) ({:.3f} {:.3f} {:.3f} {:.0f})",
					p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15], p[16], p[17], p[18], p[19], p[20], p[21], p[22], p[23],
					q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7], q[8], q[9], q[10], q[11], q[12], q[13], q[14], q[15], q[16], q[17], q[18], q[19], q[20], q[21], q[22], q[23]);
			}
		}

		void LogAndReset(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascades)
		{
			// Tracing aid only, its own switch: the walk is a hitch every 600 frames, so never on during a reading. The
			// roots are the lists' own references (36643 takes a reference as it adds them, read in Ghidra), and the walk runs on the main
			// thread after this frame's update, so no cell or reference detaches under it.
			if (settings.logSunCullInput)
				LogCullInput(a_light);
			for (uint32_t c = 0; c < a_cascades && c < kMaxCascades; ++c) {
				auto& s = sums[c];
				if (s.frames == 0)
					continue;
				const double f = static_cast<double>(s.frames);
				const auto k = [&](CasterKind a_kind) { return s.byKind[static_cast<size_t>(a_kind)] / f; };
				logger::info("[Dovakarn shadows] cascade {} over {} frames: {:.3f} ms main thread; {:.0f} passes a frame "
							 "(site 1 {:.0f}, site 2 {:.0f}, site 3 {:.0f}, geometry groups {:.0f}); static {:.0f}, tree {:.0f}, "
							 "no reference {:.0f}, actor {:.0f}, other reference {:.0f}, skinned {:.0f}; distinct meshes {:.0f}, "
							 "distinct draws {:.0f}, passes in repeated draws {:.0f} (static and tree {:.0f}); table full {}",
					c, s.frames, s.microseconds / f / 1000.0, s.passes / f,
					s.bySite[1] / f, s.bySite[2] / f, s.bySite[3] / f, s.bySite[4] / f,
					k(CasterKind::Static), k(CasterKind::Tree), k(CasterKind::NoRef), k(CasterKind::Actor),
					k(CasterKind::OtherRef), k(CasterKind::Skinned),
					s.distinctMeshes / f, s.distinctDraws / f, s.passesInRepeatedDraws / f, s.stillPassesInRepeatedDraws / f,
					s.tableFull);
				if (prePassCalls[c])
					logger::info("[Dovakarn shadows] cascade {} shadow-casting pre-pass: {:.3f} ms a frame over {} calls", c,
						prePassMicroseconds[c] / f / 1000.0, prePassCalls[c]);
				prePassMicroseconds[c] = 0;
				prePassCalls[c] = 0;
				LogCamera(a_light, c);
				s = CascadeSums{};
			}
			FarCascadeCache::LogStats();
		}
	}

	namespace
	{
		void LogSettings(const char* a_what)
		{
			logger::info("[Dovakarn shadows] {}: ShadowStats={} FarCascadeCache={} FarCascadeCacheSeconds={:.1f} FarCascadeEvery={} FarCascadeSkipEarly={} FarCascadeSkipObjects={} FarCascadeTurnWait={} FarCascadeCacheTrees={} FarCascadeTrunks={} FarCascadeFrom={} FarCascadeRoom={:.0f} SunGatherFirst={} LeafShadows={} PrePassSorted={} "
						 "FarCascadeMinTexels={:.1f} LocalShadowEvery={} LocalShadowStillEvery={} LocalShadowMaxMove={:.1f} SkylightingEvery={} SkylightingEven={} KeptShadows={} ShadowVerify={}",
				a_what, settings.shadowCasters ? 2 : settings.shadowStats ? 1 : 0, settings.farCascadeCache, settings.farCascadeCacheSeconds, settings.farCascadeEvery, settings.farCascadeSkipEarly, settings.farCascadeSkipObjects, settings.farCascadeTurnWait, settings.farCascadeCacheTrees, settings.farCascadeTrunks, settings.farCascadeFrom, settings.farCascadeRoom, settings.sunGatherFirst, settings.leafShadows, settings.prePassSorted,
				settings.farCascadeMinTexels, settings.localShadowEvery, settings.localShadowStillEvery, settings.localShadowMaxMove, settings.skylightingEvery, settings.skylightingEven, settings.keptShadows, settings.shadowVerify);
		}
	}

	CasterKind Classify(const RE::BSRenderPass* a_pass)
	{
		auto* geometry = a_pass->geometry;
		if (!geometry)
			return CasterKind::NoRef;
		if (geometry->GetGeometryRuntimeData().skinInstance)
			return CasterKind::Skinned;
		auto* ref = geometry->GetUserData();
		if (!ref)
			return CasterKind::NoRef;
		if (ref->GetFormType() == RE::FormType::ActorCharacter)
			return CasterKind::Actor;
		auto* base = ref->data.objectReference;
		if (!base)
			return CasterKind::OtherRef;
		switch (base->GetFormType()) {
		case RE::FormType::Static:
			return CasterKind::Static;
		case RE::FormType::Tree:
			return CasterKind::Tree;
		default:
			return CasterKind::OtherRef;
		}
	}

	uint32_t CascadeIndexOf(RE::BSShadowDirectionalLight* a_light, const void* a_descriptor, uint32_t a_fallback)
	{
		if (!a_light || !a_descriptor || !runtimeOk)
			return a_fallback;
		auto& descriptors = a_light->GetRuntimeData().shadowmapDescriptors;
		const auto* first = reinterpret_cast<const std::byte*>(descriptors.data());
		const auto offset = reinterpret_cast<const std::byte*>(a_descriptor) - first;
		constexpr std::ptrdiff_t size = sizeof(RE::BSShadowLight::ShadowmapDescriptor);
		if (offset < 0 || offset % size != 0 || offset / size >= static_cast<std::ptrdiff_t>(descriptors.size()))
			return a_fallback;
		return static_cast<uint32_t>(offset / size);
	}

	void PollSettings()
	{
		if (!Poll())
			return;
		Leaves::on = settings.leafShadows;
		FarCascadeCache::SettingsChanged();
		// a log line covers one setting only
		Groups::Reset();
		Schedule::ResetStats();
		for (auto& s : sums)
			s = CascadeSums{};
		std::fill(std::begin(prePassMicroseconds), std::end(prePassMicroseconds), 0.0);
		std::fill(std::begin(prePassCalls), std::end(prePassCalls), 0ull);
		loggedFrames = 0;
		LogSettings("settings re-read");
	}

	bool BeginCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		currentCascade = static_cast<int>(a_cascade);
		if (a_cascade == 0 && Schedule::frame == 0)
			PollSettings();  // the once-a-frame hook is not in
		FarCascadeCache::BeginCascade(a_light, a_cascade);
		const bool draw = !FarCascadeCache::KeptThisFrame(a_light, a_cascade);
		if (!settings.shadowCasters || !runtimeOk || a_cascade >= kMaxCascades)
			return draw;
		if (!frames)
			frames = new CascadeFrame[kMaxCascades]();
		auto& fr = frames[a_cascade];
		++fr.stamp;
		fr.meshes.fill = 0;
		fr.draws.fill = 0;
		QueryPerformanceCounter(&fr.start);
		return draw;
	}

	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		FarCascadeCache::EndCascade(a_light, a_cascade);
		currentCascade = -1;
		if (!settings.shadowCasters || !runtimeOk || a_cascade >= kMaxCascades || !frames)
			return;
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		auto& s = sums[a_cascade];
		s.microseconds += static_cast<double>(now.QuadPart - frames[a_cascade].start.QuadPart) * qpcToMicroseconds;
		s.frames++;
		const uint32_t cascades = At<uint32_t>(a_light, 0x140);
		if (a_cascade + 1 == cascades && ++loggedFrames >= kLogFrames) {
			loggedFrames = 0;
			LogAndReset(a_light, cascades);
		}
	}

	void CountPass(const RE::BSRenderPass* a_pass, uint32_t a_technique, int a_site)
	{
		const int c = currentCascade;
		if (c < 0 || c >= static_cast<int>(kMaxCascades) || !frames || !a_pass)
			return;
		auto& s = sums[c];
		auto& fr = frames[c];
		s.passes++;
		s.bySite[(a_site >= 1 && a_site <= 4) ? a_site : 0]++;
		const auto kind = Classify(a_pass);
		s.byKind[static_cast<size_t>(kind)]++;

		auto* geometry = a_pass->geometry;
		if (!geometry)
			return;
		const auto* shape = geometry->GetGeometryRuntimeData().rendererData;
		if (!shape)
			return;
		const uint64_t mesh = Mix(reinterpret_cast<uint64_t>(shape->vertexBuffer), reinterpret_cast<uint64_t>(shape->indexBuffer));
		auto* property = a_pass->shaderProperty;  // GetBaseMaterial is not const in CommonLib
		const uint64_t draw = Mix(Mix(mesh, a_technique), reinterpret_cast<uint64_t>(property ? property->GetBaseMaterial() : nullptr));

		const uint32_t meshCount = fr.meshes.Add(mesh, fr.stamp);
		if (meshCount == 1)
			s.distinctMeshes++;
		const uint32_t drawCount = fr.draws.Add(draw, fr.stamp);
		if (meshCount == 0 || drawCount == 0) {
			s.tableFull++;
			return;
		}
		if (drawCount == 1) {
			s.distinctDraws++;
		} else {
			const uint64_t add = drawCount == 2 ? 2 : 1;
			s.passesInRepeatedDraws += add;
			if (kind == CasterKind::Static || kind == CasterKind::Tree)
				s.stillPassesInRepeatedDraws += add;
		}
	}

	namespace
	{
		// What a pass of the sun pre-pass has the engine set up: when all of it is as the pass before had it, next to nothing.
		PassKind KindOf(const RE::BSRenderPass* a_pass)
		{
			PassKind kind;
			kind.shader = reinterpret_cast<std::uintptr_t>(a_pass->shader);
			kind.technique = a_pass->passEnum;
			if (auto* property = a_pass->shaderProperty)
				kind.material = reinterpret_cast<std::uintptr_t>(property->GetBaseMaterial());
			if (a_pass->geometry)
				if (const auto* alpha = static_cast<const RE::NiAlphaProperty*>(a_pass->geometry->GetGeometryRuntimeData().alphaProperty.get()))
					kind.cutOut = (alpha->alphaFlags & (1u << 9)) != 0;
			return kind;
		}

		// [Perf] PrePassSorted: the sun pre-pass's shapes stand in the accumulator's geometry group 15, a plain list (flag 1) in the order they were
		// gathered, drawn from its head by 107630 and emptied there. Here, just before that and on the same thread, those of one kind are
		// put together (Dovakarn/PassOrder.h).
		void SortPrePass(RE::BSShaderAccumulator* a_accumulator)
		{
			constexpr size_t kPrePassGroup = 15;
			auto* data = a_accumulator ? a_accumulator->GetRuntimeData() : nullptr;  // (AE only: InstallGroupSiteHook)
			auto* batch = data ? data->batchRenderer : nullptr;
			auto* group = batch ? batch->geometryGroups[kPrePassGroup] : nullptr;
			if (!group || !(group->flags & 1) || !group->passList.head)
				return;
			static PassOrder<RE::BSRenderPass> order;
			order.Sort(group->passList.head, group->passList.tail, [](RE::BSRenderPass* a_pass) -> RE::BSRenderPass*& { return a_pass->passGroupNext; }, KindOf);
		}

		// Where the sun pre-pass's time goes ([Perf] ShadowStats=1). It draws the shapes that cast no shadow (mostly the ground) into the light
		// shafts' own map (target 3): 290 of them took 1.24 ms of the main thread in the woods and 297 took 0.13 at Windhelm's forge (lap of
		// 23/12/2026), so it is not their number. This tells the target's set-up, the first shape, those of another kind than the one before and the slow ones
		// apart, and names the slowest.
		struct PrePassLook
		{
			bool in = false;
			int64_t begun = 0;  // of the call going on, until its first shape
			uint64_t calls = 0, shapes = 0, undrawn = 0, slow = 0, changed = 0;
			int64_t setUp = 0, first = 0, others = 0, slowTicks = 0, undrawnTicks = 0, changedTicks = 0, worst = 0;
			PassKind last;
			CasterKind worstKind = CasterKind::NoRef;
			char worstName[48]{};

			void Begin()
			{
				in = true;
				begun = Groups::Ticks();
				++calls;
			}
			void End()
			{
				if (begun)
					setUp += Groups::Ticks() - begun;  // nothing to draw
				in = false;
				begun = 0;
			}
			template <class DRAW>
			void Shape(const RE::BSRenderPass* a_pass, DRAW&& a_draw)
			{
				const auto& drawn = Groups::draws[static_cast<size_t>(Groups::Group::MapPrePass)];
				const auto before = drawn;
				const PassKind kind = KindOf(a_pass);
				const bool other = !(kind == last);
				last = kind;
				const int64_t start = Groups::Ticks();
				a_draw();
				const int64_t took = Groups::Ticks() - start;
				if (begun) {
					setUp += start - begun;
					first += took;
					begun = 0;
				} else {
					others += took;
					if (other) {
						++changed;
						changedTicks += took;
					}
				}
				++shapes;
				if (Groups::active && drawn == before) {
					++undrawn;
					undrawnTicks += took;
				}
				if (took * qpcToMicroseconds > 20.0) {
					++slow;
					slowTicks += took;
				}
				if (took > worst && a_pass->geometry) {
					worst = took;
					worstKind = Classify(a_pass);
					strncpy_s(worstName, a_pass->geometry->name.c_str() ? a_pass->geometry->name.c_str() : "", _TRUNCATE);
				}
			}
			void Log(uint64_t a_frames)
			{
				static constexpr const char* kinds[] = { "static", "tree", "no reference", "actor", "other reference", "skinned" };
				static_assert(std::size(kinds) == static_cast<size_t>(CasterKind::Count));
				if (calls && a_frames) {
					const double f = static_cast<double>(a_frames), ms = qpcToMicroseconds / 1000.0 / f;
					logger::info("[Dovakarn shadows] sun pre-pass a frame: {:.1f} calls, target set-up {:.3f} ms, the first shape of each {:.3f}, the other shapes {:.3f}; {:.0f} shapes, of which of another kind than the one before {:.0f} ({:.3f} ms), not drawn {:.1f} ({:.3f} ms), "
								 "slower than 0.02 ms {:.1f} ({:.3f} ms); the slowest {:.3f} ms: \"{}\" ({})",
						calls / f, setUp * ms, first * ms, others * ms, shapes / f, changed / f, changedTicks * ms, undrawn / f, undrawnTicks * ms, slow / f, slowTicks * ms, worst * qpcToMicroseconds / 1000.0, worstName, kinds[static_cast<size_t>(worstKind)]);
				}
				*this = PrePassLook{};
			}
		};
		PrePassLook prePassLook;

		// BSBatchRenderer geometry group render (AE 107630) calls the pass draw (107644) directly at +0xFD.
		struct GroupSite_RenderPassImmediately
		{
			static void thunk(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags)
			{
				if (currentCascade >= 0) {
					if (settings.shadowCasters)
						CountPass(a_pass, a_technique, 4);
					if (FarCascadeCache::TakePass(a_pass, a_technique, a_alphaTest, a_renderFlags, reinterpret_cast<FarCascadeCache::DrawFn>(func.address())))
						return;
				} else if (prePassLook.in) {
					prePassLook.Shape(a_pass, [&] { func(a_pass, a_technique, a_alphaTest, a_renderFlags); });
					return;
				} else if (Schedule::notingPasses) {
					Schedule::NotePass(a_pass);
				}
				func(a_pass, a_technique, a_alphaTest, a_renderFlags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// The shadow-casting pre-pass (BSShadowDirectionalLight render AE 108489 +0x6F; runs per cascade before the
		// main render at +0xC6 when iEnableShadowCastingFlag is 2). The far cascade's camera must already be the
		// one the main render uses, so the cache decides here; the pre-pass is also timed.
		struct PrePass_RenderCascade
		{
			static void thunk(RE::BSShadowDirectionalLight* a_light, RE::BSShadowLight::ShadowmapDescriptor* a_descriptor, void* a_arg2, uint32_t a_flags)
			{
				const uint32_t cascade = CascadeIndexOf(a_light, a_descriptor, UINT32_MAX);
				if (cascade != UINT32_MAX)
					FarCascadeCache::Prepare(a_light, cascade, true);
				if (cascade != UINT32_MAX && FarCascadeCache::KeptThisFrame(a_light, cascade))
					return;  // nothing was gathered; the count this call takes is its caller's scratch
				Groups::Scope scope(Groups::Group::MapPrePass);
				LARGE_INTEGER start{}, end{};
				const bool timed = settings.shadowCasters && runtimeOk && cascade < kMaxCascades;
				if (timed)
					QueryPerformanceCounter(&start);
				if (scope.on)
					prePassLook.Begin();
				if (settings.prePassSorted && a_descriptor)
					SortPrePass(a_descriptor->shaderAccumulator.get());
				func(a_light, a_descriptor, a_arg2, a_flags);
				if (prePassLook.in)
					prePassLook.End();
				if (timed) {
					QueryPerformanceCounter(&end);
					prePassMicroseconds[cascade] += static_cast<double>(end.QuadPart - start.QuadPart) * qpcToMicroseconds;
					prePassCalls[cascade]++;
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// The shadow map render (AE 107604) calls the accumulator render (106436) at +0x167, right after it has bound and
		// cleared the target (BSGraphics ApplyRenderTargets, when the descriptor's clearRenderTarget is set) and before any
		// pass is drawn. The far cascade cache copies its image into the slice here.
		struct ShadowMap_RenderAccumulator
		{
			static void thunk(void* a_camera, void* a_accumulator, uint32_t a_flags)
			{
				FarCascadeCache::OnAccumulateStart(a_accumulator);
				func(a_camera, a_accumulator, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void LogPrePass(uint64_t a_frames)
	{
		prePassLook.Log(a_frames);
	}

	void InstallGroupSiteHook()
	{
		LARGE_INTEGER freq;
		QueryPerformanceFrequency(&freq);
		qpcToMicroseconds = 1'000'000.0 / static_cast<double>(freq.QuadPart);

		Load();
		runtimeOk = REL::Module::IsAE();
		if (!runtimeOk) {
			logger::info("[Dovakarn shadows] not on AE: shadow counters and the far cascade cache stay off");
			return;
		}
		Leaves::on = settings.leafShadows;
		const auto site = REL::ID(107630).address() + 0xFD;
		if (*reinterpret_cast<const uint8_t*>(site) != 0xE8) {
			logger::warn("[Dovakarn shadows] geometry group call site is not a call: not hooked");
		} else {
			stl::write_thunk_call<GroupSite_RenderPassImmediately>(site);
		}
		const auto prePass = REL::ID(108489).address() + 0x6F;
		const auto accumulate = REL::ID(107604).address() + 0x167;
		const bool prePassHooked = *reinterpret_cast<const uint8_t*>(prePass) == 0xE8;
		const bool accumulateHooked = *reinterpret_cast<const uint8_t*>(accumulate) == 0xE8;
		if (!prePassHooked || !accumulateHooked) {
			logger::warn("[Dovakarn shadows] shadow pre-pass or shadow map render call site is not a call: far cascade cache off");
		} else {
			stl::write_thunk_call<PrePass_RenderCascade>(prePass);
			stl::write_thunk_call<ShadowMap_RenderAccumulator>(accumulate);
		}
		FarCascadeCache::Install(prePassHooked && accumulateHooked);
		Schedule::Install();
		LogSettings("installed");
	}
}
