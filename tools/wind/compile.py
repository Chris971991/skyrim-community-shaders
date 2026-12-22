# Dovakarn: compiles every shader permutation the Wind feature touches, with and without WIND, the way the plugin does
# (/O3, strict), and checks that a build without WIND still gives exactly the shader of a given commit.
#   python tools/wind/compile.py [--base <commit>] [--only grass|trees]
#   python tools/wind/compile.py --cache <a game's Data/ShaderCache>
# compiles exactly what that player's game compiles at the first start with the wind on, one after the other, and says how long.
# Prints the instruction count of each vertex shader, off and on.
import argparse, itertools, pathlib, re, shutil, subprocess, sys, tempfile, concurrent.futures as cf

root = pathlib.Path(__file__).resolve().parents[2]
kits = sorted(pathlib.Path(r"C:/Program Files (x86)/Windows Kits/10/bin").glob("*/x64/fxc.exe"))
FXC = str(kits[-1])

ap = argparse.ArgumentParser()
ap.add_argument("--base", help="commit whose shaders the WIND-less builds must equal")
ap.add_argument("--only", choices=["grass", "trees"])
ap.add_argument("--cache", help="a game's Data/ShaderCache")
args = ap.parse_args()

def gather(top, dest):  # one Shaders folder, as the game has it
    keep = lambda folder, names: [n for n in names if not (pathlib.Path(folder) / n).is_dir() and not n.endswith((".hlsl", ".hlsli"))]
    for d in [top / "package/Shaders"] + sorted(p for p in (top / "features").glob("*/Shaders") if p.is_dir()):
        shutil.copytree(d, dest, dirs_exist_ok=True, ignore=keep)
    return dest

def compile(top, file, profile, defines, out):
    cmd = [FXC, "/nologo", "/T", profile, "/E", "main", "/O3", "/Ges", "/Fo", str(out), "/Fc", str(out) + ".asm"]
    for d in defines:
        cmd += ["/D", d]
    cmd += ["/I", str(top), str(top / file)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    text = r.stdout + r.stderr
    warnings = [l for l in text.splitlines() if "warning" in l and "Wind.hlsli" in l]
    if r.returncode:
        return None, text, warnings
    asm = pathlib.Path(str(out) + ".asm").read_text()
    m = re.search(r"Approximately (\d+) instruction", asm)
    return int(m.group(1)), asm, warnings

def body(asm):  # the code itself, without the comment header
    return "\n".join(l for l in asm.splitlines() if not l.startswith("//"))

def text_only(top, file, defines):  # what is left after the preprocessor
    out = top.parent / "text.i"
    out.unlink(missing_ok=True)
    cmd = [FXC, "/nologo", "/P", str(out), "/I", str(top)]
    for d in defines:
        cmd += ["/D", d]
    subprocess.run(cmd + [str(top / file)], capture_output=True)
    text = out.read_text(encoding="utf-8", errors="replace") if out.exists() else ""
    return [l for l in text.splitlines() if l.strip() and not l.startswith("#line")]

jobs = []
def add(group, file, stage, combos, extra):
    for combo in combos:
        jobs.append((group, file, stage, [*extra, *combo]))

def powerset(items):
    return [c for n in range(len(items) + 1) for c in itertools.combinations(items, n)]

# What the features served to players add to every shader of a type
PS_FEATURES = ["SCREEN_SPACE_SHADOWS", "LIGHT_LIMIT_FIX", "SKYLIGHTING", "DYNAMIC_CUBEMAPS", "SSGI", "WETNESS_EFFECTS"]
if args.only != "trees":
    grass = powerset(["RENDER_DEPTH", "DO_ALPHA_TEST", "GRASS_LIGHTING", "GRASS_COLLISION"])
    add("grass", "RunGrass.hlsl", "vs", grass, ["VSHADER"])
    add("grass", "RunGrass.hlsl", "ps", [c for c in grass if "GRASS_COLLISION" in c], ["PSHADER", *PS_FEATURES])
if args.only != "grass":
    tree = ["TREE_ANIM"]
    add("trees", "Lighting.hlsl", "vs", powerset(["DEFERRED", "VC", "SKINNED", "TRUE_PBR"]), ["VSHADER", *tree])
    add("trees", "Utility.hlsl", "vs", [("RENDER_DEPTH",), ("RENDER_DEPTH", "ALPHA_TEST", "TEXTURE"), ("RENDER_SHADOWMAP",),
        ("RENDER_SHADOWMAP", "ALPHA_TEST", "TEXTURE"), ("RENDER_SHADOWMAP", "RENDER_SHADOWMAP_CLAMPED"),
        ("RENDER_SHADOWMAP", "RENDER_SHADOWMAP_PB"), ("RENDER_DEPTH", "SKINNED"), ("RENDER_SHADOWMAP", "SKINNED"),
        ("RENDER_SHADOWMAP", "SKINNED", "ALPHA_TEST", "TEXTURE"), ("RENDER_NORMAL", "TEXTURE")], ["VSHADER", "VC", "NORMALS", *tree])

if args.cache:  # descriptor to defines as src/ShaderCache.cpp has it, for the shaders Wind::ChangesShader names
    import time
    def drawn(shader):
        return sorted({int(f.name[:-4].split("-")[0], 16) for f in (pathlib.Path(args.cache) / shader).glob("*.vso")})
    todo = [("RunGrass", d, (["RENDER_DEPTH"] if d & 15 == 8 else []) + (["DO_ALPHA_TEST"] if d & 0x10000 else []) + ["GRASS_LIGHTING", "GRASS_COLLISION"]) for d in drawn("RunGrass")]
    todo += [("Lighting", d, ["TREE_ANIM", "VC"] + (["SKINNED"] if d & 2 else [])) for d in drawn("Lighting") if d >> 24 & 63 == 12]
    bits = {0: "VC", 1: "TEXTURE", 2: "SKINNED", 3: "NORMALS", 7: "ALPHA_TEST", 8: "LOD_LANDSCAPE", 9: "RENDER_NORMAL", 10: "RENDER_NORMAL_FALLOFF",
            11: "RENDER_NORMAL_CLAMP", 12: "RENDER_NORMAL_CLEAR", 13: "RENDER_DEPTH", 14: "RENDER_SHADOWMAP", 15: "RENDER_SHADOWMAP_CLAMPED", 16: "RENDER_SHADOWMAP_PB",
            20: "GRAYSCALE_MASK", 21: "RENDER_SHADOWMASK", 22: "RENDER_SHADOWMASKSPOT", 23: "RENDER_SHADOWMASKPB", 24: "RENDER_SHADOWMASKDPB", 25: "RENDER_BASE_TEXTURE",
            26: "TREE_ANIM", 27: "LOD_OBJECT", 28: "LOCALMAP_FOGOFWAR"}
    for d in drawn("Utility"):
        if d >> 26 & 1:
            mask = d & 0x1E00000
            defines = [n for bit, n in bits.items() if d >> bit & 1 and not (bit == 8 and mask) and not (bit == 16 and not d >> 14 & 1)]
            if d >> 16 & 1 and not d >> 14 & 1:
                defines.append("ADDITIONAL_ALPHA_MASK")
            todo.append(("Utility", d, defines + (["SHADOWFILTER=" + str(min(d >> 17 & 7, 4))] if mask else []) + ["SHADOWSPLITCOUNT=3"]))
    every = sum(1 for f in pathlib.Path(args.cache).rglob("*.?so"))
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        ours, bad, blowing, start = gather(root, tmp / "ours"), 0, 0, time.time()
        for shader, d, defines in todo:
            count, text, _ = compile(ours, shader + ".hlsl", "vs_5_0", ["VSHADER", *defines, "WIND"], tmp / "one")
            blowing += count is not None and "CB13" in text
            if count is None:
                bad += 1
                print(f"FAIL {shader} {d:X} {' '.join(defines)}\n{text[:600]}")
        print(f"{len(todo)} of that game's {every} shaders are compiled for the wind ({', '.join(s + ' ' + str(sum(x[0] == s for x in todo)) for s in ('RunGrass', 'Lighting', 'Utility'))}), "
              f"{blowing} of them with it in, {bad} failed; {time.time() - start:.1f} s one after the other")
    sys.exit(1 if bad else 0)

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    ours = gather(root, tmp / "ours")
    base = None
    if args.base:
        base = tmp / "commit"
        base.mkdir()
        tar = subprocess.run(["git", "-C", str(root), "archive", args.base, "package/Shaders", "features"], capture_output=True, check=True).stdout
        subprocess.run(["tar", "-x", "-C", str(base)], input=tar, check=True)
        base = gather(base, tmp / "base")

    def run(i):
        group, file, stage, defines = jobs[i]
        profile = stage + "_5_0"
        off = compile(ours, file, profile, defines, tmp / f"{i}-off")
        on = compile(ours, file, profile, [*defines, "WIND"], tmp / f"{i}-on")
        was = compile(base, file, profile, defines, tmp / f"{i}-was") if base else None
        return i, off, on, was

    failed = 0
    with cf.ThreadPoolExecutor(6) as pool:
        for i, off, on, was in pool.map(run, range(len(jobs))):
            group, file, stage, defines = jobs[i]
            name = f"{file[:-5]} {stage} {' '.join(defines[1:])}"
            problems = []
            for label, r in (("off", off), ("on", on), ("base", was)):
                if r and r[0] is None:
                    problems.append(f"{label} does not compile:\n{r[1][:700]}")
            if off[0] is not None and on[0] is not None and stage == "ps" and body(off[1]) != body(on[1]):
                problems.append("the pixel shader changes with WIND")
            if off[0] is not None and on[0] is not None and stage == "vs" and "dcl_constantbuffer CB13" in off[1]:
                problems.append("WIND's buffer is used without WIND")
            if was and off[0] is not None and was[0] is not None and body(off[1]) != body(was[1]):
                problems.append(f"without WIND it differs from {args.base}")
            if on[2]:
                problems.append("warnings: " + " | ".join(sorted(set(on[2]))[:4]))
            if problems:
                failed += 1
            print(f"{'FAIL' if problems else 'ok  '} {name}: {off[0]} -> {on[0]} instructions" + "".join("\n     " + p for p in problems))
    # Wind is only ever in leaves (TREE_ANIM) and grass: every other lit or depth shader reads the same text with it
    for file, combos in {"Lighting.hlsl": [("VSHADER",), ("VSHADER", "VC", "LANDSCAPE"), ("VSHADER", "SKINNED"), ("PSHADER", "TREE_ANIM", "DEFERRED"), ("PSHADER", "DEFERRED")],
                         "Utility.hlsl": [("VSHADER", "RENDER_DEPTH"), ("VSHADER", "RENDER_SHADOWMAP", "NORMALS", "VC"), ("PSHADER", "RENDER_DEPTH", "ALPHA_TEST", "TEXTURE", "TREE_ANIM", "VC", "NORMALS")]}.items():
        if args.only == "grass":
            break
        for combo in combos:
            a, b = text_only(ours, file, combo), text_only(ours, file, [*combo, "WIND"])
            good = a == b and len(a) > 50
            failed += not good
            print(f"{'ok  ' if good else 'FAIL'} {file[:-5]} {' '.join(combo)}: {'the same' if good else 'not the same'} with WIND ({len(a)} lines)")
    print(f"{len(jobs)} permutations, {failed} failed")
    sys.exit(1 if failed else 0)
