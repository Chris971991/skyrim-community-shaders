# Dovakarn: pictures of the light round the sun with no game: our distant views and our skies as the game draws them (local-tools/looks-distance/
# far-view, local-tools/sky), Skyrim's own sun and glare by the engine's own numbers, and over them the real last shaders (sunlight-picture.cpp).
#   python tools/sunlight/sunlight-picture.py <out folder> [scene ...] [--size 3440x1440] [--set SunRays=0.5 ...] [--name word] [--land]
# --land: only draw the land (on the graphics card, with the far-view tool) and keep it for later. Each scene of scenes.json gives <scene>-off.jpg,
# <scene>-on.jpg and <scene>-part.jpg (only what is added), and says how much brighter the whole picture is.
import argparse, json, pathlib, subprocess, sys, tempfile
import numpy as np
from PIL import Image

root = pathlib.Path(__file__).resolve().parents[2]
tools = root.parents[2] / "local-tools"
ap = argparse.ArgumentParser()
ap.add_argument("out")
ap.add_argument("scene", nargs="*")
ap.add_argument("--size", default="1720x720")
ap.add_argument("--wide", type=float, default=0, help="the picture's width in degrees (default: 80 for 16:9 as Skyrim has it, and as high for wider ones)")
ap.add_argument("--set", action="append", default=[])
ap.add_argument("--name", default="on")
ap.add_argument("--land", action="store_true")
ap.add_argument("--models", default="C:/tools/lodgen/out/epic-first;+today")
ap.add_argument("--keep", default=str(pathlib.Path(tempfile.gettempdir()) / "dova-sunlight"))
args = ap.parse_args()
scenes = json.loads((pathlib.Path(__file__).parent / "scenes.json").read_text())
wanted = args.scene or list(scenes)
width, height = map(int, args.size.split("x"))
# Skyrim's 80 degrees are for 16:9; a wider screen sees more at the sides (Hor+), as Chris's pictures do
high = np.tan(np.radians(80) / 2) / (16 / 9)
wide = args.wide or 2 * np.degrees(np.arctan(high * width / height))
out, keep = pathlib.Path(args.out), pathlib.Path(args.keep)
out.mkdir(parents=True, exist_ok=True)
keep.mkdir(parents=True, exist_ok=True)

sys.path.insert(0, str(tools / "sky"))
import view, weathers  # noqa: E402
from clouds import camera  # noqa: E402

records = {w["name"]: w for w in json.loads((tools / "research/distance-2026-12-23/weathers.json").read_text())}
SKY_LIGHT = [[96, 112, 140], [154, 176, 207], [92, 92, 120], [40, 55, 95]]
GLARE = [[53, 22, 0], [130, 101, 0], [53, 22, 0], [0, 0, 0]]  # SkyrimClear's sun glare colour


def shares(hour):
    """How much of sunrise, day, sunset and night. The game's own picture of 18:00 (second-start/016) holds 85 parts of day in 100, not the 50 of
    a straight line from 17 to 19: so the day goes late and quickly, and comes the same way."""
    late = lambda t: 2 * (min(max(t, 0), 2) / 2) ** 2.7
    if 17 < hour < 19:
        hour = 17 + late(hour - 17)
    elif 7 < hour < 9:
        hour = 9 - late(9 - hour)
    return view.hour_shares(hour)


def at(hour, four):
    return view.at(four, shares(hour)) / 255


def land_file(name):
    return keep / f"{name}-{width}x{height}-{wide:.0f}.npz"


def draw_land(name, s):
    sys.path.insert(0, str(tools / "looks-distance/far-view"))
    import farview as fv
    draw_land.scene = getattr(draw_land, "scene", None) or fv.Scene(args.models)
    scene, w, hour = draw_land.scene, records.get(s["weather"], records["SkyrimClear"]), s["hour"]
    sun = view.sun_at(hour) if hour < 19.4 else np.array([0.3, -0.5, 0.8])
    # the sky's light on the land goes with the weather's own; the numbers of the tool are for noon
    share = np.array(at(hour, w["ambient"])) / (np.array(w["ambient"][1]) / 255)
    noon = {k: tuple(np.array(fv.NOON[k]) * share) for k in ("ambXP", "ambXM", "ambYP", "ambYM", "ambZP", "ambZM")}
    weather = dict(noon, sun=tuple(at(hour, w["sunlight"]) * 255), sunDir=tuple(map(float, sun)))
    eye = s["eye"] if len(s["eye"]) > 2 else [*s["eye"], scene.ground(*s["eye"]) + s.get("up", 130)]
    r = scene.render(eye, s["heading"], s["pitch"], wide, (width, height), "epic", weather, 2)
    ss = r["ss"]
    c = r["raw"][..., :3].reshape(height, ss, width, ss, 3).mean((1, 3))
    away, _ = fv.depth(r)
    np.savez_compressed(land_file(name), light=c.astype("f2"), away=away.astype("f4"), eye=np.array(eye))
    print(f"{name}: land drawn from {[round(x) for x in eye]}")


if args.land:
    for name in wanted:
        draw_land(name, scenes[name])
    sys.exit()

source = (root / "tools/wind/compile.py").read_text()
scope = {}
exec("import pathlib, shutil\n" + source[source.index("def gather("):source.index("def compile(")], scope)
textures = {}


def exe():
    made = keep / "sunlight-picture.exe"
    parts = [pathlib.Path(__file__).with_name("sunlight-picture.cpp"), pathlib.Path(__file__).with_name("sun-gpu.h"), root / "tools/look/gpu.h", root / "src/Dovakarn/LookAir.h", root / "src/Dovakarn/SunlightMath.h"]
    if not made.exists() or made.stat().st_mtime < max(p.stat().st_mtime for p in parts):
        vs = subprocess.run([r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe", "-latest", "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
        build = keep / "build.cmd"
        build.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX "{parts[0]}" /Fe:"{made}" /Fo:"{keep}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
        r = subprocess.run(["cmd", "/c", str(build)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("\n".join((r.stdout + r.stderr).splitlines()[:25]))
    return made


def skies(rays, w, kind, hour, sun, moon, glare_left):
    """The sky as the engine draws it: its air, its sun and glare (two pictures standing 280 to 400 units off), the moon, then our clouds. What the
    clouds hide comes along: Community Shaders keeps just that in a cube round the camera."""
    k, share = weathers.KINDS[kind], shares(hour)
    el = np.degrees(np.arcsin(np.clip(rays[..., 2], -1, 1)))
    part = [np.interp(el, view.AIR[:, 0], view.AIR[:, i]) / 255 for i in (1, 2, 3)]
    c = sum(part[i][..., None] * view.at([x or [8, 8, 12] for x in k["sky"][n]], share) / 255 for i, n in enumerate(("Horizon", "Lower", "Upper"))) * view.SCALE
    if sun[2] > -0.15:
        z = np.clip(rays @ sun, 1e-3, 1)
        tangent = np.sqrt(1 - z * z) / z * (280 + 120 * max(sun[2], 0))
        tangent = np.where(rays @ sun > 0.02, tangent, 1e6)
        disc = np.interp(tangent / 425, [0, .03, .07, .12, .17, .25], [.97, .97, .59, .28, .09, 0])[..., None]
        r = tangent / 600
        veil = np.interp(r, [0, .09, .12, .17, .25, .35, .5], [.78, .65, .5, .32, .15, .05, 0])[..., None]
        tint = np.stack([np.interp(r, [0, .25], [a, b]) / 255 for a, b in ((200, 171), (202, 131), (200, 107))], -1)
        c = c + veil * tint * at(hour, GLARE) * (max(at(hour, w["sun"])) > 0.2) * 2 * 0.549 * view.SCALE * glare_left
        # the disc covers the glare: with the glare over it the middle would be orange, and the game's own picture (016) shows cream
        c = c * (1 - disc * bool(max(at(hour, w["sun"])) > 0.02)) + at(hour, w["sun"]) * view.SCALE * disc
    if moon is not None:
        d = np.degrees(np.arccos(np.clip(rays @ moon, -1, 1)))
        c = c + (np.clip((2.6 - d) / 0.12, 0, 1) * 0.55)[..., None] * np.array([.75, .78, .82])
    hidden = np.zeros(rays.shape[:-1] + (1,), "f4")
    lit = np.asarray(k.get("lit", weathers.LIT), "f4")
    for layer in ("high", "low"):
        if not k[layer]:
            continue
        name, alphas = k[layer]
        if name not in textures:
            textures[name] = view.load(str(tools / "hd-patches/DovakarnSky/textures/dovakarn/sky"), [name])[name]
        tex, colour = textures[name], view.at(lit, share) / 255
        one = view.sample(tex, rays, s_turn, 0)
        light = view.cloud_light(rays, view.sample(tex, rays, s_turn, 1), view.sample(tex, rays, s_turn, 2), sun, colour, view.at(SKY_LIGHT, share) / 255, moon=(0, -.64, .77) if moon is None else moon)
        h = one[..., 3:] * view.at(alphas, share)
        c = c * (1 - h) + light * view.SCALE * h
        hidden = hidden + (1 - hidden) * h
    return c, hidden[..., 0]


def cube_rays(side):
    a = (np.arange(side) + 0.5) / side * 2 - 1
    x, y = np.meshgrid(a, -a)
    o = np.ones_like(x)
    faces = [(o, y, -x), (-o, y, x), (x, o, -y), (x, -o, y), (x, y, o), (-x, y, -o)]  # Direct3D's +X -X +Y -Y +Z -Z
    r = np.stack([np.stack(f, -1) for f in faces])
    return (r / np.linalg.norm(r, axis=-1, keepdims=True)).astype("f4")


def tree_in_front(light, away, where):
    """A near pine cut out of one of Chris's own pictures (014, 8:00), put before the sun: x and y of its middle, how high (1: the picture)."""
    p = np.asarray(Image.open(tools / "looks-distance/reference/second-start/014-h08, looking 172.jpg").convert("RGB")).astype("f4") / 255
    cut = p[95:640, 1035:1720]
    dark = 1 - np.clip((cut.max(2) - 0.36) / 0.12, 0, 1)
    dark[(cut[..., 2] > cut[..., 0] + 0.05)] *= 0.15  # sky and far mountains between its twigs
    size = (int(cut.shape[1] * where[2] * height / 720 * 0.9), int(cut.shape[0] * where[2] * height / 720 * 0.9))
    c = np.asarray(Image.fromarray((cut * 255).astype("u1")).resize(size, Image.LANCZOS)).astype("f4") / 255
    m = np.asarray(Image.fromarray((dark * 255).astype("u1")).resize(size, Image.LANCZOS)).astype("f4") / 255 > 0.5
    x0, y0 = int(where[0] * width - size[0] / 2), int(where[1] * height - size[1] / 2)
    xa, ya, xb, yb = max(x0, 0), max(y0, 0), min(x0 + size[0], width), min(y0 + size[1], height)
    part, mask = c[ya - y0:yb - y0, xa - x0:xb - x0], m[ya - y0:yb - y0, xa - x0:xb - x0]
    light[ya:yb, xa:xb][mask] = part[mask] ** 1.0 / 1.5
    away[ya:yb, xa:xb][mask] = 900
    return light, away


def finish(folder, name, path):
    a = np.fromfile(folder / name, "f4").reshape(height, width, 4)[..., :3]
    a = np.clip(a, 0, 1)
    if path:
        Image.fromarray((a * 255 + 0.5).astype("u1")).save(path, quality=94)
    return a


lum = np.array([0.2126, 0.7152, 0.0722])
with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    shaders = scope["gather"](root, tmp / "Shaders")
    program = exe()
    for name in wanted:
        s = scenes[name]
        hour, w = s["hour"], records.get(s["weather"], records["SkyrimClear"])
        kind, s_turn = weathers.WEATHERS[s["weather"]], s.get("turn", 0)
        sun = view.sun_at(hour).astype("f8")
        moon = None
        if "moon" in s:
            a, e = np.radians(s["moon"])
            moon = np.array([np.sin(a) * np.cos(e), np.cos(a) * np.cos(e), np.sin(e)])
        rays = camera(width, height, wide, s["heading"], s["pitch"]).astype("f8")
        if land_file(name).exists():
            z = np.load(land_file(name))
            light, away, eye = z["light"].astype("f4").copy(), z["away"].copy(), z["eye"]
        else:
            print(f"{name}: no land yet (--land)")
            light, away, eye = np.zeros((height, width, 3), "f4"), np.zeros((height, width), "f4"), np.array([0, 0, 4000])
        if "tree" in s:
            light, away = tree_in_front(light, away, s["tree"])
        open_ = away <= 0
        tan = np.tan(np.radians(wide) / 2)
        x, y = np.meshgrid((np.arange(width) + 0.5) / width * 2 - 1, 1 - (np.arange(height) + 0.5) / height * 2)
        depth = away / np.sqrt(1 + (x * tan) ** 2 + (y * tan * height / width) ** 2)
        chosen = dict(pair.split("=") for pair in args.set)
        flare = float(chosen.get("SunFlare", 1))
        for file, left in (("before.raw", 1.0), ("after.raw", 1 - 0.75 * min(max(flare, 0), 1))):
            c, _ = skies(rays, w, kind, hour, sun, moon, left)
            np.concatenate([np.where(open_[..., None], c, light), open_[..., None]], 2).astype("f4").tofile(tmp / file)
        np.maximum(depth, 16).astype("f4").tofile(tmp / "depth.raw")
        side = 128
        skies(cube_rays(side).reshape(6 * side, side, 3), w, kind, hour, sun, moon, 1)[1].astype("f4").tofile(tmp / "clouds.raw")
        night = shares(hour)[3]
        fog = lambda k: w[k][0] + (w[k][1] - w[k][0]) * night
        settings = {"width": [width], "height": [height], "side": [side], "tanX": [tan], "tanY": [tan * height / width], "yaw": [s["heading"]], "pitch": [s["pitch"]], "hour": [hour], "sun": sun, "cameraHeight": [eye[2]],
                    "fogNear": [fog("fogNear")], "fogFar": [fog("fogFar")], "fogPower": [fog("fogPower")], "fogNearColour": at(hour, w["near"]), "fogFarColour": at(hour, w["far"]), "horizon": at(hour, w["horizon"]),
                    "skyLower": at(hour, w["skyLower"]), "sunlight": at(hour, w["sunlight"]), "disc": at(hour, w["sun"]), "stars": [night * ("Pleasant" in w["flags"])] * 3, "moon": [0, 0, 1] if moon is None else moon,
                    "moonlight": [0 if moon is None else 1], "cloudy": [int("Cloudy" in w["flags"])], "rain": [int("Rain" in w["flags"])], "snow": [int("Snow" in w["flags"])], "gamma": [1.0],
                    "saturation": [w["image"][1][1]],
                    # the game's filmic curve, as Azurite Weathers III.ini switches it on (lane firelight): white at 1.04, a tenth less bright
                    "brightness": [w["image"][1][0] + (w["image"][3][0] - w["image"][1][0]) * night - 0.1], "filmic": [1], "white": [1.04]}
        settings["horizon"] = view.at([v or [8, 8, 12] for v in weathers.KINDS[kind]["sky"]["Horizon"]], shares(hour)) / 255
        settings["skyLower"] = view.at([v or [8, 8, 12] for v in weathers.KINDS[kind]["sky"]["Lower"]], shares(hour)) / 255
        for k, v in chosen.items():
            settings[k] = [float(v)]
        (tmp / "settings.txt").write_text("\n".join(k + " " + " ".join(f"{float(e):.8g}" for e in v) for k, v in settings.items()))
        r = subprocess.run([str(program), str(shaders), str(tmp / "settings.txt"), str(tmp)], capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout + r.stderr)
        off = finish(tmp, "off.raw", out / f"{name}-off.jpg")
        on = finish(tmp, "on.raw", out / f"{name}-{args.name}.jpg")
        finish(tmp, "part.raw", out / f"{name}-part.jpg")
        far = np.linalg.norm(rays - (sun if moon is None else moon), axis=-1) > np.radians(12)
        a, b = off @ lum * 255, on @ lum * 255
        say = f"{name} ({s['what']}): {r.stdout.strip()}\n   brightness of the whole {a.mean():.1f} -> {b.mean():.1f}, more than 12 degrees from the sun {a[far].mean():.1f} -> {b[far].mean():.1f}, white {100 * (off.min(2) > .98).mean():.2f}% -> {100 * (on.min(2) > .98).mean():.2f}%"
        print(say, flush=True)
