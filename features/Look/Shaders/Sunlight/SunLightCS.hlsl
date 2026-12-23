// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the beams, the glare round the sun and the faint
// reflections in the lens, in one small smooth picture. rgb: light to add; a: the share of the picture's own light that the shade takes.
// ISHDR.hlsl puts it on with one look (Sunlight/Sunlight.hlsli).
#include "Sunlight/SunNumbers.hlsli"

Texture2D<float> Depth : register(t0);
Texture2D<float2> Beams : register(t1);
Texture2D<float2> Round : register(t2);
StructuredBuffer<float4> Seen : register(t3);
RWTexture2D<float4> Out : register(u0);

// Light the air throws forward, 1 straight at the sun (Henyey-Greenstein)
float Forward(float towards, float g)
{
	float t = (1 - g) * (1 - g) / (1 + g * g - 2 * g * towards);
	return t * sqrt(t);
}

// What an eye and a lens make of a light too strong for them: a hot heart, a steep fall and a faint wide veil
float Glare(float away)
{
	float heart = away / 0.016, fall = away / 0.055, veil = away / 0.22;
	heart = 1 + heart * heart, fall = 1 + fall * fall, veil = 1 + veil * veil;
	return 3.6 / (heart * sqrt(heart)) + 1.0 / (fall * sqrt(fall)) + 0.18 / (veil * veil);
}

// The fine uneven streaks round a strong light: no star with counted points
float Streaks(float2 from, float away)
{
	float turn = atan2(from.y, from.x);
	float s = sin(turn * 7 + 0.6) * sin(turn * 11 + 2.1) + 0.6 * sin(turn * 23 + 4.0) * sin(turn * 13 + 0.3) + 0.35 * sin(turn * 41 + 1.7);
	float a = away / 0.05;
	return max(s, 0) * away / (away + 0.012) / (1 + a * a);
}

// One reflection in the lens: `at` along the line from the sun through the middle of the picture (1: on the sun, -1: across from it)
float3 Ghost(float2 here, float2 sun, float at, float size, float rim, float3 colour)
{
	float r = length(here - sun * at) / size;
	return colour * (smoothstep(1.0, 0.72, r) * lerp(1, smoothstep(0.35, 0.95, r), rim));
}

[numthreads(8, 8, 1)] void main(uint2 dot_ : SV_DispatchThreadID) {
	if (any(dot_ >= uint2(SunSize.xy)))
		return;
	float2 uv = (dot_ * 4 + 2) * SunFull.zw;
	float3 ray = Sun::Ray(uv);
	float towards = dot(ray, SunTo.xyz), away = Sun::Away(ray);
	float seen = Seen[0].x;
	float3 light = 0;
	float shade = 0;

	[branch] if (SunView.w > 0)
	{
		float2 way = Beams.Load(int3(dot_, 0)), round_ = Round.Load(int3(dot_, 0));
		float more = way.x / max(way.y, 1e-6) - round_.x / max(round_.y, 1e-6);
		more *= saturate(4 * round_.y / max(way.y, 1e-6));  // in the picture's corners there is nothing round it to go by
		// The more air there is before a thing the more of a beam shows; the sky has all of it
		float range = SunRight.w / max(SunUp.w - Depth.Load(int3(dot_ * 4 + 2, 0)), 1e-9) / ray.z;
		float air = lerp(0.45, 1, 1 - exp(-range / 9000));
		float strength = Forward(towards, 0.62) * air;
		light += SunRays.xyz * (strength * max(0, more));
		shade = SunRays.w * strength * max(0, -more);
	}

	[branch] if (any(SunGlow.xyz > 0))
	{
		float glare = Glare(away) + 0.25 * Streaks(ray.xy / ray.z - SunTo.xy / SunTo.z, away);
		// Where it is strongest it is white, whatever the sun's colour
		light += lerp(SunGlow.xyz, max(SunGlow.x, max(SunGlow.y, SunGlow.z)), 0.75 * saturate(glare)) * (glare * seen);
		[branch] if (SunGlow.w > 0 && seen > 0)
		{
			float2 aspect = float2(SunFull.x * SunFull.w, 1), here = (uv - 0.5) * aspect, sun = (SunAt.xy - 0.5) * aspect;
			float3 ghosts = Ghost(here, sun, 0.52, 0.030, 0.2, float3(1.0, 0.72, 0.42)) * 0.090 + Ghost(here, sun, 0.24, 0.060, 0.7, float3(0.55, 0.85, 0.80)) * 0.045 +
			                Ghost(here, sun, -0.38, 0.042, 0.4, float3(0.95, 0.62, 0.50)) * 0.060 + Ghost(here, sun, -0.86, 0.150, 0.85, float3(0.60, 0.75, 1.0)) * 0.036;
			// With the sun in the middle of the picture they all lie on it
			light += ghosts * SunGlow.xyz * (SunGlow.w * seen * seen * smoothstep(0.02, 0.2, length(sun)));
		}
	}
	Out[dot_] = float4(light, shade);
}
