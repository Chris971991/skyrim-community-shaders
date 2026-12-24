#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): the file one world's far shade is read from, written by
// tools/farshade/bake.py. Apart from FarShade.cpp so the offline tests read it with the same code.
// After the head: heights (R16, all levels), trees (BC5: height over the ground, cover; all levels), sky (BC7, one level: how much
// sky a place sees as four numbers). Rows run from the south up, columns from the west.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace DovakarnFarShade
{
	struct FarMapHead
	{
		char magic[8];  // "DOVFAR01"
		float originX, originY;  // world units of the south west corner
		float unitsPerPoint;
		float heightLow, heightHigh;  // what 0 and 65535 stand for
		float treeRange;              // units a tree height of 1 stands for
		uint32_t width, height, mips;
		uint32_t treeMips;
		uint32_t skyWidth, skyHeight;
		uint32_t pad[2];

		static uint32_t RowBytes(uint32_t a_width, bool a_blocks) { return a_blocks ? (a_width + 3) / 4 * 16 : a_width * 2; }
		static uint32_t LevelBytes(uint32_t a_width, uint32_t a_height, bool a_blocks) { return RowBytes(a_width, a_blocks) * (a_blocks ? (a_height + 3) / 4 : a_height); }
		static uint32_t AllBytes(uint32_t a_width, uint32_t a_height, uint32_t a_mips, bool a_blocks)
		{
			uint32_t n = 0;
			for (uint32_t m = 0; m < a_mips; ++m)
				n += LevelBytes(std::max(1u, a_width >> m), std::max(1u, a_height >> m), a_blocks);
			return n;
		}
		uint32_t HeightBytes() const { return AllBytes(width, height, mips, false); }
		uint32_t TreeBytes() const { return AllBytes(width, height, treeMips, true); }
		uint32_t SkyBytes() const { return AllBytes(skyWidth, skyHeight, 1, true); }
		uint32_t Bytes() const { return sizeof(FarMapHead) + HeightBytes() + TreeBytes() + SkyBytes(); }

		bool Fits() const
		{
			const auto side = [](uint32_t a) { return a >= 16 && a <= 16384 && a % 4 == 0; };
			return std::memcmp(magic, "DOVFAR01", 8) == 0 && side(width) && side(height) && side(skyWidth) && side(skyHeight) && mips >= 1 && mips <= 15 && treeMips >= 1 &&
			       treeMips <= 13 && unitsPerPoint >= 16 && unitsPerPoint <= 1024 && heightHigh > heightLow && treeRange > 0;
		}
	};
	static_assert(sizeof(FarMapHead) == 64);

	// The constants of FarShadowCS.hlsl and FarShade.hlsli, and how they are filled from a map and a sun
	struct alignas(16) ShadowCB
	{
		float mapOrigin[2], mapInvSize[2];
		float heightRange[2], shadeRange[2];
		float sunXY[2];
		float tanUpper, tanLower;
		float tanSun, sinSun, point, treeRange;
		float camera[2];
		float realShadowEnd = 8000, nearReach = 2800;
		uint32_t first[2]{};
		uint32_t every = 1;
		float blend = 1;
		float landScale[2]{}, landOffset[2]{};
		float landRange[2]{};
		float strength = 1, woods = 1;
		uint32_t size[2];
		uint32_t hasLand = 0;
		float heightTop;
	};
	static_assert(sizeof(ShadowCB) == 144);

	struct alignas(16) SkyCB
	{
		float mapOrigin[2], mapInvSize[2];
		float heightRange[2];
		float treeRange, skyStrength;
		float woodStrength, heightMip;
		float openLift, darkest;
	};
	static_assert(sizeof(SkyCB) == 48);

	// What 0 and 1 stand for in the shade's texture
	inline float ShadeLow(const FarMapHead& a_head) { return a_head.heightLow - 5120; }
	inline float ShadeHigh(const FarMapHead& a_head) { return a_head.heightHigh + a_head.treeRange + 512; }

	template <class T>
	void SetPlace(T& a_data, const FarMapHead& a_head)
	{
		a_data.mapOrigin[0] = a_head.originX;
		a_data.mapOrigin[1] = a_head.originY;
		a_data.mapInvSize[0] = 1 / (a_head.width * a_head.unitsPerPoint);
		a_data.mapInvSize[1] = 1 / (a_head.height * a_head.unitsPerPoint);
		a_data.heightRange[0] = a_head.heightLow;
		a_data.heightRange[1] = a_head.heightHigh;
		a_data.treeRange = a_head.treeRange;
	}
	inline void SetMap(ShadowCB& a_data, const FarMapHead& a_head)
	{
		SetPlace(a_data, a_head);
		a_data.shadeRange[0] = ShadeLow(a_head);
		a_data.shadeRange[1] = ShadeHigh(a_head);
		a_data.point = a_head.unitsPerPoint;
		a_data.size[0] = a_head.width;
		a_data.size[1] = a_head.height;
		a_data.heightTop = a_head.heightHigh;
	}
	// a_to: the way to the sun, length 1; a_soft: degrees, half the sun's width
	inline void SetSun(ShadowCB& a_data, const float* a_to, float a_soft)
	{
		constexpr float kPi = 3.14159265f;
		const float level = std::max(std::sqrt(a_to[0] * a_to[0] + a_to[1] * a_to[1]), 1e-3f);
		const float high = std::atan2(a_to[2], level), soft = a_soft * kPi / 180;
		a_data.sunXY[0] = a_to[0] / level;
		a_data.sunXY[1] = a_to[1] / level;
		a_data.tanUpper = std::tan(std::max(high - soft, 0.02f));
		a_data.tanLower = std::tan(std::min(high + soft, kPi / 2 - 0.01f));
		a_data.tanSun = std::tan(std::min(high, kPi / 2 - 0.01f));
		a_data.sinSun = std::sin(high);
	}
	// At night the far world keeps as much of the sky's light as the near one: a_strength and a_darkest are tuned for the shade of a day, and the least that
	// Skylighting leaves a place near by at night (a_least) is far more than a_darkest. a_night: how much of night it is, 0 with FarLamps off
	inline void AtNight(float& a_strength, float& a_darkest, float a_least, float a_night)
	{
		a_strength += (std::min(a_strength, 1.0f) - a_strength) * a_night;
		a_darkest += (std::max(a_least, a_darkest) - a_darkest) * a_night;
	}
	inline void SetSky(SkyCB& a_data, const FarMapHead& a_head, float a_strength, float a_woods, float a_open, float a_darkest)
	{
		SetPlace(a_data, a_head);
		a_data.skyStrength = a_strength;
		a_data.woodStrength = a_woods;
		a_data.openLift = a_open;
		a_data.darkest = a_darkest;
		a_data.heightMip = 0;
	}
}
