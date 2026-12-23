// Dovakarn (GPL-3.0, 2026-12-23): the far world drawn once instead of twice.
//
// What it is: Skyrim draws the whole scene's depth first and then the lit scene, so that nothing hidden is lit. The far world goes through
// both, millions of triangles twice, and it is the triangles that cost there, not the dots (the card's own time by part: [Perf]
// ShadowStats=1, "[Dovakarn card]"). Nothing of what lies between the two passes needs the far world's depth: far shapes read no shadow
// mask, contact shadows end long before it. So with [Perf] FarOnce the far world is drawn in the lit scene only: 1 = far land, 2 = far rocks
// and buildings too, 3 = the far blocks' trees and flat grass too.
//
// How it goes in (1.6.1170, read with Ghidra; every step is Skyrim's own way of drawing far land when its bLodZPrepass:Display is 0):
//   - BSLightingShaderProperty 0x2B (AE 106517) hands out a shape's depth passes: for the main scene (render mode 0xC) a chosen shape gets none.
//   - BSLightingShaderProperty 0x2A (AE 106516) hands out its lit passes. The mark on them says how the lit scene (AE 106583) draws them: 7 and
//     15 with depth test "equal"; 6, far land, last of all with "test and write". Chosen shapes get 6 as well.
//   - The engine gives every shape of a far block an alpha test (AE 0x1404fdcf0). With a depth pass it is that one that cuts the holes, and the
//     lit pass goes without. Chosen shapes get the lit shader that cuts them, with the same threshold: the engine sets that by the alpha
//     property, whatever the shader (AE 107630). Those shaders are Skyrim's own, already in everybody's shader cache.
//   - What is drawn that way stands in one plain list (group 0 of the accumulator, drawn at AE 106583 + 0x1B7) in the order of the scene's tree.
//     The engine's switch for cutting holes is down while it is drawn (nothing in it needed it), so it is raised first (CutHoles).
//     [Perf] FarOnceNearFirst=1 puts the near ones first, so the card throws away what lies behind them before it is lit.
//   - Right after those, before the sky (AE 106583 + 0x237), what was added to the scene's depth goes into the copies made after the depth
//     pass, which everything later reads (the composite takes depth 1.0 for sky): Skyrim's own copy, or Terrain Blending's two pictures and its
//     copy of the scene. Just setting bLodZPrepass=0 leaves that out, and the far land loses its sky light.
// The rules are in FarOnce.h; tools/dovakarn-tests/far-once.py tries them.

#include "Dovakarn/FarOnce.h"

#include "DovakarnShadows.h"
#include "Features/TerrainBlending.h"
#include "Globals.h"
#include "Profiler.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/Game.h"

#include <algorithm>
#include <atomic>
#include <d3dcompiler.h>
#include <vector>

namespace DovakarnFarOnce
{
	namespace
	{
		constexpr uint32_t kMainDepth = 0xC;  // the render mode of the scene's own depth pass
		constexpr std::ptrdiff_t kFarCall = 0x1B7;
		constexpr std::ptrdiff_t kSkyCall = 0x237;
		constexpr std::ptrdiff_t kHadDepthPass = 0x5C;  // BSShaderAccumulator: the engine's own note, read by the lit scene

		Mode wanted = Mode::Off;
		Mode mode = Mode::Off;  // for the whole frame going on: both hooks have to go by the same
		bool plant = false;
		bool nearFirst = false;
		std::vector<Place> places;  // (the thread that renders)
		bool wantedLook = false;
		bool look = false;  // FarTreesLook, for the whole frame too
		bool installed = false;
		uint32_t seenRereads = UINT32_MAX;
		winrt::com_ptr<ID3D11ComputeShader> fill;

		bool ever = false;     // passes with our mark may be about, so the lit side has to look
		bool everLook = false; // the same for passes with the look's shader
		uint32_t added = 0;    // AddedDepth() since the last fill

		// Shapes are asked for by whichever thread gathers them
		std::atomic<uint32_t> leftOut[3]{};  // land, rocks and buildings, the rest of the far blocks
		uint64_t loggedShapes[3]{};
		uint32_t loggedFrames = 0;

		// The player's own file; without the key there the server's, unless "Faster rendering" is off for this player
		void Read()
		{
			using DovakarnShadows::Reader;
			char value[32]{};
			int asked = 0;
			if (Reader::Named(DovakarnShadows::kIniPath, "FarOnce", value) ||
				(Reader::Whole(DovakarnShadows::kIniPath, "PrefetchNextPass", 1) != 0 && Reader::Named(DovakarnShadows::kServerIniPath, "FarOnce", value)))
				asked = std::atoi(value);
			const Mode now = asked > 0 && asked < static_cast<int>(Mode::Count) ? static_cast<Mode>(asked) : Mode::Off;
			const bool nowPlant = Reader::Whole(DovakarnShadows::kIniPath, "FarOncePlant", 0) != 0;
			const bool nowNear = Reader::Whole(DovakarnShadows::kIniPath, "FarOnceNearFirst", Reader::Whole(DovakarnShadows::kServerIniPath, "FarOnceNearFirst", 1)) != 0;
			if (nowNear != nearFirst || seenRereads == UINT32_MAX)
				logger::info("[Dovakarn far once] FarOnceNearFirst={}: what is drawn once is drawn {}", nowNear ? 1 : 0, nowNear ? "near ones first" : "in the scene's own order");
			nearFirst = nowNear;
			// No matter of speed, so it does not go by "Faster rendering": the player's own file, the server's, else on
			const bool nowLook = Reader::Whole(DovakarnShadows::kIniPath, "FarTreesLook", Reader::Whole(DovakarnShadows::kServerIniPath, "FarTreesLook", 1)) != 0;
			if (nowLook != wantedLook || seenRereads == UINT32_MAX)
				logger::info("[Dovakarn far once] FarTreesLook={}: whole far trees and flat grass {}", nowLook ? 1 : 0, nowLook ? "have the look's light through leaves and shade" : "are lit as Skyrim does");
			wantedLook = nowLook;
			if (now != wanted || nowPlant != plant || seenRereads == UINT32_MAX)
				logger::info("[Dovakarn far once] FarOnce={} ({}){}", static_cast<int>(now), now == Mode::Off ? "off: the far world is drawn twice, as Skyrim does" : now == Mode::Land ? "far land once" : now == Mode::Objects ? "far land, rocks and buildings once" : "the whole far world once",
					nowPlant ? " FarOncePlant=1: a fault planted for a test" : "");
			wanted = now;
			plant = nowPlant;
			seenRereads = DovakarnShadows::rereads;
		}

		bool Ready()
		{
			if (fill)
				return true;
			static bool tried = false;
			if (tried)
				return false;
			tried = true;
			winrt::com_ptr<ID3DBlob> code, said;
			if (FAILED(D3DCompile(kFillDepth, sizeof(kFillDepth) - 1, "FarOnce", nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), said.put())) ||
				FAILED(globals::d3d::device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, fill.put()))) {
				logger::error("[Dovakarn far once] stays off, its shader does not compile: {}", said ? static_cast<const char*>(said->GetBufferPointer()) : "no message");
				return false;
			}
			return true;
		}

		Shape ShapeOf(const RE::BSShaderProperty* a_property, const RE::BSGeometry* a_geometry)
		{
			Shape s;
			s.flags = a_property->flags.underlying();
			if (const auto* alpha = static_cast<const RE::NiAlphaProperty*>(a_geometry->GetGeometryRuntimeData().alphaProperty.get()))
				s.alphaFlags = alpha->alphaFlags;
			s.overlay = a_property->effectData.get() != nullptr;
			s.block = s.alphaFlags == kBlockAlpha && OfFarBlock(a_geometry);
			s.alpha = (a_property->fadeNode ? a_property->fadeNode->GetRuntimeData().currentFade : 1.0f) *
			          (a_property->material ? static_cast<const RE::BSLightingShaderMaterialBase*>(a_property->material)->materialAlpha : 1.0f);
			return s;
		}

		// Quick no for nearly everything that is near
		bool HasBlockAlpha(const RE::BSGeometry* a_geometry)
		{
			const auto* alpha = static_cast<const RE::NiAlphaProperty*>(a_geometry->GetGeometryRuntimeData().alphaProperty.get());
			return alpha && alpha->alphaFlags == kBlockAlpha;
		}

		struct BSLightingShaderProperty_GetDepthPasses
		{
			static RE::BSShaderProperty::RenderPassArray* thunk(RE::BSLightingShaderProperty* a_property, RE::BSGeometry* a_geometry, uint32_t a_mode, RE::BSShaderAccumulator* a_accumulator)
			{
				if (mode != Mode::Off && a_mode == kMainDepth && a_geometry) {
					if (const Shape shape = ShapeOf(a_property, a_geometry); LeaveOut(mode, shape)) {
						leftOut[shape.flags & kLand ? 0 : shape.flags & kObjects ? 1 : 2].fetch_add(1, std::memory_order_relaxed);
						return nullptr;  // "nothing to draw", what the engine itself answers for far land with bLodZPrepass=0
					}
				}
				return func(a_property, a_geometry, a_mode, a_accumulator);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct BSLightingShaderProperty_GetRenderPasses
		{
			static RE::BSShaderProperty::RenderPassArray* thunk(RE::BSLightingShaderProperty* a_property, RE::BSGeometry* a_geometry, uint32_t a_mode, RE::BSShaderAccumulator* a_accumulator)
			{
				if (!a_geometry || (!ever && !(everLook && HasBlockAlpha(a_geometry))))
					return func(a_property, a_geometry, a_mode, a_accumulator);
				const Shape shape = ShapeOf(a_property, a_geometry);
				// Switched off, or a mode down: the engine makes the passes anew when this is not what it last made them for
				for (const auto* pass = a_property->renderPassList.head; pass; pass = pass->next)
					if (Stale(mode, shape, pass->accumulationHint) || LookStale(look, mode, shape, pass->passEnum)) {
						a_property->lastRenderPassState = INT32_MAX;
						break;
					}
				auto* const passes = func(a_property, a_geometry, a_mode, a_accumulator);
				if (passes && Chosen(mode, shape))
					for (auto* pass = passes->head; pass; pass = pass->next)
						if (pass->shader && pass->shader->shaderType.get() == RE::BSShader::Type::Lighting) {
							pass->accumulationHint = Mark(mode, shape, pass->accumulationHint);
							if (pass->accumulationHint == kMarkOwnDepth)
								pass->passEnum = Number(mode, shape, pass->passEnum);
						}
				if (passes && look && ForLook(mode, shape))
					for (auto* pass = passes->head; pass; pass = pass->next)
						if (pass->shader && pass->shader->shaderType.get() == RE::BSShader::Type::Lighting)
							pass->passEnum = LookNumber(look, mode, shape, pass->passEnum);
				return passes;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// Terrain Blending's pictures of the scene's depth, and its copy of the scene, with what the lit scene has added
		void FillTerrainBlending(ID3D11Texture2D* a_depth)
		{
			auto& blending = globals::features::terrainBlending;
			auto* const context = globals::d3d::context;
			context->CopyResource(blending.terrainDepth.texture, a_depth);

			// The two pictures are being read by the scene's shaders: binding them to write takes them out of those places, so they go back in
			ID3D11ShaderResourceView* bound[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
			context->PSGetShaderResources(0, ARRAYSIZE(bound), bound);

			ID3D11ShaderResourceView* from = blending.terrainDepth.depthSRV;
			ID3D11UnorderedAccessView* to[2] = { blending.blendedDepthTexture->uav.get(), blending.blendedDepthTexture16->uav.get() };
			context->CSSetShaderResources(0, 1, &from);
			context->CSSetUnorderedAccessViews(0, ARRAYSIZE(to), to, nullptr);
			context->CSSetShader(fill.get(), nullptr, 0);
			const auto count = Util::GetScreenDispatchCount();
			globals::profiler->BeginPass("FarOnce::FillDepth");
			context->Dispatch(count.x, count.y, 1);
			globals::profiler->EndPass();

			from = nullptr;
			to[0] = to[1] = nullptr;
			context->CSSetShaderResources(0, 1, &from);
			context->CSSetUnorderedAccessViews(0, ARRAYSIZE(to), to, nullptr);
			context->CSSetShader(nullptr, nullptr, 0);
			context->PSSetShaderResources(0, ARRAYSIZE(bound), bound);
			for (auto* view : bound)
				if (view)
					view->Release();
		}

		// What is drawn once comes now
		struct LitScene_FarWorld
		{
			static void thunk(RE::BSBatchRenderer::GeometryGroup* a_group, uint32_t a_flags)
			{
				if (mode != Mode::Off) {
					uint32_t changed = 0;
					CutHoles(globals::game::shadowState->GetRuntimeData().alphaTestEnabled, changed);
					if (changed)
						globals::game::stateUpdateFlags->set(static_cast<RE::BSGraphics::ShaderFlags>(changed));
				}
				if (mode != Mode::Off && nearFirst) {
					const auto eye = Util::GetEyePosition();
					NearFirst(a_group->passList.head, a_group->passList.tail, places, [&](const RE::BSRenderPass& a_pass) {
						return a_pass.geometry ? a_pass.geometry->worldBound.center.GetDistance(eye) - a_pass.geometry->worldBound.radius : 0.0f;
					});
				}
				func(a_group, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// The far world is in the scene now, the sky comes next
		struct LitScene_Sky
		{
			static void thunk(RE::BSShaderAccumulator* a_accumulator, uint32_t a_first, uint32_t a_last, uint32_t a_flags, int a_group)
			{
				// (the picture water reflects comes through here too, without a depth pass before it)
				if (!*(reinterpret_cast<const bool*>(a_accumulator) + kHadDepthPass)) {
					func(a_accumulator, a_first, a_last, a_flags, a_group);
					return;
				}
				uint32_t shapes = std::exchange(added, 0);
				for (uint32_t i = 0; i < 3; ++i) {
					const uint32_t n = leftOut[i].exchange(0, std::memory_order_relaxed);
					loggedShapes[i] += n;
					shapes += n;
				}
				if (shapes && !plant) {
					auto& depths = globals::game::renderer->GetDepthStencilData().depthStencils;
					auto* const depth = depths[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN].texture;
					const auto& blending = globals::features::terrainBlending;
					if (!blending.loaded || !blending.settings.Enabled || !globals::shaderCache->IsEnabled())
						globals::d3d::context->CopyResource(depths[RE::RENDER_TARGETS_DEPTHSTENCIL::kPOST_ZPREPASS_COPY].texture, depth);
					else if (Ready())
						FillTerrainBlending(depth);
				}
				func(a_accumulator, a_first, a_last, a_flags, a_group);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Tick()
	{
		if (!installed)
			return;
		if (seenRereads != DovakarnShadows::rereads)
			Read();
		// (the map, the main menu and loading screens keep Skyrim's own way)
		const auto* state = globals::state;
		const bool world = !state->isMapMenuOpen && !state->IsMainOrLoadingMenuOpen();
		mode = wanted != Mode::Off && world && Ready() ? wanted : Mode::Off;
		ever |= mode != Mode::Off;
		look = wantedLook && world;
		everLook |= look;
		if (DovakarnShadows::settings.shadowStats && mode != Mode::Off && ++loggedFrames >= 600) {
			const double n = loggedFrames;
			logger::info("[Dovakarn far once] {} frames with FarOnce={}; left out of the depth pass a frame: {:.0f} shapes of far land, {:.0f} of far rocks and buildings, {:.0f} of far trees and flat grass", loggedFrames,
				static_cast<int>(mode), loggedShapes[0] / n, loggedShapes[1] / n, loggedShapes[2] / n);
			loggedFrames = 0;
			std::fill(std::begin(loggedShapes), std::end(loggedShapes), 0);
		}
	}

	void AddedDepth() { ++added; }

	bool OfFarBlock(const RE::BSGeometry* a_geometry)
	{
		// Skyrim SE has this kind of shape only in far blocks, one part of it for every cell (near clothes and creatures: BSTriShape with bones)
		return const_cast<RE::BSGeometry*>(a_geometry)->AsSubIndexTriShape() && !a_geometry->GetGeometryRuntimeData().skinInstance;
	}

	void Install()
	{
		const auto sky = REL::ID(106583).address() + kSkyCall, once = REL::ID(106583).address() + kFarCall;
		if (*reinterpret_cast<const uint8_t*>(sky) != 0xE8 || *reinterpret_cast<const uint8_t*>(once) != 0xE8) {
			logger::warn("[Dovakarn far once] stays off: the lit scene is not the one it was made for");
			return;
		}
		stl::write_vfunc<0x2B, BSLightingShaderProperty_GetDepthPasses>(RE::VTABLE_BSLightingShaderProperty[0]);
		stl::write_vfunc<0x2A, BSLightingShaderProperty_GetRenderPasses>(RE::VTABLE_BSLightingShaderProperty[0]);
		stl::write_thunk_call<LitScene_FarWorld>(once);
		stl::write_thunk_call<LitScene_Sky>(sky);
		installed = true;
		Read();
	}
}
