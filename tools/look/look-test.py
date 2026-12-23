# Dovakarn: builds and runs tools/look/look-test.cpp (the look's numbers and the real shaders that hold it, without the game) and, where the
# DLL has been built once, fsr-test.cpp (AMD's FSR 3 as the DLL holds it, with our last step in place of its own).
#   python tools/look/look-test.py [--weathers <weathers.json>]
# The weathers are a list of what each WTHR record says (name, flags, fogNear, fogFar, fogPower, fogMax for day and night, and the colours near,
# far, horizon, skyLower, sunlight, ambient for sunrise, day, sunset, night). Without the file the test runs on the skies it invents.
import argparse, json, pathlib, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--weathers", default=str(root.parents[2] / "local-tools/research/distance-2026-12-23/weathers.json"))
args = ap.parse_args()
source = (root / "tools/wind/compile.py").read_text()
scope = {}
exec("import pathlib, shutil\n" + source[source.index("def gather("):source.index("def compile(")], scope)
vs = subprocess.run([r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    lines = []
    if pathlib.Path(args.weathers).exists():
        for w in json.loads(pathlib.Path(args.weathers).read_text()):
            flags = w["flags"]
            line = [(w["name"] or w["id"]).replace(" ", "_"), int("Cloudy" in flags), int("Rain" in flags), int("Snow" in flags)]
            for h in range(4):
                night = int(h == 3)
                line += [w["fogNear"][night], w["fogFar"][night], w["fogPower"][night], w["fogMax"][night]]
                for colour in ("near", "far", "horizon", "skyLower", "sunlight", "ambient"):
                    line += [f"{c / 255:.6f}" for c in w[colour][h]]
            lines.append(" ".join(map(str, line)))
    (tmp / "weathers.txt").write_text("\n".join(lines))

    def run(name, more, *words):
        build = tmp / "build.cmd"
        build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX {more} "{root}\\tools\\look\\{name}.cpp" /Fe:"{tmp}\\{name}.exe" /Fo:"{tmp}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
        r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("\n".join((r.stdout + r.stderr).splitlines()[:25]))
        if "warning" in r.stdout:
            print("\n".join(l for l in r.stdout.splitlines() if "warning" in l))
        return subprocess.run([str(tmp / f"{name}.exe"), str(shaders), *words]).returncode

    failed = run("look-test", "", str(tmp / "weathers.txt"))
    libraries = [root / "bin/ffx_sdk" / f"ffx_{name}_x64.lib" for name in ("backend_dx11", "fsr3", "fsr3upscaler", "frameinterpolation", "opticalflow")]
    if all(library.exists() for library in libraries):
        more = f'/MD /external:W0 /external:I "{root}\\extern\\FidelityFX-SDK\\sdk\\include" ' + " ".join(f'"{library}"' for library in libraries)
        failed |= run("fsr-test", more)
    else:
        print("not run: fsr-test (build the DLL once, it makes FSR's libraries)")
    sys.exit(failed)
