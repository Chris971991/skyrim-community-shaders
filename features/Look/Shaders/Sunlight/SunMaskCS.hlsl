// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): how open the sky is, one dot for four by four.
// x: how open, times how much it counts; y: how much it counts. Outside the picture both are nothing (the sampler's border), so what
// nobody can see is neither open nor closed.
#include "Sunlight/SunNumbers.hlsli"

Texture2D<float> Depth : register(t0);
TextureCube<float> Clouds : register(t1);
SamplerState Smooth : register(s0);

RWTexture2D<float2> Out : register(u0);

[numthreads(8, 8, 1)] void main(uint2 dot_ : SV_DispatchThreadID) {
	if (any(dot_ >= uint2(SunSize.xy)))
		return;
	float2 corner = dot_ * 4;
	float open = 0;
	[unroll] for (int i = 0; i < 4; ++i)
	{
		float4 four = Depth.GatherRed(Smooth, (corner + float2(i & 1, i >> 1) * 2 + 1) * SunFull.zw);
		open += dot(four >= Sun::kSky, 1.0 / 16);
	}
	float3 ray = Sun::Ray((corner + 2) * SunFull.zw);
	float weight = Sun::Weight(Sun::Away(ray));
	[branch] if (SunView.z > 0 && open > 0)
	{
		open *= 1 - Clouds.SampleLevel(Smooth, Sun::InWorld(ray), 0);
	}
	Out[dot_] = float2(open * weight, weight);
}
