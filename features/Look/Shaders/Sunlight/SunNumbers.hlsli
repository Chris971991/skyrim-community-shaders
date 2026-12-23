#ifndef __SUN_NUMBERS_HLSLI__
#define __SUN_NUMBERS_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the light round the sun (src/Dovakarn/
// Sunlight.h). Our own maths; src/Dovakarn/SunlightMath.h works out every number here (the two layouts must match).

cbuffer SunNumbers : register(b0)
{
	float4 SunAt : packoffset(c0);        // where the light is in the picture (0 to 1; may lie outside); how much of all is left there; how much a new look at it counts
	float4 SunView : packoffset(c1);      // the picture's edges as tangents; 1: the clouds' cube is there; 1: beams are wanted
	float4 SunTo : packoffset(c2);        // the way to the light as the camera sees it: right, up, ahead; 1: the moon
	float4 SunSize : packoffset(c3);      // of the small picture, and 1 over it
	float4 SunFull : packoffset(c4);      // of the whole picture, and 1 over it
	float4 SunRays : packoffset(c5);      // the light of the beams; how much the shade between them takes away
	float4 SunGlow : packoffset(c6);      // the light of the glare; how much of the reflections in the lens
	float4 SunRight : packoffset(c7);     // the camera's axes in the world; w: depth to distance, over
	float4 SunUp : packoffset(c8);        // w: depth to distance, under
	float4 SunAhead : packoffset(c9);
	float4 SunSteps[3] : packoffset(c10);  // of the blur, finest first
};

namespace Sun
{
	static const float kSky = 0.9999995;  // a dot as far as this shows the sky (the farthest land is 340,000 units away: 0.999998)

	float2 Edge(float2 uv) { return (uv * float2(2, -2) + float2(-1, 1)) * SunView.xy; }

	// The way a dot looks, as the camera sees it, one unit long
	float3 Ray(float2 uv) { return normalize(float3(Edge(uv), 1)); }

	// How far from the light, in radians (the chord: exact near by, where it counts)
	float Away(float3 ray) { return length(ray - SunTo.xyz); }

	float3 InWorld(float3 ray) { return ray.x * SunRight.xyz + ray.y * SunUp.xyz + ray.z * SunAhead.xyz; }

	// How much the sky round the light counts for the beams: the light is widest at the sun itself
	float Weight(float away)
	{
		float a = away / 0.10;
		return 1 / (1 + a * a);
	}
}

#endif  // __SUN_NUMBERS_HLSLI__
