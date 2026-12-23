#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): how hard the wind pushes cloth.
// Written by the Dovakarn team, 2026-12-23.
//
// The same shouts, explosions, wing beats, landings and dragons' wakes that lean the grass (WindSources.h, as the shader gets them)
// push cloaks and other cloth that Faster HDT-SMP moves, and so do the weather's gusts that roll over the grass, as each one passes.
// hdtSMP64 can blow the weather's wind by itself too, but one even push that carries the hem of a cloak through the legs of whoever has
// the wind behind them (20 to 44 units in front of them in a thunderstorm, 23/12/2026), so our setup turns that off and all of it is here.
// Nothing of the game or of Bullet in this file, so tools/wind/cloth-test.cpp runs exactly this code.

#include "WindSources.h"

namespace DovakarnWind
{
	inline constexpr float kMostClothPush = 2.5f;   // however close and however many at once
	inline constexpr float kClothForce = 100;       // of a push of 1. hdtSMP64's own: 43 on a clear day, 77 in a storm
	inline constexpr float kMostClothSpeedUp = 6000;  // units a second, each second: what the lightest cloth may get of it (a fall is 688)
	inline constexpr float kClothLift = 0.25f;      // share of it that goes up, so a cloak opens and does not only slide aside
	inline constexpr float kWeatherForce = 200;     // of the weather's gusts at a wind of 1, less by its square: 19 on a clear day (0.31),
													// 60 in a thunderstorm (0.55). A cloak's bone weighs 34, so that is half way up
	inline constexpr float kSteady = 0.25f;         // of that between two gusts, so a storm never lets a cloak hang as in still air
	inline constexpr float kFlutter = 0.9f;         // how hard the ripples that run through cloth pull at it, against the gust itself
	inline constexpr float kFlutterCalm = 0.25f;    // share of the ripples between two gusts
	inline constexpr float kIntoTheBody = 0.1f;     // of a push that would drive cloth into the body it hangs behind (KeepOff)
	inline constexpr float kBehindLegs = 10;        // units behind the middle of somebody where their legs begin: a cloak hangs at 16 to 27
	inline constexpr float kLegsWide = 26, kLegsHigh = 85;  // to each side, and up from the ground: past that nothing is in cloth's way
	inline constexpr float kLegsHold = 12, kLegsMost = 150;  // force for each unit cloth is too far in, and the most of it (OffTheLegs)
	inline constexpr float kLightCloth = 0.2f;      // a cloak's bones weigh 0.05; a man's belly (HIMBO, 1) belongs in front of him
	inline constexpr float kWearerReach = 110;      // units from somebody's feet to their cloth, level with the ground
	inline constexpr std::size_t kMostWearers = 64;
	inline constexpr float kLee = 0.15f;            // of the weather's gusts right behind a wall
	inline constexpr float kLeeFrom = 100, kLeeTo = 1500;  // units to the wall: nothing but the lee's share, and all of it again

	inline float Ease(float a)
	{
		a = std::clamp(a, 0.0f, 1.0f);
		return a * a * (3 - 2 * a);
	}

	// Air of one wave at a place: a fast rise at its front, then it dies away. The shader's wave (Wind.hlsli) swings back past upright
	// after that because a blade of grass does; cloth has its own joints for it.
	inline Vec3 ClothWave(const GpuSource& a_source, const Vec3& a_from)
	{
		const float range = a_source.originRange[3], age = a_source.motion[0], speed = a_source.motion[2], halfWidth = a_source.motion[3];
		const float core = a_source.shape[2];
		const Vec3 reach{ a_from.x, a_from.y, a_from.z * a_source.shape[3] };
		const float away = Length(reach);
		if (!(age > 0) || !(away < range) || !(speed > 0))
			return {};
		const float sinceFront = age - away / speed;
		const float air = sinceFront < 0 ? Ease(1 + sinceFront * speed / halfWidth) : std::exp(-6 * sinceFront);
		const Vec3 outward = reach * (1 / std::max(away, 1e-3f));
		const float along = outward.x * a_source.directionStrength[0] + outward.y * a_source.directionStrength[1] + outward.z * a_source.directionStrength[2];
		const float cone = std::max(Ease((along - a_source.shape[0]) * a_source.shape[1]), Ease(1.5f - away / core));
		const float falloff = 1 - Ease((away / range - 0.5f) * 2);
		const float flat = std::hypot(a_from.x, a_from.y) + core;
		const float strength = air * cone * falloff * a_source.directionStrength[3];
		return { (a_from.x / flat + a_source.directionStrength[0] * 0.5f) * strength, (a_from.y / flat + a_source.directionStrength[1] * 0.5f) * strength, 0 };
	}

	// Air dragged along by a flying body, as the shader's Flow
	inline Vec3 ClothFlow(const GpuSource& a_source, const Vec3& a_from)
	{
		const float alongX = a_source.directionStrength[0], alongY = a_source.directionStrength[1];
		const float halfWidth = a_source.motion[3], trailLength = a_source.motion[2];
		if (!(halfWidth > 0) || !(trailLength > 0) || !(a_source.originRange[3] > 0))
			return {};
		const float ahead = a_from.x * alongX + a_from.y * alongY;
		const float side = a_from.y * alongX - a_from.x * alongY;
		const float height = 1 - Ease(std::abs(a_from.z) / a_source.originRange[3]);
		const float across = 1 - Ease(std::abs(side) / halfWidth);
		const float trail = ahead > 0 ? 1 - Ease(ahead / halfWidth) : 1 - Ease(-ahead / trailLength);
		const float wobble = std::sin(ahead * 0.012f + a_source.motion[0] * 3) * std::clamp(-ahead / halfWidth, 0.0f, 1.0f) * 0.5f;
		const float outward = side / halfWidth * (ahead > -halfWidth ? 1.5f : 0.5f) + wobble;
		const float strength = a_source.directionStrength[3] * height * across * trail;
		return { (alongX - alongY * outward) * strength, (alongY + alongX * outward) * strength, 0 };
	}

	// What every gust in the air together pushes at a place in the world, in the grass's own measure. {} where there is none.
	inline Vec3 ClothPush(const GpuWind& a_wind, const Vec3& a_at)
	{
		if (!Finite(a_at) || !(a_wind.windOrigin[3] >= 1))
			return {};
		const std::size_t count = std::min(static_cast<std::size_t>(a_wind.windOrigin[3]), kMaxSources);
		const Vec3 fromCamera = a_at - Vec3{ a_wind.windOrigin[0], a_wind.windOrigin[1], a_wind.windOrigin[2] };
		Vec3 push;
		for (std::size_t i = 0; i < count; ++i) {
			const auto& source = a_wind.sources[i];
			const Vec3 from = fromCamera - Vec3{ source.originRange[0], source.originRange[1], source.originRange[2] };
			const Vec3 one = source.previousOriginKind[3] < 0.5f ? ClothWave(source, from) : ClothFlow(source, from);
			push.x += one.x;
			push.y += one.y;
		}
		const float length = std::hypot(push.x, push.y);
		if (!std::isfinite(length) || length < 1e-3f)
			return {};
		const float kept = std::min(length, kMostClothPush);
		return { push.x * kept / length, push.y * kept / length, kept * kClothLift };
	}

	struct NoiseAt
	{
		float value = 0, slopeX = 0, slopeY = 0;
	};

	// Wind.hlsli's Noise, number for number: the same gust has to be over the cloak and over the grass at its feet
	inline NoiseAt ClothNoise(float a_x, float a_y, std::uint32_t a_seed)
	{
		const float cellX = std::floor(a_x), cellY = std::floor(a_y);
		const float fx = a_x - cellX, fy = a_y - cellY;
		const auto x = static_cast<std::int32_t>(cellX), y = static_cast<std::int32_t>(cellY);
		float corner[4], gx[4], gy[4];
		for (int i = 0; i < 4; ++i) {  // (0,0) (1,0) (0,1) (1,1)
			const int right = i & 1, up = i >> 1;
			std::uint32_t hash = ((static_cast<std::uint32_t>(x + right) & 255u) * 0x9E3779B1u + (static_cast<std::uint32_t>(y + up) & 255u) * 0x85EBCA77u) ^ a_seed;
			hash = (hash ^ (hash >> 15)) * 0xC2B2AE3Du;
			hash ^= hash >> 13;
			gx[i] = static_cast<float>(hash & 0xFFFFu) * (2.0f / 65535) - 1;
			gy[i] = static_cast<float>(hash >> 16) * (2.0f / 65535) - 1;
			const float unit = 1 / std::sqrt(gx[i] * gx[i] + gy[i] * gy[i] + 1e-4f);
			gx[i] *= unit, gy[i] *= unit;
			corner[i] = gx[i] * (fx - right) + gy[i] * (fy - up);
		}
		const auto smooth = [](float f) { return f * f * f * (f * (f * 6 - 15) + 10); };
		const auto steep = [](float f) { return 30 * f * f * (f * (f - 2) + 1); };
		const float ux = smooth(fx), uy = smooth(fy);
		const float weight[4] = { (1 - ux) * (1 - uy), ux * (1 - uy), (1 - ux) * uy, ux * uy };
		const float k = corner[0] - corner[1] - corner[2] + corner[3];
		NoiseAt noise;
		for (int i = 0; i < 4; ++i) {
			noise.value += corner[i] * weight[i];
			noise.slopeX += gx[i] * weight[i];
			noise.slopeY += gy[i] * weight[i];
		}
		noise.slopeX += steep(fx) * (corner[1] - corner[0] + uy * k);
		noise.slopeY += steep(fy) * (corner[2] - corner[0] + ux * k);
		return noise;
	}

	// How far a place is swept by the weather's gusts, 0 to 1: the shader's Gust. From the camera, as everything in the list
	inline float ClothGust(const GpuWind& a_wind, float a_fromX, float a_fromY)
	{
		const auto &shape = a_wind.gustShape, &offset = a_wind.gustOffset;
		float value = ClothNoise(a_fromX * shape[0] + offset[0], a_fromY * shape[0] + offset[1], 0x2341316Cu).value, weight = 1;
		if (const float fine = a_wind.response[3]; fine > 0) {
			value += ClothNoise(a_fromX * shape[1] + offset[2], a_fromY * shape[1] + offset[3], 0x48013EA4u).value * fine;
			weight += fine;
		}
		return Ease((value / weight * 0.70710678f + 0.5f - shape[2]) * shape[3]);
	}

	// Whether there is anything to push with at all
	inline bool ClothBlows(const GpuWind& a_wind) { return a_wind.windOrigin[3] >= 1 || a_wind.ambient[2] > 1e-3f; }

	// The force of the weather's gusts at a place in the world: up and down as each goes by, with ripples that run through the cloth the
	// way the wind goes and pull it from side to side
	inline Vec3 ClothWeather(const GpuWind& a_wind, const Vec3& a_at)
	{
		const float strength = std::clamp(a_wind.ambient[2] / Tuning{}.strength, 0.0f, 1.0f);
		if (!Finite(a_at) || !(strength > 1e-3f))
			return {};
		const float alongX = a_wind.ambient[0], alongY = a_wind.ambient[1];
		const float fromX = a_at.x - a_wind.windOrigin[0], fromY = a_at.y - a_wind.windOrigin[1];
		const float gust = ClothGust(a_wind, fromX, fromY);
		// Ripples a quarter as big as the grass's finest gusts and carried with them (four times their offset is a whole number of
		// lattices whenever that one wraps, so they never jump). Later the lower: they run down a hanging cloak and out along a flying one
		const float ripple = 4 * a_wind.gustShape[1], lag = a_at.z * -0.7f;
		const NoiseAt flutter = ClothNoise((fromX + alongX * lag) * ripple + a_wind.gustOffset[2] * 4, (fromY + alongY * lag) * ripple + a_wind.gustOffset[3] * 4, 0x6C8E9CF5u);
		const float ripples = kFlutter * (kFlutterCalm + (1 - kFlutterCalm) * gust);
		const float ahead = kSteady + (1 - kSteady) * gust + flutter.value * ripples;
		const float aside = std::clamp(flutter.slopeX * alongY - flutter.slopeY * alongX, -1.0f, 1.0f) * 0.6f * ripples;
		const float up = gust * kClothLift + std::clamp(flutter.slopeX * alongX + flutter.slopeY * alongY, -1.0f, 1.0f) * 0.4f * ripples;
		const float force = kWeatherForce * strength * strength;
		const Vec3 push{ (alongX * ahead - alongY * aside) * force, (alongY * ahead + alongX * aside) * force, up * force };
		return Finite(push) ? push : Vec3{};
	}

	// Somebody cloth may hang on: their feet, the way their body faces (level, of length 1), how much of the weather gets to them
	struct Wearer
	{
		Vec3 at;
		float aheadX = 0, aheadY = 1;
		float open = 1;
		bool stands = false;  // on their own feet: nobody who sits, lies, swims, rides or fell has their legs under them
	};

	// Whose cloth it is: the nearest there. Hardly more than a hundred of them, so nothing cleverer than looking at each
	inline const Wearer* WhoWears(const Wearer* a_wearers, std::size_t a_count, const Vec3& a_at)
	{
		const Wearer* nearest = nullptr;
		float best = kWearerReach * kWearerReach;
		for (std::size_t i = 0; i < a_count; ++i) {
			const float x = a_at.x - a_wearers[i].at.x, y = a_at.y - a_wearers[i].at.y, up = a_at.z - a_wearers[i].at.z;
			if (const float away = x * x + y * y; away < best && up > -80 && up < 250)
				best = away, nearest = &a_wearers[i];
		}
		return nearest;
	}

	// Cloaks hang down the back, so wind from behind has a body in its way: what would push cloth forward presses it to the back
	// and goes round to the sides. Without this a gust drove the hem through the legs, to 3.7 times its length (23/12/2026):
	// hdtSMP64 holds cloth off a body only as hard as its own small wind needs
	inline Vec3 KeepOff(const Vec3& a_force, const Wearer& a_wearer)
	{
		const float ahead = a_force.x * a_wearer.aheadX + a_force.y * a_wearer.aheadY;
		if (!(ahead > 0))
			return a_force;
		const float less = ahead * (1 - kIntoTheBody);
		return { a_force.x - a_wearer.aheadX * less, a_force.y - a_wearer.aheadY * less, a_force.z };
	}

	// What holds a cloak behind the legs, wind or none: hdtSMP64 lets thin cloth slip through them in a turn, a step back or a gust, and
	// then it stays in front. Nothing where cloth belongs, more the further in it is, so it slides back and never jumps
	inline Vec3 OffTheLegs(const Vec3& a_at, float a_mass, const Wearer& a_wearer)
	{
		if (!a_wearer.stands || !(a_mass <= kLightCloth))
			return {};
		const float x = a_at.x - a_wearer.at.x, y = a_at.y - a_wearer.at.y, height = a_at.z - a_wearer.at.z;
		const float in = x * a_wearer.aheadX + y * a_wearer.aheadY + kBehindLegs, aside = std::abs(y * a_wearer.aheadX - x * a_wearer.aheadY);
		if (!(in > 0))
			return {};
		const float hold = std::min(in * kLegsHold, kLegsMost) * Ease((kLegsWide - aside) / 8) * Ease((kLegsHigh - height) / 15);
		return std::isfinite(hold) ? Vec3{ -a_wearer.aheadX * hold, -a_wearer.aheadY * hold, 0 } : Vec3{};
	}

	// How much of the weather is left behind something that far upwind, 1 where nothing is
	inline float OpenTo(float a_wall) { return kLee + (1 - kLee) * Ease((a_wall - kLeeFrom) / (kLeeTo - kLeeFrom)); }

	// The force on a body of that weight. A force and not a speed, as hdtSMP64's own wind: a cloak's bones weigh 0.05 and fly, a man's
	// belly (HIMBO, 1) hardly stirs.
	inline Vec3 ClothForce(const GpuWind& a_wind, const Vec3& a_at, float a_mass, float a_strength, const Wearer* a_wearer = nullptr)
	{
		const Vec3 gusts = ClothPush(a_wind, a_at) * kClothForce, weather = ClothWeather(a_wind, a_at) * (a_wearer ? a_wearer->open : 1);
		Vec3 force = Vec3{ gusts.x + weather.x, gusts.y + weather.y, gusts.z + weather.z } * std::clamp(a_strength, 0.0f, 3.0f);
		if (a_wearer && a_strength > 0) {
			force = KeepOff(force, *a_wearer);
			const Vec3 hold = OffTheLegs(a_at, a_mass, *a_wearer);
			force.x += hold.x, force.y += hold.y;
		}
		const float length = Length(force), most = std::max(a_mass, 0.0f) * kMostClothSpeedUp;
		return length > most ? force * (most / length) : force;
	}
}
