// Dovakarn (2026-12-23): the waiting of grass types for their shaders (src/Dovakarn/GrassJoinWait.h), played through frame by frame the way
// GrassJoin.cpp's DrawShape goes: every type is drawn twice a frame, for its depth and then lit, and may be stored at the first of the two only.
#include "Dovakarn/GrassJoinWait.h"

#include <cstdio>
#include <string>
#include <vector>

using DovakarnGrassJoin::Rules::Patience;

static int checked = 0, failed = 0;
#define CHECK(what, text) do { ++checked; if (!(what)) { ++failed; if (failed < 20) std::printf("FAILED: %s\n", std::string(text).c_str()); } } while (0)

struct Type
{
	uint32_t seenAt = 0;                 // comes into view
	uint32_t depthFrom = 0, litFrom = 0;  // from this frame on the pass has its joined shader
	uint32_t lostFrom = ~0u, lostTo = 0;  // but not between these
	Patience patience{};
	bool known = false, stored = false;
	uint32_t storedAt = 0, stores = 0, backs = 0, lastBack = 0;
	std::vector<uint32_t> backAt;
};

static void Play(std::vector<Type>& types, uint32_t from, uint32_t to, uint32_t readyFrom)
{
	for (uint32_t frame = from; frame < to; ++frame) {
		for (auto& t : types)
			if (frame >= t.seenAt && !t.known) {
				t.known = true;
				t.patience.Seen(frame);
			}
		for (int pass = 0; pass < 2; ++pass)
			for (auto& t : types) {
				if (!t.known)
					continue;
				const bool has = frame >= (pass ? t.litFrom : t.depthFrom) && !(frame >= t.lostFrom && frame < t.lostTo);
				if (!has) {
					if (t.stored) {
						t.stored = false;
						++t.backs;
						t.backAt.push_back(frame);
						t.patience.HandedBack(frame);
					}
					t.patience.Missing(frame);
					continue;
				}
				if (!pass && !t.stored && frame >= readyFrom && t.patience.Over(frame)) {
					t.stored = true;
					t.storedAt = frame;
					++t.stores;
				}
			}
	}
}

int main()
{
	constexpr uint32_t kReady = 120, kNever = ~0u;
	{  // Lake Ilinalta on 23/12/2026: 53 types in view, one of them never gets its shader
		std::vector<Type> types(53);
		types[17].depthFrom = types[17].litFrom = kNever;
		Play(types, 60, 5000, kReady);
		for (std::size_t i = 0; i < types.size(); ++i)
			if (i == 17)
				CHECK(!types[i].stored && !types[i].stores, "the one without a shader stays with the game");
			else
				CHECK(types[i].stored && types[i].storedAt <= kReady + 3 && !types[i].backs, "all others are joined at once, whatever the one waits for");
	}
	for (uint32_t late : { 0u, 1u, 2u, 30u, 500u, 4000u }) {  // a new type walks into view; its shaders come so many frames later
		for (int which = 0; which < 3; ++which) {
			std::vector<Type> types(2);
			types[1].seenAt = 1000;
			types[1].depthFrom = which != 1 ? 1000 + late : 0;
			types[1].litFrom = which != 0 ? 1000 + late : 0;
			Play(types, 60, 9000, kReady);
			CHECK(types[1].stored, "a type is joined once its shaders are there");
			CHECK(!types[1].backs, "a type is not joined before both of its passes have a shader");
			CHECK(types[1].storedAt >= 1000 + late && types[1].storedAt <= 1000 + late + 61, "and soon after they came");
			if (!late)
				CHECK(types[1].storedAt <= 1003, "a type whose shaders are there is joined within three frames");
			CHECK(types[0].stored && types[0].stores == 1, "the type that was there first goes on as before");
		}
	}
	{  // only its lit pass never has a shader
		std::vector<Type> types(1);
		types[0].litFrom = kNever;
		Play(types, 60, 20000, kReady);
		CHECK(!types[0].stores, "a type that is only half there is never joined");
	}
	{  // a type that loses its shader again and again is tried less and less often
		std::vector<Type> types(1);
		auto& t = types[0];
		uint32_t at = 60;
		for (int i = 0; i < 9; ++i) {
			uint32_t to = at;
			while (!t.stored && to < at + 400000)
				Play(types, to, to + 1, kReady), ++to;
			CHECK(t.stored, "a type that was handed back is tried again");
			t.lostFrom = to;
			t.lostTo = to + 1;
			Play(types, to, to + 1, kReady);
			CHECK(!t.stored, "without its shader the game draws it");
			at = to + 1;
		}
		for (std::size_t i = 2; i < t.backAt.size(); ++i) {
			const uint32_t before = t.backAt[i - 1] - t.backAt[i - 2], now = t.backAt[i] - t.backAt[i - 1];
			CHECK(now > before || now >= Patience::kMost, "it is tried less and less often");
			CHECK(now <= Patience::kMost + 5, "but never given up");
		}
	}
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
