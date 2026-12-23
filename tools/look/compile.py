# Dovakarn: compiles every shader the Look feature changes, the way the plugin does, out of what a player's game really holds.
#   python tools/look/compile.py --cache <a game's Data/ShaderCache> [--base <commit>] [--jobs 6]
# The cache is only read. For each: does it compile without a warning of ours, is the look in it, what it costs in instructions, and is it
# without LOOK the very shader of the commit given (default: the one before the look). The last line is what a player's first start compiles.
import argparse, concurrent.futures as cf, pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--cache", default="C:/Dovakarn/Game/Data/ShaderCache")
ap.add_argument("--base", default="7219fb2fb")
ap.add_argument("--jobs", type=int, default=6)
ap.add_argument("--only", default="")
args = ap.parse_args()
source = (root / "tools/wind/compile.py").read_text()
scope = {"pathlib": pathlib, "re": re, "subprocess": subprocess, "shutil": __import__("shutil"), "root": root}
kits = sorted(pathlib.Path(r"C:/Program Files (x86)/Windows Kits/10/bin").glob("*/x64/fxc.exe"))
scope["FXC"] = str(kits[-1])
exec(source[source.index("def gather("):source.index("jobs = []")], scope)
gather, compile_, body = scope["gather"], scope["compile"], scope["body"]

# What the features served to players add (Feature::HasShaderDefine), by shader type
every = ["DYNAMIC_CUBEMAPS", "CLOUD_SHADOWS", "LIGHT_LIMIT_FIX", "ISL", "LOD_BLENDING", "WETNESS_EFFECTS", "TERRAIN_BLENDING", "TERRAIN_SHADOWS",
         "UNIFIED_WATER", "SKYLIGHTING", "IBL", "SSS"]
served = {"Lighting": every + ["EXTENDED_MATERIALS", "EXTENDED_TRANSLUCENCY", "SCREEN_SPACE_SHADOWS", "CS_HAIR", "TERRAIN_VARIATION", "WATER_EFFECTS"],
          "Sky": every, "Effect": every, "RunGrass": every + ["GRASS_LIGHTING", "GRASS_COLLISION", "SCREEN_SPACE_SHADOWS"], "ImageSpace": every}
image = {"ISHDRTonemapBlendCinematic": ("ISHDR", ["BLEND", "CINEMATIC"]), "ISHDRTonemapBlendCinematicFade": ("ISHDR", ["BLEND", "CINEMATIC", "FADE"]),
         "ISSAOCompositeFog": ("ISSAOComposite", ["APPLY_FOG"]), "ISSAOCompositeSAOFog": ("ISSAOComposite", ["APPLY_SAO", "APPLY_FOG"]), "ISTemporalAA": ("ISTemporalAA", [])}
bits = {0: "VC", 1: "SKINNED", 2: "MODELSPACENORMALS", 4: "DEFERRED", 9: "SPECULAR", 10: "SOFT_LIGHTING", 11: "RIM_LIGHTING", 12: "BACK_LIGHTING", 15: "PROJECTED_UV", 18: "WORLD_MAP",
        20: "DO_ALPHA_TEST"}

flags = {0: "VC", 1: "TEXCOORD", 2: "TEXCOORD_INDEX", 3: "SKINNED", 4: "NORMALS", 5: "BINORMAL_TANGENT", 6: "TEXTURE", 7: "INDEXED_TEXTURE", 8: "FALLOFF", 18: "SOFT"}

def changes(kind, d):  # Look::ChangesShader
    if kind == "Effect":
        return d & 0x40151 == 0x40151 and not d & 0xCC1FC08
    if kind == "Sky":
        return d & 255 in (1, 4, 5, 6, 8)
    if kind == "RunGrass":
        return True
    technique = d >> 24 & 63
    if technique == 0:
        return d in (0x100001, 0x100011)
    return technique in (13, 15) and d & 0x8000 and not d & 0x40008

def defines(kind, d):
    if kind == "Effect":
        return [n for b, n in flags.items() if d >> b & 1]
    if kind == "Sky":
        return {1: ["TEX", "DITHER"], 4: ["TEX", "CLOUDS"], 5: ["TEX", "CLOUDS", "TEXLERP"], 6: ["TEX", "CLOUDS", "TEXFADE"], 8: ["DITHER"]}[d & 255] + (["DEFERRED"] if d >> 8 else [])
    if kind == "RunGrass":
        return (["DO_ALPHA_TEST"] if d & 0x10000 else []) + (["RENDER_DEPTH"] if d & 15 == 8 else [])
    return [n for b, n in bits.items() if d >> b & 1] + {0: [], 13: ["LODOBJECTS"], 15: ["LODOBJECTSHD"]}[d >> 24 & 63]

cache, todo, here = pathlib.Path(args.cache), [], 0
here = sum(1 for _ in cache.rglob("*.?so"))
for folder in sorted(p for p in cache.iterdir() if p.is_dir()):
    found = sorted({int(f.name[:-4].split("-")[0], 16) for f in folder.glob("*.pso")})
    if folder.name in image:
        file, own = image[folder.name]
        todo += [(folder.name, file, d, ["PSHADER"] + own + served["ImageSpace"]) for d in found]
    elif folder.name in ("Sky", "RunGrass", "Lighting", "Effect"):
        todo += [(folder.name, folder.name, d, ["PSHADER"] + defines(folder.name, d) + served[folder.name]) for d in found if changes(folder.name, d)]
        if folder.name == "RunGrass":  # both halves of the grass
            todo += [(folder.name, folder.name, d, ["VSHADER"] + defines(folder.name, d) + served[folder.name] + ["WIND"])
                     for d in sorted({int(f.name[:-4].split("-")[0], 16) for f in folder.glob("*.vso")})]
todo = [t for t in todo if args.only in t[0]]

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    ours, base = gather(root, tmp / "ours"), tmp / "commit"
    base.mkdir()
    tar = subprocess.run(["git", "-C", str(root), "archive", args.base, "package/Shaders", "features"], capture_output=True, check=True).stdout
    subprocess.run(["tar", "-x", "-C", str(base)], input=tar, check=True)
    base = gather(base, tmp / "base")

    def run(i):
        name, file, d, own = todo[i]
        model = "vs_5_0" if own[0] == "VSHADER" else "ps_5_0"
        return i, compile_(ours, file + ".hlsl", model, [*own, "LOOK"], tmp / f"{i}-on"), compile_(ours, file + ".hlsl", model, own, tmp / f"{i}-off"), compile_(base, file + ".hlsl", model, own, tmp / f"{i}-was")

    failed = 0
    # The same numbers in a vertex shader, where the wind has the slot of the pixel shaders'
    (ours / "LookVertex.hlsl").write_text('#include "Look/Look.hlsli"\nfloat4 main(float4 at : POSITION) : SV_Position { return at * LookField.x; }\n')
    vertex = compile_(ours, "LookVertex.hlsl", "vs_5_0", ["VSHADER"], tmp / "vertex")
    if vertex[0] is None or "dcl_constantbuffer CB3[14]" not in vertex[1]:
        failed += 1
        print("FAIL the look's numbers do not reach a vertex shader:\n" + vertex[1][:900])
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        for i, on, off, was in pool.map(run, range(len(todo))):
            name, file, d, own = todo[i]
            problems = [f"{label} does not compile:\n{r[1][:900]}" for label, r in (("with the look", on), ("without", off), ("the commit's", was)) if r[0] is None]
            if not problems:
                # (the grass's vertex half and its depth are only named so, for what Shaders/GrassField does to them)
                if "dcl_constantbuffer CB13" not in on[1] and own[0] == "PSHADER" and "RENDER_DEPTH" not in own:
                    problems.append("the look is not in it")
                if "dcl_constantbuffer CB13" in off[1] and own[0] == "PSHADER":
                    problems.append("the look's buffer is used without LOOK")
                if body(off[1]) != body(was[1]):
                    problems.append(f"without LOOK it differs from {args.base}")
            failed += bool(problems)
            print(f"{'FAIL' if problems else 'ok  '} {name}{' vertex' if own[0] == 'VSHADER' else ''} {d:X}: {was[0]} -> {on[0]} instructions" + "".join("\n     " + p for p in problems), flush=True)
kinds = {}
for name, *_ in todo:
    kinds[name if name in ("Sky", "RunGrass", "Lighting", "Effect") else "image"] = kinds.get(name if name in ("Sky", "RunGrass", "Lighting", "Effect") else "image", 0) + 1
print(f"{len(todo)} of that game's {here} shaders are compiled anew for the look ({', '.join(f'{k} {v}' for k, v in kinds.items())}), {failed} failed")
sys.exit(1 if failed or not todo else 0)
