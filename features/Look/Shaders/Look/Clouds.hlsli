#ifndef __LOOK_CLOUDS_HLSLI__
#define __LOOK_CLOUDS_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the light on our own clouds.
// Our cloud pictures (local-tools/sky in the workspace, textures/dovakarn/sky) hold, for the whole dome, how much each cloud
// hides and how much light it sends down when lit from each of six sides and by the open sky, worked out once from a real 3D
// field of clouds. Here they are only mixed by where the sun really stands: bright edges against it, dark undersides at noon,
// red bellies at dusk, the moon at night. Two texture reads a pixel more than Skyrim's own clouds.
//
// Three bands under one another: 0 grey light and what is hidden (all a shader without this file shows); 1 light from the
// right, the left, above, below; 2 from the watcher's side, from behind, from the open sky, and what comes straight through
// from behind. Bands 1 and 2 are square roots.

namespace LookClouds
{
	static const float kBand = 1364.0 / 4096.0;
	static const float kEngine = 1.0 / 1.2;  // what the game's vertex shader has multiplied the weather's colour with

	float3 Six(float3 v) { return max(v, 0.0) * max(v, 0.0); }

	// How much of each side's light: `light` is where it comes from, `ray` where we look
	void Shares(float3 ray, float3 light, out float4 sides, out float2 depth)
	{
		float3 right = float3(ray.y, -ray.x, 0) / max(length(ray.xy), 1e-4);
		float3 l = float3(dot(right, light), dot(cross(right, ray), light), dot(ray, light));
		float3 plus = Six(l), minus = Six(-l);
		sides = float4(plus.x, minus.x, plus.y, minus.y);
		depth = float2(minus.z, plus.z);
	}

	// Light bent only a little by a thin cloud: the bright seam round the sun and the moon
	float Glow(float3 ray, float3 light)
	{
		const float g = 0.78;
		return min(pow(abs((1 - g) * (1 - g) / (1 + g * g - 2 * g * dot(ray, light))), 1.5), 1.0);
	}

	// colour: the weather's own for this layer (times kEngine); skyLight: what comes from the open sky
	float3 Light(float4 sides, float4 rest, float3 ray, float3 sun, float3 moon, float3 colour, float3 skyLight)
	{
		sides *= sides;
		rest *= rest;
		// The sun lights clouds from below for as long as it stands less than 8 degrees under the horizon, then the moon takes over
		float day = smoothstep(-0.14, -0.04, sun.z);
		float4 sunSides, moonSides;
		float2 sunDepth, moonDepth;
		Shares(ray, sun, sunSides, sunDepth);
		Shares(ray, moon, moonSides, moonDepth);
		float straight = dot(lerp(moonSides, sunSides, day), sides) + dot(lerp(moonDepth, sunDepth, day), rest.xy);
		float glow = lerp(Glow(ray, moon), Glow(ray, sun), day) * rest.w;
		// With the sun low most of the sky is dark already, while the weather's light from above still holds the warm fill of the land
		// (and a weather that wants dark clouds has them dark on that side too)
		float open = lerp(0.42, 1.0, smoothstep(0.0, 0.5, sun.z)) * saturate(1.25 / kEngine * max(colour.x, max(colour.y, colour.z)));
		// Clouds light one another: what reaches one from all round is whiter than the bare sky
		skyLight += (dot(skyLight, float3(0.2126, 0.7152, 0.0722)) - skyLight) * 0.25;
		float3 lit = pow(abs(colour), 2.2) * (1.05 * straight + 1.1 * glow) + pow(abs(skyLight * kEngine * open), 2.2) * rest.z;
		return pow(abs(lit), 1.0 / 2.2);
	}

#if !defined(LOOK_CLOUDS_ONLY_MATHS)
	// Ours are twice as wide as high; none of Skyrim's or Azurite's cloud pictures is (they are 1:1 and 4:1)
	bool Ours(Texture2D<float4> picture)
	{
		float2 size;
		picture.GetDimensions(size.x, size.y);
		return size.x == size.y * 2 && size.y >= 512;
	}

	// The light of the open sky: Skyrim keeps it by direction, and the brighter of up and down is the sky's. (The land has less of it: LookAir.h, Land)
	float3 OpenSky() { return LookFogFar.w * max(SharedData::GetAmbient(float3(0, 0, 1)), SharedData::GetAmbient(float3(0, 0, -1))); }

	// Bands 1 and 2 of one picture. Only read when it is ours, so the reads come with their own gradients
	void Read(Texture2D<float4> picture, SamplerState with, float2 uv, float4 step, out float4 sides, out float4 rest)
	{
		sides = picture.SampleGrad(with, uv + float2(0, kBand), step.xy, step.zw);
		rest = picture.SampleGrad(with, uv + float2(0, 2 * kBand), step.xy, step.zw);
	}

	// How much of the picture one dot covers. Straight above, all directions meet: there the picture is the same all the way round, so a dot
	// never needs to cover more than a few steps of it, and must not reach into the next band
	float4 Step(float2 uv) { return clamp(float4(ddx(uv), ddy(uv)), -0.001, 0.001); }

	// `today` is what Skyrim's own sum gives; anybody else's cloud keeps it to the bit
	float3 Paint(float3 today, Texture2D<float4> picture, SamplerState with, float2 uv, float3 ray, float3 colour)
	{
		float4 step = Step(uv);
		float3 seen = today;
		[branch] if (Ours(picture))
		{
			float4 sides, rest;
			Read(picture, with, uv, step, sides, rest);
			seen = Color::Sky(Light(sides, rest, ray, SharedData::SunDirection.xyz, SharedData::DirLightDirection.xyz, colour, OpenSky()));
		}
		return seen;
	}

	// One weather's clouds going over into the next one's: the light of each counts by how much of it there is, and a weather without this layer
	// has none. `before` and `after` are what each hides, `over` how far the change is
	float3 Paint(float3 today, Texture2D<float4> picture, SamplerState with, Texture2D<float4> next, SamplerState withNext, float2 uv, float before, float after, float over, float3 ray, float3 colour)
	{
		float4 step = Step(uv);
		bool first = Ours(picture), second = Ours(next);
		float3 seen = today;
		[branch] if (first || second)
		{
			float4 sides = 0, rest = 0, sidesNext = 0, restNext = 0;
			[branch] if (first)
				Read(picture, with, uv, step, sides, rest);
			[branch] if (second)
				Read(next, withNext, uv, step, sidesNext, restNext);
			float old = first ? before * (1 - over) : 0, coming = second ? after * over : 0;
			float share = !first ? 1 : saturate(coming / max(old + coming, 1e-5));
			seen = Color::Sky(Light(lerp(sides, sidesNext, share), lerp(rest, restNext, share), ray, SharedData::SunDirection.xyz, SharedData::DirLightDirection.xyz, colour, OpenSky()));
		}
		return seen;
	}
#endif
}

#endif  // __LOOK_CLOUDS_HLSLI__
