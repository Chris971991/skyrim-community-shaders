// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): how much of the sun is to be seen. One dot of work
// for the whole picture. It follows what it sees within a tenth of a second, so that a twig before the sun makes the glare flicker softly.
#include "Sunlight/SunNumbers.hlsli"

Texture2D<float> Depth : register(t0);
TextureCube<float> Clouds : register(t1);
SamplerState Smooth : register(s0);

RWStructuredBuffer<float4> Seen : register(u0);  // x: how much of it

static const int kDisc = 48;
static const float kSun = 0.020;  // radians, a little more than the bright heart of Skyrim's sun

[numthreads(1, 1, 1)] void main() {
	float3 side = normalize(cross(SunTo.xyz, float3(0, 1, 0.001))), over = cross(side, SunTo.xyz);
	float seen = 0, looked = 0;
	[loop] for (int i = 0; i < kDisc; ++i)
	{
		// evenly over a disc: each next one a golden turn on
		float out_ = sqrt((i + 0.5) / kDisc) * kSun, turn = i * 2.399963;
		float3 ray = SunTo.xyz + (side * cos(turn) + over * sin(turn)) * out_;
		float2 uv = ray.xy / (ray.z * SunView.xy) * float2(0.5, -0.5) + 0.5;
		if (all(uv >= 0 && uv < 1)) {
			float clear = Depth.Load(int3(uv * SunFull.xy, 0)) >= Sun::kSky;
			if (SunView.z > 0)
				clear *= 1 - Clouds.SampleLevel(Smooth, Sun::InWorld(ray), 0);
			seen += clear, ++looked;
		}
	}
	float before = saturate(Seen[0].x);  // whatever it may hold, a number
	// Past the picture's edge there is nothing to look at: what was seen last stays while it goes out
	Seen[0] = float4(lerp(before, looked > 0 ? seen / looked : before, SunAt.w), 0, 0, 0);
}
