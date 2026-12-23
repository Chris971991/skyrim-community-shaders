# Dovakarn: sheets of the ground with and without its relief, out of a game's own pictures, drawn with the real shader without the game.
#   python tools/ground/ground-picture.py --data <a game's Data> --heights <folder with textures/...> --out <folder> [--set Depth=80 ...] [--only tundra]
# One sheet for each kind of ground: at noon and with a low sun, seen by a grown person standing on it. Left: today. Middle: Surface depth On.
# Right: High, with small shadows of its own. Every picture is 16 frames put together, as a player's is.
import argparse, pathlib, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import kit

KINDS = {  # the ground, and what lies in patches on it, painted at the land's corners
    "tundra": ("landscape/tundrarocks01", "landscape/tundra01"),
    "forest-floor": ("landscape/pineforest02", "landscape/dirt02"),
    "autumn-forest": ("landscape/fallforestdirt01", "landscape/fallforestgrass01"),
    "road": ("landscape/dirtpath01", "landscape/fieldgrass01"),
    "snow": ("landscape/snow01landscape", "landscape/snowrocks01"),
    "reach": ("landscape/reachdirt01", "landscape/rocks01"),
}
NORMALS = {"landscape/snow01landscape": "landscape/snow01_n"}
SUNS = {"noon": dict(sunHeight=58, sunSide=120, sun=1.25), "low sun": dict(sunHeight=16, sunSide=75, sun=1.9)}
ap = argparse.ArgumentParser()
ap.add_argument("--data", default="C:/Games/steamapps/common/Skyrim Special Edition - Dovahzul/Data")
ap.add_argument("--heights", help="where the _p.dds are, if not in --data")
ap.add_argument("--out", required=True)
ap.add_argument("--set", action="append", default=[])
ap.add_argument("--normal", action="append", default=[], help="landscape/x=landscape/y_n, where a land record names another one")
ap.add_argument("--only", default="")
ap.add_argument("--size", default="900x520")
args = ap.parse_args()
NORMALS.update(n.split("=") for n in args.normal)
width, height = map(int, args.size.split("x"))
out = pathlib.Path(args.out)
out.mkdir(parents=True, exist_ok=True)
data, heights = pathlib.Path(args.data) / "textures", pathlib.Path(args.heights or args.data) / "textures"
font = ImageFont.truetype("segoeui.ttf", 20)

with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    top, exe = kit.shaders(tmp / "shaders"), kit.build("ground-picture", pathlib.Path(tempfile.gettempdir()) / "dovakarn-ground")

    def draw(pair, frames=16, **how):
        files = [str(p) for n in pair for p in (data / f"{n}.dds", data / f"{NORMALS.get(n, n + '_n')}.dds", heights / f"{n}_p.dds")]
        r = subprocess.run([str(exe), str(top), str(tmp / "o.bin"), str(width), str(height), str(frames), *files, "second=1", *[f"{k}={v}" for k, v in how.items()]], capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout + r.stderr)
        return np.fromfile(tmp / "o.bin", np.float32).reshape(height, width, 4)

    for kind, pair in KINDS.items():
        if args.only not in kind:
            continue
        sheet = Image.new("RGB", (width * 3 + 20, (height + 34) * 2 + 10), (24, 22, 20))
        pen = ImageDraw.Draw(sheet)
        # As bright as a player's screen is: the same for all six
        given = {k.lower(): v for k, v in (s.split("=") for s in args.set)}
        bright = None
        for row, (when, sun) in enumerate(SUNS.items()):
            for column, (what, how) in enumerate({"today": dict(depth=0), "relief (Surface depth On)": {}, "relief and its small shadows (High)": dict(shadows=1)}.items()):
                picture = draw(pair, **{"pitch": -17, "wide": 72, "depth": 80, "steps": 8, **sun, **given, **how})[..., :3]
                bright = bright or 0.42 / float(np.percentile(picture[height // 3:].mean(-1), 60))
                x, y = column * (width + 10), row * (height + 44)
                sheet.paste(Image.fromarray((np.clip(picture * bright, 0, 1) * 255 + 0.5).astype(np.uint8)), (x, y + 34))
                pen.text((x + 8, y + 3), f"{kind}, {when}: {what}", font=font, fill=(235, 225, 205))
        sheet.save(out / f"ground-{kind}.jpg", quality=92)
        for label, how in (("On", {}), ("High", dict(shadows=1))):
            n = draw(pair, 1, **{"pitch": -17, "wide": 72, "depth": 80, "steps": 8, "out": 2, "sunHeight": 40, **given, **how})[..., 0]
            land = n >= 0
            print(f"{kind}, {label}: a height is read {n[land].mean():.1f} times for a dot of ground, {n[-height // 3:].mean():.1f} near the feet, {n.max():.0f} at the most", flush=True)
