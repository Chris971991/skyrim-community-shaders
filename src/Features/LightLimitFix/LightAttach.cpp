// Ported by the Dovakarn team (2026-12-19) from upstream Community Shaders 7610f9d3 (#3032), GPL-3.0.
// Switch: [Perf] LightAttachGate in CommunityShaders_Dovakarn.ini, read every call (upstream keeps it in LLF settings).
// On 1.6.1170: ShadowSceneNode::ProcessQueuedLights (id 106335) +0x6E2 is an E8 call to id 106342 (checked 19/12).
#include "Features/LightLimitFix/LightAttach.h"

#include "Features/LightLimitFix.h"
#include "Features/LightLimitFix/LightAttachGate.h"
#include "Globals.h"
#include "State.h"
#include "DovakarnPerf.h"

#include <atomic>
#include <cstring>
#include <mutex>

namespace LightAttach
{
	namespace
	{
		// The per-frame dynamic light call: inlined in ShadowSceneNode::ProcessQueuedLights on AE (same offset on 1.6 and 1.7).
		constexpr std::uintptr_t kDynamicEnableCallOffset = 0x6E2;
		// On SE 1.5.97 and VR 1.4.15 the same call sits in ShadowSceneNode::PurgeStaleLights, which the address library does not cover on VR.
		constexpr std::uintptr_t kSePurgeEnableCallRva = 0x12BE843;
		constexpr std::uintptr_t kVrPurgeEnableCallRva = 0x12FC2C3;
		// Longest run of frames an unchanged light skips its walk; the fork measured 600 within 0.4 ms of 60.
		constexpr std::uint32_t kRefreshFrames = 60;

		std::mutex trackerLock;
		LightAttachGate::Tracker tracker;
		std::atomic<bool> tracking{ false };
		std::atomic<bool> installed{ false };
		std::uintptr_t plainLightVtable = 0;

		// Target of the rel32 CALL at a_callSite, or 0 when a_callSite holds no such CALL
		std::uintptr_t GetCallTarget(std::uintptr_t a_callSite) noexcept
		{
			const auto* code = reinterpret_cast<const std::uint8_t*>(a_callSite);
			if (code[0] != 0xE8)
				return 0;
			std::int32_t displacement{};
			std::memcpy(std::addressof(displacement), code + 1, sizeof(displacement));
			return a_callSite + 5 + displacement;
		}

		// True if the rel32 CALL at a_callSite targets code outside the game's executable segment, i.e. another plugin's hook
		bool IsCallHookedByPlugin(std::uintptr_t a_callSite) noexcept
		{
			const auto target = GetCallTarget(a_callSite);
			const auto text = REL::Module::get().segment(REL::Segment::textx);
			return target && (target < text.address() || target >= text.address() + text.size());
		}

		/** @brief Captures what the attach walk reads from the light and its scene node. */
		LightAttachGate::Signature MakeSignature(RE::ShadowSceneNode& a_node, RE::BSLight& a_light)
		{
			LightAttachGate::Signature signature{};
			std::size_t next = 0;
			const auto append = [&](const auto& a_value) {
				static_assert(sizeof(a_value) % sizeof(std::uint32_t) == 0);
				std::memcpy(&signature[next], &a_value, sizeof(a_value));
				next += sizeof(a_value) / sizeof(std::uint32_t);
			};

			RE::NiLight* niLight = a_light.light.get();
			append(niLight);
			if (niLight) {
				const auto& runtime = niLight->GetLightRuntimeData();
				append(niLight->world.translate);
				append(runtime.radius);
				append(runtime.fade);
				append(niLight->GetFlags());
			}
			append(a_light.worldTranslate);
			append(a_light.portalGraph);
			append(a_node.GetRuntimeData().portalGraph);
			return signature;
		}

		struct DynamicLightEnable
		{
			static void thunk(RE::ShadowSceneNode* a_node, RE::BSLight* a_light)
			{
				auto& feature = globals::features::lightLimitFix;
				// Cell loads reuse light addresses, so tracking restarts after every loading screen.
				if (!feature.loaded || !DovakarnPerf::settings.lightAttachGate || globals::state->isLoadingMenuOpen) {
					if (tracking.exchange(false)) {
						std::lock_guard lock(trackerLock);
						tracker.Clear();
					}
					func(a_node, a_light);
					return;
				}

				// Menu 3D (inventory, books, lockpicking) runs through shadowSceneNode[1], where LLF reads per-geometry light lists.
				if (a_node != globals::game::smState->shadowSceneNode[0]) {
					func(a_node, a_light);
					return;
				}

				// Gates plain BSLights only. A vtable read, not virtual IsShadowLight(): a chained crash-fix guard may yet skip a freed light.
				if (!a_light || *reinterpret_cast<const std::uintptr_t*>(a_light) != plainLightVtable) {
					if (a_light) {
						std::lock_guard lock(trackerLock);
						tracker.Forget(a_light);
					}
					func(a_node, a_light);
					return;
				}

				tracking = true;
				bool walk;
				{
					const auto frame = globals::state->frameCountAtomic.load(std::memory_order_relaxed);
					const auto before = MakeSignature(*a_node, *a_light);
					std::lock_guard lock(trackerLock);
					walk = tracker.ShouldWalk(a_light, before, frame, kRefreshFrames);
				}
				if (!walk) {
					return;
				}

				func(a_node, a_light);
				const auto after = MakeSignature(*a_node, *a_light);
				std::lock_guard lock(trackerLock);
				tracker.RecordWalk(a_light, after);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	bool IsSupported()
	{
		return installed.load(std::memory_order_relaxed);
	}

	void Install()
	{
		const auto callSite = REL::Module::IsAE() ?
		                          REL::RelocationID(99701, 106335).address() + kDynamicEnableCallOffset :
		                          REL::Offset(REL::Module::IsVR() ? kVrPurgeEnableCallRva : kSePurgeEnableCallRva).address();
		// Another plugin's hook here (e.g. Shadow Scene Node Crash Fix) is kept as the next link, so its guard still runs on walks.
		const bool hooked = IsCallHookedByPlugin(callSite);
		if (!hooked && GetCallTarget(callSite) != REL::RelocationID(99708, 106342).address()) {
			logger::warn("[LLF] Light attach gate not applied: unexpected code at the per-frame light enable (unverified runtime)");
			return;
		}
		plainLightVtable = RE::VTABLE_BSLight[0].address();
		stl::write_thunk_call<DynamicLightEnable>(callSite);
		installed = true;
		logger::info("[LLF] Installed light attach gate{}", hooked ? ", chained onto another plugin's hook" : "");
	}
}
