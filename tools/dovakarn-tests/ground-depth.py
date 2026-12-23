"""Dovakarn (2026-12-23): builds and runs ground-depth.cpp, then plants faults in a copy of GroundDepthRules.h, each of which it has to find.
python tools/dovakarn-tests/ground-depth.py"""
import planted

FAULTS = {
    'the name keeps its case': ('std::string name = Lower(a_picture);', 'std::string name(a_picture);'),
    'the path before textures stays': ('name.erase(0, at);', 'name.erase(0, 0);'),
    'heights of a file without an ending': ('!name.ends_with(".dds")', 'false'),
    'any name with that ending stays flat': (' && (name.size() == one.size() || name[name.size() - one.size() - 1] == \'\\\\\')', ''),
    'blanks before a name count': ('one.remove_prefix(1);', 'break;'),
    'only the first of the list': ('from = to + 1;', 'from = all.size();'),
    'flat land is walked through': ('if (!a_layers || ', 'if ('),
    'a depth of 0 is not off': (' || a_on.depth <= 0', ''),
    'the seventh layer': ('a_layers &= 0x3F;', ''),
    'the steps do not fit': ('(a_on.steps + 3) / 4 - 1', '(a_on.steps + 3) / 4'),
    'the old bits stay': ('0x3Fu | kAnyLayer | 0xFFFF0000u', '0x3Fu | 0xFFFF0000u'),
}

planted.main('Dovakarn/GroundDepthRules.h', 'ground-depth.cpp', FAULTS)
