// Dovakarn: runs the gusts' push on cloth (src/Dovakarn/ClothWind.h) without the game, from the same list of gusts the grass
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
	{  // still air and the weather's wind alone: hdtSMP64 blows that one itself, so none of it may come from here as well
		Field field;
		GpuWind wind;
		field.SetWeather(1, 0.5f);
		field.Step(1 / 60.0f);
		field.Fill(wind, camera);
		Check(Length(ClothPush(wind, At(0, 100))) == 0, "a storm with no gust in the air pushes nothing from here", Length(ClothPush(wind, At(0, 100))));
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
	}
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
