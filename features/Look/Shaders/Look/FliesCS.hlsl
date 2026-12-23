// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): tells FSR which dots show something that flies:
// embers, sparks, flames, magic. The game blends those over the world and writes no motion for them, so an upscaler takes the world's motion
// there, finds nothing like them in the pictures before and leaves out most of their light ([Upscale] Flies, src/Dovakarn/Flies.h).
//
// First pass (no switch): right after the game has blended them: how much of a dot's light was not there before. Second pass (TELL): with the
// game's own mask (rain and snow) into the one the upscaler reads. AMD asks for the cover of what is blended, and never more than 0.9 of it.

cbuffer FliesConfig : register(b0)
{
	uint2 Size;   // what is drawn of the picture
	float Share;  // Flies
	float Rain;   // FliesRain: how many times its cover rain and snow count
};

#if defined(TELL)
Texture2D<float> Flies : register(t0);
Texture2D<float2> GameMask : register(t1);
RWTexture2D<float> Told : register(u0);

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= Size))
		return;
	const float2 game = GameMask[id.xy];
	Told[id.xy] = min(0.9, max(game.x * 0.1 + game.y * Rain, Flies[id.xy]));
}
#else
Texture2D<float4> Before : register(t0);
Texture2D<float4> After : register(t1);
Texture2D<float> SoFar : register(t2);  // what flew before in this picture (nothing bound: nothing did): the world's, when the first person's comes
RWTexture2D<float> Flies : register(u0);

// x: how much light came to this dot; y: which part of its light that is; z: how bright it was before
float3 Added(int2 at)
{
	at = clamp(at, 0, int2(Size) - 1);
	const float3 before = max(0, Before[at].rgb), after = max(0, After[at].rgb), added = after - before;
	const float most = max(added.r, max(added.g, added.b));
	return float3(most, saturate(most / max(max(after.r, max(after.g, after.b)), 1e-3)), max(before.r, max(before.g, before.b)));
}

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= Size))
		return;
	const float3 own = Added(id.xy);
	float flies = 0;
	[branch] if (own.y > 0.02)
	{
		// Mist and smoke lie wide and soft over leaves whose edges need the pictures before: a sheet counts only for what it has more than
		// the dots round it. It makes a dark leaf lighter and the sky beside it hardly, so only dots as bright as this one are asked, and
		// where there is none it is no speck. What glows counts whole, however wide it is
		float least = own.y;
		[unroll] for (int i = 0; i < 8; ++i)
		{
			static const int2 kRing[8] = { int2(3, 0), int2(-3, 0), int2(0, 3), int2(0, -3), int2(2, 2), int2(-2, 2), int2(2, -2), int2(-2, -2) };
			const float3 near = Added(int2(id.xy) + kRing[i]);
			if (abs(near.z - own.z) <= 0.3 * max(near.z, own.z) + 0.02)
				least = min(least, near.y);
		}
		flies = max(own.y - least, own.y * smoothstep(0.6, 1.4, own.x));
	}
	Flies[id.xy] = max(SoFar[id.xy], min(0.9, flies * Share));
}
#endif
