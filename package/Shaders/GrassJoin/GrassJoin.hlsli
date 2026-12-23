#ifndef __GRASS_JOIN_HLSLI__
#define __GRASS_JOIN_HLSLI__

// Dovakarn (GPL-3.0, 2026-12-23): all grass of one type in one draw. See src/Dovakarn/GrassJoin.h.
//
// The game draws a grass type group by group (a quarter of a cell each), every group with a buffer of its tufts and its number for
// the table of fades. Here one draw covers all groups in view: a tuft is looked up by its place in the draw, bit for bit what the
// game's own buffer held, and everything after that is the same shader. Far off only a share of the tufts is drawn, each wider
// (Thin). The numbers are those of GrassJoinRules.h.

namespace GrassJoin
{
	Buffer<float4> Tufts : register(t110);  // four a tuft, half floats as in the game's buffer
	Buffer<uint> Runs : register(t111);     // a run of 32 tufts each: which one, and its group

	static const uint kTuftsInRun = 32;
	static const uint kRunBits = 22;
	static const float kSoft = 0.25;

	// cb7[0]: the draw's first run (uint), the square of the distance from which on tufts are left out, the least share of them that is
	// always drawn, how much wider the others get
	uint FirstRun() { return asuint(cb7[0].x); }

	// Which tuft of the draw this corner is of. The graphics card is slow at instances of a dozen corners, so 32 tufts are drawn as one:
	// a mesh that is the tuft's 32 times over. cb7[1]: tufts an instance (uint), 1 over the corners of one (0: it is a single tuft)
	uint Place(uint a_instance, uint a_corner) { return a_instance * asuint(cb7[1].x) + uint((a_corner + 0.5) * cb7[1].y); }

	// Grows the tuft out of the ground while its place among its group's (a_rank, 0 to 1) is within the share drawn at its distance, and
	// widens it for the ones that are missing. False: not there at all
	bool Thin(inout VS_INPUT input, float a_rank)
	{
		const float3 root = mul(World, float4(input.InstanceData1.xyz, 1)).xyz;
		const float share = clamp(cb7[0].y / max(dot(root, root), 1), cb7[0].z, 1);
		[flatten] if (share < 1)
		{
			const float grown = saturate((share * (1 + kSoft) - a_rank) / (share * kSoft));
			const float wide = 1 + cb7[0].w * (rsqrt(share) - 1);
			input.Position.xyz *= grown * float3(wide, wide, 1);
			return grown > 0;
		}
		return true;
	}

	// Puts the tuft into the shader's input. Returns its group, a_empty: nothing to be drawn here
	uint Take(inout VS_INPUT input, uint a_place, out bool a_empty)
	{
		const uint run = Runs[FirstRun() + a_place / kTuftsInRun];
		const uint at = ((run & ((1u << kRunBits) - 1)) * kTuftsInRun + a_place % kTuftsInRun) * 4;
		input.InstanceData1 = Tufts[at];
		input.InstanceData2 = Tufts[at + 1];
		input.InstanceData3 = Tufts[at + 2];
		input.InstanceData4 = Tufts[at + 3];
		const float rank = input.InstanceData4.z;
		input.InstanceData4.z = 0;  // as in the game's
		a_empty = !any(input.InstanceData2) && !any(input.InstanceData3);  // no turn at all: the filling at the end of a group
		[branch] if (!a_empty)
			a_empty = !Thin(input, rank);
		return run >> kRunBits;
	}
}

#endif  // __GRASS_JOIN_HLSLI__
