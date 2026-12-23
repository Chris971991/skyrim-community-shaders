// Dovakarn (GPL-3.0, 2026-12-23): tries src/Dovakarn/GroundDepthRules.h without the game: which height picture belongs to which picture, which
// stay flat, and what the shader is told. ground-depth.py builds and runs it, and then plants faults that it has to find. Exit code 0: all held.

#include "Dovakarn/GroundDepthRules.h"

#include <cstdio>

using namespace DovakarnGroundDepth;

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const std::string& a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what.c_str());
		}
	}
}

int main()
{
	const std::string dirt = "textures\\landscape\\dirt02_p.dds";
	for (const char* name : { "textures\\landscape\\dirt02.dds", "Data\\Textures\\Landscape\\Dirt02.dds", "data/textures/landscape/dirt02.dds", "landscape\\dirt02.DDS",
			 "C:\\Games\\Skyrim\\Data\\Textures\\Landscape\\dirt02.dds" })
		Check(HeightName(name) == dirt, std::string("the height picture of ") + name + " is " + HeightName(name));
	for (const char* name : { "", "\bERR", "textures\\landscape\\dirt02", "textures\\.dds", "a_render_target" })
		Check(HeightName(name).empty(), std::string("no height picture for ") + name);

	Check(!StaysFlat(dirt, ""), "with no list none stays flat");
	Check(StaysFlat(dirt, "dirt02"), "by its name");
	Check(StaysFlat(dirt, "grass, Landscape/Dirt02 ,stone"), "by the end of its path, whatever the case, the slash and the blanks");
	Check(!StaysFlat("textures\\landscape\\mydirt02_p.dds", "dirt02"), "not another one that ends the same");
	Check(!StaysFlat("textures\\landscape\\dirt02snow_p.dds", "dirt02"), "nor one that begins the same");
	Check(!StaysFlat(dirt, " , ,"), "blanks are no name");
	Check(StaysFlat("textures\\dlc02\\landscape\\volcanic_ash_01_p.dds", "fieldgrass02,dlc02\\landscape\\volcanic_ash_01"), "the last of the list");

	Switches on;
	const uint32_t bits = Pack(on, 0b100101);
	Check((bits & 0x3F) == 0b100101 && (bits & kAnyLayer), "which layers");
	Check((bits >> 16 & 255) == 80 && (bits >> 24 & 31) * 256 == 3072 && ((bits >> 29) + 1) * 4 == 8, "how deep, how far, how many steps");
	Check(!(bits & 0x1C0), "Extended Translucency's bits are not ours");
	Check(!(kMine & 0x1C0) && (kMine & bits) == bits, "and all of ours are cleared for the next piece of land");
	Check(Pack(on, 0) == 0, "no heights: nothing to walk through");
	Check(Pack(on, 0x40) == 0, "a seventh layer is none");
	on.depth = 0;
	Check(Pack(on, 0b1) == 0, "a depth of 0 is off");
	on.depth = 200, on.reach = 7936, on.steps = 32;
	const uint32_t most = Pack(on, 0b111111);
	Check((most >> 16 & 255) == 200 && (most >> 24 & 31) * 256 == 7936 && ((most >> 29) + 1) * 4 == 32, "the most of everything fits");
	on.steps = 5;
	Check(((Pack(on, 1) >> 29) + 1) * 4 == 8, "steps between two fours: the higher");
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
