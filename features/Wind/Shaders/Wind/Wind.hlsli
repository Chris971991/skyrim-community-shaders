#ifndef __DOVAKARN_WIND_HLSLI__
#define __DOVAKARN_WIND_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): wind on grass and leaves.
// Written by the Dovakarn team, 2026-12-23. The idea and the tuning (gust size and cover,
// how far grass leans, how a shout, a wing beat, a landing and an explosion spread) come from the Wind feature of
// Open Shaders by alandtse and contributors (https://github.com/alandtse/open-shaders, commit db6d688b, GPL-3.0-or-later
// with the same two exceptions). Changed here: everything is worked out in the vertex shader from one constant buffer
// (no wind texture, no spring simulation, no extra pass), the gusts travel by a carried offset so a turning wind never
// jumps, and the previous frame's lean comes from the noise's own slope.
//
// The processor side is src/Features/Wind.cpp, the shared layout src/Dovakarn/WindSources.h. Change either and raise
// Wind::kShaderRevision, so a PC's shader cache does not keep the old shader.

namespace Wind
{
	static const uint MaxSources = 8;
	static const float Pi = 3.14159265f;

	// One gust in the world: a wave running out from a point (shout, wing beat, landing, explosion) or the air pushed
	// aside and dragged along by a flying dragon.
	struct Source
	{
		float4 OriginRange;     // xyz from WindOrigin, how far it reaches
		float4 PreviousOriginKind;  // xyz one frame ago, 0 = wave, 1 = flow
		float4 DirectionStrength;   // unit direction, strength
		float4 Motion;          // wave: seconds old, the same one frame ago, speed, half width of the front
								// flow: seconds old, the same one frame ago, trail length, half width
		float4 Shape;           // wave: cosine of the cone's edge, 1 / (cosine of its core - edge), core radius, how much height counts
								// flow: strength one frame ago in x
	};

	cbuffer DovakarnWind : register(b13)
	{
		float4 WindOrigin;    // the camera position everything here is measured from, number of sources in w
		float4 Ambient;       // where the wind blows to (unit), its strength, share that never drops
		float4 PreviousAmbient;
		float4 GustOffset;    // broad gusts' place in the noise in xy, fine ones' in zw
		float4 GustStep;      // how far both travelled since the last frame, in the noise's own units
		float4 GustShape;     // 1 / size of the broad gusts, of the fine ones, where a gust starts, 1 / its soft edge
		float4 Response;      // radians of lean per unit of weather wind, per unit of gust, most lean, share of the fine gusts
		float4 Fade;          // distance where the wind starts to fade, 1 / how far that takes, leaf push, 1 when trees move too
		Source Sources[MaxSources];
	}

	// Gradient noise: value in x (about -0.7 to 0.7), its slope in yz. The lattice repeats every 256 cells, so the
	// offsets can wrap without a seam. All four corners are hashed at once.
	float3 Noise(float2 position, uint seed)
	{
		float2 cell = floor(position);
		float2 f = position - cell;
		int2 corner = int2(cell);
		uint4 hash = (uint4(corner.x, corner.x + 1, corner.y, corner.y + 1) & 255u) * uint4(0x9E3779B1u, 0x9E3779B1u, 0x85EBCA77u, 0x85EBCA77u);
		hash = (hash.xyxy + hash.zzww) ^ seed;
		hash = (hash ^ (hash >> 15u)) * 0xC2B2AE3Du;
		hash ^= hash >> 13u;
		// The corners' gradients, order (0,0) (1,0) (0,1) (1,1)
		float4 gx = float4(hash & 0xFFFFu) * (2.0f / 65535.0f) - 1;
		float4 gy = float4(hash >> 16u) * (2.0f / 65535.0f) - 1;
		float4 unit = rsqrt(gx * gx + gy * gy + 1e-4f);
		gx *= unit;
		gy *= unit;
		float4 v = gx * (f.xxxx - float4(0, 1, 0, 1)) + gy * (f.yyyy - float4(0, 0, 1, 1));
		float2 u = f * f * f * (f * (f * 6 - 15) + 10);
		float2 du = 30 * f * f * (f * (f - 2) + 1);
		float4 weight = float4((1 - u.x) * (1 - u.y), u.x * (1 - u.y), (1 - u.x) * u.y, u.x * u.y);
		float k = v.x - v.y - v.z + v.w;
		float2 slope = float2(dot(gx, weight), dot(gy, weight)) + du * (float2(v.y - v.x, v.z - v.x) + u.yx * k);
		return float3(dot(v, weight), slope);
	}

	float Ease(float value)
	{
		value = saturate(value);
		return value * value * (3 - 2 * value);
	}

	// How far a place is swept by gusts, 0 (between two) to 1 (in the middle of one): now in x, one frame ago in y
	float2 Gust(float2 position, bool fine)
	{
		float3 broad = Noise(position * GustShape.x + GustOffset.xy, 0x2341316Cu);
		float value = broad.x;
		float change = dot(broad.yz, GustStep.xy);
		float weight = 1;
		[branch] if (fine)
		{
			float3 detail = Noise(position * GustShape.y + GustOffset.zw, 0x48013EA4u);
			value += detail.x * Response.w;
			change += dot(detail.yz, GustStep.zw) * Response.w;
			weight += Response.w;
		}
		float now = value / weight * 0.70710678f + 0.5f;
		float before = now - change / weight * 0.70710678f;
		return float2(Ease((now - GustShape.z) * GustShape.w), Ease((before - GustShape.z) * GustShape.w));
	}

	// A wave: nothing before its front, a fast rise in it that lays the grass down, then it gets up again over about a second, goes a
	// little past upright and settles (Tail: DovakarnWind::kWaveTail)
	static const float Tail = 2.5f;

	float2 Wave(Source source, float3 fromOrigin, float age)
	{
		float range = source.OriginRange.w;
		float speed = source.Motion.z;
		float halfWidth = source.Motion.w;
		float core = source.Shape.z;
		float3 reach = float3(fromOrigin.xy, fromOrigin.z * source.Shape.w);
		float away = length(reach);
		if (age <= 0 || away >= range)
			return 0;

		float sinceFront = age - away / speed;  // seconds since the front went by, negative before it
		float rise = halfWidth / speed;
		float swing = sinceFront < 0 ? Ease(1 + sinceFront / rise) :
		                               exp(-1.6f * sinceFront) * (cos(2.2f * sinceFront) + 0.727f * sin(2.2f * sinceFront)) * Ease(Tail - sinceFront);

		// The cone (a shout), its edge soft; close to the mouth everything is in it
		float3 outward = reach / max(away, 1e-3f);
		float cone = Ease((dot(outward, source.DirectionStrength.xyz) - source.Shape.x) * source.Shape.y);
		cone = max(cone, Ease(1.5f - away / core));
		float falloff = 1 - Ease((away / range - 0.5f) * 2);

		// Outward along the ground; nothing right under the centre, where no direction is outward
		float2 push = fromOrigin.xy / (length(fromOrigin.xy) + core) + source.DirectionStrength.xy * 0.5f;
		return push * (swing * cone * falloff * source.DirectionStrength.w);
	}

	// A flying body: air shoved forward and aside in front of it, dragged after it behind it
	float2 Flow(Source source, float3 fromOrigin, float strength, float age)
	{
		float2 along = source.DirectionStrength.xy;
		float2 aside = float2(-along.y, along.x);
		float halfWidth = source.Motion.w;
		float ahead = dot(fromOrigin.xy, along);
		float side = dot(fromOrigin.xy, aside);
		float height = 1 - Ease(abs(fromOrigin.z) / source.OriginRange.w);
		float across = 1 - Ease(abs(side) / halfWidth);
		float trail = ahead > 0 ? 1 - Ease(ahead / halfWidth) : 1 - Ease(-ahead / source.Motion.z);
		// The wake wobbles from side to side, more the further back
		float wobble = sin(ahead * 0.012f + age * 3) * saturate(-ahead / halfWidth) * 0.5f;
		float outward = side / halfWidth * (ahead > -halfWidth ? 1.5f : 0.5f);
		return (along + aside * (outward + wobble)) * (strength * height * across * trail);
	}

	// Every gust in the world at one place: now in xy, one frame ago in zw
	float4 Gusts(float3 position)
	{
		float4 result = 0;
		uint count = min((uint)WindOrigin.w, MaxSources);
		[loop] for (uint i = 0; i < count; ++i)
		{
			Source source = Sources[i];
			float3 now = position - source.OriginRange.xyz;
			float reach = source.OriginRange.w + (source.PreviousOriginKind.w > 0.5f ? source.Motion.z : 0);
			[branch] if (dot(now.xy, now.xy) < reach * reach)
			{
				float3 before = position - source.PreviousOriginKind.xyz;
				[branch] if (source.PreviousOriginKind.w > 0.5f)
					result += float4(Flow(source, now, source.DirectionStrength.w, source.Motion.x), Flow(source, before, source.Shape.x, source.Motion.y));
				else
					result += float4(Wave(source, now, source.Motion.x), Wave(source, before, source.Motion.y));
			}
		}
		return result;
	}

	struct Bend
	{
		float2 lean;            // which way and how many radians the tip leans, world space
		float2 previousLean;
		float2 gust;            // how gusty the place is, now and one frame ago
		float nearby;           // 1 close by, 0 where the wind has faded out
	};

	float2 Limit(float2 lean)
	{
		float amount = length(lean);
		return amount > 1e-5f ? lean * (Response.z * tanh(amount / Response.z) / amount) : 0;
	}

	// stiffness: how much of it all this blade or crown takes; 0 costs next to nothing (Leaves are given Fade.w)
	// positionWS: relative to the camera the shader draws from (cameraPosition, c40 of its frame buffer), as World gives it
	Bend At(float3 positionWS, float3 cameraPosition, float stiffness)
	{
		Bend bend = (Bend)0;
		// From the player's camera in every pass: a sun shadow map is drawn from thousands of units away, and a crown must
		// throw its shadow from where it is lit
		float3 position = positionWS + (cameraPosition - WindOrigin.xyz);
		bend.nearby = 1 - Ease((length(position.xy) - Fade.x) * Fade.y);
		[branch] if (bend.nearby * stiffness > 0)
		{
			float2 wind = 0, previousWind = 0;
			[branch] if (max(Ambient.z, PreviousAmbient.z) > 1e-3f)
			{
				bend.gust = Gust(position.xy, bend.nearby > 0.999f && Response.w > 0);
				wind = Ambient.xy * (Ambient.z * lerp(Ambient.w, 1, bend.gust.x));
				previousWind = PreviousAmbient.xy * (PreviousAmbient.z * lerp(PreviousAmbient.w, 1, bend.gust.y));
			}
			float4 gusts = 0;
			[branch] if (WindOrigin.w > 0.5f)
				gusts = Gusts(position);
			float give = bend.nearby * stiffness;
			bend.lean = Limit((wind * Response.x + gusts.xy * Response.y) * give);
			bend.previousLean = Limit((previousWind * Response.x + gusts.zw * Response.y) * give);
		}
		return bend;
	}

	// How much of a tuft's lean a vertex takes, from what its model is painted for the game's own small sway. The tips of the grass
	// players have are painted 0.2 to 0.5, hardly any 1 (773 shapes, 23/12/2026), and taken as they are a shout that should lay it flat
	// bent it by a third. What is painted 0, litter and low flowers, stays still
	float Give(float painted)
	{
		return saturate(painted * 2.5f);
	}

	// A little different for every tuft, so a field does not move as one sheet: 0.75 to 1.25
	float Stiffness(float2 place)
	{
		return 0.75f + 0.5f * frac(sin(dot(place, float2(12.9898f, 78.233f))) * 43758.5453f);
	}

	// Leaves (TREE_ANIM): how far a vertex goes, in the tree's own space, on top of nothing. shift is the game's own
	// rustle along the normal, amplitude its limit; the wind makes the rustle bigger and pushes the crown over. One wind
	// for a whole tree, from where it stands, so the depth pass and the lit pass get the same number from the same
	// constants: both must keep the result precise.
	float3 Leaves(float2 lean, float3x3 world, float3 normal, float shift, float amplitude)
	{
		float strength = length(lean);
		float3 direction = mul(float3(lean, 0), world);
		direction *= rsqrt(max(dot(direction, direction), 1e-8f));
		float push = min(strength * Fade.z * (3 * amplitude + 2 * shift), 32);
		return normal * (shift * (1 + strength)) + direction * push;
	}
}

#endif  // __DOVAKARN_WIND_HLSLI__
