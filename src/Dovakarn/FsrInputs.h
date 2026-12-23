#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): what AMD's FSR has to be told about our picture, without any of the game's code, so
// tools/dovakarn-tests/fsr.cpp runs it as it is.

#include <d3d11.h>

#include <cmath>
#include <cstdint>

namespace DovakarnFsr
{
	// The nearest and farthest thing a camera draws and how tall its view is, out of the main camera's own lens (MainCamera.h, row vectors).
	// The engine's two globals for it hold whatever camera asked last: the first person's begins at 5 units, the world's at 15
	struct Lens
	{
		bool known = false;
		float nearest = 0, farthest = 0;
		float tall = 0;  // radians
	};

	inline Lens LensOf(const float (&a_lens)[4][4])
	{
		Lens lens;
		const double up = a_lens[1][1], z = a_lens[2][2], w = a_lens[3][2];
		if (!(up > 0) || !(z > 1) || !(w < 0) || a_lens[2][3] != 1.0f)
			return lens;
		lens.nearest = float(-w / z);
		lens.farthest = float(w / (1 - z));
		lens.tall = float(2 * std::atan(1 / up));
		lens.known = std::isfinite(lens.farthest) && lens.nearest > 0 && lens.farthest > lens.nearest;
		return lens;
	}

	// Which drawings of what the game blends over the world count for a picture. The game does it once for the world and once more for
	// what the first person holds (a torch's flame, a spell in the hand), and again for things in a menu, after the picture was made
	class Watch
	{
	public:
		static constexpr uint32_t kMost = 4;  // more than that in one picture is nobody's world

		// Right before one; a_main: into the world's picture. True: keep the picture as it is now
		bool Before(uint32_t a_frame, bool a_wanted, bool a_main)
		{
			if (frame != a_frame || !begun)
				frame = a_frame, begun = true, made = 0, told = false;
			return a_wanted && a_main && !told && made < kMost;
		}

		// Right after one that Before said yes to: where its answer goes, 0 or 1 in turn; the one before it (if there is one) is in the other
		uint32_t Put() { return made++ & 1; }
		bool First() const { return made == 0; }

		// When the upscaler asks, once a picture: which of the two has the whole answer, or -1 when nobody looked
		int Take(uint32_t a_frame)
		{
			if (frame != a_frame || !begun || told || !made)
				return -1;
			told = true;
			return int((made - 1) & 1);
		}

	private:
		uint32_t frame = 0, made = 0;
		bool begun = false, told = false;
	};

	// One of FliesCS.hlsl's two steps. Upscale() still has both masks bound to be written when it asks for the second, and Direct3D gives a
	// shader nothing to read of a picture that is: so they are let go first
	template <size_t N>
	void Draw(ID3D11DeviceContext* a_context, ID3D11Buffer* a_numbers, ID3D11ComputeShader* a_shader, uint32_t a_width, uint32_t a_height,
		ID3D11ShaderResourceView* const (&a_in)[N], ID3D11UnorderedAccessView* a_out)
	{
		ID3D11UnorderedAccessView* const kNothing[4]{};
		a_context->CSSetUnorderedAccessViews(0, 4, kNothing, nullptr);
		a_context->CSSetConstantBuffers(0, 1, &a_numbers);
		a_context->CSSetShaderResources(0, UINT(N), a_in);
		a_context->CSSetUnorderedAccessViews(0, 1, &a_out, nullptr);
		a_context->CSSetShader(a_shader, nullptr, 0);
		a_context->Dispatch((a_width + 7) / 8, (a_height + 7) / 8, 1);

		ID3D11ShaderResourceView* const kNoViews[N]{};
		ID3D11Buffer* const kNoNumbers = nullptr;
		a_context->CSSetConstantBuffers(0, 1, &kNoNumbers);
		a_context->CSSetShaderResources(0, UINT(N), kNoViews);
		a_context->CSSetUnorderedAccessViews(0, 4, kNothing, nullptr);
		a_context->CSSetShader(nullptr, nullptr, 0);
	}
}
