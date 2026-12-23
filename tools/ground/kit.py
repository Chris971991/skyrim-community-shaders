"""Dovakarn: builds the tools beside it and gathers the shaders they run (with a counter in Ground.hlsli's reads)."""
import pathlib, shutil, subprocess, sys

root = pathlib.Path(__file__).resolve().parents[2]
_scope = {}
_source = (root / "tools/wind/compile.py").read_text()
exec("import pathlib, shutil\n" + _source[_source.index("def gather("):_source.index("def compile(")], _scope)

def shaders(dest, faults=()):
    """All shaders in one folder. faults: (file, old text, new text)."""
    top = _scope["gather"](root, dest)
    shutil.copy(root / "tools/ground/scene.hlsl", top / "scene.hlsl")
    count = [("Ground/Ground.hlsli", "\t\tfloat h = tex.SampleLevel(SampTerrainParallaxSampler, uv + r.offsets.offset1, r.lod).x;\n", "\t\tg_samples++;\n\t\tfloat h = tex.SampleLevel(SampTerrainParallaxSampler, uv + r.offsets.offset1, r.lod).x;\n"),
             ("Ground/Ground.hlsli", "\t\t[branch] if (r.tap < 1.0)\n", "\t\tif (r.tap < 1.0)\n\t\t\tg_samples++;\n\t\t[branch] if (r.tap < 1.0)\n")]
    for file, old, new in [*faults, *count]:
        text = (top / file).read_text(encoding="utf-8").replace("\r\n", "\n")
        if text.count(old) != 1:
            sys.exit(f"FAIL {file} has {text.count(old)} places like {old!r}")
        (top / file).write_text(text.replace(old, new), encoding="utf-8")
    return top

def mip_bias_at():
    """Where SharedData::MipBias lies in its buffer, in floats: asked of the compiler."""
    import tempfile
    fxc = str(sorted(pathlib.Path(r"C:/Program Files (x86)/Windows Kits/10/bin").glob("*/x64/fxc.exe"))[-1])
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "a.hlsl").write_text('#include "Common/SharedData.hlsli"\nfloat4 main() : SV_Target { return SharedData::MipBias; }\n')
        top = _scope["gather"](root, tmp / "s")
        out = subprocess.run([fxc, "/nologo", "/T", "ps_5_0", "/D", "PSHADER", "/I", str(top), str(tmp / "a.hlsl")], capture_output=True, text=True).stdout
    line = next(l for l in out.splitlines() if "MipBias;" in l)
    return int(line.split("Offset:")[1].split()[0]) // 4

def build(name, work):
    work = pathlib.Path(work)
    work.mkdir(parents=True, exist_ok=True)
    made = work / f"{name}.exe"
    parts = [root / "tools/ground" / f"{name}.cpp", root / "tools/ground/scene.h", root / "tools/look/gpu.h", root / "src/Dovakarn/GroundDepthRules.h"]
    if made.exists() and made.stat().st_mtime > max(p.stat().st_mtime for p in parts):
        return made
    vs = subprocess.run([r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
    cmd = work / "build.cmd"
    cmd.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX /DMIP_BIAS_AT={mip_bias_at()} "{parts[0]}" /Fe:"{made}" /Fo:"{work}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
    r = subprocess.run(["cmd", "/c", str(cmd)], capture_output=True, text=True)
    if r.returncode:
        sys.exit("\n".join((r.stdout + r.stderr).splitlines()[:25]))
    if "warning" in r.stdout:
        print("\n".join(l for l in r.stdout.splitlines() if "warning" in l))
    return made
