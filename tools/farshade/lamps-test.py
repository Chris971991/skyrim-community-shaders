# Dovakarn: tests of the far lamps without the game. The plugin's own sums (src/Dovakarn/FarLampsMap.h) and its own shaders (FarCompositeCS.hlsl,
# FarLamps.hlsli, FarLampPoints.hlsl) run on this PC's card over the real file of lamps, and are held against sums written here from what the game
# and Light Limit Fix do. Every test is run again with a planted fault, which it must catch.
#   python tools/farshade/lamps-test.py --lamps <Data>/textures/dovakarn/farshade/Tamriel.lamps --map <.../Tamriel.128.far> [--before <commit>] [--cost]
import argparse, collections, importlib.util, math, pathlib, shutil, struct, subprocess, sys, tempfile
import numpy as np

HERE = pathlib.Path(__file__).resolve().parent; sys.path.insert(0, str(HERE))
import far
spec = importlib.util.spec_from_file_location('lamps', HERE / 'lamps.py'); bake = importlib.util.module_from_spec(spec); spec.loader.exec_module(bake)

LAMP = np.dtype([('at', '<f4', 3), ('reach', '<f4'), ('light', '<f4', 3), ('amount', '<f4'), ('period', '<f4'), ('region', '<u2'), ('world', '<u2'), ('form', '<u4'), ('plugin', '<u2'), ('flags', '<u2'), ('unused', '<f4', 3), ('twin', '<i4')])
POINT = np.dtype([('at', '<f4', 3), ('size', '<f4'), ('colour', '<f4', 3), ('lamp', '<i4'), ('form', '<u4'), ('plugin', '<u2'), ('world', '<u2'), ('flags', '<u2'), ('pad', '<u2'), ('twin', '<i4')])
NIGHT, DUSK, DAY = (0, 0, 0, 1), (0, 0, 1, 0), (0, 1, 0, 0)
START, END = 3500.0 ** 2, 5500.0 ** 2     # as the game keeps them: squares (fLightLODStartFade and the way after it)
bad = 0


def check(name, good, note=''):
    global bad
    bad += not good; print(f'  {"ok  " if good else "FAIL"} {name}', note, flush=True)


def load(path):
    b = pathlib.Path(path).read_bytes(); h = struct.unpack_from(bake.HEAD, b); n, p, w, g, r = h[1:6]; at = 64
    names = lambda k: [b[at + 64 * i:at + 64 * i + 64].rstrip(b'\0').decode('cp1252') for i in range(k)]
    worlds = names(w); at += 64 * w; plugins = names(g); at += 64 * g; regions = np.frombuffer(b, '<f4', 12 * r, at).reshape(r, 4, 3); at += 48 * r
    lamps = np.frombuffer(b, LAMP, n, at); at += 64 * n; points = np.frombuffer(b, POINT, p, at); at += 48 * p
    assert at == len(b), 'the file is as long as its head says'
    return dict(worlds=worlds, plugins=plugins, regions=regions, lamps=lamps, points=points)


def packed(n):
    """GBuffer::EncodeNormal"""
    n = -n / np.abs(n).sum(-1, keepdims=True); wrap = (1 - np.abs(n[..., 1::-1])) * np.where(n[..., :2] >= 0, 1, -1); return np.where(n[..., 2:] >= 0, n[..., :2], wrap) * .5 + .5


def looking(eye, at, wide=50, size=(720, 1720)):
    """the four matrices of a camera, as the game has them: places from the camera, x right, y up, z ahead, depth 0 to 1"""
    ahead = np.asarray(at, float) - eye; ahead /= np.linalg.norm(ahead); right = np.cross(ahead, (0, 0, 1)); right /= np.linalg.norm(right); view = np.eye(4); view[:3, :3] = right, np.cross(right, ahead), ahead
    x = 1 / math.tan(math.radians(wide) / 2); n, f = 15.0, 400000.0; proj = np.array([[x, 0, 0, 0], [0, x * size[1] / size[0], 0, 0], [0, 0, f / (f - n), -n * f / (f - n)], [0, 0, 1, 0]]); return [proj @ view, np.linalg.inv(proj @ view), np.linalg.inv(view), proj]


class Bench(far.Gpu):
    """The offline program built from copies of its sources, so a fault can be planted in them."""
    def __init__(self, map_path, lamps, plant=None):
        self.source = tempfile.TemporaryDirectory(); top = pathlib.Path(self.source.name); (top / 'tools/farshade').mkdir(parents=True); (top / 'src/Dovakarn').mkdir(parents=True)
        shutil.copy(HERE / 'far-gpu.cpp', top / 'tools/farshade')
        for n in ('FarLampsMap.h', 'FarShadeMap.h'):
            t = (far.ROOT / 'src/Dovakarn' / n).read_text(encoding='utf-8')
            if plant and plant[0] == n: assert t.count(plant[1]) == 1, plant; t = t.replace(plant[1], plant[2])
            (top / 'src/Dovakarn' / n).write_text(t, encoding='utf-8')
        was = far.HERE; far.HERE = top / 'tools/farshade'
        try: super().__init__(map_path)
        finally: far.HERE = was
        self.lamps = str(lamps); self.kept = {f.name: f.read_text(encoding='utf-8') for f in (self.shaders / 'FarShade').iterdir()}
    def plant(self, file=None, old=None, new=None, whole=None):
        for n, t in self.kept.items(): (self.shaders / 'FarShade' / n).write_text(t, encoding='utf-8')
        if whole: (self.shaders / 'FarShade' / file).write_text(whole, encoding='utf-8')
        elif file: assert self.kept[file].count(old) == 1, (file, old); (self.shaders / 'FarShade' / file).write_text(self.kept[file].replace(old, new), encoding='utf-8')
    def view(self, camera, depth, normal, albedo, light, ambient_part=None, matrices=None):
        """matrices: view-projection, its inverse, the inverse view, projection (each as the shader has them: rows, for a column)"""
        h, w = depth.shape; m = matrices or [np.eye(4)] * 4; view = np.asarray(m[2])[:3, :3].T
        four = lambda a, last=0: np.concatenate([a, np.full((h, w, 4 - a.shape[-1]), last, np.float32)], -1).astype('<f4').tobytes()
        with open(self.dir / 'view.bin', 'wb') as o:
            o.write(struct.pack('<2I', w, h)); [o.write(np.asarray(x, '<f4').tobytes()) for x in m]; o.write(np.asarray([*camera, 0], '<f4').tobytes()); o.write(depth.astype('<f4').tobytes())
            o.write(four(packed(normal @ view.T))); o.write(four(albedo)); o.write(four(light, 1)); o.write(four(np.zeros((h, w, 3)) if ambient_part is None else ambient_part))
        self.size = h, w
    def go(self, here='Tamriel', hour=NIGHT, share=0, seconds=0.0, cells=(), start=START, end=END, points=0.0, night=0.0, least=.195, fog=(0, 0, 1, 0), ambient=(0, 0, 0), sky=0.0, sets='DYNAMIC_CUBEMAPS,SKYLIGHTING'):
        self.numbers(sun=(0, 0, 1), sky=sky); cells = [float(v) for c in cells for v in c]
        np.array([seconds, *hour, start, end, share, points, night, least, *fog, *ambient, len(cells) // 2, *cells], '<f4').tofile(self.dir / 'p.f32'); out = self.dir / 'o'
        self.said = self.run('lamps', self.lamps, here, self.dir / 'view.bin', self.dir / 'p.f32', out, sets); h, w = self.size
        read = lambda n, t='<f4': np.fromfile(str(out) + n, t)
        if sets == 'LISTONLY': q = read('.lamps').reshape(-1, 5); self.burning = q[:, 0].astype(int); self.now = q[:, 1:4]; self.per = q[:, 4]; return self
        self.lit = read('.lit').reshape(h, w, 4)[..., :3]; self.dark = read('.dark').reshape(h, w, 4)[..., :3]; q = read('.lamps').reshape(-1, 5); self.burning = q[:, 0].astype(int); self.now = q[:, 1:4]; self.per = q[:, 4]
        self.glow = read('.points', '<f2').reshape(h, w, 4)[..., :3].astype(np.float32) if points > 0 else None
        return self


def near_light(lamps, light, place, normal):
    """Lighting.hlsl and Light Limit Fix, one lamp after the other: colour x fade x (1 - (d / reach) squared) x how far the place faces it"""
    out = np.zeros_like(place, dtype=np.float64); lo, hi = place.reshape(-1, 3).min(0), place.reshape(-1, 3).max(0); r = lamps['reach'][:, None]
    can = ((lamps['at'] + r > lo) & (lamps['at'] - r < hi)).all(-1) & (light > 0).any(-1)
    for at, reach, c in zip(lamps['at'][can].astype(float), lamps['reach'][can].astype(float), light[can]):
        way = at - place; d = np.sqrt((way ** 2).sum(-1)); hit = d < reach
        if hit.any(): out[hit] += c * ((1 - np.minimum(1, d[hit] / reach) ** 2) * np.clip((way[hit] * normal[hit]).sum(-1) / np.maximum(d[hit], 1e-6), 0, 1))[:, None]
    return out


def engine_share(lamps, camera, start=START, end=END):
    """SkyrimSE 1.6.1170, 0x141508eb0: lodDimmer"""
    d = ((lamps['at'].astype(float) - camera) ** 2).sum(-1) - lamps['reach'].astype(float) ** 2; s = np.clip(1 - (d - start) / (end - start), 0, 1); return np.where(lamps['flags'] & bake.NEVER_FADES, 1, s)


class Tests:
    def __init__(self, bench, data, quick=False): self.b = bench; self.d = data; self.quick = quick
    def town(self, name, camera_off=(0, -9000, 1500), size=(128, 256)):
        """dots scattered through a town's box, facing every way: (camera, places from it, normals, albedo, light so far)"""
        i = self.d['worlds'].index(name); l = self.d['lamps'][self.d['lamps']['world'] == i]; lo, hi = l['at'].min(0) - 200, l['at'].max(0) + 200
        if name == 'Tamriel': lo, hi = np.array([14000, -48000, -300]), np.array([26000, -40000, 1800])      # Riverwood
        camera = (lo + hi) / 2 + camera_off; h, w = size; rng = np.random.default_rng(4); depth = rng.random(size).astype(np.float32); m = np.eye(4); m[0, 0], m[0, 3] = (hi - lo)[0] / 2, ((lo + hi) / 2 - camera)[0]
        m[1, 1], m[1, 3] = (hi - lo)[1] / 2, ((lo + hi) / 2 - camera)[1]; m[2, 2], m[2, 3] = (hi - lo)[2], (lo - camera)[2]
        x, y = np.meshgrid((np.arange(w) + .5) / w * 2 - 1, 1 - (np.arange(h) + .5) / h * 2); p = np.stack([m[0, 0] * x + m[0, 3], m[1, 1] * y + m[1, 3], m[2, 2] * depth + m[2, 3]], -1)
        n = rng.normal(size=(h, w, 3)); n /= np.linalg.norm(n, axis=-1, keepdims=True); albedo = rng.random((h, w, 3)).astype(np.float32) * .6; light = rng.random((h, w, 3)).astype(np.float32) * .1
        self.b.view(camera, depth, n, albedo, light, matrices=[np.eye(4), m, np.eye(4), np.eye(4)]); return camera, p, n, albedo, light

    # Each answers with (is it right, what was seen)
    def a_wall_far_off_is_lit_as_the_wall_near_by(self):
        worst = 0; note = []
        for town in ('WhiterunWorld',) if self.quick else ('WhiterunWorld', 'SolitudeWorld', 'WindhelmWorld', 'MarkarthWorld', 'RiftenWorld', 'Tamriel'):
            camera, p, n, albedo, light = self.town(town); g = self.b.go('Tamriel'); l = self.d['lamps'][g.burning]; tint = np.where((l['region'] == 0xFFFF)[:, None], 1, self.d['regions'][np.minimum(l['region'], len(self.d['regions']) - 1), 3])
            right = light + albedo * near_light(l, l['light'] * tint, p + camera, n); gap = np.abs(g.lit - right); far_off = float((gap / np.maximum(right, .05)).max()); worst = max(worst, far_off); note.append(f'{(right - light).max():.1f}')
        return worst < 2e-3, f'the widest gap to the sum by hand is {worst * 100:.3f}% of the light, (brightest dots a place {", ".join(note)})'
    def coming_in_as_the_game_fades_out(self):
        worst = 0; used = 0
        for off in (3000, 4000, 4700, 5200, 7000):
            camera, p, n, albedo, light = self.town('WhiterunWorld', (0, -off, 300)); here = np.floor(camera[:2] / 4096).astype(int); cells = [(here[0] + i, here[1] + j) for i in range(-2, 3) for j in range(-2, 3)]
            g = self.b.go('WhiterunWorld', cells=cells, share=1); l = self.d['lamps'][g.burning]; there = l['world'] == self.d['worlds'].index('WhiterunWorld'); there &= np.isin([f'{a},{b}' for a, b in np.floor(l['at'][:, :2] / 4096).astype(int)], [f'{a},{b}' for a, b in cells])
            tint = np.where((l['region'] == 0xFFFF)[:, None], 1, self.d['regions'][np.minimum(l['region'], len(self.d['regions']) - 1), 3]); game = l['light'] * tint * np.where(there, engine_share(l, camera), 0)[:, None]; whole = l['light'] * tint
            close = ((l['at'] - camera) ** 2).sum(-1) < 9900 ** 2      # (past that a flame flickers)
            worst = max(worst, float(np.abs(g.now + game - whole)[close].max())); used += int((there & (g.now.max(1) > .01) & (game.max(1) > .01)).sum())
        return worst < 6e-3 and used > 20, f'game and far lamps together miss a lamp\'s own light by at most {worst:.4f}; {used} lamps seen while they change over'
    def off_is_off_to_the_bit(self):
        self.town('WhiterunWorld'); a = self.b.go(sky=3.0, share=-1).dark.copy(); kept = dict(self.b.kept); now = (self.b.shaders / 'FarShade/FarCompositeCS.hlsl').read_text(encoding='utf-8')
        (self.b.shaders / 'FarShade/FarCompositeCS.hlsl').write_text(self.before, encoding='utf-8'); c = self.b.go(sky=3.0, share=-1).dark.copy(); (self.b.shaders / 'FarShade/FarCompositeCS.hlsl').write_text(now, encoding='utf-8')
        return a.tobytes() == c.tobytes() and a.std() > 0, f'{int((a != c).any(-1).sum())} of {a.shape[0] * a.shape[1]} dots differ from the shader before the lamps'
    def dark_places_are_left_alone(self):
        """away from every lamp not one bit changes"""
        camera, p, n, albedo, light = self.town('WhiterunWorld'); g = self.b.go(); l = self.d['lamps'][g.burning]; q = (p + camera).reshape(-1, 3); far_off = np.ones(len(q), bool)
        for at, r in zip(l['at'].astype(float), l['reach'].astype(float)):
            if np.all(np.abs(at - camera) < 30000): far_off &= ((q - at) ** 2).sum(-1) > (r * 1.0001) ** 2
        far_off = far_off.reshape(p.shape[:2]); return (g.lit[far_off] == g.dark[far_off]).all() and far_off.sum() > 1000, f'{int(far_off.sum())} dots out of every lamp\'s reach'
    def nothing_but_numbers(self):
        self.town('WindhelmWorld'); a = self.b.go(night=1, sky=3.0).lit.ravel(); self.over('WhiterunWorld'); b = self.b.go(points=2).glow.ravel(); good = [bool(np.isfinite(v).all() and (v >= 0).all()) for v in (a, b)]; return all(good) and b.max() > 0, f'brightest wall {a.max():.2f}, brightest point {b.max():.2f}'
    def over(self, name, away=9000, wall=None, size=(720, 1720)):
        """a town seen from outside and a little above; wall: how far ahead something stands in front of all of it"""
        w = self.d['worlds'].index(name); middle = self.d['points']['at'][self.d['points']['world'] == w].mean(0).astype(float); eye = middle + (0, -away, 2500); m = looking(eye, middle, size=size); flat = np.zeros((*size, 3), np.float32)
        depth = np.full(size, 1 if wall is None else (m[3][2, 2] * wall + m[3][2, 3]) / wall, np.float32); self.b.view(eye, depth, flat + np.array((0, -1, 0), np.float32), flat, flat, matrices=m); return eye, m
    def points_stand_where_the_flames_are(self):
        eye, m = self.over('WhiterunWorld'); g = self.b.go(points=1).glow.max(-1); P = self.d['points']; p = P[P['world'] == self.d['worlds'].index('WhiterunWorld')]; c = np.concatenate([p['at'] - eye, np.ones((len(p), 1))], -1) @ m[0].T
        x, y = (c[:, 0] / c[:, 3] * .5 + .5) * g.shape[1], (.5 - c[:, 1] / c[:, 3] * .5) * g.shape[0]; inside = (c[:, 3] > 6000) & (x > 2) & (x < g.shape[1] - 2) & (y > 2) & (y < g.shape[0] - 2); seen = g[y[inside].astype(int), x[inside].astype(int)]; lit = (g > .02).mean()
        self.over('WhiterunWorld', wall=2000); hidden = self.b.go(points=1).glow.max(); self.over('WhiterunWorld'); off = self.b.go(points=1e-9).glow.max()
        return inside.sum() > 60 and seen.min() > .05 and g.max() < 3 and lit < .06 and hidden == 0 and off == 0, f'{int(inside.sum())} flames in the view, the dimmest shows {seen.min():.2f}, the brightest dot {g.max():.2f}; they cover {lit * 100:.1f}% of the picture; behind a wall {hidden:.2f}, switched off {off:.2f}'
    def lit_windows_show_as_points_by_night(self):
        w = self.d['worlds'].index('Tamriel'); p = self.d['points']; own = p['lamp'] >= 0; pane = own.copy(); pane[own] = self.d['lamps']['flags'][p['lamp'][own]] & bake.WINDOW > 0; college = pane & (p['world'] == w) & (np.linalg.norm(p['at'][:, :2] - (113700, 109400), axis=1) < 6000)
        P = p['at'][college].astype(float); middle = P.mean(0); eye = middle + (0, -9000, 1500); size = (720, 1720); m = looking(eye, middle, size=size); flat = np.zeros((*size, 3), np.float32); self.b.view(eye, np.ones(size, np.float32), flat + np.array((0, -1, 0), np.float32), flat, flat, matrices=m)
        c = np.concatenate([P - eye, np.ones((len(P), 1))], -1) @ m[0].T; x, y = ((c[:, 0] / c[:, 3] * .5 + .5) * size[1]).astype(int), ((.5 - c[:, 1] / c[:, 3] * .5) * size[0]).astype(int); ok = (x > 1) & (x < size[1] - 2) & (y > 1) & (y < size[0] - 2); at = lambda hour: self.b.go('Tamriel', hour=hour, points=1).glow.max(-1)[y[ok], x[ok]]; night, day = at(NIGHT), at(DAY)
        return ok.sum() > 20 and night.min() > .02 and day.max() < night.min(), f'{int(ok.sum())} windows of the College in the view: the dimmest shows {night.min():.2f} at night, the brightest {day.max():.2f} by day'
    def far_off_a_point_gets_dimmer_and_never_big(self):
        out = []; n = []; P = self.d['points']['at'].astype(float)
        # at 6,000 the game still draws the land's own flames and windows itself: there only the size of a dot is asked
        for away in (6000, 12000, 24000, 48000, 96000):
            eye, m = self.over('RiftenWorld', away); c = np.concatenate([P - eye, np.ones((len(P), 1))], -1) @ m[0].T; n.append(int(((c[:, 3] > 3000) & (np.abs(c[:, 0]) < c[:, 3]) & (np.abs(c[:, 1]) < c[:, 3])).sum())); g = self.b.go(points=1, fog=(3000, 1 / 297000, .6, 1)).glow.max(-1); out.append((g.sum(), (g > .02).sum()))
        return out[0][1] < 150 * n[0] and all(a[0] > b[0] > 1 and a[1] > b[1] > 0 for a, b in zip(out[1:], out[2:])), f'{n[0]} flames in the nearest view, {out[0][1] / n[0]:.0f} dots each; all their light and the dots alight of {g.size}, from 6,000 to 96,000 units: ' + ', '.join('%.0f %d' % o for o in out)
    def no_lamp_burns_twice(self):
        note = []; good = True; L = self.d['lamps']; self.town('WhiterunWorld', size=(8, 8))
        for here in self.d['worlds']:
            g = self.b.go(here, sets='LISTONLY'); k = L[g.burning]; twins = k['twin'][k['twin'] >= 0]; me = self.d['worlds'].index(here); worlds = collections.defaultdict(set)
            for t, w in zip(k['twin'], k['world']):
                if t >= 0: worlds[t].add(int(w))
            # one world for each group, the one we are in if the group has it, and every group is there
            have = collections.defaultdict(set); [have[int(t)].add(int(w)) for t, w in zip(L['twin'], L['world']) if t >= 0]
            good &= all(len(w) == 1 and (me not in have[t] or w == {me}) for t, w in worlds.items()) and set(worlds) == set(have) and set(np.flatnonzero(L['world'] == me)) <= set(g.burning) and set(np.flatnonzero(L['twin'] < 0)) <= set(g.burning); note.append(f'{here} {len(k)}')
        return good, 'lamps that burn, seen from: ' + ', '.join(note)
    def windows_keep_their_hours(self):
        self.town('WhiterunWorld', size=(8, 8)); L = self.d['lamps']; out = []
        for hour in (DAY, DUSK, NIGHT): g = self.b.go(hour=hour, sets='LISTONLY'); l = L[g.burning]; w = l['flags'] & bake.WINDOW > 0; always = l['region'] == 0xFFFF; out.append((g.now[w].max(1).mean(), g.now[always].max(1).mean()))
        return out[0][0] == 0 and .6 < out[1][0] / out[2][0] < .8 and out[0][1] == out[2][1] > 0, 'mean light of the windows by day, at dusk, at night %.2f %.2f %.2f; of the lamps that always burn %.2f %.2f %.2f' % (*(o[0] for o in out), *(o[1] for o in out))
    def flames_far_off_go_up_and_down_round_their_own_light(self):
        self.town('WhiterunWorld', (0, -30000, 1500), size=(8, 8)); a = np.array([self.b.go(share=1, seconds=s, sets='LISTONLY').now.max(1) for s in np.arange(0, 120, 1.37)]); l = self.d['lamps'][self.b.burning]; lively = (l['amount'] > 0) & (a.mean(0) > .05); whole = self.b.go(share=0, sets='LISTONLY').now.max(1)
        mean, swing = a.mean(0) / np.maximum(whole, 1e-6), a.std(0) / np.maximum(whole, 1e-6); return lively.sum() > 500 and np.abs(mean[lively] - 1).max() < .08 and .03 < swing[lively].mean() < .2 and np.ptp(a[:, l['amount'] == 0], axis=0).max() == 0, f'{int(lively.sum())} flames: mean {mean[lively].min():.3f} to {mean[lively].max():.3f} of their light, they move by {swing[lively].mean() * 100:.0f}%'
    def far_walls_keep_the_night_skys_light(self):
        """the share of the sky's light a wall keeps at night far off, against the same wall near by, for walls that see little of the sky"""
        size = (4, 64); out = {}; gap = 0
        for night in (0.0, 1.0):
            keep = []
            for away in (4000.0, 20000.0):
                camera = np.array([29000.0, 3000.0 - away, 200.0]); m = np.eye(4); m[0, 0], m[1, 1], m[1, 3], m[2, 2], m[2, 3] = 3000, 2000, away, 1, 0; depth = np.full(size, .5, np.float32); n = np.zeros((*size, 3)); n[..., 1] = -1
                albedo = np.full((*size, 3), .4, np.float32); amb = np.array([32, 44, 64]) / 255 * 1.7; part = np.zeros((*size, 3), np.float32); y = (albedo * amb) @ (.25, .5, .25); part[..., 2] = y
                self.b.view(camera, depth, n, albedo, (albedo * amb).astype(np.float32), part, [np.eye(4), m, np.eye(4), np.eye(4)]); sh = [c * math.sqrt(4 * math.pi) for c in amb]; g = self.b.go(sky=3.0, share=0, night=night, ambient=sh); keep.append((g.dark / (albedo * amb)).mean(-1))
                if night and away > 15000:      # against ApplySkylighting's own sum for the same view of the sky, the least of it as Look has it at night
                    x = (np.arange(size[1]) + .5) / size[1] * 2 - 1; y = 1 - (np.arange(size[0]) + .5) / size[0] * 2; q = np.stack([camera[0] + 3000 * np.tile(x, (size[0], 1)), camera[1] + 2000 * np.tile(y[:, None], (1, size[1])) + away, np.full(size, camera[2] + .5)], -1).reshape(-1, 3)
                    self.b.shadow(sun=(0, 0, 1), sky=1.0); v = self.b.light(q, np.tile((0, -1, 0), (len(q), 1)), np.linalg.norm(q - camera, axis=-1))[1].reshape(size); ao = .195 + .805 * v; right = far.bounce(.4, ao) ** (1 / 1.6); gap = np.abs(keep[-1] / right - 1).max()
            out[night] = np.array(keep)
        self.kept_share = out; return gap < .02 and out[1.0][1].min() > .45, 'darkest wall keeps of the sky %.2f as it was, %.2f now; at most %.1f%% from what the same view of the sky gives a wall near by' % (out[0.0][1].min(), out[1.0][1].min(), gap * 100)


FAULTS = [('a_wall_far_off_is_lit_as_the_wall_near_by', 'FarLamps.hlsli', 'left = 1.0 - distanceSquared * light.w;', 'left = 1.0 - sqrt(distanceSquared * light.w);'),
          ('a_wall_far_off_is_lit_as_the_wall_near_by', 'FarLamps.hlsli', 'square >> 8', '(square >> 8) + 1'),
          ('a_wall_far_off_is_lit_as_the_wall_near_by', 'FarLampsMap.h', 'if (dx * dx + dy * dy <= l.reach * l.reach)', 'if (dx * dx + dy * dy <= 0.25f * l.reach * l.reach)'),
          ('coming_in_as_the_game_fades_out', 'FarLampsMap.h', 'const float d = a_distanceSquared - a_reach * a_reach;', 'const float d = a_distanceSquared;'),
          ('off_is_off_to_the_bit', 'FarCompositeCS.hlsl', 'if (FarLamps::LampsSquares.x > 0 && depth < 1.0', 'diffuseColor *= 1.0001;\n\tif (FarLamps::LampsSquares.x > 0 && depth < 1.0'),
          ('dark_places_are_left_alone', 'FarLamps.hlsli', 'float3 sum = 0.0;', 'float3 sum = 1e-4;'),
          ('nothing_but_numbers', 'FarLampPoints.hlsl', 'return float4(i.colour * (0.26 * halo * halo)', 'return float4(sqrt(0.5 - away) * i.colour * (0.26 * halo * halo)'),
          ('points_stand_where_the_flames_are', 'FarLampPoints.hlsl', 'at.z = before.z / before.w * at.w;', 'at.z = 0;'),
          ('points_stand_where_the_flames_are', 'FarLampPoints.hlsl', 'float4 at = mul(FrameBuffer::CameraViewProj, float4(way, 1));', 'float4 at = mul(FrameBuffer::CameraViewProj, float4(way * 1.05 + 60, 1));'),
          ('lit_windows_show_as_points_by_night', 'FarLampPoints.hlsl', 'at.z = before.z / before.w * at.w;', 'at.z = -at.w;'),
          ('far_off_a_point_gets_dimmer_and_never_big', 'FarLampPoints.hlsl', 'clamp(real, LeastDots, MostHigh / Dot)', 'clamp(real, 12, 24)'),
          ('no_lamp_burns_twice', 'FarLampsMap.h', 'if (a_all[i].twin < 0 || of[a_all[i].twin] == a_all[i].world)', ''),
          ('windows_keep_their_hours', 'FarLampsMap.h', 'a_out[c] += a_hour[t] * a_region.colour[t][c];', 'a_out[c] = a_region.colour[3][c];'),
          ('flames_far_off_go_up_and_down_round_their_own_light', 'FarLampsMap.h', 'return 1 + in * 0.3f * a_lamp.amount * wave;', 'return 0.7f + in * 0.3f * a_lamp.amount * wave;'),
          ('far_walls_keep_the_night_skys_light', 'FarCompositeCS.hlsl', 'lerp(linAlbedo, albedo, FarLamps::LampsNight)', 'linAlbedo * 1.0'),
          ('far_walls_keep_the_night_skys_light', 'FarShadeMap.h', 'a_darkest += (std::max(a_least, a_darkest) - a_darkest) * a_night;', '')]


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--lamps', required=True); ap.add_argument('--map', required=True); ap.add_argument('--before', default='14fdbce45'); ap.add_argument('--only'); a = ap.parse_args()
    d = load(a.lamps); b = Bench(a.map, a.lamps); t = Tests(b, d); before = subprocess.run(['git', '-C', str(far.ROOT), 'show', f'{a.before}:package/Shaders/FarShade/FarCompositeCS.hlsl'], capture_output=True, text=True, encoding='utf-8', check=True).stdout; t.before = before
    done = set()
    for name, file, old, new in FAULTS:
        if a.only and a.only not in name: continue
        if name not in done: b.plant(); check(name.replace('_', ' '), *getattr(t, name)()); done.add(name)
        if file.endswith('.h'): other = Bench(a.map, a.lamps, (file, old, new)); u = Tests(other, d, True)
        else: b.plant(file, old, new); u = Tests(b, d, True)
        u.before = before; good, note = getattr(u, name)(); check('  its planted fault is caught', not good, note); b.plant()
    whole = pathlib.Path(a.lamps).read_bytes(); t.town('WhiterunWorld', size=(8, 8))
    for what, data in (('one byte short', whole[:-1]), ('another kind of file', b'DOVLMP02' + whole[8:]), ('with a lamp of a world it does not have', whole[:64 + 64 * (len(d['worlds']) + len(d['plugins'])) + 48 * len(d['regions']) + 38] + b'\xff\x7f' + whole[64 + 64 * (len(d['worlds']) + len(d['plugins'])) + 48 * len(d['regions']) + 40:])):
        f = b.dir / 'bad.lamps'; f.write_bytes(data); b.lamps = str(f)
        try: b.go(); check(f'a file {what} is refused', False)
        except RuntimeError as e: check(f'a file {what} is refused', 'not a whole file' in str(e))
    print('FAIL' if bad else 'PASS'); return bad


if __name__ == '__main__': sys.exit(main())
