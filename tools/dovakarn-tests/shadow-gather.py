"""Dovakarn (2026-12-23): builds and runs shadow-gather.cpp, then plants faults in a copy of ShadowGather.h, each of which it has to find.
   python tools/dovakarn-tests/shadow-gather.py"""
import planted

FAULTS = {
    'an object that touches the edge is dropped': ('_mm_set1_ps(-bound.radius - kEdge)', '_mm_set1_ps(kEdge)'),
    'no room for the last bits': ('_mm_set1_ps(-bound.radius - kEdge)', '_mm_set1_ps(-bound.radius + kEdge)'),
    'a plane that is off is tested': ('p < 6 && a_mask & (1u << p)', 'p < 6'),
    'the last two planes are forgotten': ('for (int h = 0; h < 2; ++h) {\n\t\t\t\tconst __m128 s', 'for (int h = 0; h < 1; ++h) {\n\t\t\t\tconst __m128 s'),
    'always drawn is tested': ('!(flags & (kAlwaysDraw | kPreProcessed)) && a_planes', '!(flags & kPreProcessed) && a_planes'),
    'by other rules is tested': ('!(flags & (kAlwaysDraw | kPreProcessed)) && a_planes', '!(flags & kAlwaysDraw) && a_planes'),
    'by other rules is opened': ('marks & kOpen && !(flags & kPreProcessed)', 'marks & kOpen'),
    'hidden is taken in': ('flags & kHidden || (Read<uint32_t>', '(Read<uint32_t>'),
    'it has moved, and nobody looks': ('kAgain != 0 &&\n\t\t\t\t\t\tSameWorld(entry->world, static_cast<const std::byte*>(object) + kWorldAt))', 'kAgain != 0)'),
    'nothing is gone through again': ('(KeptTable::Start(object) + a_turn) % kAgain != 0', 'true'),
    'the last four numbers do not count': ('_mm_and_si128(same(32), same(kWorldBytes - 16))', 'same(32)'),
    'a shape that moved is held to be in the map': ('if (!SameWorld(entry->world, static_cast<const std::byte*>(a_shape) + kWorldAt))\n\t\t\t\treturn kMovedSince;', ''),
    'a shape nobody gathered is held to be in the map': ('if (!entry || !(entry->marks & kRegistered))\n\t\t\t\treturn kNotThere;', 'if (!entry)\n\t\t\t\treturn kNothing;'),
    'a moving shape is held to be in the map': ('if (entry->marks & kMoves)\n\t\t\t\treturn kMovesOrMay;', 'if (entry->marks & kMoves)\n\t\t\t\treturn kNothing;'),
    'no pass once, no pass for good': ('return shape.noShadow ? kNoShadow : kNoPass;', 'return kNothing;'),
    'the pre-pass loses its shapes': ('return shape.noShadow ? kNoShadow : kNoPass;', 'return shape.noShadow ? kNothing : kNoPass;'),
    'only the first thing under a node counts': ('for (uint32_t i = 0; i < under.count; ++i)\n\t\t\t\tif (under.first[i])\n\t\t\t\t\tif (const Why', 'for (uint32_t i = 0; i < under.count && i < 1; ++i)\n\t\t\t\tif (under.first[i])\n\t\t\t\t\tif (const Why'),
    'another kind of node is trusted': ('if (kind == Kind::Other)\n\t\t\t\treturn kOtherNode;', ''),
    'faded out, and opened': ('scene.FadedOut(a_object) ? Children{}', 'false ? Children{}'),
    'an animated node is opened': ('|| scene.Animated(a_object))\n\t\t\t\treturn kLeave;', ')\n\t\t\t\treturn kLeave;'),
    'nothing is ever whole': ('if (why == kNothing)\n\t\t\t\treturn kWhole;', ''),
    'a full table takes more': ('if (fill >= kMost)\n\t\t\t\t\t\treturn false;', ''),
    'an old verdict stays': ('(e->marks & ~kVerdict) | a_verdict', 'e->marks | a_verdict'),
    'the table is not emptied': ('if (++stamp >= (1u << 26))', 'if (stamp >= (1u << 26))'),
    'the room is taken away instead': ('a_planes[p * 4 + 3] -= a_room;', 'a_planes[p * 4 + 3] += a_room;'),
    'room on top of room': ('if (!std::memcmp(a_planes, left, sizeof(left)))\n\t\t\t\treturn;', ''),
    'what was written is remembered, not what was left': ('std::memcpy(left, a_planes, sizeof(left));', 'std::memcpy(left, a_planes, sizeof(left)), GiveRoom(left, a_mask, -a_room);'),
    'no room': ('a_planes[p * 4 + 3] -= a_room;', 'a_planes[p * 4 + 3] -= a_room * 0;'),
    'a plane that is off gets room': ('if (a_mask & (1u << p))\n\t\t\t\ta_planes', 'if (a_mask)\n\t\t\t\ta_planes'),
    'how far beyond, without its size': ('- pl[3]) - a_ball[3];', '- pl[3]) - a_ball[3] * 0;'),
    'how far beyond a plane that is off': ('if (!(a_mask & (1u << p)))\n\t\t\t\tcontinue;\n\t\t\tconst float behind', 'if (!a_mask)\n\t\t\t\tcontinue;\n\t\t\tconst float behind'),
    'the depth is forgotten': ('a_out, a_tally, a_depth + 1);', 'a_out, a_tally, a_depth);'),
}

planted.main('Dovakarn/ShadowGather.h', 'shadow-gather.cpp', FAULTS)
