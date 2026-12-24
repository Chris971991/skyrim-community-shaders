// Dovakarn: a small warm point with a soft edge at every open flame and lantern too far away for the game to draw (src/Dovakarn/FarLamps.h).
// Part of the Dovakarn fork of Community Shaders (GPL-3.0). Drawn over the finished world, behind what stands in front of it.
#include "Common/FrameBuffer.hlsli"

struct Between
{
	float4 position : SV_POSITION0;
	float2 at : TEXCOORD0;               // -1 to 1 across it
	nointerpolation float3 colour : TEXCOORD1;
};

#ifdef VSHADER
cbuffer Numbers : register(b0)
{
	float Strength;  // [Look] FarLampPoints, less by daylight
	float Seconds;
	float Dot;       // how high a dot of the picture is, of the 2 the whole picture is high
	float Unused;
	float4 Fog;      // from, 1 / the way to where it is full, power, most
};

struct Point
{
	float3 at;
	float size;
	float3 colour;
	float full;                  // the distance from which on it is drawn in full
	float amount, phase, beat;   // of its flicker
	float unused;
};
StructuredBuffer<Point> Points : register(t0);

static const float Radius = 95.0;     // units, of a point of size 1: a camp fire, about 40 of it, and the glow round it
static const float LeastDots = 1.6;   // its radius on the screen is never less, or it would come and go between two dots
static const float MostHigh = 0.03;  // and never more of the 2 the picture is high (22 dots of 1440), or it is a ball

Between main(uint corner : SV_VertexID, uint number : SV_InstanceID)
{
	Between o;
	o.position = float4(0, 0, -1, 1);  // not drawn
	o.at = float2(corner & 1, corner >> 1) * 2.0 - 1.0;
	o.colour = 0;

	Point p = Points[number];
	float3 way = p.at - FrameBuffer::CameraPosAdjust.xyz;
	float distance = length(way);
	float shown = Strength * smoothstep(0.5, 1.0, distance / p.full);
	shown *= 1.0 - min(Fog.w, pow(saturate((distance - Fog.x) * Fog.y), Fog.z));
	if (shown < 0.004)
		return o;

	float wave = 0.6 * sin(Seconds * 1.7 * p.beat + p.phase) + 0.4 * sin(Seconds * 3.9 * p.beat + 2.3 * p.phase);
	shown *= 1.0 + 0.5 * p.amount * wave;

	float4 at = mul(FrameBuffer::CameraViewProj, float4(way, 1));
	if (at.w <= 1.0)
		return o;
	// In front of the lantern or the wall it hangs on, which far away is only roughly where it was
	float4 before = mul(FrameBuffer::CameraViewProj, float4(way * (1.0 - min(0.5, (40.0 + 0.004 * distance) / distance)), 1));
	at.z = before.z / before.w * at.w;

	// As big as it is, but for the two ends; smaller than a few dots it gets dimmer instead, slower than its size would have it
	float real = Radius * p.size * FrameBuffer::CameraProj[1][1] / at.w / Dot;
	float dots = clamp(real, LeastDots, MostHigh / Dot);
	shown *= min(1.0, sqrt(real / LeastDots));
	at.xy += o.at * dots * Dot * at.w * float2(FrameBuffer::CameraProj[0][0] / FrameBuffer::CameraProj[1][1], 1.0);

	o.position = at;
	o.colour = p.colour * shown;
	return o;
}
#else
float4 main(Between i) : SV_Target0
{
	float away = dot(i.at, i.at);
	if (away >= 1.0)
		discard;
	float heart = exp(-away * 16.0), halo = (1.0 - away) * (1.0 - away);
	// The flame itself is paler than its glow
	return float4(i.colour * (0.26 * halo * halo) + lerp(i.colour, dot(i.colour, float3(0.4, 0.4, 0.2)), 0.35) * (1.3 * heart), 0);
}
#endif
