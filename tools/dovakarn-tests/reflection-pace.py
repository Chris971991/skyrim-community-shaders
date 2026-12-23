"""Dovakarn (2026-12-23): builds and runs reflection-pace.cpp, then plants faults in a copy of the rules, each of which it has to find.
   python tools/dovakarn-tests/reflection-pace.py"""
import planted

FAULTS = {
    'three sides a frame': ('kMostAFrame = 2', 'kMostAFrame = 3'),
    'a gap is not seen': ('a_now - lastFrame > kGapSeconds', 'a_now - lastFrame > 1e9'),
    'a teleport is not seen': ('|| Far(a_x, a_y, a_z)', ''),
    'every step is a teleport': ('kJump = 2000.0f', 'kJump = 2.0f'),
    'a long frame is paid back': ('credit > kMostAFrame)', 'credit > 1e9)'),
    'the same side again and again': ('next = (next + 1) % kSides', 'next = next % kSides'),
    'one side never comes': ('next = (next + 1) % kSides', 'next = (next + 1) % (kSides - 1)'),
    'the second call draws nothing': ('} else if (call == 1 && a_last) {\n\t\t\t\tsides = Take(rest);', '} else if (call == 1 && a_last) {\n\t\t\t\tsides = 0;'),
    'the menu loses a side': ('(call == 1 ? firstAsked : 0u)', '0u'),
    'the menu draws one twice': (' : 0u)) & ~firstDrawn;', ' : 0u));'),
    'fractions are dropped': ('credit -= due;', 'credit = 0.0;'),
    'off is not off': ('return a_engineSides;', 'return 0;'),
}

planted.main('Dovakarn/ReflectionPace.h', 'reflection-pace.cpp', FAULTS)
