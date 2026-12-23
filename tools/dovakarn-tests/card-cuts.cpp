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
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
