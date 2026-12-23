// Dovakarn (GPL-3.0, 2026-12-23): tries src/Dovakarn/CardCuts.h without the game: whose file says what, and when a pass may be left out.
// card-cuts.py builds and runs it, and then plants faults that it has to find. Exit code 0: all held.

#define NOMINMAX
#include "Dovakarn/CardCuts.h"

#include <cstdio>
#include <string>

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
	std::string Path(const char* a_name)
	{
		char here[MAX_PATH]{};
		GetCurrentDirectoryA(MAX_PATH, here);
		return std::string(here) + "\\" + a_name;
	}
}

int main()
{
	using namespace DovakarnCardCuts;
	const auto own = Path("own.ini"), server = Path("server.ini");
	const auto write = [](const std::string& a_file, const char* a_value) { WritePrivateProfileStringA("Perf", "IblOnlyWhenOn", a_value, a_file.c_str()); };
	const auto read = [&] { return Read(own.c_str(), server.c_str()).iblOnlyWhenOn; };
	Check(read(), "no file: on");
	write(server, "0");
	Check(!read(), "the server's file says off");
	write(own, "1");
	Check(read(), "the player's own file wins");
	write(server, "1");
	write(own, "0");
	Check(!read(), "both ways");

	on.iblOnlyWhenOn = true;
	Check(!IblNeeded(false, false), "off and nobody reads it: left out");
	Check(IblNeeded(true, false), "on: gathered");
	Check(IblNeeded(false, true), "ENB effects read it although it is off");
	on.iblOnlyWhenOn = false;
	Check(IblNeeded(false, false), "with the switch at 0 all is as Community Shaders has it");

	CreateDirectoryA("Data", nullptr);
	CreateDirectoryA("Data\\SKSE", nullptr);
	CreateDirectoryA("Data\\SKSE\\Plugins", nullptr);
	const auto live = Path("Data\\SKSE\\Plugins\\CommunityShaders_Dovakarn.ini");
	write(live, "0");
	on.iblOnlyWhenOn = true;
	Check(Tick() && !on.iblOnlyWhenOn, "read at the first frame");
	write(live, "1");
	Check(!Tick() && !on.iblOnlyWhenOn, "not read again while the file stands as it was");
	++DovakarnShadows::rereads;
	Check(Tick() && on.iblOnlyWhenOn, "read again when it changed");
	++DovakarnShadows::rereads;
	Check(!Tick(), "and quiet when nothing of ours did");

	const auto say = [&](const char* a_key, const char* a_value) { WritePrivateProfileStringA("Perf", a_key, a_value, own.c_str()); };
	auto now = Read(own.c_str(), server.c_str());
	Check(now.ssgiLess && now.ssgiFarSlices == 4 && now.ssgiFarFrom == 12000, "Screen Space GI: our pass, 4 directions from 12,000 units on");
	say("SsgiLess", "0"), say("SsgiFarSlices", "6"), say("SsgiFarFrom", "20000");
	now = Read(own.c_str(), server.c_str());
	Check(!now.ssgiLess && now.ssgiFarSlices == 6 && now.ssgiFarFrom == 20000, "each of the three is read");
	say("SsgiFarSlices", "-3"), say("SsgiFarFrom", "0");
	now = Read(own.c_str(), server.c_str());
	Check(now.ssgiFarSlices == 0 && now.ssgiFarFrom == 1000, "nonsense is put right");

	Check(SsgiFits(true, true, false, 0, 512, 512, 0), "Epic's settings: our pass fits");
	Check(!SsgiFits(false, true, false, 0, 512, 512, 0) && !SsgiFits(true, false, false, 0, 512, 512, 0) && !SsgiFits(true, true, true, 0, 512, 512, 0), "without the denoiser or the light, or with mirrors: not");
	Check(!SsgiFits(true, true, false, 1, 512, 512, 0) && !SsgiFits(true, true, false, 2, 512, 512, 0), "at half and quarter size: not");
	Check(!SsgiFits(true, true, false, 0, 256, 512, 0) && !SsgiFits(true, true, false, 0, 512, 512, 0.5f), "with two radii, or more light from afar: not");

	Check(Read(own.c_str(), server.c_str()).softShadowLess, "the soft shadow map: ours without a file");
	say("SoftShadowLess", "0");
	Check(!Read(own.c_str(), server.c_str()).softShadowLess, "and off when it is said");
	on.softShadowLess = true;
	Check(SoftShadowFits(8192, 8192, 512), "Epic's map of 8192 fits");
	Check(!SoftShadowFits(4096, 4096, 512) && !SoftShadowFits(8192, 4096, 512) && !SoftShadowFits(16384, 16384, 512), "no other size does");
	on.softShadowLess = false;
	Check(!SoftShadowFits(8192, 8192, 512), "off is off");

	on.ssgiFarSlices = 4, on.ssgiFarFrom = 12000;
	Check(SsgiFar(8).slices == 4 && SsgiFar(8).from == 12000, "far off half of them");
	Check(SsgiFar(3).slices == 3, "never more than near by");
	on.ssgiFarSlices = 0;
	Check(SsgiFar(8).slices == 8, "0: as near by");
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
