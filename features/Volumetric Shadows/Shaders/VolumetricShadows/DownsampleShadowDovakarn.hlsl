// Dovakarn (GPL-3.0, 2026-12-23): what DownsampleShadowCS.hlsl of Community Shaders makes, with a part of the looks. The sun's shadow map (8192 x 8192
// at Epic, two parts) becomes a soft one of 512 (the far part) and 256 dots (the near one): each dot is the mean depth, and the mean of its square,
// of the 16 x 16 or 32 x 32 texels under it, and then both are blurred over 11 x 11 dots. The official one reads every texel. For the near
// part it then throws three quarters away: four groups write the same dot and one of them stays, whichever comes last.
// Here a dot of 32 x 32 texels reads one 8 x 8 block in each of its quarters, a dot of 16 x 16 every other one, as on a chess board. Whole
// blocks, because that is how the card keeps a picture: a look at every fourth texel costs as much as all of them.

Texture2DArray<float> InputTexture : register(t0);
Texture2DArray<float> ESRAMShadow : register(t1);
RWTexture2D<float2> OutputTexture : register(u0);
SamplerState LinearSampler : register(s0);

#if defined(DOWNSAMPLE_SHADOW_MIP0)
static const uint CASCADE = 1;
static const uint2 DOTS = uint2(2, 1);     // dots a group
static const uint ACROSS = 16;             // texels a dot
#elif defined(DOWNSAMPLE_SHADOW_MIP1)
static const uint CASCADE = 0;
static const uint2 DOTS = uint2(1, 1);
static const uint ACROSS = 32;
#endif

groupshared float2 looks[64];

[numthreads(64, 1, 1)] void main(uint3 group : SV_GroupID, uint look : SV_GroupIndex) {
	uint inputW, inputH, inputSlices;
	InputTexture.GetDimensions(inputW, inputH, inputSlices);

	// A look is four texels, 2 x 2
	const uint2 inBlock = uint2(look & 1, (look >> 1) & 1) + 2 * uint2((look >> 2) & 1, (look >> 3) & 1);  // 4 x 4 looks are a block of 8 x 8 texels
#if defined(DOWNSAMPLE_SHADOW_MIP0)
	const uint2 spot = group.xy * DOTS + uint2(look >> 5, 0);
	const uint2 texel = spot * ACROSS + ((look >> 4) & 1) * 8 + inBlock * 2;           // the upper left and the lower right block: a chess board over the whole map
#else
	const uint2 quarter = uint2((look >> 4) & 1, look >> 5);
	const uint2 spot = group.xy;
	const uint2 texel = spot * ACROSS + quarter * 16 + uint2(quarter.y, 1 - quarter.x) * 8 + inBlock * 2;  // (a turned square: no two in one row or column)
#endif
	const float3 place = float3((texel + 1) / float2(inputW, inputH), CASCADE);
	const float4 depths = min(InputTexture.GatherRed(LinearSampler, place), ESRAMShadow.GatherRed(LinearSampler, place));
	looks[look] = float2(dot(depths, 0.25), dot(depths, depths) * 0.25);

	GroupMemoryBarrierWithGroupSync();

	const uint count = 64 / (DOTS.x * DOTS.y);
	if (look % count == 0) {
		float2 sum = 0;
		for (uint i = 0; i < count; i++)
			sum += looks[look + i];
		OutputTexture[spot] = sum / count;
	}
}
