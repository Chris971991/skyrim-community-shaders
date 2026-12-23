// Dovakarn (2026-12-23): LeafShadows.h without the game. The engine's part of a sampler slot is written down here as it was read (it binds
// slot 0 when its bit is set, for a compute pass too, and forgets the bit); then a million draws of all kinds, in which every leaf in a shadow map
// has to be drawn with ours and everything else with the engine's own, and ours is not bound more often than needed.
#include "Dovakarn/LeafShadows.h"

#include <cstdio>
#include <random>
#include <string>

using namespace DovakarnShadows::Leaves;

namespace
{
	int checked = 0, failed = 0;
	void Check(bool a_right, const std::string& a_what)
	{
		++checked;
		if (!a_right && ++failed < 12)
			std::printf("FAILED: %s\n", a_what.c_str());
	}

	void Kinds()
	{
		constexpr uint32_t leaf = kTexture | kAlphaTest | kShadowMap;
		Check(IsLeafInShadowMap(leaf | kTree, leaf), "a leaf in the sun's map");
		Check(IsLeafInShadowMap(leaf | kTree | 1u << 15, leaf | 1u << 15), "a leaf in the sun's map, held to its near edge");
		Check(!IsLeafInShadowMap(leaf, leaf), "a net or hair is not a leaf");
		Check(!IsLeafInShadowMap(kTree | kShadowMap, kShadowMap), "a trunk without holes is not looked up at all");
		Check(!IsLeafInShadowMap(kTexture | kAlphaTest | 1u << 13 | kTree, kTexture | kAlphaTest | 1u << 13), "a leaf in the depth pass stays as the lit one sees it");
		Check(!IsLeafInShadowMap(leaf | kPointLight | kTree, leaf | kPointLight), "a point light's map stays as it is");
		Check(kLevel == -2.0f, "the level the pictures were compared at (tools/leafshade)");
	}

	void Draws()
	{
		std::mt19937 dice(7);
		const auto chance = [&](int a_of) { return static_cast<int>(dice() % 1000) < a_of; };
		Slot slot;
		uint32_t dirty = 1;
		int engines = 1, bound = 0;  // the engine's choice; what is in the slot: engines' > 0, ours < 0
		uint64_t leaves = 0, binds = 0, needed = 0;
		int last = 0;
		bool shadow = false;
		uint32_t which = 1;
		for (int i = 0; i < 1000000; ++i) {
			if (chance(20))
				shadow = !shadow;
			if (chance(5))
				which = 1 + dice() % 3;
			if (chance(200)) {
				engines = 1 + static_cast<int>(dice() % 5);
				dirty |= 1;
			}
			if (chance(100))
				dirty |= 2;  // another slot's
			if (chance(30)) {  // a compute pass
				slot.Compute(dirty);
				if (dirty & 1)
					bound = engines;
				dirty = 0;
				continue;
			}
			const bool ours = shadow && chance(700);
			slot.Before(ours, dirty, which);
			if (dirty & 1)
				bound = engines;
			dirty = 0;
			const int before = bound;
			if (slot.Bind()) {
				Check(ours, "ours is bound for a draw that is no leaf");
				bound = -static_cast<int>(which);
				binds++;
			}
			needed += ours && before != -static_cast<int>(which);
			leaves += ours;
			Check(ours ? bound == -static_cast<int>(which) : bound == engines, ours ? "a leaf is drawn with another sampler" : "something else is drawn with ours");
			last = bound;
		}
		(void)last;
		Check(binds == needed, "ours is bound " + std::to_string(binds) + " times, " + std::to_string(needed) + " would do");
		Check(leaves > 100000 && binds < leaves, "leaves were drawn, one after the other");
	}
}

int main()
{
	Kinds();
	Draws();
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
