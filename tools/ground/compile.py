# Dovakarn: compiles the land's pixel shaders with the relief in them, the way the plugin does, out of what a player's game really holds.
#   python tools/ground/compile.py --cache <a game's Data/ShaderCache> --base <commit before it> [--jobs 6]
# The cache is only read. For each: does it compile without a warning of ours, is the relief in it, what it costs in instructions, and is it
# without GROUND the very shader of the commit given. And with GROUND on a shader that is not land: the same shader as without.
import argparse, concurrent.futures as cf, pathlib, re, subprocess, sys, tempfile

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--cache", default="C:/Dovakarn/Game/Data/ShaderCache")
ap.add_argument("--base", required=True)
ap.add_argument("--jobs", type=int, default=6)
args = ap.parse_args()
source = (root / "tools/wind/compile.py").read_text()
scope = {"pathlib": pathlib, "re": re, "subprocess": subprocess, "shutil": __import__("shutil"), "root": root}
kits = sorted(pathlib.Path(r"C:/Program Files (x86)/Windows Kits/10/bin").glob("*/x64/fxc.exe"))
scope["FXC"] = str(kits[-1])
exec(source[source.index("def gather("):source.index("jobs = []")], scope)
gather, compile_, body = scope["gather"], scope["compile"], scope["body"]

served = ["DYNAMIC_CUBEMAPS", "CLOUD_SHADOWS", "LIGHT_LIMIT_FIX", "ISL", "LOD_BLENDING", "WETNESS_EFFECTS", "TERRAIN_BLENDING", "TERRAIN_SHADOWS", "UNIFIED_WATER", "SKYLIGHTING",
          "IBL", "SSS", "EXTENDED_MATERIALS", "EXTENDED_TRANSLUCENCY", "SCREEN_SPACE_SHADOWS", "CS_HAIR", "TERRAIN_VARIATION", "WATER_EFFECTS"]
bits = {0: "VC", 1: "SKINNED", 2: "MODELSPACENORMALS", 4: "DEFERRED", 9: "SPECULAR", 10: "SOFT_LIGHTING", 11: "RIM_LIGHTING", 12: "BACK_LIGHTING", 13: "SHADOW_DIR", 14: "DEFSHADOW",
        15: "PROJECTED_UV", 16: "ANISO_LIGHTING", 17: "AMBIENT_SPECULAR", 18: "WORLD_MAP", 20: "DO_ALPHA_TEST", 21: "SNOW", 22: "CHARACTER_LIGHT", 23: "ADDITIONAL_ALPHA_MASK"}
kinds = {0: [], 8: ["MULTI_TEXTURE", "LANDSCAPE"], 9: ["LODLANDSCAPE", "LOD"], 19: ["MULTI_TEXTURE", "LANDSCAPE", "LOD_LAND_BLEND"]}  # the game's own names (Ghidra: 108698)

def defines(d):  # the rest of the flags are read while drawing
    return [n for b, n in bits.items() if d >> b & 1] + kinds[d >> 24 & 63]

found = sorted({int(f.name[:-4].split("-")[0], 16) for f in (pathlib.Path(args.cache) / "Lighting").glob("*.pso")})
land = [d for d in found if d >> 24 & 63 in (8, 19)]
other = [d for d in found if d >> 24 & 63 == 9][:2] + [d for d in found if d >> 24 & 63 == 0][:2]
with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    ours, base = gather(root, tmp / "ours"), tmp / "commit"
    base.mkdir()
    tar = subprocess.run(["git", "-C", str(root), "archive", args.base, "package/Shaders", "features"], capture_output=True, check=True).stdout
    subprocess.run(["tar", "-x", "-C", str(base)], input=tar, check=True)
    base = gather(base, tmp / "base")

    def run(d):
        own = ["PSHADER", *defines(d), *served]
        return d, compile_(ours, "Lighting.hlsl", "ps_5_0", [*own, "GROUND"], tmp / f"{d:X}-on"), compile_(ours, "Lighting.hlsl", "ps_5_0", own, tmp / f"{d:X}-off"), \
            compile_(base, "Lighting.hlsl", "ps_5_0", own, tmp / f"{d:X}-was")

    failed = 0
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        for d, on, off, was in pool.map(run, land + other):
            problems = [f"{label} does not compile:\n{r[1][:1500]}" for label, r in (("with the relief", on), ("without", off), ("the commit's", was)) if r[0] is None]
            if not problems:
                if d in land and body(on[1]) == body(off[1]):
                    problems.append("the relief is not in it")
                if d not in land and body(on[1]) != body(off[1]):
                    problems.append("not land, and yet another shader")
                if body(off[1]) != body(was[1]):
                    problems.append(f"without GROUND it differs from {args.base}")
            failed += bool(problems)
            print(f"{'FAIL' if problems else 'ok  '} {'land ' if d in land else 'other'} {d:X}: {was[0]} -> {on[0]} instructions" + "".join("\n     " + p for p in problems), flush=True)
print(f"{len(land)} land shaders are compiled anew by a player with that cache, {failed} failed")
sys.exit(1 if failed or not land else 0)
