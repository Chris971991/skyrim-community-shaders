// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): where a deep roof with open sky close by is, out of the
// probes of Skylighting (each holds how much of the sky it sees). One number for every second probe, 0 to 1:
//   deep    even 200 units to the side hardly any sky is seen: of eight probes round it the third best is asked, so a post, a gap in the
//           wall or one open side does not count. A porch one step deep is not deep, nor is the shade of a tree
//   open    and yet, asked in the same way, 400 units out and 300 up there is plenty of it: a roof with open land round it. Over a gateway in a
//           mountain there is rock, over a wood's shade there are crowns; those stay as dark as they are
// Both grids go round and round (a probe stays where it is in the world while the camera moves), so this needs to know nothing of the camera,
// and a slab an eighth of the whole high is enough for a frame.

Texture3D<float4> Probes : register(t0);
RWTexture3D<unorm float> Deep : register(u0);

cbuffer Slab : register(b0)
{
	uint4 From;  // z: where the slab begins
};

float Seen(int3 probe)
{
	return Probes[uint3(probe) & uint3(255, 255, 127)].x / 3.5449077;  // (a probe under the open sky holds the square root of 4 pi)
}

// The three best so far, best first
void Take(inout float3 best, float seen)
{
	best = seen > best.x ? float3(seen, best.xy) : seen > best.y ? float3(best.x, seen, best.y) : seen > best.z ? float3(best.xy, seen) : best;
}

[numthreads(8, 8, 8)] void main(uint3 id : SV_DispatchThreadID) {
	static const int2 kRound[8] = { int2(5, 0), int2(4, 4), int2(0, 5), int2(-4, 4), int2(-5, 0), int2(-4, -4), int2(0, -5), int2(4, -4) };
	uint3 to = id + From.xyz;
	int3 here = int3(to * 2 + 1);

	float3 under = 0, over = 0;
	[unroll] for (int i = 0; i < 8; ++i)
	{
		Take(under, Seen(here + int3(kRound[i], 0)));
		Take(over, Seen(here + int3(kRound[i] * 2, 8)));
	}
	Deep[to] = (1 - smoothstep(0.25, 0.38, under.z)) * smoothstep(0.54, 0.66, over.z);
}
