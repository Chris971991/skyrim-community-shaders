// Dovakarn: tests of the light round the sun (src/Dovakarn/SunlightMath.h) and of the real shaders that make it, without the game: draws into
// textures only.
//   python tools/sunlight/sunlight-test.py          the checks
//   python tools/sunlight/sunlight-test.py --cost   what every pass costs on this PC's graphics card, by its own clock (timestamps)
// Every check is run again with a fault planted in the numbers or in the shaders, and has to find it.
#include "sun-gpu.h"

#include <d3d11shader.h>
#include <dxgi1_4.h>

#include <algorithm>

using Fault = std::pair<std::string, std::string>;
using Chooser = std::function<Source(const Sky&, const Tuning&)>;
using Filler = std::function<GpuSun(const Source&, const View&, bool, float)>;

static int checks = 0, failed = 0;
static void Good(const char* what, const std::string& wrong)
{
	++checks, failed += !wrong.empty();
	std::printf("%s %s%s\n", wrong.empty() ? "ok  " : "FAIL", what, wrong.empty() ? "" : (": " + wrong).c_str());
}
static void Caught(const char* what, const std::string& wrong)
{
	++checks, failed += wrong.empty();
	std::printf("%s planted: %s %s\n", wrong.empty() ? "FAIL" : "ok  ", what, wrong.empty() ? "goes unseen" : ("is found (" + wrong + ")").c_str());
}
template <class... A>
static std::string Text(const char* format, A... a)
{
	char out[400];
	std::snprintf(out, sizeof(out), format, a...);
	return out;
}

constexpr float kDegree = 3.14159265f / 180;

// The sun's way over the land by SkySync's rule, as local-tools/sky/view.py has it
static Rgb SunAtHour(float hour)
{
	const float turn = 3.14159265f * (hour - 6.75f) / 12.5f;
	return { std::cos(turn), -std::sin(turn) * std::cos(55 * kDegree), std::sin(turn) * std::sin(55 * kDegree) };
}

static Sky ClearSky(float hour)
{
	Sky s;
	s.on = true;
	s.hour = DovakarnLook::HourOf(hour, 5, 9, 17, 21);
	s.sun = SunAtHour(hour);
	const float day = std::clamp(s.sun[2] * 4 + 0.3f, 0.0f, 1.0f), high = std::clamp(s.sun[2] * 2, 0.0f, 1.0f);
	s.sunlight = { 0.9f * day, (0.5f + 0.35f * high) * day, (0.2f + 0.55f * high) * day };
	s.disc = { day, day * 0.95f, day * 0.85f };
	s.stars = { s.hour.night, s.hour.night, s.hour.night };
	s.moon = { 0.3f, 0.86f, 0.41f };
	s.moonlight = 1;
	return s;
}

static float Most(const Rgb& c) { return std::max(c[0], std::max(c[1], c[2])); }

// ---- the numbers ----

static std::string SourceWrong(const Chooser& choose)
{
	const Tuning on{ 1, 1 };
	const Source morning = choose(ClearSky(8), on), noon = choose(ClearSky(13), on), evening = choose(ClearSky(18.3f), on), night = choose(ClearSky(1), on);
	if (choose(ClearSky(8), {}).Any())
		return "something is left with both switches off";
	if (choose(ClearSky(8), { 1, 0 }).glow > 0 || choose(ClearSky(8), { 0, 1 }).rays > 0)
		return "a switch moves the other's part";
	if (!(morning.rays > 0.8f && evening.rays > 0.8f && noon.rays > 0.2f && noon.rays < 0.5f * morning.rays))
		return Text("beams %.2f in the morning, %.2f at noon, %.2f in the evening", morning.rays, noon.rays, evening.rays);
	if (!(evening.colour[2] < 0.75f * evening.colour[0]))
		return "the evening's light is not warm";
	if (!(night.moon && night.rays > 0.05f && night.rays < 0.3f && night.glow < 0.15f && night.ghosts == 0 && night.colour[2] > night.colour[0]))
		return Text("the moon: beams %.2f, glare %.2f, reflections %.2f", night.rays, night.glow, night.ghosts);
	for (float hour = 0; hour < 24; hour += 0.5f)
		for (const DovakarnLook::Kind kind : { DovakarnLook::Kind{ 0, 1, 0 }, DovakarnLook::Kind{ 0, 0, 1 }, DovakarnLook::Kind{ 1, 1, 0 } }) {
			Sky s = ClearSky(hour);
			s.kind = kind;
			if (choose(s, on).Any())
				return Text("light in rain or snow at %.1f", hour);
		}
	Sky closed = ClearSky(12), indoors = ClearSky(12), blind = ClearSky(1);
	closed.disc = {};
	indoors.on = false;
	blind.stars = {};
	if (choose(closed, on).Any() || choose(blind, on).Any())
		return "light under a closed sky";
	if (choose(indoors, on).Any())
		return "light where the look does not run";
	// Nothing jumps while the day goes by (a game hour is three minutes: a step here is a thirtieth of a second)
	Source before = choose(ClearSky(0), on);
	for (float hour = 0; hour < 24; hour += 0.0002f) {
		const Source s = choose(ClearSky(hour), on);
		if (s.moon == before.moon || !before.Any() || !s.Any()) {
			if (std::abs(s.rays - before.rays) > 0.01f || std::abs(s.glow - before.glow) > 0.01f)
				return Text("a jump at %.3f", hour);
		} else if (before.rays + s.rays > 0.02f)
			return Text("from the one light to the other in one step at %.3f", hour);
		before = s;
	}
	return "";
}

static View Looking(const Camera& c, UINT width, UINT height)
{
	View v;
	for (int i = 0; i < 3; ++i)
		v.right[i] = c.right[i], v.up[i] = c.up[i], v.ahead[i] = c.ahead[i];
	v.wide = c.tanX, v.high = c.tanY, v.nearest = c.near_, v.farthest = c.far_, v.width = width, v.height = height;
	return v;
}

constexpr float kHigh = 0.472f;  // half the picture's height as a tangent: Skyrim's 80 degrees at 16:9

static Camera Eye(float yaw, float pitch, UINT width, UINT height, float high = kHigh)
{
	return Camera({ 0, 0, 0 }, yaw * kDegree, pitch * kDegree, high * width / height, high, 15, 353840, 1);
}

static std::string EdgeWrong(const Filler& fill)
{
	const Source s = Choose(ClearSky(18), { 1, 1 });
	const float straight = std::atan2(s.to[0], s.to[1]) / kDegree, half = std::atan(kHigh * 21 / 9) / kDegree;
	float before = 1, gone = 0;
	for (float turn = 0; turn < 180; turn += 0.1f) {
		const GpuSun g = fill(s, Looking(Eye(straight + turn, 5, 2100, 900), 2100, 900), true, 0.016f);
		if (turn < half - 1 && g.at[2] < 0.999f)
			return Text("fades while it is still in the picture, %.1f degrees from its middle", turn);
		if (std::abs(g.at[2] - before) > 0.03f)
			return Text("jumps from %.2f to %.2f at %.1f degrees", before, g.at[2], turn);
		if (!(g.at[2] <= before + 1e-6f))
			return "comes back past the edge";
		if (g.at[2] > 0)
			gone = turn;
		before = g.at[2];
	}
	return gone > half + 11 ? Text("still there %.1f degrees past the edge", gone - half) : gone < half + 4 ? "gone at the very edge" : "";
}

static std::string DepthWrong(const Filler& fill)
{
	const Camera c = Eye(0, 0, 1600, 900);
	const GpuSun g = fill(Choose(ClearSky(13), { 1, 1 }), Looking(Eye(180, 40, 1600, 900), 1600, 900), true, 0);
	for (const float range : { 40.0f, 900.0f, 12000.0f, 150000.0f }) {
		const float back = g.right[3] / (g.up[3] - c.Depth(range));
		if (std::abs(back / range - 1) > 0.03f)
			return Text("%.0f units read back as %.0f", range, back);
	}
	return "";
}

// ---- the shaders ----

struct World
{
	std::function<float(const Rgb&)> range = [](const Rgb&) { return 0.0f; };   // how far it is that way, 0: the sky
	std::function<float(const Rgb&)> clouds = [](const Rgb&) { return 0.0f; };  // how much they hide
};

struct Drawn
{
	UINT width = 0, height = 0;  // of the small picture
	std::vector<float> light;    // rgb, shade
	std::vector<float> eye;
	GpuSun g;

	const float* At(int x, int y) const { return &light[(std::size_t(std::clamp(y, 0, int(height) - 1)) * width + std::clamp(x, 0, int(width) - 1)) * 4]; }
	float Lum(int x, int y) const { const float* p = At(x, y); return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]; }
	Rgb Ray(int x, int y) const
	{
		const float u = ((x * 4 + 2) * g.full[2] * 2 - 1) * g.view[0], v = (1 - (y * 4 + 2) * g.full[3] * 2) * g.view[1], over = 1 / std::sqrt(1 + u * u + v * v);
		Rgb r;
		for (int i = 0; i < 3; ++i)
			r[i] = (g.right[i] * u + g.up[i] * v + g.ahead[i]) * over;
		return r;
	}
};

static float Apart(const Rgb& a, const Rgb& b) { return std::acos(std::clamp(Dot(a, b), -1.0f, 1.0f)) / kDegree; }

static Texture DepthOf(const World& world, const Camera& c, UINT width, UINT height)
{
	std::vector<float> depth(std::size_t(width) * height);
	for (UINT y = 0; y < height; ++y)
		for (UINT x = 0; x < width; ++x) {
			const float u = ((x + 0.5f) / width * 2 - 1) * c.tanX, v = (1 - (y + 0.5f) / height * 2) * c.tanY, over = 1 / std::sqrt(1 + u * u + v * v);
			Rgb r;
			for (int i = 0; i < 3; ++i)
				r[i] = (c.right[i] * u + c.up[i] * v + c.ahead[i]) * over;
			const float range = world.range(r);
			depth[std::size_t(y) * width + x] = range > 0 ? c.Depth(range * over) : 1.0f;
		}
	return MakeTexture(width, height, DXGI_FORMAT_R32_FLOAT, depth.data(), 4);
}

static ComPtr<ID3D11ShaderResourceView> CloudsOf(const World& world, UINT side = 128)
{
	std::vector<float> cube;
	for (int face = 0; face < 6; ++face)
		for (UINT j = 0; j < side; ++j)
			for (UINT i = 0; i < side; ++i) {
				const float x = (i + 0.5f) / side * 2 - 1, y = 1 - (j + 0.5f) / side * 2;
				const Rgb ways[6]{ { 1, y, -x }, { -1, y, x }, { x, 1, -y }, { x, -1, y }, { x, y, 1 }, { -x, y, -1 } };
				Rgb r = ways[face];
				const float over = 1 / std::sqrt(Dot(r, r));
				cube.push_back(world.clouds({ r[0] * over, r[1] * over, r[2] * over }));
			}
	return Cube(cube.data(), side);
}

struct Passes : SunPasses
{
	explicit Passes(const char* file = "", const Fault& fault = {}) :
		SunPasses(file, fault) { kept = DXGI_FORMAT_R32G32B32A32_FLOAT; }

	Drawn Draw(const World& world, const Camera& c, UINT width, UINT height, const Source& s, float seconds = 0)
	{
		Drawn d;
		d.g = DovakarnSunlight::Fill(s, Looking(c, width, height), true, seconds);
		const Texture depth = DepthOf(world, c, width, height);
		const auto clouds = CloudsOf(world);
		const Texture* out_ = Run(depth.view.Get(), clouds.Get(), d.g);
		d.width = Small(width), d.height = Small(height);
		d.light = out_ ? ReadBack(*out_) : std::vector<float>(std::size_t(d.width) * d.height * 4);
		d.eye = Eye();
		return d;
	}
};

constexpr UINT kW = 1376, kH = 576;  // 21:9, a multiple of the small picture's

static float Yaw(const Rgb& to) { return std::atan2(to[0], to[1]) / kDegree; }
static float Pitch(const Rgb& to) { return std::asin(to[2]) / kDegree; }

static std::string FiniteWrong(const Drawn& d)
{
	for (const float v : d.light)
		if (!std::isfinite(v) || v < 0)
			return Text("a dot of %f", v);
	return "";
}

static std::string OpenSkyWrong(Passes& p)
{
	// A sky with nothing in it: no beams, and the glare stays round the sun
	const Source s = Choose(ClearSky(18), { 1, 1 }), beams = Choose(ClearSky(18), { 1, 0 });
	const Camera c = Eye(Yaw(s.to) + 14, 4, kW, kH);
	const World empty;
	Drawn d = p.Draw(empty, c, kW, kH, beams);
	float most = 0;
	for (std::size_t i = 0; i < d.light.size(); ++i)
		most = std::max(most, d.light[i]);
	if (most > 0.004f)
		return Text("beams of %.3f in a wholly open sky", most);
	d = p.Draw(empty, c, kW, kH, s);
	if (const auto wrong = FiniteWrong(d); !wrong.empty())
		return wrong;
	double sum = 0, count = 0;
	for (UINT y = 0; y < d.height; ++y)
		for (UINT x = 0; x < d.width; ++x)
			if (Apart(d.Ray(x, y), s.to) > 25)
				sum += d.Lum(x, y), ++count;
	const double veil = sum / count;
	std::printf("     a clear evening, sun in the picture: beyond 25 degrees of it %.4f of light more (white is about 1)\n", veil);
	return veil > 0.02 ? Text("a veil of %.3f over the whole picture", veil) : "";
}

// Mountains up to `top` degrees over the edge of the world, 40,000 units off
static World Land(float top)
{
	World w;
	w.range = [=](const Rgb& r) { return Pitch(r) < top ? 40000.0f : 0.0f; };
	return w;
}

static std::string HiddenWrong(Passes& p)
{
	// Behind a mountain far wider than the picture: nothing; half behind an edge: half; a wood of posts: in between
	const Source s = Choose(ClearSky(18), { 1, 1 });
	const Camera c = Eye(Yaw(s.to) + 10, 6, kW, kH);
	const float height = Pitch(s.to);
	const auto brightest = [&](const Drawn& d) { float m = 0; for (std::size_t i = 0; i < d.light.size(); ++i) m = std::max(m, d.light[i]); return m; };
	const float open = brightest(p.Draw({}, c, kW, kH, s)), closed = brightest(p.Draw(Land(60), c, kW, kH, s));
	if (closed > 0.002f)
		return Text("light of %.3f through a mountain", closed);
	const Drawn half = p.Draw(Land(height), c, kW, kH, s);
	if (!(half.eye[0] > 0.35f && half.eye[0] < 0.65f))
		return Text("half a sun counts as %.2f", half.eye[0]);
	World twigs;
	twigs.range = [&](const Rgb& r) { return std::fmod(Yaw(r) + 720, 0.5f) < 0.25f ? 700.0f : 0.0f; };
	const float through = p.Draw(twigs, c, kW, kH, s).eye[0];
	if (!(through > 0.25f && through < 0.75f))
		return Text("a sun behind twigs counts as %.2f", through);
	return open < 0.3f ? Text("the open sun's glare is only %.2f", open) : "";
}

static std::string CloudWrong(Passes& p)
{
	// A cloud just before the sun hides it; the same cloud anywhere else does not; whichever way the camera stands
	for (const float hour : { 8.0f, 13.0f, 18.0f }) {
		const Source s = Choose(ClearSky(hour), { 1, 1 });
		const Camera c = Eye(Yaw(s.to) - 12, Pitch(s.to) - 5, kW, kH);
		World w;
		w.clouds = [&](const Rgb& r) { return Apart(r, s.to) < 6 ? 1.0f : 0.0f; };
		const float hidden = p.Draw(w, c, kW, kH, s).eye[0];
		const Rgb elsewhere = SunAtHour(hour + 1.6f);
		w.clouds = [&](const Rgb& r) { return Apart(r, elsewhere) < 6 ? 1.0f : 0.0f; };
		const float free_ = p.Draw(w, c, kW, kH, s).eye[0];
		if (hidden > 0.02f || free_ < 0.98f)
			return Text("at %.0f:00 a cloud before the sun leaves %.2f of it, one beside it %.2f", hour, hidden, free_);
	}
	return "";
}

static std::string PlaceWrong(Passes& p)
{
	// The brightest dot is where the camera sees the sun
	const Source s = Choose(ClearSky(17.5f), { 0, 1 });
	for (const auto& [turn, tilt] : { std::pair{ -30.0f, 0.0f }, std::pair{ 0.0f, 20.0f }, std::pair{ 25.0f, 8.0f }, std::pair{ 12.0f, -2.0f } }) {
		const Drawn d = p.Draw({}, Eye(Yaw(s.to) + turn, tilt, kW, kH), kW, kH, s);
		int bx = 0, by = 0;
		for (UINT y = 0; y < d.height; ++y)
			for (UINT x = 0; x < d.width; ++x)
				if (d.Lum(x, y) > d.Lum(bx, by))
					bx = x, by = y;
		if (const float off = Apart(d.Ray(bx, by), s.to); off > 0.7f)
			return Text("the glare is %.1f degrees beside the sun", off);
	}
	return "";
}

static std::string BeamWrong(Passes& p)
{
	// The sun behind a wall with one gap beside it: light runs out from the gap away from the sun, and falls off with the way
	const Source s = Choose(ClearSky(18), { 1, 0 });
	const Camera c = Eye(Yaw(s.to), Pitch(s.to), kW, kH);
	const float yaw = Yaw(s.to), pitch = Pitch(s.to);
	World w;
	w.range = [&](const Rgb& r) {
		const float x = Yaw(r) - yaw, y = Pitch(r) - pitch, turn = std::atan2(y, x) / kDegree, away = std::hypot(x, y);
		return away < 4 && std::abs(turn - 45) < 14 ? 0.0f : 30000.0f;  // up and to the right
	};
	const Drawn d = p.Draw(w, c, kW, kH, s);
	if (const auto wrong = FiniteWrong(d); !wrong.empty())
		return wrong;
	const auto at = [&](float turn, float away) {
		const float x = std::tan(away * kDegree) * std::cos(turn * kDegree), y = std::tan(away * kDegree) * std::sin(turn * kDegree);
		return d.Lum(static_cast<int>((0.5f + 0.5f * x / d.g.view[0]) * d.width), static_cast<int>((0.5f - 0.5f * y / d.g.view[1]) * d.height));
	};
	const float in6 = at(45, 6), in12 = at(45, 12), across = at(225, 6), beside = at(110, 6);
	std::printf("     a gap beside a hidden sun: %.3f of light 6 degrees out, %.3f 12 degrees out, %.4f across from it, %.4f beside it\n", in6, in12, across, beside);
	if (!(in6 > 0.02f))
		return "no beam behind the gap";
	if (!(in12 < in6 && in12 > 0.05f * in6))
		return "the beam does not fall off softly";
	return across > 0.1f * in6 || beside > 0.1f * in6 ? "light where no gap is" : "";
}

static std::string SmoothWrong(Passes& p)
{
	// Past many small gaps, along the way away from the sun: no steps, no gap to be seen twice
	const Source s = Choose(ClearSky(18), { 1, 0 });
	const Camera c = Eye(Yaw(s.to) + 8, 6, kW, kH);
	World w;
	w.range = [](const Rgb& r) {
		const float x = Yaw(r), y = Pitch(r);
		return y < 4 + 9 * std::abs(std::sin(x * 0.9f)) + 3 * std::sin(x * 5.3f) ? 5000.0f : 0.0f;  // spruces along a hill
	};
	const Drawn d = p.Draw(w, c, kW, kH, s);
	double worst = 0, most = 0;
	for (int y = 1; y + 1 < int(d.height); ++y)
		for (int x = 1; x + 1 < int(d.width); ++x) {
			most = std::max<double>(most, d.Lum(x, y));
			const float fx = x + 0.5f - d.g.at[0] * d.width, fy = y + 0.5f - d.g.at[1] * d.height, far_ = std::hypot(fx, fy);
			// not at the edge of the land itself, where a beam before a far thing and one before a near thing differ, nor right at the sun
			bool one = Apart(d.Ray(x, y), s.to) > 5;
			for (int i = -4; i <= 4 && one; ++i)
				for (int j = -4; j <= 4 && one; ++j)
					one = (w.range(d.Ray(x + i, y + j)) > 0) == (w.range(d.Ray(x, y)) > 0);
			if (!one)
				continue;
			const auto along = [&](float by) {  // the light two dots on along the beam
				const float px = x + fx / far_ * by, py = y + fy / far_ * by, u = px - std::floor(px), v = py - std::floor(py);
				const int ix = int(std::floor(px)), iy = int(std::floor(py));
				return (d.Lum(ix, iy) * (1 - u) + d.Lum(ix + 1, iy) * u) * (1 - v) + (d.Lum(ix, iy + 1) * (1 - u) + d.Lum(ix + 1, iy + 1) * u) * v;
			};
			worst = std::max<double>(worst, std::abs(along(0) - 0.5 * (along(-2) + along(2))));
		}
	std::printf("     spruces before the evening sun: beams up to %.3f, the roughest dot %.4f beside the mean of those before and after it\n", most, worst);
	return most < 0.03 ? "hardly any beams" : worst > 0.012 ? Text("a step of %.3f", worst) : "";
}

static std::string RimWrong(Passes& p)
{
	// Along the picture's edge and in its corners it knows nothing of what lies beyond: no line, no bright patch there
	const Source s = Choose(ClearSky(8), { 1, 0 });
	World w;
	w.range = [](const Rgb& r) { return Pitch(r) < 3 + 4 * std::sin(Yaw(r) * 0.11f) ? 90000.0f : 0.0f; };
	w.clouds = [&](const Rgb& r) { return Pitch(r) > Pitch(s.to) + 2 + 2 * std::sin(Yaw(r) * 0.4f) ? 1.0f : 0.0f; };
	double worst = 0;
	int wx = 0, wy = 0;
	for (const float turn : { 0.0f, 13.0f, -22.0f }) {
		const Drawn d = p.Draw(w, Eye(Yaw(s.to) + turn, 8, kW, kH), kW, kH, s);
		const auto step = [&](int x, int y, int tx, int ty) {
			const double by = std::abs(double(d.Lum(x, y)) - d.Lum(x + tx, y + ty));
			if (by > worst && (w.range(d.Ray(x, y)) > 0) == (w.range(d.Ray(x + tx, y + ty)) > 0) && Apart(d.Ray(x, y), s.to) > 20)
				worst = by, wx = x, wy = y;
		};
		for (int k = 1; k < 12; ++k) {
			for (int y = 0; y < int(d.height); ++y)
				step(k, y, -1, 0), step(d.width - 1 - k, y, 1, 0);
			for (int x = 0; x < int(d.width); ++x)
				step(x, d.height - 1 - k, 0, 1);
		}
	}
	std::printf("     along the picture's edges: the greatest step from dot to dot %.4f (at %d %d)\n", worst, wx, wy);
	return worst > 0.007 ? Text("a step of %.3f at the picture's edge", worst) : "";
}

static std::string ScreenWrong(Passes& p)
{
	// The same place seen on a 21:9 and a 16:9 screen, and on a bigger one: the same light at the same place in the world
	const Source s = Choose(ClearSky(18), { 1, 1 });
	World w = Land(9);
	const float yaw = Yaw(s.to) + 9;
	const Drawn wide = p.Draw(w, Eye(yaw, 6, 1720, 720), 1720, 720, s), narrow = p.Draw(w, Eye(yaw, 6, 1280, 720), 1280, 720, s), big = p.Draw(w, Eye(yaw, 6, 2560, 1440), 2560, 1440, s);
	double worst = 0, much = 0;
	for (int y = 4; y < int(narrow.height) - 4; y += 3)
		for (int x = 4; x < int(narrow.width) - 4; x += 3) {
			const float a = narrow.Lum(x, y), b = wide.Lum(x + (int(wide.width) - int(narrow.width)) / 2, y), c = 0.25f * (big.Lum(x * 2, y * 2) + big.Lum(x * 2 + 1, y * 2) + big.Lum(x * 2, y * 2 + 1) + big.Lum(x * 2 + 1, y * 2 + 1));
			if (Apart(narrow.Ray(x, y), s.to) < 2)
				continue;
			worst = std::max<double>(worst, std::max(std::abs(a - b), std::abs(a - c)) - 0.06 * a);
			much = std::max<double>(much, a);
		}
	std::printf("     16:9, 21:9 and twice as fine: at most %.4f of light apart beyond 6 parts in 100, where there is up to %.3f\n", worst, much);
	return worst > 0.01 ? Text("%.3f apart", worst) : "";
}

static std::string FollowWrong(Passes& p)
{
	// A mountain goes before the sun: the glare dies within some tenths of a second, not from one frame to the next
	const Source s = Choose(ClearSky(18), { 1, 1 });
	const Camera c = Eye(Yaw(s.to), 6, kW, kH);
	p.Draw({}, c, kW, kH, s, 0);
	const float one = p.Draw(Land(60), c, kW, kH, s, 1 / 60.0f).eye[0];
	float later = one;
	for (int i = 0; i < 30; ++i)
		later = p.Draw(Land(60), c, kW, kH, s, 1 / 60.0f).eye[0];
	return !(one > 0.7f && one < 0.95f) ? Text("after one frame %.2f of it is left", one) : later > 0.02f ? Text("after half a second %.2f of it is left", later) : "";
}

static std::string PeopleWrong(Passes& p)
{
	// Fair for all: somebody 4,000 units off between the eye and a hidden sun's beams stands out about as before
	const Source s = Choose(ClearSky(18), { 1, 1 });
	const Camera c = Eye(Yaw(s.to) + 20, 2, kW, kH);
	const Drawn d = p.Draw(Land(12), c, kW, kH, s);
	double most = 0;
	for (UINT y = 0; y < d.height; ++y)
		for (UINT x = 0; x < d.width; ++x)
			if (Pitch(d.Ray(x, y)) < 0)
				most = std::max<double>(most, std::max(d.Lum(x, y), d.At(x, y)[3]));
	std::printf("     the land below the horizon under a sun behind a mountain: at most %.3f of light or shade\n", most);
	return most > 0.06 ? Text("%.3f over the land", most) : "";
}

// ---- the last pass ----

struct Tone
{
	ComPtr<ID3D11PixelShader> with, without;
	explicit Tone(const Fault& fault = {}) :
		with(Pixel("ISHDR.hlsl", { { "BLEND", nullptr }, { "LOOK", nullptr }, { "SUNLIGHT", nullptr } }, fault)), without(Pixel("ISHDR.hlsl", { { "BLEND", nullptr }, { "LOOK", nullptr } })) {}

	std::vector<float> Run(bool ours, const Texture& scene, const Texture* small)
	{
		float tone[23][4]{}, shared[64][4]{}, frame[45][4]{};
		tone[2][1] = 1, tone[3][0] = 0.8f, tone[3][2] = 1, tone[3][3] = 1.5f;
		shared[kBufferDim][0] = static_cast<float>(scene.width), shared[kBufferDim][1] = static_cast<float>(scene.height), shared[kBufferDim][2] = 1.0f / scene.width, shared[kBufferDim][3] = 1.0f / scene.height;
		frame[42][0] = 1;
		for (int i = 0; i < 4; ++i)
			frame[43][i] = frame[44][i] = 1;
		const DovakarnLook::GpuLook look = DovakarnLook::Fill({}, {});
		const auto b2 = Constants(tone, sizeof(tone)), b5 = Constants(shared, sizeof(shared)), b6 = Constants(frame, 1024 > sizeof(frame) ? sizeof(frame) : 1024), b12 = Constants(frame, sizeof(frame)), b13 = Constants(&look, sizeof(look));
		const Texture black = Flat(0), white = Flat(1, 1, 1, 1);
		std::map<UINT, const Texture*> pictures{ { 0, &black }, { 1, &scene }, { 2, &white } };
		if (small)
			pictures[101] = small;
		return ReadBack(DrawTone(ours ? with.Get() : without.Get(), scene.width, scene.height, pictures, { { 2, b2.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, 12));
	}
};

static std::string OffWrong(Tone tone)
{
	// No picture bound (both switches off, indoors, rain): the very same bits
	constexpr UINT w = 128;
	std::vector<float> light;
	for (UINT i = 0; i < w * w; ++i) {
		const float v = std::pow(float(i) / (w * w), 2.0f) * 3;
		light.insert(light.end(), { v, v * (i % 7) / 6.0f, v * (i % 5) / 4.0f, 1 });
	}
	const Texture scene = MakeTexture(w, w, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), 16);
	const auto a = tone.Run(false, scene, nullptr), b = tone.Run(true, scene, nullptr);
	for (std::size_t i = 0; i < a.size(); ++i)
		if (std::memcmp(&a[i], &b[i], 4))
			return Text("%.7f became %.7f", a[i], b[i]);
	return "";
}

static std::string OnWrong(Tone tone)
{
	// The small picture lies exactly over the whole one, also where the size is no multiple of four; a faint wide slope shows no steps
	constexpr UINT w = 249, h = 129;
	const UINT sw = Small(w), sh = Small(h);
	std::vector<float> small, light(std::size_t(w) * h * 4, 0.2f);
	for (UINT y = 0; y < sh; ++y)
		for (UINT x = 0; x < sw; ++x)
			small.insert(small.end(), { 0.0006f * (x * 4 + 2), 0.0006f * (x * 4 + 2), 0.0006f * (y * 4 + 2), 0 });
	const Texture scene = MakeTexture(w, h, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), 16), picture = MakeTexture(sw, sh, DXGI_FORMAT_R32G32B32A32_FLOAT, small.data(), 16);
	std::vector<float> direct = light;
	for (UINT y = 0; y < h; ++y)
		for (UINT x = 0; x < w; ++x)
			for (int i = 0; i < 3; ++i)
				direct[(std::size_t(y) * w + x) * 4 + i] = 0.2f + 0.0006f * ((i < 2 ? x : y) + 0.5f);
	const Texture wanted = MakeTexture(w, h, DXGI_FORMAT_R32G32B32A32_FLOAT, direct.data(), 16);
	const auto got = tone.Run(true, scene, &picture), want = tone.Run(false, wanted, nullptr);
	double worst = 0, spread = 0;
	for (UINT y = 8; y + 8 < h; y += 8)
		for (UINT x = 8; x + 8 < w; x += 8)
			for (int i = 0; i < 3; ++i) {
				double a = 0, b = 0;
				for (int k = 0; k < 64; ++k) {
					const std::size_t at = (std::size_t(y + k / 8) * w + x + k % 8) * 4 + i;
					a += got[at], b += want[at];
					spread = std::max(spread, std::abs(double(got[at]) - want[at]));
				}
				worst = std::max(worst, std::abs(a - b) / 64);
			}
	std::printf("     a faint slope put on: the mean of 8 x 8 dots %.2f of a step of the screen off, the pattern %.2f high\n", worst * 255, spread * 255);
	return worst * 255 > 0.15 ? Text("%.2f steps beside its place", worst * 255) : spread * 255 < 0.3 ? "nothing hides the steps" : spread * 255 > 1.2 ? "the pattern is to be seen" : "";
}

// ---- the layouts ----

static std::string LayoutWrong(int wantedRow)
{
	const auto place = [](ID3DBlob* code, const char* buffer, const char* name) -> int {
		ComPtr<ID3D11ShaderReflection> look;
		Must(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&look)), "reflection");
		D3D11_SHADER_VARIABLE_DESC desc{};
		auto* variable = buffer ? look->GetConstantBufferByName(buffer)->GetVariableByName(name) : look->GetVariableByName(name);
		if (SUCCEEDED(variable->GetDesc(&desc)))
			return int(desc.StartOffset);
		return -1;
	};
	const auto tone = CompileFile("ISHDR.hlsl", { { "PSHADER", nullptr }, { "BLEND", nullptr }, { "LOOK", nullptr }, { "SUNLIGHT", nullptr } }, "ps_5_0");
	if (const int at = place(tone.Get(), "SharedData::SharedData", "SharedData::BufferDim"); at != wantedRow * 16)
		return Text("the picture's size is at %d, the test takes it at %d", at, wantedRow * 16);
	const auto light = CompileFile("Sunlight/SunLightCS.hlsl", {}, "cs_5_0"), blur = CompileFile("Sunlight/SunBlurCS.hlsl", {}, "cs_5_0"), mask = CompileFile("Sunlight/SunMaskCS.hlsl", {}, "cs_5_0");
	const std::pair<const char*, std::size_t> all[]{ { "SunAt", offsetof(GpuSun, at) }, { "SunView", offsetof(GpuSun, view) }, { "SunTo", offsetof(GpuSun, to) }, { "SunSize", offsetof(GpuSun, size) }, { "SunFull", offsetof(GpuSun, full) },
		{ "SunRays", offsetof(GpuSun, rays) }, { "SunGlow", offsetof(GpuSun, glow) }, { "SunRight", offsetof(GpuSun, right) }, { "SunUp", offsetof(GpuSun, up) }, { "SunAhead", offsetof(GpuSun, ahead) }, { "SunSteps", offsetof(GpuSun, steps) } };
	for (ID3DBlob* code : { light.Get(), blur.Get(), mask.Get() })
		for (const auto& [name, at] : all)
			if (place(code, "SunNumbers", name) != int(at))
				return Text("%s is at %d in the shader and at %d in the plugin", name, place(code, "SunNumbers", name), int(at));
	return "";
}

// ---- what it costs ----

static void Costs()
{
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	Must(device.As(&dxgi), "dxgi");
	Must(dxgi->GetAdapter(&adapter), "adapter");
	DXGI_ADAPTER_DESC desc;
	adapter->GetDesc(&desc);
	std::printf("%ls\n", desc.Description);

	const auto query = [](D3D11_QUERY kind) {
		ComPtr<ID3D11Query> q;
		const D3D11_QUERY_DESC of{ kind, 0 };
		Must(device->CreateQuery(&of, &q), "query");
		return q;
	};
	const Source both = Choose(ClearSky(18), { 1, 1 }), flare = Choose(ClearSky(18), { 0, 1 });
	World w;
	w.range = [](const Rgb& r) {
		const float x = Yaw(r), y = Pitch(r);
		return y < 4 + 9 * std::abs(std::sin(x * 0.9f)) + 3 * std::sin(x * 5.3f) ? 5000.0f : 0.0f;
	};
	const auto clouds = CloudsOf(w);
	Tone tone;
	for (const auto& [width, height] : { std::pair<UINT, UINT>{ 3440, 1440 }, { 2560, 1440 }, { 1920, 1080 } }) {
		const Camera c = Eye(Yaw(both.to) + 8, 6, width, height);
		const Texture depth = DepthOf(w, c, width, height);
		std::vector<float> light(std::size_t(width) * height * 4, 0.4f);
		const Texture scene = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, light.data(), 16);
		const Texture into = MakeTexture(width, height, DXGI_FORMAT_R10G10B10A2_UNORM, nullptr, 0), black = Flat(0), white = Flat(1, 1, 1, 1);
		float toneNumbers[23][4]{}, shared[64][4]{}, frame[45][4]{};
		toneNumbers[2][1] = 1, toneNumbers[3][0] = 0.8f, toneNumbers[3][2] = 1, toneNumbers[3][3] = 1.5f;
		shared[kBufferDim][0] = static_cast<float>(width), shared[kBufferDim][1] = static_cast<float>(height);
		const DovakarnLook::GpuLook look = DovakarnLook::Fill({}, {});
		const auto b2 = Constants(toneNumbers, sizeof(toneNumbers)), b5 = Constants(shared, sizeof(shared)), b12 = Constants(frame, sizeof(frame)), b13 = Constants(&look, sizeof(look));
		for (const Source* s : { &both, &flare }) {
			SunPasses p;
			const GpuSun g = DovakarnSunlight::Fill(*s, Looking(c, width, height), true, 0.016f);
			std::map<std::string, std::vector<double>> times;
			std::vector<std::string> order;
			for (int round = 0; round < 260; ++round) {
				const auto apart = query(D3D11_QUERY_TIMESTAMP_DISJOINT);
				std::vector<std::pair<std::string, ComPtr<ID3D11Query>>> marks;
				const auto mark = [&](const char* name) { marks.emplace_back(name, query(D3D11_QUERY_TIMESTAMP)); context->End(marks.back().second.Get()); };
				context->Begin(apart.Get());
				// the tone first, so that the card is awake and at work when the passes come
				DrawTone(tone.with.Get(), width, height, { { 0, &black }, { 1, &scene }, { 2, &white } }, { { 2, b2.Get() }, { 5, b5.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, 12, DXGI_FORMAT_UNKNOWN, &into);
				mark("");
				DrawTone(tone.without.Get(), width, height, { { 0, &black }, { 1, &scene }, { 2, &white } }, { { 2, b2.Get() }, { 5, b5.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, 12, DXGI_FORMAT_UNKNOWN, &into);
				mark("tone without");
				p.after = mark;
				const Texture* small = p.Run(depth.view.Get(), clouds.Get(), g);
				p.after = nullptr;
				DrawTone(tone.with.Get(), width, height, { { 0, &black }, { 1, &scene }, { 2, &white }, { 101, small } }, { { 2, b2.Get() }, { 5, b5.Get() }, { 12, b12.Get() }, { 13, b13.Get() } }, 12, DXGI_FORMAT_UNKNOWN, &into);
				mark("tone with");
				context->End(apart.Get());
				context->Flush();
				D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
				while (context->GetData(apart.Get(), &clock, sizeof(clock), 0) == S_FALSE)
					;
				if (clock.Disjoint || round < 60)
					continue;
				std::map<std::string, double> now;
				UINT64 before = 0;
				for (auto& [name, q] : marks) {
					UINT64 at = 0;
					while (context->GetData(q.Get(), &at, sizeof(at), 0) == S_FALSE)
						;
					if (before)
						now[name] += double(at - before) / clock.Frequency * 1000;
					if (std::find(order.begin(), order.end(), name) == order.end() && before)
						order.push_back(name);
					before = at;
				}
				double sum = 0;
				for (const auto& [name, ms] : now) {
					times[name].push_back(ms);
					sum += name == "tone without" ? -ms : ms;
				}
				times["ALL"].push_back(sum);
			}
			const auto middle = [&](const std::string& name) { auto& t = times[name]; std::sort(t.begin(), t.end()); return t.empty() ? 0.0 : t[t.size() / 2]; };
			std::printf("%u x %u, %s:", width, height, s == &both ? "beams and glare" : "glare alone");
			for (const auto& name : order)
				std::printf(" %s %.4f", name.c_str(), middle(name));
			std::printf("; ALL that is ours %.4f ms (the passes and what the tone takes more)\n", middle("ALL"));
		}
	}
}

int main(int count, char** words)
{
	shaders = words[1];
	const bool cost = count > 2 && std::string_view(words[2]) == "cost";
	if (cost && count > 3) {  // another card of this PC, by a part of its name
		ComPtr<IDXGIFactory1> factory;
		ComPtr<IDXGIAdapter1> card;
		Must(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "cards");
		const std::string wanted = words[3];
		for (UINT i = 0; !device && factory->EnumAdapters1(i, &card) == S_OK; ++i) {
			DXGI_ADAPTER_DESC1 desc;
			card->GetDesc1(&desc);
			if (std::wstring(desc.Description).find(std::wstring(wanted.begin(), wanted.end())) != std::wstring::npos)
				Must(D3D11CreateDevice(card.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "device");
		}
		if (!device)
			return std::printf("FAIL no such card\n"), 2;
	} else if (!StartGpu(!cost))
		return std::printf("FAIL no renderer\n"), 2;
	if (cost)
		return Costs(), 0;

	Good("the source: both switches apart, strongest with the sun low, gentle at noon, warm in the evening, faint and cool from the moon, none in rain, snow, fog, indoors; never a jump", SourceWrong(Choose));
	Caught("beams in the rain", SourceWrong([](Sky s, const Tuning& t) { s.kind = {}; return Choose(s, t); }));
	Caught("noon like the morning", SourceWrong([](const Sky& s, const Tuning& t) { Source out = Choose(s, t); if (!out.moon && out.rays > 0) out.rays = t.rays; return out; }));
	Caught("a moon like a sun", SourceWrong([](const Sky& s, const Tuning& t) { Source out = Choose(s, t); if (out.moon) out.rays *= 4; return out; }));
	Caught("light under a closed sky", SourceWrong([](Sky s, const Tuning& t) { s.disc = { 1, 1, 1 }; return Choose(s, t); }));
	Good("past the picture's edge it goes out softly within some 9 degrees", EdgeWrong(DovakarnSunlight::Fill));
	Caught("a hard end at the edge", EdgeWrong([](const Source& s, const View& v, bool b, float t) { GpuSun g = Fill(s, v, b, t); if (g.at[2] < 1) g.at[2] = 0; return g; }));
	Caught("no end at the edge", EdgeWrong([](const Source& s, View v, bool b, float t) { v.wide *= 1.5f; return Fill(s, v, b, t); }));
	Good("depth reads back as distance", DepthWrong(DovakarnSunlight::Fill));
	Caught("the wrong end of the picture for the farthest", DepthWrong([](const Source& s, View v, bool b, float t) { std::swap(v.nearest, v.farthest); return Fill(s, v, b, t); }));
	Good("the shaders' numbers lie where the plugin puts them", LayoutWrong(kBufferDim));
	Caught("the picture's size a row lower", LayoutWrong(kBufferDim + 1));

	Passes p;
	const char *mask = "SunMaskCS.hlsl", *seen = "SunSeenCS.hlsl", *blur = "SunBlurCS.hlsl", *light = "SunLightCS.hlsl";
	const auto spoilt = [](const char* file, const Fault& fault, std::string (*check)(Passes&)) { Passes q(file, fault); return check(q); };
	Good("a sky with nothing in it: no beams at all, no veil over the picture", OpenSkyWrong(p));
	Caught("beams that do not go by what is round them", spoilt(light, { " - round_.x / max(round_.y, 1e-6)", "" }, OpenSkyWrong));
	Caught("a wide glare", spoilt(light, { "veil = away / 0.22", "veil = away / 1.2" }, OpenSkyWrong));
	Good("hidden it gives no light, half hidden half of it, behind twigs something between", HiddenWrong(p));
	Caught("a sun that shines through mountains", spoilt(seen, { "Depth.Load(int3(uv * SunFull.xy, 0)) >= Sun::kSky", "1" }, HiddenWrong));
	Good("the clouds' cube hides it, and only there where the cloud stands", CloudWrong(p));
	Caught("clouds left out", spoilt(seen, { "clear *= 1 - Clouds", "clear *= 1 - 0 * Clouds" }, CloudWrong));
	Caught("the cube turned", spoilt(seen, { "Sun::InWorld(ray)", "Sun::InWorld(ray).yxz" }, CloudWrong));
	Good("the glare stands on the sun, wherever the camera looks", PlaceWrong(p));
	Caught("a picture upside down", spoilt(light, { "Sun::Ray(uv)", "Sun::Ray(float2(uv.x, 1 - uv.y))" }, PlaceWrong));
	Good("beams run from a gap away from the sun, and nowhere else", BeamWrong(p));
	Caught("beams that go through mountains", spoilt(mask, { "four >= Sun::kSky", "four >= 0" }, BeamWrong));
	Caught("beams towards the sun", spoilt(blur, { "away *= SunSteps[Which].x;", "away /= SunSteps[Which].x;" }, BeamWrong));
	Good("beams without steps", SmoothWrong(p));
	Caught("the finest looks left out", spoilt(blur, { "SunSteps[Which].x", "pow(SunSteps[Which].x, Which < 2 ? 0 : 1)" }, SmoothWrong));
	Good("no line and no patch along the picture's edges", RimWrong(p));
	Caught("looks round the sun that end at the edge", spoilt("SunTurnCS.hlsl", { "SamplerState Smooth : register(s0)", "SamplerState Smooth : register(s1)" }, RimWrong));
	Good("the same light on every screen", ScreenWrong(p));
	Caught("light by the picture's width", spoilt(light, { "away = Sun::Away(ray)", "away = length(uv - SunAt.xy)" }, ScreenWrong));
	Good("it dies softly when something goes before it", FollowWrong(p));
	Caught("from one frame to the next", spoilt(seen, { "SunAt.w", "1" }, FollowWrong));
	Good("the land where people are stays as it was", PeopleWrong(p));
	Caught("beams over everything", spoilt(light, { "max(0, more)", "1" }, PeopleWrong));

	Good("no picture bound: the game's last pass gives the very same bits", OffWrong(Tone{}));
	Caught("a last pass that changes something all the same", OffWrong(Tone({ "[branch] if (size.x > 0)", "light *= 1.0001;\n[branch] if (size.x > 0)" })));
	Good("the small picture lies exactly over the whole one, a faint slope shows no steps", OnWrong(Tone{}));
	Caught("a picture stretched to the edge", OnWrong(Tone({ "uv * SharedData::BufferDim.xy / (size * 4)", "uv" })));
	Caught("no pattern", OnWrong(Tone({ " + even * saturate(dot(sun.rgb, 200)) * 0.0026", "" })));
	std::printf("%d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
