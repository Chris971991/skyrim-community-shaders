#ifndef GROUND_HLSLI
#define GROUND_HLSLI

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): the ground's own relief (src/Dovakarn/GroundDepth.h).
// Added by the Dovakarn team, 2026-12-23. Only in LightingGround.hlsl, for the land near the player.
//
// Every picture of the ground has a height picture of its own (<name>_p.dds, bound at t92 to t97 where there is one). What the eye
// sees at a dot is found by walking the line of sight through that relief. What differs from the parallax Community Shaders has:
// - heights count from the picture's own average (its smallest mip), so the ground as a whole stays where it is, whatever grey the
//   maker of a picture chose, and a picture without heights is flat at that same level;
// - the shift is the true one down to flat angles, so a stone stays where it is while one walks past it;
// - as many steps as the length of the shift in texels asks for, the last one split twice, instead of a second walk;
// - it goes back to flat with distance, all of it: heights, shadows and the border between two pictures.

namespace Ground
{
	static const float kRelief = 0.1;  // tiles (341 units) from black to white
	static const float kReach = 0.25;  // the most a height can come to, from the average: a higher one leans towards it
	static const float kFlat = 0.16;   // the sine of the angle below which the shift grows no more
	static const float kBlend = 10.0;  // at a border the higher picture wins: twice the weight for every tenth

	struct Relief
	{
		float weight[6];  // of the layers with heights; 0: not looked at
		float mean[6];
		float tap;        // the weight of the first of Terrain Variation's two places
		float lod;
		float scale;      // 0 to 1 and more: how deep here
		StochasticOffsets offsets;
	};

	// The switches come with the draw's own flags (GroundDepth.cpp): bits 16 to 23 depth in hundredths, 24 to 28 how far in 256 units,
	// 29 to 31 the most steps, in fours
	inline float Depth() { return ((Permutation::ExtraFeatureDescriptor >> 16) & 255) * 0.01; }
	inline float Far() { return ((Permutation::ExtraFeatureDescriptor >> 24) & 31) * 256.0; }
	inline uint MostSteps() { return (((uint)Permutation::ExtraFeatureDescriptor >> 29) + 1) * 4; }

	inline float ScaleAt(float distance)
	{
		const float far = Far();
		return Depth() * (1.0 - smoothstep(far * 0.5, far, distance));
	}

#define GROUND_LAYERS(M)                 \
	M(0, TexLandTHDisp0Sampler, w1.x)    \
	M(1, TexLandTHDisp1Sampler, w1.y)    \
	M(2, TexLandTHDisp2Sampler, w1.z)    \
	M(3, TexLandTHDisp3Sampler, w1.w)    \
	M(4, TexLandTHDisp4Sampler, w2.x)    \
	M(5, TexLandTHDisp5Sampler, w2.y)

	Relief Begin(float2 uv, float2 uvDx, float2 uvDy, float distance, float4 w1, float2 w2, StochasticOffsets offsets)
	{
		Relief r;
		r.offsets = offsets;
#	if defined(TERRAIN_VARIATION)
		r.tap = saturate((offsets.tap1Weight - 0.5) * 1.25 + 0.5);  // the second place is not looked at where it hardly shows
#	else
		r.tap = 1.0;
#	endif
		r.scale = ScaleAt(distance);

		float2 size;
		TexLandTHDisp0Sampler.GetDimensions(size.x, size.y);
		size = max(size, 1024.0);
		const float a = dot(uvDx * size, uvDx * size);
		const float b = dot(uvDy * size, uvDy * size);
		// Between what is sharp across the view and what is calm along it
		const float sharp = 0.5 * log2(max(min(a, b), 1e-8));
		const float calm = 0.5 * log2(max(max(a, b), 1e-8));
		r.lod = max(sharp + min(0.35 * (calm - sharp), 1.5) + SharedData::MipBias, 0.0);

#define GROUND_BEGIN(N, TEX, WEIGHT)                                                                         \
	r.weight[N] = 0.0;                                                                                       \
	r.mean[N] = 0.0;                                                                                         \
	[branch] if ((Permutation::ExtraFeatureDescriptor & (1 << N)) != 0 && WEIGHT > 0.02)                     \
	{                                                                                                        \
		r.weight[N] = WEIGHT * smoothstep(0.02, 0.06, WEIGHT);                                               \
		r.mean[N] = TEX.SampleLevel(SampTerrainParallaxSampler, 0.5, 15.0).x;                                \
	}
		GROUND_LAYERS(GROUND_BEGIN)
#undef GROUND_BEGIN
		return r;
	}

	inline float Layer(Texture2D<float4> tex, float2 uv, float mean, Relief r)
	{
#	if defined(TERRAIN_VARIATION)
		float h = tex.SampleLevel(SampTerrainParallaxSampler, uv + r.offsets.offset1, r.lod).x;
		[branch] if (r.tap < 1.0)
			h = lerp(tex.SampleLevel(SampTerrainParallaxSampler, uv + r.offsets.offset2, r.lod).x, h, r.tap);
#	else
		float h = tex.SampleLevel(SampTerrainParallaxSampler, uv, r.lod).x;
#	endif
		h = (h - mean) * rcp(kReach);
		return h * rsqrt(1.0 + h * h);  // a boulder stays a boulder, only lower: cut off, it would be a table
	}

	/** @brief The ground's height at a place, -1 to 1 (0: the picture's average). */
	float HeightAt(float2 uv, Relief r)
	{
		float height = 0.0;
#define GROUND_ADD(N, TEX, WEIGHT) \
	[branch] if (r.weight[N] > 0.0) \
		height += r.weight[N] * Layer(TEX, uv, r.mean[N], r);
		GROUND_LAYERS(GROUND_ADD)
#undef GROUND_ADD
		return height;
	}

	/** @brief Where the line of sight meets the ground: the place in the picture, and the height there. a_eye: towards the eye, in the ground's own directions. */
	float2 Meet(float2 uv, float3 eye, float flatten, Relief r, out float height)
	{
		const float2 shift = eye.xy * rcp(sqrt(eye.z * eye.z + kFlat * kFlat) + flatten) * (kRelief * kReach * r.scale);
		const float texels = length(shift) * 2.0 * 1024.0 * exp2(-r.lod);
		const float steps = clamp(ceil(texels * 0.25), 3.0, (float)MostSteps());
		const float stride = 2.0 * rcp(steps);

		float above = 1.0, below = 1.0;  // the line's height before and after it goes under
		float gap = 1.0, under = 0.0;    // and how far over, and under, the ground it is there
		[loop] for (float i = 1.0; i <= steps; i += 1.0)
		{
			below = 1.0 - i * stride;
			const float h = HeightAt(uv + shift * below, r);
			if (h >= below) {
				under = h - below;
				[flatten] if (i < 1.5)
					gap = 1.0 - h;  // nothing was looked at yet: as if the ground were as high there as here
				break;
			}
			above = below;
			gap = below - h;
		}
		float at = lerp(above, below, gap * rcp(max(gap + under, 1e-5)));
		// Twice between the two
		[unroll] for (uint k = 0; k < 2; k++)
		{
			const float h = HeightAt(uv + shift * at, r);
			[flatten] if (h >= at)
			{
				below = at;
				under = h - at;
			}
			else
			{
				above = at;
				gap = at - h;
			}
			at = lerp(above, below, gap * rcp(max(gap + under, 1e-5)));
		}
		height = at;
		return uv + shift * at;
	}

	/** @brief At a border the higher picture lies on top. */
	void Blend(float2 uv, Relief r, inout float4 w1, inout float2 w2)
	{
		if (max(max(max(w1.x, w1.y), max(w1.z, w1.w)), max(w2.x, w2.y)) > 0.97)
			return;
		const float sharp = kBlend * kReach * saturate(r.scale);
#define GROUND_BLEND(N, TEX, WEIGHT) \
	[branch] if (r.weight[N] > 0.0) \
		WEIGHT *= exp2(sharp * Layer(TEX, uv, r.mean[N], r) * (r.weight[N] * rcp(max(WEIGHT, 1e-4))));
		GROUND_LAYERS(GROUND_BLEND)
#undef GROUND_BLEND
		const float whole = rcp(max(dot(w1, 1.0) + dot(w2, 1.0), 1e-5));
		w1 *= whole;
		w2 *= whole;
	}

	/** @brief How much of a light the relief lets through, 0 to 1. a_light: towards the light, in the ground's own directions. */
	float Through(float2 uv, float height, float3 light, uint taps, float noise, Relief r)
	{
		if (light.z <= 0.0)
			return 1.0;
		// Where the ray leaves the relief at its top; a light so low that this lies far away is taken as if a little higher
		const float2 along = light.xy * rcp(max(light.z, 0.12)) * (kRelief * kReach * r.scale);
		const float room = 1.0 - height;
		float dark = 0.0;
		[loop] for (uint i = 0; i < taps; i++)
		{
			const float t = (i + 0.35 + 0.65 * noise) * rcp((float)taps);
			const float rise = room * t * t;
			const float h = HeightAt(uv + along * rise, r);
			dark = max(dark, (h - height - rise) * rcp(rise * 0.5 + 0.08));
		}
		return 1.0 - saturate(dark) * saturate(r.scale);
	}
#undef GROUND_LAYERS
}

#endif  // GROUND_HLSLI
