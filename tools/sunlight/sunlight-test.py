# Dovakarn: builds and runs tools/sunlight/sunlight-test.cpp: the light round the sun, its numbers and its real shaders, without the game.
#   python tools/sunlight/sunlight-test.py [--cost [part of a card's name]] [--base <commit>]
# --cost: instead of the checks, what every pass costs on this PC's graphics card. The base is the commit the last pass (ISHDR.hlsl) is held
# against: without our part in it, it has to be the very same shader.
import argparse, pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--cost", nargs="?", const="", metavar="CARD")
ap.add_argument("--base", default="dfa50a581")
args = ap.parse_args()
source = (root / "tools/wind/compile.py").read_text()
scope = {"pathlib": pathlib, "re": re, "subprocess": subprocess, "shutil": __import__("shutil"), "root": root}
scope["FXC"] = str(sorted(pathlib.Path(r"C:/Program Files (x86)/Windows Kits/10/bin").glob("*/x64/fxc.exe"))[-1])
exec(source[source.index("def gather("):source.index("jobs = []")], scope)
vs = subprocess.run([r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    failed = 0
    if args.cost is None:
        base = tmp / "commit"
        base.mkdir()
        tar = subprocess.run(["git", "-C", str(root), "archive", args.base, "package/Shaders", "features"], capture_output=True, check=True).stdout
        subprocess.run(["tar", "-x", "-C", str(base)], input=tar, check=True)
        was = scope["gather"](base, tmp / "Base")
        for fade in ([], ["FADE"]):
            for look in ([], ["LOOK"]):
                own = ["PSHADER", "BLEND", "CINEMATIC", *fade, *look]
                a, b, c = (scope["compile"](folder, "ISHDR.hlsl", "ps_5_0", d, tmp / f"{n}") for n, folder, d in (("was", was, own), ("is", shaders, own), ("ours", shaders, [*own, "SUNLIGHT"])))
                bad = [r[1][:900] for r in (a, b, c) if r[0] is None] or ([] if scope["body"](a[1]) == scope["body"](b[1]) else [f"without SUNLIGHT it differs from {args.base}"])
                failed |= bool(bad)
                print("FAIL" if bad else "ok  ", "ISHDR", *own[1:], f"{a[0]} instructions as before, {c[0]} with ours" if not bad else "\n".join(bad))
    build = tmp / "build.cmd"
    build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX "{root}\\tools\\sunlight\\sunlight-test.cpp" /Fe:"{tmp}\\test.exe" /Fo:"{tmp}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib dxgi.lib\r\n')
    r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
    if r.returncode:
        sys.exit("\n".join((r.stdout + r.stderr).splitlines()[:40]))
    print("\n".join(l for l in r.stdout.splitlines() if "warning" in l), end="")
    sys.stdout.flush()
    failed |= subprocess.run([str(tmp / "test.exe"), str(shaders), *([] if args.cost is None else ["cost", *([args.cost] if args.cost else [])])]).returncode
    sys.exit(failed)
