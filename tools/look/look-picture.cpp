// Dovakarn: puts a scene through the game's own last passes on this PC, today's and ours: the haze (ISSAOComposite.hlsl) and the
// tone (ISHDR.hlsl), compiled as the game compiles them, with the numbers src/Dovakarn/LookAir.h hands them. look-picture.py makes
// the scene out of a screenshot and turns what comes out into pictures.
//   look-picture.exe <Shaders folder> <scene.raw> <depth.raw> <settings.txt> <today.raw> <ours.raw>
// scene.raw: width x height x 4 floats, light before the haze; w 1 where it is sky. depth.raw: width x height floats, view depth.
#include "../../src/Dovakarn/LookAir.h"

#include "gpu.h"

#include <sstream>

using namespace DovakarnLook;

int main(int argc, char** argv)
{
	if (argc < 7)
		return 2;
	shaders = argv[1];
	std::map<std::string, std::vector<float>> set;
	{
		std::ifstream in(argv[4]);
		for (std::string line; std::getline(in, line);) {
			std::istringstream words(line);
			std::string key;
			words >> key;
			for (float v; words >> v;)
				set[key].push_back(v);
		}
	}
	const auto one = [&](const char* key, float otherwise = 0) { return set[key].empty() ? otherwise : set[key][0]; };
	const auto rgb = [&](const char* key) { const auto& v = set[key]; return v.size() < 3 ? Rgb{} : Rgb{ v[0], v[1], v[2] }; };
	const UINT width = static_cast<UINT>(one("width")), height = static_cast<UINT>(one("height"));

	const std::string scene = ReadText(argv[2]), depthText = ReadText(argv[3]);
	if (scene.size() != std::size_t(width) * height * 16 || depthText.size() != std::size_t(width) * height * 4)
		return std::printf("FAIL the pictures are not %u x %u\n", width, height), 2;
	if (one("Software") > 0 ? !StartGpu(true) : !StartGpu(false) && !StartGpu(true))  // Software: not on the graphics card, a game is running
		return std::printf("FAIL no renderer\n"), 2;

	Moment m;
	m.grade = m.air = true;
	m.fog = { one("fogNear"), one("fogFar"), one("fogPower", 1), one("fogMost", 1), rgb("fogNearColour"), rgb("fogFarColour") };
	m.horizon = rgb("horizon"), m.skyLower = rgb("skyLower"), m.sunlight = rgb("sunlight"), m.sun = rgb("sun");
	m.kind = { one("cloudy"), one("rain"), one("snow") };
	m.hour = HourOf(one("hour", 12), 5, 9, 17, 21);
	m.cameraHeight = one("cameraHeight");
	m.flames = true, m.sunUp = m.hour.day;
	Tuning t;
	t.curve = one("Curve", 1), t.night = one("Night", 1), t.land = one("Land", 1), t.air = one("Air", 1), t.airThick = one("AirThick", 1), t.airHeight = one("AirHeight", 1);
	t.sunGlow = one("SunGlow", 1), t.mist = one("Mist", 1), t.grade = one("Grade", 0), t.flame = one("Flame", 1);
	const GpuLook look = Fill(m, t), none;
	const auto left = Land(m, t);
	std::printf("the light on the land: %.3f of the sun's, %.3f of the sky's\n", left.sun, left.sky);
	for (const float d : { 12000.0f, 25000.0f, 46000.0f, 64000.0f, 100000.0f, 200000.0f }) {
		const float start = m.fog.Hidden(kStart);
		const Rgb through = Through(look, d);
		std::printf("hidden at %6.0f: today %.3f, ours %.3f %.3f %.3f\n", d, m.fog.Hidden(d), 1 - (1 - start) * through[0], 1 - (1 - start) * through[1], 1 - (1 - start) * through[2]);
	}

	const Camera camera({ 0, 0, m.cameraHeight }, one("yaw") * 3.14159265f / 180, one("pitch") * 3.14159265f / 180, one("tanX", 1), one("tanY", 1), m.cameraNear, m.cameraFar, one("gamma", 1));
	const auto* depths = reinterpret_cast<const float*>(depthText.data());
	const auto* lights = reinterpret_cast<const float*>(scene.data());
	std::vector<float> device_(std::size_t(width) * height);
	for (std::size_t i = 0; i < device_.size(); ++i)
		device_[i] = lights[i * 4 + 3] > 0.5f ? 1.0f : camera.Depth(depths[i]);
	const Texture light = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), 16), depth = MakeTexture(width, height, DXGI_FORMAT_R32_FLOAT, device_.data(), 4);
	const Texture white = Flat(1, 1, 1, 1), black = Flat(0);

	float composite[11][4]{}, tone[23][4]{}, shared[64][4]{}, features[64][4]{};
	const float over = 1.0f / (m.fog.to - m.fog.from);
	const float fog[4]{ over * m.fog.from, over, m.fog.power, m.fog.most };
	std::memcpy(composite[0], fog, 16);
	std::memcpy(composite[1], m.fog.nearColour.data(), 12);
	std::memcpy(composite[2], m.fog.farColour.data(), 12);
	composite[1][3] = one("skyScale", 1 / 1.2f);
	composite[3][0] = m.cameraNear, composite[3][1] = m.cameraFar;
	// The players' game: Azurite Weathers III.ini turns the filmic curve on (bUseFilmicCurve=1, fFilmicWhiteScale=10, so 1.04 for its white) and takes
	// 0.1 off every brightness: 1.5 in the weathers' image spaces by day and dusk, 1.1 by night
	tone[2][0] = one("bloom"), tone[2][1] = one("white", 1.04f), tone[2][2] = one("filmic", 1);
	tone[3][0] = one("saturation", 0.8f), tone[3][2] = one("contrast", 1), tone[3][3] = one("brightness", m.hour.night > 0.5f ? 1.0f : 1.4f);

	const auto perFrame = Constants(camera.frame, sizeof(camera.frame)), forComposite = Constants(composite, sizeof(composite)), forTone = Constants(tone, sizeof(tone));
	const auto b5 = Constants(shared, sizeof(shared)), b6 = Constants(features, sizeof(features)), b13 = Constants(&look, sizeof(look));
	for (const bool ours : { false, true }) {
		std::vector<D3D_SHADER_MACRO> haze{ { "APPLY_FOG", nullptr } }, last{ { "BLEND", nullptr } };
		if (ours)
			haze.push_back({ "LOOK", nullptr }), last.push_back({ "LOOK", nullptr });
		const auto a = Pixel("ISSAOComposite.hlsl", haze), b = Pixel("ISHDR.hlsl", last);
		const Texture hazed = Draw(a.Get(), width, height, { { 0, &light }, { 1, &white }, { 2, &depth }, { 3, &black }, { 4, &black }, { 5, &white }, { 6, &black } },
			{ { 2, forComposite.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 12, perFrame.Get() }, { 13, b13.Get() } });
		const Texture done = Draw(b.Get(), width, height, { { 0, &black }, { 1, &hazed }, { 2, &white }, { 17, &depth } }, { { 2, forTone.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 12, perFrame.Get() }, { 13, b13.Get() } });
		const auto pixels = ReadBack(done);
		std::ofstream(argv[ours ? 6 : 5], std::ios::binary).write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size() * 4));
	}
	return 0;
}
