#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): what the wind shader is told.
// Written by the Dovakarn team, 2026-12-23. The idea and the starting numbers (how big gusts are and how fast they
// travel, what a shout, a wing beat, a landing and an explosion blow) come from the Wind feature of Open Shaders by
// alandtse and contributors (https://github.com/alandtse/open-shaders, commit db6d688b, GPL-3.0-or-later with the same
// two exceptions); the code is our own.
//
// Nothing of the game or of Direct3D in here, so tools/wind/wind-test.cpp runs exactly this code. The shader half is
// features/Wind/Shaders/Wind/Wind.hlsli; the two layouts must match.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace DovakarnWind
{
	inline constexpr std::size_t kMaxSources = 8;   // in the shader's buffer
	inline constexpr std::size_t kMaxWaves = 16;    // kept here; the nearest and strongest go to the shader
	inline constexpr float kWaveTail = 2.5f;        // seconds grass swings after a front went by (Wind.hlsli, Tail)
	inline constexpr float kPi = 3.14159265f;

	struct Vec3
	{
		float x = 0, y = 0, z = 0;
	};

	inline Vec3 operator-(const Vec3& a, const Vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline Vec3 operator*(const Vec3& a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	inline float Length(const Vec3& a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
	inline bool Finite(const Vec3& a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
	inline Vec3 Unit(const Vec3& a, const Vec3& otherwise = {})
	{
		const float length = Length(a);
		return length > 1e-4f ? a * (1 / length) : otherwise;
	}

	// The shader's buffer, register b13
	struct alignas(16) GpuSource
	{
		float originRange[4];
		float previousOriginKind[4];
		float directionStrength[4];
		float motion[4];
		float shape[4];
	};

	struct alignas(16) GpuWind
	{
		float windOrigin[4];
		float ambient[4];
		float previousAmbient[4];
		float gustOffset[4];
		float gustStep[4];
		float gustShape[4];
		float response[4];
		float fade[4];
		GpuSource sources[kMaxSources];
	};
	static_assert(sizeof(GpuSource) == 80);
	static_assert(sizeof(GpuWind) == 128 + 80 * kMaxSources);

	// How grass and leaves answer
	struct Tuning
	{
		float gustSize = 409;           // units across a broad gust
		float fineSize = 155;           // and across the ripples in it
		float fineShare = 0.24f;
		float fineSpeed = 1.35f;        // ripples outrun the gust they are in
		float cover = 0.5f;             // share of the ground under a gust in a breeze
		float softness = 0.31f;
		float travelSpeed = 357;        // units a second, times TravelResponse
		float strength = 1.75f;         // of a gust, at a weather wind of 1
		float steady = 0.15f;           // share of it between two gusts
		float leanPerWind = 0.567f;     // radians
		float leanPerGust = 0.8f;       // a shout lays grass flat, a breeze never does
		float mostLean = 1.31f;         // 75 degrees
		float settle = 4;               // seconds the wind takes to follow the weather
		float leafPush = 1;
		float reach = 6144;             // units from the camera where the wind starts to fade; it is gone two thirds further on
		bool leaves = true;             // trees too
	};

	// One gust that runs out from a point
	struct Gust
	{
		Vec3 origin;
		Vec3 direction;             // {} blows to every side
		float strength = 1;
		float range = 1000;
		float speed = 1500;
		float halfWidth = 200;      // of its front
		float edge = -2;            // cosine of the cone's edge; -2 is no cone
		float core = -1;            // cosine inside which it blows in full
		float coreRadius = 32;
		float heightScale = 1;      // how much of the height difference counts as distance
	};

	// What a shout's cone blows. The three words of Unrelenting Force are the measure (Open Shaders' profiles): reach
	// 1000, 1800 and 2800 units. (The third word's own record says 10000: no more is made of it than 2800.)
	inline Gust ConeGust(const Vec3& a_origin, const Vec3& a_direction, float a_range, float a_speed, float a_spreadDegrees)
	{
		const float range = std::clamp(std::isfinite(a_range) ? a_range : 1000.0f, 300.0f, 2800.0f);
		const float size = std::clamp((range - 1000) / 1800, 0.0f, 1.0f);
		// Far wider than what it hits: the air beside a shout is torn along with it
		const float edge = std::clamp((std::isfinite(a_spreadDegrees) ? a_spreadDegrees : 15) * 2, 36.0f, 55.0f) * kPi / 180;
		Gust gust;
		gust.origin = a_origin;
		gust.direction = Unit(a_direction, { 0, 1, 0 });
		gust.strength = 0.9f + 1.4f * size;
		gust.range = range * 1.3f;
		gust.speed = std::clamp(std::isfinite(a_speed) ? a_speed : 1500.0f, 1000.0f, 3000.0f);
		gust.halfWidth = 180 + 180 * size;
		gust.edge = std::cos(edge);
		gust.core = std::cos(edge * 0.5f);
		gust.coreRadius = 64 + 64 * size;
		gust.heightScale = 0.4f;
		return gust;
	}

	inline Gust BlastGust(const Vec3& a_origin, float a_radius)
	{
		const float radius = std::clamp(std::isfinite(a_radius) ? a_radius : 0.0f, 0.0f, 1500.0f);
		Gust gust;
		gust.origin = a_origin;
		gust.strength = 0.5f + 1.7f * std::min(radius / 800, 1.0f);
		gust.range = 200 + radius * 2;
		gust.speed = 2200;
		gust.halfWidth = std::max(radius * 0.4f, 80.0f);
		gust.coreRadius = 32;
		gust.heightScale = 0.7f;
		return gust;
	}

	inline Gust WingBeat(const Vec3& a_origin, const Vec3& a_velocity)
	{
		const Vec3 ahead = Unit({ a_velocity.x, a_velocity.y, 0 });
		Gust gust;
		gust.origin = a_origin;
		gust.direction = Unit({ ahead.x * 0.35f, ahead.y * 0.35f, -1 });
		gust.strength = 1.6f;
		gust.range = 2400;
		gust.speed = 2200;
		gust.halfWidth = 240;
		gust.edge = 0.34f;  // 70 degrees
		gust.core = 0.77f;  // 40 degrees
		gust.coreRadius = 200;
		return gust;
	}

	inline Gust Landing(const Vec3& a_origin, bool a_heavy)
	{
		Gust gust;
		gust.origin = a_origin;
		gust.strength = a_heavy ? 3.0f : 1.8f;
		gust.range = a_heavy ? 3200.0f : 2200.0f;
		gust.speed = a_heavy ? 2600.0f : 2200.0f;
		gust.halfWidth = a_heavy ? 500.0f : 360.0f;
		gust.coreRadius = 200;
		return gust;
	}

	// The weather's wind on a clock every player's game has in common (2026-12-23): SkyrimPlatform knows it, see Wind.cpp
	struct SharedWeather
	{
		float speed = 0, angle = 0;              // the weather now, as SetWeather takes them
		float speedBefore = 0, angleBefore = 0;  // the one it changed from
		float lasts = 0;                         // seconds that change takes; 0: nothing before it
		double began = 0, seconds = 0;           // when it began, and now, on that clock
	};

	// Share of the full travel speed at a weather wind of 0 to 1
	inline float TravelResponse(float a_wind)
	{
		if (a_wind <= 0.1f)
			return std::max(a_wind, 0.0f) * 2;
		if (a_wind <= 0.5f)
			return 0.20f + (a_wind - 0.1f) * 0.75f;
		return 0.50f + (std::min(a_wind, 1.0f) - 0.5f) * 0.5f;
	}

	class Field
	{
	public:
		Tuning tuning;

		void Clear()
		{
			waves.clear();
			flows.clear();
			started = false;
			shared = false;
		}

		// The weather's wind: strength 0 to 1, the angle it blows to in radians from east, anticlockwise
		void SetWeather(float a_speed, float a_angle)
		{
			targetWind = std::isfinite(a_speed) ? std::clamp(a_speed, 0.0f, 1.0f) : 0.0f;
			if (std::isfinite(a_angle))
				targetAngle = a_angle;
		}

		// Told before every step it is known for: the gusts of the weather are then where every other game has them
		void SetShared(const SharedWeather& a_weather)
		{
			shared = std::isfinite(a_weather.speed) && std::isfinite(a_weather.angle) && std::isfinite(a_weather.speedBefore) &&
			         std::isfinite(a_weather.angleBefore) && std::isfinite(a_weather.lasts) && std::isfinite(a_weather.began) &&
			         std::isfinite(a_weather.seconds);
			common = a_weather;
		}

		void Add(const Gust& a_gust)
		{
			if (!Finite(a_gust.origin) || !Finite(a_gust.direction) || !(a_gust.strength > 0) || !(a_gust.range > 1) || !(a_gust.speed > 1))
				return;
			if (waves.size() >= kMaxWaves) {  // the one with the least left in it goes
				waves.erase(std::min_element(waves.begin(), waves.end(), [](const Wave& a, const Wave& b) { return Left(a) < Left(b); }));
			}
			waves.push_back({ a_gust, 0, 0 });
		}

		// A flying body, told every frame while it is there; it fades out by itself when it is not
		void SetFlow(std::uint32_t a_id, const Vec3& a_position, const Vec3& a_velocity)
		{
			if (!Finite(a_position) || !Finite(a_velocity))
				return;
			auto it = std::find_if(flows.begin(), flows.end(), [&](const FlowState& a) { return a.id == a_id; });
			if (it == flows.end()) {
				flows.push_back({ a_id, a_position, a_position });
				it = flows.end() - 1;
			}
			const float speed = std::hypot(a_velocity.x, a_velocity.y);
			it->position = a_position;
			it->target = std::clamp((speed - 400) / 1400, 0.0f, 1.0f) * 1.1f;
			if (speed > 100)
				it->direction = { a_velocity.x / speed, a_velocity.y / speed, 0 };
			it->told = true;
		}

		// Once a frame. a_seconds is 0 while the game stands still: then this frame and the last are the same.
		void Step(float a_seconds)
		{
			const float seconds = std::isfinite(a_seconds) ? std::clamp(a_seconds, 0.0f, 0.1f) : 0.0f;
			const bool first = !started;
			if (first) {
				wind = targetWind;
				angle = targetAngle;
				started = true;
			}
			previousWind = wind;
			previousAngle = angle;
			const float follow = 1 - std::exp(-seconds / tuning.settle);
			wind += (targetWind - wind) * follow;
			if (targetWind == 0 && wind < 1e-3f)
				wind = 0;
			angle = std::remainder(angle + std::remainder(targetAngle - angle, 2 * kPi) * follow, 2 * kPi);

			// The gusts' pattern is carried by what the wind has blown so far, so it never jumps when the wind turns
			const double travel = static_cast<double>(tuning.travelSpeed) * TravelResponse(wind) * seconds;
			const double stepX = std::cos(angle) * travel, stepY = std::sin(angle) * travel;
			step = { -stepX / tuning.gustSize, -stepY / tuning.gustSize, -stepX * tuning.fineSpeed / tuning.fineSize, -stepY * tuning.fineSpeed / tuning.fineSize };
			if (shared) {
				// Where the pattern is in every game. A first step lands on it; after that whatever is missing is made up for a little at
				// a time, so nobody sees it jump
				for (std::size_t i = 0; i < 4; i += 2) {
					const double cells = i ? tuning.fineSpeed / tuning.fineSize : 1 / tuning.gustSize;  // to a unit of ground
					double x = Shorter(CommonPlace(i, cells) - carried[i] - step[i]), y = Shorter(CommonPlace(i + 1, cells) - carried[i + 1] - step[i + 1]);
					if (first) {
						carried[i] += x;
						carried[i + 1] += y;
						continue;
					}
					const double away = std::hypot(x, y), most = kCatchUp * cells * seconds;
					if (away > most) {
						x *= most / away;
						y *= most / away;
					}
					step[i] += x;
					step[i + 1] += y;
				}
				shared = false;
			}
			for (std::size_t i = 0; i < 4; ++i)
				carried[i] = Wrap(carried[i] + step[i]);

			for (auto& wave : waves) {
				wave.previousAge = wave.age;
				wave.age += seconds;
			}
			std::erase_if(waves, [](const Wave& a) { return Left(a) <= 0; });

			for (auto& flow : flows) {
				flow.previousStrength = flow.strength;
				const float target = flow.told ? flow.target : 0;
				flow.strength += (target - flow.strength) * (1 - std::exp(-seconds / 0.5f));
				if (target == 0 && flow.strength < 0.01f)
					flow.strength = 0;
				flow.previousAge = flow.age;
				flow.age = std::fmod(flow.age + seconds, 2 * kPi);
			}
			std::erase_if(flows, [](const FlowState& a) { return !a.told && a.strength == 0 && a.previousStrength == 0; });
			for (auto& flow : flows)
				flow.told = false;
		}

		// a_camera: the origin the shader measures from
		void Fill(GpuWind& a_out, const Vec3& a_camera)
		{
			a_out = {};
			struct Candidate
			{
				float score, padding[3];
				GpuSource source;
			};
			std::array<Candidate, kMaxWaves + 4> candidates;
			std::size_t count = 0;
			const auto offer = [&](float a_score, const GpuSource& a_source) {
				if (count < candidates.size())
					candidates[count++] = { a_score, {}, a_source };
			};
			const auto beyond = [&](const Vec3& a_from, float a_reach) {
				return std::hypot(a_from.x, a_from.y) - a_reach > tuning.reach + FadeLength();
			};
			for (auto& flow : flows) {
				const Vec3 now = flow.position - a_camera, before = flow.previousPosition - a_camera;
				if ((flow.strength > 0 || flow.previousStrength > 0) && !beyond(now, kFlowTrail))
					offer(Score(flow.strength, now), { { now.x, now.y, now.z, kFlowHeight }, { before.x, before.y, before.z, 1 },
						{ flow.direction.x, flow.direction.y, 0, flow.strength }, { flow.age, flow.previousAge, kFlowTrail, kFlowHalfWidth },
						{ flow.previousStrength, 0, 0, 0 } });
				flow.previousPosition = flow.position;
			}
			for (const auto& wave : waves) {
				const auto& g = wave.gust;
				const Vec3 now = g.origin - a_camera;
				if (wave.age > 0 && !beyond(now, g.range))
					offer(Score(g.strength * Left(wave), now), { { now.x, now.y, now.z, g.range }, { now.x, now.y, now.z, 0 },
						{ g.direction.x, g.direction.y, g.direction.z, g.strength }, { wave.age, wave.previousAge, g.speed, std::max(g.halfWidth, 1.0f) },
						{ g.edge, 1 / std::max(g.core - g.edge, 1e-3f), std::max(g.coreRadius, 1.0f), g.heightScale } });
			}
			std::sort(candidates.begin(), candidates.begin() + count, [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
			used = std::min(count, kMaxSources);
			for (std::size_t i = 0; i < used; ++i)
				a_out.sources[i] = candidates[i].source;

			const float strength = tuning.strength;
			const auto set = [](float(&a_to)[4], float x, float y, float z, float w) {
				a_to[0] = x;
				a_to[1] = y;
				a_to[2] = z;
				a_to[3] = w;
			};
			set(a_out.windOrigin, a_camera.x, a_camera.y, a_camera.z, static_cast<float>(used));
			set(a_out.ambient, std::cos(angle), std::sin(angle), wind * strength, tuning.steady);
			set(a_out.previousAmbient, std::cos(previousAngle), std::sin(previousAngle), previousWind * strength, tuning.steady);
			set(a_out.gustOffset,
				static_cast<float>(Wrap(carried[0] + static_cast<double>(a_camera.x) / tuning.gustSize)),
				static_cast<float>(Wrap(carried[1] + static_cast<double>(a_camera.y) / tuning.gustSize)),
				static_cast<float>(Wrap(carried[2] + static_cast<double>(a_camera.x) / tuning.fineSize)),
				static_cast<float>(Wrap(carried[3] + static_cast<double>(a_camera.y) / tuning.fineSize)));
			set(a_out.gustStep, static_cast<float>(step[0]), static_cast<float>(step[1]), static_cast<float>(step[2]), static_cast<float>(step[3]));
			// A storm's gusts cover a little more ground
			const float cover = std::clamp(tuning.cover * (1 + 0.2f * wind), 0.0f, 0.95f);
			set(a_out.gustShape, 1 / tuning.gustSize, 1 / tuning.fineSize, 1 - cover - tuning.softness * 0.5f, 1 / tuning.softness);
			set(a_out.response, tuning.leanPerWind, tuning.leanPerGust, tuning.mostLean, tuning.fineShare);
			set(a_out.fade, tuning.reach, 1 / FadeLength(), tuning.leafPush, tuning.leaves ? 1.0f : 0.0f);
		}

		[[nodiscard]] std::size_t Waves() const { return waves.size(); }
		[[nodiscard]] std::size_t Flows() const { return flows.size(); }
		[[nodiscard]] std::size_t Used() const { return used; }
		[[nodiscard]] float Wind() const { return wind; }
		[[nodiscard]] float Angle() const { return angle; }

	private:
		[[nodiscard]] float FadeLength() const { return tuning.reach * (2.0f / 3); }

		static constexpr float kFlowTrail = 1800;
		static constexpr float kFlowHalfWidth = 450;
		static constexpr float kFlowHeight = 1400;

		struct Wave
		{
			Gust gust;
			float age;
			float previousAge;
		};

		struct FlowState
		{
			std::uint32_t id = 0;
			Vec3 position, previousPosition;
			Vec3 direction{ 0, 1, 0 };
			float strength = 0, previousStrength = 0, target = 0, age = 0, previousAge = 0;
			bool told = false;
		};

		// Share of its life a wave still has: 1 new, 0 when the last grass it reached stands still again
		static float Left(const Wave& a) { return 1 - a.previousAge / (a.gust.range / a.gust.speed + kWaveTail); }
		static float Score(float a_strength, const Vec3& a_from) { return a_strength / (1 + Length(a_from) / 1500); }
		static double Wrap(double a) { return a - std::floor(a / 256) * 256; }
		static double Shorter(double a) { return a - std::round(a / 256) * 256; }

		// How far one weather's wind carries the pattern along an axis in a second, in cells
		[[nodiscard]] double Carries(float a_speed, float a_angle, std::size_t a_axis, double a_cells) const
		{
			const double along = a_axis % 2 ? std::sin(static_cast<double>(a_angle)) : std::cos(static_cast<double>(a_angle));
			return -along * tuning.travelSpeed * TravelResponse(std::clamp(a_speed, 0.0f, 1.0f)) * a_cells;
		}

		// Where the pattern stands along an axis now, by the common clock alone. Each weather has a place of its own at every second.
		// From one weather to the next the pattern goes on from where it stood, faster or slower as the wind does over the change, and what
		// is then missing to the new one's own place it makes up for over kSlide, the shorter way round its 256 cells
		[[nodiscard]] double CommonPlace(std::size_t a_axis, double a_cells) const
		{
			const double now = Carries(common.speed, common.angle, a_axis, a_cells), passed = common.seconds - common.began;
			if (!(common.lasts > 0) || passed >= std::max<double>(kSlide, common.lasts))
				return now * common.seconds;
			const double was = Carries(common.speedBefore, common.angleBefore, a_axis, a_cells) * common.began;
			if (passed <= 0)
				return was + Carries(common.speedBefore, common.angleBefore, a_axis, a_cells) * passed;
			// (the wind turns to the new weather's side as the change begins, and rises or falls as it goes on)
			const double slow = Carries(common.speedBefore, common.angle, a_axis, a_cells), lasts = common.lasts;
			const double blown = slow * passed + (now - slow) * (passed < lasts ? passed * passed / (2 * lasts) : passed - lasts / 2);
			const double missing = Shorter(now * common.began - was + (now - slow) * lasts / 2);
			const double share = std::min(passed / kSlide, 1.0);
			return was + blown + missing * share * share * (3 - 2 * share);
		}

		static constexpr double kSlide = 600;    // seconds; no weather is followed by the next sooner than 900
		static constexpr double kCatchUp = 300;  // units a second: as fast again as a storm's gusts

		std::vector<Wave> waves;
		std::vector<FlowState> flows;
		std::array<double, 4> carried{};
		std::array<double, 4> step{};
		float targetWind = 0, targetAngle = 0;
		float wind = 0, previousWind = 0, angle = 0, previousAngle = 0;
		std::size_t used = 0;
		bool started = false;
		bool shared = false;  // told since the last step
		SharedWeather common;
	};
}
