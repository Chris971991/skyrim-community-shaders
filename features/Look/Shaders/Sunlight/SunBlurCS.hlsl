// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): smears the open sky away from the sun, eight looks
// towards it a dot. Three passes, each with steps eight times as long as the one before: 512 looks along the way for the price of 24.
#include "Sunlight/SunNumbers.hlsli"

cbuffer SunPass : register(b1)
{
	uint Which;
};

Texture2D<float2> From : register(t0);
SamplerState Border : register(s1);
RWTexture2D<float2> Out : register(u0);

[numthreads(8, 8, 1)] void main(uint2 dot_ : SV_DispatchThreadID) {
	if (any(dot_ >= uint2(SunSize.xy)))
		return;
	float2 away = (dot_ + 0.5) * SunSize.zw - SunAt.xy;
	float2 sum = 0;
	[unroll] for (int i = 0; i < 8; ++i)
	{
		sum += From.SampleLevel(Border, SunAt.xy + away, 0);
		away *= SunSteps[Which].x;
	}
	Out[dot_] = sum / 8;
}
