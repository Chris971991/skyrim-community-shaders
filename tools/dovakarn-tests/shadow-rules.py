"""Dovakarn (2026-12-23): builds and runs shadow-rules.cpp, then plants faults in copies of the two headers it tests, each of which it has to
find: the pace of skylighting's height map, its row of directions, and who the switches count for.
   python tools/dovakarn-tests/shadow-rules.py"""
import planted, sys

RULES = {
    'the way since the last drawing is forgotten': (' && way < kStep)', ')'),
    'the way is never begun anew': ('\t\t\tway = 0;\n', ''),
    'a new place is drawn like an old one': ('void Restart() { warm = 0; }', 'void Restart() {}'),
    'a jump is taken for a walk': ('\t\t\t\twarm = 0;  // moved there', '\t\t\t\tway = 0;  // moved there'),
    'on the frames of the far shadow map': ('a_frame % every != every - 1', 'a_frame % every != 0'),
    'a longer way': ('kStep = 12.0f', 'kStep = 24.0f'),
    'a point for each quarter all the same': ('a_even ? a_drawing / 4 : a_drawing', 'a_even ? a_drawing : a_drawing'),
    'one point for all four with the switch off': ('a_even ? a_drawing / 4 : a_drawing', 'a_drawing / (a_even ? 4 : 4)'),
    'eight drawings to a point': ('a_even ? a_drawing / 4', 'a_even ? a_drawing / 8'),
}
SWITCHES = {
    'the height map waits for the kept shadows again': ("kept ? a_set : 1) : 1);", "kept ? a_set : 1) : 1) * 0 + (kept ? a_set : 1);"),
    'it stays with Faster rendering off': ('const bool servers = kept || Whole(kIniPath, "PrefetchNextPass", 1) != 0;', 'const bool servers = true;'),
    'the even row does not go with Faster rendering': ('Reader::Fast("SkylightingEven", 0)', 'Reader::Whole(kServerIniPath, "SkylightingEven", 0)'),
    'the leaves do not go with it': ('Reader::Fast("LeafShadows", 0)', 'Reader::Whole(kServerIniPath, "LeafShadows", 0)'),
    'the sorted pre-pass does not go with it': ('Reader::Fast("PrePassSorted", 0)', 'Reader::Whole(kServerIniPath, "PrePassSorted", 0)'),
    'no upper end': ('v > a_max ? a_max : v;', 'v > a_max ? v : v;'),
}
bad = 0
for header, faults in (('Dovakarn/ShadowRules.h', RULES), ('DovakarnShadows.h', SWITCHES)):
    try:
        planted.main(header, 'shadow-rules.cpp', faults)
    except SystemExit as e:
        bad |= bool(e.code)
        if isinstance(e.code, str): print(e.code)
sys.exit(bad)
