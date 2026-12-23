# Dovakarn: builds and runs the two tests of joined grass (GrassJoin.h) without the game: rules-test.cpp (what it is worked out with)
# and join-test.cpp (the real grass shaders and the store, on the graphics card and on Windows' software renderer). Needs Visual
# Studio's C++ tools; opens no window.
#   python tools/grassjoin/join-test.py --cache <a grass cache's Data/Grass> [--cells x,y,radius] [--only rules|warp|card]
import argparse, pathlib, shutil, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--cache", required=True)
ap.add_argument("--cells", default="4,5,2")
ap.add_argument("--only", choices=["rules", "warp", "card"])
args = ap.parse_args()

source = (root / "tools/wind/compile.py").read_text()
start, end = source.index("def gather("), source.index("def compile(")
scope = {}
exec("import pathlib, shutil\n" + source[start:end], scope)

x, y, radius = map(int, args.cells.split(","))
name = lambda n: ("-" if n < 0 else "") + str(abs(n)).rjust(3 if n < 0 else 4, "0")
cells = [pathlib.Path(args.cache) / f"Tamrielx{name(cx)}y{name(cy)}.cgid" for cx in range(x - radius, x + radius + 1) for cy in range(y - radius, y + radius + 1)]
cells = [str(c) for c in cells if c.exists()]
if not cells:
    sys.exit(f"no cache files round {x},{y} in {args.cache}")

vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
vs = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    shutil.copyfile(shaders / "RunGrass.hlsl", shaders / "RunGrassJoin.hlsl")  # as tools/dovakarn-features.ps1 serves it
    build = tmp / "build.cmd"
    line = f'@cl /nologo /std:c++20 /O2 /EHsc /W4 /DNOMINMAX /I "{root}\\src" "{root}\\tools\\grassjoin\\%s.cpp" /Fe:"{tmp}\\%s.exe" /Fo:"{tmp}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n@if errorlevel 1 exit /b 1\r\n'
    build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n' + "".join(line % (n, n) for n in ("rules-test", "join-test")))
    r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    if "warning" in r.stdout:
        print(r.stdout)
    code = 0
    if args.only in (None, "rules"):
        code |= subprocess.run([str(tmp / "rules-test.exe")]).returncode
    for renderer in ("card", "warp"):
        if args.only in (None, renderer):
            code |= subprocess.run([str(tmp / "join-test.exe"), str(shaders), renderer, *cells]).returncode
    sys.exit(code)
