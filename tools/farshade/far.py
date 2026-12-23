# Dovakarn: the far shade on real data without the game. Builds far-gpu.cpp, runs the REAL shaders (FarShadowCS.hlsl, Terrain Shadows' own
# lookup, FarShade.hlsli) over a baked map, and puts their light into the shared renderer of the distant views
# (local-tools/looks-distance/far-view), which draws the real .bto/.btr with their textures.
#   python tools/farshade/far.py picture --map Tamriel.128.far --spot ref --hour 8 --out x.png [--sun south] [--shadow 1 --sky 1 --woods 1 --soft 1]
#   python tools/farshade/far.py cost --map Tamriel.128.far     milliseconds of both shaders on this PC's graphics card
import argparse, importlib.util, json, math, pathlib, struct, subprocess, sys, tempfile
import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
VIEW = pathlib.Path(r'C:\Users\Chris\Documents\Dovahzul\local-tools\looks-distance\far-view')
sys.path.insert(0, str(HERE))
import compile as shaders_tool

RISE, SET = 6.0, 19.5     # Skyrim's clear climate: middle of sunrise and of sunset, SkyrimClimate's timing (hours)


def sun_at(hour, path='engine'):
    """The way to the sun. engine: SkyrimSE 1.6.1170, 0x140414a10. south: Sky Sync's Southern path (SkySync.cpp)."""
    t = (hour - RISE) / (SET - RISE)
    if path == 'engine':
        x = 400 * (1 - 2 * t); v = np.array([x, 25, 400 - abs(x)])
    else:
        phi, tilt = math.pi * t, math.radians({'south': 55, 'north': 125}.get(path) or 90 + float(path))
        v = np.array([math.cos(phi), -math.sin(phi) * math.cos(tilt), math.sin(phi) * math.sin(tilt)])
    v = v / np.linalg.norm(v)
    low = math.sin(math.radians(10))          # MinShadowElevation 10
    if v[2] < low:
        l = math.hypot(v[0], v[1]); k = math.sqrt(1 - low * low) / l; v = np.array([v[0] * k, v[1] * k, low])
    return v


class Gpu:
    """far-gpu.exe on a gathered Shaders folder."""
    def __init__(self, map_path):
        self.tmp = tempfile.TemporaryDirectory(); self.dir = pathlib.Path(self.tmp.name); self.map = str(map_path)
        self.shaders = shaders_tool.gather(self.dir / 'Shaders')
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-property', 'installationPath'], capture_output=True, text=True, check=True).stdout.strip()
        (self.dir / 'b.cmd').write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DNOMINMAX "{HERE}\\far-gpu.cpp" /Fe:"{self.dir}\\far-gpu.exe" /Fo:"{self.dir}\\\\" d3d11.lib d3dcompiler.lib dxguid.lib\r\n')
        r = subprocess.run(['cmd', '/c', str(self.dir / 'b.cmd')], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(r.stdout + r.stderr)
        self.head = struct.unpack('<8s6f3I1I2I2I', open(map_path, 'rb').read(64))

    def numbers(self, sun, camera=(0, 0), end=8000.0, soft=1.0, shadow=1.0, woods=1.0, sky=1.0, lift=0.7):
        np.array([*sun, camera[0], camera[1], end, soft, shadow, woods, sky, lift], '<f4').tofile(self.dir / 'n.f32')

    def run(self, *a):
        r = subprocess.run([str(self.dir / 'far-gpu.exe'), str(self.shaders), a[0], self.map, str(self.dir / 'n.f32'), *map(str, a[1:])], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(f'far-gpu {a}: {r.returncode} {r.stdout} {r.stderr}')
        return r.stdout

    def shadow(self, land=None, **k):
        """Runs the far shadow over the whole map; keeps it for light(). Returns (upper, lower) heights [y][x].
        land: heights Terrain Shadows' own texture would hold at the map's points."""
        w, h = self.head[7], self.head[8]; low, high = self.head[4] - 5120, self.head[5] + self.head[6] + 512; more = []
        if land is not None:
            np.repeat((np.clip((land - low) / (high - low), 0, 1) * 65535).astype('<u2')[..., None], 2, 2).tofile(self.dir / 'l.rg16'); more = [self.dir / 'l.rg16']
        self.numbers(**k); self.run('shadow', self.dir / 's.rg16', *more)
        a = np.fromfile(self.dir / 's.rg16', '<u2').reshape(h, w, 2) / 65535 * (high - low) + low - 256
        return a[..., 0], a[..., 1]

    def light(self, points, normals, away=0):
        """(sun 0..1, sky 0..1) at places of the world, by the shaders players run."""
        p = np.zeros((len(points), 8), '<f4'); p[:, :3] = points; p[:, 4:7] = normals; p[:, 3] = away; p.tofile(self.dir / 'p.f32')
        self.run('light', self.dir / 's.rg16', self.dir / 'p.f32', self.dir / 'o.f32')
        o = np.fromfile(self.dir / 'o.f32', '<f4').reshape(-1, 2); return o[:, 0], o[:, 1]


def renderer():
    """The shared renderer, taught to give the sun's and the sky's part of the light apart, with place and normal of every dot."""
    text = (VIEW / 'farview.py').read_text(encoding='utf-8')
    for a, b in (('layout(location=1) out vec4 aux;', 'layout(location=1) out vec4 aux; layout(location=2) out vec4 skyPart; layout(location=3) out vec4 where; layout(location=4) out vec4 face; layout(location=5) out vec4 skin;'),
                 ('col=vec4(o,1.);', 'vec3 ambient=base*vc.rgb*amb(n)*skyv*(tree==1?leafSky:1.); col=vec4(max(o-ambient,0.),1.); skyPart=vec4(ambient,1.); where=vec4(wp,1.); face=vec4(n,1.); skin=vec4(base*vc.rgb,1.);'),
                 ('fbo = ctx.framebuffer([col, aux], dep)', "more = [ctx.texture((W, H), 4, dtype='f4') for _ in range(4)]; fbo = ctx.framebuffer([col, aux, *more], dep)"),
                 ('return dict(raw=a, aux=b, ss=ss)', "return dict(raw=a, aux=b, ss=ss, **{k: np.frombuffer(fbo.read(components=4, attachment=2 + i, dtype='f4', alignment=1), '<f4').reshape(H, W, 4)[::-1] for i, k in enumerate(('sky', 'where', 'face', 'skin'))})")):
        if text.count(a) != 1:
            raise RuntimeError(f'the shared renderer has changed: {a!r} is there {text.count(a)} times')
        text = text.replace(a, b)
    spec = importlib.util.spec_from_loader('farview_parts', loader=None); m = importlib.util.module_from_spec(spec); m.__file__ = str(VIEW / 'farview.py')
    exec(compile(text, 'farview_parts', 'exec'), m.__dict__)
    return m


def bounce(albedo, ao):
    """MultiBounceAO of Common/Shading.hlsli."""
    a, b, c = 2.0404 * albedo - 0.3324, -4.7951 * albedo + 0.6417, 2.7552 * albedo + 0.6903
    return np.maximum(ao, ((ao * a + b) * ao + c) * ao)


def relight(r, gpu, camera, sky=1.0, near=(3000.0, 5000.0), floor=0.1, **k):
    """The render with the far shade in it, as Lighting.hlsl and FarCompositeCS.hlsl put it together. Changes r['raw']."""
    hit = r['aux'][..., 3] > 0
    gpu.shadow(camera=camera, sky=max(sky, 1e-3), **k)
    sun, seen = gpu.light(r['where'][hit][:, :3], r['face'][hit][:, :3], r['aux'][..., 0][hit])
    away = np.clip((r['aux'][..., 0][hit] - near[0]) / (near[1] - near[0]), 0, 1)
    seen = 1 + (floor + (1 - floor) * seen - 1) * away      # floor: Skylighting's MinDiffuseVisibility
    skin = np.clip(r['skin'][hit][:, :3], 0, 1) ** 1.6
    out = np.zeros_like(r['raw']); out[..., 3] = 1
    one = lambda a: a[:, None]
    out[hit, :3] = r['raw'][hit][:, :3] * one(sun) + r['sky'][hit][:, :3] * bounce(skin, one(seen)) ** (1 / 1.6)
    return dict(r, raw=out, sun=sun, seen=seen)


def plain(r):
    return dict(r, raw=np.concatenate([r['raw'][..., :3] + r['sky'][..., :3], r['raw'][..., 3:]], 2))


def main():
    ap = argparse.ArgumentParser(); sub = ap.add_subparsers(dest='do', required=True)
    p = sub.add_parser('picture'); c = sub.add_parser('cost')
    for q in (p, c):
        q.add_argument('--map', required=True)
    p.add_argument('--spot', default='ref'); p.add_argument('--eye'); p.add_argument('--heading', type=float); p.add_argument('--pitch', type=float); p.add_argument('--wide', type=float)
    p.add_argument('--hour', type=float, default=12); p.add_argument('--sun', default='engine'); p.add_argument('--set', default='today'); p.add_argument('--preset', default='ultra')
    for k, d in (('shadow', 1.0), ('sky', 1.0), ('woods', 1.0), ('soft', 1.0), ('end', 8000.0), ('floor', 0.1), ('lift', 0.7)):
        p.add_argument('--' + k, type=float, default=d)
    p.add_argument('--size'); p.add_argument('--weather'); p.add_argument('--parts', action='store_true', help='also the light alone'); p.add_argument('--against'); p.add_argument('--out', required=True)
    a = ap.parse_args()
    gpu = Gpu(a.map)
    if a.do == 'cost':
        gpu.numbers(sun_at(8.0), camera=(7100, -8700), sky=2.0); print(gpu.run('shadow', gpu.dir / 'x', 20))
        for reach, what in ((1000, 'all near'), (20000, 'all far')):
            for sets in ('DYNAMIC_CUBEMAPS,SKYLIGHTING,SSGI,IBL,TERRAIN_BLENDING', 'DYNAMIC_CUBEMAPS,SKYLIGHTING', 'DYNAMIC_CUBEMAPS'):
                print(f'3440 x 1440, {what}, {sets}:'); print(gpu.run('composite', 3440, 1440, reach, sets))
        return
    from PIL import Image, ImageDraw
    fv = renderer(); s = json.loads((VIEW / 'spots.json').read_text())[a.spot]
    if a.eye: s['eye'] = [float(v) for v in a.eye.split(',')]
    for k in ('heading', 'pitch', 'wide'):
        if getattr(a, k) is not None: s[k] = getattr(a, k); s.pop('cut', None) if k == 'wide' else None
    size = tuple(int(v) for v in a.size.split('x')) if a.size else tuple(s.get('size', (1720, 720)))
    scene = fv.Scene(a.set); eye = list(s['eye']); eye += [scene.ground(*eye) + s.get('up', 120)] if len(eye) == 2 else []
    sun = sun_at(a.hour, a.sun); weather = dict(json.loads(pathlib.Path(a.weather).read_text()) if a.weather else {}, sunDir=tuple(sun))
    r = scene.render(eye, s['heading'], s.get('pitch', 0), s.get('wide', 90), size, a.preset, weather, 2, cut=s.get('cut'))
    after = relight(r, gpu, eye[:2], sky=a.sky, sun=sun, end=a.end, soft=a.soft, shadow=a.shadow, woods=a.woods, floor=a.floor, lift=a.lift)
    rows = [(f'today, {a.hour:g}:00, sun {math.degrees(math.asin(sun[2])):.0f} degrees up', fv.picture(plain(r))), ('with the far shade', fv.picture(after))]
    if a.parts:
        hit = r['aux'][..., 3] > 0
        for name, v in (('sun alone', after['sun']), ('sky alone', after['seen'])):
            m = np.ones(hit.shape, np.float32); m[hit] = v; h, w = m.shape; m = m.reshape(h // 2, 2, w // 2, 2).mean((1, 3)); rows.append((name, np.repeat((m * 255).astype(np.uint8)[..., None], 3, 2)))
    ims = [(t, Image.fromarray(i)) for t, i in rows]
    if a.against:
        f = next(VIEW.parent.joinpath('reference').glob(a.against + '*')); im = Image.open(f).convert('RGB'); ims.append((f.name, im.resize((size[0], round(im.height * size[0] / im.width)))))
    sheet = Image.new('RGB', (size[0], sum(i.height + 22 for _, i in ims)), (18, 18, 20)); d = ImageDraw.Draw(sheet); y = 0
    for t, i in ims:
        d.text((8, y + 5), t, fill=(230, 215, 160)); sheet.paste(i, (0, y + 22)); y += i.height + 22
    pathlib.Path(a.out).parent.mkdir(parents=True, exist_ok=True); sheet.save(a.out); print('wrote', a.out)


if __name__ == '__main__':
    main()
