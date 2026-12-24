#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): what the shaders of the look
// (Features/Look.h) are told, worked out from the game's own weather. Our own maths from textbook formulas: light through
// air thins out by a fixed share a unit (Beer-Lambert), air thins out upwards by a fixed share a unit, and a low sun lights
// the air in front of it (Henyey-Greenstein).
//
// Nothing of the game or of Direct3D in here, so tools/look/look-test.cpp and look-picture.cpp run exactly this code. The
// shader half is features/Look/Shaders/Look/Look.hlsli; the two layouts must match.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>

namespace DovakarnLook
{
	// The server shows a player others up to about here (170 m). Nearer than this the haze is the game's own, to the bit:
	// nobody sees anybody better or worse than before
	inline constexpr float kStart = 12000;

	using Rgb = std::array<float, 3>;

	inline float Mix(float a, float b, float t) { return a + (b - a) * t; }
	inline Rgb Mix(const Rgb& a, const Rgb& b, float t) { return { Mix(a[0], b[0], t), Mix(a[1], b[1], t), Mix(a[2], b[2], t) }; }
	inline float Smooth(float from, float to, float x)
	{
		const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
		return t * t * (3 - 2 * t);
	}
	inline float Light(const Rgb& c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

	/** @brief The numbers of [Look], one for each part; 1 is as built, 0 is that part as it was. */
	struct Tuning
	{
		float curve = 1;       // the day grade: a soft top, fuller colours
		float night = 1;       // moonlit things blue
		float moon = 1.5f;     // how strong the moon's light is on everything, 1 as the game has it; what lies in its shadow has nightSky
		float nightSky = 1.7f; // how strong the night sky's own light is, 1 as the game has it: what the moon does not reach is dim, not black
		float land = 1;        // less sun on everything under a sky that stays as bright
		float shade = 1;       // shade at noon is dim, not black
		float deepShade = 1;   // and how much of the sky's light finds its way in where none of it is seen
		float fogLight = 1;    // under a white fog the light comes from everywhere
		float air = 1;         // 0: the game's own fog everywhere
		float airThick = 1;    // how thick against ours
		float airHeight = 1;   // how far up it reaches
		float airReach = 1;    // how far the haze of the Reach stays down in its valleys
		float sunGlow = 1;     // the light of a low sun in it
		float farLeaves = 1;   // light through far leaves
		float farSharpen = 1;  // 0: far things sharpened as near ones
		float farSnow = 1;     // a softer edge of the snow on far rock
		float grass = 1;       // grass by day: shade at its foot, no white tips
		float sky = 1;         // the sky's own dither back to one step of the picture
		float clouds = 1;      // our own clouds lit from where the sun is; 0: grey
		float mist = 1;        // the mist round far mountains keeps its own light
		float farWater = 1;    // far water seen from above is dark, as near water is; 0: a mirror of the sky from every side
		float grade = 0;       // contrast and colour taken out of what is far; not needed on top of the air
		float field = 1;       // how far one stretch of grass differs from the next (Shaders/GrassField); the kind of it, its height, one to spare
		float fieldKind = 1, fieldTall = 1, fieldSpare = 0;
		float flame = 1;       // fire and what it lights stay orange when they are bright
		float dayFire = 1;     // lamps and fires out of doors give way to daylight
		float dayFireGlow = 0.35f;   // ... the strongest is this bright in full sun; a plain torch by night is 1 and a bit
		float dayFireReach = 130;    // ... and reaches this far, in units: an arm's length or two
		float dayFireShade = 0.2f;   // ... but not where so little of the sky is seen, or less: there it is dark, and they keep all of their light
		float dayFireRound = 1;      // ... and the sky round one that sees little of it itself counts as well: a stall's roof is no arch
		float eye = 0;         // by day a view that is dark all over is seen brighter, as an eye that has been in a wood for a minute sees it: the most light it gains
		float eyeFrom = 0.12f; // ... where that starts: how light the whole view is, as the game's own eye sees it (1 is white)
		float eyeFull = 0.05f; // ... and where it has all of it
		float eyeShow = 0;     // 1: the picture's left edge shows that number (a check)
	};

	/** @brief The game's fog: nothing up to `from`, then a power curve to `to`, never more than `most`. */
	struct Fog
	{
		float from = 0, to = 0, power = 1, most = 1;  // (near and far are words Windows took for itself)
		Rgb nearColour{}, farColour{};

		/** @brief How much of a thing is hidden at a distance, as the game's shaders work it out. */
		float Hidden(float distance) const
		{
			if (to == from)
				return 0;
			const float scale = 1 / (to - from);
			return std::min(most, std::pow(std::clamp(distance * scale - from * scale, 0.0f, 1.0f), power));
		}
		Rgb Colour(float hidden) const { return Mix(nearColour, farColour, hidden); }
	};

	/** @brief How much of a weather is what, from its own flags; the last weather and the coming one mixed by how far the change is. */
	struct Kind
	{
		float cloudy = 0, rain = 0, snow = 0;
		float reach = 0;  // clear or cloudy over the Reach, which has weathers of its own (ReachWeather)
	};

	/** @brief The dry weathers of Skyrim.esm that only the Reach has: SkyrimClearRE and SkyrimCloudyRE, each with its second one. */
	inline constexpr bool ReachWeather(std::uint32_t number)
	{
		return number == 0x10A237 || number == 0x10A23A || number == 0x10E1EA || number == 0x10E1E9;
	}

	/** @brief What the time of day is, each 0 to 1 and all four together 1. */
	struct Hour
	{
		float dawn = 0, day = 1, dusk = 0, night = 0;
	};

	/** @brief Skyrim's own four times: night, then dawn's colours half way through the sunrise, day after it, and the same at dusk. */
	inline Hour HourOf(float hour, float riseFrom, float riseTo, float setFrom, float setTo)
	{
		Hour h{ 0, 0, 0, 0 };
		const float rise = (riseFrom + riseTo) / 2, set = (setFrom + setTo) / 2;
		if (hour >= riseFrom && hour < rise)
			h.dawn = Smooth(riseFrom, rise, hour), h.night = 1 - h.dawn;
		else if (hour >= rise && hour < riseTo)
			h.day = Smooth(rise, riseTo, hour), h.dawn = 1 - h.day;
		else if (hour >= riseTo && hour < setFrom)
			h.day = 1;
		else if (hour >= setFrom && hour < set)
			h.dusk = Smooth(setFrom, set, hour), h.day = 1 - h.dusk;
		else if (hour >= set && hour < setTo)
			h.night = Smooth(set, setTo, hour), h.dusk = 1 - h.night;
		else
			h.night = 1;
		return h;
	}

	/** @brief Everything about this moment the look needs. Colours as the weather gives them, 0 to 1. */
	struct Moment
	{
		bool grade = false;  // outdoors in Skyrim, on Solstheim or in the Forgotten Vale, with no map, load screen or main menu open
		bool air = false;    // the same, and the sky is drawn
		Fog fog;             // the game's own, before we change it
		Rgb horizon{}, skyLower{}, sunlight{}, ambient{};
		Rgb sun{ 0, 0, 1 };  // where it is, a unit long
		Kind kind;
		Hour hour;
		float cameraHeight = 0;               // the world's z of the camera
		float cameraNear = 15, cameraFar = 353840;
		bool flames = false;  // anywhere in the world, indoors too, with no map, load screen or main menu open
		float sunUp = 0;      // how much of day it is (Hour::day) under any world's sky, 0 indoors; `sunlight` is that sky's then
		float daylight = 0;   // what a fire stands against under that sky (Daylight below), whatever menu is open
	};

	// The shader's buffer, register b13
	struct GpuLook
	{
		float grade[4]{ 0, 1, 1, 1 };       // how much (0: today's picture), colour, where the soft top starts, 1 / the square of the light that comes out white
		float mist[4]{ 0, 1, 0, 0 };        // how much of ours the mist round far mountains has, its share of the haze, its light on top; w: how much light shade gets at noon
		float airRate[4]{ 0, 0, 0, kStart };  // thickness a unit for red, green, blue at the camera's height; where it starts
		float airShape[4]{};                // 1 / the height over which it thins, how far it may thicken downwards, 1: on, g of the sun's glow
		float airDeep[4]{ 0, 0, 0, 1 };     // the air's colour while there is little of it; the units over which it gathers
		float airColour[4]{};               // what the air ends in; w: how far moonlit things turn blue
		float glow[4]{};                    // the sun's light in it; w: how much of our own clouds' light
		float sun[4]{ 0, 0, 1, 0 };         // where the sun is; w: how much of far contrast and colour is taken out
		float fog[4]{};                     // the game's own fog numbers and colours (what the shaders get as theirs is ours)
		float fogNear[4]{};                 // w: what it hides at the start
		float fogFar[4]{ 0, 0, 0, 1 };      // w: how much brighter the open sky is than the light it gives the land
		float sharpen[4]{};                 // device depth where it starts to ease off, 1 / the depth from there to where it is done, share left, 1: on
		float parts[4]{};                   // light through far leaves, the edge of far snow, the sky's dither, grass
		float field[4]{};                   // Tuning::field and what follows it, at any hour and in any place: a field must not jump
		float fire[4]{};                    // how far fire keeps its colour, device depth where that starts to fade, 1 / the depth from there to where it is gone, 1: the sun is up
		float eye[4]{ 0, 0, 1, 0 };         // the most light a view that is dark all over gains, how light it is where that starts, 1 / the way to where it has all of it, 1: show it
	};
	static_assert(sizeof(GpuLook) == 16 * 16);

	/** @brief Our air at the camera's height, per unit, for red, green and blue. */
	inline Rgb Rate(const Moment& m, const Tuning& t)
	{
		// A clear noon. Blue goes first, red last: that is what makes each range of hills bluer than the one before it
		constexpr float kClear = 2.8e-5f;  // as Chris liked it in the game, 23/12/2026
		constexpr Rgb kColours{ 0.84f, 1.0f, 1.12f };
		const float wet = std::clamp(m.kind.rain + m.kind.snow, 0.0f, 1.0f);
		const float hour = 1.15f * m.hour.dawn + 1.0f * m.hour.day + 1.1f * m.hour.dusk + 1.0f * m.hour.night;
		const float weather = (1 + 0.15f * m.kind.cloudy + 0.4f * m.kind.rain + 0.7f * m.kind.snow);
		// Rain and snow are drops and flakes, far bigger than light's waves: they hide every colour alike
		Rgb rate{};
		for (int i = 0; i < 3; ++i)
			rate[i] = kClear * hour * weather * t.airThick * Mix(kColours[i], 1, wet);
		return rate;
	}

	/** @brief Over how many units upwards the air gets e times thinner. */
	inline float HeightScale(const Moment& m, const Tuning& t)
	{
		const float wet = std::clamp(m.kind.rain + m.kind.snow, 0.0f, 1.0f);
		const float clear = 6500 * m.hour.dawn + 7000 * m.hour.day + 7000 * m.hour.dusk + 7000 * m.hour.night;
		return std::max(500.0f, Mix(clear, 14000, wet) * std::max(t.airHeight, 0.05f));
	}

	/** @brief How many times e the air is thinner round the camera than on the plains: 0 in the valleys and on the plains, more on the high peaks. */
	inline float Thinner(float cameraHeight, float scale)
	{
		constexpr float kPlains = 10000;  // up to here it is the same for everyone, whatever hill they stand on
		return std::max(cameraHeight - kPlains, 0.0f) / scale;
	}

	/** @brief The same over the Reach: its haze lies in the valleys, 4,000 units and more under the plains' own height, and whoever stands on its heights looks
	 * over it at mountains still dark with rock and trees. The other high holds are plains themselves and keep theirs. */
	inline float ThinnerOverTheReach(float cameraHeight, float scale)
	{
		constexpr float kValleys = -4000;  // half of the land within 40,000 units lies lower
		return std::max(cameraHeight - kValleys, 0.0f) / scale;
	}

	/** @brief What the air ends in: the sky just above the horizon, which is mostly the horizon's own colour. Under a closed sky of rain or snow
	 * a mountain stands before cloud, greyer and darker than the strip of light over the horizon, and must not shine in front of it. */
	inline Rgb AirColour(const Moment& m)
	{
		Rgb colour = Mix(m.horizon, m.skyLower, 0.12f);
		const float wet = std::clamp(m.kind.rain + m.kind.snow, 0.0f, 1.0f), grey = Light(colour);
		for (float& c : colour)
			c = Mix(c, grey, 0.5f * wet) * (1 - 0.2f * wet);
		return colour;
	}

	/** @brief The share of light that comes through our air alone for each colour, along a ray from the camera. The shader's own sum (Look.hlsli). */
	inline Rgb Clear(const GpuLook& g, float distance, float up = 0)
	{
		const float beyond = distance - g.airRate[3];
		if (g.airShape[2] <= 0 || beyond <= 0)
			return { 1, 1, 1 };
		const float climb = std::max(up * g.airShape[0], -g.airShape[1] / distance);
		const float x = climb * beyond;
		const float shape = std::abs(x) < 1e-3f ? 1 - 0.5f * x : (1 - std::exp(-x)) / x;
		const float way = beyond * beyond / (beyond + g.airDeep[3]) * std::exp(-climb * g.airRate[3]) * shape;
		return { std::exp(-g.airRate[0] * way), std::exp(-g.airRate[1] * way), std::exp(-g.airRate[2] * way) };
	}

	/** @brief How much the game's own fog hides at a distance, from the numbers the shader has. */
	inline float GameHidden(const GpuLook& g, float distance)
	{
		return std::min(g.fog[3], std::pow(std::clamp(distance * g.fog[1] - g.fog[0], 0.0f, 1.0f), g.fog[2]));
	}

	/** @brief The share of light the game's own fog leaves between our air's start and a distance. */
	inline float GameLeaves(const GpuLook& g, float distance)
	{
		return g.airShape[2] <= 0 || distance <= g.airRate[3] ? 1.0f : std::clamp((1 - GameHidden(g, distance)) / std::max(1 - g.fogNear[3], 1e-3f), 0.0f, 1.0f);
	}

	/** @brief What is left of a thing's light at a distance: ours, and never clearer than the game's own weather. */
	inline Rgb Through(const GpuLook& g, float distance, float up = 0)
	{
		const Rgb ours = Clear(g, distance, up);
		const float game = GameLeaves(g, distance);
		return { std::min(ours[0], game), std::min(ours[1], game), std::min(ours[2], game) };
	}

	/** @brief The light that comes instead, without the sun's glow: our air's colour, deep while there is little of it and the horizon's where
	 * it hides everything; and where the game's own fog is the thicker one, that fog's colour for what it takes more. */
	inline Rgb Added(const GpuLook& g, float distance, float up = 0)
	{
		const Rgb ours = Clear(g, distance, up);
		const float game = GameLeaves(g, distance), hidden = GameHidden(g, distance);
		const float full = (1 - ours[1]) * (1 - ours[1]), open = Smooth(0, 0.4f, game);
		Rgb out{};
		for (int i = 0; i < 3; ++i) {
			const float theirs = Mix(g.fogNear[i], g.fogFar[i], hidden + g.fogNear[3] - hidden * g.fogNear[3]);
			out[i] = (1 - ours[i]) * Mix(theirs, Mix(g.airDeep[i], g.airColour[i], full), open) + std::max(ours[i] - game, 0.0f) * theirs;
		}
		return out;
	}

	inline void FillAir(GpuLook& g, const Moment& m, const Tuning& t)
	{
		if (!m.air || t.air <= 0 || m.fog.to == m.fog.from)
			return;
		const float scale = HeightScale(m, t), plains = Thinner(m.cameraHeight, scale);
		const float thinner = Mix(plains, ThinnerOverTheReach(m.cameraHeight, scale), std::clamp(t.airReach, 0.0f, 1.0f) * m.kind.reach);
		const Rgb rate = Rate(m, t), colour = AirColour(m);
		// A thin veil of air is lit from all round and is deeper than the horizon, which is air without end: a far slope goes dark and blue
		// before it goes pale. With the sun low the air close by lies in shadow and has the blue of the sky above, which the weather's own near
		// fog colour says best; only behind it all comes the glow of the horizon. Rain and snow have less of either
		constexpr Rgb kDeep{ 0.56f, 0.74f, 0.83f };
		const float wet = std::clamp(m.kind.rain + m.kind.snow, 0.0f, 1.0f);
		const float deep = (m.hour.day + 0.5f * m.hour.night) * Mix(1, 0.35f, wet), shadowed = (m.hour.dawn + m.hour.dusk) * Mix(1, 0.35f, wet);
		const float asBright = std::clamp(0.6f * Light(colour) / std::max(Light(m.fog.nearColour), 1e-3f), 0.2f, 3.0f);
		for (int i = 0; i < 3; ++i) {
			g.airRate[i] = rate[i] * std::exp(-thinner) * std::min(t.air, 1.0f);
			g.airColour[i] = colour[i];
			g.airDeep[i] = Mix(colour[i] * Mix(1, kDeep[i], deep) * (1 - 0.25f * shadowed), std::min(asBright * m.fog.nearColour[i], 1.0f), 0.45f * shadowed);
		}
		g.airDeep[3] = Mix(13000, 8000, wet);
		g.airShape[0] = 1 / scale;
		g.airShape[1] = 0.2f + thinner;  // from a peak the valleys lie in all of the air there is, a little more than on the plains
		g.airShape[2] = 1;
		g.airShape[3] = 0.72f;

		// The glow: strongest with the sun low, none with it down or behind rain and snow
		const float low = m.hour.dawn * 0.8f + m.hour.dusk + m.hour.day * Mix(0.35f, 0.10f, Smooth(0.15f, 0.6f, m.sun[2]));
		const float up = Smooth(-0.12f, 0.02f, m.sun[2]);
		const float open = std::clamp(1 - 0.4f * m.kind.cloudy - m.kind.rain - m.kind.snow, 0.0f, 1.0f);
		for (int i = 0; i < 3; ++i) {
			g.glow[i] = m.sunlight[i] * 1.6f * low * up * open * t.sunGlow;
			g.sun[i] = m.sun[i];
		}
		g.sun[3] = std::clamp(t.grade, 0.0f, 1.0f);

		// The mist round the mountains hangs high, where our air is thin, and is a cloud itself: with the haze of a level look it drowns in blue while
		// the rock behind it stands clear. It is given the air it really hangs in, half of it, and by day light enough to stay a cloud
		g.mist[0] = std::clamp(t.mist, 0.0f, 1.0f);
		g.mist[1] = 0.5f;
		g.mist[2] = 0.25f * (1 - m.hour.night);

		// The same sums as the game's own code, in the same order, for the same bits
		const float over = 1.0f / (m.fog.to - m.fog.from);
		g.fog[0] = over * m.fog.from;
		g.fog[1] = over;
		g.fog[2] = m.fog.power;
		g.fog[3] = m.fog.most;
		std::copy(m.fog.nearColour.begin(), m.fog.nearColour.end(), g.fogNear);
		std::copy(m.fog.farColour.begin(), m.fog.farColour.end(), g.fogFar);
		g.fogNear[3] = m.fog.Hidden(kStart);
	}

	/** @brief How much of the sun's light the land gets and how much of the sky's, 1 as the game has it, and how far the sky's has a white fog's colour. */
	struct LandLight
	{
		float sun = 1, sky = 1, inFog = 0;
		Rgb fogTint{ 1, 1, 1 };  // the fog's colour over its brightness

		bool SkyAsItIs() const { return sky == 1 && inFog == 0; }
		/** @brief One colour of the sky's light as the land gets it. In a white fog it keeps its brightness and has the fog's colour. */
		Rgb Sky(const Rgb& c) const
		{
			const float bright = Light(c);
			return { Mix(c[0], bright * fogTint[0], inFog) * sky, Mix(c[1], bright * fogTint[1], inFog) * sky, Mix(c[2], bright * fogTint[2], inFog) * sky };
		}
	};

	/**
	 * @brief A fog that hides everything close by and is white is lit through and through, and lights what stands in it from every side.
	 *
	 * The game's fog weathers have the light of a storm (a quarter of white) under a fog of nearly three: the land lay black in it. What stands in such a
	 * fog has it on every side, so its light is the fog's own, a little less for the ground below: snow then ends as bright as the fog, never brighter. A thick dark fog,
	 * a storm's, has the light it should have, and so has one whose own light is bright already.
	 *
	 * And it has the fog's colour: the weather's own light is a blue sky's, twice as blue as red, and made a white birch violet in front of a white fog.
	 */
	inline float WhiteFog(const Moment& m)
	{
		return Smooth(0.42f, 0.65f, Light(m.fog.farColour)) * Smooth(0.5f, 0.9f, m.fog.Hidden(15000)) * (1 - m.hour.night);
	}
	inline float FogLight(const Moment& m, const Tuning& t)
	{
		const float needs = std::clamp(0.9f * Light(m.fog.farColour) / std::max(Light(m.ambient), 0.05f), 1.0f, 3.0f);
		return Mix(1, needs, std::clamp(t.fogLight, 0.0f, 1.5f) * WhiteFog(m));
	}

	/**
	 * @brief The land stands darker under its sky where the sun is on it, and what stands against the light keeps its drawing.
	 *
	 * The game lights both so that a meadow is as bright as the clouds over it. This is a share of the game's own two lights (the shaders know
	 * nothing of it), so water, smoke, people and shadows follow by themselves. By day only the sun is taken down: what stands against the
	 * light keeps all of the sky's and a wall beside a torch all of the torch's. Under rain clouds there is little to do. The moon's light goes the
	 * other way: what it falls on stands out from the dark round it. In that dark the night sky's own light is stronger than the game's, so that
	 * one sees the ground one walks on: a mountain's moon shadow covers a whole valley for hours, and it was as good as black there.
	 */
	inline LandLight Land(const Moment& m, const Tuning& t)
	{
		if (!m.grade)
			return {};
		const float bright = Smooth(0.35f, 0.8f, Light(m.sunlight)), low = m.hour.dawn + m.hour.dusk, much = std::clamp(t.land, 0.0f, 1.5f);
		LandLight left{ (1 - much * (0.33f * m.hour.day * Mix(0.3f, 1, bright) + 0.10f * low)) * Mix(1, std::clamp(t.moon, 0.0f, 3.0f), m.hour.night),
			(1 - much * 0.10f * low) * Mix(1, std::clamp(t.nightSky, 0.5f, 4.0f), m.hour.night) * FogLight(m, t), std::clamp(t.fogLight, 0.0f, 1.0f) * WhiteFog(m) };
		if (left.inFog > 0)
			for (int i = 0; i < 3; ++i)
				left.fogTint[i] = m.fog.farColour[i] / Light(m.fog.farColour);
		return left;
	}

	/** @brief How much of noon there is for the shade: all of it for most of the day, nothing left when the sun gets low, whose own shade is right. */
	inline float NoonShade(const Moment& m, const Tuning& t)
	{
		return m.grade ? std::clamp(t.shade, 0.0f, 2.0f) * Smooth(0.88f, 1, m.hour.day) : 0;
	}

	/**
	 * @brief How much of the least daylight (LeastSkyLight) counts now: all of it from dawn to dusk, half at night. A roof lets in the same share of the
	 * sky at any hour; the sky itself grows dark. (Until 24/12/2026 it went with NoonShade, and Riverwood was black under its trees at 7 and at 18.)
	 */
	inline float SkyShade(const Moment& m, const Tuning& t)
	{
		return m.grade ? std::clamp(t.shade, 0.0f, 1.0f) * (1 - 0.5f * m.hour.night) : 0;
	}

	/** @brief The least of the sky's light a place gets that sees nothing of it (Skylighting's own number): light finds its way in under every arch and roof. */
	inline float LeastSkyLight(float asSet, float skyShade, float deepShade)
	{
		return Mix(asSet, std::max(asSet, 0.15f + 0.2f * std::clamp(deepShade, 0.0f, 2.0f)), skyShade);
	}

	/** @brief How much of the day grade there is now: all of it on a bright day, less under rain clouds, none at dawn, dusk and night. */
	inline float DayGrade(const Moment& m, const Tuning& t)
	{
		if (!m.grade)
			return 0;
		const float bright = Smooth(0.35f, 0.8f, Light(m.sunlight));
		return std::clamp(t.curve, 0.0f, 1.5f) * m.hour.day * Mix(0.15f, 1, bright);
	}

	inline void FillGrade(GpuLook& g, const Moment& m, const Tuning& t)
	{
		const float day = DayGrade(m, t);
		if (day <= 0)
			return;
		g.grade[0] = day;
		g.grade[1] = Mix(1, 1.20f, day);
		const float knee = Mix(1, 0.75f, std::min(day, 1.0f)), white = Mix(1, 1.9f, std::min(day, 1.0f));
		// The light that comes out white, counted in widths of the soft part above the knee
		const float over = (white - knee) / std::max(1 - knee, 1e-3f);
		g.grade[2] = knee;
		g.grade[3] = 1 / (over * over);
	}

	inline void FillSharpen(GpuLook& g, const Moment& m, const Tuning& t)
	{
		if (!m.grade || t.farSharpen <= 0 || m.cameraFar <= m.cameraNear)
			return;
		const auto depth = [&](float units) { return m.cameraFar / (m.cameraFar - m.cameraNear) * (1 - m.cameraNear / units); };
		const float from = depth(3000), to = depth(kStart);
		g.sharpen[0] = from;
		g.sharpen[1] = 1 / (to - from);
		g.sharpen[2] = Mix(1, 1.0f / 3, std::min(t.farSharpen, 1.0f));
		g.sharpen[3] = 1;
	}

	inline void FillFire(GpuLook& g, const Moment& m, const Tuning& t)
	{
		if (!m.flames || m.cameraFar <= m.cameraNear)
			return;
		// A town square and the houses round it, for the light in the shade at noon too; the far land at dusk has the sky's colour in front of it
		const auto depth = [&](float units) { return m.cameraFar / (m.cameraFar - m.cameraNear) * (1 - m.cameraNear / units); };
		const float from = depth(9000), to = depth(14000);
		g.fire[1] = from;
		g.fire[2] = 1 / (to - from);
		if (t.flame <= 0)
			return;
		// The sun goes down half way through the sunset, when nothing is left of day. A low one is as orange as a fire: what stands in its light, snow
		// before all, must not change, so nothing does until it is down. By day it is white, and a fire can be told from it
		const float sun = Smooth(0, 0.5f, m.sunUp) * Smooth(0.03f, 0.15f, Light(m.sunlight));
		const float low = 1 - Smooth(0.72f, 0.82f, m.sunlight[1] / std::max(m.sunlight[0], 1e-4f));
		g.fire[0] = std::min(t.flame, 1.0f) * (1 - sun * low);
		g.fire[3] = sun;
	}

	/**
	 * @brief How much daylight a fire out of doors stands against: 1 in full sun, a little more than half of it under rain, storm and fog, 0 by night.
	 * Nothing either under a sky that never has a sun (the Soul Cairn, a cave with a sky of its own): it is as dark there at noon.
	 */
	inline float Daylight(float sunUp, const Rgb& sunlight)
	{
		const float light = Light(sunlight);  // clear skies have 0.8 and more, closed ones 0.4
		return std::clamp(sunUp, 0.0f, 1.0f) * Smooth(0.2f, 0.4f, light) * Mix(0.55f, 1, Smooth(0.35f, 0.8f, light));
	}

	/** @brief What is left of a lamp's light: shares of its strength and of how far it reaches. */
	struct LampLeft
	{
		float strength = 1, reach = 1;
	};

	/**
	 * @brief Lamps and fires by day. Their lights are made for the night; at noon the same light would paint a whole yard orange.
	 *
	 * An eye that is used to daylight sees next to nothing of a fire's light on a wall in the sun, and all of it in a dark arch. So what counts is how
	 * many times stronger than a glow by day it is: a forge comes down much further than a torch, and both end up as that glow, close round the flames.
	 * No light is switched, none ever gets brighter, and a stronger one stays the stronger one.
	 * @param strength As the game has it: its fade times the strongest of its three colours.
	 * @param reach In units.
	 * @param sky The share of the open sky that is seen from where it burns and round it (SkyLook).
	 */
	inline LampLeft LampByDay(float strength, float reach, float sky, float daylight, const Tuning& t)
	{
		constexpr float kOpen = 0.6f;  // a lamp on an open wall sees half of the sky (SkyLook::kEnough)
		const float day = std::clamp(t.dayFire, 0.0f, 1.0f) * daylight * Smooth(t.dayFireShade, std::max(kOpen, t.dayFireShade + 0.1f), sky);
		if (day <= 0)
			return {};
		return { 1 / (1 + day * std::max(strength, 0.0f) / std::max(t.dayFireGlow, 0.01f)), 1 / (1 + day * std::max(reach, 0.0f) / std::max(t.dayFireReach, 1.0f)) };
	}

	/** @brief The directions a lamp looks for the sky in: spread evenly, each for the same share of the light that falls on level ground. */
	inline constexpr int kSkyRays = 16;
	inline Rgb SkyRay(int number)
	{
		const float flat = (number + 0.5f) / kSkyRays, round = number * 2.399963f;
		return { std::sqrt(flat) * std::cos(round), std::sqrt(flat) * std::sin(round), std::sqrt(1 - flat) };
	}

	/**
	 * @brief How much of the sky a lamp counts with, asked one ray at a time.
	 *
	 * First what it sees itself. A lantern under the little roof of a market stall sees next to nothing, as a torch deep in a gate does, and yet it
	 * hangs in a square in full sun and would paint it orange. So a lamp that sees little asks from four points round it too, a few steps out, and the
	 * second best of them counts: open sky on two sides means a roof no bigger than a stall's, with its back to a house or not; on one side alone it is
	 * the mouth of an arch, and on none a hall, a gate or a narrow street. A point behind a wall counts as dark; behind a counter or a crate, which a
	 * second ray a step higher up clears, it does not: the lantern on the ground behind a trading post's counter is in no cellar.
	 */
	struct SkyLook
	{
		static constexpr int kSides = 4, kUp = kSkyRays + kSides, kWays = kUp + 1 + kSides, kRays = kWays + kSides * kSkyRays / 2;
		static constexpr float kClear = 40;     // a ray starts this far from the flame: past its own bowl or bracket
		static constexpr float kFar = 2500;     // and ends here: a wall further off hides next to no sky
		static constexpr float kAside = 160;    // how far out the four points are: past the edge of a stall's roof, and still in the arch of a town's gate
		static constexpr float kOver = 70;      // a step higher up: over a counter, and still under the roof a lantern hangs from
		static constexpr float kEnough = 0.6f;  // who sees this much stands in the open anyway

		struct Ray
		{
			Rgb from, along;  // from the lamp
			float start, end;
		};

		int ray = 0, open = 0, counted = 0;
		std::array<int, kSides> asideOpen{}, asideCounted{};
		std::array<bool, kSides> shut{}, low{};  // low: only at the lamp's own height
		bool lid = false;                        // right above the lamp

		static Rgb Side(int number)
		{
			constexpr float kTurn = 1.5707963f;
			return { std::cos((number % kSides) * kTurn), std::sin((number % kSides) * kTurn), 0 };
		}

		bool Done() const { return ray >= kRays || (ray == kSkyRays && (!counted || open >= kEnough * counted)); }

		Ray Next() const
		{
			if (ray < kSkyRays)
				return { {}, SkyRay(ray), kClear, kFar };
			const Rgb side = Side(ray);
			if (ray < kUp)
				return { {}, side, kClear, kAside };
			if (ray == kUp)
				return { {}, { 0, 0, 1 }, 10, kOver };
			const int number = (ray - kUp - 1) % kSides;
			const Rgb out = Side(number);
			if (ray < kWays)
				return { { 0, 0, kOver }, out, 0, kAside };
			return { { out[0] * kAside, out[1] * kAside, low[number] ? kOver : 0 }, SkyRay((ray - kWays) / kSides * 2 + number % 2), 0, kFar };  // (half of the directions from each)
		}

		/** @brief What the ray met. a_counts: false for what moves about, people and clutter, which says nothing either way. */
		void Hear(bool a_counts, bool a_open)
		{
			if (ray < kSkyRays)
				counted += a_counts, open += a_counts && a_open;
			else if (ray < kUp)
				shut[ray % kSides] = a_counts && !a_open;
			else if (ray == kUp)
				lid = a_counts && !a_open;
			else {
				const int number = (ray - kUp - 1) % kSides;
				if (ray >= kWays)
					asideCounted[number] += a_counts, asideOpen[number] += a_counts && a_open;
				else if (!a_counts || a_open)
					shut[number] = false, low[number] = true;
			}
			while (++ray < kRays && !Needed()) {}
		}

		/** @brief Over a counter only where one is in the way and nothing is right above; behind a wall not at all. */
		bool Needed() const
		{
			if (ray < kUp)
				return true;
			if (ray == kUp)
				return std::ranges::any_of(shut, std::identity{});
			const bool behind = shut[(ray - kUp - 1) % kSides];
			return ray < kWays ? behind && !lid : !behind;
		}

		/** @brief The share. a_round: how far the four points count, 0 (what it sees itself) to 1. a_before: the answer where nothing said anything. */
		float Sky(float a_round, float a_before) const
		{
			if (!counted)
				return a_before;
			const float own = static_cast<float>(open) / counted;
			float most = 0, second = 0;
			for (int side = 0; side < kSides; ++side) {
				const float seen = asideCounted[side] ? static_cast<float>(asideOpen[side]) / asideCounted[side] : 0;
				second = std::max(second, std::min(most, seen)), most = std::max(most, seen);
			}
			return Mix(own, std::max(own, second), std::clamp(a_round, 0.0f, 1.0f));
		}
	};

	inline GpuLook Fill(const Moment& m, const Tuning& t)
	{
		GpuLook g;
		FillGrade(g, m, t);
		FillAir(g, m, t);
		FillSharpen(g, m, t);
		FillFire(g, m, t);
		if (m.grade) {
			g.parts[0] = std::clamp(t.farLeaves, 0.0f, 2.0f);
			g.parts[1] = std::clamp(t.farSnow, 0.0f, 1.0f);
			g.parts[3] = std::clamp(t.grass, 0.0f, 1.5f) * (m.hour.day + 0.5f * (m.hour.night + m.hour.dawn + m.hour.dusk));
			g.airColour[3] = std::clamp(t.night, 0.0f, 1.0f) * m.hour.night;
			g.mist[3] = NoonShade(m, t);
			// (dawn and dusk are meant to be dim, and so is the night)
			g.eye[0] = std::clamp(t.eye, 0.0f, 3.0f) * m.hour.day;
		}
		g.eye[1] = t.eyeFrom, g.eye[2] = 1 / std::max(t.eyeFrom - t.eyeFull, 1e-3f), g.eye[3] = t.eyeShow;
		g.parts[2] = std::clamp(t.sky, 0.0f, 1.0f);
		g.field[0] = std::clamp(t.field, 0.0f, 1.0f), g.field[1] = t.fieldKind, g.field[2] = t.fieldTall, g.field[3] = t.fieldSpare;
		g.glow[3] = std::clamp(t.clouds, 0.0f, 1.0f);
		g.fogFar[3] = 1 / Land(m, t).sky;
		return g;
	}

	/**
	 * @brief The game's own fog formula made to follow our air, for water, effects and see-through things.
	 *
	 * They have the formula built in, in shaders by the hundred; what can be handed to them is its numbers and two colours. The curve and the
	 * colours nearest to today's fog up to the start and to ours beyond it, by least squares over a few distances of a level look: both are
	 * straight lines in the right measure (the logarithm of what is hidden over the logarithm of the distance; the light added over what is
	 * hidden), so there is nothing to search for, and they move as smoothly as the weather does.
	 */
	inline Fog Follow(const GpuLook& g, const Fog& today)
	{
		if (g.airShape[2] <= 0)
			return today;
		// Up to the start it counts for most: that is where the others are
		constexpr float kAt[]{ 1500, 3000, 6000, 9000, 12000, 18000, 26000, 40000, 64000, 100000 };
		constexpr float kWeight[]{ 60, 60, 60, 60, 200, 0.5f, 1, 1, 0.5f, 0 };
		constexpr float kLight[]{ 4, 4, 4, 4, 4, 1, 1, 1, 1, 1 };
		constexpr int kCount = 10;
		const float atStart = today.Hidden(kStart);
		const Rgb startColour = today.Colour(atStart);
		float hidden[kCount];
		Rgb added[kCount];
		for (int n = 0; n < kCount; ++n) {
			const float d = kAt[n];
			if (d <= kStart) {
				hidden[n] = today.Hidden(d);
				for (int i = 0; i < 3; ++i)
					added[n][i] = hidden[n] * today.Colour(hidden[n])[i];
				continue;
			}
			const Rgb through = Through(g, d), more = Added(g, d);
			hidden[n] = 1 - (1 - atStart) * Light(through);
			for (int i = 0; i < 3; ++i)
				added[n][i] = through[i] * atStart * startColour[i] + more[i];
		}

		// ln(hidden) = power * ln(distance - from) - power * ln(to - from); a miss counts by what is hidden, not by its logarithm
		Fog fog;
		fog.from = std::min(today.from, kStart);
		double w = 0, x = 0, y = 0, xx = 0, xy = 0;
		for (int n = 0; n < kCount; ++n) {
			const double h = std::min(hidden[n], 0.995f), way = kAt[n] - fog.from;
			if (h < 1e-4 || way < 1)
				continue;
			const double weight = kWeight[n] * h * h, a = std::log(way), b = std::log(h);
			w += weight, x += weight * a, y += weight * b, xx += weight * a * a, xy += weight * a * b;
		}
		if (w <= 0)
			return today;
		const double spread = w * xx - x * x;
		fog.power = std::clamp(spread > 1e-12 ? static_cast<float>((w * xy - x * y) / spread) : 1.0f, 0.1f, 4.0f);
		const double level = (y - fog.power * x) / w;
		fog.to = fog.from + static_cast<float>(std::exp(std::clamp(-level / fog.power, 1.0, 16.0)));
		fog.most = 1;

		// light = near * h + (far - near) * h * h
		double aa = 1e-6, ab = 0, bb = 1e-6;
		double ay[3]{}, by[3]{};
		for (int n = 0; n < kCount; ++n) {
			const double h = fog.Hidden(kAt[n]), hh = h * h, weight = kLight[n];
			aa += weight * h * h, ab += weight * h * hh, bb += weight * hh * hh;
			for (int i = 0; i < 3; ++i)
				ay[i] += weight * h * added[n][i], by[i] += weight * hh * added[n][i];
		}
		const double whole = aa * bb - ab * ab;
		for (int i = 0; i < 3; ++i) {
			const double from = (ay[i] * bb - by[i] * ab) / whole, more = (aa * by[i] - ab * ay[i]) / whole;
			fog.nearColour[i] = std::clamp(static_cast<float>(from), 0.0f, 1.5f);
			fog.farColour[i] = std::clamp(static_cast<float>(from + more), 0.0f, 1.5f);
		}
		return fog;
	}
}
