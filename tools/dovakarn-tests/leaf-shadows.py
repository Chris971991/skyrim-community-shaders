"""Dovakarn (2026-12-23): builds and runs leaf-shadows.cpp, then plants faults in a copy of LeafShadows.h, each of which it has to find.
   python tools/dovakarn-tests/leaf-shadows.py"""
import planted

FAULTS = {
    'the engine keeps its bit': ('a_dirty |= 1;  // the engine', '// the engine'),
    'bound over by the engine, and not again': ('!in || a_dirty & 1 || a_which', '!in || a_which'),
    'another picture edge, the same sampler': (' || a_which != which', ''),
    'bound for every leaf': ('bind = !in || a_dirty & 1 || a_which != which;', 'bind = true;'),
    'a compute pass takes the slot, unseen': ('if (a_dirty & 1)\n\t\t\t\tin = false;', '(void)a_dirty;'),
    'bound again and again': ('bind = false;\n\t\t\treturn now;', 'return now;'),
    'whatever has holes is a leaf': ('(a_vertex & kTree) != 0', 'a_vertex != 0'),
    'the depth pass too': ('(a_pixel & (kShadowMap | kAlphaTest | kPointLight)) == (kShadowMap | kAlphaTest)', '(a_pixel & (kAlphaTest | kPointLight)) == kAlphaTest'),
    'point lights too': ('kAlphaTest | kPointLight)) ==', 'kAlphaTest)) =='),
    'another level': ('kLevel = -2.0f', 'kLevel = -1.0f'),
}

planted.main('Dovakarn/LeafShadows.h', 'leaf-shadows.cpp', FAULTS)
