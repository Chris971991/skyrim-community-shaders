# Dovakarn: tests of the far shade without the game, on a small made-up world whose answers can be worked out by hand: a plain, a
# round mountain, a round pit, a bridge over a trench and a wood. Every test is also run with a planted fault, which it must catch.
#   python tools/farshade/test.py            (about 2 minutes, one graphics card, no window)
import difflib, pathlib, re, sys, tempfile
import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import bake, far

ROOT = far.ROOT
SIDE = 2048                                 # points of 64 units: 32 cells
MOUNTAIN, PIT, BRIDGE, WOOD = (80000, 60000), (30000, 100000), (30000, 30000), (100000, 105000)
HIGH, WIDE, DEEP, ROUND = 16000.0, 12000.0, 3000.0, 4000.0      # the mountain's height and foot, the pit's depth and radius
bad = 0


def world():
    """(everything from above, bare land) [y][x], and trees as columns.py gives them"""
    y, x = np.mgrid[:SIDE, :SIDE] * 64.0 + 32; away = lambda p: np.hypot(x - p[0], y - p[1])
    land = np.maximum(0, HIGH * (1 - away(MOUNTAIN) / WIDE)) - np.where(away(PIT) < ROUND, DEEP, 0)
    trench = np.abs(x - BRIDGE[0]) < 1200; land = np.where(trench & (np.abs(y - BRIDGE[1]) < 8000), -1500, land)
    solid = np.where(trench & (np.abs(y - BRIDGE[1]) < 400), 100, land)
    rng = np.random.default_rng(3); n = 1600; t = np.zeros((n, 6), np.float32)
    t[:, 0], t[:, 1] = WOOD[0] + rng.uniform(-5000, 5000, n), WOOD[1] + rng.uniform(-5000, 5000, n); t[:, 2], t[:, 3], t[:, 4], t[:, 5] = 0, 900, 300, 0.40
    return solid.astype(np.float32), land.astype(np.float32), t


def check(name, good, note=''):
    global bad
    bad += not good; print(f'  {"ok  " if good else "FAIL"} {name}', note, flush=True)


def ground(a, p):
    return a[(p[:, 1] // 64).astype(int), (p[:, 0] // 64).astype(int)]


class Bench:
    def __init__(self, folder):
        self.folder = pathlib.Path(folder); self.solid, self.land, trees = world(); self.sky = bake.sky_of(self.solid); self.map = self.folder / 'Test.64.far'
        bake.write(self.map, self.solid, trees, self.sky, 0, 0, 64); self.gpu = far.Gpu(self.map); self.kept = {f.name: f.read_text(encoding='utf-8') for f in (self.gpu.shaders / 'FarShade').iterdir()}

    def plant(self, file=None, old=None, new=None):
        for name, text in self.kept.items():
            (self.gpu.shaders / 'FarShade' / name).write_text(text, encoding='utf-8')
        if file:
            assert self.kept[file].count(old) == 1, f'{old!r} is there {self.kept[file].count(old)} times'
            (self.gpu.shaders / 'FarShade' / file).write_text(self.kept[file].replace(old, new), encoding='utf-8')

    def light(self, points, normals=None, camera=(-1e6, -1e6), hour=9.0, land=None, sky=1.0, woods=1.0):
        p = np.asarray(points, np.float32); self.gpu.shadow(sun=far.sun_at(hour, 'south'), camera=camera, end=12000.0, soft=2.0, sky=sky, woods=woods, land=land)
        return self.gpu.light(p, np.tile([0, 0, 1.0], (len(p), 1)) if normals is None else normals)

    # Each answers with (is it right, what was seen)
    def mountain_throws_its_shadow(self):      # on the plain round it, in the soft edge, where every fault shows first
        import near
        rng = np.random.default_rng(1); worst = 0
        for hour in (8.0, 17.0):
            sun = far.sun_at(hour, 'south'); p = np.column_stack([rng.uniform(25000, 125000, 20000), rng.uniform(40000, 120000, 20000)]); off = lambda q: np.hypot(*(p - q).T)
            p = p[(off(MOUNTAIN) > WIDE * 1.05) & (off(MOUNTAIN) < 45000) & (off(PIT) > 6000) & (off(BRIDGE) > 9000)]; z = ground(self.solid, p) + 20; s, _ = self.light(np.column_stack([p, z]), hour=hour, woods=0)
            true = near.seen(self.solid, p[:, 0] / 64, p[:, 1] / 64, z, sun[:2] / np.hypot(*sun[:2]), np.arcsin(sun[2]), np.radians(2.0), 128, lower=0); edge = (true > 0.02) & (true < 0.98); worst = max(worst, float(np.abs(s - true)[edge].mean()) if edge.sum() > 100 else 1)
        return worst < 0.065, f'mean gap in its soft edge to the sun worked out by hand {worst:.3f}'

    def lit_under_the_bridge(self):
        x, y = np.meshgrid(np.arange(-900, 901, 100.0), np.arange(-350, 351, 50.0)); p = np.column_stack([x.ravel() + BRIDGE[0], y.ravel() + BRIDGE[1], np.full(x.size, -1500 + 60.0)])
        a, _ = self.light(p, camera=BRIDGE, hour=12.75); b, _ = self.light(p, camera=BRIDGE, hour=12.75, land=self.land); return min(a.min(), b.min()) > 0.95, f'darkest {a.min():.2f}, with Terrain Shadows\' land {b.min():.2f}'

    def half_shade_is_not_cut_at_the_ground(self):
        import near
        sun = far.sun_at(17.5, 'south'); way = -sun[:2] / np.hypot(*sun[:2]); r = np.arange(33000, 48000, 250.0); p = np.column_stack([MOUNTAIN[0] + way[0] * r, MOUNTAIN[1] + way[1] * r])
        z = ground(self.solid, p) + 20; worst = 0
        true = near.seen(self.solid, p[:, 0] / 64, p[:, 1] / 64, z, sun[:2] / np.hypot(*sun[:2]), np.arcsin(sun[2]), np.radians(2.0), 2800, lower=0); half = (true > 0.15) & (true < 0.85)
        for camera, land in ((p[len(p) // 2], self.land), ((-1e6, -1e6), None)):      # near the player, and far from them
            s, _ = self.light(np.column_stack([p, z]), camera=camera, hour=17.5, land=land, woods=0); worst = max(worst, float((true - s)[half].max()))
        return worst < 0.1 and half.sum() > 15, f'too dark by at most {worst:.2f} over {half.sum()} places in half shade'

    def pit_sees_less_sky(self):
        _, v = self.light([[*PIT, -DEEP + 10], [60000, 20000, 10]]); right = ROUND ** 2 / (ROUND ** 2 + DEEP ** 2) / 0.9      # 0.9: FarShade.hlsli, OpenGround
        return abs(v[0] - right) < 0.08 and v[1] > 0.97, f'pit {v[0]:.2f} (by hand {right:.2f}), plain {v[1]:.2f}'

    def open_ground_keeps_its_sky(self):
        a = np.arange(0, 6.28, 0.5); _, v = self.light([[MOUNTAIN[0] + np.cos(b) * 19000, MOUNTAIN[1] + np.sin(b) * 19000, 10] for b in a], sky=3.0)
        return v.min() > 0.9, f'the plain round a mountain, at three times the strength: darkest {v.min():.2f}'

    def wood_is_dark_at_its_foot(self):
        p = [[WOOD[0] + dx, WOOD[1] + dy, z] for z in (30, 860) for dx in (-1000, 0, 1000) for dy in (-1000, 0, 1000)]; s, v = self.light(p, hour=10)
        return s[:9].mean() < 0.5 and s[9:].mean() > 0.8 and v[:9].mean() < 0.6 and v[9:].mean() > 0.85, f'sun {s[:9].mean():.2f} at the foot, {s[9:].mean():.2f} at the tops; sky {v[:9].mean():.2f} and {v[9:].mean():.2f}'

    def composite(self, reach):
        self.gpu.numbers(sun=far.sun_at(10, 'south'), camera=MOUNTAIN, sky=2.0); text = self.gpu.run('composite', 512, 512, reach, 'DYNAMIC_CUBEMAPS,SKYLIGHTING')
        self.moved = [int(v) for v in re.findall(r'(\d+) dots within 9,000 units change, (\d+) past', text)[0]]
        word = text[text.index('dots that differ'):]; return float(word.split('differ: ')[1].split('%')[0]), int(word.split('nothing: ')[1].split(',')[0]), word.strip()

    def near_picture_is_untouched(self):
        other, wrong, note = self.composite(1000); return other == 0 and wrong == 0, note

    def far_picture_is_shaded(self):
        other, wrong, note = self.composite(20000); return other > 50 and wrong == 0, note

    def noon_shade_stays_near(self):           # Skylighting's least light is raised by day for gates and walls near by; a far mountain keeps its picture
        self.composite(20000); near, away = self.moved; return near > 100 and away == 0, f'{near} dots within 9,000 units change, {away} past 14,000'


FAULTS = [('mountain_throws_its_shadow', 'FarShadowCS.hlsl', 'Growth = 1.042', 'Growth = 1.6'),
          ('mountain_throws_its_shadow', 'FarShadowCS.hlsl', 'FineSteps = 3;', 'FineSteps = 0;'),
          ('lit_under_the_bridge', 'FarShadowCS.hlsl', 'bottom = lerp(min(bottom, HasLand ? land.x : HeightRange.x - 256.0), bottom, farAway);', ''),
          ('half_shade_is_not_cut_at_the_ground', 'FarShadowCS.hlsl', '} else if (lower < foot && upper > foot) {', '} else if (false) {'),
          ('pit_sees_less_sky', 'FarShade.hlsli', 'FlatSky1 = 1.5349900619', 'FlatSky1 = 0.4'),
          ('open_ground_keeps_its_sky', 'FarShade.hlsli', 'OpenGround = 0.9;', 'OpenGround = 1.0;'),
          ('wood_is_dark_at_its_foot', 'FarShadowCS.hlsl', 'LeavesInTheWay = 1.7', 'LeavesInTheWay = 0.1'),
          ('near_picture_is_untouched', 'FarCompositeCS.hlsl', 'float farAway = 1.0 - Skylighting::GetFadeOutFactor(positionWS.xyz);', 'float farAway = 1.0;'),
          ('noon_shade_stays_near', 'FarCompositeCS.hlsl', 'smoothstep(9000.0, 14000.0, length(positionWS.xyz))', '0.0'),
          ('far_picture_is_shaded', 'FarCompositeCS.hlsl', 'float farAway = 1.0 - Skylighting::GetFadeOutFactor(positionWS.xyz);', 'float farAway = 0.0;')]

# The only lines of the official composite ours does not have as they are. More of them: the official file has changed, carry it over.
CHANGED = ['\t\tdiffuseColor += Color::IrradianceToGamma(Color::IrradianceToLinear(directionalAmbientColor) * multiBounceSSGIAo);', '\t\tcolor += reflectance * finalIrradiance;']


def same_as_official(official, ours):
    gone = [l[2:] for l in difflib.ndiff(official.splitlines(), ours.splitlines()) if l.startswith('- ')]; return gone == CHANGED, f'{len(gone)} lines differ' + ''.join(f'\n         {l}' for l in gone if l not in CHANGED)


def main():
    official = (ROOT / 'package/Shaders/DeferredCompositeCS.hlsl').read_text(encoding='utf-8'); ours = (ROOT / 'package/Shaders/FarShade/FarCompositeCS.hlsl').read_text(encoding='utf-8')
    check('our composite is the official one but for our lines', *same_as_official(official, ours))
    check('  a changed official file is caught', not same_as_official(official.replace('float glossiness = normalGlossiness.z;', 'float glossiness = 1;'), ours)[0])
    with tempfile.TemporaryDirectory() as tmp:
        b = Bench(tmp)
        again = b.folder / 'again.far'; bake.write(again, b.solid, world()[2], b.sky, 0, 0, 64); check('the same world gives the same file', again.read_bytes() == b.map.read_bytes())
        for name, file, old, new in FAULTS:
            b.plant(); check(name.replace('_', ' '), *getattr(b, name)()); b.plant(file, old, new); good, note = getattr(b, name)(); check('  its planted fault is caught', not good, note)
        b.plant(); whole = b.map.read_bytes()
        for what, data in (('one byte short', whole[:-1]), ('another kind of file', b'DOVFAR02' + whole[8:])):
            b.map.write_bytes(data)
            try: b.gpu.run('shadow', b.gpu.dir / 'x'); check(f'a map {what} is refused', False)
            except RuntimeError as e: check(f'a map {what} is refused', 'not a whole map' in str(e))
    print('FAIL' if bad else 'PASS'); return bad


if __name__ == '__main__':
    sys.exit(main())
