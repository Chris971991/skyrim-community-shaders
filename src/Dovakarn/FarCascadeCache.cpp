#include "Dovakarn/FarCascadeCache.h"

#include "Dovakarn/ShadowStats.h"
#include "DovakarnShadows.h"

// Dovakarn (GPL-3.0, 2026-12-19): cached far sun cascade ([Perf] FarCascadeCache, off by default).
//
// Why: the sun's far cascade covers the most ground, and most of what it draws never moves (buildings, rocks,
// trees, land, LOD), yet the engine redraws every caster every frame (about half the sun shadow cost).
//
// How (engine facts from Ghidra, SkyrimSE 1.6.1170, BSShadowDirectionalLight::SetFrameCamera AE 108496):
// each cascade camera is an orthographic camera looking along the sun with a fixed world "up", so it does not
// turn with the view; only its position (snapped to the texel grid) and the sun direction change.
//   1. Freeze the far cascade's camera. On a refresh frame we take the engine's camera, widen its frustum by
//      FarCascadeMargin each way, and keep that camera (transform, world-to-camera matrix, frustum, port) until
//      the view could leave it (camera moved more than the margin across the sun, or 1000 units along it), the
//      sun turned more than FarCascadeSunDegrees, FarCascadeCacheSeconds passed, or too many new still casters
//      appeared. Every frame in between, the far cascade renders with that same camera, so its world-to-shadow
//      matrix (ShadowmapDescriptor::lightTransform, read by the engine's shadow mask and by CS) is unchanged
//      and a depth image of it stays valid.
//   2. On a refresh frame, every still caster (a STAT or TREE reference, or land and LOD with no reference;
//      never skinned) is drawn into our own depth texture as well as the shadow map, and remembered with its
//      position. Moving casters (actors, doors, havok objects, anything else) are drawn into the shadow map only.
//   3. On the frames in between, the shadow map slice starts as a copy of our depth texture, and each still caster
//      that is remembered and has not moved is skipped. Anything not remembered (it came into view, or loaded
//      since) or that moved is drawn as usual, so a frame never loses a shadow: at worst it draws more.
// Drawing everything into the frozen camera is always correct, which is the fallback for anything unexpected.
// The near cascade is never touched.
//
// What could leave a stale (ghost) shadow, and what stops it:
//   - a cached caster that goes away (its reference unloads, is disabled or deleted, its cell detaches): an event sink
//     (TESObjectLoadedEvent unloaded for a cached reference, a static or tree attaching or detaching with its cell
//     (TESCellAttachDetachEvent), which also covers land and object LOD swapping with full models) asks for a refresh; a burst is merged into one refresh within 0.1 s.
//   - a cached caster that moves (any change of its world transform): drawn where it is and refreshed next frame.
//   - a pass drawn through one of the engine's other calls of the pass draw (107644 has 13 callers, four are hooked):
//     never skipped, and the cache is copied into the slice right after the engine clears it (the accumulator call
//     in the shadow map render, AE 107604 +0x167), before any pass, so nothing drawn is overwritten.
// Self-checks that turn the cache off with a log line: the engine rebinding its own target during a draw into the
// cache (checked after each one), the far cascade's world-to-shadow matrix changing on a frame that reused the frozen
// camera, a slice that the engine does not clear.

namespace DovakarnShadows::FarCascadeCache
{
	namespace
	{
		constexpr uint32_t kTableBits = 15;
		constexpr uint32_t kTableSize = 1u << kTableBits;
		constexpr uint32_t kTableMaxFill = kTableSize * 3 / 4;
		constexpr float kMaxAlongSun = 1000.0f;
		constexpr double kMinSecondsBetweenGrowthRefreshes = 0.5;

		struct Entry
		{
			const RE::BSGeometry* geometry;
			RE::NiTransform world;  // compared whole (rotation, position, scale)
			uint32_t stamp;
		};
		static_assert(sizeof(RE::NiTransform) == 0x34);

		enum class Mode : uint8_t
		{
			Off,
			Refresh,
			Reuse
		};

		enum Reason : uint32_t
		{
			kFirst,
			kAge,
			kSun,
			kMoved,
			kGrowth,
			kCasterMoved,
			kTarget,
			kScene,
			kRefGone,
			kReasonCount
		};
		constexpr const char* kReasonNames[kReasonCount] = { "first", "age", "sun", "camera moved", "new casters", "caster moved", "cascade changed",
			"cells attached or detached", "a cached reference unloaded" };
		constexpr double kMinSecondsBetweenSceneRefreshes = 0.1;

		// Camera bytes frozen: local and world transforms (0x48..0xB0), world-to-camera, frustum, port (0x110..0x188).
		constexpr std::ptrdiff_t kXformBegin = 0x48, kXformEnd = 0xB0, kDataBegin = 0x110, kDataEnd = 0x188;

		struct State
		{
			Entry table[kTableSize]{};
			uint32_t stamp = 1;
			uint32_t fill = 0;
			uint32_t cachedCount = 0;

			bool valid = false;
			bool pendingRefresh = false;
			uint32_t pendingReason = kFirst;
			bool disabled = false;  // set when the shadow map cannot be cached here; cleared when the switch is turned off and on
			bool widenFails = false;  // widening the frustum did not widen the shadow map: cache with no margin

			std::byte frozenXform[kXformEnd - kXformBegin]{};
			REX::W32::XMFLOAT4X4 frozenLightTransform{};  // the refresh frame's world-to-shadow matrix: reuse frames must match it
			int64_t lastSceneRefreshTick = 0;
			std::vector<RE::FormID> refreshRefs;  // references drawn into the cache on this refresh frame
			std::byte frozenData[kDataEnd - kDataBegin]{};
			RE::NiPoint3 sun0{};
			RE::NiPoint3 pos0{};
			float halfSize = 0;         // frozen half width of the far cascade in world units (with the margin)
			float vanillaHalfSize = 0;  // the engine's own, measured on a plain frame
			int64_t refreshTick = 0;
			int64_t lastGrowthRefreshTick = 0;
			uint32_t cascadeAtRefresh = UINT32_MAX;
			bool prepared = false;     // this frame's decision is made and the camera is set (before the pre-pass)
			bool lastFrozen = false;   // the previous frame rendered the far cascade with our camera

			// this cascade render
			Mode mode = Mode::Off;
			bool activeCascade = false;  // inside the far cascade's main render
			bool targetsCaptured = false;
			bool targetsOk = false;
			ID3D11RenderTargetView* savedRTV[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			ID3D11DepthStencilView* savedDSV = nullptr;
			UINT savedNumRTV = 0;
			uint32_t newStill = 0;

			// shadow map and our copy of it
			ID3D11Resource* shadowResource = nullptr;  // identity only, not held
			UINT shadowSubresource = 0;
			D3D11_TEXTURE2D_DESC cacheDesc{};
			winrt::com_ptr<ID3D11Texture2D> cacheTexture;
			winrt::com_ptr<ID3D11DepthStencilView> cacheDSV;

			// statistics since the last log
			uint64_t frames = 0, refreshFrames = 0, reuseFrames = 0, skipped = 0, drawnStill = 0, drawnNew = 0, drawnOther = 0;
			uint64_t reasons[kReasonCount]{};
		};

		// Scene events (any thread) -> the render thread.
		std::atomic<bool> sceneChanged{ false };
		std::atomic<bool> cachedRefGone{ false };
		std::atomic<bool> refreshing{ false };  // a refresh frame is drawing: its new reference list is not swapped in yet
		std::mutex cachedRefsLock;
		std::vector<RE::FormID> cachedRefs;  // sorted; the references in the current cache
		bool sinksAdded = false;

		struct SceneSink final :
			public RE::BSTEventSink<RE::TESObjectLoadedEvent>,
			public RE::BSTEventSink<RE::TESCellAttachDetachEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* a_event, RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override
			{
				if (a_event && !a_event->loaded) {
					// While a refresh is drawing, the list it is building is not checked here: any unload counts then
					// (one frame, so at most one extra refresh), whichever thread sends the event.
					if (refreshing.load(std::memory_order_relaxed)) {
						cachedRefGone.store(true, std::memory_order_relaxed);
					} else {
						std::lock_guard lock{ cachedRefsLock };
						if (std::binary_search(cachedRefs.begin(), cachedRefs.end(), a_event->formID))
							cachedRefGone.store(true, std::memory_order_relaxed);
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
			// Sent once per REFERENCE that attaches or detaches with its cell, actors and spawned objects included. Only
			// statics and trees matter here (a whole cell coming or going, which is also when land and object LOD swap
			// with full models): actors and other movers are never cached, and in a busy town they would refresh the
			// cache every 0.1 s.
			RE::BSEventNotifyControl ProcessEvent(const RE::TESCellAttachDetachEvent* a_event, RE::BSTEventSource<RE::TESCellAttachDetachEvent>*) override
			{
				if (a_event && a_event->reference) {
					const auto* base = a_event->reference->GetBaseObject();
					if (base && (base->GetFormType() == RE::FormType::Static || base->GetFormType() == RE::FormType::Tree))
						sceneChanged.store(true, std::memory_order_relaxed);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		SceneSink sceneSink;

		void AddSinks()
		{
			if (sinksAdded)
				return;
			if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
				holder->AddEventSink<RE::TESObjectLoadedEvent>(&sceneSink);
				holder->AddEventSink<RE::TESCellAttachDetachEvent>(&sceneSink);
				sinksAdded = true;
			}
		}

		inline bool IsStill(CasterKind a_kind)
		{
			return a_kind == CasterKind::Static || a_kind == CasterKind::NoRef || (a_kind == CasterKind::Tree && settings.farCascadeCacheTrees);
		}

		State* state = nullptr;
		double ticksPerSecond = 1;
		bool runtimeOk = false;

		int64_t Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		inline uint32_t Hash(const void* a_ptr)
		{
			return static_cast<uint32_t>((reinterpret_cast<uint64_t>(a_ptr) * 0x9E3779B97F4A7C15ull) >> (64 - kTableBits));
		}

		Entry* Find(const RE::BSGeometry* a_geometry)
		{
			auto& s = *state;
			for (uint32_t i = Hash(a_geometry);; i = (i + 1) & (kTableSize - 1)) {
				auto& e = s.table[i];
				if (e.stamp != s.stamp)
					return nullptr;
				if (e.geometry == a_geometry)
					return &e;
			}
		}

		bool Insert(const RE::BSGeometry* a_geometry)
		{
			auto& s = *state;
			if (s.fill >= kTableMaxFill)
				return false;
			for (uint32_t i = Hash(a_geometry);; i = (i + 1) & (kTableSize - 1)) {
				auto& e = s.table[i];
				if (e.stamp != s.stamp) {
					e.stamp = s.stamp;
					e.geometry = a_geometry;
					std::memcpy(&e.world, &a_geometry->world, sizeof(RE::NiTransform));
					++s.fill;
					return true;
				}
				if (e.geometry == a_geometry)
					return true;
			}
		}

		inline bool Unmoved(const Entry& a_entry, const RE::BSGeometry* a_geometry)
		{
			return std::memcmp(&a_entry.world, &a_geometry->world, sizeof(RE::NiTransform)) == 0;
		}

		// Half width in world units of an orthographic world-to-shadow matrix: its 3x3 part is S*R with
		// S = (2/width, 2/width, ~0), so the sum of squares is about 2 * (2/width)^2, whatever the storage order.
		float HalfSizeOf(const REX::W32::XMFLOAT4X4& a_m)
		{
			double sum = 0;
			for (int r = 0; r < 3; ++r)
				for (int c = 0; c < 3; ++c)
					sum += static_cast<double>(a_m.m[r][c]) * a_m.m[r][c];
			const double s = std::sqrt(sum / 2.0);  // = 2 / width
			return s > 0 ? static_cast<float>(1.0 / s) : 0.0f;
		}

		bool FullViewport()
		{
			RE::Setting* setting = nullptr;
			if (auto* ini = RE::INISettingCollection::GetSingleton())
				setting = ini->GetSetting("bDirShadowMapFullViewPort:Display");
			if (!setting)
				if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton())
					setting = prefs->GetSetting("bDirShadowMapFullViewPort:Display");
			return !setting || setting->GetBool();  // engine default is 1
		}

		void ReleaseTargets()
		{
			auto& s = *state;
			for (auto*& rtv : s.savedRTV) {
				if (rtv)
					rtv->Release();
				rtv = nullptr;
			}
			if (s.savedDSV)
				s.savedDSV->Release();
			s.savedDSV = nullptr;
			s.savedNumRTV = 0;
		}

		// Reads the targets the engine bound for this cascade and makes sure our depth texture matches the slice.
		bool CaptureTargets()
		{
			auto& s = *state;
			s.targetsCaptured = true;
			s.targetsOk = false;
			auto* context = globals::d3d::context;
			context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s.savedRTV, &s.savedDSV);
			for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
				if (s.savedRTV[i])
					s.savedNumRTV = i + 1;
			if (!s.savedDSV)
				return false;

			winrt::com_ptr<ID3D11Resource> resource;
			s.savedDSV->GetResource(resource.put());
			auto texture = resource.try_as<ID3D11Texture2D>();
			if (!texture)
				return false;
			D3D11_TEXTURE2D_DESC td{};
			texture->GetDesc(&td);
			D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
			s.savedDSV->GetDesc(&dd);

			UINT mip = 0, slice = 0;
			switch (dd.ViewDimension) {
			case D3D11_DSV_DIMENSION_TEXTURE2D:
				mip = dd.Texture2D.MipSlice;
				break;
			case D3D11_DSV_DIMENSION_TEXTURE2DARRAY:
				if (dd.Texture2DArray.ArraySize != 1)
					return false;
				mip = dd.Texture2DArray.MipSlice;
				slice = dd.Texture2DArray.FirstArraySlice;
				break;
			default:
				return false;  // multisampled shadow maps: not handled, draw normally
			}

			D3D11_TEXTURE2D_DESC want{};
			want.Width = std::max(1u, td.Width >> mip);
			want.Height = std::max(1u, td.Height >> mip);
			want.MipLevels = 1;
			want.ArraySize = 1;
			want.Format = td.Format;
			want.SampleDesc = td.SampleDesc;
			want.Usage = D3D11_USAGE_DEFAULT;
			want.BindFlags = D3D11_BIND_DEPTH_STENCIL;

			const bool sameShadow = s.shadowResource == resource.get();
			s.shadowResource = resource.get();
			s.shadowSubresource = D3D11CalcSubresource(mip, slice, td.MipLevels);

			if (!s.cacheTexture || std::memcmp(&want, &s.cacheDesc, sizeof(want)) != 0 || !sameShadow) {
				s.cacheDSV = nullptr;
				s.cacheTexture = nullptr;
				s.cacheDesc = want;
				if (FAILED(globals::d3d::device->CreateTexture2D(&want, nullptr, s.cacheTexture.put()))) {
					logger::warn("[Dovakarn shadows] far cascade cache: could not create its {}x{} depth texture (format {})", want.Width, want.Height, static_cast<int>(want.Format));
					s.cacheTexture = nullptr;
					return false;
				}
				D3D11_DEPTH_STENCIL_VIEW_DESC cd{};
				cd.Format = dd.Format;
				cd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
				cd.Texture2D.MipSlice = 0;
				if (FAILED(globals::d3d::device->CreateDepthStencilView(s.cacheTexture.get(), &cd, s.cacheDSV.put()))) {
					logger::warn("[Dovakarn shadows] far cascade cache: could not create its depth view");
					s.cacheTexture = nullptr;
					s.cacheDSV = nullptr;
					return false;
				}
				logger::info("[Dovakarn shadows] far cascade cache: depth texture {}x{} format {} (shadow map slice {} mip {})", want.Width, want.Height,
					static_cast<int>(want.Format), slice, mip);
				if (s.mode == Mode::Reuse)
					return false;  // a new texture holds nothing yet: this frame draws everything
			}
			s.targetsOk = true;
			return true;
		}

		// Copies between the shadow map slice and our texture with no target bound (a bound depth target is never
		// copied into), then puts the engine's targets back.
		void CopyWithTargetsUnbound(bool a_toShadowMap)
		{
			auto& s = *state;
			auto* context = globals::d3d::context;
			context->OMSetRenderTargets(0, nullptr, nullptr);
			if (a_toShadowMap)
				context->CopySubresourceRegion(s.shadowResource, s.shadowSubresource, 0, 0, 0, s.cacheTexture.get(), 0, nullptr);
			else
				context->CopySubresourceRegion(s.cacheTexture.get(), 0, 0, 0, 0, s.shadowResource, s.shadowSubresource, nullptr);
			context->OMSetRenderTargets(s.savedNumRTV, s.savedRTV, s.savedDSV);
		}

		// First pass of the far cascade (the slice has just been cleared by the engine).
		void StartDrawing()
		{
			auto& s = *state;
			if (!CaptureTargets()) {
				s.valid = false;
				s.mode = Mode::Off;  // the frozen camera is still in place: drawing everything into it is correct
				return;
			}
			if (s.mode == Mode::Reuse)
				CopyWithTargetsUnbound(true);   // slice = still casters
			else
				CopyWithTargetsUnbound(false);  // our texture = the cleared slice, then still casters are added to both
		}

		void ApplyFrozenCamera(RE::NiCamera* a_camera)
		{
			auto* bytes = reinterpret_cast<std::byte*>(a_camera);
			std::memcpy(bytes + kXformBegin, state->frozenXform, sizeof(state->frozenXform));
			std::memcpy(bytes + kDataBegin, state->frozenData, sizeof(state->frozenData));
		}

		void FreezeCamera(RE::NiCamera* a_camera, float a_margin)
		{
			auto& frustum = a_camera->GetRuntimeData2().viewFrustum;
			const float grow = 1.0f + a_margin;
			const float cx = (frustum.fLeft + frustum.fRight) * 0.5f, hx = (frustum.fRight - frustum.fLeft) * 0.5f * grow;
			const float cy = (frustum.fTop + frustum.fBottom) * 0.5f, hy = (frustum.fTop - frustum.fBottom) * 0.5f * grow;
			frustum.fLeft = cx - hx;
			frustum.fRight = cx + hx;
			frustum.fTop = cy + hy;
			frustum.fBottom = cy - hy;
			auto* bytes = reinterpret_cast<std::byte*>(a_camera);
			std::memcpy(state->frozenXform, bytes + kXformBegin, sizeof(state->frozenXform));
			std::memcpy(state->frozenData, bytes + kDataBegin, sizeof(state->frozenData));
		}

		// The engine's own far cascade frustum this frame against the frozen one (shadow distance or cascade split changed).
		bool FrustumChanged(RE::NiCamera* a_camera, float a_margin)
		{
			const auto& now = a_camera->GetRuntimeData2().viewFrustum;
			const auto* frozen = reinterpret_cast<const RE::NiFrustum*>(state->frozenData + (0x150 - kDataBegin));
			const float wNow = (now.fRight - now.fLeft) * (1.0f + a_margin), wFrozen = frozen->fRight - frozen->fLeft;
			const float hNow = (now.fTop - now.fBottom) * (1.0f + a_margin), hFrozen = frozen->fTop - frozen->fBottom;
			return std::fabs(wNow - wFrozen) > 0.01f * std::fabs(wFrozen) || std::fabs(hNow - hFrozen) > 0.01f * std::fabs(hFrozen) ||
			       now.fNear != frozen->fNear || now.fFar != frozen->fFar;
		}

		float Margin()
		{
			return (state && state->widenFails) ? 0.0f : settings.farCascadeMargin;
		}

		float CosDegrees(float a_degrees)
		{
			return std::cos(a_degrees * 3.14159265f / 180.0f);
		}
	}

	void Install(bool a_prePassHooked)
	{
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		ticksPerSecond = static_cast<double>(f.QuadPart);
		runtimeOk = REL::Module::IsAE() && a_prePassHooked;
	}

	void Prepare(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, bool a_newFrame)
	{
		if (!runtimeOk || !a_light)
			return;
		auto& descriptors = a_light->GetRuntimeData().shadowmapDescriptors;
		const uint32_t count = descriptors.size();
		if (count < 2 || a_cascade != count - 1)
			return;  // only the far cascade, and only when there are two or more
		if (state && state->prepared && !a_newFrame)
			return;
		auto& descriptor = descriptors[a_cascade];
		auto* camera = descriptor.camera.get();
		if (!camera)
			return;
		if (!state) {
			if (!settings.farCascadeCache)
				return;  // never turned on: nothing to keep
			state = new State();
			AddSinks();
		}
		auto& s = *state;
		s.prepared = true;
		s.mode = Mode::Off;
		refreshing.store(false, std::memory_order_relaxed);
		const bool lastFrozen = s.lastFrozen;
		s.lastFrozen = false;

		if (!settings.farCascadeCache) {
			s.valid = false;
			s.disabled = false;
			s.widenFails = false;
			if (!lastFrozen)
				s.vanillaHalfSize = HalfSizeOf(descriptor.lightTransform);  // the previous plain frame's matrix
			return;
		}
		if (s.disabled)
			return;
		if (s.vanillaHalfSize <= 0) {
			// Turned on before any plain frame was measured: stay plain this frame so the widening can be checked.
			if (!lastFrozen)
				s.vanillaHalfSize = HalfSizeOf(descriptor.lightTransform);
			return;
		}

		const int64_t now = Now();
		const auto& dirData = a_light->GetShadowDirectionalLightRuntimeData();
		const RE::NiPoint3 sun = dirData.sunVector;
		const RE::NiPoint3 pos = camera->world.translate;

		uint32_t reason = kReasonCount;
		const bool sceneDue = static_cast<double>(now - s.lastSceneRefreshTick) / ticksPerSecond >= kMinSecondsBetweenSceneRefreshes;
		if (!s.valid)
			reason = kFirst;
		else if (sceneDue && cachedRefGone.load(std::memory_order_relaxed))
			reason = kRefGone;
		else if (sceneDue && sceneChanged.load(std::memory_order_relaxed))
			reason = kScene;
		else if (s.pendingRefresh && (s.pendingReason != kGrowth || static_cast<double>(now - s.lastGrowthRefreshTick) / ticksPerSecond >= kMinSecondsBetweenGrowthRefreshes))
			reason = s.pendingReason;
		else if (s.cascadeAtRefresh != a_cascade || FrustumChanged(camera, Margin()))
			reason = kTarget;
		else if (static_cast<double>(now - s.refreshTick) / ticksPerSecond > settings.farCascadeCacheSeconds)
			reason = kAge;
		else if (sun.Dot(s.sun0) < CosDegrees(settings.farCascadeSunDegrees))
			reason = kSun;
		else {
			const RE::NiPoint3 d = pos - s.pos0;
			const float along = d.Dot(s.sun0);
			const RE::NiPoint3 across = d - s.sun0 * along;
			// halfSize is measured from the world-to-shadow matrix. If that matrix maps to texture space (0..1) it is the
			// full width, if to clip space (-1..1) the half width: halving it is exact in the first case and safe
			// (twice as many refreshes as needed) in the second.
			// With no margin the camera snaps to whole texels, so any move at all means a new camera.
			const float allowed = Margin() > 0 ? 0.5f * s.halfSize * Margin() / (1.0f + Margin()) : 0.01f;
			if (std::fabs(along) > kMaxAlongSun || across.Length() > allowed)
				reason = kMoved;
		}

		s.newStill = 0;
		s.lastFrozen = true;

		if (reason != kReasonCount) {
			if (!FullViewport()) {
				logger::warn("[Dovakarn shadows] far cascade cache off: bDirShadowMapFullViewPort is 0 in this game's INI");
				s.disabled = true;
				s.valid = false;
				s.lastFrozen = false;
				return;
			}
			s.reasons[reason]++;
			if (reason == kGrowth)
				s.lastGrowthRefreshTick = now;
			if (reason == kScene || reason == kRefGone)
				s.lastSceneRefreshTick = now;
			// this refresh redraws everything there is now: earlier scene changes are covered
			sceneChanged.store(false, std::memory_order_relaxed);
			cachedRefGone.store(false, std::memory_order_relaxed);
			s.refreshRefs.clear();
			FreezeCamera(camera, Margin());
			s.sun0 = sun;
			s.pos0 = pos;
			s.refreshTick = now;
			s.cascadeAtRefresh = a_cascade;
			s.pendingRefresh = false;
			s.valid = false;  // becomes valid when this frame's draw completes
			if (++s.stamp == 0)
				s.stamp = 1;
			s.fill = 0;
			s.cachedCount = 0;
			s.mode = Mode::Refresh;
			refreshing.store(true, std::memory_order_relaxed);
			s.refreshFrames++;
		} else {
			ApplyFrozenCamera(camera);
			s.mode = Mode::Reuse;
			s.reuseFrames++;
		}
		s.frames++;
	}

	void BeginCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		Prepare(a_light, a_cascade, false);  // when the pre-pass did not run this frame
		if (!state)
			return;
		state->targetsCaptured = false;
		state->targetsOk = false;
		const uint32_t count = a_light ? a_light->GetRuntimeData().shadowmapDescriptors.size() : 0;
		if (count < 2 || a_cascade != count - 1) {
			state->activeCascade = false;
			return;
		}
		state->activeCascade = true;
		if (state->mode != Mode::Off && !a_light->GetRuntimeData().shadowmapDescriptors[a_cascade].clearRenderTarget) {
			// The slice is not cleared before this cascade draws: the cache cannot stand in for it.
			logger::warn("[Dovakarn shadows] far cascade cache off: the engine does not clear the far cascade's shadow map here");
			state->disabled = true;
			state->valid = false;
			state->mode = Mode::Off;
		}
	}

	void SettingsChanged()
	{
		if (state) {
			// A refresh already decided this frame used the old settings: refresh again on the next frame.
			state->pendingRefresh = true;
			state->pendingReason = kFirst;
		}
	}

	void OnAccumulateStart()
	{
		if (!state || !state->activeCascade || state->mode == Mode::Off || state->targetsCaptured)
			return;
		StartDrawing();
	}

	PassAction ActionFor(const RE::BSRenderPass* a_pass)
	{
		if (!state || !state->activeCascade || state->mode == Mode::Off || !a_pass)
			return PassAction::Draw;
		auto& s = *state;
		if (!s.targetsCaptured) {
			StartDrawing();
			if (s.mode == Mode::Off)
				return PassAction::Draw;
		}
		const auto* geometry = a_pass->geometry;
		if (!geometry)
			return PassAction::Draw;

		if (s.mode == Mode::Reuse) {
			if (const auto* e = Find(geometry)) {
				if (Unmoved(*e, geometry)) {
					s.skipped++;
					return PassAction::Skip;
				}
				s.pendingRefresh = true;
				s.pendingReason = kCasterMoved;
				s.drawnStill++;
				return PassAction::Draw;
			}
			const auto kind = Classify(a_pass);
			if (IsStill(kind)) {
				s.drawnNew++;
				if (++s.newStill > std::max<uint32_t>(64, s.cachedCount / 5) && !s.pendingRefresh) {
					s.pendingRefresh = true;
					s.pendingReason = kGrowth;
				}
			} else {
				s.drawnOther++;
			}
			return PassAction::Draw;
		}

		// Refresh frame
		const auto kind = Classify(a_pass);
		if (IsStill(kind) && Insert(geometry)) {
			s.cachedCount++;
			s.drawnStill++;
			if (kind != CasterKind::NoRef)
				if (const auto* ref = geometry->GetUserData())
					s.refreshRefs.push_back(ref->GetFormID());
			return PassAction::DrawIntoCacheToo;
		}
		s.drawnOther++;
		return PassAction::Draw;
	}

	void BindCacheTarget()
	{
		auto& s = *state;
		globals::d3d::context->OMSetRenderTargets(s.savedNumRTV, s.savedRTV, s.cacheDSV.get());
	}

	void BindShadowTarget()
	{
		auto& s = *state;
		auto* context = globals::d3d::context;
		// Our target was bound behind the engine's state tracking: if the draw rebound the engine's own target, the
		// caster went into the shadow map and not the cache, so this cache would lose it. Turn the cache off.
		ID3D11DepthStencilView* bound = nullptr;
		context->OMGetRenderTargets(0, nullptr, &bound);
		const bool ours = bound == s.cacheDSV.get();
		if (bound)
			bound->Release();
		if (!ours && !s.disabled) {
			logger::warn("[Dovakarn shadows] far cascade cache off: the engine changed the depth target during a draw into the cache");
			s.disabled = true;
			s.valid = false;
		}
		context->OMSetRenderTargets(s.savedNumRTV, s.savedRTV, s.savedDSV);
	}

	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		if (!state || !state->activeCascade)
			return;
		auto& s = *state;
		s.activeCascade = false;
		s.prepared = false;  // the far cascade is done for this frame
		if (s.mode == Mode::Off) {
			refreshing.store(false, std::memory_order_relaxed);
			ReleaseTargets();
			return;
		}
		if (!s.targetsCaptured)
			StartDrawing();  // nothing was drawn through our hooks: the slice still needs its still casters (Reuse)

		const auto& descriptor = a_light->GetRuntimeData().shadowmapDescriptors[a_cascade];
		if (s.mode == Mode::Reuse && s.targetsOk && std::memcmp(&descriptor.lightTransform, &s.frozenLightTransform, sizeof(s.frozenLightTransform)) != 0) {
			// The frozen camera did not hold (something set the camera after us): the cached image is for another view.
			logger::warn("[Dovakarn shadows] far cascade cache off: the far cascade's world-to-shadow matrix changed on a reuse frame");
			s.disabled = true;
			s.valid = false;
		}
		if (s.mode == Mode::Refresh && s.targetsOk && !s.disabled) {
			s.frozenLightTransform = descriptor.lightTransform;
			std::sort(s.refreshRefs.begin(), s.refreshRefs.end());
			s.refreshRefs.erase(std::unique(s.refreshRefs.begin(), s.refreshRefs.end()), s.refreshRefs.end());
			{
				std::lock_guard lock{ cachedRefsLock };
				cachedRefs.swap(s.refreshRefs);
			}
			s.refreshRefs.clear();
			s.halfSize = HalfSizeOf(descriptor.lightTransform);
			const float grow = 1.0f + Margin();
			if (s.vanillaHalfSize > 0 && std::fabs(s.halfSize / s.vanillaHalfSize - grow) > 0.05f * grow) {
				// The engine's world extent did not follow the frustum: keep caching, with no margin (a refresh on any move).
				logger::warn("[Dovakarn shadows] far cascade cache: widening the frustum gave half width {:.0f} against {:.0f} plain (expected x{:.2f}); "
							 "caching with no margin from now on",
					s.halfSize, s.vanillaHalfSize, grow);
				s.widenFails = true;
				s.valid = false;  // this frame's camera was widened by a factor we cannot trust: start over
			} else {
				s.valid = s.halfSize > 0;
			}
		}
		refreshing.store(false, std::memory_order_relaxed);  // after the new list is in
		ReleaseTargets();
		s.mode = Mode::Off;
	}

	void LogStats()
	{
		if (!state || state->frames == 0)
			return;
		auto& s = *state;
		const double f = static_cast<double>(s.frames);
		std::string reasons;
		for (uint32_t i = 0; i < kReasonCount; ++i)
			if (s.reasons[i])
				reasons += fmt::format("{}{} {}", reasons.empty() ? "" : ", ", kReasonNames[i], s.reasons[i]);
		logger::info("[Dovakarn shadows] far cascade cache over {} frames: {} refresh, {} reuse ({}); a frame: skipped {:.0f}, still drawn {:.0f}, "
					 "new still drawn {:.0f}, moving drawn {:.0f}; cached casters {}; half width {:.0f} (plain {:.0f}); margin {:.2f}{}, sun {:.2f} deg, max {:.1f} s",
			s.frames, s.refreshFrames, s.reuseFrames, reasons.empty() ? "no refreshes" : reasons,
			s.skipped / f, s.drawnStill / f, s.drawnNew / f, s.drawnOther / f, s.cachedCount, s.halfSize, s.vanillaHalfSize,
			Margin(), s.widenFails ? " (widening does not work here)" : "", settings.farCascadeSunDegrees, settings.farCascadeCacheSeconds);
		s.frames = s.refreshFrames = s.reuseFrames = s.skipped = s.drawnStill = s.drawnNew = s.drawnOther = 0;
		std::fill(std::begin(s.reasons), std::end(s.reasons), 0ull);
	}
}
