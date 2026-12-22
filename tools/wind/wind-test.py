# Dovakarn: builds and runs tools/wind/wind-test.cpp (the wind's code and the real grass shader, without the game) and
# turns its pictures into PNGs. Needs Visual Studio's C++ tools and Pillow; opens no window and uses no graphics card.
#   python tools/wind/wind-test.py [--out <folder for the pictures>]
import argparse, importlib.util, pathlib, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--out")
args = ap.parse_args()

source = (root / "tools/wind/compile.py").read_text()
start, end = source.index("def gather("), source.index("def compile(")
scope = {}
exec("import pathlib, shutil\n" + source[start:end], scope)

vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
vs = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    out = pathlib.Path(args.out) if args.out else tmp / "pictures"
    out.mkdir(parents=True, exist_ok=True)
    build = tmp / "build.cmd"
    build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /std:c++20 /O2 /EHsc /W4 /DNOMINMAX '
                     f'"{root}\\tools\\wind\\wind-test.cpp" /Fe:"{tmp}\\wind-test.exe" /Fo:"{tmp}\\\\" d3d11.lib d3dcompiler.lib\r\n')
    r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    if "warning" in r.stdout:
        print(r.stdout)
    code = subprocess.run([str(tmp / "wind-test.exe"), str(shaders), str(out)]).returncode
    if args.out:
        from PIL import Image
        for f in sorted(out.glob("*.ppm")):
            Image.open(f).save(f.with_suffix(".png"))
            f.unlink()
    sys.exit(code)
