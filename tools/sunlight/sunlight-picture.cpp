// Dovakarn: puts a scene through the game's own last passes on this PC, with and without the light round the sun: the haze
// (ISSAOComposite.hlsl), our passes (features/Look/Shaders/Sunlight) and the tone (ISHDR.hlsl), with the numbers of LookAir.h and
// SunlightMath.h. sunlight-picture.py makes the scenes and turns what comes out into pictures.
//   sunlight-picture.exe <Shaders folder> <settings.txt> <folder with the scene> [cost]
// The folder: before.raw and after.raw (width x height x 4 floats, light before the haze, with the sky as the game draws it today and as it
// draws it with less of its own glare; w 1 where it is sky), depth.raw (floats, view depth), clouds.raw (6 x side x side floats: how much the
// clouds hide). Out: off.raw, on.raw (what the screen shows), part.raw (only what is added), and what every pass costs.
#include "sun-gpu.h"

#include <sstream>

using namespace DovakarnLook;

int main(int argc, char** argv)
{
	if (argc < 4)
		return 2;
	shaders = argv[1];
	const std::filesystem::path folder = argv[3];
	std::map<std::string, std::vector<float>> set;
	{
		std::ifstream in(argv[2]);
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
	const UINT width = static_cast<UINT>(one("width")), height = static_cast<UINT>(one("height")), side = static_cast<UINT>(one("side"));
	if (!StartGpu(one("Software") > 0))
		return std::printf("FAIL no renderer\n"), 2;

	Moment m;
	m.grade = m.air = true;
	m.fog = { one("fogNear"), one("fogFar"), one("fogPower", 1), one("fogMost", 1), rgb("fogNearColour"), rgb("fogFarColour") };
	m.horizon = rgb("horizon"), m.skyLower = rgb("skyLower"), m.sunlight = rgb("sunlight"), m.sun = rgb("sun");
	m.kind = { one("cloudy"), one("rain"), one("snow") };
	m.hour = HourOf(one("hour", 12), 5, 9, 17, 21);
	m.cameraHeight = one("cameraHeight");
	DovakarnLook::Tuning t;
	t.airThick = one("AirThick", 0.7f);
	const GpuLook look = DovakarnLook::Fill(m, t);

	const float yaw = one("yaw") * 3.14159265f / 180, pitch = one("pitch") * 3.14159265f / 180;
	const Camera camera({ 0, 0, m.cameraHeight }, yaw, pitch, one("tanX", 1), one("tanY", 1), m.cameraNear, m.cameraFar, one("gamma", 1));
	const std::string before = ReadText(folder / "before.raw"), after = ReadText(folder / "after.raw"), depthText = ReadText(folder / "depth.raw"), cloudText = ReadText(folder / "clouds.raw");
	if (before.size() != std::size_t(width) * height * 16 || depthText.size() != std::size_t(width) * height * 4 || cloudText.size() != std::size_t(side) * side * 24)
		return std::printf("FAIL the pictures are not %u x %u\n", width, height), 2;
	const auto* depths = reinterpret_cast<const float*>(depthText.data());
	const auto* lights = reinterpret_cast<const float*>(before.data());
	std::vector<float> device_(std::size_t(width) * height);
	for (std::size_t i = 0; i < device_.size(); ++i)
		device_[i] = lights[i * 4 + 3] > 0.5f ? 1.0f : camera.Depth(depths[i]);
	const Texture depth = MakeTexture(width, height, DXGI_FORMAT_R32_FLOAT, device_.data(), 4);
	const Texture white = Flat(1, 1, 1, 1), black = Flat(0);
	const auto clouds = Cube(reinterpret_cast<const float*>(cloudText.data()), side);

	Sky sky;
	sky.on = true;
	sky.kind = m.kind, sky.hour = m.hour, sky.sun = m.sun, sky.sunlight = m.sunlight, sky.disc = rgb("disc"), sky.stars = rgb("stars"), sky.moon = rgb("moon"), sky.moonlight = one("moonlight");
	const DovakarnSunlight::Tuning tuning{ one("SunRays", 1), one("SunFlare", 1) };
	const Source source = Choose(sky, tuning);
	View view;
	for (int i = 0; i < 3; ++i)
		view.right[i] = camera.right[i], view.up[i] = camera.up[i], view.ahead[i] = camera.ahead[i];
	view.wide = camera.tanX, view.high = camera.tanY, view.nearest = m.cameraNear, view.farthest = m.cameraFar, view.width = width, view.height = height;
	const GpuSun g = DovakarnSunlight::Fill(source, view, one("clouds", 1) > 0, 0);
	std::printf("the light: %s, beams %.2f, glare %.2f, at %.2f %.2f of the picture, %.2f of it left\n", source.moon ? "the moon" : "the sun", source.rays, source.glow, g.at[0], g.at[1], g.at[2]);

	float composite[11][4]{}, tone[23][4]{}, shared[64][4]{}, features[64][4]{};
	const float over = 1.0f / (m.fog.to - m.fog.from);
	const float fog[4]{ over * m.fog.from, over, m.fog.power, m.fog.most };
	std::memcpy(composite[0], fog, 16);
	std::memcpy(composite[1], m.fog.nearColour.data(), 12);
	std::memcpy(composite[2], m.fog.farColour.data(), 12);
	composite[1][3] = 1 / 1.2f;
	composite[3][0] = m.cameraNear, composite[3][1] = m.cameraFar;
	tone[2][1] = one("white", 1), tone[2][2] = one("filmic");
	tone[3][0] = one("saturation", 0.8f), tone[3][2] = one("contrast", 1), tone[3][3] = one("brightness", 1.5f);
	shared[kBufferDim][0] = static_cast<float>(width), shared[kBufferDim][1] = static_cast<float>(height), shared[kBufferDim][2] = 1.0f / width, shared[kBufferDim][3] = 1.0f / height;

	const auto perFrame = Constants(camera.frame, sizeof(camera.frame)), forComposite = Constants(composite, sizeof(composite)), forTone = Constants(tone, sizeof(tone));
	const auto b5 = Constants(shared, sizeof(shared)), b6 = Constants(features, sizeof(features)), b13 = Constants(&look, sizeof(look));
	const auto haze = Pixel("ISSAOComposite.hlsl", { { "APPLY_FOG", nullptr }, { "LOOK", nullptr } }), last = Pixel("ISHDR.hlsl", { { "BLEND", nullptr }, { "LOOK", nullptr }, { "SUNLIGHT", nullptr } });
	const auto write = [&](const char* name, const Texture& texture) {
		const auto pixels = ReadBack(texture);
		std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size() * 4));
	};
	const auto hazed = [&](const std::string& scene) {
		const Texture light = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, scene.data(), 16);
		return Draw(haze.Get(), width, height, { { 0, &light }, { 1, &white }, { 2, &depth }, { 3, &black }, { 4, &black }, { 5, &white }, { 6, &black } },
			{ { 2, forComposite.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 12, perFrame.Get() }, { 13, b13.Get() } });
	};
	const std::map<UINT, ID3D11Buffer*> buffers{ { 2, forTone.Get() }, { 5, b5.Get() }, { 6, b6.Get() }, { 12, perFrame.Get() }, { 13, b13.Get() } };

	SunPasses sun;
	const Texture* small = sun.Run(depth.view.Get(), clouds.Get(), g);
	const Texture was = hazed(before), is = hazed(after);
	write("off.raw", DrawTone(last.Get(), width, height, { { 0, &black }, { 1, &was }, { 2, &white } }, buffers, 12));
	write("on.raw", DrawTone(last.Get(), width, height, { { 0, &black }, { 1, &is }, { 2, &white }, { 101, small } }, buffers, 12));
	const Texture nothing = MakeTexture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, std::vector<float>(std::size_t(width) * height * 4).data(), 16);
	write("part.raw", DrawTone(last.Get(), width, height, { { 0, &black }, { 1, &nothing }, { 2, &white }, { 101, small } }, buffers, 12));
	const auto eye = sun.Eye();
	std::printf("seen of it %.2f\n", eye[0]);
	return 0;
}
