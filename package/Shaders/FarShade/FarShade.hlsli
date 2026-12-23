// Dovakarn: how much of the sky a place far off sees, from the baked map of the whole outside world (src/Dovakarn/FarShade.h).
// Part of the Dovakarn fork of Community Shaders (GPL-3.0). The maps come from tools/farshade/bake.py.
#ifndef __DOVAKARN_FAR_SHADE_HLSLI__
#define __DOVAKARN_FAR_SHADE_HLSLI__

#include "Common/Math.hlsli"
#include "Common/Spherical Harmonics/SphericalHarmonics.hlsli"

namespace FarShade
{
	cbuffer DovakarnFarSky : register(b7)
	{
		float2 MapOrigin;   // world units of the map's south west corner
		float2 MapInvSize;  // 1 / world units it covers
		float2 HeightRange;
		float TreeRange;    // units a tree height of 1 stands for
		float SkyStrength;  // [Look] FarSky
		float WoodStrength; // [Look] FarWoods
		float HeightMip;
		float OpenLift;     // [Look] FarOpen
		float Darkest;      // what a place far off keeps that sees no sky: Skylighting's own number as it was set. Near by it is more at noon (Look.h, Shade)
	};

	Texture2D<unorm float> FarHeight : register(t20);
	Texture2D<unorm float2> FarTrees : register(t21);
	Texture2D<unorm float4> FarSky : register(t22);
	SamplerState FarSampler : register(s1);

	static const float FlatSky0 = 1.7724538509;  // what an open plain sees, first and up number (bake.py stores against these)
	static const float FlatSky1 = 1.5349900619;
	static const float LeavesInTheWay = 1.5;
	static const float OpenGround = 0.9;  // hills round the horizon take a tenth of the sky from every plain; that is still open ground

	sh2 UnpackSky(float4 stored)
	{
		return float4(stored.x * FlatSky0, (stored.yzw * 2.0 - 1.0) * FlatSky1);
	}

	// 0 to 1. At a strength of 1 the same measure as Skylighting's own near the player: a plain sees 1, an open wall a half.
	// More strength darkens only what something stands in front of, never the open plain or the open wall.
	// Skyrim's light from the sky already knows which way a wall faces, so that half is a second time the same. Near the player Skylighting
	// has it that way and grass and walls are tuned to it; with distance (a_away, units from the camera) OpenLift takes it back out,
	// or a castle in its own shade is black against a pale mountain.
	float Visibility(float3 positionWorld, float3 normal, float a_away)
	{
		float2 uv = (positionWorld.xy - MapOrigin) * MapInvSize;
		if (any(uv <= 0.0) || any(uv >= 1.0))
			return 1.0;
		float3 n = float3(normal.xy, max(0.0, normal.z));
		n = dot(n, n) > 1e-6 ? normalize(n) : float3(0, 0, 1);
		float open = 0.5 + 0.5 * n.z;
		float visibility = saturate(SphericalHarmonics::FuncProductIntegral(UnpackSky(FarSky.SampleLevel(FarSampler, uv, 0)), SphericalHarmonics::EvaluateCosineLobe(n)) / Math::PI / open / OpenGround);

		open = lerp(open, 1.0, OpenLift * smoothstep(6000.0, 22000.0, a_away));
		visibility = pow(max(visibility, 1e-3), SkyStrength) * lerp(1.0, open, saturate(SkyStrength));

		// Under trees: dark at the foot, open at the tops
		float2 trees = FarTrees.SampleLevel(FarSampler, uv, 0);
		if (trees.y > 0.0) {
			float ground = lerp(HeightRange.x, HeightRange.y, FarHeight.SampleLevel(FarSampler, uv, HeightMip));
			float up = saturate((positionWorld.z - ground) / max(trees.x * TreeRange, 64.0));
			visibility *= exp(-LeavesInTheWay * WoodStrength * saturate(SkyStrength) * trees.y * (1.0 - up));
		}
		return visibility;
	}
}
#endif
