"""Dovakarn (2026-12-23): builds and runs card-cuts.cpp, then plants faults in a copy of CardCuts.h, each of which it has to find.
python tools/dovakarn-tests/card-cuts.py"""
import planted

FAULTS = {
    'left out although it is on': ('return a_on || a_effects ||', 'return (a_on && false) || a_effects ||'),
    'left out although ENB effects read it': ('return a_on || a_effects ||', 'return a_on || (a_effects && false) ||'),
    'the switch does nothing': (' || !on.iblOnlyWhenOn', ''),
    'the server wins over the player': ('Whole(a_own, a_key, DovakarnShadows::Reader::Whole(a_server, a_key, a_missing))', 'Whole(a_server, a_key, DovakarnShadows::Reader::Whole(a_own, a_key, a_missing))'),
    'the server is not asked': ('DovakarnShadows::Reader::Whole(a_server, a_key, a_missing)', '(a_server ? a_missing : 0)'),
    'never read again': ('seen == DovakarnShadows::rereads)', 'seen != UINT32_MAX)'),
    'read every frame': ('seen = DovakarnShadows::rereads;', ''),
    'off without a file': ('whole("IblOnlyWhenOn", 1)', 'whole("IblOnlyWhenOn", 0)'),
}

planted.main('Dovakarn/CardCuts.h', 'card-cuts.cpp', FAULTS)
