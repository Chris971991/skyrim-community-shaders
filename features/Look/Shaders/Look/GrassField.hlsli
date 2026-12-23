#ifndef __GRASSFIELD_HLSLI__
#define __GRASSFIELD_HLSLI__

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): a field is not one colour. Where a tuft stands decides
// how damp, how rusty and how tall the grass is there. Only the place counts, so every player sees the same field, the flat grass of
// the distant views has the colour of the real grass it takes over from, and nothing in the grass cache changes. Our own maths.
// The offline pictures (local-tools/looks-distance/grass) read this same file: plain functions, no namespaces.

#include "Look/Look.hlsli"

static const float4 kFieldNumbers[24] = {
	// w3 autumn steppe
	float4(0.58, 0.585, 0.65, 1.12), float4(0.8, 0.35, 0.9, 0), float4(1.19, 1, 0.66, 0.65), float4(1.06, 1.01, 0.61, 0.9), float4(0.76, 0.58, 0.44, 0.3), float4(1.45, 1.3, 0.95, 0),
	// d2 russet tundra
	float4(0.62, 0.45, 0.65, 1.12), float4(0.8, 0.35, 0.9, 0), float4(1.2, 1, 0.58, 0.4), float4(1.09, 1.01, 0.55, 0.9), float4(1, 0.55, 0.32, 0.3), float4(1.45, 1.3, 0.95, 0),
	// d3 green and gold
	float4(0.44, 0.7, 0.65, 1.12), float4(0.8, 0.35, 0.9, 0), float4(1.2, 1, 0.58, 0.4), float4(1.09, 1.01, 0.55, 0.9), float4(0.98, 0.58, 0.33, 0.3), float4(1.45, 1.3, 0.95, 0),
	// d4 pale steppe
	float4(0.52, 0.7, 0.5, 1), float4(0.8, 0.35, 0.9, 0), float4(1.22, 1.06, 0.72, 0.4), float4(1.02, 1.05, 0.66, 0.9), float4(0.98, 0.58, 0.33, 0.3), float4(1.45, 1.3, 0.95, 0)
};
int FieldKind()
{
	return clamp((int)LookField.y - 1, 0, 3);
}
#define FIELD_DAMP kFieldNumbers[FieldKind() * 6 + 0].x
#define FIELD_RUST kFieldNumbers[FieldKind() * 6 + 0].y
#define FIELD_LOW kFieldNumbers[FieldKind() * 6 + 0].z
#define FIELD_TALL kFieldNumbers[FieldKind() * 6 + 0].w
#define FIELD_HEADS kFieldNumbers[FieldKind() * 6 + 1].x
#define FIELD_SPREAD kFieldNumbers[FieldKind() * 6 + 1].y
#define FIELD_MUCH (kFieldNumbers[FieldKind() * 6 + 1].z * saturate(LookField.x))
#define FIELD_SPARE kFieldNumbers[FieldKind() * 6 + 1].w
#define FIELD_STRAW kFieldNumbers[FieldKind() * 6 + 2].xyz
#define FIELD_OLIVE kFieldNumbers[FieldKind() * 6 + 3].xyz
#define FIELD_REDS kFieldNumbers[FieldKind() * 6 + 4].xyz
#define FIELD_PALE kFieldNumbers[FieldKind() * 6 + 5].xyz
#define FIELD_MIX kFieldNumbers[FieldKind() * 6 + 3].w
#define FIELD_DEPTH kFieldNumbers[FieldKind() * 6 + 4].w
#define FIELD_THROUGH (kFieldNumbers[FieldKind() * 6 + 2].w * saturate(LookField.x))

float FieldHash(float2 p)
{
	float3 q = frac(p.xyx * 0.1031);
	q += dot(q, q.yzx + 33.33);
	return frac((q.x + q.y) * q.z);
}

// Smooth noise from 0 to 1: the four corners of a square at once
float FieldNoise(float2 p)
{
	float2 i = floor(p), f = p - i;
	f = f * f * (3 - 2 * f);
	float4 x = 17 * frac((i.x + float4(0, 1, 0, 1)) * 0.3183099 + 0.71), y = 17 * frac((i.y + float4(0, 0, 1, 1)) * 0.3678794 + 0.113);
	float4 corner = frac(x * y * (x + 1.7 * y));
	float2 side = lerp(corner.xz, corner.yw, f.x);
	return lerp(side.x, side.y, f.y);
}

// x: damp and green, y: rust, z: how tall. Patches of about 6,000, 1,700 and 430 units, turned against each other; the height needs only the last two
float3 FieldAt(float2 at)
{
	float middle = FieldNoise(float2(at.x * 0.8 - at.y * 0.6, at.x * 0.6 + at.y * 0.8) / 1700 + 41.3), close = FieldNoise(float2(at.x * 0.6 + at.y * 0.8, at.y * 0.6 - at.x * 0.8) / 430 + 97.1);
	float broad = FieldNoise(at / 6100 + 3.7), other = FieldNoise(at.yx / 2500 + float2(211.3, 57.9));
	float lay = broad * 0.45 + middle * 0.35 + close * 0.2, second = other * 0.6 + close * 0.25 + (1 - middle) * 0.15;
	float damp = smoothstep(FIELD_DAMP - 0.1, FIELD_DAMP + 0.1, lay);
	return float3(damp, smoothstep(FIELD_RUST - 0.08, FIELD_RUST + 0.08, second) * (1 - 0.75 * damp), lerp(FIELD_LOW, FIELD_TALL, saturate(middle + close - 0.5)));
}

// How far a texel is dry grass (1), and not a flower, a green leaf or snow (0). Rosy seed heads have more blue than green in them,
// yellow petals are bright and have hardly any blue: both keep their colour, they are what makes a field lively
float FieldDry(float3 blade)
{
	float most = max(max(blade.x, blade.y), max(blade.z, 1e-4)), red = max(blade.x, 1e-4);
	float dry = smoothstep(1.02, 1.15, blade.x / max(blade.z, 1e-4)) * smoothstep(0.92, 1.02, blade.x / max(blade.y, 1e-4)) * (1 - smoothstep(1.55, 1.9, blade.x / max(blade.y, 1e-4)));
	float petal = smoothstep(0.35, 0.5, most) * smoothstep(0.74, 0.84, blade.y / red) * (1 - smoothstep(0.2, 0.34, blade.z / red));
	return dry * smoothstep(1.0, 1.15, blade.y / max(blade.z, 1e-4)) * (1 - petal);
}

float FieldLight(float3 colour)
{
	return dot(colour, float3(0.3, 0.59, 0.11));
}

// `blade` is the grass's own picture, `tuft` a number of its own from 0 to 1, `up` 0 at the foot and 1 at the tip. The picture keeps its lights
// and darks, the place gives the hue; no two tufts beside each other are quite the same, the foot is darker and greener, the heads are pale
float3 FieldColour(float3 blade, float3 field, float tuft, float up)
{
	float light = FieldLight(blade), second = frac(tuft * 7.31), third = frac(tuft * 3.17);
	float3 straw = FIELD_STRAW, olive = FIELD_OLIVE, reds = FIELD_REDS, pale = FIELD_PALE;
	float damp = saturate(field.x + (tuft - 0.5) * FIELD_MIX), rust = saturate(field.y * 1.35 + (second - 0.5) * FIELD_MIX - 0.1);
	float3 hue = lerp(straw, olive, damp);
	hue = lerp(hue, reds, rust * (1 - 0.7 * damp));
	hue = lerp(hue, pale, up * up * (1 - 0.55 * rust) * (1 - 0.6 * damp) * step(0.4, third) * FIELD_HEADS);
	hue = lerp(hue * lerp(float3(1, 1, 1), olive, 0.35), hue, saturate(up * 1.6));
	hue *= lerp(1 - FIELD_DEPTH, 1 + 0.35 * FIELD_DEPTH, saturate(up * 1.25)) * (1 + FIELD_SPREAD * (third - 0.5));
	return lerp(blade, light * hue, FieldDry(blade) * FIELD_MUCH);
}

// The tuft where it stands: x damp, y rust, z how tall; both passes and both frames the same
float3 FieldOf(float3 root)
{
	float3 field = FieldAt(root.xy);
	return float3(field.xy, lerp(1, field.z * LookField.z, saturate(LookField.x)));
}

// Far away grass is flat cards in the far blocks, drawn by Lighting.hlsl. The generator gives every one of them this vertex colour and nothing
// else has it (looked up in the blocks): that is how the shader knows them. Whoever makes the blocks keeps it to the number
static const float3 kFlatGrass = float3(178, 191, 191) / 255;
bool IsFlatGrass(float3 vertexColour)
{
	return all(abs(vertexColour - kFlatGrass) < 0.5 / 255);
}

// How much brighter the real grass is than its flat picture, under the same light on the same ground (drawn both ways and measured: the generator
// makes its pictures darker than the grass's own). With it, and the light through a blade below, no edge shows where the real grass ends
static const float3 kRealGrass = 1.12;

// The same field on them, in the middle of a blade, before the vertex colour is laid on: that only marks them, so it is taken out again
float3 FlatGrassColour(float3 blade, float3 place)
{
	return FieldColour(blade, FieldAt(place.xy), FieldHash(floor(place.xy / 70)), 0.6) * kRealGrass / kFlatGrass * (1 + LookField.w);
}

// The sun's light through a blade, which RunGrass.hlsl gives the real grass and nothing gave the flat one: what the blade adds to it (its picture,
// painted, the vertex colour on it), and how much there is of it (`rolloff` as in RunGrass.hlsl)
float3 FlatGrassThrough(float3 blade, float3 painted)
{
	return lerp(painted, FieldLight(painted), FIELD_THROUGH * FieldDry(blade));
}
float FlatGrassSoft(float towardsSun, float rolloff)
{
	float2 t = float2(saturate((rolloff + towardsSun) / (1 + rolloff)), saturate(towardsSun));
	float2 bent = t * t * (3 - 2 * t);
	return saturate(bent.x - bent.y);
}

#endif  // __GRASSFIELD_HLSLI__
