#ifndef __SUNLIGHT_HLSLI__
#define __SUNLIGHT_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): puts the beams and the glare of the sun
// (SunLightCS.hlsl) on the whole picture while it is still light, before the game's own tone. One look into a small smooth picture. No
// picture bound: nothing happens, to the bit.

namespace Sunlight
{
	Texture2D<float4> Small : register(t101);
	SamplerState Between : register(s12);

	float3 Add(float3 light, float2 uv, float2 dot_)
	{
		float2 size;
		Small.GetDimensions(size.x, size.y);
		[branch] if (size.x > 0)
		{
			float4 sun = Small.SampleLevel(Between, uv * SharedData::BufferDim.xy / (size * 4), 0);
			// Half a step of the picture up or down, in an order that spreads evenly: a wide faint light shows no rings
			float even = frac(52.9829189 * frac(dot(dot_, float2(0.06711056, 0.00583715)))) - 0.5;
			light = max(0, light * (1 - sun.a) + sun.rgb + even * saturate(dot(sun.rgb, 200)) * 0.0026);
		}
		return light;
	}
}

#endif  // __SUNLIGHT_HLSLI__
