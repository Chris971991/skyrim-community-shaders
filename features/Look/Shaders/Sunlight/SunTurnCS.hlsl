// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the light on the way to the sun, spread round the
// sun by 24 degrees to both sides. What a beam has more than this is a beam; what it has less is the shade between two. So a wide open sky
// beside a mountain is no beam, and nothing here lays a veil over the picture. Two passes of six looks: 36 looks round for the price of 12.
#include "Sunlight/SunNumbers.hlsli"

cbuffer SunPass : register(b1)
{
	uint Which;
};

Texture2D<float2> From : register(t0);
SamplerState Border : register(s1);
RWTexture2D<float2> Out : register(u0);

static const float kApart[2] = { 0.02327, 0.13963 };  // radians between two looks: 48 degrees / 36, and six of those

[numthreads(8, 8, 1)] void main(uint2 dot_ : SV_DispatchThreadID) {
	if (any(dot_ >= uint2(SunSize.xy)))
		return;
	float2 away = dot_ + 0.5 - SunAt.xy * SunSize.xy;
	float2 sum = 0;
	[unroll] for (int i = 0; i < 6; ++i)
	{
		float s, c;
		sincos((i - 2.5) * kApart[Which], s, c);
		float2 at = SunAt.xy + float2(away.x * c - away.y * s, away.x * s + away.y * c) * SunSize.zw;
		// The wide pass lets go of a look bit by bit as it leaves the picture: no line along the picture's edge
		float2 inside = Which ? saturate(min(at, 1 - at) * 16) : 1;
		sum += From.SampleLevel(Border, at, 0) * (inside.x * inside.y);
	}
	Out[dot_] = sum / 6;
}
