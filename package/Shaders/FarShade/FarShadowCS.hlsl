// Dovakarn: the shade of mountains, cliffs, rocks, houses and woods on the far world, for the texture Terrain Shadows' lookup reads
// (t60: x = the height above which the sun shines in full, y = the height under which it is dark, plus the 256 that lookup takes off).
// Part of the Dovakarn fork of Community Shaders (GPL-3.0). Filled a few points a frame by src/Dovakarn/FarShade.cpp.
// Near the camera real shadow maps draw what stands close by, so there only big things further off throw shade (NearReach on), and
// today's shade of the bare land (Terrain Shadows' own) is kept.

Texture2D<unorm float> Height : register(t0);   // with mips
Texture2D<unorm float2> Trees : register(t1);   // height over the ground, cover; with mips
Texture2D<unorm float2> LandShade : register(t2);
SamplerState Linear : register(s0);
RWTexture2D<unorm float2> Shade : register(u0);

cbuffer FarShadow : register(b0)
{
	float2 MapOrigin;
	float2 MapInvSize;
	float2 HeightRange;
	float2 ShadeRange;    // what 0 and 1 stand for in the texture written
	float2 SunXY;         // the way to the sun, level, length 1
	float TanUpper;       // sun's lower edge: above the line it draws, all of the sun is seen
	float TanLower;       // sun's upper edge
	float TanSun;
	float SinSun;
	float Point;          // units between two points
	float TreeRange;
	float2 Camera;
	float RealShadowEnd;  // units from the camera to where real shadows end (fShadowDistance)
	float NearReach;      // units: nothing nearer than this throws shade on a point near the camera
	uint2 First;          // first point of this run
	uint Every;           // one point of Every x Every
	float Blend;
	float2 LandScale;
	float2 LandOffset;
	float2 LandRange;
	float Strength;
	float Woods;
	uint2 Size;
	uint HasLand;
	float HeightTop;      // highest thing in the world
};

static const float None = -1e6;
static const uint Steps = 130;
static const float Growth = 1.042;       // each step this much further than the last
static const uint FineSteps = 3;         // on each side of the summit
static const uint TreeSteps = 12;
static const float TreeTall = 1100.0;    // units: taller than nearly every tree
static const float LeavesInTheWay = 1.7; // straight down through a closed wood exp(-1.7) = 18% of the sun comes to the ground

float HeightAt(float2 uv, float mip) { return lerp(HeightRange.x, HeightRange.y, Height.SampleLevel(Linear, uv, mip)); }

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
	uint2 at = First + id.xy * Every;
	if (any(at >= Size))
		return;
	float2 here = MapOrigin + (at + 0.5) * Point;
	float2 uv = (at + 0.5) / float2(Size);
	float ground = HeightAt(uv, 0);

	// The lowest ground round here: a lit point still answers "lit" there, and the edges between points stay smooth
	float4 a = Height.GatherRed(Linear, uv, int2(-1, -1)), b = Height.GatherRed(Linear, uv, int2(1, 1));
	float low = min(min(min(a.x, a.y), min(a.z, a.w)), min(min(b.x, b.y), min(b.z, b.w)));
	float bottom = lerp(HeightRange.x, HeightRange.y, low) - 128.0;

	// 0 where real shadows are drawn, 1 past them. They fade over their last fifth (Utility.hlsl), so ours are whole before it.
	float farAway = smoothstep(0.6, 0.8, distance(here, Camera) / max(RealShadowEnd, 1.0));
	float reach = lerp(NearReach, 1.75 * Point, farAway);

	// Near the camera people stand under bridges, arches, roofs and overhanging rock, which this map holds only from above: there
	// nothing but the bare land counts as ground, or the space under them would be dark at every hour.
	float2 land = None;
	if (HasLand)
		land = lerp(LandRange.x, LandRange.y, LandShade.SampleLevel(Linear, here * LandScale + LandOffset, 0)) - 256.0;
	bottom = lerp(min(bottom, HasLand ? land.x : HeightRange.x - 256.0), bottom, farAway);
	float foot = lerp(min(ground, HasLand ? land.x + 256.0 : HeightRange.x), ground, farAway);  // where one stands

	float upper = None, lower = None, horizon = None;
	float d = reach, top = 0.0;
	for (uint i = 0; i < Steps; ++i) {
		float2 to = uv + SunXY * d * MapInvSize;
		if (any(to <= 0.0) || any(to >= 1.0) || HeightTop - d * TanUpper < max(upper, bottom))
			break;
		// Steps wider than this pass right over a summit far off, and its shadow ends in a jump instead of fading
		float h = HeightAt(to, max(0.0, log2(d * 0.02 / Point))) - 32.0;
		if ((h - foot) / d > horizon)
			top = d;
		upper = max(upper, h - d * TanUpper);
		lower = max(lower, h - d * TanLower);
		horizon = max(horizon, (h - foot) / d);
		d = max(d * Growth, d + Point);
	}

	// Once more round the summit that counts, finely: the steps above land beside its top, once more, once less, and its shadow would end ragged
	float beside = max(top * (Growth - 1.0), Point) / (FineSteps + 1);
	for (uint n = 1; top > 0.0 && n <= FineSteps * 2; ++n) {
		float e = top + (n & 1 ? 1.0 : -1.0) * ((n + 1) / 2) * beside;
		float2 to = uv + SunXY * e * MapInvSize;
		if (e < reach || any(to <= 0.0) || any(to >= 1.0))
			continue;
		float h = HeightAt(to, max(0.0, log2(beside * 0.5 / Point))) - 32.0;
		upper = max(upper, h - e * TanUpper);
		lower = max(lower, h - e * TanLower);
		horizon = max(horizon, (h - foot) / e);
	}

	if (upper <= bottom) {  // nothing in the way: the sun shines from just under the ground up
		upper = bottom;
		lower = bottom - 512.0;
	} else if (lower < foot && upper > foot) {
		// Half shade at the ground: the line goes through what is really seen of the sun there. The lowest line alone will not do: the
		// ground just in front is always nearly as high as the place itself, and would cut the soft edge of a far summit's shadow off.
		float sun = clamp((TanLower - horizon) / (TanLower - TanUpper), 0.0, 0.98);
		lower = max((foot - sun * upper) / (1.0 - sun), ShadeRange.x - 256.0);
		if (sun > 0.0)
			upper = min(upper, foot + (foot - lower) * (1.0 - sun) / sun);
	}
	lower = min(lower, upper - 8.0);

	// Today's shade of the bare land (its texture holds the land itself where nothing shades it): whichever is darker at the ground
	if (HasLand && farAway < 1.0) {
		land = lerp(land, None, farAway * farAway);
		land.y = min(land.y, land.x - 8.0);
		if (saturate((foot - land.y) / (land.x - land.y)) < saturate((foot - lower) / (upper - lower))) {
			upper = land.x;
			lower = land.y;
		}
	}

	// Woods: how much sun comes down through the leaves to the ground here, and how high they stand over it
	float woods = Woods * farAway;
	if (woods > 0.0) {
		float along = min(TreeTall / max(SinSun, 0.05), 5000.0), part = along / TreeSteps, level = sqrt(saturate(1.0 - SinSun * SinSun));
		float inTheWay = 0.0, tops = None;
		float mip = max(0.0, log2(part * level / Point));
		for (uint j = 0; j < TreeSteps; ++j) {
			float s = (j + 0.5) * part;
			float2 to = uv + SunXY * (s * level * MapInvSize);
			float2 tree = Trees.SampleLevel(Linear, to, mip);
			if (tree.y <= 0.004)
				continue;
			float tall = max(tree.x * TreeRange, 100.0), root = HeightAt(to, mip);
			float up = (ground + s * SinSun - root) / tall;
			// Crowns are widest low down and thin out to the top; the first tenth is bare trunk
			float leaves = saturate(up * 10.0) * saturate(1.0 - up) * 2.0;
			inTheWay += tree.y * leaves * part / tall;
			tops = max(tops, root + tall * saturate(tree.y * 3.0) - s * SinSun);
		}
		float through = exp(-LeavesInTheWay * woods * inTheWay);
		if (through < 0.99) {
			float solid = saturate((ground - lower) / (upper - lower));
			float sun = solid * through;
			upper = max(upper, lerp(bottom, max(tops, ground + 64.0), saturate((1.0 - through) * 4.0)));
			// The line that gives this much sun at the ground and all of it at the tops
			lower = sun < 0.98 ? max(lower, (ground - sun * upper) / (1.0 - sun)) : lower;
			lower = clamp(lower, bottom - 4096.0, upper - 8.0);
		}
	}

	lower = upper - (upper - lower) / max(Strength, 0.02);
	float2 now = saturate((float2(upper, lower) + 256.0 - ShadeRange.x) / (ShadeRange.y - ShadeRange.x));
	Shade[at] = Blend < 1.0 ? lerp(Shade[at], now, Blend) : now;
}
