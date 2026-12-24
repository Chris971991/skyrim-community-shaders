# Dovakarn: builds and runs tools/wind/cloth-test.cpp (how hard gusts push cloth) and carry-test.cpp (cloth comes along with somebody who is
# put down elsewhere) without the game. Needs Visual Studio's C++ tools.
#   python tools/wind/cloth-test.py
import pathlib, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
vs = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()

failed = 0
with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    for name in ("cloth-test", "carry-test"):
        build = tmp / "build.cmd"
        build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /std:c++20 /O2 /EHsc /W4 /WX /DNOMINMAX /DBT_USE_SSE_IN_API '
                         f'/external:W0 /external:I "{root}\\extern\\bullet3-headers" '
                         f'"{root}\\tools\\wind\\{name}.cpp" /Fe:"{tmp}\\{name}.exe" /Fo:"{tmp}\\\\"\r\n')
        r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout + r.stderr)
        failed |= subprocess.run([str(tmp / f"{name}.exe")]).returncode
sys.exit(failed)
