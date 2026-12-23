# Dovakarn: compiles the far shade's shaders as the plugin does (/O3, strict) with every set of switches they can get, and prints
# what the far composite costs over the official one.   python tools/farshade/compile.py
import concurrent.futures as cf, itertools, pathlib, re, shutil, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
FXC = str(sorted(pathlib.Path(r'C:/Program Files (x86)/Windows Kits/10/bin').glob('*/x64/fxc.exe'))[-1])


def gather(dest):
    """One Shaders folder, as the game has it."""
    keep = lambda folder, names: [n for n in names if not (pathlib.Path(folder) / n).is_dir() and not n.endswith(('.hlsl', '.hlsli'))]
    for d in [root / 'package/Shaders'] + sorted(p for p in (root / 'features').glob('*/Shaders') if p.is_dir()):
        shutil.copytree(d, dest, dirs_exist_ok=True, ignore=keep)
    return pathlib.Path(dest)


def build(top, file, defines, out):
    cmd = [FXC, '/nologo', '/T', 'cs_5_0', '/E', 'main', '/O3', '/Ges', '/Fc', str(out)] + [x for d in (*defines, 'COMPUTESHADER', 'WINPC', 'DX11') for x in ('/D', d)] + ['/I', str(top), str(top / file)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        return None, r.stdout + r.stderr
    return int(re.search(r'Approximately (\d+) instruction', pathlib.Path(out).read_text()).group(1)), ''.join(l + '\n' for l in r.stderr.splitlines() if 'FarShade' in l and 'warning' in l)


def main():
    names = ['DYNAMIC_CUBEMAPS', 'SKYLIGHTING', 'SSGI', 'IBL', 'TERRAIN_BLENDING']
    sets = [c for n in range(6) for c in itertools.combinations(names, n) if 'SKYLIGHTING' not in c or 'DYNAMIC_CUBEMAPS' in c]
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp); top = gather(tmp / 'Shaders')
        n, text = build(top, 'FarShade/FarShadowCS.hlsl', [], tmp / 'shadow.asm')
        print(f'FarShadowCS: {n} instructions', text); bad += n is None
        with cf.ThreadPoolExecutor(8) as ex:
            ours = [ex.submit(build, top, 'FarShade/FarCompositeCS.hlsl', c, tmp / f'o{i}.asm') for i, c in enumerate(sets)]
            theirs = [ex.submit(build, top, 'DeferredCompositeCS.hlsl', c, tmp / f't{i}.asm') for i, c in enumerate(sets)]
            for c, a, b in zip(sets, ours, theirs):
                (a, text), (b, theirtext) = a.result(), b.result()
                if a is None and b is None:
                    print(f'  neither compiles: {" ".join(c)}'); bad += 1; continue
                bad += a is None
                print(f'  {"FAIL" if a is None else "ok  "} {" ".join(c) or "none"}: {a} instructions, official {b}', text)
    print('FAIL' if bad else 'PASS'); return bad


if __name__ == '__main__':
    sys.exit(main())
