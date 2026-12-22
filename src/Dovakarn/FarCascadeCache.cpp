#include "Dovakarn/FarCascadeCache.h"

#include "Dovakarn/ShadowStats.h"
#include "DovakarnShadows.h"

// Dovakarn (GPL-3.0, 2026-12-19): cached far sun cascade ([Perf] FarCascadeCache, off by default).
//
// Why: the sun's far cascade covers the most ground, and most of what it draws never moves (buildings, rocks,
// trees, land, LOD), yet the engine redraws every caster every frame (about 4,000 passes and 2.1 ms of main thread at
// the plains test spot).
//
// How (engine facts from Ghidra, SkyrimSE 1.6.1170, BSShadowDirectionalLight::SetFrameCamera AE 108496 and the shadow
// map render AE 107604): each cascade camera is an orthographic camera looking along the sun, placed about 15000 units
// back from the player. The ground a cascade covers is its frustum (left, right, top, bottom, near, far), which is
// off-centre and changes every frame as the view turns or the player moves; the world-to-shadow matrix the engine
// writes after the render (ShadowmapDescriptor::lightTransform) is built from the camera's rotation, position and
// frustum only.
//   1. Freeze the far cascade's camera. On a refresh frame we take the engine's camera, widen its frustum by
//      FarCascadeMargin (sideways and in depth), and keep that camera (transform, world-to-camera, frustum, port).
//      Every following frame renders the far cascade with that same camera, so its world-to-shadow matrix is unchanged
//      and a depth image of it stays valid, for as long as the ground the engine wants this frame (its own frustum,
//      moved by how far its camera moved) lies inside the frozen one, the sun turned less than FarCascadeSunDegrees,
//      FarCascadeCacheSeconds have not passed, and not too many new still casters appeared.
//   2. A refresh frame draws every still caster (a STAT or TREE reference, or land and LOD with no reference; never
//      skinned) into the shadow map as usual and remembers it with its world transform. Every other caster is held
//      back. When the accumulator has drawn its depth passes (BSShaderAccumulator::FinishAccumulatingPreResolveDepth,
//      vtable index 0x2A, hooked), the slice holds the still casters only: it is copied into our texture once, then
//      the held-back casters are drawn into the slice (from copies of their passes, then the technique is ended as the
//      engine's range render ends it). A moving caster whose group is drawn in other depth or stencil state than the
//      start of the render (one accumulator group switches it) is drawn at once instead, and that refresh is not kept.
//   3. A reuse frame starts the slice as a copy of our texture (right after the engine clears it, before any pass),
//      and skips each remembered still caster that has not moved. Anything not remembered (it came into view, or
//      loaded since) or that moved is drawn as usual, so a frame never loses a shadow: at worst it draws more.
// Drawing everything into the frozen camera is always correct, which is the fallback for anything unexpected.
// The near cascade is never touched.
//
// What could leave a stale (ghost) shadow, and what stops it:
//   - a cached caster that goes away (its reference unloads, is disabled or deleted, its cell detaches): an event sink
//     (TESObjectLoadedEvent unloaded for a cached reference, a static or tree attaching or detaching with its cell
//     (TESCellAttachDetachEvent), which also covers land and object LOD swapping with full models) asks for a refresh;
//     a burst is merged into one refresh within 0.1 s.
//   - a cached caster that moves (any change of its world transform): drawn where it is and refreshed next frame.
//   - a moving caster drawn on a refresh frame through a pass draw caller we do not hook (107644 has 13 callers, five
//     are hooked; counters show every sun cascade pass at the plains and Whiterun spots comes through the group site)
//     would land in the cached image. Known limit, written down in the findings.
// Self-checks that turn the cache off with a log line: the far cascade's accumulator not being a BSShaderAccumulator,
// its depth target changing between the start of the render and the copy, its world-to-shadow matrix changing on a
// frame that reused the frozen camera, a slice that the engine does not clear.

namespace DovakarnShadows::FarCascadeCache
{
	namespace
	{
		constexpr uint32_t kTableBits = 15;
		constexpr uint32_t kTableSize = 1u << kTableBits;
		constexpr uint32_t kTableMaxFill = kTableSize * 3 / 4;
		constexpr double kMinSecondsBetweenGrowthRefreshes = 0.5;

		struct Entry
		{
			const RE::BSGeometry* geometry;
			RE::NiTransform world;  // compared whole (rotation, position, scale)
			uint32_t stamp;
		};
		static_assert(sizeof(RE::NiTransform) == 0x34);

		// A held pass is drawn from a COPY of the engine's pass: the batch renderer gives its lists back after each range
		// (BSBatchRenderer_ClearPassLists, called from the range render 0x1414b4fe0), so the engine's pass objects are
		// not ours to rely on once the accumulator's depth passes return. What the pass points to (shader, property,
		// geometry, light array) belongs to the scene, which nothing changes in the middle of the render.
		// The depth and stencil state a group of passes is drawn with: set by the accumulator around a group (0x1414b3d50
		// switches depth mode and depth bias for one group), not by the pass draw. A held pass keeps the state it was taken
		// in; the replay compares it with the state then.
		struct GroupState
		{
			uint32_t depthMode, stencilMode, stencilRef, depthBias;
			bool operator==(const GroupState&) const = default;
		};

		GroupState CurrentGroupState()
		{
			const auto& r = globals::game::shadowState->GetRuntimeData();
			return { static_cast<uint32_t>(r.depthStencilDepthMode), r.depthStencilStencilMode, r.stencilRef, r.rasterStateDepthBiasMode };
		}

		struct HeldPass
		{
			alignas(8) std::byte pass[sizeof(RE::BSRenderPass)];
			uint32_t technique;
			bool alphaTest;
			uint32_t renderFlags;
			DrawFn draw;
			GroupState state;
		};

		bool HeldStatesMatch(const std::vector<HeldPass>& a_held, const GroupState& a_now)
		{
			return std::all_of(a_held.begin(), a_held.end(), [&](const HeldPass& h) { return h.state == a_now; });
		}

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
		constexpr const char* kReasonNames[kReasonCount] = { "first", "age", "sun", "view left the cached area", "new casters", "caster moved",
			"cascade changed", "cells attached or detached", "a cached reference unloaded" };
		constexpr double kMinSecondsBetweenSceneRefreshes = 0.1;

		// Camera bytes frozen: local and world transforms (0x48..0xB0), world-to-camera, frustum, port (0x110..0x188).
		constexpr std::ptrdiff_t kXformBegin = 0x48, kXformEnd = 0xB0, kDataBegin = 0x110, kDataEnd = 0x188, kFrustum = 0x150;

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

			std::byte frozenXform[kXformEnd - kXformBegin]{};
			std::byte frozenData[kDataEnd - kDataBegin]{};
			REX::W32::XMFLOAT4X4 frozenLightTransform{};  // the refresh frame's world-to-shadow matrix: reuse frames must match it
			int64_t lastSceneRefreshTick = 0;
			std::vector<RE::FormID> refreshRefs;  // references drawn into the cache on this refresh frame
			RE::NiPoint3 sun0{};
			RE::NiPoint3 pos0{};
			int64_t refreshTick = 0;
			int64_t lastGrowthRefreshTick = 0;
			uint32_t cascadeAtRefresh = UINT32_MAX;
			bool prepared = false;  // this frame's decision is made and the camera is set (before the pre-pass)
			bool decided = false;   // ... made when the cascade was gathered (Decide), and not acted on yet
			Decision decision = Decision::Off;
			uint32_t decidedReason = kReasonCount;
			uint32_t keptInRow = 0;  // frames kept since the cascade was last drawn

			// this cascade render
			Mode mode = Mode::Off;
			bool activeCascade = false;  // inside the far cascade's main render
			bool targetsCaptured = false;
			bool targetsOk = false;
			bool sealed = false;  // refresh frame: the still casters are copied into the cache, everything after draws as usual
			bool copied = false;  // ... and the copy was made
			bool tainted = false;  // refresh frame: a moving caster had to be drawn before the copy (it is in the image)
			void* accumulator = nullptr;
			GroupState startState{};  // at the start of the far cascade's accumulator render
			std::vector<HeldPass> held;  // refresh frame: moving casters, drawn after the copy
			// Shapes of still references that were seen to move (animated parts of a static: wheels, banners, water
			// wheels; measured 19/12: something at the plains spot moved every frame). They are treated as moving from the
			// next refresh on, so they cannot keep the cache refreshing. Emptied with the scene (a cell change) and when big.
			std::unordered_set<const RE::BSGeometry*> volatileShapes;
			uint32_t movedLogged = 0;
			ID3D11DepthStencilView* savedDSV = nullptr;
			uint32_t newStill = 0;

			// shadow map and our copy of it
			ID3D11Resource* shadowResource = nullptr;  // identity only, not held
			UINT shadowSubresource = 0;
			D3D11_TEXTURE2D_DESC cacheDesc{};
			winrt::com_ptr<ID3D11Texture2D> cacheTexture;

			// statistics since the last log
			uint64_t frames = 0, refreshFrames = 0, reuseFrames = 0, skipped = 0, drawnStill = 0, drawnNew = 0, drawnOther = 0, heldBack = 0;
			uint64_t taintedRefreshes = 0, restoredReplays = 0, keptFrames = 0;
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
		bool accumulatorHooked = false;
		std::uintptr_t accumulatorVtable = 0;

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
			if (s.savedDSV)
				s.savedDSV->Release();
			s.savedDSV = nullptr;
		}

		// Reads the depth target the engine bound for this cascade and makes sure our texture matches the slice.
		bool CaptureTargets()
		{
			auto& s = *state;
			s.targetsCaptured = true;
			s.targetsOk = false;
			auto* context = globals::d3d::context;
			context->OMGetRenderTargets(0, nullptr, &s.savedDSV);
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

			// A copy target only, never bound; the depth bind flag keeps a depth format creatable.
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
				s.cacheTexture = nullptr;
				s.cacheDesc = want;
				if (FAILED(globals::d3d::device->CreateTexture2D(&want, nullptr, s.cacheTexture.put()))) {
					logger::warn("[Dovakarn shadows] far cascade cache: could not create its {}x{} depth copy (format {})", want.Width, want.Height, static_cast<int>(want.Format));
					s.cacheTexture = nullptr;
					return false;
				}
				logger::info("[Dovakarn shadows] far cascade cache: depth copy {}x{} format {} (shadow map slice {} mip {})", want.Width, want.Height,
					static_cast<int>(want.Format), slice, mip);
				if (s.mode == Mode::Reuse)
					return false;  // a new texture holds nothing yet: this frame draws everything
			}
			s.targetsOk = true;
			return true;
		}

		// Copies between the shadow map slice and our texture with no target bound (a bound depth target is never
		// copied), then binds again exactly what was bound.
		void CopyWithTargetsUnbound(bool a_toShadowMap)
		{
			auto& s = *state;
			auto* context = globals::d3d::context;
			ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			ID3D11DepthStencilView* dsv = nullptr;
			context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
			context->OMSetRenderTargets(0, nullptr, nullptr);
			if (a_toShadowMap)
				context->CopySubresourceRegion(s.shadowResource, s.shadowSubresource, 0, 0, 0, s.cacheTexture.get(), 0, nullptr);
			else
				context->CopySubresourceRegion(s.cacheTexture.get(), 0, 0, 0, 0, s.shadowResource, s.shadowSubresource, nullptr);
			context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
			for (auto* v : rtv)
				if (v)
					v->Release();
			if (dsv)
				dsv->Release();
		}

		bool BoundDepthIsSlice()
		{
			ID3D11DepthStencilView* dsv = nullptr;
			globals::d3d::context->OMGetRenderTargets(0, nullptr, &dsv);
			const bool same = dsv && dsv == state->savedDSV;
			if (dsv)
				dsv->Release();
			return same;
		}

		// Draws the held passes through the pass draw, then ends the technique the way the range render does
		// (BSBatchRenderer end technique, AE 107653: restores the last shader's technique and clears the pass draw's
		// technique and material cache), so whatever the engine draws next starts from the same place as without us.
		// Writes depth mode and depth bias into the renderer's state and marks them for the next draw, the way the
		// accumulator's group render does (0x1414b3d50: depth mode -> state flag 0x4, depth bias -> 0x40).
		void SetDepthState(const GroupState& a_state)
		{
			auto& r = globals::game::shadowState->GetRuntimeData();
			auto& flags = *reinterpret_cast<uint32_t*>(&r.stateUpdateFlags);
			if (static_cast<uint32_t>(r.depthStencilDepthMode) != a_state.depthMode) {
				r.depthStencilDepthMode = static_cast<decltype(r.depthStencilDepthMode)>(a_state.depthMode);
				flags |= 0x4;
			}
			if (r.rasterStateDepthBiasMode != a_state.depthBias) {
				r.rasterStateDepthBiasMode = a_state.depthBias;
				flags |= 0x40;
			}
		}

		void DrawHeld()
		{
			auto& s = *state;
			if (s.held.empty())
				return;
			const GroupState now = CurrentGroupState();
			bool changed = false;
			for (auto& h : s.held) {
				if (!(h.state == now) || changed) {
					SetDepthState(h.state);  // the depth mode and depth bias its group had (stencil differences taint the refresh instead)
					changed = true;
				}
				h.draw(reinterpret_cast<RE::BSRenderPass*>(h.pass), h.technique, h.alphaTest, h.renderFlags);
			}
			if (changed) {
				SetDepthState(now);
				s.restoredReplays++;
			}
			s.held.clear();
			using EndTechnique_t = void();
			static REL::Relocation<EndTechnique_t*> endTechnique{ REL::ID(107653) };
			endTechnique();
		}

		// Refresh frame, the accumulator's depth passes are drawn: the slice holds the still casters only.
		void Seal()
		{
			auto& s = *state;
			s.sealed = true;
			if (s.targetsOk && !s.disabled) {
				if (BoundDepthIsSlice()) {
					CopyWithTargetsUnbound(false);  // our texture = the still casters
					s.copied = true;
				} else {
					logger::warn("[Dovakarn shadows] far cascade cache off: the far cascade's depth target changed during its render");
					s.disabled = true;
					s.valid = false;
				}
			}
			const GroupState now = CurrentGroupState();
			if (!HeldStatesMatch(s.held, now)) {
				// Depth mode and depth bias are put back per held caster for its replay; a different stencil state is not
				// (drawn anyway, never lose a shadow, but this image is not kept).
				if (std::any_of(s.held.begin(), s.held.end(), [&](const HeldPass& h) { return h.state.stencilMode != now.stencilMode || h.state.stencilRef != now.stencilRef; }))
					s.tainted = true;
				static bool told = false;
				if (!told) {
					told = true;
					const auto it = std::find_if(s.held.begin(), s.held.end(), [&](const HeldPass& h) { return !(h.state == now); });
					logger::info("[Dovakarn shadows] far cascade cache: a held caster was taken in depth mode {} stencil {}/{} depth bias {}, "
								 "the replay runs in depth mode {} stencil {}/{} depth bias {} (start of the render: {} {}/{} {}); {}",
						it->state.depthMode, it->state.stencilMode, it->state.stencilRef, it->state.depthBias, now.depthMode, now.stencilMode, now.stencilRef,
						now.depthBias, s.startState.depthMode, s.startState.stencilMode, s.startState.stencilRef, s.startState.depthBias,
						s.tainted ? "that refresh is not kept" : "its depth state is put back for its replay");
				}
			}
			DrawHeld();
		}

		void ApplyFrozenCamera(RE::NiCamera* a_camera)
		{
			auto* bytes = reinterpret_cast<std::byte*>(a_camera);
			std::memcpy(bytes + kXformBegin, state->frozenXform, sizeof(state->frozenXform));
			std::memcpy(bytes + kDataBegin, state->frozenData, sizeof(state->frozenData));
		}

		const RE::NiFrustum& FrozenFrustum()
		{
			return *reinterpret_cast<const RE::NiFrustum*>(state->frozenData + (kFrustum - kDataBegin));
		}

		inline void Widen(float& a_lo, float& a_hi, float a_grow)
		{
			const float c = (a_lo + a_hi) * 0.5f, h = (a_hi - a_lo) * 0.5f * a_grow;
			a_lo = c - h;
			a_hi = c + h;
		}

		void FreezeCamera(RE::NiCamera* a_camera, float a_margin)
		{
			auto& frustum = a_camera->GetRuntimeData2().viewFrustum;
			const float grow = 1.0f + a_margin;
			Widen(frustum.fLeft, frustum.fRight, grow);
			Widen(frustum.fBottom, frustum.fTop, grow);
			Widen(frustum.fNear, frustum.fFar, grow);
			auto* bytes = reinterpret_cast<std::byte*>(a_camera);
			std::memcpy(state->frozenXform, bytes + kXformBegin, sizeof(state->frozenXform));
			std::memcpy(state->frozenData, bytes + kDataBegin, sizeof(state->frozenData));
		}

		// [a, b] moved by up to a_slack either way still inside [fa, fb] (either order of the ends).
		inline bool Inside(float a_a, float a_b, float a_fa, float a_fb, float a_slack)
		{
			return std::min(a_a, a_b) - a_slack >= std::min(a_fa, a_fb) && std::max(a_a, a_b) + a_slack <= std::max(a_fa, a_fb);
		}

		// The ground the engine wants this frame (its own frustum from its own camera position) still inside the frozen
		// frustum. The engine camera moved by d since the refresh: in the frozen camera's frame that shifts the wanted box
		// by d's part along the sun in depth and by its part across the sun sideways (in an unknown direction across, so
		// all four sides allow the whole of it). A sun turn smaller than the redraw angle shifts it by at most
		// sin(angle) times the frustum's reach.
		bool Contained(const RE::NiFrustum& a_now, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_sun)
		{
			const auto& s = *state;
			const auto& fz = FrozenFrustum();
			const RE::NiPoint3 d = a_pos - s.pos0;
			const float along = d.Dot(s.sun0);
			const float across = (d - s.sun0 * along).Length();
			const float cosA = std::clamp(a_sun.Dot(s.sun0) / std::max(a_sun.Length(), 1e-6f), -1.0f, 1.0f);
			const float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
			const float reach = std::max(std::fabs(a_now.fNear), std::fabs(a_now.fFar)) +
			                    std::max({ std::fabs(a_now.fLeft), std::fabs(a_now.fRight), std::fabs(a_now.fTop), std::fabs(a_now.fBottom) });
			const float turn = sinA * reach;
			return Inside(a_now.fLeft, a_now.fRight, fz.fLeft, fz.fRight, across + turn) &&
			       Inside(a_now.fBottom, a_now.fTop, fz.fBottom, fz.fTop, across + turn) &&
			       Inside(a_now.fNear, a_now.fFar, fz.fNear, fz.fFar, std::fabs(along) + turn);
		}

		float CosDegrees(float a_degrees)
		{
			return std::cos(a_degrees * 3.14159265f / 180.0f);
		}

		// BSShaderAccumulator::FinishAccumulatingPreResolveDepth (vtable index 0x2A): draws the depth passes. Every
		// accumulator in the game goes through here; only the far cascade's, on a refresh frame, does anything more.
		struct Accumulator_FinishAccumulatingPreResolveDepth
		{
			static void thunk(RE::BSShaderAccumulator* a_this, uint32_t a_flags)
			{
				func(a_this, a_flags);
				if (state && state->activeCascade && state->mode == Mode::Refresh && !state->sealed && state->accumulator == a_this)
					Seal();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install(bool a_prePassHooked)
	{
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		ticksPerSecond = static_cast<double>(f.QuadPart);
		runtimeOk = REL::Module::IsAE() && a_prePassHooked;
		if (!runtimeOk)
			return;
		accumulatorVtable = RE::VTABLE_BSShaderAccumulator[0].address();
		stl::write_vfunc<0x2A, Accumulator_FinishAccumulatingPreResolveDepth>(RE::VTABLE_BSShaderAccumulator[0]);
		accumulatorHooked = true;
	}

	namespace
	{
		// Why this frame has to redraw the still casters, or kReasonCount when the cache still stands. a_camera is the
		// engine's own for this frame.
		uint32_t RefreshReason(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, RE::NiCamera* a_camera, int64_t a_now)
		{
			auto& s = *state;
			const RE::NiPoint3 sun = a_light->GetShadowDirectionalLightRuntimeData().sunVector;
			const RE::NiPoint3 pos = a_camera->world.translate;
			const auto& frustum = a_camera->GetRuntimeData2().viewFrustum;  // this frame's (SetFrameCamera)
			const bool sceneDue = static_cast<double>(a_now - s.lastSceneRefreshTick) / ticksPerSecond >= kMinSecondsBetweenSceneRefreshes;
			if (!s.valid)
				return kFirst;
			if (sceneDue && cachedRefGone.load(std::memory_order_relaxed))
				return kRefGone;
			if (sceneDue && sceneChanged.load(std::memory_order_relaxed))
				return kScene;
			if (s.pendingRefresh && (s.pendingReason != kGrowth || static_cast<double>(a_now - s.lastGrowthRefreshTick) / ticksPerSecond >= kMinSecondsBetweenGrowthRefreshes))
				return s.pendingReason;
			if (s.cascadeAtRefresh != a_cascade || frustum.bOrtho != FrozenFrustum().bOrtho)
				return kTarget;
			if (static_cast<double>(a_now - s.refreshTick) / ticksPerSecond > settings.farCascadeCacheSeconds)
				return kAge;
			if (sun.Dot(s.sun0) < CosDegrees(settings.farCascadeSunDegrees) * sun.Length())
				return kSun;
			if (!Contained(frustum, pos, sun))
				return kMoved;
			return kReasonCount;
		}
	}

	Decision Decide(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, uint32_t a_frame, bool a_mayKeep)
	{
		if (!runtimeOk || !state || !a_light)
			return Decision::Off;
		auto& s = *state;
		s.decided = false;
		s.decision = Decision::Off;
		if (!settings.farCascadeCache || s.disabled)
			return Decision::Off;
		auto& descriptors = a_light->GetRuntimeData().shadowmapDescriptors;
		auto* camera = descriptors[a_cascade].camera.get();
		if (!camera || a_cascade + 1 != descriptors.size())
			return Decision::Off;
		s.decidedReason = RefreshReason(a_light, a_cascade, camera, Now());
		const uint32_t every = static_cast<uint32_t>(settings.farCascadeEvery);
		if (s.decidedReason != kReasonCount)
			s.decision = Decision::Refresh;
		else if (a_mayKeep && every > 1 && a_frame % every != 0 && s.keptInRow + 1 < every)
			s.decision = Decision::Keep;
		else
			s.decision = Decision::Reuse;
		s.keptInRow = s.decision == Decision::Keep ? s.keptInRow + 1 : 0;
		s.decided = true;
		s.prepared = false;
		return s.decision;
	}

	bool KeptThisFrame(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		return state && state->decision == Decision::Keep && a_light && a_cascade != 0 && a_cascade + 1 == a_light->GetRuntimeData().shadowmapDescriptors.size();
	}

	bool CachedAndUnmoved(const RE::BSGeometry* a_geometry)
	{
		if (!state || !state->decided || state->decision != Decision::Reuse || !settings.farCascadeSkipEarly)
			return false;
		const auto* e = Find(a_geometry);
		return e && Unmoved(*e, a_geometry);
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

		const bool decided = std::exchange(s.decided, false);  // a decision made at the gather stands, whatever changed since
		if (!decided) {
			s.decision = Decision::Off;
			if (!settings.farCascadeCache) {
				s.valid = false;
				s.disabled = false;
				return;
			}
			if (s.disabled)
				return;
		}
		if (s.decision == Decision::Keep) {
			ApplyFrozenCamera(camera);  // the camera of the image that stays
			s.keptFrames++;
			s.frames++;
			return;
		}

		const int64_t now = Now();
		const auto& dirData = a_light->GetShadowDirectionalLightRuntimeData();
		const RE::NiPoint3 sun = dirData.sunVector;
		const RE::NiPoint3 pos = camera->world.translate;

		const uint32_t reason = decided ? s.decidedReason : RefreshReason(a_light, a_cascade, camera, now);

		s.newStill = 0;

		if (reason != kReasonCount) {
			if (!FullViewport()) {
				logger::warn("[Dovakarn shadows] far cascade cache off: bDirShadowMapFullViewPort is 0 in this game's INI");
				s.disabled = true;
				s.valid = false;
				return;
			}
			s.reasons[reason]++;
			if (reason == kGrowth)
				s.lastGrowthRefreshTick = now;
			if (reason == kScene || reason == kRefGone) {
				s.lastSceneRefreshTick = now;
				s.volatileShapes.clear();  // shapes may have been freed and their addresses reused
			}
			// this refresh redraws everything there is now: earlier scene changes are covered
			sceneChanged.store(false, std::memory_order_relaxed);
			cachedRefGone.store(false, std::memory_order_relaxed);
			s.refreshRefs.clear();
			FreezeCamera(camera, settings.farCascadeMargin);
			const float len = sun.Length();
			s.sun0 = len > 0 ? sun * (1.0f / len) : sun;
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
		auto& s = *state;
		s.targetsCaptured = false;
		s.targetsOk = false;
		s.sealed = false;
		s.copied = false;
		s.tainted = false;
		s.accumulator = nullptr;
		s.held.clear();
		const uint32_t count = a_light ? a_light->GetRuntimeData().shadowmapDescriptors.size() : 0;
		if (count < 2 || a_cascade != count - 1) {
			s.activeCascade = false;
			return;
		}
		if (s.decision == Decision::Keep) {
			s.activeCascade = false;
			return;
		}
		s.activeCascade = true;
		if (s.mode != Mode::Off && !a_light->GetRuntimeData().shadowmapDescriptors[a_cascade].clearRenderTarget) {
			// The slice is not cleared before this cascade draws: the cache cannot stand in for it.
			logger::warn("[Dovakarn shadows] far cascade cache off: the engine does not clear the far cascade's shadow map here");
			s.disabled = true;
			s.valid = false;
			s.mode = Mode::Off;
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

	void OnAccumulateStart(void* a_accumulator)
	{
		if (!state || !state->activeCascade || state->mode == Mode::Off || state->targetsCaptured)
			return;
		auto& s = *state;
		if (!accumulatorHooked || !a_accumulator || *reinterpret_cast<const std::uintptr_t*>(a_accumulator) != accumulatorVtable) {
			// The copy on a refresh frame rides on BSShaderAccumulator's depth pass call: without it, stay plain.
			logger::warn("[Dovakarn shadows] far cascade cache off: the far cascade's accumulator is not a plain BSShaderAccumulator");
			s.disabled = true;
			s.valid = false;
			s.mode = Mode::Off;  // a reuse frame's frozen camera is still in place: drawing everything into it is correct
			return;
		}
		s.accumulator = a_accumulator;
		s.startState = CurrentGroupState();
		if (s.held.capacity() < 1024)
			s.held.reserve(1024);
		if (!CaptureTargets()) {
			s.valid = false;
			s.mode = Mode::Off;
			return;
		}
		if (s.mode == Mode::Reuse)
			CopyWithTargetsUnbound(true);  // slice = still casters
	}

	bool TakePass(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags, DrawFn a_draw)
	{
		if (!state || !state->activeCascade || state->mode == Mode::Off || !a_pass)
			return false;
		auto& s = *state;
		if (!s.targetsCaptured) {
			// A pass before the shadow map render's accumulator start: not expected. Draw everything this frame.
			s.mode = Mode::Off;
			s.valid = false;
			return false;
		}
		const auto* geometry = a_pass->geometry;

		if (s.mode == Mode::Reuse) {
			if (!geometry)
				return false;
			if (const auto* e = Find(geometry)) {
				if (Unmoved(*e, geometry)) {
					s.skipped++;
					return true;
				}
				s.pendingRefresh = true;
				s.pendingReason = kCasterMoved;
				if (s.volatileShapes.size() < 4096)
					s.volatileShapes.insert(geometry);
				if (s.movedLogged < 8) {
					s.movedLogged++;
					const auto* ref = geometry->GetUserData();
					const auto* base = ref ? ref->GetBaseObject() : nullptr;
					logger::info("[Dovakarn shadows] far cascade cache: a cached {} moved: shape '{}', reference {:08X}, base {:08X} '{}'; it is treated as moving from now on",
						static_cast<int>(Classify(a_pass)), geometry->name.c_str(), ref ? ref->GetFormID() : 0, base ? base->GetFormID() : 0,
						base ? base->GetName() : "");
				}
				s.drawnStill++;
				return false;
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
			return false;
		}

		// Refresh frame
		if (s.sealed) {
			s.drawnOther++;
			return false;  // after the copy: draws into the slice only
		}
		if (geometry) {
			const auto kind = Classify(a_pass);
			if (IsStill(kind) && !s.volatileShapes.contains(geometry) && Insert(geometry)) {
				s.cachedCount++;
				s.drawnStill++;
				if (kind != CasterKind::NoRef)
					if (const auto* ref = geometry->GetUserData())
						s.refreshRefs.push_back(ref->GetFormID());
				return false;  // into the slice now, into the cache with the copy
			}
		}
		// Moving (or not rememberable): held back until the still casters are copied, with the group state it was taken in.
		if (!a_draw) {
			s.tainted = true;
			s.drawnOther++;
			return false;
		}
		auto& h = s.held.emplace_back();
		std::memcpy(h.pass, a_pass, sizeof(h.pass));
		h.technique = a_technique;
		h.alphaTest = a_alphaTest;
		h.renderFlags = a_renderFlags;
		h.draw = a_draw;
		h.state = CurrentGroupState();
		s.heldBack++;
		return true;
	}

	void EndCascade(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		if (!state)
			return;
		auto& s = *state;
		if (s.decision == Decision::Keep && a_light && a_cascade + 1 == a_light->GetRuntimeData().shadowmapDescriptors.size()) {
			s.decision = Decision::Off;
			s.prepared = false;
			return;
		}
		if (!s.activeCascade)
			return;
		s.activeCascade = false;
		s.prepared = false;  // the far cascade is done for this frame
		if (!s.held.empty()) {
			// The depth pass call never came for this accumulator (another mod replaced it?). Draw what was held back only
			// if the slice is still the bound depth target and the state still matches; otherwise those shadows are lost
			// for this one frame. Either way the cache turns itself off.
			const bool drawable = s.targetsOk && BoundDepthIsSlice() && HeldStatesMatch(s.held, CurrentGroupState());
			logger::warn("[Dovakarn shadows] far cascade cache off: {} held-back casters were still waiting at the end of the far cascade; {}",
				s.held.size(), drawable ? "drawn there" : "the shadows of moving things in the far cascade were lost for one frame");
			s.disabled = true;
			s.valid = false;
			if (drawable)
				DrawHeld();
			else
				s.held.clear();
		}
		if (s.mode == Mode::Off) {
			refreshing.store(false, std::memory_order_relaxed);
			ReleaseTargets();
			return;
		}

		const auto& descriptor = a_light->GetRuntimeData().shadowmapDescriptors[a_cascade];
		if (s.mode == Mode::Reuse && s.targetsOk && std::memcmp(&descriptor.lightTransform, &s.frozenLightTransform, sizeof(s.frozenLightTransform)) != 0) {
			// The frozen camera did not hold (something set the camera after us): the cached image is for another view.
			logger::warn("[Dovakarn shadows] far cascade cache off: the far cascade's world-to-shadow matrix changed on a reuse frame");
			s.disabled = true;
			s.valid = false;
		}
		if (s.mode == Mode::Refresh) {
			if (s.tainted)
				s.taintedRefreshes++;
			if (s.copied && !s.disabled && !s.tainted) {
				s.frozenLightTransform = descriptor.lightTransform;
				std::sort(s.refreshRefs.begin(), s.refreshRefs.end());
				s.refreshRefs.erase(std::unique(s.refreshRefs.begin(), s.refreshRefs.end()), s.refreshRefs.end());
				{
					std::lock_guard lock{ cachedRefsLock };
					cachedRefs.swap(s.refreshRefs);
				}
				s.refreshRefs.clear();
				s.valid = true;
			} else {
				s.valid = false;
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
		const auto& fz = FrozenFrustum();
		logger::info("[Dovakarn shadows] far cascade cache over {} frames: {} kept, {} refresh ({} not kept: a moving caster drawn in other stencil state; {} replays with depth state put back), {} reuse ({}); a frame: skipped {:.0f}, still drawn {:.0f}, "
					 "new still drawn {:.0f}, moving drawn {:.0f}, held back {:.0f}; cached casters {}; frozen l {:.0f} r {:.0f} t {:.0f} b {:.0f} n {:.0f} f {:.0f}; "
					 "margin {:.2f}, sun {:.2f} deg, max {:.1f} s{}",
			s.frames, s.keptFrames, s.refreshFrames, s.taintedRefreshes, s.restoredReplays, s.reuseFrames, reasons.empty() ? "no refreshes" : reasons,
			s.skipped / f, s.drawnStill / f, s.drawnNew / f, s.drawnOther / f, s.heldBack / f, s.cachedCount,
			fz.fLeft, fz.fRight, fz.fTop, fz.fBottom, fz.fNear, fz.fFar,
			settings.farCascadeMargin, settings.farCascadeSunDegrees, settings.farCascadeCacheSeconds, s.disabled ? " (turned itself off, see above)" : "");
		s.frames = s.keptFrames = s.refreshFrames = s.reuseFrames = s.skipped = s.drawnStill = s.drawnNew = s.drawnOther = s.heldBack = s.taintedRefreshes = s.restoredReplays = 0;
		std::fill(std::begin(s.reasons), std::end(s.reasons), 0ull);
	}
}
