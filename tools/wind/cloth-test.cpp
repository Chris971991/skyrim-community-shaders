// Dovakarn: runs the wind's push on cloth (src/Dovakarn/ClothWind.h) without the game, from the same list of gusts the grass
// shader gets (WindSources.h). Built and started by tools/wind/cloth-test.py.
#include "../../src/Dovakarn/ClothWind.h"

#include <cstdio>
#include <limits>

using namespace DovakarnWind;

static int failures = 0, checks = 0;
static void Check(bool ok, const char* what, double value = 0, double limit = 0)
{
	++checks;
	if (!ok)
		++failures;
	std::printf("%s %s (%.5g, limit %.5g)\n", ok ? "ok  " : "FAIL", what, value, limit);
}

// Skyrim's own size of numbers: far from the world's middle, where floats are coarse
static const Vec3 camera{ 21000, -47000, -3500 };
static Vec3 At(float x, float y, float z = 0) { return { camera.x + x, camera.y + y, camera.z + z }; }
static float Flat(const Vec3& a) { return std::hypot(a.x, a.y); }

// The most a place is pushed while a gust goes by, when, and the push then
struct Most
{
	Vec3 push;
	float when = 0;
	float last = 0;  // seconds until it is under a hundredth again for good
};
static Most Watch(Field& a_field, const Vec3& a_place, float a_seconds = 4)
{
	Most most;
	GpuWind wind;
	for (float t = 0; t < a_seconds; t += 1 / 60.0f) {
		a_field.Step(1 / 60.0f);
		a_field.Fill(wind, camera);
		const Vec3 push = ClothPush(wind, a_place);
		if (Flat(push) > Flat(most.push))
			most.push = push, most.when = t;
		if (Flat(push) > 0.01f)
			most.last = t;
	}
	return most;
}

int main()
{
	{  // still air: nothing at all, and nobody is asked for anything
		Field field;
		GpuWind wind;
		field.SetWeather(0, 0.5f);
		field.Step(1 / 60.0f);
		field.Fill(wind, camera);
		Check(!ClothBlows(wind) && Length(ClothForce(wind, At(0, 100), 0.05f, 1)) == 0, "still air pushes nothing", Length(ClothForce(wind, At(0, 100), 0.05f, 1)));
	}
	{  // the weather's gusts, at the hem and the shoulders of somebody who stands there for two minutes. A bone of a cloak weighs 0.05 and
	   // falls with 34, so the push over 34 is how far from hanging it is blown
		struct Blown
		{
			double mean = 0, along = 0, aside = 0, low = 1e9, high = 0, up = 0, down = 0, jump = 0, apart = 0, moved = 0;
			int gusts = 0;
		};
		const auto stand = [](float a_speed, float a_angle) {
			Field field;
			GpuWind wind;
			field.SetWeather(a_speed, a_angle);
			Blown blown;
			Vec3 before;
			bool in = false;
			const int frames = 7200;
			const float alongX = std::cos(a_angle), alongY = std::sin(a_angle);
			for (int i = 0; i < frames; ++i) {
				field.Step(1 / 60.0f);
				field.Fill(wind, At(900, 2000, 700));
				const Vec3 elsewhere = ClothForce(wind, At(0, 0, 10), 0.05f, 1);
				field.Fill(wind, At(300 * std::cos(i * 0.01f), 300 * std::sin(i * 0.01f), 40));
				const Vec3 hem = ClothForce(wind, At(0, 0, 10), 0.05f, 1), shoulder = ClothForce(wind, At(0, 0, 110), 0.05f, 1);
				const double along = hem.x * alongX + hem.y * alongY, aside = hem.y * alongX - hem.x * alongY;
				blown.mean += along / frames;
				blown.aside += std::abs(aside) / frames;
				blown.low = std::min(blown.low, along), blown.high = std::max(blown.high, along);
				blown.up = std::max<double>(blown.up, hem.z), blown.down = std::min<double>(blown.down, hem.z);
				blown.apart = std::max<double>(blown.apart, Length(hem - shoulder));
				blown.moved = std::max<double>(blown.moved, Length(hem - elsewhere));
				if (i)
					blown.jump = std::max<double>(blown.jump, Length(hem - before) / (kWeatherForce * a_speed * a_speed));
				before = hem;
				const double share = along / (kWeatherForce * a_speed * a_speed);
				if (!in && share > 0.7)
					in = true, ++blown.gusts;
				else if (in && share < 0.2)
					in = false;
			}
			return blown;
		};
		const Blown clear = stand(0.31f, 0.5f), storm = stand(0.55f, 0.5f), worst = stand(1, 2.5f);
		std::printf("     clear day: mean %.1f, %.1f to %.1f, %d gusts; thunderstorm: mean %.1f, %.1f to %.1f, aside %.1f, up %.1f, down %.1f, %d gusts; the most: mean %.1f, up to %.1f\n",
			clear.mean, clear.low, clear.high, clear.gusts, storm.mean, storm.low, storm.high, storm.aside, storm.up, storm.down, storm.gusts, worst.mean, worst.high);
		Check(clear.mean > 5 && clear.high < 34, "a clear day stirs a cloak and never lifts it half way", clear.high, 34);
		Check(storm.mean > 25 && storm.high > 45, "a thunderstorm blows it about", storm.high, 45);
		Check(storm.low < 17, "...and lets it fall more than half way back between two gusts, so it never stands out like a board", storm.low, 17);
		Check(storm.gusts >= 12 && storm.gusts <= 80, "...a gust every few seconds (in two minutes)", storm.gusts, 80);
		Check(storm.aside > 3, "...with ripples that pull it from side to side", storm.aside, 3);
		Check(storm.apart > 15, "...the hem not at the same moment as the shoulders", storm.apart, 15);
		Check(storm.jump < 0.4 && worst.jump < 0.6, "...and never in one jump (share of the full push from one frame to the next)", std::max(storm.jump, worst.jump), 0.6);
		Check(storm.moved < 0.5 && worst.moved < 1, "...the same wherever the camera stands", std::max(storm.moved, worst.moved), 1);
		Check(worst.high <= 0.05 * kMostClothSpeedUp && worst.mean < 200, "the strongest wind there is tears nothing off", worst.high, 0.05 * kMostClothSpeedUp);
	}
	{  // somebody in a thunderstorm, turned every way: what would drive the cloak into their body presses it to the back instead
		Field field;
		GpuWind wind;
		const float angle = 0.5f;
		field.SetWeather(0.55f, angle);
		double into = 0, back = 0, front = 0, changed = 0, aside = 0, asideAll = 0;
		for (int i = 0; i < 3600; ++i) {
			field.Step(1 / 60.0f);
			field.Fill(wind, At(900, 2000, 700));
			const Vec3 place = At(0, 0, 40), all = ClothForce(wind, place, 0.05f, 1);
			for (int turn = 0; turn < 8; ++turn) {
				const float facing = angle + turn * kPi / 4;
				const Wearer wearer{ At(20, -10, 0), std::cos(facing), std::sin(facing), 1 };
				const Vec3 now = ClothForce(wind, place, 0.05f, 1, &wearer);
				const double ahead = now.x * wearer.aheadX + now.y * wearer.aheadY, was = all.x * wearer.aheadX + all.y * wearer.aheadY;
				into = std::max(into, ahead);
				if (was <= 0)
					changed = std::max<double>(changed, Length(now - all));
				if (turn == 0)
					back = std::max<double>(back, Flat(all));
				if (turn == 4)
					front = std::max(front, -ahead);
				aside += std::abs(now.y * wearer.aheadX - now.x * wearer.aheadY), asideAll += std::abs(all.y * wearer.aheadX - all.x * wearer.aheadY);
			}
		}
		Check(back > 60 && into < 12, "a storm at somebody's back does not drive their cloak through them", into, 12);
		Check(front > 60, "...and streams it out behind them when they walk into it", front, 60);
		Check(changed == 0, "...what pushes it away from the body is left as it is", changed);
		Check(std::abs(aside / asideAll - 1) < 1e-4, "...and so is what goes to a side", aside / asideAll, 1);

		const Wearer lee{ At(0, 0), 1, 0, OpenTo(60) }, open{ At(0, 0), 1, 0, OpenTo(kLeeTo) };
		Check(lee.open == kLee && open.open == 1 && OpenTo(500) > kLee && OpenTo(500) < OpenTo(900), "a wall upwind keeps the weather off, less the further off it stands", OpenTo(500));
		Check(Length(ClothForce(wind, At(0, 0, 40), 0.05f, 1, &lee)) <= Length(ClothForce(wind, At(0, 0, 40), 0.05f, 1, &open)) * (kLee + 1e-3f) + 1e-4f, "...right behind it only the lee's share is left", kLee);
		Field shouted;
		shouted.Add(ConeGust(At(0, 0, 100), { 0, 1, 0 }, 1000, 1500, 15));
		for (int i = 0; i < 18; ++i)
			shouted.Step(1 / 60.0f);
		shouted.Fill(wind, camera);
		const Wearer facesIt{ At(0, 400), 0, -1, kLee }, turnedAway{ At(0, 400), 0, 1, 1 };
		const float met = ClothForce(wind, At(0, 400, 90), 0.05f, 1, &facesIt).y, behind = ClothForce(wind, At(0, 400, 90), 0.05f, 1, &turnedAway).y;
		Check(met == ClothForce(wind, At(0, 400, 90), 0.05f, 1).y && met > 20, "a shout is as strong in the lee of a wall as anywhere", met, 20);
		Check(behind > 0 && behind < met * 0.11f, "...and one in the back presses the cloak to it", behind, met * 0.11);
	}
	{  // legs: cloth is held behind them, wind or none, and nothing else is touched
		const GpuWind still{};
		const auto held = [&](float a_aside, float a_ahead, float a_height, float a_mass = 0.05f, bool a_stands = true, float a_strength = 1) {
			double worst = 0, wrongWay = 0;
			for (int turn = 0; turn < 8; ++turn) {
				const float facing = 0.3f + turn * kPi / 4, x = std::cos(facing), y = std::sin(facing);
				const Wearer wearer{ At(20, -10, 0), x, y, 1, a_stands };
				const Vec3 place{ wearer.at.x + x * a_ahead + y * a_aside, wearer.at.y + y * a_ahead - x * a_aside, wearer.at.z + a_height };
				const Vec3 now = ClothForce(still, place, a_mass, a_strength, &wearer);
				worst = std::max<double>(worst, -(now.x * x + now.y * y));
				wrongWay = std::max<double>(wrongWay, std::abs(now.x * y - now.y * x) + std::abs(now.z));
			}
			return wrongWay < 1e-2 ? worst : -1;
		};
		Check(held(0, -19, 60) == 0 && held(16, -20, 21) == 0 && held(0, -11, 40) == 0, "a cloak that hangs where it should is not touched", held(0, -19, 60));
		Check(held(0, 13, 28) > 34 * 3 && held(-12, 13, 28) > 34 * 3, "one between the legs is pushed back behind them, on every side of the compass", held(0, 13, 28), 34 * 3);
		Check(held(0, -6, 40) > 0 && held(0, -6, 40) < held(0, 0, 40) && held(0, 90, 40) <= kLegsMost + 1e-2, "...harder the further in it is, up to the most", held(0, 90, 40), kLegsMost);
		Check(held(30, 10, 30) == 0 && held(0, 10, 95) == 0, "...but not beside the body and not above the hips", held(30, 10, 30));
		Check(held(0, 13, 60, 1) == 0, "a man's belly stays in front of him", held(0, 13, 60, 1));
		Check(held(0, 13, 28, 0.05f, false) == 0, "nobody who sits, lies, swims or rides is held to legs they do not stand on");
		Check(held(0, 13, 28, 0.05f, true, 0) == 0, "Cloth=0 leaves that alone too");
		// a hem that hangs like a pendulum, 90 units under the shoulders, the worst storm's push at its back: where it comes to rest
		float at = -20, speed = 0, furthest = -20;
		const Wearer wearer{ At(0, 0, 0), 1, 0, 1, true };
		Field storm;
		GpuWind wind;
		storm.SetWeather(0.55f, 0);
		for (int i = 0; i < 60 * 120; ++i) {
			storm.Step(1 / 60.0f);
			storm.Fill(wind, At(900, 2000, 700));
			const Vec3 push = ClothForce(wind, At(at, 0, 25), 0.05f, 1, &wearer);
			speed += (push.x / 0.05f - 688 * (at + 20) / 90) / 60;
			speed *= std::pow(1 - 0.8f, 1 / 60.0f);
			at += speed / 60;
			furthest = std::max(furthest, at);
		}
		Check(furthest < -2, "with a thunderstorm at somebody's back the hem stays behind their legs", furthest, -2);
	}
	{  // whose cloth it is
		const Wearer people[] = { { At(0, 0) }, { At(100, 0) }, { At(0, 0, 400) } };
		Check(WhoWears(people, 3, At(30, 0, 100)) == &people[0] && WhoWears(people, 3, At(70, 0, 100)) == &people[1], "cloth belongs to who stands nearest");
		Check(WhoWears(people, 3, At(5, 0, 480)) == &people[2], "...on their own floor");
		Check(!WhoWears(people, 3, At(0, 300, 100)) && !WhoWears(people, 0, At(0, 0, 100)), "...and to nobody where nobody stands");
	}
	{  // the pattern itself: every value there is, no seam where the lattice repeats, and its slope is its slope
		double low = 1, high = -1, wrong = 0, seam = 0;
		for (int i = 0; i < 40000; ++i) {
			const float x = 251.0f + (i % 200) * 0.05f, y = 252.0f + (i / 200) * 0.05f, e = 0.01f;
			const NoiseAt at = ClothNoise(x, y, 0x2341316Cu);
			low = std::min<double>(low, at.value), high = std::max<double>(high, at.value);
			wrong = std::max<double>(wrong, std::abs((ClothNoise(x + e, y, 0x2341316Cu).value - ClothNoise(x - e, y, 0x2341316Cu).value) / (2 * e) - at.slopeX));
			wrong = std::max<double>(wrong, std::abs((ClothNoise(x, y + e, 0x2341316Cu).value - ClothNoise(x, y - e, 0x2341316Cu).value) / (2 * e) - at.slopeY));
			seam = std::max<double>(seam, std::abs(ClothNoise(x - 256, y - 256, 0x2341316Cu).value - at.value));
		}
		Check(low < -0.5 && low >= -0.75 && high > 0.5 && high <= 0.75, "the gusts' pattern uses its whole range", high, 0.75);
		Check(wrong < 0.02, "...its slope is right", wrong, 0.02);
		Check(seam < 1e-3, "...and it repeats every 256 without a seam", seam, 1e-3);
	}
	{  // Unrelenting Force, first and third word, at somebody 400 units in front, behind, and out of reach
		const auto shout = [](float a_range, const Vec3& a_place) {
			Field field;
			field.Add(ConeGust(At(0, 0, 100), { 0, 1, 0 }, a_range, 1500, 15));
			return Watch(field, a_place);
		};
		const Most first = shout(1000, At(0, 400, 90)), third = shout(10000, At(0, 400, 90));
		Check(first.push.y > 0.5f, "a shout's first word pushes a cloak 400 units ahead away from the mouth", first.push.y, 0.5);
		Check(std::abs(first.push.x) < 0.05f, "...and not to a side", first.push.x, 0.05);
		Check(Flat(third.push) > Flat(first.push) * 1.5f, "...the third word much harder", Flat(third.push), Flat(first.push) * 1.5);
		Check(first.when > 0.1f && first.when < 0.35f, "...when it gets there: 400 units at 1500 a second", first.when, 0.35);
		Check(first.last < 1.3f, "...and it is over a second later", first.last, 1.3);
		Check(Flat(shout(1000, At(0, -400, 90)).push) < 0.02f, "nobody behind the shouter is pushed", Flat(shout(1000, At(0, -400, 90)).push), 0.02);
		Check(Flat(shout(1000, At(0, 1400, 90)).push) == 0, "nor anybody past its reach", Flat(shout(1000, At(0, 1400, 90)).push));
	}
	{  // an explosion: away from it on every side, less further off
		const auto blast = [](const Vec3& a_place) {
			Field field;
			field.Add(BlastGust(At(0, 0), 500));
			return Watch(field, a_place).push;
		};
		const Vec3 east = blast(At(300, 0)), west = blast(At(-300, 0)), far = blast(At(1000, 0));
		Check(east.x > 0.5f && west.x < -0.5f, "an explosion pushes away on both sides", east.x, 0.5);
		Check(std::abs(east.x + west.x) < 0.01f, "...evenly", east.x + west.x, 0.01);
		Check(far.x > 0 && far.x < east.x * 0.5f, "...and less further off", far.x, east.x * 0.5);
	}
	{  // a dragon low overhead: its wake drags cloaks the way it flies
		Field field;
		GpuWind wind;
		float most = 0, least = 0;
		for (int i = 0; i < 240; ++i) {
			const float t = i / 60.0f;
			field.SetFlow(7, At(-3000 + 1600 * t, 100, 500), { 1600, 0, 0 });
			field.Step(1 / 60.0f);
			field.Fill(wind, camera);
			const Vec3 push = ClothPush(wind, At(0, 100, 0));
			most = std::max(most, push.x), least = std::min(least, push.x);
		}
		Check(most > 0.4f, "a dragon flying over drags cloaks along", most, 0.4);
		Check(least > -0.05f, "...never back towards where it came from", least, -0.05);
	}
	{  // the grass's list and this one agree: same reach, and eight at once stay under the cap
		Field field;
		GpuWind wind;
		for (int i = 0; i < 16; ++i)
			field.Add(Landing(At(static_cast<float>(i * 10) - 80, -200), true));
		float most = 0;
		for (int i = 0; i < 200; ++i) {
			field.Step(1 / 60.0f);
			field.Fill(wind, camera);
			most = std::max(most, Flat(ClothPush(wind, At(0, 100))));
		}
		Check(most <= kMostClothPush + 1e-4f && most > 2, "sixteen dragons landing at once push no more than the cap", most, kMostClothPush);
		Field again;
		again.Add(Landing(At(0, -200), true));
		Vec3 loud, wild, light;
		for (int i = 0; i < 60; ++i) {
			again.Step(1 / 60.0f);
			again.Fill(wind, camera);
			const Vec3 now = ClothForce(wind, At(0, 100), 1, 1);
			if (Length(now) > Length(loud))
				loud = now, wild = ClothForce(wind, At(0, 100), 1, 99), light = ClothForce(wind, At(0, 100), 0.02f, 1);
		}
		Check(Length(loud) > 100, "a landing's force on cloth", Length(loud), 100);
		Check(std::abs(Length(wild) - Length(loud) * 3) < 0.5f, "...no number in the settings file goes past three times it", Length(wild), Length(loud) * 3);
		Check(Length(light) <= 0.02f * kMostClothSpeedUp * 1.001f && Length(light) > 0, "...and the lightest cloth is not torn off", Length(light), 0.02f * kMostClothSpeedUp);
	}
	{  // numbers from a broken place or a broken list push nothing, never something that is not a number
		Field field;
		GpuWind wind;
		field.Add(BlastGust(At(0, 0), 500));
		for (int i = 0; i < 20; ++i)
			field.Step(1 / 60.0f);
		field.Fill(wind, camera);
		const float nan = std::numeric_limits<float>::quiet_NaN();
		Check(Length(ClothPush(wind, { nan, 0, 0 })) == 0, "a body that is nowhere is left alone");
		Check(Length(ClothForce(wind, At(100, 0), 1, 0)) == 0, "Cloth=0 pushes nothing");
		Check(Finite(ClothPush(wind, At(0, 0))), "right in the middle of an explosion the push is a number");
		wind.windOrigin[3] = 1e9f;
		Check(Finite(ClothPush(wind, At(100, 0))), "a list that says it is longer than it can be is read to its end only");
		wind.sources[0].motion[0] = nan;
		Check(Finite(ClothPush(wind, At(100, 0))), "a gust with a broken age pushes nothing");
		wind.ambient[2] = nan;
		Check(!ClothBlows({ .ambient = { 1, 0, nan, 0 } }) && Length(ClothWeather(wind, At(100, 0))) == 0, "a wind that is not a number blows nothing");
		field.SetWeather(1, 0);
		field.Step(1 / 60.0f);
		field.Fill(wind, camera);
		wind.gustOffset[2] = nan;
		Check(Finite(ClothWeather(wind, At(100, 0))), "nor does a broken pattern push with a number that is none");
	}
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
