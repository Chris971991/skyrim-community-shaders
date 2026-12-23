// Dovakarn: a flat piece of ground seen from a player's eye, for ground-picture.cpp and ground-test.cpp: the real Ground.hlsli and Terrain
// Variation, with a sun, a sky and nothing else. Lit as Skyrim lights it: picture times light, without a curve.
#define LANDSCAPE
#define TERRAIN_VARIATION
#define PSHADER

#include "Common/SharedData.hlsli"
#include "Common/Permutation.hlsli"
#include "TerrainVariation/TerrainVariation.hlsli"

SamplerState SampColor : register(s0);
SamplerState SampTerrainParallaxSampler : register(s1);
Texture2D<float4> TexLandTHDisp0Sampler : register(t92);
Texture2D<float4> TexLandTHDisp1Sampler : register(t93);
Texture2D<float4> TexLandTHDisp2Sampler : register(t94);
Texture2D<float4> TexLandTHDisp3Sampler : register(t95);
Texture2D<float4> TexLandTHDisp4Sampler : register(t96);
Texture2D<float4> TexLandTHDisp5Sampler : register(t97);
Texture2D<float4> Colour0 : register(t0);
Texture2D<float4> Colour1 : register(t1);
Texture2D<float4> Normal0 : register(t2);
Texture2D<float4> Normal1 : register(t3);

static uint g_samples = 0;
#include "Ground/Ground.hlsli"

cbuffer Scene : register(b0)
{
	float4 Eye;      // where, units; w: the frame (jitter and noise)
	float4 Ahead;    // w: tan of half the width
	float4 Right;    // w: tan of half the height
	float4 Up;       // w: what comes out. 0 the picture, 1 the place seen (tiles) and its height, 2 how often a height was read
	float4 Sun;      // towards it; w: strength
	float4 Sky;      // the sky's light; w: 1: small shadows (Surface depth High)
	float4 Second;   // x: 1: a second picture, in patches as painted on the land's corners; y: 1: only this layer; z: turn the noise off
	float4 Slope;    // the ground's own normal
};

float Corner(float2 c) { return frac(sin(dot(c, float2(12.9898, 78.233))) * 43758.5453); }

float4 main(float4 position : SV_POSITION0, float2 at : TEXCOORD0) : SV_Target
{
	const float2 jitter = float2(frac(Eye.w * 0.7548776662), frac(Eye.w * 0.5698402910)) - 0.5;
	float2 size;
	size.x = 1 / ddx(at.x);
	size.y = 1 / ddy(at.y);
	at += jitter / size;
	const float3 ray = Ahead.xyz + Right.xyz * (at.x * 2 - 1) * Ahead.w + Up.xyz * (1 - at.y * 2) * Right.w;
	const float3 n = Slope.xyz;
	const float3 t = normalize(cross(float3(0, 1, 0), n));
	const float3 b = normalize(cross(n, t));  // the land's pictures run north, as its normals do
	const float toGround = -dot(Eye.xyz, n) / min(dot(ray, n), -1e-6);
	const bool hit = dot(ray, n) < -1e-4;
	const float3 place = Eye.xyz + ray * toGround;
	float2 uv = float2(dot(place, t), dot(place, b)) / 341.3333;
	const float2 uvDx = ddx(uv), uvDy = ddy(uv);
	g_terrainStochasticLodBase = ComputeTerrainStochasticLodBase(uv);
	if (!hit)
		return Up.w > 0 ? float4(0, 0, 0, -1) : float4(Sky.rgb * 1.6, 1);

	// Painted at the land's corners, 128 units apart, smooth between them
	const float2 grid = float2(dot(place, t), dot(place, b)) / 128;
	const float2 g0 = floor(grid), f = frac(grid);
	float second = lerp(lerp(Corner(g0), Corner(g0 + float2(1, 0)), f.x), lerp(Corner(g0 + float2(0, 1)), Corner(g0 + 1), f.x), f.y);
	second = Second.x * saturate((second - 0.35) * 2.5);
	float4 w1 = float4(1 - second, second, 0, 0);
	float2 w2 = 0;

	const StochasticOffsets offsets = ComputeStochasticOffsets(uv * 0.010416667 * float2(1, -1) + float2(0, 1));
	const float viewDepth = toGround;  // along the view's axis
	const float3 toEye = -normalize(ray);
	const float noise = Second.z > 0 ? 0.5 : frac(52.9829189 * frac(dot(position.xy + 5.588238 * fmod(Eye.w, 64), float2(0.06711056, 0.00583715))));

	Ground::Relief relief = (Ground::Relief)0;
	float height = 0;
	const bool on = (Permutation::ExtraFeatureDescriptor & Permutation::ExtraFeatureFlags::THLandHasDisplacement) != 0 && viewDepth < Ground::Far();
	float2 seen = uv;
	[branch] if (on)
	{
		relief = Ground::Begin(uv, uvDx, uvDy, viewDepth, w1, w2, offsets);
		seen = Ground::Meet(uv, float3(dot(toEye, t), dot(toEye, b), dot(toEye, n)), 0, relief, height);
		Ground::Blend(seen, relief, w1, w2);
	}
	const float3 toSun = normalize(Sun.xyz);
	const float3 sunTS = float3(dot(toSun, t), dot(toSun, b), dot(toSun, n));
	float through = 1;
	[branch] if (on && Sky.w > 0)
		through = Ground::Through(seen, height, sunTS, 4, noise, relief);
	if (Up.w == 1)
		return float4(seen, height * relief.scale * Ground::kReach * Ground::kRelief, through);
	if (Up.w == 2)
		return float4(g_samples, viewDepth, w1.y, relief.tap);

	const float4 colour = StochasticEffect(Colour0, SampColor, seen, offsets) * w1.x + StochasticEffect(Colour1, SampColor, seen, offsets) * w1.y;
	const float4 bump = StochasticEffect(Normal0, SampColor, seen, offsets) * w1.x + StochasticEffect(Normal1, SampColor, seen, offsets) * w1.y;
	const float3 normal = normalize(bump.xyz * 2 - 1);
	const float lit = saturate(dot(normal, sunTS)) * through;
	float3 light = lit * Sun.w * lerp(float3(1, 0.78, 0.55), float3(1, 0.96, 0.9), saturate(toSun.z * 2)) + Sky.rgb * lerp(0.7, 1.0, normal.z * 0.5 + 0.5);
	const float haze = saturate((viewDepth - 3000) / 30000);
	return float4(lerp(colour.rgb * light, Sky.rgb * 1.6, haze), 1);
}
