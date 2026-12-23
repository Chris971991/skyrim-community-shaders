#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): the numbers behind the light round the sun
// (Dovakarn/Sunlight.h says what it is). Our own maths. Nothing of the game or of Direct3D in here, so tools/sunlight runs exactly
// this code. The shader half is features/Look/Shaders/Sunlight/SunNumbers.hlsli; the two layouts must match.

#include "LookAir.h"

namespace DovakarnSunlight
{
	using DovakarnLook::Mix;
	using DovakarnLook::Rgb;
	using DovakarnLook::Smooth;

	/** @brief The numbers of [Look]: 1 is as built, 0 is off and costs nothing. */
	struct Tuning
	{
		float rays = 0;   // SunRays: beams past whatever stands before the sun
		float flare = 0;  // SunFlare: the glare round it and a few faint reflections in the lens
	};

	/** @brief What the sky says at this moment. */
	struct Sky
	{
		bool on = false;  // outdoors where the look runs, no map, no main menu, not under water
		DovakarnLook::Kind kind;
		DovakarnLook::Hour hour;
		Rgb sun{ 0, 0, 1 };   // the way to it: east, north, up
		Rgb sunlight{};       // its light on the land, as the weather has it
		Rgb disc{};           // the colour of the sun itself: black where a weather has none (rain, snow, fog)
		Rgb stars{};          // the same for the night: black under a closed sky
		Rgb moon{ 0, 0, 1 };  // the brighter one
		float moonlight = 0;  // how bright it is, 1: full
	};

	/** @brief The one light the beams come from, and how much of each part there is. */
	struct Source
	{
		Rgb to{ 0, 0, 1 };
		Rgb colour{ 1, 1, 1 };  // its strongest part is 1
		float rays = 0;
		float glow = 0;    // the glare round it
		float ghosts = 0;  // the reflections in the lens
		bool moon = false;

		bool Any() const { return rays > 0 || glow > 0; }
	};

	/** @brief The sun by day, the moon once the sun is well down; nothing where the weather hides both. */
	inline Source Choose(const Sky& s, const Tuning& t)
	{
		Source out;
		if (!s.on || (t.rays <= 0 && t.flare <= 0))
			return out;
		const float dry = std::clamp(1 - 0.4f * s.kind.cloudy - s.kind.rain - s.kind.snow, 0.0f, 1.0f);
		const auto most = [](const Rgb& c) { return std::max(c[0], std::max(c[1], c[2])); };

		// It fades while it goes under, and is gone 4 degrees below: the last beams come from behind the edge of the world
		const float up = Smooth(-0.07f, 0.03f, s.sun[2]);
		const float open = dry * Smooth(0.2f, 0.55f, most(s.disc)) * up;
		if (open > 0) {
			// Low, its light goes a long way through the air; at noon a short one
			const float high = Smooth(0.18f, 0.65f, s.sun[2]);
			out.to = s.sun;
			const float strongest = std::max(most(s.sunlight), 1e-3f);
			for (int i = 0; i < 3; ++i)
				out.colour[i] = Mix(s.sunlight[i] / strongest, 1, 0.10f);
			out.rays = t.rays * open * Mix(1.0f, 0.35f, high);
			out.glow = t.flare * open * Mix(1.0f, 0.8f, high);
			out.ghosts = out.glow;
			return out;
		}

		// The moon: faint and cool, only by night, no reflections in the lens
		const float night = s.hour.night * (1 - up) * dry * Smooth(0.15f, 0.5f, most(s.stars)) * std::clamp(s.moonlight, 0.0f, 1.0f) * Smooth(0.0f, 0.1f, s.moon[2]);
		if (night > 0) {
			out.to = s.moon;
			out.colour = { 0.56f, 0.74f, 1.0f };
			out.rays = t.rays * night * 0.22f;
			out.glow = t.flare * night * 0.08f;
			out.moon = true;
		}
		return out;
	}

	/** @brief How much is left of the engine's own glare, a flat blob some 25 degrees wide, while ours is there. */
	inline float EngineGlareLeft(const Tuning& t) { return 1 - 0.75f * std::clamp(t.flare, 0.0f, 1.0f); }

	/** @brief Where the camera looks: its three axes in the world, and the picture's right and upper edge as tangents. */
	struct View
	{
		Rgb right{ 1, 0, 0 }, up{ 0, 0, 1 }, ahead{ 0, 1, 0 };
		float wide = 1, high = 1;
		float nearest = 15, farthest = 353840;
		uint32_t width = 0, height = 0;
	};

	// The passes' buffer, register b0
	struct GpuSun
	{
		float at[4]{};       // where the light is in the picture (0 to 1; may lie outside); how much of all is left there; how much a new look at it counts
		float view[4]{};     // the picture's edges as tangents; 1: the clouds' cube is there; 1: beams are wanted
		float to[4]{};       // the way to the light as the camera sees it: right, up, ahead; 1: the moon
		float size[4]{};     // of the small picture, and 1 over it
		float full[4]{};     // of the whole picture, and 1 over it
		float rays[4]{};     // the light of the beams; how much the shade between them takes away
		float glow[4]{};     // the light of the glare; how much of the reflections
		float right[4]{};    // the camera's axes in the world; w: depth to distance, over
		float up[4]{};       // w: depth to distance, under
		float ahead[4]{};
		float steps[3][4]{};  // what the three passes of the blur go by, finest first
	};
	static_assert(sizeof(GpuSun) == 13 * 16);

	inline constexpr uint32_t kShare = 4;    // one dot of the small picture for so many of the whole one, each way
	inline constexpr int kTaps = 8;          // of the blur, in each of its three passes
	inline constexpr float kReach = 1.9f;    // the blur looks from a dot up to 1 - 1 / e^this of the way to the sun

	inline uint32_t Small(uint32_t a_full) { return (a_full + kShare - 1) / kShare; }

	inline float Dot(const Rgb& a, const Rgb& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

	/**
	 * @brief The buffer for one frame. Nothing to draw: at[2] is 0.
	 * @param a_seconds Since the frame before; 0 or less: the first look at this light.
	 */
	inline GpuSun Fill(const Source& s, const View& v, bool a_clouds, float a_seconds)
	{
		GpuSun g;
		if (!s.Any() || !v.width || !v.height)
			return g;
		const float x = Dot(s.to, v.right), y = Dot(s.to, v.up), z = Dot(s.to, v.ahead);
		if (z < 0.05f)
			return g;
		// Past the picture's edge the depth ends and nobody knows what stands before the sun: all of it goes out within some 9 degrees
		const float across = x / z, over = y / z;
		const float outside = std::hypot(std::max(std::abs(across) - v.wide, 0.0f), std::max(std::abs(over) - v.high, 0.0f));
		const float left = (1 - Smooth(0, 0.16f, outside * z)) * Smooth(0.05f, 0.2f, z);
		if (left <= 0)
			return g;

		g.at[0] = 0.5f + 0.5f * across / v.wide;
		g.at[1] = 0.5f - 0.5f * over / v.high;
		g.at[2] = left;
		g.at[3] = a_seconds > 0 ? 1 - std::exp(-a_seconds / 0.09f) : 1.0f;
		g.view[0] = v.wide, g.view[1] = v.high, g.view[2] = a_clouds ? 1.0f : 0.0f, g.view[3] = s.rays > 0 ? 1.0f : 0.0f;
		g.to[0] = x, g.to[1] = y, g.to[2] = z, g.to[3] = s.moon ? 1.0f : 0.0f;
		const float full[2]{ static_cast<float>(v.width), static_cast<float>(v.height) }, small[2]{ static_cast<float>(Small(v.width)), static_cast<float>(Small(v.height)) };
		for (int i = 0; i < 2; ++i)
			g.full[i] = full[i], g.full[i + 2] = 1 / full[i], g.size[i] = small[i], g.size[i + 2] = 1 / small[i];
		// Light through air goes white where there is much of it: the beams keep the sun's colour, the glare half of it
		for (int i = 0; i < 3; ++i) {
			g.rays[i] = s.colour[i] * s.rays * left * 0.42f;
			g.glow[i] = s.colour[i] * s.glow * left;
		}
		g.rays[3] = std::min(0.30f * s.rays * left, 0.6f);
		g.glow[3] = s.glow > 0 ? s.ghosts / s.glow : 0.0f;
		for (int i = 0; i < 3; ++i)
			g.right[i] = v.right[i], g.up[i] = v.up[i], g.ahead[i] = v.ahead[i];
		// distance = over / (under - depth)
		g.right[3] = v.nearest * v.farthest / (v.farthest - v.nearest);
		g.up[3] = v.farthest / (v.farthest - v.nearest);
		// Eight steps of the way, eight steps within each of them, and eight within those: 512 looks for the price of 24
		float step = kReach / static_cast<float>(kTaps * kTaps * kTaps);
		for (auto& pass : g.steps) {
			pass[0] = std::exp(-step);
			step *= static_cast<float>(kTaps);
		}
		return g;
	}
}
