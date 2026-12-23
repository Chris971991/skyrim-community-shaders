// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the upscaler's last step, less of it on what is far.
// FSR and DLSS leave that step to this pass while the look is on (Look::EasesSharpening). A far crown or rock edge is as wide as a dot: the
// full step makes a hard black and white crumb of it, which sparkles as the camera moves.
//
// The step itself is AMD's published RCAS, written in vectors:
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "Look/Look.hlsli"

cbuffer SharpenConfig : register(b0)
{
	float Strength;  // near
	float Exposure;  // how bright the step thinks the picture is: it stops short of 1
	float2 Unused;
};

Texture2D<float4> Picture : register(t0);
Texture2D<float> Depth : register(t1);
RWTexture2D<float4> Sharpened : register(u0);

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
	uint2 size;
	Sharpened.GetDimensions(size.x, size.y);
	if (any(id.xy >= size))
		return;

	int3 at = int3(id.xy, 0);
	float3 own = Picture.Load(at).rgb;
	float3 up = Picture.Load(at, int2(0, -1)).rgb, left = Picture.Load(at, int2(-1, 0)).rgb;
	float3 right = Picture.Load(at, int2(1, 0)).rgb, down = Picture.Load(at, int2(0, 1)).rgb;

	// A lone speck among like dots is noise: half as much there
	const float3 kLuma = float3(0.5, 1, 0.5);
	float4 around = float4(dot(up, kLuma), dot(left, kLuma), dot(right, kLuma), dot(down, kLuma));
	float middle = dot(own, kLuma);
	float highest = max(max(max(around.x, around.y), max(around.z, around.w)), middle);
	float lowest = min(min(min(around.x, around.y), min(around.z, around.w)), middle);
	float speck = highest > lowest ? saturate(abs(dot(around, 0.25) - middle) / (highest - lowest)) : 0;

	// As much as leaves every colour between 0 and 1
	float3 least = min(min(up, left), min(right, down)), most = max(max(up, left), max(right, down));
	float3 room = max(-min(least, own) / max(4 * most, 1e-6), (1 - max(most, own) * Exposure) / (4 * least * Exposure - 4));
	float lobe = max(-0.1875, min(max(room.x, max(room.y, room.z)), 0)) * Strength * (1 - 0.5 * speck);

	lobe *= Look::Sharpness(Depth.Load(at));
	Sharpened[id.xy] = float4((lobe * (up + left + right + down) + own) / (4 * lobe + 1), 1);
}
