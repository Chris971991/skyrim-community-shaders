#include "Dovakarn/LeafShadows.h"

#include "Dovakarn/ShadowGroups.h"
#include "State.h"

namespace DovakarnShadows::Leaves
{
	namespace
	{
		Slot slot;
		uint64_t draws = 0, bound = 0;

		struct Made
		{
			float level = 0;
			winrt::com_ptr<ID3D11SamplerState> state[4];  // for each of the engine's four ways to go past a picture's edge
		};
		Made made[2];  // the newest first: the upscaler's part changes with its setting, and may be off in between
		bool failed = false;

		ID3D11SamplerState* Get(uint32_t a_edges)
		{
			const float level = kLevel - shaderAdds;
			if (made[0].level != level)
				std::swap(made[0], made[1]);
			if (made[0].level != level) {
				made[0] = Made{};
				made[0].level = level;
			}
			auto& state = made[0].state[a_edges];
			if (!state && !failed) {
				D3D11_SAMPLER_DESC desc{};
				desc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
				desc.AddressU = a_edges & 2 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
				desc.AddressV = a_edges & 1 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
				desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
				desc.MipLODBias = level;
				desc.MaxAnisotropy = 1;
				desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
				desc.MaxLOD = D3D11_FLOAT32_MAX;
				if (FAILED(globals::d3d::device->CreateSamplerState(&desc, state.put()))) {
					failed = true;
					logger::warn("[Dovakarn shadows] LeafShadows: no sampler, so leaves are looked up Skyrim's way");
				}
			}
			return state.get();
		}
		ID3D11SamplerState* ours = nullptr;
	}

	void Before(bool a_compute)
	{
		auto& states = globals::game::shadowState->GetRuntimeData();
		if (a_compute) {
			slot.Compute(states.PSSamplerModifiedBits);
			return;
		}
		const auto* state = globals::state;
		ours = nullptr;
		if (on && !failed && state->currentShader && state->currentShader->shaderType == RE::BSShader::Type::Utility &&
			IsLeafInShadowMap(state->currentVertexDescriptor, state->currentPixelDescriptor) &&
			states.PSTextureFilterMode[0] == RE::BSGraphics::TextureFilterMode::kAnisotropic) {
			if (const auto edges = states.PSTextureAddressMode[0].underlying(); edges < 4)
				ours = Get(edges);
		}
		slot.Before(ours != nullptr, states.PSSamplerModifiedBits, static_cast<uint32_t>(reinterpret_cast<std::uintptr_t>(ours) >> 3));
		busy = on || slot.In();
		if (ours && Groups::active)
			draws++;
	}

	void After()
	{
		if (slot.Bind() && ours) {
			globals::d3d::context->PSSetSamplers(0, 1, &ours);
			if (Groups::active)
				bound++;
		}
	}

	void LogStats()
	{
		if (draws)
			logger::info("[Dovakarn shadows] LeafShadows: {} draws of leaves into shadow maps with one sample (bound {} times), {} finer than fits, of which the shader adds {:.2f}", draws, bound, -kLevel, -shaderAdds);
		draws = bound = 0;
	}
}
