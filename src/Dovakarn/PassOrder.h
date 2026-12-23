#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): a list of passes put in an order that is cheap to draw ([Perf] PrePassSorted).
//
// The engine draws the sun's pre-pass (shapes that cast no shadow, into the light shafts' own map) from a plain list, in the order the shapes were
// gathered. A pass of another kind than the last one sets everything up again: shaders, states, constants, pictures. A road is made of
// pieces, each a cut-out shape and a solid one, so there nearly every pass is of another kind than the one before.
// Only depth is drawn, and the nearest wins in any order, so passes of one kind may stand together: the same picture.
//
// No game code in it: tools/dovakarn-tests/pass-order.cpp tries it.

#include <algorithm>
#include <cstdint>
#include <vector>

namespace DovakarnShadows
{
	struct PassKind
	{
		std::uintptr_t shader = 0, material = 0;
		uint32_t technique = 0;
		bool cutOut = false;

		bool operator==(const PassKind&) const = default;
		// (what costs most to change comes first)
		bool operator<(const PassKind& a_o) const
		{
			if (shader != a_o.shader)
				return shader < a_o.shader;
			if (technique != a_o.technique)
				return technique < a_o.technique;
			if (cutOut != a_o.cutOut)
				return cutOut < a_o.cutOut;
			return material < a_o.material;
		}
	};

	template <class PASS>
	class PassOrder
	{
	public:
		static constexpr uint32_t kMost = 0xFFFF;  // the engine's own count of a group has 16 bits

		// The list from a_head to a_tail, linked by a_next(pass) -> PASS*&, sorted by a_kind(pass) -> PassKind; those of one kind keep their order.
		// False: left as it was (fewer than three passes, or no list that ends at a_tail).
		template <class NEXT, class KIND>
		bool Sort(PASS*& a_head, PASS*& a_tail, NEXT&& a_next, KIND&& a_kind)
		{
			row.clear();
			bool sorted = true;
			for (PASS* pass = a_head; pass; pass = a_next(pass)) {
				if (row.size() >= kMost)
					return false;
				row.push_back({ a_kind(pass), static_cast<uint32_t>(row.size()), pass });
				sorted &= row.size() < 2 || !(row.back().kind < row[row.size() - 2].kind);
			}
			if (row.size() < 3 || row.back().pass != a_tail)
				return false;
			if (sorted)
				return true;
			std::sort(row.begin(), row.end(), [](const Item& a, const Item& b) { return a.kind == b.kind ? a.at < b.at : a.kind < b.kind; });
			for (size_t i = 0; i + 1 < row.size(); ++i)
				a_next(row[i].pass) = row[i + 1].pass;
			a_next(row.back().pass) = nullptr;
			a_head = row.front().pass;
			a_tail = row.back().pass;
			return true;
		}

	private:
		struct Item
		{
			PassKind kind;
			uint32_t at;
			PASS* pass;
		};
		std::vector<Item> row;  // keeps its memory
	};
}
