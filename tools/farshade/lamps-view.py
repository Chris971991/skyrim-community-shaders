# Dovakarn: towns at night from afar without the game: the distant view's own meshes (looks-distance/far-view), the plugin's own lamps and its own
# shaders on this PC's card (far-gpu.cpp), without and with the far lamps. Only the distant view is drawn: what the game shows in full near by is not.
#   python tools/farshade/lamps-view.py --data <folder with textures/dovakarn/farshade> --map <Tamriel.128.far> --out <picture.jpg> [--only whiterun]
import argparse, importlib.util, math, pathlib, struct, sys
import numpy as np
from PIL import Image, ImageDraw

HERE = pathlib.Path(__file__).resolve().parent; sys.path.insert(0, str(HERE))
import far
spec = importlib.util.spec_from_file_location('lamps_test', HERE / 'lamps-test.py'); lt = importlib.util.module_from_spec(spec); spec.loader.exec_module(lt)

# the middle of the town, on which side of it the camera stands (degrees from north), how far off, how much higher, how wide the picture is
PLACES = {'whiterun, from the south': ((25000, -4500, -2100), 185, 15000, -500, 50), 'whiterun, from the west': ((24000, -6000, -2400), 262, 13000, 300, 50), 'solitude, from the south east': ((-60000, 104500, -8300), 135, 15000, 1500, 60),
          'solitude, from the south west': ((-60000, 105500, -8000), 235, 13000, 2500, 60), 'windhelm, from the south': ((134000, 38000, -11300), 178, 14000, 3000, 55), 'windhelm, from the east': ((134500, 38500, -11300), 115, 13000, 2500, 55),
          'riften, from the west': ((174000, -96500, 11500), 285, 11000, 2200, 55), 'markarth, from the east': ((-174500, 4800, -2400), 88, 12000, 2500, 55), 'falkreath, from the north east': ((-30400, -87500, -2700), 50, 9000, 3500, 55),
          'dawnstar, from the north west': ((29000, 103400, -13100), 300, 9000, 2500, 55), 'winterhold, from the south': ((111200, 100800, -8100), 170, 9000, 3000, 55), 'morthal, from the south west': ((-37800, 66500, -13700), 235, 9000, 3000, 55),
          'riverwood, from the south': ((21900, -45300, 200), 200, 8000, 3000, 55), 'dragon bridge, from the south': ((-101000, 83300, -11700), 170, 10000, 3000, 55)}
# SkyrimClearTU 10A240 at night as DovakarnImmersiveFixes.esp has it (houseCARL, 24/12/2026), with [Look] Moon and NightSky
MOON, SKY = np.array([43, 51, 79]) / 255 * 1.5, np.array([29, 40, 59]) / 255 * 1.7
FOG = dict(near=3000.0, far=300000.0, power=.6, most=1.0, a=np.array([28, 28, 38]) / 255, b=np.array([11, 11, 15]) / 255)


def frame(r):
    """the matrices of the picture as the game has them: places from the camera, x right, y up, z ahead, depth 0 to 1"""
    h, p = math.radians(r['heading']), math.radians(r['pitch']); l, ri, b, t = r['edges']; n, f = 15.0, 400000.0
    ahead = np.array([math.sin(h) * math.cos(p), math.cos(h) * math.cos(p), math.sin(p)]); right = np.array([math.cos(h), -math.sin(h), 0]); up = np.cross(right, ahead)
    view = np.eye(4); view[:3, :3] = right, up, ahead; proj = np.array([[2 / (ri - l), 0, 0, 0], [0, 2 / (t - b), 0, 0], [0, 0, f / (f - n), -n * f / (f - n)], [0, 0, 1, 0]])
    return [proj @ view, np.linalg.inv(proj @ view), np.linalg.inv(view), proj]


def tone(c, r, points=None):
    """fog as ISSAOComposite has it, the points, and the night's picture settings"""
    hit = r['aux'][..., 3] > 0; H, W = hit.shape; l, ri, b, t = r['edges']; x, y = np.meshgrid(l + (np.arange(W) + .5) / W * (ri - l), t + (np.arange(H) + .5) / H * (b - t)); view = r['aux'][..., 0] / np.sqrt(1 + x ** 2 + y ** 2)
    f = np.minimum(FOG['most'], np.clip((view - FOG['near']) / (FOG['far'] - FOG['near']), 0, 1) ** FOG['power'])[..., None]; c = c * (1 - f) + (FOG['a'] + (FOG['b'] - FOG['a']) * f) * f
    high = np.clip(np.degrees(np.arctan(y)) + r['pitch'], 0, 25)[..., None] / 25; c = np.where(hit[..., None], c, np.array([8, 40, 96]) / 255 * (1 - high) + np.array([4, 22, 70]) / 255 * high)
    if points is not None: c = c + points
    ss = r['ss']; return (np.clip(c.reshape(H // ss, ss, W // ss, ss, 3).mean((1, 3)), 0, 1) * 255 + .5).astype(np.uint8)


def forget(scene):
    """lets go of the meshes of the last town: with all fourteen kept this took 31 GB of the PC's memory"""
    for v, _ in scene.vaos.values(): v.release()
    for shapes in scene.blocks.values():
        for s in shapes: s['vbo'].release(); s['ibo'].release()
    scene.vaos.clear(); scene.blocks.clear()


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--data', required=True); ap.add_argument('--map', required=True); ap.add_argument('--out', required=True); ap.add_argument('--only', default=''); ap.add_argument('--points', type=float, default=1); ap.add_argument('--preset', default='ultra')
    ap.add_argument('--size', default='1140x480'); a = ap.parse_args(); size = tuple(map(int, a.size.split('x')))
    fv = far.renderer(); scene = fv.Scene('today'); b = lt.Bench(a.map, pathlib.Path(a.data) / 'textures/dovakarn/farshade/Tamriel.lamps'); rows = []
    grey = lambda c: tuple(np.asarray(c) * 255); night = dict(sun=grey(MOON), sunScale=1.0, sunDir=(.45, -.45, .77), skyScale=1.0, leafSky=1.0, **{k: grey(SKY) for k in ('ambXP', 'ambXM', 'ambYP', 'ambYM', 'ambZP', 'ambZM')})
    for name, (town, side, away, up, wide) in PLACES.items():
        if a.only and a.only not in name: continue
        forget(scene)
        eye = [town[0] + away * math.sin(math.radians(side)), town[1] + away * math.cos(math.radians(side)), town[2] + up]; heading, pitch = (side + 180) % 360, math.degrees(math.atan2(-up, away)) + 2
        eye[2] = max(eye[2], scene.ground(eye[0], eye[1]) + 200); r = scene.render(eye, heading, pitch, wide, size, a.preset, night); hit = r['aux'][..., 3] > 0; m = frame(r)
        rel = np.where(hit[..., None], r['where'][..., :3] - np.array(eye), 0); clip = np.concatenate([rel, np.ones((*hit.shape, 1))], -1) @ m[0].T; depth = np.where(hit, clip[..., 2] / np.where(hit, clip[..., 3], 1), 1).astype(np.float32)
        n = np.where(hit[..., None], r['face'][..., :3], (0, 0, 1)).astype(np.float64); n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6); skin = np.clip(r['skin'][..., :3], 0, 1); sky = np.zeros((*hit.shape, 3), np.float32); sky[..., 2] = (skin * SKY) @ (.25, .5, .25)
        b.view(eye, depth, n, skin, np.clip(r['raw'][..., :3], 0, 8) + skin * SKY, sky, m); cell = [math.floor(v / 4096) for v in eye[:2]]; cells = [(cell[0] + i, cell[1] + j) for i in range(-2, 3) for j in range(-2, 3)]
        how = dict(sky=3.0, ambient=SKY * math.sqrt(4 * math.pi), fog=(FOG['near'], 1 / (FOG['far'] - FOG['near']), FOG['power'], FOG['most']), cells=cells)
        b.go(share=1, night=0, points=0, **how); before, ours = b.dark.copy(), b.lit - b.dark
        b.go(share=1, night=1, points=a.points, **how); after = b.lit.copy(); glow = b.glow; whole = b.go(share=0, night=1, points=0, **how).lit; near = whole - after        # what the game burns itself is in both
        pics = [tone(before + near, r), tone(whole, r, glow)]; print(name, 'median and brightest hundredth of the town, without and with: ' + ', '.join('%.0f %.0f' % tuple(np.percentile(p[p.shape[0] // 4:].max(-1), (50, 99))) for p in pics), '; '.join(b.said.strip().split('\n')[1:]), flush=True)
        for p, what in zip(pics, ('as it is', 'with the far lamps')): i = Image.fromarray(p); ImageDraw.Draw(i).text((8, 6), f'{name}: {what}', fill=(255, 230, 120)); rows.append(i)
    w, h = size; sheet = Image.new('RGB', (w * 2, h * (len(rows) // 2))); [sheet.paste(i, (w * (k % 2), h * (k // 2))) for k, i in enumerate(rows)]; sheet.save(a.out, quality=92); print(a.out)


if __name__ == '__main__': main()
