// Dovakarn: the light of lamps too far away for the game to burn, on what stands round them (src/Dovakarn/FarLamps.h).
// Part of the Dovakarn fork of Community Shaders (GPL-3.0). The lamps come from tools/farshade/lamps.py.
#ifndef __DOVAKARN_FAR_LAMPS_HLSLI__
#define __DOVAKARN_FAR_LAMPS_HLSLI__

namespace FarLamps
{
	cbuffer DovakarnFarLamps : register(b8)
	{
		float2 LampsOrigin;   // world units of the south west corner of the squares
		uint2 LampsSquares;   // how many there are each way; 0: no lamp burns
		float LampsPerUnit;   // squares a unit
		float LampsNight;     // how much of night it is: the far sky's light then goes by the near one's own sum
		float2 LampsUnused;
	};

	Buffer<uint> SquareLamps : register(t23);   // a square's lamps: where they start in the list, times 256, and how many
	Buffer<uint> LampList : register(t24);
	Buffer<float4> LampPlaces : register(t25);  // where a lamp is; w: how far it reaches at night
	Buffer<float4> LampLights : register(t26);  // colour times strength now; w: 1 / the square of its reach now, 0: it does not burn

	// The light on a place, summed as Lighting.hlsl sums the lamps near by: 1 less the square of the distance over the reach, times how far the
	// surface faces the lamp. The place is given from the camera (a_camera is where that is), so nothing shivers a map's width from the middle.
	float3 Light(float3 a_place, float3 a_camera, float3 a_normal)
	{
		float2 at = (a_place.xy + (a_camera.xy - LampsOrigin)) * LampsPerUnit;
		if (any(at < 0.0) || any(at >= float2(LampsSquares)))
			return 0.0;
		uint square = SquareLamps[uint(at.y) * LampsSquares.x + uint(at.x)];
		float3 sum = 0.0;
		[loop] for (uint i = square >> 8, end = i + (square & 255); i < end; ++i) {
			uint lamp = LampList[i];
			float4 light = LampLights[lamp];
			float3 way = (LampPlaces[lamp].xyz - a_camera) - a_place;
			float distanceSquared = dot(way, way);
			float left = 1.0 - distanceSquared * light.w;
			[branch] if (light.w > 0.0 && left > 0.0)
				sum += light.xyz * (left * saturate(dot(a_normal, way) * rsqrt(max(distanceSquared, 1e-4))));
		}
		return sum;
	}
}
#endif
