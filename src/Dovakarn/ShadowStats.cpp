#include "Dovakarn/ShadowStats.h"

#include "DovakarnShadows.h"
#include "Dovakarn/FarCascadeCache.h"
#include "Features/LightLimitFix.h"

// Dovakarn (GPL-3.0, 2026-12-19). Measures what the sun shadow cascades cost the main thread and what they draw:
// per cascade, the time spent in its render call, the passes by call site and by kind of caster, and how often
// the same mesh repeats (the prize for instanced shadow casters). Logs averages every 600 frames when
// [Perf] ShadowStats=1. Costs one predictable branch per pass when off.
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

		void LogAndReset(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascades)
		{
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

	void BeginCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		currentCascade = static_cast<int>(a_cascade);
		if (a_cascade == 0) {
			if (Poll()) {
				FarCascadeCache::SettingsChanged();
				logger::info("[Dovakarn shadows] settings re-read: ShadowStats={} FarCascadeCache={} FarCascadeCacheSeconds={:.1f}",
					settings.shadowStats, settings.farCascadeCache, settings.farCascadeCacheSeconds);
			}
		}
		FarCascadeCache::BeginCascade(a_light, a_cascade);
		if (!settings.shadowStats || !runtimeOk || a_cascade >= kMaxCascades)
			return;
		if (!frames)
			frames = new CascadeFrame[kMaxCascades]();
		auto& fr = frames[a_cascade];
		++fr.stamp;
		fr.meshes.fill = 0;
		fr.draws.fill = 0;
		QueryPerformanceCounter(&fr.start);
	}

	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		FarCascadeCache::EndCascade(a_light, a_cascade);
		currentCascade = -1;
		if (!settings.shadowStats || !runtimeOk || a_cascade >= kMaxCascades || !frames)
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
		// BSBatchRenderer geometry group render (AE 107630) calls the pass draw (107644) directly at +0xFD.
		struct GroupSite_RenderPassImmediately
		{
			static void thunk(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags)
			{
				if (currentCascade >= 0) {
					if (settings.shadowStats)
						CountPass(a_pass, a_technique, 4);
					switch (FarCascadeCache::ActionFor(a_pass)) {
					case FarCascadeCache::PassAction::Skip:
						return;
					case FarCascadeCache::PassAction::DrawIntoCacheToo:
						FarCascadeCache::BindCacheTarget();
						func(a_pass, a_technique, a_alphaTest, a_renderFlags);
						FarCascadeCache::BindShadowTarget();
						break;
					default:
						break;
					}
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
				LARGE_INTEGER start{}, end{};
				const bool timed = settings.shadowStats && runtimeOk && cascade < kMaxCascades;
				if (timed)
					QueryPerformanceCounter(&start);
				func(a_light, a_descriptor, a_arg2, a_flags);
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
				FarCascadeCache::OnAccumulateStart();
				func(a_camera, a_accumulator, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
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
		logger::info("[Dovakarn shadows] installed: ShadowStats={} FarCascadeCache={} FarCascadeCacheSeconds={:.1f}",
			settings.shadowStats, settings.farCascadeCache, settings.farCascadeCacheSeconds);
	}
}
