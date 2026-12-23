# Dovakarn: every baked map seen from above, to look at: the ground with the sun's far shade, and the sky each place sees.
#   python tools/farshade/above.py --maps <folder with .far> --out x.png [--hour 10] [--world A --world B]
import argparse, pathlib, struct
import numpy as np
from PIL import Image, ImageDraw
import far


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--maps', required=True); ap.add_argument('--out', required=True); ap.add_argument('--hour', type=float, default=10); ap.add_argument('--world', action='append'); ap.add_argument('--side', type=int, default=420); a = ap.parse_args()
    files = [f for f in sorted(pathlib.Path(a.maps).glob('*.128.far')) if not a.world or f.name.split('.')[0] in a.world]; sun = far.sun_at(a.hour, 'south'); cells = []
    for f in files:
        gpu = far.Gpu(f); h = gpu.head; w, t, low, high, unit = h[7], h[8], h[4], h[5], h[3]
        z = np.frombuffer(f.read_bytes(), '<u2', w * t, 64).reshape(t, w) / 65535 * (high - low) + low
        k = max(1, max(w, t) // a.side); zz = z[k // 2::k, k // 2::k]; yy, xx = np.mgrid[k // 2:t:k, k // 2:w:k][:, :zz.shape[0], :zz.shape[1]]
        p = np.column_stack([(xx.ravel() + .5) * unit + h[1], (yy.ravel() + .5) * unit + h[2], zz.ravel() + 40]); gy, gx = np.gradient(z, unit); n = np.dstack([-gx, -gy, np.ones_like(z)])[k // 2::k, k // 2::k].reshape(-1, 3); n /= np.linalg.norm(n, axis=1)[:, None]
        gpu.shadow(sun=sun, camera=(-1e7, -1e7), end=8000.0, soft=2.0); s, v = gpu.light(p, n); tone = 0.35 + 0.5 * np.clip((zz - low) / (high - low), 0, 1).ravel()
        pictures = [np.clip(tone * (0.25 + 0.9 * np.clip(n @ sun, 0, 1) * s), 0, 1), v]; cells.append((f.name, [np.flipud((c.reshape(zz.shape) * 255).astype(np.uint8)) for c in pictures], (s < 0.5).mean(), v.mean()))
    side = max(max(c[0].shape) for _, c, _, _ in cells) + 8; across = 3; rows = (len(cells) + across - 1) // across
    sheet = Image.new('RGB', (across * 2 * side, rows * (side + 18)), (18, 18, 20)); d = ImageDraw.Draw(sheet)
    for i, (name, pair, dark, seen) in enumerate(cells):
        x, y = i % across * 2 * side, i // across * (side + 18); d.text((x + 4, y + 3), f'{name}: {dark:.0%} in shade at {a.hour:g}:00, sees {seen:.0%} of its sky', fill=(230, 215, 160))
        for j, c in enumerate(pair): sheet.paste(Image.fromarray(c).convert('RGB'), (x + j * side, y + 18))
        print(name, f'{dark:.0%} shade, sky {seen:.0%}')
    sheet.save(a.out)


if __name__ == '__main__':
    main()
