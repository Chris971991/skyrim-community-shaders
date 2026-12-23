# Dovakarn: today's picture beside ours, made on this PC with the real shaders (look-picture.cpp), out of a screenshot.
#   python tools/look/look-picture.py <plan.json> <out folder> [--set Curve=0.8 ...] [--name <word>] [--snow 0|1]
# The plan says which screenshot, its depth, the Brightness it was taken at, where the camera looks and the weather's own numbers.
# A screenshot has today's tone and haze baked in; both are undone first: by default the filmic curve every player has (Azurite Weathers III.ini;
# weather "filmic": 0 and "white": 1 for the other one, which a game without that file has). What cannot be undone: light burnt to white (guessed, and
# counted), the bloom, and eight bits a colour.
import argparse, json, pathlib, subprocess, sys, tempfile
import numpy as np
from scipy import ndimage
from PIL import Image

root = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument("plan")
ap.add_argument("out")
ap.add_argument("--set", action="append", default=[])
ap.add_argument("--name", default="ours")
ap.add_argument("--snow", type=int, default=1)
ap.add_argument("--grass", type=int, default=0)
ap.add_argument("--land", type=float, default=0)
ap.add_argument("--shade", type=float, default=1)
args = ap.parse_args()
plan = json.loads(pathlib.Path(args.plan).read_text())
out = pathlib.Path(args.out)
out.mkdir(parents=True, exist_ok=True)

source = (root / "tools/wind/compile.py").read_text()
scope = {}
exec("import pathlib, shutil\n" + source[source.index("def gather("):source.index("def compile(")], scope)

def exe():  # built once into the temp folder, and again when a source is newer
    work = pathlib.Path(tempfile.gettempdir()) / "dovakarn-look"
    work.mkdir(exist_ok=True)
    made = work / "look-picture.exe"
    parts = [root / "tools/look/look-picture.cpp", root / "tools/look/gpu.h", root / "src/Dovakarn/LookAir.h"]
    if not made.exists() or made.stat().st_mtime < max(p.stat().st_mtime for p in parts):
        vs = subprocess.run([r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
        build = work / "build.cmd"
        build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX "{parts[0]}" /Fe:"{made}" /Fo:"{work}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
        r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("\n".join((r.stdout + r.stderr).splitlines()[:15]))
    return made

picture = np.asarray(Image.open(plan["picture"]).convert("RGB")).astype(np.float64) / 255
height, width = picture.shape[:2]
distance = np.load(plan["depth"])["units"].astype(np.float64) * plan.get("depthScale", 10)
sky = np.asarray(Image.open(plan["sky"]).convert("L")) > 127
tanX = np.tan(np.radians(plan["wide"]) / 2)
tanY = tanX * height / width
x, y = np.meshgrid((np.arange(width) + 0.5) / width * 2 - 1, 1 - (np.arange(height) + 0.5) / height * 2)
view = distance / np.sqrt(1 + (x * tanX) ** 2 + (y * tanY) ** 2)

luminance = np.array([0.2126, 0.7152, 0.0722])  # Common/Color.hlsli, RGBToLuminance
weather = plan["weather"]
night = not 6 <= plan["hour"] < 20
weather = {"filmic": 1, "white": 1.04, "brightness": 1.0 if night else 1.4, "saturation": 0.74 if night else 0.8, "contrast": 1, **weather}
if weather["contrast"] != 1:
    sys.exit("a contrast other than 1 cannot be undone here")

# DisplayMapping::HuePreservingHejlBurgessDawson of Common/DisplayMapping.hlsli without its bloom, and the way back
XYZ = np.array([[.4124564, .3575761, .1804375], [.2126729, .7151522, .0721750], [.0193339, .1191920, .9503041]])
LMS = np.array([[.3592, .6976, -.0358], [-.1922, 1.1004, .0755], [.0070, .0749, .8434]]) @ XYZ
ICT = np.array([[.5, .5, 0], [1.6137, -3.3234, 1.7097], [4.3780, -4.2455, -.1325]])
PQ_N, PQ_M, C1, C2, C3 = 2610 / 4096 / 4, 2523 / 4096 * 128, 3424 / 4096, 2413 / 4096 * 32, 2392 / 4096 * 32
ramp = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
def to_ictcp(c):
    p = np.maximum(0, c @ LMS.T / 100) ** PQ_N
    return ((C1 + C2 * p) / (1 + C3 * p)) ** PQ_M @ ICT.T
def from_ictcp(i):
    p = np.abs(i @ np.linalg.inv(ICT).T) ** (1 / PQ_M)
    return np.abs(np.maximum(p - C1, 0) / (C2 - C3 * p)) ** (1 / PQ_N) * 100 @ np.linalg.inv(LMS).T
def filmic(c):
    i = to_ictcp(c)
    c = from_ictcp(i * np.concatenate([np.ones_like(i[..., :1]), np.repeat(ramp(1, .3, i[..., :1]) ** 1.3, 2, -1)], -1))
    t = np.maximum(0, c - .004)
    m = to_ictcp(weather["white"] * ((t * 6.2 + .5) * t / (t * (t * 6.2 + 1.7) + .06)) ** 2.2)
    return from_ictcp(np.concatenate([m[..., :1], m[..., 1:] + (i[..., 1:] * m[..., :1] / np.maximum(1e-3, i[..., :1]) - m[..., 1:]) * .3 * ramp(1, .5, i[..., :1])], -1))
def undo_filmic(seen):  # by what grey would need, over and over until the colour fits
    light = np.concatenate([[0], np.geomspace(1e-3, 16, 2000)])
    grey = np.maximum.accumulate(filmic(np.repeat(light[:, None], 3, 1))[:, 1])
    back = lambda c: np.interp(c, grey, light)
    want = back(seen)
    c = np.maximum(want, 1e-4)
    for _ in range(40):
        c = np.clip(c * np.clip((want + 1e-4) / (back(filmic(c)) + 1e-4), 0.5, 2) ** 0.8, 1e-5, 16)
    return c

c = picture ** plan["gamma"]                                   # ToSRGBColor undone
c /= weather["brightness"]                                     # the image space
l = (c @ luminance)[..., None]
c = np.maximum(0, l + (c - l) / weather["saturation"])
if weather["filmic"]:
    c = np.concatenate([undo_filmic(part) for part in np.array_split(c, 16)])
burnt = (picture.min(2) >= 250 / 255) & ~sky
scale = 1 / 1.2                                                # the engine's own, on sky and land alike
f = np.minimum(weather["fogMost"], np.clip((view - weather["fogNear"]) / (weather["fogFar"] - weather["fogNear"]), 0, 1) ** weather["fogPower"])[..., None]
near, far = np.array(weather["fogNearColour"]) / 255, np.array(weather["fogFarColour"]) / 255
land = np.maximum(0, (c / scale - f * (near + (far - near) * f)) / np.maximum(1 - f, 0.02)) * (f < 0.98)
if burnt.any():  # how bright it was nobody can read any more: what the neighbours that did not burn say, a fifth on top
    land[burnt] = np.minimum(land[burnt] * 1.2, 1.4)
today = np.where(sky[..., None], c, land)

mine = today.copy()
if args.land:  # what is left of the light on the land, sun and sky's light taken together: a preview, a screenshot does not say which is which
    lum = (mine @ luminance)[..., None]  # what is dark stands in the shade, what is bright in the sun
    lit = np.clip((lum - 0.12) / 0.25, 0, 1)
    mine = np.where(sky[..., None], mine, mine * (args.shade + (args.land - args.shade) * lit))
if args.grass:  # near by, what RunGrass.hlsl does to the colour of dry grass, on the screenshot's own colours: a preview, no shader has run
    most, least = np.maximum(picture.max(2), 1e-4), picture.min(2)
    step = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
    warm = step(1.03, 1.2, picture[..., 0] / np.maximum(picture[..., 2], 1e-4)) * step(0.9, 1.0, picture[..., 0] / np.maximum(picture[..., 1], 1e-4))
    colour = step(0.15, 0.35, (most - least) / most) * step(0.3, 0.5, most)  # not the rocks
    paper = (picture.min(2) > 0.9) & (not plan.get("snowNear"))  # burnt: a plume
    warm, colour = np.where(paper, 1, warm), np.where(paper, 1, colour)
    pale = step(0.45, 0.75, most) * step(0.5, 0.75, least / most)
    blade = (0.95 * (1 - pale[..., None]) + 0.72 * pale[..., None]) / np.array(plan.get("grassHas", [1, 1, 1]))
    where = (warm * np.maximum(colour, pale) * (distance < 14000) * ~sky)[..., None]
    lit = mine * (1 + (blade - 1) * where)
    over = np.maximum(0, lit.max(2, keepdims=True) - 0.7) * where
    mine = lit * (1 - over * (1 - 1 / (1 + over)) / np.maximum(lit.max(2, keepdims=True), 1e-4))
if args.snow and plan.get("rockSnow"):  # far rock snow in the colour of the snow on the ground (the plugin's part, not the shader's)
    s = plan["rockSnow"]
    grey = 1 - (picture.max(2) - picture.min(2)) / np.maximum(picture.max(2), 1e-3)
    bright = np.clip((picture @ luminance * 255 - s["from"]) / (s["to"] - s["from"]), 0, 1)
    mask = (bright * np.clip((grey - 0.82) / 0.08, 0, 1) * (distance > s["beyond"]) * ~sky)
    mask = ndimage.gaussian_filter(np.maximum(mask, ndimage.grey_closing(mask, 5)), 1.2)[..., None]
    mine = mine * (1 - mask) + mine * np.array(s["times"]) * mask

settings = {"width": [width], "height": [height], "tanX": [tanX], "tanY": [tanY], "gamma": [plan.get("show", 1.0)], "yaw": [plan["yaw"]], "pitch": [plan.get("pitch", 0)],
            "hour": [plan["hour"]], "sun": plan["sun"], "cameraHeight": [plan.get("cameraHeight", 0)]}
for k, v in weather.items():
    settings[k] = [e / 255 for e in v] if isinstance(v, list) else [v]
for pair in args.set:
    k, v = pair.split("=")
    settings[k] = [float(v)]

def finish(raw, path):
    a = np.frombuffer(raw.read_bytes(), np.float32).reshape(height, width, 4)[..., :3]
    a = (np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)
    Image.fromarray(a).save(path)
    return a

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    (tmp / "settings.txt").write_text("\n".join(k + " " + " ".join(f"{e:.8g}" for e in v) for k, v in settings.items()))
    np.maximum(view, 16).astype(np.float32).tofile(tmp / "depth.raw")
    shown = []
    for name, scene, take in (("today", today, "today"), (args.name, mine, "ours")):
        np.concatenate([scene, sky[..., None].astype(np.float64)], 2).astype(np.float32).tofile(tmp / "scene.raw")
        r = subprocess.run([str(exe()), str(shaders), str(tmp / "scene.raw"), str(tmp / "depth.raw"), str(tmp / "settings.txt"), str(tmp / "today.raw"), str(tmp / "ours.raw")], capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout + r.stderr)
        shown.append(finish(tmp / f"{take}.raw", out / f"{plan['name']}-{name}.png"))
    print(r.stdout.strip())

def row(name, a, where=None):
    v = (a @ luminance)[where] if where is not None else (a @ luminance).ravel()
    p = a.reshape(-1, 3) if where is None else a[where]
    sat = (p.max(1) - p.min(1)) / np.maximum(p.max(1), 1)
    print(f"{name:34} 1/5/50/95/99%: " + " ".join(f"{q:4.0f}" for q in np.percentile(v, [1, 5, 50, 95, 99])) + f"   spread {v.std():5.1f}   colour {sat.mean():.2f}   white {100 * (p.min(1) >= 250).mean():5.2f}%   any 255 {100 * (p.max(1) >= 255).mean():5.2f}%")

if plan.get("show", 1.0) == plan["gamma"]:  # the undoing undone must give the screenshot back
    print("undone and done again, off by", np.abs(shown[0].astype(int) - np.round(picture * 255)).mean().round(2), "of 255 on average")
bands = {"whole": None, "near ground (under 6,000)": ~sky & (distance < 6000), "6,000 to 12,000": ~sky & (distance >= 6000) & (distance <= 12000), "far (past 20,000)": ~sky & (distance > 20000), "sky": sky}
for name, where in bands.items():
    if where is None or where.sum() > 500:
        for label, a in zip(("today", args.name), shown):
            row(f"{name}: {label}", a, where)
print(f"burnt to white in the screenshot: {100 * burnt.sum() / max((~sky).sum(), 1):.2f}% of the land, {100 * (burnt & (distance > 20000)).sum() / max((~sky & (distance > 20000)).sum(), 1):.1f}% of what is far")
