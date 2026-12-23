// Dovakarn (2026-12-23): the order of the sun pre-pass's list without the game (src/Dovakarn/PassOrder.h). Every pass that went in is there once,
// the list ends where its tail says, those of one kind stand together in the order they came, and a list that is not whole is left alone.
//   python tools/dovakarn-tests/pass-order.py      (also plants faults)
#include "Dovakarn/PassOrder.h"

#include <cstdio>
#include <map>
#include <random>
#include <set>

using namespace DovakarnShadows;

namespace
{
	int checked = 0, failed = 0;
	void Check(bool a_ok, const char* a_what)
	{
		++checked;
		if (!a_ok && ++failed <= 20)
			std::printf("FAILED: %s\n", a_what);
	}

	struct Pass
	{
		PassKind kind;
		int came = 0;
		Pass* next = nullptr;
	};
	struct List
	{
		std::vector<Pass> passes;
		Pass* head = nullptr;
		Pass* tail = nullptr;

		explicit List(const std::vector<PassKind>& a_kinds) :
			passes(a_kinds.size())
		{
			for (size_t i = 0; i < passes.size(); ++i) {
				passes[i].kind = a_kinds[i];
				passes[i].came = static_cast<int>(i);
				passes[i].next = i + 1 < passes.size() ? &passes[i + 1] : nullptr;
			}
			if (!passes.empty()) {
				head = &passes.front();
				tail = &passes.back();
			}
		}
		std::vector<Pass*> Walk() const
		{
			std::vector<Pass*> all;
			for (Pass* p = head; p && all.size() <= passes.size(); p = p->next)
				all.push_back(p);
			return all;
		}
	};
	PassOrder<Pass> order;
	bool Sort(List& a_list)
	{
		return order.Sort(a_list.head, a_list.tail, [](Pass* a_pass) -> Pass*& { return a_pass->next; }, [](const Pass* a_pass) { return a_pass->kind; });
	}
	size_t Changes(const std::vector<Pass*>& a_row)
	{
		size_t n = 0;
		for (size_t i = 1; i < a_row.size(); ++i)
			n += !(a_row[i]->kind == a_row[i - 1]->kind);
		return n;
	}
	bool Untouched(const List& a_list)
	{
		const auto row = a_list.Walk();
		if (row.size() != a_list.passes.size())
			return false;
		for (size_t i = 0; i < row.size(); ++i)
			if (row[i] != &a_list.passes[i])
				return false;
		return true;
	}
	void Whole(const List& a_list)
	{
		const auto row = a_list.Walk();
		Check(row.size() == a_list.passes.size() && std::set<Pass*>(row.begin(), row.end()).size() == row.size(), "every pass is there, once");
		Check(row.empty() ? !a_list.tail : row.back() == a_list.tail && !a_list.tail->next, "the list ends at its tail");
		std::map<std::pair<std::uintptr_t, std::pair<uint32_t, std::pair<bool, std::uintptr_t>>>, int> last;
		bool stable = true;
		for (const auto* p : row) {
			const auto key = std::pair{ p->kind.shader, std::pair{ p->kind.technique, std::pair{ p->kind.cutOut, p->kind.material } } };
			const auto it = last.find(key);
			stable &= it == last.end() || it->second < p->came;
			last[key] = p->came;
		}
		Check(stable, "those of one kind keep their order");
		Check(row.empty() || Changes(row) + 1 == last.size(), "each kind stands in one piece");
		// what costs most changes least often: each shader in one piece, and in it each technique, and in that the cut-out ones
		size_t shaders = 0, techniques = 0, cuts = 0;
		std::set<std::uintptr_t> s;
		std::set<std::pair<std::uintptr_t, uint32_t>> t;
		std::set<std::pair<std::pair<std::uintptr_t, uint32_t>, bool>> c;
		for (size_t i = 0; i < row.size(); ++i) {
			const auto &k = row[i]->kind, &was = row[i ? i - 1 : 0]->kind;
			const bool a = !i || k.shader != was.shader, b = a || k.technique != was.technique, d = b || k.cutOut != was.cutOut;
			shaders += a;
			techniques += b;
			cuts += d;
			s.insert(k.shader);
			t.insert({ k.shader, k.technique });
			c.insert({ { k.shader, k.technique }, k.cutOut });
		}
		Check(shaders == s.size() && techniques == t.size() && cuts == c.size(), "shader, technique and cut-out change as seldom as can be");
	}
}

int main()
{
	const PassKind solid{ 1, 10, 0x2B, false }, holes{ 1, 20, 0xAB, true }, other{ 1, 30, 0xAB, true };

	// two lists, one after the other: nothing of the first in the second (stops here if not: what follows would walk into passes long gone)
	{
		List one({ holes, solid, holes, solid }), two({ solid, other, solid, holes, other });
		Check(Sort(one) && Sort(two), "two lists");
		Whole(one);
		Whole(two);
		if (failed) {
			std::printf("%d checked, %d failed\n", checked, failed);
			return 1;
		}
	}
	// the woods' road: a cut-out shape and a solid one of each piece in turn
	{
		std::vector<PassKind> road;
		for (int i = 0; i < 180; ++i) {
			road.push_back(holes);
			road.push_back(solid);
		}
		List l(road);
		const auto before = Changes(l.Walk());
		Check(Sort(l), "the road is sorted");
		Whole(l);
		Check(before == 359 && Changes(l.Walk()) == 1, "359 changes become one");
		Check(Sort(l), "a list in order stays in order");
		Whole(l);
	}
	// short ones, none at all
	for (size_t n = 0; n < 3; ++n) {
		List l(std::vector<PassKind>(n, solid));
		if (n == 2)
			l.passes[0].kind = holes;
		Check(!Sort(l) && Untouched(l), "fewer than three: left alone");
	}
	// a list whose tail is another pass than its last: not ours to touch
	{
		List l({ holes, solid, other, solid, holes });
		l.tail = &l.passes[2];
		Check(!Sort(l) && l.head == &l.passes[0] && l.tail == &l.passes[2] && l.Walk().size() == 5 && Untouched(l), "a list that does not end at its tail: left alone");
	}
	// a ring never ends: given up at the engine's own count of passes, and left alone
	{
		List l({ holes, solid, other });
		l.passes[2].next = &l.passes[0];
		Check(!Sort(l) && l.head == &l.passes[0] && l.passes[0].next == &l.passes[1] && l.passes[1].next == &l.passes[2] && l.passes[2].next == &l.passes[0], "a ring: left alone");
	}
	// anything, 4,000 times, with the same sorter
	std::mt19937 random(23);
	for (int n = 0; n < 4000; ++n) {
		std::vector<PassKind> some(3 + random() % 300);
		const uint32_t many = 1 + random() % 6;
		for (auto& k : some)
			k = { 1 + random() % 2, 1 + random() % (many * 4), 0x2B + random() % many, random() % 2 != 0 };
		List l(some);
		const auto before = Changes(l.Walk());
		Check(Sort(l), "any list of three or more is sorted");
		Whole(l);
		Check(Changes(l.Walk()) <= before, "never more changes than before");
	}
	std::printf("%d checked, %d failed\n", checked, failed);
	return failed != 0;
}
