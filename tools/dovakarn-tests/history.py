"""Dovakarn (2026-12-23): builds and runs history.cpp, then plants faults in a copy of the two headers it tries, each of which it has to find.
   python tools/dovakarn-tests/history.py"""
import planted

CUT = {
    'nothing is ever forgotten': ('cut = arrival || jumped;', 'cut = false;'),
    'a jump is not seen': ('jumped = known && x', 'jumped = false && x'),
    'every step is a jump': ('kFar = 1000.0f', 'kFar = 1.0f'),
    'the change to third person is a jump': ('kFar = 1000.0f', 'kFar = 500.0f'),
    'the place before is not kept': ('at[i] = a_at[i];\n\t\t\t\tknown = true;', 'at[i] = at[i];\n\t\t\t\tknown = true;'),
    'every frame of a loading screen': ('if (a_menu != menu ||', 'if (a_menu ||'),
    'a load inside one frame is not seen': ('(a_load && !a_menu && !cut)', '(a_load && at[0] > 1e30f)'),
    'and twice after a jump': ('(a_load && !a_menu && !cut)', '(a_load && !a_menu)'),
    'what was drawn without it does not matter': ('void Missed() { arrival = true; }', 'void Missed() {}'),
    'every picture may be an arrival': ('expected = arrival && !cut;', 'expected = arrival;'),
    'the count believes everything': ('window += a_forget && !a_expected;', 'window += a_forget && !a_expected && bad > 99;'),
    'the count shouts at arrivals': ('window += a_forget && !a_expected;', 'window += a_forget && (!a_expected || pictures > 0);'),
    'two in a thousand are too many': ('kFine = 2', 'kFine = 1'),
    'the log is filled': ('return (bad & (bad - 1)) == 0;', 'return true;'),
}
CAMERA = {
    'the first camera in the list': ('if (a_list[i].camera == a_camera) {', 'if (a_list[i].camera) {'),
    'the entry without the shift': ('if (a_list[i].shifted)', 'if (!a_list[i].shifted)'),
    'the lens with the shift': ('a_entry.lensStill[i][j]', 'a_entry.lens[i][j]'),
    'up is right': ('now.up[i] = a_entry.view[i][1]', 'now.up[i] = a_entry.view[i][0]'),
    'up is down': ('now.up[i] = a_entry.view[i][1]', 'now.up[i] = -a_entry.view[i][1]'),
    'rows for columns': ('now.ahead[i] = a_entry.view[i][2]', 'now.ahead[i] = a_entry.view[2][i]'),
    'the step is forgotten': ('double(now.at[i]) - now.before[i]', '0.0'),
    'the step is the wrong way round': ('double(now.at[i]) - now.before[i]', 'double(now.before[i]) - now.at[i]'),
    'this frame for the last': ('a_entry.allStillBefore[i][j];', 'a_entry.allStill[i][j];'),
    'an empty entry is believed': ('if (!detail::Invert(lens, back) || !detail::Put(back, now.back))\n\t\t\treturn false;', 'if (!detail::Invert(lens, back) || !detail::Put(back, now.back))\n\t\t\tnow.known = true;'),
}

missed = 0
for header, faults in (('Dovakarn/HistoryCut.h', CUT), ('Dovakarn/MainCamera.h', CAMERA)):
    try:
        planted.main(header, 'history.cpp', faults)
    except SystemExit as e:
        if e.code not in (0, 1):
            raise
        missed += e.code
raise SystemExit(1 if missed else 0)
