// Dovakarn: tests of the look (src/Dovakarn/LookAir.h) and of the real shaders that hold it, without the game: draws into textures only.
//   python tools/look/look-test.py [--weathers <file>]
// Every check is run a second time with a fault planted in the shader or in the numbers, and has to find it.
#include "../../src/Dovakarn/LookAir.h"
#include "gpu.h"

#include <functional>
#include <random>
#include <array>
#include <sstream>

using namespace DovakarnLook;
using Fault = std::pair<std::string, std::string>;

static int checks = 0, failed = 0;
static void Check(bool good, const std::string& what)
{
	++checks;
	failed += !good;
	std::printf("%s %s\n", good ? "ok  " : "FAIL", what.c_str());
}
template <class... A>
static std::string Text(const char* format, A... a)
{
	char out[400];
	std::snprintf(out, sizeof(out), format, a...);
	return out;
}

struct Case
{
	std::string name;
	Moment m;
};

// name cloudy rain snow, then for dawn, day, dusk, night: fog from, to, power, most, near colour, far colour, horizon, sky lower, sunlight, ambient
static std::vector<Case> Weathers(const char* path)
{
	std::vector<Case> cases;
	std::ifstream in(path ? path : "");
	const char* hours[]{ "dawn", "day", "dusk", "night" };
	for (std::string line; std::getline(in, line);) {
		std::istringstream words(line);
		std::string name;
		Kind kind;
		words >> name >> kind.cloudy >> kind.rain >> kind.snow;
		for (int h = 0; h < 4; ++h) {
			Moment m;
			m.grade = m.air = true;
			words >> m.fog.from >> m.fog.to >> m.fog.power >> m.fog.most;
			for (Rgb* c : { &m.fog.nearColour, &m.fog.farColour, &m.horizon, &m.skyLower, &m.sunlight, &m.ambient })
				for (float& e : *c)
					words >> e;
			m.kind = kind;
			m.hour = { float(h == 0), float(h == 1), float(h == 2), float(h == 3) };
			m.sun = h == 1 ? Rgb{ 0.5f, -0.3f, 0.81f } : h == 3 ? Rgb{ 0, 0.5f, -0.87f } : Rgb{ h ? -0.98f : 0.98f, 0.1f, 0.17f };
			if (words && m.fog.to > m.fog.from)
				cases.push_back({ name + " " + hours[h], m });
		}
	}
	return cases;
}

// Weathers nobody made: the rules have to hold for the next mod's too
static std::vector<Case> Invented(int count)
{
	std::mt19937 dice(85);
	std::uniform_real_distribution<float> one(0, 1);
	std::vector<Case> cases;
	const auto colour = [&] { return Rgb{ one(dice), one(dice), one(dice) }; };
	for (int i = 0; i < count; ++i) {
		Moment m;
		m.grade = m.air = true;
		m.fog.from = -4000 + 24000 * one(dice) * one(dice);
		m.fog.to = m.fog.from + 3000 + 300000 * one(dice) * one(dice);
		m.fog.power = 0.15f + 1.6f * one(dice);
		m.fog.most = 0.4f + 0.6f * one(dice);
		m.fog.nearColour = colour(), m.fog.farColour = colour(), m.horizon = colour(), m.skyLower = colour(), m.sunlight = colour(), m.ambient = colour();
		m.kind = { one(dice), one(dice) > 0.7f ? one(dice) : 0, one(dice) > 0.7f ? one(dice) : 0 };
		m.hour = HourOf(24 * one(dice), 5, 9, 17, 21);
		const float a = 6.283f * one(dice), z = 2 * one(dice) - 1;
		m.sun = { std::cos(a) * std::sqrt(1 - z * z), std::sin(a) * std::sqrt(1 - z * z), z };
		m.cameraHeight = -14000 + 54000 * one(dice);
		cases.push_back({ "invented " + std::to_string(i), m });
	}
	return cases;
}

static void Numbers(const std::vector<Case>& cases)
{
	const Tuning built;
	bool clear = true, falls = true, never = true, whole = true, soft = true;
	std::string where;
	float jump = 0;
	for (const auto& [name, m] : cases) {
		const GpuLook g = Fill(m, built);
		const float start = m.fog.Hidden(kStart);
		Rgb last{ 1, 1, 1 };
		for (const float up : { -0.3f, 0.0f, 0.2f })
			for (float d = 200; d < 400000; d *= 1.03f) {
				const Rgb t = Through(g, d, up), veil = Added(g, d, up);
				if (d <= kStart && t != Rgb{ 1, 1, 1 })
					clear = false, where = name;
				if (d <= 210)
					last = t;
				for (int i = 0; i < 3; ++i) {
					whole = whole && std::isfinite(t[i]) && std::isfinite(veil[i]) && t[i] >= 0 && t[i] <= 1 && veil[i] >= 0 && veil[i] <= 1.001f;
					falls = falls && t[i] <= last[i] + 1e-5f;
					never = never && (1 - start) * t[i] <= 1 - m.fog.Hidden(std::max(d, kStart)) + 1e-4f;
				}
				last = t;
			}
		// What a step of 100 units past the start hides more than the step before it (the game's own fog may be steep there: that is not ours)
		const float gameStep = m.fog.Hidden(kStart + 100) - start;
		jump = std::max(jump, (1 - start) * (1 - Through(g, kStart + 100)[2]) - std::max(gameStep, 0.0f));
	}
	soft = jump < 0.004f;
	Check(clear, "nothing of our air up to 12,000 units in " + std::to_string(cases.size()) + " skies" + (clear ? "" : ": " + where));
	Check(falls, "it only gets thicker with distance");
	Check(never, "never clearer than the weather itself out there");
	Check(whole, "no number gone wrong, no colour out of range");
	Check(soft, Text("it starts softly: the first 100 units past the start hide at most %.2f%% more", jump * 100));

	Tuning off = built;
	off.air = 0;
	const Fog same = Follow(Fill(cases[0].m, off), cases[0].m.fog);
	Check(same.from == cases[0].m.fog.from && same.to == cases[0].m.fog.to && same.nearColour == cases[0].m.fog.nearColour, "Air=0 leaves the sky's own fog alone");
	Moment inside = cases[0].m;
	inside.grade = inside.air = false;
	GpuLook g = Fill(inside, built);
	Check(g.grade[0] == 0 && g.airShape[2] == 0 && g.sharpen[3] == 0 && g.parts[0] == 0 && g.parts[1] == 0 && g.parts[3] == 0, "indoors, on the map and behind a loading screen all of it is off but the sky's dither");
	Moment night = cases[0].m;
	night.hour = { 0, 0, 0, 1 };
	Check(Fill(night, built).grade[0] == 0, "no day grade at night");
	float worst = 0, before = -1;
	Moment turn;
	turn.grade = true, turn.sunlight = { 1, 1, 1 };
	for (float hour = 0; hour <= 24; hour += 1 / 60.0f) {
		turn.hour = HourOf(hour, 5, 9, 17, 21);
		const float now = DayGrade(turn, built), sum = turn.hour.dawn + turn.hour.day + turn.hour.dusk + turn.hour.night;
		if (before >= 0)
			worst = std::max({ worst, std::abs(now - before), std::abs(sum - 1) });
		before = now;
	}
	Check(worst < 0.02f, Text("the day grade comes and goes with the sun: at most %.1f%% a minute of the game", worst * 100));
}

// How far what water and effects show is from what the land beside them shows
static void Gaps(const std::vector<Case>& cases)
{
	const float distances[]{ 6000, 12000, 25000, 46000, 100000 };
	const char* kinds[]{ "clear", "cloudy", "rain", "snow" };
	std::printf("\nWater and effects against the land behind them, in hundredths of what is hidden (mean and worst), then the light they add, in steps of 255 (mean and worst):\n%-8s", "");
	for (const float d : distances)
		std::printf(" %24.0f", d);
	std::printf("\n");
	float worst25 = 0, inside = 0;
	for (int kind = 0; kind < 4; ++kind) {
		std::printf("%-8s", kinds[kind]);
		for (const float d : distances) {
			double sum = 0, most = 0, light = 0, mostLight = 0;
			int n = 0;
			for (const auto& [name, m] : cases) {
				const int is = m.kind.snow > 0.5f ? 3 : m.kind.rain > 0.5f ? 2 : m.kind.cloudy > 0.5f ? 1 : 0;
				if (is != kind || m.horizon == Rgb{})
					continue;
				const GpuLook g = Fill(m, {});
				const Fog fog = Follow(g, m.fog);
				const float start = m.fog.Hidden(std::min(d, kStart)), theirs = fog.Hidden(d);
				const Rgb through = Through(g, d), more = Added(g, d), own = m.fog.Colour(start), with = fog.Colour(theirs);
				double apart = 0, lit = 0;
				for (int i = 0; i < 3; ++i) {
					apart += std::abs((1 - (1 - start) * through[i]) - theirs) / 3;
					lit += std::abs(through[i] * start * own[i] + more[i] - theirs * with[i]) * 255 / 3;
				}
				sum += apart, most = std::max(most, apart), light += lit, mostLight = std::max(mostLight, lit), ++n;
			}
			std::printf("  %4.1f %4.1f  %5.1f %5.1f", 100 * sum / std::max(n, 1), 100 * most, light / std::max(n, 1), mostLight);
			if (d == 25000 || d == 46000)
				worst25 = std::max(worst25, float(sum / std::max(n, 1)));
			if (d == 6000 || d == 12000)
				inside = std::max(inside, float(sum / std::max(n, 1)));
		}
		std::printf("\n");
	}
	std::printf("\n");
	Check(worst25 < 0.08f, Text("water and effects follow our air: on average at most %.1f%% apart at 25,000 and 46,000 in any kind of weather", worst25 * 100));
	Check(inside < 0.03f, Text("and stay by the game's own fog nearer than 12,000: on average at most %.1f%% apart", inside * 100));
}

struct Picture
{
	UINT width = 192, height = 96;
	float tanX = 0.92f, tanY = 0.52f;
	std::vector<float> light, depth, range, fogged;  // fogged: the distance as the game's own fog measures it
	Texture lightTexture, depthTexture;
	Camera camera{ { 0, 0, 0 }, 0.7f, 0.05f, tanX, tanY, 15, 353840, 1 };

	Picture()
	{
		std::mt19937 dice(7);
		std::uniform_real_distribution<float> one(0, 1);
		for (UINT y = 0; y < height; ++y)
			for (UINT x = 0; x < width; ++x) {
				const float sx = ((x + 0.5f) / width * 2 - 1) * tanX, sy = (1 - (y + 0.5f) / height * 2) * tanY;
				// Every distance, evenly on a scale that doubles; a tenth of it just before and just past the start
				const float r = one(dice) < 0.1f ? 11900 + 200 * one(dice) : 60 * std::pow(5000.0f, one(dice));
				range.push_back(r);
				depth.push_back(camera.Depth(r / std::sqrt(1 + sx * sx + sy * sy)));
				const float n = camera.near_, f = camera.far_;
				fogged.push_back(2 * n * f / (f + n - (2 * (1.01f * depth.back() - 0.01f) - 1) * (f - n)));
				for (int i = 0; i < 3; ++i)
					light.push_back(1.8f * one(dice) * one(dice));
				light.push_back(1);
			}
		lightTexture = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), 16);
		depthTexture = MakeTexture(width, height, DXGI_FORMAT_R32_FLOAT, depth.data(), 4);
	}
};

struct Haze
{
	const Picture& picture;
	ComPtr<ID3D11PixelShader> pixel;
	Texture white = Flat(1, 1, 1, 1), black = Flat(0);
	ComPtr<ID3D11Buffer> perFrame, none;

	Haze(const Picture& p, bool look, const Fault& fault = {}) :
		picture(p)
	{
		std::vector<D3D_SHADER_MACRO> defines{ { "APPLY_FOG", nullptr } };
		if (look)
			defines.push_back({ "LOOK", nullptr });
		pixel = Pixel("ISSAOComposite.hlsl", defines, fault);
		perFrame = Constants(p.camera.frame, sizeof(p.camera.frame));
		const float zeros[256][4]{};
		none = Constants(zeros, sizeof(zeros));
	}
	std::vector<float> Draw(const Fog& fog, const GpuLook& look) const
	{
		float c[11][4]{};
		const float over = 1.0f / (fog.to - fog.from);
		const float numbers[4]{ over * fog.from, over, fog.power, fog.most };
		std::memcpy(c[0], numbers, 16);
		std::memcpy(c[1], fog.nearColour.data(), 12), std::memcpy(c[2], fog.farColour.data(), 12);
		c[1][3] = 1 / 1.2f;
		c[3][0] = picture.camera.near_, c[3][1] = picture.camera.far_;
		const auto own = Constants(c, sizeof(c)), b13 = Constants(&look, sizeof(look));
		return ReadBack(::Draw(pixel.Get(), picture.width, picture.height,
			{ { 0, &picture.lightTexture }, { 1, &white }, { 2, &picture.depthTexture }, { 3, &black }, { 4, &black }, { 5, &white }, { 6, &black } },
			{ { 2, own.Get() }, { 5, none.Get() }, { 6, none.Get() }, { 12, perFrame.Get() }, { 13, b13.Get() } }));
	}
};

static std::string HazeWrong(const Picture& picture, const std::vector<Case>& cases, const Fault& fault = {})
{
	const Haze today(picture, false), ours(picture, true, fault);
	float same = 0, edge = 0, beyond = 0, storm = 0;
	std::string worst, where, shown;
	for (const auto& [name, m] : cases) {
		const GpuLook g = Fill(m, {});
		const auto a = today.Draw(m.fog, {}), b = ours.Draw(Follow(g, m.fog), g);
		for (std::size_t i = 0; i < picture.range.size(); ++i) {
			const float r = picture.range[i];
			for (int c = 0; c < 3; ++c) {
				const float apart = std::abs(a[i * 4 + c] - b[i * 4 + c]);
				if (!std::isfinite(b[i * 4 + c]))
					return "not a number in " + name;
				if (r < kStart - 3 && apart > same)
					same = apart, worst = name + Text(" at %.0f units", r);
				if (r >= kStart - 3 && r < kStart + 60)
					{
						if (apart > edge)
							where = name + Text(" at %.0f units", r);
						edge = std::max(edge, apart);
					}
				if (r > 60000)
					beyond = std::max(beyond, apart);
				// What the weather hides altogether stays hidden, its shape in the colour of the air before it too
				if (r > kStart && 1 - m.fog.Hidden(picture.fogged[i]) < 0.01f * (1 - m.fog.Hidden(picture.fogged[i] * kStart / r)) && apart > storm)
					storm = apart, shown = name + Text(" at %.0f units", r);
			}
		}
	}
	std::printf("     inside 12,000 at most %.3f of a step of 255 apart, at the start %.2f, past 60,000 up to %.0f; where the weather hides everything %.1f\n", same * 255, edge * 255, beyond * 255, storm * 255);
	if (same * 255 > 0.02f)
		return Text("%.3f of a step in ", same * 255) + worst;
	if (edge * 255 > 1.5f)
		return Text("a step of %.1f at the start: ", edge * 255) + where;
	if (beyond * 255 < 5)
		return "no air at all";
	if (storm * 255 > 3)
		return Text("%.0f steps where the weather hides everything: ", storm * 255) + shown;
	// And with the numbers off it is today's picture, everywhere
	const auto& m = cases[0].m;
	const auto a = today.Draw(m.fog, {}), b = ours.Draw(m.fog, {});
	for (std::size_t i = 0; i < a.size(); ++i)
		if (std::abs(a[i] - b[i]) * 255 > 0.02f)
			return "off is not off";
	return "";
}

struct Tone
{
	ComPtr<ID3D11PixelShader> pixel;
	Tone(bool look, bool fade, const Fault& fault = {})
	{
		std::vector<D3D_SHADER_MACRO> defines{ { "BLEND", nullptr } };
		if (fade)
			defines.push_back({ "FADE", nullptr });
		if (look)
			defines.push_back({ "LOOK", nullptr });
		pixel = Pixel("ISHDR.hlsl", defines, fault);
	}
	bool filmic = false;  // the players' game: Azurite Weathers III.ini sets bUseFilmicCurve=1 and fFilmicWhiteScale=10
	float saturation = 0.8f, brightness = 1.5f;
	const Texture* depth = nullptr;
	const GpuRoof* roof = nullptr;  // what the DLL binds under deep roofs (Look::BindDeepRoofs)
	ID3D11ShaderResourceView* roofs = nullptr;
	ID3D11SamplerState* wraps = nullptr;
	std::vector<float> Draw(const Texture& scene, const GpuLook& look, const float (&fade)[4]) const
	{
		float c[23][4]{}, frame[45][4]{};
		const float zeros[256][4]{};
		c[2][1] = filmic ? 1.04f : 1, c[2][2] = filmic, c[3][0] = saturation, c[3][2] = 1, c[3][3] = brightness;
		std::memcpy(c[1], fade, 16);
		for (int row : { 0, 4, 5 })  // wherever this build of the shader keeps its fade: the same in both
			std::memcpy(c[row == 0 ? 0 : row], fade, 16);
		frame[42][0] = 1;
		for (int i = 0; i < 4; ++i)
			frame[43][i] = frame[44][i] = 1;
		const auto own = Constants(c, sizeof(c)), b12 = Constants(frame, sizeof(frame)), b13 = Constants(&look, sizeof(look)), none = Constants(zeros, sizeof(zeros));
		const Texture black = Flat(0), white = Flat(1, 1, 1, 1);
		std::map<UINT, ID3D11Buffer*> buffers{ { 2, own.Get() }, { 5, none.Get() }, { 6, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } };
		ComPtr<ID3D11Buffer> b10;
		if (roof)
			b10 = Constants(roof, sizeof(*roof)), buffers[10] = b10.Get();
		return ReadBack(::Draw(pixel.Get(), scene.width, scene.height, { { 0, &black }, { 1, &scene }, { 2, &white }, { 17, depth ? depth : &black } }, buffers, nullptr, [&] {
			if (roof)
				context->PSSetShaderResources(102, 1, &roofs), context->PSSetSamplers(13, 1, &wraps);
		}));
	}
};

static std::string ToneWrong(const Fault& fault = {})
{
	// Left to right darker to brighter; the first row grey, the others gold, green, blue, red, snow in shade
	const float tints[6][3]{ { 1, 1, 1 }, { 1, 0.72f, 0.3f }, { 0.55f, 0.8f, 0.35f }, { 0.45f, 0.65f, 1 }, { 1, 0.25f, 0.15f }, { 0.75f, 0.85f, 1 } };
	constexpr UINT w = 512;
	std::vector<float> scene;
	for (const auto& tint : tints)
		for (UINT x = 0; x < w; ++x) {
			for (const float t : tint)
				scene.push_back(t * 3.0f * x / (w - 1));
			scene.push_back(1);
		}
	const Texture texture = MakeTexture(w, 6, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), 16);
	Moment m;
	m.grade = true, m.sunlight = { 1, 1, 1 };
	const GpuLook day = Fill(m, {}), off;
	const float noFade[4]{}, half[4]{ 0, 0, 0, 0.5f };
	const Tone today(false, false), ours(true, false, fault);
	const auto a = today.Draw(texture, off, noFade), b = ours.Draw(texture, day, noFade), c = ours.Draw(texture, off, noFade);
	for (std::size_t i = 0; i < a.size(); ++i)
		if (std::abs(a[i] - c[i]) * 255 > 0.02f)
			return "off is not off";
	for (UINT y = 0; y < 6; ++y)
		for (UINT x = 0; x < w; ++x) {
			const float* p = &b[(y * w + x) * 4];
			const float* was = &a[(y * w + x) * 4];
			for (int i = 0; i < 3; ++i) {
				if (!(p[i] >= 0 && p[i] <= 1.0001f))
					return Text("out of range: %.3f", p[i]);
				if (x && p[i] < p[i - 4] - 0.0005f)
					return Text("brighter light comes out darker in row %u at %.2f", y, 3.0f * x / (w - 1));
			}
			// What is not bright keeps its brightness: a wall by a torch, a face in shade
			const auto bright = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
			if (std::max({ was[0], was[1], was[2] }) < 0.6f && std::min({ was[0], was[1], was[2] }) > 0.01f && std::abs(bright(p) - bright(was)) * 255 > 0.6f)
				return Text("what is not bright is %.1f steps darker or lighter", (bright(p) - bright(was)) * 255);
			// Up to a little past white the colour keeps its hue: which channel leads, and by about how much
			if (x > 20 && scene[(y * w + x) * 4] < 0.9f && was[0] > was[2] + 0.05f && was[0] < 0.95f && p[0] <= p[2])
				return "a warm colour lost its warmth";
		}
	// Where today's grey is a tenth, a half, white, and half as bright again
	const auto where = [&](float light) { UINT x = 0; while (x + 1 < w && a[x * 4] < light) ++x; return x; };
	const float at[4]{ b[where(0.1f) * 4], b[where(0.5f) * 4], b[where(1) * 4], b[where(1.45f) * 4] };
	std::printf("     what is 26, 128, 255 and 370 of 255 today comes out as %.0f %.0f %.0f %.0f\n", at[0] * 255, at[1] * 255, at[2] * 255, at[3] * 255);
	if (b[0] != a[0])
		return "black is not black";
	if (!(at[2] < 0.93f && at[2] > 0.8f && at[3] > at[2] + 0.02f))
		return "no soft top";
	const Tone fadeToday(false, true), fadeOurs(true, true, fault);
	const auto fa = fadeToday.Draw(texture, off, half), fb = fadeOurs.Draw(texture, off, half);
	for (std::size_t i = 0; i < fa.size(); ++i)
		if (std::abs(fa[i] - fb[i]) * 255 > 0.02f)
			return "a fade is not what it was";
	return "";
}

/** Fire and what it lights, near and far, at every hour, through the curve the players have. */
static std::string FireWrong(const std::vector<Case>& cases, const Fault& fault = {}, bool talk = false)
{
	struct Row
	{
		const char* what;
		Rgb thing;         // what it reflects, or shines with itself
		Rgb light;         // 1, 1, 1: its own
		float most;        // the light goes from nothing to this
		bool fire, distant, byDay = false;
	};
	constexpr Rgb kOwn{ 1, 1, 1 }, kLamp{ 1, 0.56f, 0.15f };
	const Row rows[]{
		{ "a white wall by a brazier", { 0.8f, 0.8f, 0.8f }, kLamp, 2.4f, true, false },
		{ "planks by a brazier", { 0.67f, 0.59f, 0.49f }, kLamp, 2.8f, true, false },
		{ "grey stone by a brazier", { 0.35f, 0.35f, 0.36f }, kLamp, 3.2f, true, false },
		{ "a face by a brazier", { 0.75f, 0.55f, 0.45f }, kLamp, 2.4f, true, false },
		{ "the body of a flame", { 0.72f, 0.45f, 0.18f }, kOwn, 3.4f, true, false },
		{ "a flame in front of the sky", { 0.72f, 0.45f, 0.18f }, kOwn, 2.6f, true, true },
		{ "the hot heart of a fire", { 1, 0.66f, 0.3f }, kOwn, 16, false, false },
		{ "snow by day", { 0.9f, 0.92f, 1 }, { 1, 0.85f, 0.72f }, 2.5f, false, false },
		{ "snow by night", { 0.9f, 0.92f, 1 }, { 0.17f, 0.2f, 0.31f }, 3, false, false },
		{ "white cloth", { 0.9f, 0.88f, 0.84f }, kOwn, 3, false, false },
		{ "a lamp's light nobody made orange", { 0.8f, 0.8f, 0.8f }, { 0.98f, 0.85f, 0.6f }, 3, false, false },
		{ "grass by day", { 0.55f, 0.6f, 0.3f }, { 1, 0.85f, 0.72f }, 2, false, false },
		{ "blood", { 0.6f, 0.05f, 0.04f }, kOwn, 4, false, false },
		{ "a pink flower", { 0.8f, 0.35f, 0.5f }, kOwn, 3, false, false },
		{ "a blue light", { 0.3f, 0.5f, 1 }, kOwn, 4, false, false },
		{ "far land at sunset", { 0.76f, 0.38f, 0.32f }, kOwn, 1, false, true },
		{ "clouds at sunset", { 1, 0.55f, 0.35f }, kOwn, 1.05f, false, true },
		// 1.6: the noon sun at two thirds, as Land leaves it, and the sky's light with it
		{ "pale wood in the noon sun", { 0.9f, 0.8f, 0.65f }, { 1, 0.85f, 0.72f }, 1.6f, false, false, true },
		{ "autumn leaves in the noon sun", { 0.8f, 0.45f, 0.15f }, { 1, 0.85f, 0.72f }, 1.6f, false, false, true },
		{ "a tanned face in the noon sun", { 0.8f, 0.58f, 0.45f }, { 1, 0.85f, 0.72f }, 1.6f, false, false, true },
	};
	constexpr UINT w = 512, count = static_cast<UINT>(std::size(rows));
	std::vector<Rgb> skies;  // the last rows: what the real weathers have in the sky and in front of far land, every hour of the day
	for (const auto& [name, m] : cases)
		for (const Rgb& c : { m.horizon, m.skyLower, m.fog.farColour })
			skies.push_back(c);
	const UINT more = static_cast<UINT>((skies.size() + w - 1) / w);
	std::vector<float> scene, away;
	for (UINT y = 0; y < count + more; ++y)
		for (UINT x = 0; x < w; ++x) {
			Rgb c{};
			const std::size_t at = std::size_t(y - count) * w + x;
			for (int i = 0; i < 3; ++i)
				c[i] = y < count ? rows[y].thing[i] * rows[y].light[i] * rows[y].most * x / (w - 1) : at < skies.size() ? skies[at][i] : 0;
			scene.insert(scene.end(), { c[0], c[1], c[2], 1 });
			const float far_ = 353840, near_ = 15, units = 2500 + 6000.0f * x / w;
			away.push_back(y < count && !rows[y].distant ? far_ / (far_ - near_) * (1 - near_ / units) : y == 15 ? far_ / (far_ - near_) * (1 - near_ / 30000) : 1);
		}
	const Texture texture = MakeTexture(w, count + more, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), 16), depth = MakeTexture(w, count + more, DXGI_FORMAT_R32_FLOAT, away.data(), 4);
	Tone tone(true, false, fault);
	tone.depth = &depth;
	const float noFade[4]{};

	// The hours: 1 am; 7 pm, the sun just down; indoors; a sunset with the sun still up; noon
	Moment night, dusk, indoors, low, noon;
	night.flames = dusk.flames = indoors.flames = low.flames = noon.flames = true;
	night.sunlight = { 0.17f, 0.2f, 0.31f }, dusk.sunlight = { 1, 0.51f, 0.21f };
	low.sunUp = 0.5f, low.sunlight = { 1, 0.68f, 0.46f };
	noon.sunUp = 1, noon.sunlight = { 1, 0.85f, 0.72f };
	const auto light = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
	for (const bool filmic : { true, false })
		for (const auto& [hour, m, saturation, brightness] : { std::tuple{ "at night", &night, 0.74f, 1.0f }, { "at dusk", &dusk, 0.8f, 1.4f }, { "indoors", &indoors, 0.8f, 1.2f }, { "in a low sun", &low, 0.8f, 1.4f }, { "at noon", &noon, 0.8f, 1.4f } }) {
			tone.filmic = filmic, tone.saturation = saturation, tone.brightness = brightness;
			Tuning none;
			none.flame = 0;
			const auto was = tone.Draw(texture, {}, noFade), off = tone.Draw(texture, Fill(*m, none), noFade), is = tone.Draw(texture, Fill(*m, {}), noFade);
			for (std::size_t i = 0; i < was.size(); ++i)
				if (was[i] != off[i])
					return std::string("off is not off ") + hour;
			for (UINT y = 0; y < count + more; ++y) {
				if (y < count && rows[y].byDay && m != &noon && m != &low)
					continue;
				const bool fire = y < count && rows[y].fire && m != &low && (m != &noon || !rows[y].distant);
				const std::string what = std::string(y < count ? rows[y].what : "a real weather's sky") + " " + hour;
				float palest = 0, reddest = 1, darkest = 1, before = 0, changed = 0;
				for (UINT x = 0; x < w; ++x) {
					const float *a = &was[(y * w + x) * 4], *p = &is[(y * w + x) * 4];
					const float seen = y < count ? rows[y].thing[0] * rows[y].light[0] * rows[y].most * x / (w - 1) : 0;
					if (!fire || (m == &noon && seen < 1.49f)) {  // by day only what is brighter than anything the sun shines on
						for (int i = 0; i < 3; ++i)
							changed = std::max(changed, y == 6 ? 0 : std::abs(a[i] - p[i]) * 255);
						if (y == 6 && x > w * 0.45f && std::abs(light(a) - light(p)) * 255 > 0.5f)
							return what + " does not burn white";
						continue;
					}
					if ((y == 5 && seen < 1.65f) || (m == &noon && seen < 2.25f))  // before a sky it has to be brighter than one, by day than the sun on pale wood, and goes over from today's white
						continue;
					if (x && p[0] < p[-4] - 0.0005f)
						return what + Text(" gets darker as its light gets brighter, at %.2f", rows[y].most * x / (w - 1));
					if ((seen <= 2 && p[0] > 1.0001f) || p[1] > p[0] || p[2] > p[1] + 1e-4f)  // above twice white it goes over into the white heart
						return what + Text(" is no colour of fire: %.2f %.2f %.2f", p[0], p[1], p[2]);
					if (m == &noon || p[0] < 0.4f || (y == 4 && seen > 1.6f))
						continue;
					if (p[1] / p[0] < a[1] / a[0] - 0.01f)  // the curve itself reddens what is dim
						reddest = std::min(reddest, p[1] / p[0]);
					palest = std::max(palest, p[1] / p[0]), darkest = std::min(darkest, light(p) / light(a)), before = std::max(before, std::min(1.0f, a[1]) / std::min(1.0f, a[0]));
				}
				if (changed > 0.02f)
					return what + Text(" changed by %.1f of 255", changed);
				if (!fire || m == &noon)
					continue;
				if (talk && filmic)
					std::printf("     %-42s green is %.2f to %.2f of red (without: up to %.2f), at least %.0f%% as bright\n", what.c_str(), reddest, palest, before, darkest * 100);
				// 0.50 is 1,850 K, 0.66 is 2,700 K on a screen; the fires' own yellow inside is a little paler
				if (palest > (y >= 4 ? 0.78f : 0.70f))
					return what + Text(" is still too pale: green %.2f of red", palest);
				if (reddest < 0.49f)
					return what + Text(" is red, not orange: green %.2f of red", reddest);
			}
		}

	// A game that hands over no depth: the sky stays
	tone.depth = nullptr, tone.filmic = true, tone.saturation = 0.8f, tone.brightness = 1.4f;
	const auto was = tone.Draw(texture, {}, noFade), is = tone.Draw(texture, Fill(dusk, {}), noFade);
	for (std::size_t i = std::size_t(count) * w * 4; i < was.size(); ++i)
		if (std::abs(was[i] - is[i]) * 255 > 0.02f)
			return "with no depth a real weather's sky changed";

	// It comes with the dark and goes with the light, never in a step
	float step = 0, atSeven = 0, atSix = 1;
	for (int minute = 0; minute < 24 * 60; ++minute) {
		const auto at = [&](int now) {
			Moment m = dusk;
			m.sunUp = HourOf((now % 1440) / 60.0f, 5, 9, 17, 21).day;
			for (int i = 0; i < 3; ++i)
				m.sunlight[i] = Mix(dusk.sunlight[i], noon.sunlight[i], m.sunUp);
			return Fill(m, {}).fire[0];
		};
		step = std::max(step, std::abs(at(minute + 1) - at(minute)));
		if (minute == 19 * 60)
			atSeven = at(minute);
		if (minute == 18 * 60)
			atSix = at(minute);
	}
	if (step > 0.08f || atSeven != 1 || atSix > 0.01f)  // (a minute of the game is three seconds)
		return Text("it does not follow the sun: %.3f a minute, %.2f at 7 pm, %.2f at 6 pm", step, atSeven, atSix);
	Moment map = night;
	map.flames = false;
	if (Fill(map, {}).fire[0] != 0)
		return "it is on behind a loading screen or on the map";
	return "";
}

static void Lights(const std::vector<Case>& cases)
{
	float least = 1, most = 0, step = 0;
	bool sun = true, moon = true, others = true;
	float white = 0, storm = 1;
	for (const auto& [name, m] : cases) {
		auto left = Land(m, {});
		// The light of a white fog is a rule of its own
		const float fog = FogLight(m, {});
		left.sky /= fog;
		others &= fog >= 1 && fog <= 3 && (m.hour.night < 1 || fog == 1) && (m.fog.Hidden(15000) > 0.5f || fog == 1);
		if (name == "SkyrimFog day" || name == "RiftenOvercastFog day")
			white = white == 0 ? fog : std::min(white, fog);
		if (name.starts_with("SkyrimStorm"))
			storm = std::max(storm, fog);
		least = std::min({ least, left.sun, left.sky }), most = std::max({ most, m.hour.night > 0 ? 0 : left.sun, left.sky });
		sun &= (m.hour.night > 0 || left.sun <= 1) && (m.hour.day < 1 || left.sky >= left.sun);
		if (m.hour.night == 1)
			moon &= left.sun == Tuning{}.moon;
		Tuning off;
		off.land = 0, off.moon = 1, off.fogLight = 0;
		const auto none = Land(m, off);
		if (none.sun != 1 || none.sky != 1)
			least = -1;
	}
	Moment turn = cases[0].m;
	for (int minute = 0; minute < 24 * 60; ++minute) {
		const auto at = [&](int now) { turn.hour = HourOf((now % 1440) / 60.0f, 5, 9, 17, 21); return Land(turn, {}); };
		const auto a = at(minute), b = at(minute + 1);
		step = std::max({ step, std::abs(a.sun - b.sun), std::abs(a.sky - b.sky) });
	}
	const auto indoors = Land(Moment{}, {});
	Check(least >= 0.5f && most <= 1.25f, "the land keeps at least half of each light and gets a quarter more at most, and Land=0, Moon=1, FogLight=0 changes nothing" + Text(" (%.2f", least) + Text(" to %.2f)", most));
	Check(sun && moon, "the sun is only ever taken down, by day never less than the sky's light, and the moon's light is what Moon says");
	Check(others && (white == 0 || (white > 2.5f && white <= 3 && storm < 1.01f)), Text("a white fog lights the land up to %.2f times as strong, a storm %.2f, one sees through and any night none", white, storm));
	Check(step < 0.01f, "it comes and goes with the sun" + Text(": at most %.1f%% a minute of the game", step * 100));
	Check(indoors.sun == 1 && indoors.sky == 1 && Fill(Moment{}, {}).fogFar[3] == 1, "indoors, on the map and behind a loading screen every light is the game's");
}

/** The colour of the light in a white fog (src/Hooks.cpp hands every colour of the sky's light to Land(...).Sky). */
static std::string FogColourWrong(const std::vector<Case>& cases, const std::function<Rgb(const LandLight&, const Rgb&)>& sky, bool talk = false)
{
	// Skyrim's own white fog by day (0C821E SkyrimFog), whatever list the test was given
	Moment fog;
	fog.grade = fog.air = true;
	fog.fog = { 0, 15000, 0.6f, 1, { 160 / 255.0f, 181 / 255.0f, 201 / 255.0f }, { 160 / 255.0f, 181 / 255.0f, 201 / 255.0f } };
	fog.sunlight = { 106 / 255.0f, 106 / 255.0f, 106 / 255.0f }, fog.ambient = { 46 / 255.0f, 61 / 255.0f, 92 / 255.0f };
	std::vector<Case> all{ { "the white fog", fog } };
	all.insert(all.end(), cases.begin(), cases.end());

	const Rgb birch{ 0.62f, 0.61f, 0.58f }, rock{ 0.3f, 0.3f, 0.3f };
	float worst = 0, was = 0;
	for (const auto& [name, m] : all) {
		const auto land = Land(m, {});
		const float white = WhiteFog(m);
		// The sky's light comes as six colours, one from each side: some bluer, some darker
		for (const Rgb& side : { m.ambient, Rgb{ m.ambient[0] * 0.5f, m.ambient[1] * 0.6f, m.ambient[2] * 0.9f }, Rgb{ m.ambient[0] * 1.6f, m.ambient[1] * 1.4f, m.ambient[2] * 1.2f } }) {
			const Rgb lit = sky(land, side);
			if (std::abs(Light(lit) - Light(side) * land.sky) > 1e-4f)
				return name + Text(": the light is %.3f bright and should be %.3f", Light(lit), Light(side) * land.sky);
			if (white == 0)
				for (int i = 0; i < 3; ++i)
					if (lit[i] != side[i] * land.sky)
						return name + ": no white fog, and the light has another colour";
			if (white < 1 || Light(side) <= 0)
				continue;
			// Trunk and rock out of the sun have their own colour times the fog's; in Skyrim's own fog with a good part of its grey sun on them too
			const float fogs = m.fog.farColour[2] / m.fog.farColour[0];
			for (const Rgb& own : { birch, rock })
				for (float sun : { 0.0f, 0.3f, 0.6f }) {
					if (sun > 0 && name != all[0].name)
						break;
					const auto part = [&](int i, const Rgb& s) { return own[i] * (m.sunlight[i] * land.sun * sun + s[i]); };
					const Rgb plain{ side[0] * land.sky, side[1] * land.sky, side[2] * land.sky };
					const float want = own[2] / own[0] * fogs;
					worst = std::max(worst, std::abs(part(2, lit) / part(0, lit) / want - 1)), was = std::max(was, std::abs(part(2, plain) / part(0, plain) / want - 1));
				}
		}
		Tuning off;
		off.fogLight = 0;
		const Rgb none = sky(Land(m, off), m.ambient);
		for (int i = 0; i < 3; ++i)
			if (none[i] != m.ambient[i] * Land(m, off).sky)
				return name + ": FogLight=0 leaves the fog's colour in the light";
	}
	if (talk)
		std::printf("     a birch and a grey rock in white fog: blue over red at most %.0f%% off their own colour times the fog's; it was %.0f%%\n", worst * 100, was * 100);
	if (worst > 0.10f)
		return Text("in a white fog blue over red is %.0f%% off", worst * 100);

	// The fog comes and goes with the weather's own change: never in a step
	float step = 0;
	Moment clear = fog;
	clear.fog = { 5000, 320000, 0.5f, 1, { 0.33f, 0.4f, 0.5f }, { 0.33f, 0.4f, 0.5f } };
	const auto at = [&](float changed) {
		Moment m = fog;
		m.fog = { Mix(clear.fog.from, fog.fog.from, changed), Mix(clear.fog.to, fog.fog.to, changed), Mix(clear.fog.power, fog.fog.power, changed), 1, Mix(clear.fog.nearColour, fog.fog.nearColour, changed), Mix(clear.fog.farColour, fog.fog.farColour, changed) };
		return sky(Land(m, {}), m.ambient);
	};
	for (int i = 0; i < 200; ++i) {
		const Rgb now = at(i / 200.0f), next = at((i + 1) / 200.0f);
		step = std::max(step, std::abs(next[2] / next[0] - now[2] / now[0]));
	}
	if (step > 0.1f)
		return Text("the light's colour jumps while the fog comes: blue over red by %.2f in a step of 200", step);
	return "";
}

using LampRule = std::function<LampLeft(float strength, float reach, float sky, float daylight, const Tuning& t)>;
using DaylightRule = std::function<float(float sunUp, const Rgb& sunlight)>;

/** Lamps and fires by day (src/Dovakarn/DayFire.cpp hands every light that stands out of doors to these two). */
static std::string DayFireWrong(const std::vector<Case>& cases, const LampRule& lamp = LampByDay, const DaylightRule& daylight = Daylight, bool talk = false)
{
	constexpr float kForge = 4.1f, kForgeReach = 593, kTorch = 1.1f, kTorchReach = 300;  // Windhelm's forge and a torch on a wall, as our plugin has them
	const Tuning t;
	Tuning off;
	off.dayFire = 0;
	std::vector<Rgb> suns{ { 1, 1, 1 }, { 0.42f, 0.42f, 0.42f }, { 0, 0, 0 } };
	for (const auto& [name, m] : cases)
		suns.push_back(m.sunlight);
	const auto whole = [](const LampLeft& left) { return left.strength == 1 && left.reach == 1; };

	for (float strength = 0.1f; strength < 14; strength *= 1.3f)
		for (float reach = 60; reach < 2000; reach *= 1.4f) {
			for (float day : { 0.0f, 0.3f, 0.55f, 1.0f })
				for (int seen = 0; seen <= 16; ++seen) {
					const float sky = seen / 16.0f;
					const auto left = lamp(strength, reach, sky, day, t);
					if (!whole(lamp(strength, reach, sky, day, off)))
						return "off is not off";
					if ((day == 0 || sky <= t.dayFireShade) && !whole(left))
						return Text("a lamp in the dark loses light: daylight %.2f, %.0f%% of the sky", day, sky * 100);
					if (!(left.strength > 0 && left.strength <= 1 && left.reach > 0 && left.reach <= 1))
						return "a light gets stronger, or goes out";
					const auto more = lamp(strength * 1.3f, reach, sky, day, t), wide = lamp(strength, reach * 1.4f, sky, day, t);
					if (more.strength * 1.3f < left.strength || wide.reach * 1.4f < left.reach)
						return "a stronger lamp ends up the weaker one";
					if (day < 1 && lamp(strength, reach, sky, 1, t).strength > left.strength)
						return "more light in more sun";
					if (seen < 16 && lamp(strength, reach, sky + 0.0625f, day, t).strength > left.strength)
						return "more light under more sky";
				}
			const auto open = lamp(strength, reach, 1, 1, t);
			if (open.strength * strength > t.dayFireGlow || open.reach * reach > t.dayFireReach)
				return Text("a light of %.1f reaching %.0f is more than a glow in the sun: %.2f, %.0f units", strength, reach, open.strength * strength, open.reach * reach);
		}

	const auto forge = lamp(kForge, kForgeReach, 1, 1, t), torch = lamp(kTorch, kTorchReach, 1, 1, t), arch = lamp(kTorch, kTorchReach, 0.0625f, 1, t);
	if (!(forge.strength < 0.5f * torch.strength))
		return "the forge does not come down much further than a torch";
	if (!whole(arch))
		return "a torch in a dark arch loses its light at noon";
	const float storm = daylight(1, { 0.42f, 0.42f, 0.42f }), clear = daylight(1, { 0.85f, 0.85f, 0.8f });
	const auto wet = lamp(kForge, kForgeReach, 1, storm, t);
	if (!(clear > 0.99f && wet.strength > 1.3f * forge.strength && wet.strength < 0.3f))
		return Text("clouds: the forge keeps %.2f of its light under them and %.2f in the sun", wet.strength, forge.strength);
	if (daylight(1, { 0, 0, 0 }) != 0 || daylight(0, { 1, 1, 1 }) != 0)
		return "daylight with no sun";

	// The day from minute to minute, in the open, under every sky
	float step = 0;
	for (const auto& sun : suns)
		for (int minute = 0; minute < 24 * 60; ++minute) {
			const auto at = [&](int now) { return lamp(kForge, kForgeReach, 1, daylight(HourOf((now % 1440) / 60.0f, 5, 9, 17, 21).day, sun), t); };
			const auto a = at(minute), b = at(minute + 1);
			step = std::max({ step, std::abs(a.strength - b.strength), std::abs(a.reach - b.reach) });
		}
	if (step > 0.12f)  // (a minute of the game is three seconds)
		return Text("it jumps: %.0f%% in a minute of the game", step * 100);

	Rgb sky{};
	for (int i = 0; i < kSkyRays; ++i) {
		const auto ray = SkyRay(i);
		if (std::abs(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2] - 1) > 1e-4f || ray[2] <= 0.1f)
			return "a ray that is no direction upwards";
		for (int k = 0; k < 3; ++k)
			sky[k] += ray[k] / kSkyRays;
	}
	if (std::abs(sky[0]) > 0.06f || std::abs(sky[1]) > 0.06f || std::abs(sky[2] - 0.667f) > 0.03f)  // (two thirds: what a flat floor weighs the sky by)
		return "the rays lean to one side";
	if (talk) {
		std::printf("     in the sun: the forge %.1f to %.2f and %.0f to %.0f units, a torch %.1f to %.2f and %.0f to %.0f; under clouds the forge %.2f and %.0f; most in a minute of the game %.0f%%\n", kForge, kForge * forge.strength,
			kForgeReach, kForgeReach * forge.reach, kTorch, kTorch * torch.strength, kTorchReach, kTorchReach * torch.reach, kForge * wet.strength, kForgeReach * wet.reach, step * 100);
		for (int seen = 0; seen <= 16; seen += 2)
			std::printf("     a torch that sees %2d of 16 of the sky at noon keeps %.2f and %.0f units\n", seen, kTorch * lamp(kTorch, kTorchReach, seen / 16.0f, 1, t).strength, kTorchReach * lamp(kTorch, kTorchReach, seen / 16.0f, 1, t).reach);
	}
	return "";
}

static std::string NightWrong(const Fault& fault = {}, bool talk = false)
{
	// The function itself over what a night holds: olive grass, grey rock, moonlit snow, a lit window, the light of a fire on a wall, a star, blue sky,
	// black, the far windows of Dragonsreach and of Whiterun's houses, a dark wall
	constexpr float kSeen[][3]{ { 0.18f, 0.17f, 0.11f }, { 0.10f, 0.10f, 0.12f }, { 0.30f, 0.33f, 0.42f }, { 0.80f, 0.52f, 0.20f }, { 0.30f, 0.17f, 0.08f }, { 0.9f, 0.92f, 1.0f }, { 0.04f, 0.13f, 0.27f }, { 0, 0, 0 },
		{ 81 / 255.0f, 68 / 255.0f, 54 / 255.0f }, { 76 / 255.0f, 65 / 255.0f, 47 / 255.0f }, { 14 / 255.0f, 13 / 255.0f, 21 / 255.0f } };
	constexpr UINT kFirst = static_cast<UINT>(std::size(kSeen)), w = 256;
	// Rows of what a lamp lights fading into what the moon lights, left to right, each darker than the one before: stone, planks, shingles, bark, a clay roof
	constexpr Rgb kThings[]{ { 0.35f, 0.35f, 0.36f }, { 0.67f, 0.59f, 0.49f }, { 0.42f, 0.33f, 0.28f }, { 0.30f, 0.22f, 0.17f }, { 0.45f, 0.26f, 0.20f } }, kLamp{ 1, 0.56f, 0.15f }, kMoon{ 0.55f, 0.65f, 1.0f };
	constexpr float kBright[]{ 1.0f, 0.6f, 0.35f, 0.15f };
	constexpr UINT kRows = static_cast<UINT>(std::size(kThings) * std::size(kBright));
	std::string source = "#include \"Look/Look.hlsli\"\nTexture2D<float4> Seen : register(t0); float4 main(float4 p : SV_POSITION0, float2 t : TEXCOORD0) : SV_Target0 { float4 seen = Seen[uint2(p.xy)]; return float4(Look::Night(seen.xyz, seen.w), 1); }";
	if (!fault.first.empty())
		Include::fault = fault;
	const auto code = CompileBlob(source, "night", {}, "ps_5_0");
	Include::fault = {};
	ComPtr<ID3D11PixelShader> shader;
	Must(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), "night");
	std::vector<float> dots;
	for (UINT x = 0; x < w; ++x)
		for (int c = 0; c < 4; ++c)
			dots.push_back(c == 3 ? 0.99f : x < kFirst ? kSeen[x][c] : 0);
	for (const Rgb& thing : kThings)
		for (const float bright : kBright)
			for (UINT x = 0; x < w; ++x) {
				const Rgb light = Mix(kLamp, kMoon, x / (w - 1.0f));
				for (int c = 0; c < 3; ++c)
					dots.push_back(thing[c] * light[c] * bright);
				dots.push_back(0.99f);
			}
	// The last row: the violet of a spell near by, and the sky's own violet, straw and grey at depth 1
	constexpr float kOwn[][4]{ { 0.5f, 0.15f, 0.7f, 0.98f }, { 0.25f, 0.07f, 0.4f, 0.98f }, { 0.24f, 0.16f, 0.3f, 1 }, { 0.2f, 0.14f, 0.2f, 1 } };
	for (UINT x = 0; x < w; ++x)
		for (int c = 0; c < 4; ++c)
			dots.push_back(x < 4 ? kOwn[x][c] : 0);
	const Texture seen = MakeTexture(w, kRows + 2, DXGI_FORMAT_R32G32B32A32_FLOAT, dots.data(), 16);
	const auto run = [&](float amount) {
		GpuLook look;
		look.airColour[3] = amount;
		const auto b13 = Constants(&look, sizeof(look));
		return ReadBack(Draw(shader.Get(), w, kRows + 2, { { 0, &seen } }, { { 13, b13.Get() } }));
	};
	const auto off = run(0), on = run(1), half = run(0.5f);
	const auto light = [](const std::vector<float>& p, UINT i) { return Light({ p[i * 4], p[i * 4 + 1], p[i * 4 + 2] }); };
	if (talk)
		std::printf("     olive grass by moonlight %.2f %.2f %.2f, snow %.2f %.2f %.2f, a wall by a fire %.2f %.2f %.2f\n", on[0], on[1], on[2], on[8], on[9], on[10], on[16], on[17], on[18]);
	for (UINT i = 0; i < w * (kRows + 2); ++i) {
		for (int c = 0; c < 3; ++c)
			if (std::abs(off[i * 4 + c] - dots[i * 4 + c]) > 1e-6f)
				return "off is not off";
		if (!(std::abs(light(on, i) - light(off, i)) <= 0.03f * light(off, i) + 1e-6f))
			return Text("dot %u of row %u is not as bright as it was", i % w, i / w);
	}
	if (!(on[2] > on[0] * 1.3f && on[6] > on[4] * 1.6f && on[10] > on[8] * 1.6f && on[10 * 4 + 2] > on[10 * 4] * 2))
		return "grass, rock, snow and a dark wall are not blue";
	for (UINT i : { 3, 4, 5, 6, 7, 8, 9 })
		for (int c = 0; c < 3; ++c)
			if (std::abs(on[i * 4 + c] - dots[i * 4 + c]) > (i >= 8 ? 0.002f : 0.02f))
				return Text("dot %u, a light or blue already, changed", i);
	float violet = 0, was = 0, jump = 0, blue = 0;
	for (UINT row = 1; row <= kRows; ++row)
		for (UINT x = 0; x < w; ++x) {
			const float *a = &dots[(row * w + x) * 4], *p = &on[(row * w + x) * 4], *h = &half[(row * w + x) * 4];
			const float most = std::max({ p[0], p[1], p[2] });
			if (most > 0.45f)
				continue;
			was = std::max(was, (std::min(a[0], a[2]) - a[1]) / most), violet = std::max({ violet, (std::min(p[0], p[2]) - p[1]) / most, (std::min(h[0], h[2]) - h[1]) / most });
			for (int c = 0; c < 3; ++c)
				jump = std::max(jump, x ? std::abs(p[c] - p[c - 4]) * 255 : 0);
			if (x == w - 1 && row > kRows - std::size(kBright))
				blue = std::max(blue, p[2] / p[0]);
			// All lamp and no moon: not a dot is touched
			if (x == 0 && std::abs(p[0] - a[0]) + std::abs(p[1] - a[1]) + std::abs(p[2] - a[2]) > 1e-4f)
				return Text("what only a lamp lights changed in row %u", row);
		}
	if (talk)
		std::printf("     lamplight fading into moonlight on stone and wood: green lies at most %.0f%% below red and blue (before %.0f%%), %.1f steps of 255 from one dot to the next, blue %.1f times red on the clay roof\n", violet * 100, was * 100, jump, blue);
	if (violet > 0.02f)
		return Text("wood goes violet: green %.0f%% under red and blue", violet * 100);
	if (jump > 4)
		return Text("a step of %.1f where lamplight fades into moonlight", jump);
	if (blue > 1.6f)
		return Text("a clay roof as blue as stone: %.1f times red", blue);
	const float* own = &on[std::size_t(kRows + 1) * w * 4];
	for (int i = 0; i < 4; ++i)
		for (int c = 0; c < 3; ++c)
			if (std::abs(own[i * 4 + c] - kOwn[i][c]) > 0.02f)
				return Text(i < 2 ? "a spell's violet %.0f changed" : "the sky's violet %.0f changed", float(i));
	return "";
}

/** Shade at noon through the real last shader: grey, brown and green from nothing to bright, near, far and with no depth. */
static std::string ShadeWrong(const Fault& fault = {}, bool talk = false)
{
	constexpr UINT w = 1024;
	constexpr Rgb kThings[]{ { 1, 1, 1 }, { 1, 0.75f, 0.55f }, { 0.7f, 1, 0.45f } };
	std::vector<float> scene, away;
	const auto depthAt = [](float units) { return 353840.0f / (353840.0f - 15) * (1 - 15 / units); };
	for (const float depth : { depthAt(800), depthAt(20000), 0.0f })
		for (const Rgb& thing : kThings)
			for (UINT x = 0; x < w; ++x) {
				const float light = 0.4f * x / (w - 1);
				scene.insert(scene.end(), { thing[0] * light, thing[1] * light, thing[2] * light, 1 });
				away.push_back(depth);
			}
	const UINT rows = 9;
	const Texture texture = MakeTexture(w, rows, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), 16), depth = MakeTexture(w, rows, DXGI_FORMAT_R32_FLOAT, away.data(), 4);
	Tone tone(true, false, fault);
	tone.depth = &depth, tone.filmic = true, tone.saturation = 0.8f, tone.brightness = 1.4f;
	Moment noon;
	noon.grade = noon.flames = true, noon.sunUp = 1, noon.sunlight = { 1, 0.85f, 0.72f };
	Tuning plain, without;
	plain.curve = without.curve = 0, without.shade = 0;  // (the day's own colours come after it)
	const float noFade[4]{};
	const auto was = tone.Draw(texture, Fill(noon, without), noFade), is = tone.Draw(texture, Fill(noon, plain), noFade), none = tone.Draw(texture, {}, noFade);
	Moment five = noon;
	five.hour = HourOf(17.9f, 5, 9, 17, 21);
	if (Fill(five, {}).mist[3] != 0 || Fill(five, {}).grade[0] == 0)
		return "it is still there when the sun gets low";
	const auto light = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
	float dark = 0, more = 0;
	for (UINT y = 0; y < rows; ++y)
		for (UINT x = 0; x < w; ++x) {
			const float *a = &was[(y * w + x) * 4], *p = &is[(y * w + x) * 4], *q = &none[(y * w + x) * 4];
			const float before = light(a) * 255, after = light(p) * 255;
			for (int c = 0; c < 3; ++c) {
				if (std::abs(a[c] - q[c]) * 255 > 0.02f)
					return "off is not off";
				if ((y > 2 || before > 57) && std::abs(a[c] - p[c]) * 255 > 0.02f)
					return Text(y > 2 ? "what is far, or how far nobody says, changed at %.0f" : "what is not dark changed at %.0f", before);
			}
			if (y > 2)
				continue;
			if (x && p[1] < p[-3] - 1e-5f)
				return Text("what was darker is lighter now, at %.0f", before);
			if (before > 1 && (std::abs(p[0] / p[1] - a[0] / a[1]) > 0.01f || std::abs(p[2] / p[1] - a[2] / a[1]) > 0.01f))
				return Text("another colour at %.0f", before);
			if (before < 16)
				dark = after;
			more = std::max(more, after - before);
		}
	if (talk)
		std::printf("     what is 16 of 255 in the shade at noon comes out as %.0f; the most anything gains is %.0f\n", dark, more);
	if (dark < 22)
		return Text("16 of 255 comes out as %.0f: still black", dark);
	if (more > 13)
		return Text("up to %.0f steps lighter: a grey veil", more);
	// The least light of the sky: by day only, and never less than what somebody set
	if (LeastSkyLight(0.04f, 0) != 0.04f || std::abs(LeastSkyLight(0.04f, 1) - 0.15f) > 1e-6f || LeastSkyLight(0.3f, 1) != 0.3f)
		return "the least light of the sky is not what it should be";
	return "";
}

struct Volume
{
	ComPtr<ID3D11Texture3D> texture;
	ComPtr<ID3D11ShaderResourceView> view;
	ComPtr<ID3D11UnorderedAccessView> written;
};

static Volume MakeVolume(const UINT (&size)[3], DXGI_FORMAT format, const void* data, UINT dotBytes)
{
	Volume v;
	const D3D11_TEXTURE3D_DESC desc{ size[0], size[1], size[2], 1, format, D3D11_USAGE_DEFAULT, UINT(D3D11_BIND_SHADER_RESOURCE | (data ? 0 : D3D11_BIND_UNORDERED_ACCESS)), 0, 0 };
	const D3D11_SUBRESOURCE_DATA from{ data, size[0] * dotBytes, size[0] * size[1] * dotBytes };
	Must(device->CreateTexture3D(&desc, data ? &from : nullptr, &v.texture), "volume");
	Must(device->CreateShaderResourceView(v.texture.Get(), nullptr, &v.view), "volume view");
	if (!data)
		Must(device->CreateUnorderedAccessView(v.texture.Get(), nullptr, &v.written), "volume written");
	return v;
}

/**
 * Daylight under a deep roof, through both real shaders and the DLL's own numbers: a made-up land of probes as Skylighting holds them, the search for
 * deep roofs over it, and a camera that looks at a wall under each roof from the side the game would.
 */
static std::string RoofWrong(const Fault& search = {}, const Fault& fault = {}, bool talk = false)
{
	constexpr float kCell = 10000.0f / 256;
	struct Place
	{
		const char* what;
		float at[3];     // the wall looked at, far from the world's middle: the grid has started over many times by there
		float half[2];   // the roof's half width and depth
		float under, round;  // the share of the sky a probe under it sees, and one beside it
		bool deep;
	};
	// What the places really have was worked out from their own models: Riften's stable, the porch of Goldenglow, Markarth's gate, a wood, a meadow
	const Place places[]{ { "an open stable", { 173000, -91900, 11272 }, { 420, 420 }, 0.10f, 0.85f, true }, { "a porch", { 155800, -95200, 11160 }, { 700, 130 }, 0.22f, 0.8f, false },
		{ "a gateway in the rock", { -173100, 5500, -3222 }, { 600, 600 }, 0.04f, 0.5f, false }, { "a wood", { 20000, -60000, 500 }, { 1500, 1500 }, 0.38f, 0.9f, false },
		{ "a meadow", { 60000, -20000, -4000 }, { 0, 0 }, 1, 1, false } };
	static const ComPtr<ID3D11ComputeShader> built = Compute("Look/DeepRoofCS.hlsl");
	const auto find = search.first.empty() ? built : Compute("Look/DeepRoofCS.hlsl", search);
	const Tone tone(true, false, fault), plain(true, false);
	D3D11_SAMPLER_DESC wrap{};
	wrap.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, wrap.AddressU = wrap.AddressV = wrap.AddressW = D3D11_TEXTURE_ADDRESS_WRAP, wrap.MaxLOD = D3D11_FLOAT32_MAX;
	ComPtr<ID3D11SamplerState> sampler;
	Must(device->CreateSamplerState(&wrap, &sampler), "sampler");

	Moment noon;
	noon.grade = noon.flames = true, noon.sunUp = 1, noon.sunlight = { 1, 0.85f, 0.72f };
	Tuning off;
	off.deepShade = 0;
	Moment night = noon, evening = noon, indoors = noon;
	night.hour = { 0, 0, 0, 1 }, evening.hour = HourOf(17.9f, 5, 9, 17, 21), indoors.grade = false;
	if (RoofLight(noon, off) != 0 || RoofLight(night, {}) != 0 || RoofLight(evening, {}) != 0 || RoofLight(indoors, {}) != 0)
		return "it is there at night, with a low sun, indoors or when it is off";
	Tuning most;
	most.deepShade = 2;
	if (RoofLight(noon, most) > 3)
		return "darker things can come out lighter";

	constexpr UINT w = 256, rows = 4;  // grey stone, brown wood, hay, and stone lit by a torch, each from nothing to bright
	constexpr Rgb kThings[rows]{ { 1, 1, 1 }, { 1, 0.86f, 0.62f }, { 1, 0.9f, 0.42f }, { 1, 0.6f, 0.25f } };
	std::vector<float> scene;
	for (const Rgb& thing : kThings)
		for (UINT x = 0; x < w; ++x)
			scene.insert(scene.end(), { thing[0] * 0.3f * x / (w - 1), thing[1] * 0.3f * x / (w - 1), thing[2] * 0.3f * x / (w - 1), 1 });
	const Texture texture = MakeTexture(w, rows, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), 16);

	for (const auto& place : places) {
		// The land of probes, each where the game keeps it: its place in the world, over and over. Half floats, as Skylighting's
		static std::vector<uint16_t> probes(256 * 256 * 128 * 4);
		const auto half = [](float v) { uint32_t bits; std::memcpy(&bits, &v, 4); return v <= 0 ? uint16_t(0) : uint16_t(((bits >> 13) & 0x3ff) | ((((bits >> 23) & 0xff) - 112) << 10)); };
		const uint16_t under = half(place.under * 3.5449077f), round = half(place.round * 3.5449077f);
		for (std::size_t i = 0; i < probes.size(); i += 4)
			probes[i] = round;
		const int middle[3]{ int(std::floor(place.at[0] / kCell)), int(std::floor(place.at[1] / kCell)), int(std::floor(place.at[2] / kCell)) };
		for (int z = -6; z <= 3; ++z)  // a man and a half under the roof
			for (int y = -int(place.half[1] / kCell); y <= int(place.half[1] / kCell); ++y)
				for (int x = -int(place.half[0] / kCell); x <= int(place.half[0] / kCell) && place.half[0] > 0; ++x)
					probes[(std::size_t((middle[2] + z) & 127) * 65536 + std::size_t((middle[1] + y) & 255) * 256 + ((middle[0] + x) & 255)) * 4] = under;
		const Volume seen = MakeVolume({ 256, 256, 128 }, DXGI_FORMAT_R16G16B16A16_FLOAT, probes.data(), 8), deep = MakeVolume({ 128, 128, 64 }, DXGI_FORMAT_R8_UNORM, nullptr, 1);
		for (uint32_t slab = 0; slab < 8; ++slab) {
			const uint32_t from[4]{ 0, 0, slab * 8, 0 };
			const auto b0 = Constants(from, sizeof(from));
			context->ClearState();
			context->CSSetShader(find.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, b0.GetAddressOf());
			context->CSSetShaderResources(0, 1, seen.view.GetAddressOf());
			context->CSSetUnorderedAccessViews(0, 1, deep.written.GetAddressOf(), nullptr);
			context->Dispatch(16, 16, 1);
		}
		context->ClearState();

		// Seen from three sides and a little above, and from far away, where the grid ends
		for (const float yaw : { 0.3f, 2.4f, 4.4f })
			for (const float distance : { 300.0f, 900.0f, 6600.0f }) {
				const float zero[3]{};
				const Camera camera(zero, yaw, -0.1f, 1.19f, 0.02f, 15, 353840, 1);  // all four rows look at the wall
				float at[3], lens[4][4]{};
				for (int i = 0; i < 3; ++i)
					at[i] = place.at[i] - camera.ahead[i] * distance;
				lens[0][0] = camera.tanX, lens[1][1] = camera.tanY, lens[3][2] = 1, lens[2][3] = -(camera.far_ - camera.near_) / (camera.near_ * camera.far_), lens[3][3] = 1 / camera.near_;
				const std::vector<float> away(w * rows, camera.Depth(distance));
				const Texture depth = MakeTexture(w, rows, DXGI_FORMAT_R32_FLOAT, away.data(), 4);
				const auto draw = [&](const Tone& with, const Moment& m, const Tuning& t) {
					Tuning rest = t;
					rest.shade = 0, rest.curve = 0;  // (they come after it and have checks of their own)
					const auto numbers = FillRoof(RoofLight(m, t), at, camera.right, camera.up, camera.ahead, lens);
					Tone one = with;
					one.depth = &depth, one.filmic = true, one.saturation = 0.8f, one.brightness = 1.4f;
					one.roof = &numbers, one.roofs = deep.view.Get(), one.wraps = sampler.Get();
					const float noFade[4]{};
					return one.Draw(texture, Fill(m, rest), noFade);
				};
				const auto was = draw(plain, noon, off), is = draw(tone, noon, {});
				const auto light = [](const float* c) { return (0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]) * 255; };
				// Where along a row a wall and a floor of the stable are (light 0.026 and 0.045), what they were and what they are; the middle column looks at the place itself, so each is looked at there
				float wall[2]{}, floor[2]{};
				for (UINT y = 0; y < rows; ++y)
					for (UINT x = 1; x < w; ++x) {
						const float *a = &was[(y * w + x) * 4], *p = &is[(y * w + x) * 4];
						const bool stays = !place.deep || y == 3 || distance > 6000 || (0.2126f * scene[(y * w + x) * 4] + 0.7152f * scene[(y * w + x) * 4 + 1] + 0.0722f * scene[(y * w + x) * 4 + 2]) > 0.3f;
						if (stays && std::abs(light(a) - light(p)) > (place.deep ? 0.02f : 1.0f))
							return std::string(place.what) + Text(y == 3 ? ", what a torch lights: %.0f comes out as %.0f" : ": %.0f comes out as %.0f", light(a), light(p));
						if (light(p) < light(a) - 0.01f)
							return std::string(place.what) + " gets darker";
						if (light(a) > 2 && (std::abs(p[0] / p[1] - a[0] / a[1]) > 0.12f))
							return std::string(place.what) + Text(": another colour, red over green %.2f and was %.2f", p[0] / p[1], a[0] / a[1]);
					}
				if (!place.deep || distance > 6000)
					continue;
				// Only the dots in the middle look at the wall itself; a row with one light all over, for the two that matter
				for (int which = 0; which < 2; ++which) {
					const std::vector<float> even = [&] { std::vector<float> e; for (UINT i = 0; i < w * rows; ++i) e.insert(e.end(), { which ? 0.045f : 0.026f, which ? 0.045f : 0.026f, which ? 0.045f : 0.026f, 1 }); return e; }();
					const Texture flat = MakeTexture(w, rows, DXGI_FORMAT_R32G32B32A32_FLOAT, even.data(), 16);
					const auto numbers = FillRoof(RoofLight(noon, {}), at, camera.right, camera.up, camera.ahead, lens);
					Tone one = tone;
					one.depth = &depth, one.filmic = true, one.saturation = 0.8f, one.brightness = 1.4f, one.roof = &numbers, one.roofs = deep.view.Get(), one.wraps = sampler.Get();
					const float noFade[4]{};
					const auto shown = one.Draw(flat, Fill(noon, {}), noFade);
					one.roof = nullptr;
					const auto before = one.Draw(flat, Fill(noon, {}), noFade);
					float* const to = which ? floor : wall;
					to[0] = light(&before[(2 * w + w / 2) * 4]), to[1] = light(&shown[(2 * w + w / 2) * 4]);
				}
				if (talk && distance == 300 && yaw == 0.3f)
					std::printf("     the wall of an open stable at noon: %.0f of 255 comes out as %.0f, its floor %.0f as %.0f\n", wall[0], wall[1], floor[0], floor[1]);
				if (wall[1] < 20 || wall[1] > 34 || floor[1] < 32 || floor[1] > 50)
					return Text("the stable's wall is %.0f, its floor %.0f of 255", wall[1], floor[1]) + Text(" from %.0f units, looking %.1f", distance, yaw);
			}
	}
	return "";
}

/** The Reach's haze stays in its valleys; every other place, the Reach's low land and AirReach=0 to the bit as before. */
static std::string ReachWrong(const std::function<GpuLook(const Moment&, const Tuning&)>& fill = Fill, bool talk = false)
{
	Moment m;
	m.grade = m.air = true;
	m.fog = { 15000, 300000, 0.65f, 1, { 0.61f, 0.77f, 1 }, { 0.48f, 0.56f, 0.63f } };
	m.horizon = { 0.70f, 0.76f, 0.86f }, m.skyLower = { 0.13f, 0.24f, 0.39f }, m.sunlight = { 0.93f, 0.78f, 0.69f };
	const auto same = [](const GpuLook& a, const GpuLook& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; };
	Tuning off;
	off.airReach = 0;
	for (float z = -14000; z < 40000; z += 500) {
		m.cameraHeight = z, m.kind.reach = 0;
		const GpuLook today = Fill(m, off);
		if (!same(fill(m, {}), today))
			return Text("somewhere else changed, at %.0f", z);
		m.kind.reach = 1;
		if (!same(fill(m, off), today))
			return "off is not off";
		if (z <= -4000 && !same(fill(m, {}), today))
			return Text("the Reach's own valleys changed, at %.0f", z);
	}
	m.cameraHeight = 2500;
	const GpuLook ours = fill(m, {}), was = Fill(m, off);
	const auto hides = [](const GpuLook& g, float d, float up) { return 1 - Through(g, d, up)[1]; };
	if (talk)
		std::printf("     from the Reach's heights the air hides %.0f%% at 45,000 units instead of %.0f%%, looking into the valley %.0f%% instead of %.0f%%\n", hides(ours, 45000, 0) * 100, hides(was, 45000, 0) * 100,
			hides(ours, 45000, -0.15f) * 100, hides(was, 45000, -0.15f) * 100);
	if (hides(ours, 45000, 0) > 0.75f * hides(was, 45000, 0))
		return Text("still %.0f%% hidden at 45,000", hides(ours, 45000, 0) * 100);
	if (hides(ours, 45000, -0.15f) < 1.2f * hides(ours, 45000, 0) || hides(ours, 90000, 0) < 0.4f)
		return "no haze left in the valleys or behind";
	float step = 0;
	for (int i = 0; i < 200; ++i) {
		const auto at = [&](int n) { m.kind.reach = n / 200.0f; return hides(fill(m, {}), 45000, 0); };
		step = std::max(step, std::abs(at(i + 1) - at(i)));
	}
	return step > 0.01f ? Text("a jump of %.1f%% as the weather comes in", step * 100) : "";
}

static std::string SkyWrong(const Fault& fault = {}, float amount = 1)
{
	static const unsigned char order[8][8]{ { 0, 32, 8, 40, 2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 }, { 12, 44, 4, 36, 14, 46, 6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
		{ 3, 35, 11, 43, 1, 33, 9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 }, { 15, 47, 7, 39, 13, 45, 5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 } };
	std::vector<float> tile;
	for (int y = 0; y < 64; ++y)
		for (int x = 0; x < 64; ++x)
			tile.insert(tile.end(), { order[y & 7][x & 7] / 255.0f, 0, 0, 0 });
	// (the shader asks for its tile at a pixel's place / 8, which wraps in the game; here it is as big as the picture)
	const Texture noise = MakeTexture(64, 64, DXGI_FORMAT_R32G32B32A32_FLOAT, tile.data(), 16), white = Flat(1, 1, 1, 1);
	std::string wrong;
	for (const bool sun : { false, true }) {
		std::vector<D3D_SHADER_MACRO> defines{ { "DITHER", nullptr } };
		if (sun)
			defines.push_back({ "TEX", nullptr });
		const auto before = Before("Sky.hlsl", defines, "o.Position = clip; o.Color = float4(0.55, 0.65, 0.8, 1);");
		const Fault tiled{ "float2 noiseGradUv = float2(0.125, 0.125) * input.Position.xy;", "float2 noiseGradUv = input.Position.xy / 64;" };
		const auto today = Pixel("Sky.hlsl", defines, tiled);
		defines.push_back({ "LOOK", nullptr });
		std::string source = ReadText(shaders / "Sky.hlsl");
		source.replace(source.find(tiled.first), tiled.first.size(), tiled.second);
		if (!fault.first.empty()) {
			const auto at = source.find(fault.first);
			if (at == std::string::npos)
				return "the planted fault finds nothing";
			source.replace(at, fault.first.size(), fault.second);
		}
		std::ofstream(shaders / "SkyTest.hlsl", std::ios::binary) << source;
		const auto ours = Pixel("SkyTest.hlsl", defines);
		GpuLook look;
		look.parts[2] = amount;
		float frame[45][4]{};
		frame[42][0] = 1;
		for (int i = 0; i < 4; ++i)
			frame[43][i] = frame[44][i] = 1;
		const float zeros[256][4]{};
		const auto b12 = Constants(frame, sizeof(frame)), none = Constants(zeros, sizeof(zeros)), b13 = Constants(&look, sizeof(look));
		const std::map<UINT, ID3D11Buffer*> buffers{ { 2, none.Get() }, { 5, none.Get() }, { 6, none.Get() }, { 11, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } };
		const std::map<UINT, const Texture*> textures{ { 0, &white }, { 1, &white }, { 2, &noise } };
		const auto a = ReadBack(Draw(today.Get(), 64, 64, textures, buffers, before.Get())), b = ReadBack(Draw(ours.Get(), 64, 64, textures, buffers, before.Get()));
		const auto look_at = [](const std::vector<float>& p) {
			double sum = 0, low = 9, high = -9;
			for (std::size_t i = 0; i < p.size(); i += 4)
				sum += p[i + 1], low = std::min(low, double(p[i + 1])), high = std::max(high, double(p[i + 1]));
			return std::array<double, 2>{ sum / (p.size() / 4) * 255 * 1.25, (high - low) * 255 * 1.25 };  // as bright as the day makes it
		};
		const auto was = look_at(a), is = look_at(b);
		std::printf("     %s: today %.2f of 255 on average, pattern %.1f steps high; ours %.2f and %.1f\n", sun ? "the sun's glare" : "the sky", was[0], was[1], is[0], is[1]);
		if (std::abs(was[0] - is[0]) > 0.15)
			wrong = "the sky is not as bright as it was";
		if (is[1] > (sun ? 2.2 : 1.6))
			wrong = Text("the pattern is %.1f steps high", is[1]);
		if (!sun && is[1] < 0.5)
			wrong = "no dither at all: a smooth sky would show bands";
	}
	return wrong;
}

static std::string CloudsWrong(const Fault& fault = {})
{
	// A picture of ours holds three bands: grey light and what is hidden; light from the right, the left, above, below; from the watcher's side,
	// from behind, from the open sky and straight through. Here a cloud with a bright right side and a dark left one
	constexpr UINT kWidth = 1024;
	const auto picture = [](UINT height) {
		std::vector<float> dots;
		dots.reserve(std::size_t(kWidth) * height * 4);
		for (UINT y = 0; y < height; ++y)
			for (UINT x = 0; x < kWidth; ++x) {
				const float at = (y + 0.5f) / height * 4096 / 1364;
				for (const float c : at < 1 ? std::initializer_list<float>{ 0.5f, 0.5f, 0.5f, 0.7f } : at < 2 ? std::initializer_list<float>{ 0.9f, 0.3f, 0.7f, 0.3f } : std::initializer_list<float>{ 0.6f, 0.4f, 0.6f, 0.2f })
					dots.push_back(c);
			}
		return MakeTexture(kWidth, height, DXGI_FORMAT_R32G32B32A32_FLOAT, dots.data(), 16);
	};
	const Texture own = picture(kWidth / 2), square = picture(kWidth), flat = picture(kWidth / 4);
	std::string wrong;
	for (const char* kind : { "", "TEXLERP", "TEXFADE" }) {
		std::vector<D3D_SHADER_MACRO> defines{ { "TEX", nullptr }, { "CLOUDS", nullptr } };
		if (*kind)
			defines.push_back({ kind, nullptr });
		const bool change = std::string_view(kind) == "TEXLERP";
		const auto before = Before("Sky.hlsl", defines, std::string("o.Position = clip; o.Color = float4(0.8, 0.7, 0.6, 1); o.TexCoord0.xy = at * float2(1, 0.3); o.WorldPosition = float4(0, 1000, 200, 1);") +
			(change ? " o.TexCoord1.xy = o.TexCoord0.xy;" : ""));
		const auto today = Pixel("Sky.hlsl", defines);
		defines.push_back({ "LOOK", nullptr });
		const auto ours = Pixel("Sky.hlsl", defines, change ? Fault{} : fault);
		const auto run = [&](ID3D11PixelShader* pixel, const Texture& cloud, float amount, float sunX) {
			float frame[45][4]{}, shared[64][4]{}, own2[8][4]{};
			frame[42][0] = 1;
			for (int i = 0; i < 4; ++i)
				frame[43][i] = frame[44][i] = 1;
			shared[25][2] = 1, shared[27][0] = sunX, shared[27][2] = 0.44f;
			for (int row : { 38, 39, 40 })
				shared[row][3] = 0.35f;
			own2[0][0] = 0.5f;  // half way over into the next weather's clouds, half faded in
			GpuLook look;
			look.glow[3] = amount;
			const float zeros[256][4]{};
			const auto b12 = Constants(frame, sizeof(frame)), b5 = Constants(shared, sizeof(shared)), b2 = Constants(own2, sizeof(own2)), none = Constants(zeros, sizeof(zeros)), b13 = Constants(&look, sizeof(look));
			return ReadBack(Draw(pixel, 32, 32, { { 0, &cloud }, { 1, &cloud } }, { { 2, b2.Get() }, { 5, b5.Get() }, { 6, none.Get() }, { 11, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, before.Get()));
		};
		const auto apart = [](const std::vector<float>& a, const std::vector<float>& b) {
			float most = 0;
			for (std::size_t i = 0; i < a.size(); ++i)
				most = std::isfinite(b[i]) ? std::max(most, std::abs(a[i] - b[i])) : 1e9f;
			return most * 255;
		};
		const auto was = run(today.Get(), own, 1, 0.9f), right = run(ours.Get(), own, 1, 0.9f), left = run(ours.Get(), own, 1, -0.9f);
		const std::size_t middle = (16 * 32 + 16) * 4;
		std::printf("     our cloud%s%s: grey %.2f, with the sun on its bright side %.2f, on its dark side %.2f\n", *kind ? ", " : "", kind, was[middle], right[middle], left[middle]);
		if (!(was[middle] > 0.05f))
			return "the test draws no cloud";
		if (apart(run(today.Get(), square, 1, 0.9f), run(ours.Get(), square, 1, 0.9f)) != 0 || apart(run(today.Get(), flat, 1, 0.9f), run(ours.Get(), flat, 1, 0.9f)) != 0)
			wrong = "somebody else's cloud changed";
		if (apart(was, run(ours.Get(), own, 0, 0.9f)) != 0)
			wrong = "off is not off";
		if (!(right[middle] > 1.15f * left[middle]))
			wrong = "the same light from both sides";
		for (std::size_t i = 3; i < was.size(); i += 4)
			if (was[i] != right[i])
				wrong = "it hides more or less than before";
	}
	return wrong;
}

static std::string ClosedWrong(const std::vector<Case>& cases, const Fault& fault = {})
{
	// The sky's dome and a layer of clouds, dark as in a storm, from the horizon at the left to straight above at the right; every sky of the list
	const float middle = 31.5f / 255;  // of the game's tile: neither half a step up nor half a step down
	const Texture white = Flat(1, 1, 1, 1), tile = Flat(middle, middle, middle, 1);
	constexpr UINT w = 128;
	const Rgb own{ 0.15f, 0.16f, 0.18f };
	std::string wrong;
	int open = 0, shut = 0;
	for (const bool clouds : { false, true }) {
		std::vector<D3D_SHADER_MACRO> defines{ { clouds ? "CLOUDS" : "DITHER", nullptr } };
		if (clouds)
			defines.push_back({ "TEX", nullptr });
		const auto before = Before("Sky.hlsl", defines, "o.Position = clip; o.Color = float4(0.15, 0.16, 0.18, 1); o.WorldPosition = float4(0, 1000 * (1 - at.x), 1000 * at.x, 1);");
		defines.push_back({ "LOOK", nullptr });
		const auto ours = Pixel("Sky.hlsl", defines, fault);
		for (const auto& [name, m] : cases) {
			const GpuLook look = Fill(m, {});
			GpuLook without = look;
			without.airShape[2] = 0;
			const auto run = [&](const GpuLook& with) {
				float frame[45][4]{};
				frame[42][0] = 1;
				for (int i = 0; i < 4; ++i)
					frame[43][i] = frame[44][i] = 1;
				const float zeros[256][4]{};
				const auto b12 = Constants(frame, sizeof(frame)), none = Constants(zeros, sizeof(zeros)), b13 = Constants(&with, sizeof(with));
				return ReadBack(Draw(ours.Get(), w, 1, { { 0, &white }, { 1, &white }, { 2, &tile } }, { { 2, none.Get() }, { 5, none.Get() }, { 6, none.Get() }, { 11, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, before.Get()));
			};
			const auto was = run(without), is = run(look);
			const float hides = m.fog.Hidden(60000);
			float apart = 0;
			for (std::size_t i = 0; i < is.size(); ++i)
				apart = std::isfinite(is[i]) ? std::max(apart, std::abs(is[i] - was[i]) * 255) : 1e9f;
			if (hides <= 0.8f) {
				++open;
				if (apart != 0)
					wrong = name + ": the sky of an open weather changed" + Text(" by %.1f", apart);
				continue;
			}
			if (hides < 0.99f)
				continue;
			++shut;
			// Twenty degrees up, where the highest peaks end, sky and fogged land are one; straight above it is still that weather's own sky, unless
			// its fog closes within a few steps (some of the invented ones)
			const std::size_t low = std::size_t(w * 0.266f) * 4, top = std::size_t(w - 1) * 4;
			const float peak = m.fog.Hidden(14500);
			for (int i = 0; i < 3; ++i) {
				const float land = m.fog.Colour(1)[i] / 1.2f;
				if (peak > 0.95f && std::abs(is[low + i] - land) > 0.2f * std::abs(own[i] - land) + 0.016f)
					wrong = name + Text(": fogged land stands %.0f steps off the sky", std::abs(is[low + i] - land) * 255);
				// ... and thirty degrees up, where a high mountain close by ends, there is no telling the two apart
				const std::size_t tip = std::size_t(w * 0.366f) * 4;
				if (hides == 1 && m.fog.Hidden(16500) > 0.995f && std::abs(is[tip + i] - land) > 1.5f / 255)
					wrong = name + Text(": a mountain's tip hangs in the fog, %.0f steps off the sky", std::abs(is[tip + i] - land) * 255);
				if (m.fog.Hidden(3000) < 0.75f && std::abs(is[top + i] - was[top + i]) > 0.8f * std::abs(m.fog.Colour(m.fog.Hidden(3000))[i] / 1.2f - was[top + i]) + 0.004f)
					wrong = name + ": no sky left above";
			}
		}
	}
	std::printf("     %d skies one can see through, %d that hide everything (each as dome and as clouds)\n", open / 2, shut / 2);
	return shut && open ? wrong : "no such weather in the list";
}

static std::string MistWrong(const Fault& fault = {})
{
	// A grey sheet of the kind that hangs round mountains, from 2,000 units away at the left to 130,000 at the right, a tenth of that up, on a clear noon
	std::vector<D3D_SHADER_MACRO> defines{ { "VC", nullptr }, { "TEXCOORD", nullptr }, { "NORMALS", nullptr }, { "TEXTURE", nullptr }, { "FALLOFF", nullptr }, { "SOFT", nullptr } };
	Moment m;
	m.grade = m.air = true;
	m.fog = { 15000, 300000, 0.65f, 1, { 0.545f, 0.769f, 1 }, { 0.624f, 0.702f, 0.863f } };
	m.horizon = { 0.725f, 0.788f, 0.902f }, m.skyLower = { 0.373f, 0.49f, 0.706f }, m.sunlight = { 1, 0.85f, 0.72f };
	const GpuLook look = Fill(m, {});
	Tuning without;
	without.mist = 0;
	const GpuLook off = Fill(m, without);
	const Fog fog = Follow(look, m.fog);
	constexpr UINT w = 256;
	const auto away = [](UINT x) { return 2000 + 128000 * (x + 0.5f) / w; };
	const auto plain = defines;
	const auto today = Pixel("Effect.hlsl", defines);
	defines.push_back({ "LOOK", nullptr });
	const auto ours = Pixel("Effect.hlsl", defines, fault);
	std::string wrong;
	// (the fog comes out of the vertex shader; here the same for the whole sheet, once with what it is near by and once with what it is far away)
	const float zeros[256][4]{};
	const auto run = [&](ID3D11PixelShader* pixel, const GpuLook& now, float distance) {
		float frame[45][4]{}, technique[2][4]{}, material[3][4]{}, geometry[12][4]{};
		for (int i = 0; i < 4; ++i)
			frame[43][i] = frame[44][i] = 1;
		frame[42][0] = 1;
		technique[0][1] = 1, technique[0][2] = 1;
		material[0][0] = material[0][1] = material[0][2] = material[0][3] = 1, material[1][0] = 1, material[2][1] = 1e6f;
		geometry[8][0] = geometry[8][1] = geometry[8][2] = geometry[8][3] = 1;
		const float hidden = fog.Hidden(distance);
		const Rgb veil = fog.Colour(hidden);
		const auto fogged = Before("Effect.hlsl", plain, "o.Position = clip; o.TexCoord0 = float4(0.5, 0.5, 1, 0); o.Color = 1; o.FogAlpha = 1; "
			"o.WorldPosition = float4(normalize(float3(0, 1, 0.1)) * (2000 + 128000 * at.x), 1); o.FogParam = float4(" + std::to_string(veil[0]) + ", " + std::to_string(veil[1]) + ", " + std::to_string(veil[2]) + ", " + std::to_string(hidden) + ");");
		const Texture sheet = Flat(0.75f, 0.77f, 0.8f, 0.6f), depth = MakeTexture(w, 4, DXGI_FORMAT_R32G32B32A32_FLOAT, std::vector<float>(w * 4 * 4, 1.0f).data(), 16), white = Flat(1, 1, 1, 1);
		const auto none = Constants(zeros, sizeof(zeros)), b0 = Constants(technique, sizeof(technique)), b1 = Constants(material, sizeof(material)), b2 = Constants(geometry, sizeof(geometry)),
				   b12 = Constants(frame, sizeof(frame)), b13 = Constants(&now, sizeof(now));
		return ReadBack(Draw(pixel, w, 4, { { 0, &sheet }, { 1, &white }, { 2, &white }, { 3, &depth }, { 4, &white } },
			{ { 0, b0.Get() }, { 1, b1.Get() }, { 2, b2.Get() }, { 5, none.Get() }, { 6, none.Get() }, { 11, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, fogged.Get()));
	};
	for (const float at : { 8000.0f, 62000.0f }) {
		const auto was = run(today.Get(), look, at), is = run(ours.Get(), look, at), none = run(ours.Get(), off, at);
		if (!(was[3] > 0.05f))
			return "the test draws no mist";
		for (UINT x = 0; x < w; ++x)
			for (int i = 0; i < 4; ++i) {
				const std::size_t n = x * 4 + i;
				if (none[n] != was[n])
					wrong = "off is not off";
				if (i == 3 && is[n] != was[n])
					wrong = "it hides more or less than before";
				if (away(x) < kStart - 300 && is[n] != was[n])
					wrong = Text("something new at %.0f units", away(x));
				if (!std::isfinite(is[n]))
					wrong = "no number";
			}
		if (at > kStart) {
			const std::size_t n = static_cast<std::size_t>((at - 2000) / 128000 * w) * 4;
			std::printf("     a sheet of mist 62,000 units away: %.0f %.0f %.0f with the fog of a level look, ours %.0f %.0f %.0f\n", was[n] * 255, was[n + 1] * 255, was[n + 2] * 255, is[n] * 255, is[n + 1] * 255, is[n + 2] * 255);
			if (!(is[n] > 1.35f * was[n] && is[n] / is[n + 2] > 1.1f * was[n] / was[n + 2]))
				wrong = "it is as blue as before";
		}
	}
	return wrong;
}

static std::string GrassWrong(const Fault& fault = {})
{
	// Two pictures of blades: down the picture from the tip (gives most in the wind) to the ground; left straw, right a white plume
	std::vector<float> blade;
	for (int y = 0; y < 32; ++y)
		for (int x = 0; x < 32; ++x)
			for (const float c : x < 16 ? std::initializer_list<float>{ 0.62f, 0.5f, 0.24f, 1 } : std::initializer_list<float>{ 0.93f, 0.85f, 0.74f, 1 })
				blade.push_back(c);
	const std::vector<float> ones(32 * 32 * 4, 1.0f);  // the shadow mask, read by the pixel: nothing in shadow
	const Texture texture = MakeTexture(32, 32, DXGI_FORMAT_R32G32B32A32_FLOAT, blade.data(), 16), white = MakeTexture(32, 32, DXGI_FORMAT_R32G32B32A32_FLOAT, ones.data(), 16);
	std::vector<D3D_SHADER_MACRO> defines{ { "GRASS_LIGHTING", nullptr } };
	const auto before = Before("RunGrass.hlsl", defines, "o.HPosition = clip; o.Color = float4(1, 1, 1, 1); o.TexCoord = float3(at, 1); o.VertexNormal = float4(0.2, 0.3, 0.93, 0.4 * (1 - at.y)); "
		"o.WorldPosition = float4(at * 100 + 200, -60, 1); o.PreviousWorldPosition = o.WorldPosition; o.ViewSpacePosition = float3(at, 200);");
	const auto today = Pixel("RunGrass.hlsl", defines);
	defines.push_back({ "LOOK", nullptr });
	const auto ours = Pixel("RunGrass.hlsl", defines, fault);
	float frame[45][4]{}, shared[64][4]{}, features[64][4]{};
	for (int i = 0; i < 4; ++i)
		frame[i][i] = frame[4 + i][i] = frame[8 + i][i] = frame[43][i] = frame[44][i] = 1;
	frame[42][0] = 1;
	shared[25][2] = 1;                                                    // the sun, straight up
	shared[26][0] = shared[26][1] = shared[26][2] = 0.75f;                // its light
	for (int row : { 38, 39, 40 })
		shared[row][3] = 0.35f;                                            // the light from the sky
	features[0][0] = 20, features[0][1] = 0.5f, features[0][2] = 1, features[1][0] = 1, features[1][1] = 0.03f;
	const float zeros[64][4]{};
	const auto run = [&](ID3D11PixelShader* pixel, float amount) {
		GpuLook look;
		look.parts[3] = amount;
		const auto b12 = Constants(frame, sizeof(frame)), b5 = Constants(shared, sizeof(shared)), b6 = Constants(features, sizeof(features)), none = Constants(zeros, sizeof(zeros)), b13 = Constants(&look, sizeof(look));
		return ReadBack(Draw(pixel, 32, 32, { { 0, &texture }, { 1, &white } }, { { 0, none.Get() }, { 4, none.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 11, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, before.Get()));
	};
	const auto a = run(today.Get(), 0), off = run(ours.Get(), 0), b = run(ours.Get(), 1);
	const auto at = [](const std::vector<float>& p, int x, int y, int c) { return p[(y * 32 + x) * 4 + c]; };
	std::printf("     straw %.2f %.2f %.2f at the tip, %.2f at the foot; ours %.2f %.2f %.2f and %.2f; a plume's tip %.2f, ours %.2f\n", at(a, 4, 1, 0), at(a, 4, 1, 1), at(a, 4, 1, 2), at(a, 4, 30, 0),
		at(b, 4, 1, 0), at(b, 4, 1, 1), at(b, 4, 1, 2), at(b, 4, 30, 0), at(a, 28, 1, 0), at(b, 28, 1, 0));
	if (!(at(a, 4, 1, 0) > 0.1f))
		return "the test draws no grass";
	for (std::size_t i = 0; i < a.size(); ++i)
		if (!(std::abs(a[i] - off[i]) * 255 <= 0.02f))
			return "off is not off";
	if (!(at(b, 4, 30, 0) < 0.65f * at(b, 4, 1, 0)))
		return "no shade at the foot";
	if (!(at(b, 4, 1, 0) > 0.85f * at(a, 4, 1, 0)))
		return "the straw itself went dark";
	for (int x : { 4, 28 })
		for (int y : { 1, 16, 30 })
			for (int c : { 1, 2 })
				if (std::abs(at(b, x, y, c) / at(b, x, y, 0) - at(a, x, y, c) / at(a, x, y, 0)) > 0.02f)
					return "the grass has another hue";
	if (!(at(b, 28, 1, 0) < 0.8f * at(a, 28, 1, 0)))
		return "the plumes are as white as before";
	return "";
}

static std::string FieldWrong(const Fault& fault = {})
{
	// Straw at the left and a green blade at the right, in a place that is neither damp nor rusty, in a damp one and in a rusty one
	std::vector<float> blade;
	for (int y = 0; y < 32; ++y)
		for (int x = 0; x < 32; ++x)
			for (const float c : x < 16 ? std::initializer_list<float>{ 0.40f, 0.33f, 0.14f, 1 } : std::initializer_list<float>{ 0.18f, 0.27f, 0.08f, 1 })
				blade.push_back(c);
	const std::vector<float> ones(32 * 32 * 4, 1.0f);
	const Texture texture = MakeTexture(32, 32, DXGI_FORMAT_R32G32B32A32_FLOAT, blade.data(), 16), white = MakeTexture(32, 32, DXGI_FORMAT_R32G32B32A32_FLOAT, ones.data(), 16);
	const std::vector<D3D_SHADER_MACRO> defines{ { "GRASS_LIGHTING", nullptr }, { "LOOK", nullptr } };
	const auto ours = Pixel("RunGrass.hlsl", defines, fault);
	float frame[45][4]{}, shared[64][4]{}, features[64][4]{};
	for (int i = 0; i < 4; ++i)
		frame[i][i] = frame[4 + i][i] = frame[8 + i][i] = frame[43][i] = frame[44][i] = 1;
	frame[42][0] = 1;
	shared[25][0] = -0.95f, shared[25][2] = 0.3f;  // a low sun behind the blade
	shared[26][0] = shared[26][1] = shared[26][2] = 0.75f;
	for (int row : { 38, 39, 40 })
		shared[row][3] = 0.35f;
	features[0][0] = 20, features[0][1] = 0.5f, features[0][2] = 1, features[1][0] = 1, features[1][1] = 0.03f;
	const float zeros[64][4]{};
	// the middle of a blade, straw's and the green one's, as shares of its red
	const auto run = [&](const char* place, float amount) {
		const auto before = Before("RunGrass.hlsl", defines, "o.HPosition = clip; o.Color = float4(1, 1, 1, 1); o.TexCoord = float3(at, 1); o.VertexNormal = float4(0.2, 0.3, 0.93, 0.4 * (1 - at.y)); "
			"o.WorldPosition = float4(at * 100 + 200, -60, 1); o.PreviousWorldPosition = o.WorldPosition; o.ViewSpacePosition = float3(at, 200); o.Field = " + std::string(place) + ";");
		GpuLook look;
		look.field[0] = amount, look.field[1] = 1, look.field[2] = 1;
		const auto b12 = Constants(frame, sizeof(frame)), b5 = Constants(shared, sizeof(shared)), b6 = Constants(features, sizeof(features)), none = Constants(zeros, sizeof(zeros)), b13 = Constants(&look, sizeof(look));
		const auto p = ReadBack(Draw(ours.Get(), 32, 32, { { 0, &texture }, { 1, &white } }, { { 0, none.Get() }, { 4, none.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 11, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, before.Get()));
		const auto dot = [&](int x) { const float* d = &p[(16 * 32 + x) * 4]; return std::array<float, 3>{ d[0], d[1] / d[0], d[2] / d[0] }; };
		return std::pair{ dot(4), dot(28) };
	};
	const char *dry = "float3(0, 0, 0.5)", *damp = "float3(1, 0, 0.5)", *rusty = "float3(0, 1, 0.5)";
	const auto today = run(dry, 0), elsewhere = run(rusty, 0), wheat = run(dry, 1), olive = run(damp, 1), rust = run(rusty, 1);
	std::printf("     straw's green and blue as shares of its red: today %.2f %.2f; wheat %.2f %.2f, olive %.2f %.2f, rust %.2f %.2f\n", today.first[1], today.first[2], wheat.first[1], wheat.first[2], olive.first[1], olive.first[2], rust.first[1], rust.first[2]);
	if (today != elsewhere)
		return "off is not off";
	for (const auto& [straw, green] : { wheat, olive, rust })
		for (int c = 0; c < 3; ++c)
			if (std::abs(green[c] - today.second[c]) > 0.01f)
				return "green grass is touched";
	if (!(wheat.first[2] > 2.3f * today.first[2]))
		return "wheat is as orange as the straw was";
	if (!(rust.first[2] > 2.3f * today.first[2]))
		return "rust is orange: whoever stands in it has an orange field";
	if (!(olive.first[1] > wheat.first[1] + 0.05f && rust.first[1] < wheat.first[1] - 0.05f && rust.first[0] < 0.85f * wheat.first[0]))
		return "every place has the same colour";
	return "";
}

static std::string FlatGrassWrong(const Fault& fault = {})
{
	// Six dots of one place: straw and a green blade under the flat grass's own vertex colour, straw under others; the same straw as the real field paints it
	std::string file = ReadText(shaders / "Look/GrassField.hlsli");
	if (!fault.first.empty()) {
		const auto at = file.find(fault.first);
		if (at == std::string::npos)
			return "the planted fault finds nothing";
		file.replace(at, fault.first.size(), fault.second);
	}
	std::filesystem::create_directories(shaders / "LookTest");
	std::ofstream(shaders / "LookTest/GrassField.hlsli", std::ios::binary) << file;
	std::ofstream(shaders / "FlatGrassTest.hlsl", std::ios::binary) << "#include \"LookTest/GrassField.hlsli\"\nfloat4 main(float4 p : SV_POSITION0, float2 t : TEXCOORD0) : SV_Target0 { const float3 place = float3(17000 + 900 * floor(p.x), 24500, 0); "
		"const float3 straw = float3(0.40, 0.33, 0.14), leaf = float3(0.18, 0.27, 0.08); const float3 own = float3(178, 191, 191) / 255; "
		"if (p.y < 1) return float4(FlatGrassColour(straw, place) * own / kRealGrass, IsFlatGrass(own)); "
		"if (p.y < 2) return float4(FieldColour(straw, FieldAt(place.xy), FieldHash(floor(place.xy / 70)), 0.6), IsFlatGrass(float3(177, 191, 191) / 255)); "
		"return float4(FlatGrassColour(leaf, place) * own / kRealGrass, IsFlatGrass(float3(201, 201, 201) / 255)); }";
	const auto pixel = Pixel("FlatGrassTest.hlsl", {});
	GpuLook look;
	look.field[0] = look.field[1] = look.field[2] = 1;
	const float zeros[64][4]{};
	const auto b13 = Constants(&look, sizeof(look)), none = Constants(zeros, sizeof(zeros));
	const auto p = ReadBack(Draw(pixel.Get(), 40, 3, {}, { { 5, none.Get() }, { 6, none.Get() }, { 12, none.Get() }, { 13, b13.Get() } }));
	float least = 9, most = 0;
	for (int x = 0; x < 40; ++x) {
		const float *flat = &p[x * 4], *real = &p[(40 + x) * 4], *leaf = &p[(80 + x) * 4];
		if (flat[3] != 1 || real[3] != 0 || leaf[3] != 0)
			return "it does not know flat grass by its vertex colour, and by nothing else";
		for (int c = 0; c < 3; ++c)
			if (std::abs(flat[c] - real[c]) > 0.03f * real[0] + 0.002f)
				return "flat grass has another colour than the real grass of the same place";
		if (std::abs(leaf[0] - 0.18f) + std::abs(leaf[1] - 0.27f) + std::abs(leaf[2] - 0.08f) > 0.002f)
			return "green flat grass is painted";
		least = std::min(least, flat[1] / flat[0]), most = std::max(most, flat[1] / flat[0]);
	}
	std::printf("     40 places 900 units apart: flat grass's green as a share of its red goes from %.2f to %.2f\n", least, most);
	return most - least > 0.1f ? "" : "every place has the same colour";
}

static std::string FlowerWrong(const Fault& fault = {})
{
	// What makes a field lively keeps its own colour wherever it stands: rosy seed heads, violet and yellow flowers, white tufts, green leaves; straw does not
	std::string file = ReadText(shaders / "Look/GrassField.hlsli");
	if (!fault.first.empty()) {
		const auto at = file.find(fault.first);
		if (at == std::string::npos)
			return "the planted fault finds nothing";
		file.replace(at, fault.first.size(), fault.second);
	}
	std::filesystem::create_directories(shaders / "LookTest");
	std::ofstream(shaders / "LookTest/GrassField.hlsli", std::ios::binary) << file;
	const float own[7][3]{ { 0.48f, 0.33f, 0.35f }, { 0.38f, 0.28f, 0.44f }, { 0.90f, 0.80f, 0.12f }, { 0.72f, 0.72f, 0.74f }, { 0.18f, 0.27f, 0.08f }, { 0.40f, 0.33f, 0.14f }, { 0.70f, 0.58f, 0.40f } };
	std::string list;
	for (const auto& c : own)
		list += std::format("{}float3({}, {}, {})", list.empty() ? "" : ", ", c[0], c[1], c[2]);
	std::ofstream(shaders / "FlowerTest.hlsl", std::ios::binary) << "#include \"LookTest/GrassField.hlsli\"\nstatic const float3 own[7] = { " + list + " };\n"
		"float4 main(float4 p : SV_POSITION0, float2 t : TEXCOORD0) : SV_Target0 { return float4(FieldColour(own[(int)p.x], p.y < 1 ? float3(0, 0, 1) : p.y < 2 ? float3(1, 0, 1) : float3(0, 1, 1), 0.5, 0.6), 1); }";
	const auto pixel = Pixel("FlowerTest.hlsl", {});
	GpuLook look;
	look.field[0] = look.field[1] = look.field[2] = 1;
	const float zeros[64][4]{};
	const auto b13 = Constants(&look, sizeof(look)), none = Constants(zeros, sizeof(zeros));
	const auto p = ReadBack(Draw(pixel.Get(), 7, 3, {}, { { 5, none.Get() }, { 6, none.Get() }, { 12, none.Get() }, { 13, b13.Get() } }));
	const char* names[]{ "a rosy seed head", "a violet flower", "a yellow flower", "a white tuft", "a green leaf" };
	for (int y = 0; y < 3; ++y)
		for (int x = 0; x < 7; ++x) {
			float moved = 0;
			for (int c = 0; c < 3; ++c)
				moved = std::max(moved, std::abs(p[(y * 7 + x) * 4 + c] - own[x][c]));
			if (x < 5 && moved > 0.01f)
				return std::string(names[x]) + " is painted";
			if (x >= 5 && moved < 0.03f)
				return "straw is not painted";
		}
	return "";
}

static std::string FlatThroughWrong(const Fault& fault = {})
{
	// The sun's light through flat grass is what RunGrass.hlsl gives a real blade: its own function beside ours for every angle; a green blade's keeps its colour
	std::string file = ReadText(shaders / "Look/GrassField.hlsli");
	if (!fault.first.empty()) {
		const auto at = file.find(fault.first);
		if (at == std::string::npos)
			return "the planted fault finds nothing";
		file.replace(at, fault.first.size(), fault.second);
	}
	const std::string grass = ReadText(shaders / "RunGrass.hlsl");
	const auto begin = grass.find("float GetSoftLightMultiplier("), end = grass.find("\n}", begin);
	if (begin == std::string::npos || end == std::string::npos)
		return "RunGrass.hlsl has no GetSoftLightMultiplier any more";
	std::filesystem::create_directories(shaders / "LookTest");
	std::ofstream(shaders / "LookTest/GrassField.hlsli", std::ios::binary) << file;
	std::ofstream(shaders / "FlatThroughTest.hlsl", std::ios::binary) << "#include \"LookTest/GrassField.hlsli\"\n" + grass.substr(begin, end + 2 - begin) + "\n"
		"float4 main(float4 p : SV_POSITION0, float2 t : TEXCOORD0) : SV_Target0 { const float angle = floor(p.x) / 20 - 1; const float3 straw = float3(0.40, 0.33, 0.14), leaf = float3(0.18, 0.27, 0.08); "
		"if (p.y < 1) return float4(FlatGrassSoft(angle, 2), GetSoftLightMultiplier(angle, 2), FlatGrassSoft(angle, 1), GetSoftLightMultiplier(angle, 1)); "
		"return float4(FlatGrassThrough(straw, straw).xy, FlatGrassThrough(leaf, leaf).xy); }";
	const auto pixel = Pixel("FlatThroughTest.hlsl", {});
	GpuLook look;
	look.field[0] = look.field[1] = look.field[2] = 1;
	const float zeros[64][4]{};
	const auto b13 = Constants(&look, sizeof(look)), none = Constants(zeros, sizeof(zeros));
	const auto p = ReadBack(Draw(pixel.Get(), 41, 2, {}, { { 5, none.Get() }, { 6, none.Get() }, { 12, none.Get() }, { 13, b13.Get() } }));
	for (int x = 0; x < 41; ++x)
		if (std::abs(p[x * 4] - p[x * 4 + 1]) > 1e-3f || std::abs(p[x * 4 + 2] - p[x * 4 + 3]) > 1e-3f)
			return "flat grass lets through another share of the sun than a real blade";
	const float* straw = &p[41 * 4];
	if (!(straw[0] > 0.2f && straw[1] > 0.2f && straw[1] / straw[0] > 0.33f / 0.40f))
		return "the light through a dry blade is missing or as orange as the blade";
	return std::abs(straw[2] - 0.18f) + std::abs(straw[3] - 0.27f) < 0.002f ? "" : "the light through a green blade has not its colour";
}

static std::string LeafWrong(const Fault& fault = {})
{
	// A leaf, dry grass, bark and rock at every distance, the sun behind and in front: the functions themselves
	std::string source = "#include \"Look/Look.hlsli\"\nfloat4 main(float4 p : SV_POSITION0, float2 t : TEXCOORD0) : SV_Target0 { float3 texel = p.y < 1 ? float3(0.30, 0.36, 0.20) : p.y < 2 ? float3(0.60, 0.48, 0.25) : "
	                     "p.y < 3 ? float3(0.40, 0.34, 0.30) : float3(0.5, 0.5, 0.5); float d = 1000 * p.x; return float4(Look::FarLeaf(texel, float3(d, 0, 0)), Look::ThroughLeaf(texel, -1).y, Look::ThroughLeaf(texel, 1).y, Look::FlatGrass(float3(d, 0, 0))); }";
	std::string file = ReadText(shaders / "Look/Look.hlsli");
	if (!fault.first.empty()) {
		const auto at = file.find(fault.first);
		if (at == std::string::npos)
			return "the planted fault finds nothing";
		file.replace(at, fault.first.size(), fault.second);
	}
	std::filesystem::create_directories(shaders / "LookTest");
	std::ofstream(shaders / "LookTest/Look.hlsli", std::ios::binary) << file;
	source.replace(source.find("Look/Look"), 9, "LookTest/Look");
	std::ofstream(shaders / "LeafTest.hlsl", std::ios::binary) << source;
	const auto pixel = Pixel("LeafTest.hlsl", {});
	GpuLook look;
	look.parts[0] = 1;
	const float zeros[64][4]{};
	const auto b13 = Constants(&look, sizeof(look)), none = Constants(zeros, sizeof(zeros));
	const auto p = ReadBack(Draw(pixel.Get(), 40, 4, {}, { { 5, none.Get() }, { 6, none.Get() }, { 12, none.Get() }, { 13, b13.Get() } }));
	const auto at = [&](int x, int y, int c) { return p[(y * 40 + x) * 4 + c]; };
	if (at(5, 0, 0) != 0 || at(6, 0, 0) != 0)
		return "near trees are touched: they have this light from the game";
	if (at(20, 0, 0) < 0.9f)
		return "far leaves get nothing";
	if (at(5, 1, 3) != 0 || at(8, 1, 3) != 1)
		return "flat grass has not the colour of the real one beside it where that ends";
	if (at(20, 2, 0) > 0.05f || at(20, 3, 0) > 0.05f)
		return "bark or rock shines through";
	std::printf("     through a leaf with the sun behind it %.2f of its light, in front of it %.2f\n", at(20, 0, 1), at(20, 0, 2));
	if (!(at(20, 0, 1) > 0.2f && at(20, 0, 1) > at(20, 0, 2)))
		return "a leaf shines no more with the sun behind it";
	return "";
}

static std::string SharpenWrong(const Fault& fault = {})
{
	// Fine stripes at two distances, a still picture: what the picture's sharpening does to them
	constexpr UINT w = 64;
	std::vector<float> light, last, nearDepth, farDepth, motion;
	const Camera camera({ 0, 0, 0 }, 0, 0, 1, 1, 15, 353840, 1);
	for (UINT y = 0; y < w; ++y)
		for (UINT x = 0; x < w; ++x) {
			const float v = (x / 2 + y / 3) % 2 ? 0.55f : 0.35f;
			light.insert(light.end(), { v, v, v, 1 });
			last.insert(last.end(), { v, 0, 0, 1 });  // how bright it was, how often it flickered, how fast it moved
			nearDepth.push_back(camera.Depth(1500)), farDepth.push_back(camera.Depth(40000));
			motion.insert(motion.end(), { 0, 0, 0, 0 });
		}
	const Texture scene = MakeTexture(w, w, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), 16), before = MakeTexture(w, w, DXGI_FORMAT_R32G32B32A32_FLOAT, last.data(), 16), depthNear = MakeTexture(w, w, DXGI_FORMAT_R32_FLOAT, nearDepth.data(), 4),
				  depthFar = MakeTexture(w, w, DXGI_FORMAT_R32_FLOAT, farDepth.data(), 4), still = MakeTexture(w, w, DXGI_FORMAT_R32G32B32A32_FLOAT, motion.data(), 16);
	const auto today = Pixel("ISTemporalAA.hlsl", {}), ours = Pixel("ISTemporalAA.hlsl", { { "LOOK", nullptr } }, fault);
	float c[6][4]{}, frame[45][4]{};
	const float numbers[6][4]{ { 1.0f / w, 1.0f / w, 0, 0 }, {}, { 0.4f, 0.2f, 0.2f, 0.2f }, { 1.0f / w, 1.0f / w, 0, 0 }, { 0.8f, 0.9f, 0.3f, 0.3f }, { 0.3f, 0.3f, 0.3f, 0.3f } };
	std::memcpy(c, numbers, sizeof(c));
	for (int i = 0; i < 4; ++i)
		frame[43][i] = frame[44][i] = 1;
	frame[42][0] = 1;
	Moment m;
	m.grade = true;
	const GpuLook built = Fill(m, {}), off;
	const float zeros[64][4]{};
	const auto run = [&](ID3D11PixelShader* pixel, const Texture& depth, const GpuLook& look) {
		const auto own = Constants(c, sizeof(c)), b12 = Constants(frame, sizeof(frame)), b13 = Constants(&look, sizeof(look)), none = Constants(zeros, sizeof(zeros));
		return ReadBack(Draw(pixel, w, w, { { 0, &scene }, { 1, &before }, { 2, &still }, { 3, &depth }, { 4, &still }, { 5, &still } }, { { 2, own.Get() }, { 5, none.Get() }, { 6, none.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }));
	};
	const auto apart = [](const std::vector<float>& a, const std::vector<float>& b) {
		double most = 0;
		for (std::size_t i = 0; i < a.size(); ++i)
			most = std::max(most, double(std::abs(a[i] - b[i])));
		return most * 255;
	};
	const auto near_ = run(today.Get(), depthNear, off), far_ = run(today.Get(), depthFar, off);
	const double off1 = apart(near_, run(ours.Get(), depthNear, off)), off2 = apart(far_, run(ours.Get(), depthFar, off)), stays = apart(near_, run(ours.Get(), depthNear, built)), eases = apart(far_, run(ours.Get(), depthFar, built));
	std::printf("     still stripes: near %.3f of a step from today's, far %.1f\n", stays, eases);
	if (off1 > 0.02 || off2 > 0.02)
		return "off is not off";
	if (stays > 0.02)
		return "what is near lost its sharpness";
	if (eases < 0.5)
		return "what is far is as sharpened as before";
	return "";
}

static std::string LastStepWrong(const Fault& fault = {})
{
	// Our pass in the place of the upscaler's own sharpening: beside the file it takes the place of, on noise, flat patches and lights over white
	constexpr UINT w = 96;
	std::mt19937 dice(23);
	std::uniform_real_distribution<float> one(0, 1);
	std::vector<float> light, nearDepth, farDepth;
	const Camera camera({ 0, 0, 0 }, 0, 0, 1, 1, 15, 353840, 1);
	for (UINT y = 0; y < w; ++y)
		for (UINT x = 0; x < w; ++x) {
			const float base = x < 32 ? 0.05f : x < 64 ? 0.4f : 0.9f, noise = y < 64 ? 0.4f : 0.0f;
			for (int i = 0; i < 3; ++i)
				light.push_back(base * (1 + noise * (one(dice) * 2 - 1)));
			light.push_back(1);
			nearDepth.push_back(camera.Depth(1500)), farDepth.push_back(camera.Depth(40000));
		}
	const Texture scene = MakeTexture(w, w, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), 16), depthNear = MakeTexture(w, w, DXGI_FORMAT_R32_FLOAT, nearDepth.data(), 4),
				  depthFar = MakeTexture(w, w, DXGI_FORMAT_R32_FLOAT, farDepth.data(), 4);
	Moment m;
	m.grade = true;
	const GpuLook built = Fill(m, {});
	const auto run = [&](ID3D11ComputeShader* shader, const Texture& depth) {
		const float strength[4]{ 0.435f, 1, 0, 0 };
		const auto b0 = Constants(strength, sizeof(strength)), b13 = Constants(&built, sizeof(built));
		const Texture out = MakeTexture(w, w, DXGI_FORMAT_R32G32B32A32_FLOAT, nullptr, 16);
		Dispatch(shader, out, { { 0, &scene }, { 1, &depth } }, { { 0, b0.Get() }, { 13, b13.Get() } });
		return ReadBack(out);
	};
	const auto theirs = Compute("Upscaling/RCAS/RCAS.hlsl"), ours = Compute("Look/SharpenCS.hlsl", fault);
	const auto before = run(theirs.Get(), depthNear), near_ = run(ours.Get(), depthNear), far_ = run(ours.Get(), depthFar);
	double apart = 0, full = 0, left = 0;
	for (std::size_t i = 0; i < light.size(); ++i) {
		if (i % 4 == 3)
			continue;
		apart = std::max(apart, double(std::abs(before[i] - near_[i])) * 255);
		full += std::abs(before[i] - light[i]), left += std::abs(far_[i] - light[i]);
	}
	std::printf("     the upscaler's last step: near %.4f of a step from its own, far %.0f%% of its sharpening left\n", apart, 100 * left / full);
	if (!(apart < 0.02))
		return "what is near is not sharpened as before";
	if (!(left / full > 0.25 && left / full < 0.4))
		return "what is far does not get a third";
	return "";
}

int main(int count, char** words)
{
	shaders = words[1];
	if (!StartGpu(true))
		return std::printf("FAIL no renderer\n"), 2;
	auto real = Weathers(count > 2 ? words[2] : nullptr);
	auto cases = Invented(400);
	std::printf("%zu hours of real weathers, %zu invented ones\n", real.size(), cases.size());
	if (!real.empty())
		Gaps(real);
	cases.insert(cases.begin(), real.begin(), real.end());
	Numbers(cases);
	Lights(cases);

	const Picture picture;
	const auto good = [](const char* what, const std::string& wrong) { Check(wrong.empty(), std::string(what) + (wrong.empty() ? "" : ": " + wrong)); };
	const auto caught = [](const char* what, const std::string& wrong) { Check(!wrong.empty(), std::string("planted: ") + what + (wrong.empty() ? " goes unseen" : " is found (" + wrong + ")")); };
	good("the haze of the real shader: today's inside 12,000 units in every sky, no edge where ours starts, today's all over with the numbers off", HazeWrong(picture, cases));
	std::vector<Case> few(cases.begin(), cases.begin() + std::min<std::size_t>(cases.size(), 40));
	caught("ours starting at 11,000", HazeWrong(picture, few, { "lookRange > LookAirRate.w", "lookRange > LookAirRate.w - 1000" }));
	caught("the fitted fog on what is near", HazeWrong(picture, few, { "float4 fogParam = Look::AirIsOn() ? LookFog : FogParam;", "float4 fogParam = FogParam;" }));
	caught("shapes in a storm that hides everything", HazeWrong(picture, few, { "smoothstep(0, 0.4, game)", "1" }));
	caught("depth in place of distance", HazeWrong(picture, few, { "lookRange = length(lookRay.xyz)", "lookRange = fogDistanceFactor" }));
	good("the day grade of the real shader: off is today's, what is not bright is as bright as it was, a soft top, never backwards, fades as they were", ToneWrong());
	caught("a grade without its switch", ToneWrong({ "if (LookGrade.x > 0 && !isHDR)", "if (!isHDR)" }));
	caught("a torch's light taken down", ToneWrong({ "return min(light, LookGrade.z) + width", "return light * 0.9 * min(1, LookGrade.z / light) + width" }));
	caught("a hard top", ToneWrong({ "outputColor = Look::Grade(outputColor);", "outputColor = 1.4 * Look::Grade(outputColor);" }));
	good("night: grass, rock and snow blue and as bright as before, wood grey and never violet; windows near and far, fires, stars, spells and the sky as they were", NightWrong({}, true));
	caught("lamplight gone blue", NightWrong({ "* (1 - lamp) *", "*" }));
	caught("far windows white as they were", NightWrong({ "(1 - smoothstep(0.9, 0.97, c.y / c.x))", "(1 - smoothstep(0.76, 0.9, c.y / c.x))" }));
	caught("violet wood as it was", NightWrong({ "seen.y += max(0", "seen.y += 0 * max(0" }));
	caught("wood as blue as stone", NightWrong({ "lerp(1, 0.35 * land, brown)", "1" }));
	caught("a spell and the night sky gone grey", NightWrong({ "depth < 1 ? smoothstep(0.4, 0.65, c.y / min(c.x, c.z)) : 0", "1" }));
	caught("the sky taken for land", NightWrong({ "depth < 1 ?", "true ?" }));
	good("shade at noon near by: dim instead of black, its own colour, what was darker stays darker; what is not dark, what is far and any low sun to the bit", ShadeWrong({}, true));
	caught("black shade as it was", ShadeWrong({ "return colour * (1 + LookMist.w * near", "return colour * (1 + 0.2 * LookMist.w * near" }));
	caught("everything lighter", ShadeWrong({ "saturate(1 - Color::RGBToLuminance(colour) / 0.22)", "saturate(1 - Color::RGBToLuminance(colour) / 0.6)" }));
	caught("far mountains paler", ShadeWrong({ "return colour * (1 + LookMist.w * near", "return colour * (1 + LookMist.w" }));
	caught("a place without a depth lifted too", ShadeWrong({ ", near = depth > 0 ? 1", ", near = depth >= 0 ? 1" }));
	caught("a grey veil in place of light", ShadeWrong({ "return colour * (1 + LookMist.w * near * dark * dark);", "return colour + 0.04 * LookMist.w * near * dark * dark;" }));
	good("over the Reach the haze lies in the valleys; its low land and every other place as before, off is off, no jump", ReachWrong(Fill, true));
	caught("every height as clear as the Reach's", ReachWrong([](const Moment& m, const Tuning& t) { Moment other = m; other.kind.reach = 1; return Fill(other, t); }));
	caught("the Reach as it was", ReachWrong([](const Moment& m, const Tuning& t) { Moment other = m; other.kind.reach = 0; return Fill(other, t); }));
	caught("the valleys emptied too", ReachWrong([](const Moment& m, Tuning t) { t.airThick = Mix(1, 0.6f, m.kind.reach * t.airReach); return Fill(m, t); }));
	good("fire: planks, walls and faces by a brazier are orange when bright, a flame's body too, its heart burns white; snow, cloth, blood, cream light and every weather's sky to the bit as before; nothing in a low sun", FireWrong(real.empty() ? cases : real, {}, true));
	caught("snow and a cream lamp made deeper too", FireWrong(few, { "smoothstep(0.64, 0.82, green)", "0" }));
	caught("an evening sky gone orange", FireWrong(few, { "lerp(max(near, burns), near * smoothstep(1.5, 2.2, red), LookFire.w)", "1" }));
	caught("pale wood orange in the noon sun", FireWrong(few, { "smoothstep(1.5, 2.2, red)", "burns" }));
	caught("no depth taken for near by", FireWrong(few, { "float near = depth > 0 ? 1", "float near = depth >= 0 ? 1" }));
	caught("a fire with no white heart", FireWrong(few, { "* (1 - smoothstep(2, 6, red));", ";" }));
	caught("a face as red as a beetroot", FireWrong(few, { "max(light / red, kEmber)", "light / red" }));
	caught("red cut off at white", FireWrong(few, { "outputColor = Look::FlameTop(outputColor, flame);", "" }));
	caught("today's pale planks", FireWrong(few, { "lerp(curved, kept, flame)", "curved" }));
	good("lamps and fires by day: a glow in the sun, all of their light in a dark arch, by night and indoors, no step, the stronger stays the stronger, off is off", DayFireWrong(cases, LampByDay, Daylight, true));
	const auto day = [&](const LampRule& lamp, const DaylightRule& daylight = Daylight) { return DayFireWrong(few, lamp, daylight); };
	caught("half of every lamp", day([](float, float, float sky, float daylight, const Tuning& t) { const float left = 1 - 0.5f * t.dayFire * daylight * Smooth(t.dayFireShade, 0.6f, sky); return LampLeft{ left, left }; }));
	caught("a dark arch by day", day([](float strength, float reach, float, float daylight, const Tuning& t) { return LampByDay(strength, reach, 1, daylight, t); }));
	caught("lamps switched at sunrise", day(LampByDay, [](float sunUp, const Rgb& sun) { return sunUp > 0.5f ? Daylight(1, sun) : 0.0f; }));
	caught("a storm as bright as the sun", day(LampByDay, [](float sunUp, const Rgb& sun) { return Light(sun) > 0 ? sunUp : 0.0f; }));
	caught("all lamps cut off at one strength", day([](float strength, float reach, float sky, float daylight, const Tuning& t) { auto left = LampByDay(strength, reach, sky, daylight, t); left.strength *= strength > 2 ? 0.3f : 1; return left; }));
	caught("a switch that does nothing", day([](float strength, float reach, float sky, float daylight, Tuning t) { t.dayFire = 1; return LampByDay(strength, reach, sky, daylight, t); }));
	good("noon under a deep roof: the back of an open stable is dim, not black; a porch, a gateway in the rock, a wood, a meadow and what a torch lights stay; nothing at night, late, indoors or off", RoofWrong({}, {}, true));
	caught("a stable as black as it was", RoofWrong({}, { "float much = RoofEye.w * dark", "float much = 0.2 * RoofEye.w * dark" }));
	caught("every shade lifted", RoofWrong({ "(1 - smoothstep(0.25, 0.38, under.z)) *", "" }));
	caught("a gateway in the rock lifted", RoofWrong({ "* smoothstep(0.54, 0.66, over.z)", "" }));
	caught("a torch's light washed out", RoofWrong({}, { "* (1 - lamp);", ";" }));
	caught("the grid read from the wrong place", RoofWrong({}, { "(RoofEye.xyz + away) / kRoofGrid", "away / kRoofGrid" }));
	caught("light under roofs the grid no longer knows", RoofWrong({}, { "much * inside *", "much *" }));
	good("a white fog's light has the fog's colour and the brightness it had; every other weather and every night to the bit, FogLight=0 too",
		FogColourWrong(cases, [](const LandLight& land, const Rgb& c) { return land.Sky(c); }, true));
	caught("a birch violet in the fog", FogColourWrong(cases, [](const LandLight& land, const Rgb& c) { return Rgb{ c[0] * land.sky, c[1] * land.sky, c[2] * land.sky }; }));
	caught("light in the fog's colour and as bright as the fog", FogColourWrong(cases, [](LandLight land, const Rgb& c) {
		const Rgb is = land.Sky(c);
		return Rgb{ Mix(is[0], land.fogTint[0], land.inFog), Mix(is[1], land.fogTint[1], land.inFog), Mix(is[2], land.fogTint[2], land.inFog) };
	}));
	caught("grey light in every weather", FogColourWrong(few, [](LandLight land, const Rgb& c) { land.inFog = std::max(land.inFog, 0.2f); return land.Sky(c); }));
	good("the sky's dither: as bright as before, one step high", SkyWrong());
	caught("the pattern ten steps high", SkyWrong({}, 0));
	caught("a darker sky", SkyWrong({ "noiseGrad = lerp(noiseGrad, Look::kDitherMean, LookParts.z);", "noiseGrad = 0;" }));
	good("our own clouds are lit from the sun's side; anybody else's to the bit as before, and ours too with Clouds=0", CloudsWrong());
	caught("every cloud taken for ours", CloudsWrong({ "return size.x == size.y * 2 && size.y >= 512;", "return true;" }));
	caught("the sun taken from the wrong side", CloudsWrong({ "float3(ray.y, -ray.x, 0)", "float3(-ray.y, ray.x, 0)" }));
	good("in a fog that hides every mountain the foot of the sky goes with them; in any other weather the sky is as it was", ClosedWrong(cases));
	caught("a veil over every sky", ClosedWrong(cases, { "smoothstep(0.8, 1, GameFog(60000))", "1.0" }));
	caught("a mountain's tip hanging in the fog", ClosedWrong(cases, { "0.02), 2.5)", "0.02), 1.5)" }));
	caught("mountains cut out of a storm's sky", ClosedWrong(cases, { "smoothstep(0.8, 1, GameFog(60000))", "0.0" }));
	good("the mist round far mountains: nothing new inside 12,000 units, lighter and less blue beyond, hides as much as before, off is off", MistWrong());
	caught("mist changed up close", MistWrong({ "if (!AirIsOn() || beyond <= 0)", "if (!AirIsOn())" }));
	caught("mist with all of the haze", MistWrong({ "GameFog(range), LookMist.y)", "GameFog(range), 3)" }));
	good("grass: shade at its foot, calm plumes, the hue it had, off is today's", GrassWrong());
	caught("orange grass", GrassWrong({ "lit *= Straw(blade);", "lit *= Straw(blade) * float3(1, 0.85, 0.6);" }));
	caught("shade that is not there", GrassWrong({ "diffuseColor = Look::Grass(diffuseColor * shade, albedo);", "diffuseColor = Look::Grass(diffuseColor, albedo);" }));
	good("a field is not one colour: wheat, olive and rust by place, none of them orange, green grass untouched, off is off", FieldWrong());
	caught("light coloured twice", FieldWrong({ "through = lerp(albedo, FieldLight(albedo), FIELD_THROUGH * dry);", "through = albedo;" }));
	caught("rust as red as it was at first", FieldWrong({ "albedo = FieldColour(", "albedo = lerp(1, float3(1.2, 1, 0.8), input.Field.y * dry) * FieldColour(" }));
	caught("one colour everywhere", FieldWrong({ "float3(input.Field.xy, 1)", "float3(0, 0, 1)" }));
	caught("green grass painted", FieldWrong({ "albedo = FieldColour(", "albedo = 1.1 * FieldColour(" }));
	good("rosy seed heads, flowers, white tufts and green leaves keep their colour in every place, straw does not", FlowerWrong());
	caught("rosy seed heads painted as straw", FlowerWrong({ "return dry * smoothstep(1.0, 1.15, blade.y / max(blade.z, 1e-4))", "return dry" }));
	caught("yellow flowers painted as straw", FlowerWrong({ "* (1 - petal);", ";" }));
	good("flat far grass: known by its vertex colour alone, the colour of the real grass of the same place, green untouched", FlatGrassWrong());
	caught("flat grass as blue as its vertex colour", FlatGrassWrong({ "* kRealGrass / kFlatGrass", "* kRealGrass / FieldLight(kFlatGrass)" }));
	caught("flat grass in one colour", FlatGrassWrong({ "FieldColour(blade, FieldAt(place.xy)", "FieldColour(blade, FieldAt(0)" }));
	good("flat far grass: the sun shines through it as through a real blade, green stays green", FlatThroughWrong());
	caught("half the sun through flat grass", FlatThroughWrong({ "return saturate(bent.x - bent.y);", "return 0.5 * saturate(bent.x - bent.y);" }));
	caught("green blades shining grey", FlatThroughWrong({ "FIELD_THROUGH * FieldDry(blade)", "FIELD_THROUGH" }));
	caught("trees taken for grass", FlatGrassWrong({ "< 0.5 / 255", "< 30.0 / 255" }));
	good("light through far leaves: leaves only, far ones only, most with the sun behind", LeafWrong());
	caught("near leaves lit twice", LeafWrong({ "smoothstep(7000, 12000, length(fromCamera))", "1" }));
	caught("flat grass pale at the edge of the real one", LeafWrong({ "smoothstep(6000, 8192, length(fromCamera))", "FarAway(fromCamera)" }));
	good("the sharpening: near as it was, far eased off", SharpenWrong());
	caught("eased off everywhere", SharpenWrong({ "Look::Sharpness(depthTex.Sample(depthSampler, drCenter).x)", "LookSharpen.z" }));
	good("the last step after FSR and DLSS: near by the same as theirs, far a third of it", LastStepWrong());
	caught("the last step as strong on what is far", LastStepWrong({ "lobe *= Look::Sharpness(Depth.Load(at));", "" }));
	caught("a speck sharpened in full", LastStepWrong({ "(1 - 0.5 * speck)", "1" }));
	std::printf("%d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
