// Dovakarn: pictures of the ground with and without its relief, from a player's eye, with the real shader. ground-picture.py builds and runs it.
//   ground-picture <shaders> <out.bin> <width> <height> <frames> <colour0> <normal0> <height0> <colour1> <normal1> <height1> key=value...
#include "scene.h"

int main(int argc, char** argv)
{
	if (argc < 12)
		return 2;
	shaders = argv[1];
	if (!StartGpu(false))
		return 2;
	const UINT width = std::atoi(argv[3]), height = std::atoi(argv[4]);
	std::map<std::string, float> v;
	Look look;
	for (int i = 12; i < argc; ++i) {
		const std::string a = argv[i];
		const auto at = a.find('=');
		v[a.substr(0, at)] = static_cast<float>(std::atof(a.c_str() + at + 1));
	}
	const auto get = [&](const char* k, float d) { const auto f = v.find(k); return f == v.end() ? d : f->second; };
	look.yaw = get("yaw", 0), look.pitch = get("pitch", -14), look.wide = get("wide", 80), look.eye[0] = get("x", 0), look.eye[1] = get("y", 0), look.eye[2] = get("eye", 120);
	look.sunHeight = get("sunHeight", 55), look.sunSide = get("sunSide", 110), look.sun = get("sun", 1);
	look.shadows = get("shadows", 0) > 0, look.second = get("second", 0) > 0, look.out = int(get("out", 0)), look.still = get("still", 0) > 0;
	look.on.depth = int(get("depth", 100)), look.on.reach = int(get("far", float(look.on.reach))), look.on.steps = int(get("steps", float(look.on.steps)));
	const float lean = get("slope", 0) * std::numbers::pi_v<float> / 180;
	look.slope[1] = -std::sin(lean), look.slope[2] = std::cos(lean);
	std::vector<Texture> files;
	for (int i = 6; i < 12; ++i)
		files.push_back(std::string(argv[i]) == "-" ? Flat(0.5f, 0.5f, 1, 1) : LoadDds(argv[i]));
	look.layers = uint32_t(get("layers", float((std::string(argv[8]) == "-" ? 0 : 1) | (std::string(argv[11]) == "-" ? 0 : 2))));
	const Pictures pictures{ { &files[0], &files[3] }, { &files[1], &files[4] }, { &files[2], &files[5] } };
	const auto pixel = Pixel("scene.hlsl", {});
	const auto out = DrawGround(pixel.Get(), look, pictures, width, height, std::atoi(argv[5]));
	std::ofstream(argv[2], std::ios::binary).write(reinterpret_cast<const char*>(out.data()), out.size() * 4);
	return 0;
}
