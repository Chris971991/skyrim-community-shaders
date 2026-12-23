#include "Dovakarn/FarCascadeCache.h"

#include "Dovakarn/ShadowGather.h"
#include "Dovakarn/ShadowRules.h"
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
//   - ... or goes without an event (hidden by a script, switched off, its 3D made again, moved out of the ground the
//     cascade gathers): every cached reference is looked at once in 30 frames (SweepRefs), and a change asks for a refresh.
//   - a cached caster that moves (any change of its world transform): drawn where it is and refreshed next frame.
//   - trees swaying in the wind: whatever has the swaying shader's flag is drawn every time (or, with FarCascadeCacheTrees=1, while whoever makes
//     them sway sets treesMove).
//   - what stands on the edge of the view's cull planes, which the engine's own jobs (108492) drop in one frame and hand over in the next (Whiterun,
//     24/12/2026: one object of 3127, 32,600 texels): the image is gathered with FarCascadeRoom units more, so it is always in it.
//   - the light itself: another light object, a sun that turned, or a cascade camera that turned any other way.
//   - anything not thought of here: FarCascadeCacheSeconds, 4 seconds.
// [Perf] ShadowVerify=N draws the still casters again through the kept camera every Nth frame and compares the images.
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
		constexpr double kMinSecondsBetweenGrowthRefreshes = 0.5;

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
			kTrees,
			kVerify,
			kReasonCount
		};
		constexpr const char* kReasonNames[kReasonCount] = { "first", "age", "sun", "view left the cached area", "new casters", "caster moved",
			"cascade changed", "cells attached or detached", "a cached reference went", "trees began or stopped swaying", "checked" };
		constexpr double kMinSecondsBetweenSceneRefreshes = 0.1;

		// ShadowVerify: a still caster of an image, to say by name what came or went between two
		struct Made
		{
			const void* shape;  // only compared
			RE::FormID ref, base;
			CasterKind kind;
			float ball[4];
			char name[40];
		};

		// A reference in the cached image: where it stood and the 3D it had.
		struct CachedRef
		{
			RE::FormID id;
			RE::NiPoint3 at;
			const void* root;  // only compared
		};

		// Camera bytes frozen: local and world transforms (0x48..0xB0), world-to-camera, frustum, port (0x110..0x188).
		constexpr std::ptrdiff_t kXformBegin = 0x48, kWorldXform = 0x7C, kXformEnd = 0xB0, kDataBegin = 0x110, kDataEnd = 0x188, kFrustum = 0x150;

		struct State
		{
			Gather::KeptTable table;  // the shapes of the kept image, and what is known of the objects they belong to
			uint32_t cachedCount = 0;

			bool valid = false;
			bool pendingRefresh = false;
			uint32_t pendingReason = kFirst;
			bool disabled = false;  // set when the shadow map cannot be cached here; cleared when the switch is turned off and on

			std::byte frozenXform[kXformEnd - kXformBegin]{};
			std::byte frozenData[kDataEnd - kDataBegin]{};
			REX::W32::XMFLOAT4X4 frozenLightTransform{};  // the refresh frame's world-to-shadow matrix: reuse frames must match it
			int64_t lastSceneRefreshTick = 0;
			std::vector<CachedRef> refreshRefs;  // references drawn into the cache on this refresh frame
			size_t sweepAt = 0;
			// References that asked for a refresh by being gone: once each until the scene changes, so one whose shapes are
			// drawn although it is off (kept alive by something else) cannot keep the cache refreshing.
			std::unordered_set<RE::FormID> sweptOut;
			const void* lightAtRefresh = nullptr;
			bool treesStill = true;  // at the last refresh

			// How far the far moving casters go between draws (FarCascadeEvery)
			Rules::MoverWatch movers;
			bool watching = false;
			bool haveView = false;
			RE::NiTransform view{};  // the world camera at the last gather
			float watchFrom = 0;     // casters nearer than this cannot wear the far cascade's shadow

			// Where a kept map pays (FarCascadeFrom)
			Rules::Worth worth;
			uint32_t from = 0;
			bool thin = false;      // no map is kept this frame for that reason
			bool counting = false;  // ... and its still casters are counted
			uint32_t counted = 0;
			uint64_t thinFrames = 0;

			// The planes the image was gathered with (FarCascadeRoom), and those the engine asked for at the last image
			float imagePlanes[24]{}, wantedPlanes[24]{};
			uint32_t imageMask = 0, wantedMask = 0;

			// ShadowVerify
			bool verifying = false;
			std::vector<Made> made, madeBefore;
			RE::NiTransform imageView{};
			RE::NiPoint3 imageSun{}, sunNow{};
			int64_t imageTick = 0;
			winrt::com_ptr<ID3D11Texture2D> verifyKept, verifyFresh;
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
			Rules::Patience patience;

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
			uint64_t plainFrames = 0, unseenImages = 0;
			uint64_t taintedRefreshes = 0, restoredReplays = 0, keptFrames = 0, tooFast = 0;
			float fastest = 0;
			uint64_t reasons[kReasonCount]{};
		};

		State* state = nullptr;

		// Scene events (any thread) -> the render thread.
		std::atomic<bool> sceneChanged{ false };
		std::atomic<bool> cachedRefGone{ false };
		std::atomic<bool> refreshing{ false };  // a refresh frame is drawing: its new reference list is not swapped in yet
		std::mutex cachedRefsLock;
		std::vector<CachedRef> cachedRefs;  // sorted by id; the references in the current cache. Written by the render thread only.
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
						const auto it = std::lower_bound(cachedRefs.begin(), cachedRefs.end(), a_event->formID, [](const CachedRef& r, RE::FormID id) { return r.id < id; });
						if (it != cachedRefs.end() && it->id == a_event->formID)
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

		inline bool TreesStill() { return settings.farCascadeCacheTrees && !treesMove.load(std::memory_order_relaxed); }

		inline Rules::V3 ToV3(const RE::NiPoint3& a_point) { return { a_point.x, a_point.y, a_point.z }; }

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
		double Seconds(int64_t a_ticks) { return static_cast<double>(a_ticks) / ticksPerSecond; }

		// What the shader makes sway (leaves, and plants that are no trees to the game) by what the trees were at the last refresh: the image was
		// made with that. The rest of a tree stands as still as a house.
		bool IsStill(const RE::BSRenderPass* a_pass, CasterKind a_kind)
		{
			if (a_kind != CasterKind::Static && a_kind != CasterKind::NoRef && a_kind != CasterKind::Tree)
				return false;
			const bool sways = a_pass->shaderProperty && a_pass->shaderProperty->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim);
			return Rules::StandsStill(a_kind == CasterKind::Tree, sways, state->treesStill, settings.farCascadeTrunks);
		}

		// The angle between two rotations, in degrees (small ones; exactly 0 for the same).
		float TurnDegrees(const RE::NiMatrix3& a_from, const RE::NiMatrix3& a_to)
		{
			float sum = 0;
			for (int r = 0; r < 3; ++r)
				for (int k = 0; k < 3; ++k) {
					const float d = a_from.entry[r][k] - a_to.entry[r][k];
					sum += d * d;
				}
			return 2.0f * std::asin(std::min(1.0f, std::sqrt(sum / 8.0f))) * 57.2957795f;
		}

		// A thirtieth of the cached references a frame: is each still there, shown, where it was, with the 3D it had? What is
		// not has left its shadow in the image, and no event told us.
		void SweepRefs()
		{
			auto& s = *state;
			// (read without the lock: this thread is the only one that writes it, and the form map has a lock of its own)
			const size_t count = cachedRefs.size();
			for (size_t n = std::min(count, std::max<size_t>(8, count / 30)); n; --n) {
				if (s.sweepAt >= count)
					s.sweepAt = 0;
				const auto& cached = cachedRefs[s.sweepAt++];
				auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(cached.id);
				auto* root = ref ? ref->Get3D() : nullptr;
				if (root && root == cached.root && !root->GetAppCulled() && !ref->IsDisabled() && !ref->IsDeleted() && ref->GetPosition() == cached.at)
					continue;
				if (s.sweptOut.size() < 4096 && s.sweptOut.insert(cached.id).second) {
					cachedRefGone.store(true, std::memory_order_relaxed);
					return;
				}
			}
		}

		// In the kept image, and exactly where it stood then?
		enum class InImage
		{
			No,
			Moved,
			Yes
		};
		InImage Look(const RE::BSGeometry* a_geometry)
		{
			const auto* e = state->table.Find(a_geometry);
			if (!e || !(e->marks & Gather::kCached))
				return InImage::No;
			return Gather::SameWorld(e->world, reinterpret_cast<const std::byte*>(&a_geometry->world)) ? InImage::Yes : InImage::Moved;
		}

		// A new image is about to be made: nothing is known to be in it.
		void StartOver()
		{
			auto& s = *state;
			s.valid = false;  // becomes valid when this frame's draw completes
			s.table.Clear();
			s.cachedCount = 0;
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
				s.verifying = false;  // nothing kept to compare with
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

		// ---- ShadowVerify: the kept image beside the same casters drawn now ----
		void CopyForReading(winrt::com_ptr<ID3D11Texture2D>& a_to)
		{
			auto& s = *state;
			D3D11_TEXTURE2D_DESC want = s.cacheDesc;
			want.Usage = D3D11_USAGE_STAGING;
			want.BindFlags = 0;
			want.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			D3D11_TEXTURE2D_DESC have{};
			if (a_to)
				a_to->GetDesc(&have);
			if (!a_to || std::memcmp(&have, &want, sizeof(want)) != 0) {
				a_to = nullptr;
				if (FAILED(globals::d3d::device->CreateTexture2D(&want, nullptr, a_to.put()))) {
					a_to = nullptr;
					return;
				}
			}
			globals::d3d::context->CopyResource(a_to.get(), s.cacheTexture.get());
		}

		void CompareImages()
		{
			auto& s = *state;
			auto* context = globals::d3d::context;
			D3D11_MAPPED_SUBRESOURCE kept{}, fresh{};
			if (!s.verifyKept || !s.verifyFresh || FAILED(context->Map(s.verifyKept.get(), 0, D3D11_MAP_READ, 0, &kept)))
				return;
			if (FAILED(context->Map(s.verifyFresh.get(), 0, D3D11_MAP_READ, 0, &fresh))) {
				context->Unmap(s.verifyKept.get(), 0);
				return;
			}
			// 100 steps of a 16 bit depth: the far cascade's own depth bias, under which nothing changes in the picture
			constexpr float kStep = 100.0f / 65535.0f;
			Rules::ImageDifference d;
			const auto compare = [&](auto a_read) {
				d = Rules::Compare(static_cast<const std::byte*>(kept.pData), static_cast<const std::byte*>(fresh.pData), kept.RowPitch, fresh.RowPitch,
					s.cacheDesc.Width, s.cacheDesc.Height, kStep, a_read);
			};
			bool known = true;
			switch (s.cacheDesc.Format) {
			case DXGI_FORMAT_R16_TYPELESS:
			case DXGI_FORMAT_D16_UNORM:
				compare([](const std::byte* a_row, uint32_t a_x) { return static_cast<float>(reinterpret_cast<const uint16_t*>(a_row)[a_x]) / 65535.0f; });
				break;
			case DXGI_FORMAT_R32_TYPELESS:
			case DXGI_FORMAT_D32_FLOAT:
				compare([](const std::byte* a_row, uint32_t a_x) { return reinterpret_cast<const float*>(a_row)[a_x]; });
				break;
			case DXGI_FORMAT_R24G8_TYPELESS:
			case DXGI_FORMAT_D24_UNORM_S8_UINT:
				compare([](const std::byte* a_row, uint32_t a_x) { return static_cast<float>(reinterpret_cast<const uint32_t*>(a_row)[a_x] & 0xFFFFFF) / 16777215.0f; });
				break;
			default:
				known = false;
			}
			context->Unmap(s.verifyKept.get(), 0);
			context->Unmap(s.verifyFresh.get(), 0);
			if (!known) {
				logger::info("[Dovakarn shadows] verify: format {} is not known here", static_cast<int>(s.cacheDesc.Format));
				return;
			}
			const auto& fz = *reinterpret_cast<const RE::NiFrustum*>(s.frozenData + (kFrustum - kDataBegin));
			const auto sunTurn = std::acos(std::clamp(s.sunNow.Dot(s.imageSun), -1.0f, 1.0f)) * 57.2957795f;
			logger::info("[Dovakarn shadows] verify: the image was {:.2f} s old, the view had moved {:.1f} units and turned {:.2f} degrees, the sun {:.3f}; "
						 "{} texels, {} covered, {} ghosts (worst {:.0f} units), {} lacking",
				Seconds(Now() - s.imageTick), (s.view.translate - s.imageView.translate).Length(), TurnDegrees(s.view.rotate, s.imageView.rotate), sunTurn,
				d.texels, d.covered, d.ghosts, d.worstGhost * std::fabs(fz.fFar - fz.fNear), d.lacking);
		}

		// The still casters one image has and the other lacks, by name.
		void NameDifferences()
		{
			auto& s = *state;
			const auto byShape = [](const Made& a, const Made& b) { return a.shape < b.shape; };
			const auto one = [](const Made& a, const Made& b) { return a.shape == b.shape; };
			std::sort(s.made.begin(), s.made.end(), byShape);
			s.made.erase(std::unique(s.made.begin(), s.made.end(), one), s.made.end());
			std::vector<Made> gone, came;
			std::set_difference(s.madeBefore.begin(), s.madeBefore.end(), s.made.begin(), s.made.end(), std::back_inserter(gone), byShape);
			std::set_difference(s.made.begin(), s.made.end(), s.madeBefore.begin(), s.madeBefore.end(), std::back_inserter(came), byShape);
			const auto tell = [&](const std::vector<Made>& a_list, const char* a_what) {
				if (a_list.empty())
					return;
				logger::info("[Dovakarn shadows] verify: {} still casters {}", a_list.size(), a_what);
				// the biggest first: a small one hardly shows
				auto list = a_list;
				std::sort(list.begin(), list.end(), [](const Made& a, const Made& b) { return a.ball[3] > b.ball[3]; });
				for (size_t i = 0; i < list.size() && i < 4; ++i) {
					const auto& m = list[i];
					auto* ref = m.ref ? RE::TESForm::LookupByID<RE::TESObjectREFR>(m.ref) : nullptr;
					auto* root = ref ? ref->Get3D() : nullptr;
					auto* fade = root ? root->AsFadeNode() : nullptr;
					logger::info("[Dovakarn shadows] verify:   '{}', reference {:08X}, base {:08X}, kind {}, at {:.0f} {:.0f} {:.0f}, radius {:.0f}; behind the view's limits by {:.1f} units, the image's by {:.1f} (above 0: outside); 3D {}, {}, fade {:.2f}, flags {:08X}",
						m.name, m.ref, m.base, static_cast<int>(m.kind), m.ball[0], m.ball[1], m.ball[2], m.ball[3],
						Gather::Beyond(s.wantedPlanes, s.wantedMask, m.ball), Gather::Beyond(s.imagePlanes, s.imageMask, m.ball),
						root ? "there" : m.ref ? "gone" : "without a reference", root && root->GetAppCulled() ? "hidden" : "shown",
						fade ? *reinterpret_cast<const float*>(reinterpret_cast<const std::byte*>(fade) + 0x130) : -1.0f,
						root ? Gather::Read<uint32_t>(root, Gather::kFlagsAt) : 0u);
				}
			};
			tell(gone, "of the kept image are not in the fresh one");
			tell(came, "of the fresh image are not in the kept one");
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
					if (s.verifying)
						CopyForReading(s.verifyKept);
					CopyWithTargetsUnbound(false);  // our texture = the still casters
					s.copied = true;
					if (s.verifying) {
						CopyForReading(s.verifyFresh);
						CompareImages();
						NameDifferences();
					}
					s.imageView = s.view;
					s.imageSun = s.sunNow;
					s.imageTick = Now();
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

		inline Rules::Box ToBox(const RE::NiFrustum& a_frustum)
		{
			return { a_frustum.fLeft, a_frustum.fRight, a_frustum.fTop, a_frustum.fBottom, a_frustum.fNear, a_frustum.fFar };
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
			const bool sceneDue = Seconds(a_now - s.lastSceneRefreshTick) >= kMinSecondsBetweenSceneRefreshes;
			if (!s.valid)
				return kFirst;
			if (sceneDue && cachedRefGone.load(std::memory_order_relaxed))
				return kRefGone;
			if (sceneDue && sceneChanged.load(std::memory_order_relaxed))
				return kScene;
			if (s.pendingRefresh && (s.pendingReason != kGrowth || static_cast<double>(a_now - s.lastGrowthRefreshTick) / ticksPerSecond >= kMinSecondsBetweenGrowthRefreshes))
				return s.pendingReason;
			if (s.cascadeAtRefresh != a_cascade || frustum.bOrtho != FrozenFrustum().bOrtho || s.lightAtRefresh != a_light)
				return kTarget;
			if (s.treesStill != TreesStill())
				return kTrees;
			if (static_cast<double>(a_now - s.refreshTick) / ticksPerSecond > settings.farCascadeCacheSeconds)
				return kAge;
			if (sun.Dot(s.sun0) < CosDegrees(settings.farCascadeSunDegrees) * sun.Length())
				return kSun;
			RE::NiMatrix3 frozenRotate;  // of the camera's world transform
			std::memcpy(&frozenRotate, s.frozenXform + (kWorldXform - kXformBegin), sizeof(frozenRotate));
			const float turned = TurnDegrees(frozenRotate, a_camera->world.rotate);
			if (turned > settings.farCascadeSunDegrees)
				return kSun;
			if (!Rules::Contained(ToBox(frustum), ToBox(FrozenFrustum()), ToV3(pos - s.pos0), ToV3(s.sun0), turned / 57.2957795f))
				return kMoved;
			return kReasonCount;
		}
	}

	Decision Decide(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade, uint32_t a_frame, const RE::NiAVObject* a_view, bool a_mayKeep, uint32_t a_width)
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
		s.from = Rules::Worth::From(settings.farCascadeFrom, a_width);
		s.thin = s.counting = false;
		if (!s.worth.Keep(s.from)) {
			s.counting = s.worth.Look();
			s.counted = 0;
			s.valid = false;
			s.keptInRow = 0;
			s.patience.Forget();
			s.treesStill = TreesStill();  // for the count
			s.thin = true;
			s.decided = true;
			s.prepared = false;
			return Decision::Off;
		}
		if (s.valid)
			SweepRefs();
		s.haveView = a_view != nullptr;
		if (a_view)
			s.view = a_view->world;
		// Where the near cascade ends (the engine's own number for this frame), and some: from there on bodies wear the far
		// cascade's shadow, their own on themselves included.
		const float nearEnds = a_light->GetShadowDirectionalLightRuntimeData().endSplitDistances[0];
		s.watchFrom = (nearEnds > 200.0f && nearEnds < 20000.0f ? nearEnds : 2000.0f) * 0.75f;
		const int64_t now = Now();
		s.decidedReason = RefreshReason(a_light, a_cascade, camera, now);
		if (s.decidedReason == kReasonCount && settings.shadowVerify > 0 && a_frame % static_cast<uint32_t>(settings.shadowVerify) == 0)
			s.decidedReason = kVerify;
		if (settings.farCascadeTurnWait) {
			bool plain = s.patience.Plain();
			if (!plain && s.decidedReason == kMoved && s.patience.Left()) {
				s.unseenImages++;
				plain = s.patience.Plain();
			}
			if (plain) {
				s.valid = false;
				s.keptInRow = 0;
				s.decided = true;
				s.prepared = false;
				return Decision::Off;
			}
		} else {
			s.patience.Forget();
		}
		const uint32_t every = static_cast<uint32_t>(settings.farCascadeEvery);
		if (s.decidedReason != kReasonCount) {
			s.decision = Decision::Refresh;
			StartOver();  // from here on what is gathered is written down (NoteGathered)
		} else if (a_mayKeep && every > 1 && a_frame % every != 0 && s.keptInRow + 1 < every) {
			s.decision = s.movers.MayKeep(Seconds(now)) ? Decision::Keep : Decision::Reuse;
			if (s.decision != Decision::Keep)
				s.tooFast++;
		} else {
			s.decision = Decision::Reuse;
		}
		s.keptInRow = s.decision == Decision::Keep ? s.keptInRow + 1 : 0;
		if (s.decision == Decision::Refresh)
			s.patience.Made();
		else
			s.patience.Shown();
		s.decided = true;
		s.prepared = false;
		return s.decision;
	}

	void ImagePlanes(float* a_planes, uint32_t& a_mask)
	{
		if (!state)
			return;
		auto& s = *state;
		std::memcpy(s.wantedPlanes, a_planes, sizeof(s.wantedPlanes));
		s.wantedMask = a_mask;
		if (s.decidedReason == kVerify && s.imageMask) {
			std::memcpy(a_planes, s.imagePlanes, sizeof(s.imagePlanes));
			a_mask = s.imageMask;
			return;
		}
		Gather::GiveRoom(a_planes, a_mask, settings.farCascadeRoom);
		std::memcpy(s.imagePlanes, a_planes, sizeof(s.imagePlanes));
		s.imageMask = a_mask;
	}

	bool KeptThisFrame(RE::BSShadowDirectionalLight* a_light, uint32_t a_cascade)
	{
		return state && state->decision == Decision::Keep && a_light && a_cascade != 0 && a_cascade + 1 == a_light->GetRuntimeData().shadowmapDescriptors.size();
	}

	bool CachedAndUnmoved(const RE::BSGeometry* a_geometry)
	{
		if (!state || !state->decided || state->decision != Decision::Reuse || !settings.farCascadeSkipEarly)
			return false;
		return Look(a_geometry) == InImage::Yes;
	}

	void NoteGathered(const RE::BSGeometry* a_geometry)
	{
		if (state && state->decided && state->decision == Decision::Refresh)
			state->table.Add(a_geometry, Gather::kRegistered);
	}

	Gather::KeptTable* Kept()
	{
		return state && state->decided && state->decision == Decision::Reuse && settings.farCascadeSkipObjects ? &state->table : nullptr;
	}

	bool GatheredForKept(const RE::BSGeometry* a_geometry)
	{
		const auto* e = state ? std::as_const(state->table).Find(a_geometry) : nullptr;
		return e && e->marks & Gather::kRegistered;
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
		if (decided && s.decision == Decision::Off) {
			(s.thin ? s.thinFrames : s.plainFrames)++;
			s.frames++;
			return;  // drawn the engine's way, through its own camera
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
			if (reason == kScene || reason == kRefGone)
				s.lastSceneRefreshTick = now;
			if (sceneChanged.load(std::memory_order_relaxed) || cachedRefGone.load(std::memory_order_relaxed))
				s.volatileShapes.clear();  // shapes may have been freed and their addresses reused
			if (reason == kScene)
				s.sweptOut.clear();
			// this refresh redraws everything there is now: earlier scene changes are covered
			sceneChanged.store(false, std::memory_order_relaxed);
			cachedRefGone.store(false, std::memory_order_relaxed);
			s.refreshRefs.clear();
			s.made.swap(s.madeBefore);
			s.made.clear();
			const float len = sun.Length();
			s.sunNow = len > 0 ? sun * (1.0f / len) : sun;
			s.verifying = reason == kVerify;
			if (s.verifying) {
				ApplyFrozenCamera(camera);  // the kept image's own camera, sun and age: only the casters are drawn again
			} else {
				FreezeCamera(camera, settings.farCascadeMargin);
				s.sun0 = s.sunNow;
				s.pos0 = pos;
				s.refreshTick = now;
			}
			s.cascadeAtRefresh = a_cascade;
			s.lightAtRefresh = a_light;
			s.treesStill = TreesStill();
			s.pendingRefresh = false;
			if (!decided)
				StartOver();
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
		s.watching = settings.farCascadeEvery > 1 && s.mode != Mode::Off;
		if (s.watching)
			s.movers.BeginDraw(Seconds(Now()));
		else
			s.movers.Forget();
	}

	void SettingsChanged()
	{
		if (state) {
			// A refresh already decided this frame used the old settings: refresh again on the next frame.
			state->pendingRefresh = true;
			state->pendingReason = kFirst;
			state->worth.Forget();  // counted anew, with the new numbers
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

	namespace
	{
		// A caster that moves, or may: how far it goes between draws says whether the next frame may keep the map.
		inline void Watch(const RE::BSGeometry* a_geometry)
		{
			auto& s = *state;
			if (!s.watching || !a_geometry)
				return;
			const auto& bound = a_geometry->worldBound;
			// (a bird or a butterfly is no body that could wear its own shadow, and its own is lost out there; a person's head is as
			// small, but the body under it is not)
			constexpr float kSmall = 16.0f;
			if (bound.radius < kSmall)
				return;
			if (s.haveView && (bound.center - s.view.translate).Length() + bound.radius < s.watchFrom)
				return;
			s.movers.See(a_geometry, ToV3(bound.center));
		}
	}

	bool TakePass(RE::BSRenderPass* a_pass, uint32_t a_technique, bool a_alphaTest, uint32_t a_renderFlags, DrawFn a_draw)
	{
		if (!state || !state->activeCascade || !a_pass)
			return false;
		auto& s = *state;
		if (s.mode == Mode::Off) {
			if (s.counting && a_pass->geometry && IsStill(a_pass, Classify(a_pass)) && !s.volatileShapes.contains(a_pass->geometry))
				s.counted++;
			return false;
		}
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
			if (const auto in = Look(geometry); in != InImage::No) {
				if (in == InImage::Yes) {
					s.skipped++;
					return true;
				}
				s.pendingRefresh = true;
				s.pendingReason = kCasterMoved;
				Watch(geometry);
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
			if (IsStill(a_pass, kind) && !s.volatileShapes.contains(geometry)) {
				s.drawnNew++;
				if (++s.newStill > std::max<uint32_t>(64, s.cachedCount / 5) && !s.pendingRefresh) {
					s.pendingRefresh = true;
					s.pendingReason = kGrowth;
				}
			} else {
				Watch(geometry);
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
			if (IsStill(a_pass, kind) && !s.volatileShapes.contains(geometry) && s.table.Add(geometry, Gather::kCached)) {
				s.cachedCount++;
				s.drawnStill++;
				if (settings.shadowVerify > 0) {
					const auto* ref = geometry->GetUserData();
					const auto* base = ref ? ref->GetBaseObject() : nullptr;
					const auto& bound = geometry->worldBound;
					auto& m = s.made.emplace_back(Made{ geometry, ref ? ref->GetFormID() : 0, base ? base->GetFormID() : 0, kind, { bound.center.x, bound.center.y, bound.center.z, bound.radius }, {} });
					strncpy_s(m.name, geometry->name.c_str() ? geometry->name.c_str() : "", _TRUNCATE);
				}
				if (kind != CasterKind::NoRef)
					if (auto* ref = geometry->GetUserData())
						s.refreshRefs.push_back({ ref->GetFormID(), ref->GetPosition(), ref->Get3D() });
				return false;  // into the slice now, into the cache with the copy
			}
			s.table.Add(geometry, Gather::kMoves);
			Watch(geometry);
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
		if (s.watching)
			s.fastest = std::max(s.fastest, s.movers.Fastest());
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
			if (std::exchange(s.counting, false))
				s.worth.Counted(s.counted, s.from);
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
				std::sort(s.refreshRefs.begin(), s.refreshRefs.end(), [](const CachedRef& a, const CachedRef& b) { return a.id < b.id; });
				s.refreshRefs.erase(std::unique(s.refreshRefs.begin(), s.refreshRefs.end(), [](const CachedRef& a, const CachedRef& b) { return a.id == b.id; }), s.refreshRefs.end());
				{
					std::lock_guard lock{ cachedRefsLock };
					cachedRefs.swap(s.refreshRefs);
				}
				s.refreshRefs.clear();
				s.valid = true;
				s.worth.Counted(s.cachedCount, s.from);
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
					 "drawn plainly while the view turned {} ({} images nobody saw), because too little stands still here {} (at the last look {}, kept from {}); margin {:.2f}, sun {:.2f} deg, max {:.1f} s; not kept because something far moved too fast {}, the fastest {:.0f} units a second{}",
			s.frames, s.keptFrames, s.refreshFrames, s.taintedRefreshes, s.restoredReplays, s.reuseFrames, reasons.empty() ? "no refreshes" : reasons,
			s.skipped / f, s.drawnStill / f, s.drawnNew / f, s.drawnOther / f, s.heldBack / f, s.cachedCount,
			fz.fLeft, fz.fRight, fz.fTop, fz.fBottom, fz.fNear, fz.fFar,
			s.plainFrames, s.unseenImages, s.thinFrames, s.worth.Last(), s.from, settings.farCascadeMargin, settings.farCascadeSunDegrees, settings.farCascadeCacheSeconds, s.tooFast, s.fastest, s.disabled ? " (turned itself off, see above)" : "");
		s.frames = s.keptFrames = s.refreshFrames = s.reuseFrames = s.skipped = s.drawnStill = s.drawnNew = s.drawnOther = s.heldBack = s.taintedRefreshes = s.restoredReplays = s.tooFast = s.plainFrames = s.unseenImages = s.thinFrames = 0;
		s.fastest = 0;
		std::fill(std::begin(s.reasons), std::end(s.reasons), 0ull);
	}
}
