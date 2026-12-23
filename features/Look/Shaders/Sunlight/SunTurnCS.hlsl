// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the light on the way to the sun, spread round the
// sun. First by 1.2 degrees to both sides: the sun is no point, its beams have soft edges. Then those by 21 degrees to both sides: what a
// beam has more than that is a beam, what it has less is the shade between two. So a wide open sky beside a mountain is no beam, and nothing
// here lays a veil over the picture. Where the turn leaves the picture it goes by the picture's rim: no line along the edges.
#include "Sunlight/SunNumbers.hlsli"

cbuffer SunPass : register(b1)
{
	uint Which;
};

Texture2D<float2> From : register(t0);
SamplerState Smooth : register(s0);
RWTexture2D<float2> Out : register(u0);

static const float kApart[2] = { 0.00349, 0.06109 };  // radians between two looks: 0.2 and 3.5 degrees

[numthreads(8, 8, 1)] void main(uint2 dot_ : SV_DispatchThreadID) {
	if (any(dot_ >= uint2(SunSize.xy)))
		return;
	float2 away = dot_ + 0.5 - SunAt.xy * SunSize.xy;
	float2 sum = 0;
	[unroll] for (int i = 0; i < 12; ++i)
	{
		float s, c;
		sincos((i - 5.5) * kApart[Which], s, c);
		sum += From.SampleLevel(Smooth, SunAt.xy + float2(away.x * c - away.y * s, away.x * s + away.y * c) * SunSize.zw, 0);
	}
	Out[dot_] = sum / 12;
}
