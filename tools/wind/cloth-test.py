# Dovakarn: builds and runs tools/wind/cloth-test.cpp (how hard gusts push cloth) without the game. Needs Visual Studio's C++ tools.
#   python tools/wind/cloth-test.py
import pathlib, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
vs = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    build = tmp / "build.cmd"
    build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /std:c++20 /O2 /EHsc /W4 /WX /DNOMINMAX '
                     f'"{root}\\tools\\wind\\cloth-test.cpp" /Fe:"{tmp}\\cloth-test.exe" /Fo:"{tmp}\\\\"\r\n')
    r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    sys.exit(subprocess.run([str(tmp / "cloth-test.exe")]).returncode)
