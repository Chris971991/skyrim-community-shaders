"""Dovakarn (2026-12-23): builds and runs grass-wait.cpp, then plants faults in a copy of the rules, each of which it has to find.
  python tools/dovakarn-tests/grass-wait.py [--only <words>]"""
import planted

planted.main('Dovakarn/GrassJoinWait.h', 'grass-wait.cpp', {
    'a new type is joined before its passes were tried': ('{ notBefore = a_frame + kFirst; }', '{ notBefore = a_frame; }'),
    'a new type waits for ever': ('{ notBefore = a_frame + kFirst; }', '{ notBefore = a_frame + 100000; }'),
    'a missing shader is forgotten': ('{ notBefore = std::max(notBefore, a_frame + kAgain); }', '{ notBefore = std::max(notBefore, a_frame); }'),
    'a missing shader makes it wait far too long': ('a_frame + kAgain); }', 'a_frame + kAgain * 40); }'),
    'a type handed back is tried as often as before': ('waits = std::min(waits * 4, kMost);', 'waits = std::min(waits * 1, kMost);'),
    'a type handed back is given up': ('waits = std::min(waits * 4, kMost);', 'waits = waits * 4000;'),
    'nobody waits': ('return a_frame >= notBefore;', 'return a_frame >= notBefore || waits;'),
})
