#ifndef __LOOK_DEEP_ROOF_HLSLI__
#define __LOOK_DEEP_ROOF_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): daylight under a deep roof. Skylighting gives a place the
// sky it sees itself; the light that comes in from the side and off the sunlit ground in front is nobody's, so the back of an open stable was
// black at noon where a real one is dim. DeepRoofCS.hlsl finds such places (deep roofs with open sky close by), Look::BeginPicture binds
// what it found, and ISHDR lifts what is dark there, while the picture is still light. See DeepShade in src/Features/Look.h.

#include "Common/Color.hlsli"

Texture3D<float> DeepRoofs : register(t102);
SamplerState DeepRoofWraps : register(s13);  // smooth, and round and round: the grid stays where it is in the world

cbuffer DeepRoof : register(b10)  // all 0 when nobody binds it: off
{
	row_major float4x4 RoofBack : packoffset(c0);  // a dot of the picture (x, y, depth, 1) to units from the camera, times w
	float4 RoofEye : packoffset(c4);               // where the camera stands in the grid, in units; w: how much light, 0 off
	float4 RoofDark : packoffset(c5);              // x: 1 / the light that needs no more
};

namespace Look
{
	static const float3 kRoofGrid = float3(10000, 10000, 5000);

	// Its own colour, only brighter, and what was darker stays darker (as long as RoofEye.w is 3 at most). What a lamp lights has far less green
	// than red and stays to the bit: a gate with torches in it is as bright as it should be
	float3 UnderRoof(float3 light, float2 screen, float depth)
	{
		float dark = saturate(1 - Color::RGBToLuminance(light) * RoofDark.x), lamp = 1 - smoothstep(0.7, 0.86, light.y / max(light.x, 1e-5));
		float much = RoofEye.w * dark * dark * (1 - lamp);
		[branch] if (much <= 0 || depth <= 0 || depth >= 1) return light;

		float4 at = mul(float4(screen.x * 2 - 1, 1 - screen.y * 2, depth, 1), RoofBack);
		float3 away = at.xyz / at.w;
		away *= 1 - min(25 / max(length(away), 1), 0.5);  // in front of the wall, not in it
		float3 edge = abs(away) / kRoofGrid;
		float inside = 1 - smoothstep(0.35, 0.45, max(edge.x, max(edge.y, edge.z)));
		return light * (1 + much * inside * DeepRoofs.SampleLevel(DeepRoofWraps, (RoofEye.xyz + away) / kRoofGrid, 0));
	}
}

#endif
