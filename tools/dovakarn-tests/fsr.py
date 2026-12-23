"""Dovakarn (2026-12-23): builds and runs fsr.cpp, then plants faults in a copy of the header and of the shader it tries, each of which it has to
find.   python tools/dovakarn-tests/fsr.py [--only <words>]"""
import os, pathlib, sys, tempfile
import planted

SHADER = planted.ROOT / 'features/Look/Shaders/Look/FliesCS.hlsl'
os.environ['FLIES_HLSL'] = str(SHADER)

INPUTS = {
    'the lens is read by columns': ('w = a_lens[3][2]', 'w = a_lens[2][3]'),
    'near is far': ('lens.nearest = float(-w / z)', 'lens.nearest = float(w / (1 - z))'),
    'the far end is the near one': ('lens.farthest = float(w / (1 - z))', 'lens.farthest = float(-w / z + 1)'),
    'the view is as wide as it is tall': ('up = a_lens[1][1]', 'up = a_lens[0][0]'),
    'half the view': ('float(2 * std::atan(1 / up))', 'float(std::atan(1 / up))'),
    'a lens without depth is believed': (' || a_lens[2][3] != 1.0f)', ')'),
    'an endless lens is believed': ('!(z > 1)', '!(z >= 1)'),
    'a lens that ends behind the eye is believed': ('!(z > 1)', 'z == 1'),
    'a lens that begins in the eye is believed': ('lens.known = lens.nearest > 0;', 'lens.known = lens.nearest >= 0;'),
    'a lens without a height is believed': ('!(up > 0)', 'up < 0'),
    'a reflection counts': ('return a_wanted && a_main &&', 'return a_wanted && (a_main || made == 0) &&'),
    'it runs though nobody wants it': ('return a_wanted && a_main &&', 'return (a_wanted || made == 0) && a_main &&'),
    'a menu\'s things count': ('&& !told && made', '&& made'),
    'all hundred of them': ('&& made < kMost', ''),
    'the first person\'s wipe out the world\'s': ('return made++ & 1;', 'return made++ & 0;'),
    'the first answer for the last': ('int((made - 1) & 1)', 'int((made - 1) & 0)'),
    'the answer is still bound to be written': ('a_context->CSSetUnorderedAccessViews(0, 4, kNothing, nullptr);\n\t\ta_context->CSSetConstantBuffers', 'a_context->CSSetConstantBuffers'),
    'it stays bound': ('CSSetShaderResources(0, UINT(N), kNoViews)', 'CSSetShaderResources(0, 0, kNoViews)'),
    'last picture\'s answer': ('if (frame != a_frame || !begun || told || !made)', 'if ((frame != a_frame && a_frame > 99) || !begun || told || !made)'),
}
FLIES = {
    'the mask is empty': ('Flies[id.xy] = max(SoFar[id.xy], min(0.9, flies * Share));', 'Flies[id.xy] = 0;'),
    'all of it is told': ('Flies[id.xy] = max(SoFar[id.xy], min(0.9, flies * Share));', 'Flies[id.xy] = max(SoFar[id.xy], flies * Share);'),
    'Flies does nothing': ('min(0.9, flies * Share)', 'min(0.9, flies)'),
    'the world\'s are lost': ('max(SoFar[id.xy], min(0.9, flies * Share))', 'min(0.9, flies * Share)'),
    'mist counts whole': ('flies = max(own.y - least, ', 'flies = max(own.y, '),
    'mist counts at the edges of leaves': ('if (abs(near.z - own.z) <= 0.3 * max(near.z, own.z) + 0.02)', 'if (true)'),
    'only what glows counts': ('flies = max(own.y - least, own.y * smoothstep(0.6, 1.4, own.x));', 'flies = own.y * smoothstep(0.6, 1.4, own.x);'),
    'a wide fire is a mist': ('flies = max(own.y - least, own.y * smoothstep(0.6, 1.4, own.x));', 'flies = own.y - least;'),
    'what was there before flies': ('added = after - before;', 'added = after;'),
    'the undrawn part is written, first pass': ('\tif (any(id.xy >= Size))\n\t\treturn;\n\tconst float3 own', '\tconst float3 own'),
    'the undrawn part is written, second pass': ('\tif (any(id.xy >= Size))\n\t\treturn;\n\tconst float2 game', '\tconst float2 game'),
    'rain is glass': ('game.x * 0.1 + game.y * Rain', 'game.y * 0.1 + game.x * Rain'),
    'rain is not told': ('game.x * 0.1 + game.y * Rain', 'game.x * 0.1'),
    'FliesRain does nothing': ('game.y * Rain', 'game.y'),
    'more than 0.9 is told': ('Told[id.xy] = min(0.9, max(', 'Told[id.xy] = min(1, max('),
    'what flies is not told': (', Flies[id.xy]));', ', 0));'),
}

missed = 0
try:
    planted.main('Dovakarn/FsrInputs.h', 'fsr.cpp', INPUTS)
except SystemExit as e:
    if e.code not in (0, 1):
        raise
    missed += e.code
header = (planted.ROOT / 'src/Dovakarn/FsrInputs.h').read_text(encoding='utf-8')
text = SHADER.read_text(encoding='utf-8')
with tempfile.TemporaryDirectory() as t:
    for i, (name, (old, new)) in enumerate(FLIES.items()):
        assert text.count(old) == 1, f'{name}: its line stands {text.count(old)} times in FliesCS.hlsl'
        if '--only' in sys.argv and sys.argv[sys.argv.index('--only') + 1] not in name:
            continue
        folder = pathlib.Path(t) / str(i)
        folder.mkdir()
        bad = folder / 'Flies.hlsl'
        bad.write_text(text.replace(old, new), encoding='utf-8')
        os.environ['FLIES_HLSL'] = str(bad)
        r = planted.build_and_run('Dovakarn/FsrInputs.h', header, 'fsr.cpp', folder)
        # A shader that does not compile finds nothing: the check for that says so in other words
        found = r.returncode == 1 and 'FAILED: ' in r.stdout and ' checked, ' in r.stdout and 'the shader compiles' not in r.stdout
        missed += not found
        print(f"{'found' if found else 'NOT FOUND'}: {name}" + ('' if found else f' (exit {r.returncode}) {(r.stdout + r.stderr)[-400:]}'), flush=True)
raise SystemExit(1 if missed else 0)
