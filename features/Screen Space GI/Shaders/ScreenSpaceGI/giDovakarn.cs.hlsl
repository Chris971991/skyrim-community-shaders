///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2021, Intel Corporation
//
// SPDX-License-Identifier: MIT
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// XeGTAO is based on GTAO/GTSO "Jimenez et al. / Practical Real-Time Strategies for Accurate Indirect Occlusion",
// https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf
//
// Implementation:  Filip Strugar (filip.strugar@intel.com), Steve Mccalla <stephen.mccalla@intel.com>         (\_/)
// Version:         (see XeGTAO.h)                                                                            (='.'=)
// Details:         https://github.com/GameTechDev/XeGTAO                                                     (")_(")
//
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// with additional edits by FiveLimbedCat/ProfJack
//
// More references:
//
// Screen Space Indirect Lighting with Visibility Bitmask
//  https://arxiv.org/abs/2301.11376
//
// Exploring Raytraced Future in Metro Exodus
//  https://developer.download.nvidia.com/video/gputechconf/gtc/2019/presentation/s9985-exploring-ray-traced-future-in-metro-exodus.pdf
//
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#include "Common/Color.hlsli"
#include "Common/FastMath.hlsli"
#include "Common/FrameBuffer.hlsli"
#include "Common/GBuffer.hlsli"
#include "Common/Math.hlsli"
#include "Common/Spherical Harmonics/SphericalHarmonics.hlsli"
#include "ScreenSpaceGI/common.hlsli"

Texture2D<float> srcWorkingDepth : register(t0);
Texture2D<float3> srcRadiance : register(t2);  // maybe half-res
Texture2D<unorm float2> srcNoise : register(t3);
Texture2D<unorm float> srcAccumFrames : register(t4);  // maybe half-res
Texture2D<float4> srcPrevY : register(t5);             // maybe half-res
Texture2D<float2> srcPrevCoCg : register(t6);          // maybe half-res
Texture2D<float2> srcNormal : register(t8);

RWTexture2D<unorm float> outAo : register(u0);
RWTexture2D<float4> outY : register(u1);
RWTexture2D<float2> outCoCg : register(u2);
RWTexture2D<half3> outPrevGeo : register(u4);

// Filled in by ScreenSpaceGI.cpp from [Perf] SsgiFarSlices and SsgiFarFrom (CardCuts.h); Community Shaders leaves the two empty
#define FarSlices pad.x
#define FarFrom pad.y

float GetDepthFade(float depth)
{
	return saturate((depth - DepthFadeRange.x) * DepthFadeScaleConst);
}

// Engine-specific screen & temporal noise loader
float2 SpatioTemporalNoise(uint2 pixCoord, uint temporalIndex)  // without TAA, temporalIndex is always 0
{
	// noise texture from https://github.com/electronicarts/fastnoise
	// 128x128x64
	uint2 noiseCoord = (pixCoord % 128) + uint2(0, (temporalIndex % 64) * 128);
	return srcNoise.Load(uint3(noiseCoord, 0));
}

// FastMath::ACos for a cosine that rounding can put a hair over one (a look straight along the line of sight): there its quick root of a number
// under zero is any number at all, and a whole direction of that dot turns light or dark. A millionth more keeps it over zero and costs nothing.
float Angle(float cosine)
{
	const float x = abs(cosine);
	const float angle = (-0.156583 * x + Math::HALF_PI) * FastMath::fastSqrtNR0(1.000001 - x);
	return cosine >= 0 ? angle : Math::PI - angle;
}

// One look at the depth: which of the slice's 32 parts it covers (hollows, light), and the light that comes from there
void LookAt(float2 tex, float3 ray, float mipLevel, float mipLevelRadiance, float3 centre, float3 viewVec, float n, const bool ahead, inout uint bitmask, inout uint bitmaskGI, inout float3 light, inout float3 way)
{
	const float SZ = srcWorkingDepth.SampleLevel(samplerPointClamp, tex, mipLevel);
	const float3 delta = ray * SZ - centre;
	const float dd = dot(delta, delta), dv = dot(delta, viewVec);
	const float rcpLength = rsqrt(dd);

	const float turn = ahead ? -Math::INV_PI : Math::INV_PI;
	const float front = saturate(Angle(dv * rcpLength) * turn + n);

	// Nothing to be seen there: it lies under the surface's own plane (less than half a part is left between the two), or so far off that
	// 300 units of thickness are less than half a part.
	[branch] if (dd > 12000.0 * 12000.0 || (ahead ? front <= 0.07 : front >= 0.93))
		return;

	float3 angles = float3(front, saturate(float2(Angle((dv - Thickness) * rsqrt(dd + Thickness * (Thickness - 2 * dv))), Angle((dv - 300) * rsqrt(dd + 300 * (300 - 2 * dv)))) * turn + n));
	angles = angles * angles * (96 - 64 * angles);  // smoothstep, of 32 parts

	// (a number plus 1.5 * 2^23 has the nearest whole one in its last bits, and a shift only takes the last five)
	const float2 wide = ahead ? angles.xx - angles.yz : angles.yz - angles.xx;
	const uint2 first = asuint((ahead ? angles.yz : angles.xx) + 12582912.0);
	const uint2 many = asuint(wide + 12582912.0);
	const uint2 bits = ((1u << (many & 31)) - 1u) << (first & 31);

	const uint validBits = bits.y & ~bitmaskGI;
	bitmask |= bits.x;
	bitmaskGI |= bits.y;

	[branch] if (validBits)
	{
		const float3 normalSample = GBuffer::DecodeNormal(srcNormal.SampleLevel(samplerPointClamp, tex, mipLevelRadiance));
		const float along = dot(normalSample, delta);
		const float facing = along * (along + dot(centre, normalSample) > 0 ? rcpLength : -rcpLength);
		[branch] if (facing > 0)
		{
			const float3 sampleLight = max(srcRadiance.SampleLevel(samplerPointClamp, tex, mipLevelRadiance), 0) * (facing * countbits(validBits));
			light += sampleLight;
			way += delta * (rcpLength * dot(sampleLight, float3(0.25, 0.5, 0.25)));
		}
	}
}

// The same sum as Community Shaders' gi.cs.hlsl with less work a sample. What is left out is worked out twice there:
// - a horizon's cosine needs two dot products and one root, no normalised vector: for a direction d and the way to the eye v (one long),
//   cos(d - v * t, v) = (d.v - t) / sqrt(d.d - 2 t d.v + t * t), for t = 0 (the front), Thickness and 300 (the backs);
// - the light's direction goes into the sum in view space: turning a sum is turning each part of it, so one turn a dot is enough;
// - the light is summed as red, green and blue, and becomes brightness and colour once;
// - both sides of a slice stand the same way off: distance, mip and offset are worked out once for the two.
void CalculateGI(uint2 dtid, float2 uv, float viewspaceZ, float3 viewspaceNormal, out float o_ao, out sh2 o_currY, out float2 o_currCoCg)
{
	const float2 frameScale = FrameDim * RcpTexDim;
	// Far off fewer slices: the radius is down to a few dots there, and with half the slices the noise is that of twice as near. Never fewer steps:
	// every step adds to what is covered, so fewer of them make the hollows lighter; fewer slices leave their mean as it is.
	const uint slices = NumSlices - uint(round(saturate((viewspaceZ - FarFrom) / (0.5 * FarFrom)) * (NumSlices - FarSlices)));
	const float rcpNumSlices = rcp((float)slices);
	const float rcpNumSteps = rcp((float)NumSteps);
	const float pixelTooCloseThreshold = 1.3;

	const float screenspaceRadius = max(MinScreenRadius, EffectRadius / (viewspaceZ * NDCToViewMul.x * RcpFrameDim.x));
	const float minS = pixelTooCloseThreshold / screenspaceRadius;

	const float2 localNoise = SpatioTemporalNoise(uint2(uv * FrameDim), FrameIndex);

	const float2 centreRay = NDCToViewMul.xy * uv + NDCToViewAdd.xy;
	const float2 centreTex = uv * frameScale;
	const float3 pixCenterPos = float3(centreRay, 1) * viewspaceZ;
	const float3 viewVec = normalize(-pixCenterPos);

	float visibility = 0;
	float3 light = 0;  // red, green, blue
	float3 way = 0;    // brightness times direction, in view space

	for (uint slice = 0; slice < slices; slice++) {
		float phi = (Math::PI * rcpNumSlices) * (slice + localNoise.x);
		float3 directionVec = 0;
		sincos(phi, directionVec.y, directionVec.x);

		const float2 omega = float2(directionVec.x, -directionVec.y) * screenspaceRadius;
		const float logLenOmega = 0.5 * log2(max(dot(omega, omega), EPSILON_LENGTH_SQ)) - 3.3;
		const float2 omegaUV = omega * RcpFrameDim;
		const float2 omegaRay = omegaUV * NDCToViewMul.xy;
		const float2 omegaTex = omegaUV * frameScale;

		// How far each side may go: to the edge of the picture, and to the radius
		const float2 rcpOmegaUV = rcp(abs(omegaUV) > 1e-12 ? omegaUV : 1e-12);
		const float2 toFar = max(-uv * rcpOmegaUV, (1 - uv) * rcpOmegaUV), toNear = max(uv * rcpOmegaUV, (uv - 1) * rcpOmegaUV);
		const float2 limits = min(AORadius, float2(min(toNear.x, toNear.y), min(toFar.x, toFar.y)));

		const float3 orthoDirectionVec = directionVec - (dot(directionVec, viewVec) * viewVec);
		const float3 axisVec = normalize(cross(orthoDirectionVec, viewVec));

		const float3 projectedNormalVec = viewspaceNormal - axisVec * dot(viewspaceNormal, axisVec);
		const float rcpProjectedNormalVecLength = rsqrt(max(dot(projectedNormalVec, projectedNormalVec), EPSILON_LENGTH_SQ));
		const float cosNorm = saturate(dot(projectedNormalVec, viewVec) * rcpProjectedNormalVecLength);
		const float n = sign(dot(orthoDirectionVec, projectedNormalVec)) * FastMath::ACos(cosNorm) * Math::INV_PI + .5;

		uint bitmask = 0;
		uint bitmaskGI = 0;
		const float stepNoise = frac(localNoise.y + slice * 0.6180339887498948482);

		[loop] for (uint step = 0; step < NumSteps; step++)
		{
			float s = (step + stepNoise) * rcpNumSteps;
			s = s * s + minS;
			const float mipLevel = clamp(log2(s) + logLenOmega, 0, 5);
			const float mipLevelRadiance = max(mipLevel, 1);

			[branch] if (s < limits.x)
				LookAt(centreTex - omegaTex * s, float3(centreRay - omegaRay * s, 1), mipLevel, mipLevelRadiance, pixCenterPos, viewVec, n, false, bitmask, bitmaskGI, light, way);
			[branch] if (s < limits.y)
				LookAt(centreTex + omegaTex * s, float3(centreRay + omegaRay * s, 1), mipLevel, mipLevelRadiance, pixCenterPos, viewVec, n, true, bitmask, bitmaskGI, light, way);
		}
		visibility += countbits(bitmask);
	}

	const float depthFade = GetDepthFade(viewspaceZ);
	visibility = saturate(visibility * (0.03125 * rcpNumSlices)) * (1 - depthFade);
	o_ao = 1 - pow(abs(1 - visibility), AOPower);

	const float share = 4 * Math::PI * 0.03125 * rcpNumSlices;
	const float3 yCoCg = Color::RGBToYCoCg(light * share);
	const float3 wayWS = mul((float3x3)FrameBuffer::CameraViewInverse, way * share);
	const sh2 one = SphericalHarmonics::Evaluate(wayWS);
	o_currY = float4(one.x * yCoCg.x, one.yzw) * (1 - depthFade);
	o_currCoCg = yCoCg.yz * GISaturation;
}

[numthreads(8, 8, 1)] void main(const uint2 dtid : SV_DispatchThreadID) {
	const float2 frameScale = FrameDim * RcpTexDim;

	uint2 pxCoord = dtid;

	float2 uv = (pxCoord + .5) * RCP_OUT_FRAME_DIM;

	float viewspaceZ = READ_DEPTH(srcWorkingDepth, pxCoord);

	float2 normalSample = FULLRES_LOAD(srcNormal, pxCoord, uv * OUT_FRAME_SCALE, samplerLinearClamp);
	float3 viewspaceNormal = GBuffer::DecodeNormal(normalSample);

	half2 encodedWorldNormal = GBuffer::EncodeNormal(ViewToWorldVector(viewspaceNormal, FrameBuffer::CameraViewInverse));
	outPrevGeo[pxCoord] = half3(viewspaceZ, encodedWorldNormal);

	// Move center pixel slightly towards camera to avoid imprecision artifacts due to depth buffer imprecision; offset depends on depth texture format used
	viewspaceZ *= 0.99920h;  // this is good for FP16 depth buffer

	float currAo = 0;
	float4 currY = 0;
	float2 currCoCg = 0;

	bool needGI = viewspaceZ > FP_Z && viewspaceZ < DepthFadeRange.y;
	if (needGI) {
		CalculateGI(
			pxCoord, uv, viewspaceZ, viewspaceNormal,
			currAo, currY, currCoCg);

#ifdef TEMPORAL_DENOISER
		float lerpFactor = rcp(srcAccumFrames[pxCoord] * 255);

		float4 prevY = srcPrevY[pxCoord];
		float2 prevCoCg = srcPrevCoCg[pxCoord];

		// Clamp history to the local color neighbourhood to prevent ghosting
		// and reduce pops when disocclusion fires (SVGF, Schied 2017).
		// 5-tap cross pattern. Skipped on saturated history: by that point
		// the temporal blend has self-stabilised via prior frames' clamps,
		// so the marginal bounding effect doesn't justify the bandwidth.
		[branch] if (lerpFactor >= 0.15)
		{
			float4 yL = srcPrevY[pxCoord + int2(-1, 0)];
			float4 yR = srcPrevY[pxCoord + int2(1, 0)];
			float4 yU = srcPrevY[pxCoord + int2(0, -1)];
			float4 yD = srcPrevY[pxCoord + int2(0, 1)];
			float2 cL = srcPrevCoCg[pxCoord + int2(-1, 0)];
			float2 cR = srcPrevCoCg[pxCoord + int2(1, 0)];
			float2 cU = srcPrevCoCg[pxCoord + int2(0, -1)];
			float2 cD = srcPrevCoCg[pxCoord + int2(0, 1)];

			float4 nMinY = min(min(min(yL, yR), min(yU, yD)), currY);
			float4 nMaxY = max(max(max(yL, yR), max(yU, yD)), currY);
			float2 nMinCoCg = min(min(min(cL, cR), min(cU, cD)), currCoCg);
			float2 nMaxCoCg = max(max(max(cL, cR), max(cU, cD)), currCoCg);

			prevY = clamp(prevY, nMinY, nMaxY);
			prevCoCg = clamp(prevCoCg, nMinCoCg, nMaxCoCg);
		}

		currY = lerp(prevY, currY, lerpFactor);
		currCoCg = lerp(prevCoCg, currCoCg, lerpFactor);
#endif
	}
	currY = filterNaN(currY);
	currCoCg = filterNaN(currCoCg);

	outAo[pxCoord] = currAo;
	outY[pxCoord] = currY;
	outCoCg[pxCoord] = currCoCg;
}