#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): how a leaf's holes are looked up when a tree or plant is drawn into a shadow map ([Perf] LeafShadows).
//
// A tree's near shadow is hardly any triangles and nothing but dots: in the woods 390 million of them go through the leaf's picture for a
// map of 67 million, fourteen for every dot that ends up dark, as the graphics card cannot leave out what lies behind other leaves
// while it has holes. Skyrim looks each one up with the filter it has for surfaces that are seen: up to eight samples along the
// slant, between two sizes of the picture, one size finer than fits because the shader adds what the upscaler wants (MipBias). A shadow map asks
// only: hole or no hole. One sample from the picture two sizes finer gives the same shadow (measured without the game,
// tools/leafshade: as near to what really hangs there as Skyrim's way, or nearer, at noon, with a low sun, near and far) for 0.6 of the time.
//
// Which sampler is bound is the engine's to say (slot 0, bound again only when it changes): this binds another over it for those
// draws, and has the engine bind its own again for the next one that is none of them.

#include <cstdint>

namespace DovakarnShadows::Leaves
{
	constexpr float kLevel = -2.0f;  // sizes finer than fits, whatever the shader adds

	// The shader's own switches (BSUtilityShader; ShaderCache.h, UtilityShaderFlags)
	constexpr uint32_t kTexture = 1u << 1, kAlphaTest = 1u << 7, kShadowMap = 1u << 14, kPointLight = 1u << 16, kTree = 1u << 26;

	// A leaf in a shadow map of the sun's or of a spot light
	constexpr bool IsLeafInShadowMap(uint32_t a_vertex, uint32_t a_pixel)
	{
		return (a_pixel & (kShadowMap | kAlphaTest | kPointLight)) == (kShadowMap | kAlphaTest) && (a_vertex & kTree) != 0;
	}

	// Whose sampler is in the slot. Before the engine applies its states: Before; after it: Bind, when that is true.
	class Slot
	{
	public:
		// a_ours: this draw wants ours. a_dirty: the engine's bit for "bind slot 0 again".
		void Before(bool a_ours, uint32_t& a_dirty, uint32_t a_which)
		{
			if (a_ours) {
				bind = !in || a_dirty & 1 || a_which != which;
				which = a_which;
				in = true;
			} else if (in) {
				a_dirty |= 1;  // the engine's own again
				in = bind = false;
			}
		}
		// The engine applies its states for a compute pass, which binds the slot too when its bit is set
		void Compute(uint32_t a_dirty)
		{
			if (a_dirty & 1)
				in = false;
		}
		bool Bind()
		{
			const bool now = bind;
			bind = false;
			return now;
		}
		bool In() const { return in; }

	private:
		bool in = false, bind = false;
		uint32_t which = 0;
	};

	// ---- in the game (LeafShadows.cpp) ----
	inline bool on = false;          // [Perf] LeafShadows
	inline bool busy = false;        // on, or ours is still in the slot
	inline float shaderAdds = 0.0f;  // SharedData::MipBias, as last written

	void Before(bool a_compute);
	void After();
	void LogStats();
}
