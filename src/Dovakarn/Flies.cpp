#include "Dovakarn/Flies.h"

#include "Buffer.h"
#include "Dovakarn/FsrInputs.h"
#include "DovakarnUpscale.h"
#include "Features/Upscaling.h"
#include "Globals.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/Game.h"

namespace DovakarnFlies
{
	namespace
	{
		constexpr auto kFile = L"Data\\Shaders\\Look\\FliesCS.hlsl";

		struct Numbers
		{
			uint32_t width, height;  // what is drawn of the picture
			float share, rain;
		};

		winrt::com_ptr<ID3D11ComputeShader> look, tell;
		bool tried = false;
		std::unique_ptr<ConstantBuffer> numbers;
		std::unique_ptr<Texture2D> spare;  // for the first person's own effects, made when they come
		DovakarnFsr::Watch watch;

		Upscaling& Upscaler() { return globals::features::upscaling; }

		bool Wanted()
		{
			auto& upscaler = Upscaler();
			return DovakarnUpscale::settings.flies > 0 && upscaler.loaded && look && tell && upscaler.reactiveMaskTexture && upscaler.transparencyCompositionMaskTexture &&
			       upscaler.GetUpscaleMethod() == Upscaling::UpscaleMethod::kFSR;
		}

		// While the world is drawn that is always the small size, whatever the game's lock on it says
		void Size(uint32_t& a_width, uint32_t& a_height)
		{
			const auto size = Util::ConvertToDynamic(float2{ (float)globals::game::graphicsState->screenWidth, (float)globals::game::graphicsState->screenHeight }, true);
			a_width = uint32_t(size.x);
			a_height = uint32_t(size.y);
		}

		Texture2D* Answer(uint32_t a_which)
		{
			auto& upscaler = Upscaler();
			if (a_which == 0)
				return upscaler.transparencyCompositionMaskTexture;
			if (!spare) {
				spare = std::make_unique<Texture2D>(upscaler.transparencyCompositionMaskTexture->desc, "Dovakarn::Flies");
				spare->CreateSRV(CD3D11_SHADER_RESOURCE_VIEW_DESC(D3D11_SRV_DIMENSION_TEXTURE2D, spare->desc.Format, 0, 1));
				spare->CreateUAV(CD3D11_UNORDERED_ACCESS_VIEW_DESC(D3D11_UAV_DIMENSION_TEXTURE2D, spare->desc.Format));
			}
			return spare.get();
		}

		template <size_t N>
		void Run(ID3D11ComputeShader* a_shader, uint32_t a_width, uint32_t a_height, ID3D11ShaderResourceView* const (&a_in)[N], ID3D11UnorderedAccessView* a_out)
		{
			if (!numbers)
				numbers = std::make_unique<ConstantBuffer>(ConstantBufferDesc<Numbers>(), "Dovakarn::FliesNumbers");
			numbers->Update(Numbers{ a_width, a_height, DovakarnUpscale::settings.flies, DovakarnUpscale::settings.fliesRain });
			DovakarnFsr::Draw(globals::d3d::context, numbers->CB(), a_shader, a_width, a_height, a_in, a_out);
		}

		// Keeps the world's picture as it is before the effects
		bool Before()
		{
			const auto& main = globals::game::renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
			const bool intoMain = globals::game::shadowState->GetRuntimeData().renderTargets[0] == RE::RENDER_TARGETS::kMAIN;
			if (!watch.Before(globals::state->frameCount, Wanted(), intoMain && main.texture && main.SRV))
				return false;
			auto& upscaler = Upscaler();
			upscaler.CreateSharpenerTexture();
			D3D11_BOX box{ 0, 0, 0, 0, 0, 1 };
			Size(box.right, box.bottom);
			globals::d3d::context->CopySubresourceRegion(upscaler.sharpenerTexture->resource.get(), 0, 0, 0, 0, main.texture, 0, &box);
			return true;
		}

		// And looks what they added
		void After()
		{
			auto* context = globals::d3d::context;
			const auto& main = globals::game::renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
			globals::profiler->BeginPass("Upscaling::Flies");
			globals::state->BeginPerfEvent("What flies");

			// The picture is still bound for drawing, and cannot be read like that
			ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			ID3D11DepthStencilView* depth = nullptr;
			context->OMGetRenderTargets(ARRAYSIZE(targets), targets, &depth);
			context->OMSetRenderTargets(0, nullptr, nullptr);

			uint32_t width, height;
			Size(width, height);
			const bool first = watch.First();
			const uint32_t to = watch.Put();
			Run(look.get(), width, height, { Upscaler().sharpenerTexture->srv.get(), main.SRV, first ? nullptr : Answer(to ^ 1)->srv.get() }, Answer(to)->uav.get());

			context->OMSetRenderTargets(ARRAYSIZE(targets), targets, depth);
			for (auto* target : targets)
				if (target)
					target->Release();
			if (depth)
				depth->Release();

			globals::state->EndPerfEvent();
			globals::profiler->EndPass();
		}

		struct RenderEffects
		{
			static void thunk(void* a_accumulator, uint32_t a_flags)
			{
				const bool watched = Before();
				func(a_accumulator, a_flags);
				if (watched)
					After();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		stl::detour_thunk<RenderEffects>(REL::RelocationID(99940, 106585));
	}

	void Compile()
	{
		if (tried || DovakarnUpscale::settings.flies <= 0)
			return;
		tried = true;
		std::error_code ec;
		if (std::filesystem::exists(kFile, ec)) {
			look.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(kFile, {}, "cs_5_0")));
			tell.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(kFile, { { "TELL", "" } }, "cs_5_0")));
		}
		if (!look || !tell)
			logger::warn("[Dovakarn] Upscale: Flies is off: {} is not there or does not compile", std::filesystem::path(kFile).string());
	}

	void ClearShaderCache()
	{
		look = nullptr;
		tell = nullptr;
		tried = false;
		if (Upscaler().GetUpscaleMethod() == Upscaling::UpscaleMethod::kFSR)
			Compile();
	}

	bool Tell(uint32_t a_width, uint32_t a_height, ID3D11ShaderResourceView* a_gameMask)
	{
		const int which = watch.Take(globals::state->frameCount);
		if (!Wanted())
			return false;
		if (which < 0) {
			// Seconds on end without the world's effects: the hook does not see them, which the log has to say
			if (static uint32_t without = 0; ++without == 600)
				logger::warn("[Dovakarn] Upscale: 600 pictures by FSR without the world's effects seen, so it is not told what flies there");
			return false;
		}
		auto& upscaler = Upscaler();
		Run(tell.get(), a_width, a_height, { Answer(uint32_t(which))->srv.get(), a_gameMask }, upscaler.reactiveMaskTexture->uav.get());
		// What the effects left in the other mask is no mask at all, and it takes the pictures before from the leaves behind mist
		constexpr float kNone[4]{};
		globals::d3d::context->ClearUnorderedAccessViewFloat(upscaler.transparencyCompositionMaskTexture->uav.get(), kNone);
		if (static bool said = false; !said) {
			said = true;
			logger::info("[Dovakarn] Upscale: FSR is told what flies, {}x{}", a_width, a_height);
		}
		return true;
	}

	void Release()
	{
		spare.reset();
	}
}
