#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): how hard a gust pushes cloth.
// Written by the Dovakarn team, 2026-12-23.
//
// The same shouts, explosions, wing beats, landings and dragons' wakes that lean the grass (WindSources.h, as the shader gets them)
// push cloaks and other cloth that Faster HDT-SMP moves. The weather's own wind is not in here: hdtSMP64 blows that by itself.
// Nothing of the game or of Bullet in this file, so tools/wind/cloth-test.cpp runs exactly this code.

#include "WindSources.h"

namespace DovakarnWind
{
	inline constexpr float kMostClothPush = 2.5f;   // however close and however many at once
	inline constexpr float kClothForce = 100;       // of a push of 1. hdtSMP64's own: 43 on a clear day, 77 in a storm
	inline constexpr float kMostClothSpeedUp = 6000;  // units a second, each second: what the lightest cloth may get of it (a fall is 688)
	inline constexpr float kClothLift = 0.25f;      // share of it that goes up, so a cloak opens and does not only slide aside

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

	// The force on a body of that weight. A force and not a speed, as hdtSMP64's own wind: a cloak's bones weigh 0.05 and fly, a man's
	// belly (HIMBO, 1) hardly stirs.
	inline Vec3 ClothForce(const GpuWind& a_wind, const Vec3& a_at, float a_mass, float a_strength)
	{
		const Vec3 force = ClothPush(a_wind, a_at) * (kClothForce * std::clamp(a_strength, 0.0f, 3.0f));
		const float length = Length(force), most = std::max(a_mass, 0.0f) * kMostClothSpeedUp;
		return length > most ? force * (most / length) : force;
	}
}
