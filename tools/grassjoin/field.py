# Dovakarn (GPL-3.0, 2026-12-23): the real grass round a spot, drawn without the game by field.cpp with the real grass shaders: the
# tufts of a grass cache, the grass models and their textures out of a game folder (read only), the land under them. Says what it
# costs the graphics card and how much of the ground it hides, drawn as the game does and joined and thinned (GrassJoin.h), and
# writes pictures to look at. Needs Visual Studio's C++ tools and Pillow; opens no window. Land and light are not the game's.
#   python tools/grassjoin/field.py --out <folder> [--at x,y] [--heading 172] [--pitch 6] [--wide 95] [--size 3440x1440] [--reach 15000+3000]
#        [--thin 4000:25:100,...]  from : least in 100 : wider in 100, one picture and one line of costs each
import argparse, os, pathlib, struct, subprocess, sys

import numpy as np

root = pathlib.Path(__file__).resolve().parents[2]
work = root.parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("--out", required=True)
ap.add_argument("--cache", default=str(work / "local-tools/grass-cache/out/2026-12-13/veryThick/Data/Grass"))
ap.add_argument("--data", default=r"C:\Games\steamapps\common\Skyrim Special Edition - Dovahzul\Data")
ap.add_argument("--at", default="17000,24500")
ap.add_argument("--heading", type=float, default=172)
ap.add_argument("--pitch", type=float, default=6)
ap.add_argument("--wide", type=float, default=95)
ap.add_argument("--size", default="3440x1440")
ap.add_argument("--reach", default="15000+3000")
ap.add_argument("--thin", default="4000:25:100")
ap.add_argument("--pictures", type=int, default=16, help="so many a picture, each moved a part of a dot, as TAA has them")
args = ap.parse_args()

for folder in (work / "local-tools/looks-distance/far-view", work / "local-tools/lodgen/scripts"):
    sys.path.insert(0, str(folder))
from farview import nif_shapes, norm  # noqa: E402

out = pathlib.Path(args.out)
out.mkdir(parents=True, exist_ok=True)
eye = [float(v) for v in args.at.split(",")]
start, reach = map(float, args.reach.split("+"))
far = start + reach
cell = lambda v: int(v // 4096)
name = lambda n: ("-" if n < 0 else "") + str(abs(n)).rjust(3 if n < 0 else 4, "0")

# ---- the tufts, by type and by the game's shapes of 12 x 12 cells ----
shapes, cells = {}, int(far // 4096) + 1
for cx in range(cell(eye[0]) - cells, cell(eye[0]) + cells + 1):
    for cy in range(cell(eye[1]) - cells, cell(eye[1]) + cells + 1):
        path = pathlib.Path(args.cache) / f"Tamrielx{name(cx)}y{name(cy)}.cgid"
        if not path.exists():
            continue
        b, p = path.read_bytes(), 4
        for _ in range(struct.unpack_from("<I", b, 0)[0]):
            n, = struct.unpack_from("<I", b, p)
            model = b[p + 4:p + 4 + n].split(b"\0")[0].decode()
            p += 4 + n + 11
            groups, = struct.unpack_from("<I", b, p)
            p += 4
            for _ in range(groups):
                box = struct.unpack_from("<6f", b, p)
                _, count, halves = struct.unpack_from("<3I", b, p + 24)
                p += 36
                if count and halves == 16:
                    shapes.setdefault((model.lower(), int(cx / 12), int(cy / 12)), []).append((box, count, b[p:p + count * 32]))
                p += count * halves * 2

# ---- the land: where grass stands, its own height; elsewhere the far shade's map ----
fine = 128
side = int(far * 2 // fine) + 3
x0, y0 = (np.floor((eye[0] - far) / fine)) * fine, (np.floor((eye[1] - far) / fine)) * fine
ground = np.zeros((side, side))
b = open(os.path.join(args.data, r"textures\dovakarn\farshade\Tamriel.128.far"), "rb").read(64 + 8000 * 8000 * 2)
_, mx, my, step, low, high, _, w, h, *_ = struct.unpack_from("<8s6f3I1I2I2I", b)
heights = np.frombuffer(b, "<u2", w * h, 64).reshape(h, w) / 65535 * (high - low) + low
ix = np.clip(((x0 + np.arange(side) * fine - mx) / step).astype(int), 0, w - 1)
iy = np.clip(((y0 + np.arange(side) * fine - my) / step).astype(int), 0, h - 1)
ground = heights[np.ix_(iy, ix)].astype(np.float64)
total, number = np.zeros((side, side)), np.zeros((side, side))
for groups in shapes.values():
    for _, count, data in groups:
        t = np.frombuffer(data, "<f2").reshape(count, 16).astype(np.float64)
        gx, gy = np.rint((t[:, 0] - x0) / fine).astype(int), np.rint((t[:, 1] - y0) / fine).astype(int)
        ok = (gx >= 0) & (gy >= 0) & (gx < side) & (gy < side)
        np.add.at(total, (gy[ok], gx[ok]), t[ok, 2])
        np.add.at(number, (gy[ok], gx[ok]), 1)
ground = np.where(number > 2, total / np.maximum(number, 1), ground)
here = ground[int((eye[1] - y0) / fine), int((eye[0] - x0) / fine)]
eye.append(float(here) + 120)

# ---- models and textures ----
archive = None


def texture(rel):
    path = os.path.join(args.data, rel)
    return open(path, "rb").read() if os.path.isfile(path) else b""


blob = [struct.pack("<8f2I", *eye, args.heading, args.pitch, args.wide, start, reach, *map(int, args.size.split("x")))]
blob.append(struct.pack("<3f1I", x0, y0, fine, side) + ground.astype("<f4").tobytes())
kept, left = [], []
for (model, sx, sy), groups in sorted(shapes.items()):
    path = os.path.join(args.data, "meshes", model)
    if not os.path.isfile(path):
        left.append(model)
        continue
    s = nif_shapes(path)[0]
    raw = np.frombuffer(s["raw"], "u1").reshape(s["nv"], s["stride"])
    at = lambda nibble: (s["desc"] >> nibble & 15) * 4
    take = lambda o, n, t: np.ascontiguousarray(raw[:, o:o + n]).view(t).reshape(s["nv"], -1).astype("<f4")
    v = np.zeros((s["nv"], 14), "<f4")
    v[:, :3], v[:, 3] = take(0, 12, "<f4") * s["scale"], 1
    v[:, 4:6] = take(at(8), 4, "<f2")
    v[:, 6:10] = take(at(16), 4, "u1") / 255
    v[:, 10:14] = take(at(24), 4, "u1") / 255 if s["desc"] >> 44 & 0x20 else 1
    picture = texture(norm(s["tex"][0])) if s["tex"] else b""
    if not picture:
        left.append(model + " (no texture)")
        continue
    blob.append(struct.pack("<fIII I", (s["cut"] or 0) / 255, s["nv"], s["nt"] * 3, len(picture), len(groups)) + model.encode()[-60:].ljust(64, b"\0"))
    blob += [v.tobytes(), s["tri"].astype("<u2").tobytes(), picture]
    for box, count, data in groups:
        blob.append(struct.pack("<6fI", *box, count) + data)
    kept.append((model, len(groups), sum(g[1] for g in groups), s["nt"]))
blob.append(struct.pack("<f", -1))
scene = out / "scene.bin"
scene.write_bytes(b"".join(blob))
print(f"eye {[round(v) for v in eye]}; {len(kept)} shapes, {sum(k[1] for k in kept)} groups, {sum(k[2] for k in kept) / 1e6:.2f} million tufts within {far:.0f}; left out: {sorted(set(left)) or 'nothing'}")

# ---- build and run ----
source = (root / "tools/wind/compile.py").read_text()
scope = {}
exec("import pathlib, shutil\n" + source[source.index("def gather("):source.index("def compile(")], scope)
import shutil  # noqa: E402

shutil.rmtree(out / "Shaders", ignore_errors=True)
shaders = scope["gather"](root, out / "Shaders")
shutil.copyfile(shaders / "RunGrass.hlsl", shaders / "RunGrassJoin.hlsl")
vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
vs = subprocess.run([vswhere, "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
build = out / "build.cmd"
build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /std:c++20 /O2 /EHsc /W4 /DNOMINMAX /I "{root}\\src" "{root}\\tools\\grassjoin\\field.cpp" /Fe:"{out}\\field.exe" /Fo:"{out}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
if r.returncode or "warning" in r.stdout:
    print(r.stdout + r.stderr)
if r.returncode:
    sys.exit(1)
code = subprocess.run([str(out / "field.exe"), str(shaders), str(scene), str(out), str(args.pictures), *args.thin.split(",")]).returncode
from PIL import Image  # noqa: E402

for raw in sorted(out.glob("*.rgb")):
    w, h = map(int, args.size.split("x"))
    Image.frombytes("RGB", (w, h), raw.read_bytes()).save(raw.with_suffix(".png"))
    raw.unlink()
sys.exit(code)
