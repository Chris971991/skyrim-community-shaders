"""Screen Space GI without the game: the real shaders of Community Shaders beside Dovakarn's, over whole frames of a tundra (a real picture and
its depth), a town of boxes and a far land, at Epic's settings and the size DLSS Quality gives at 3440x1440. Says what each pass costs this PC's
graphics card and how far the two pictures lie apart. Offline.
    python tools/card/ssgi.py [scene ...] [--official-only] [--frames 24] [--pictures folder]"""
import argparse, pathlib, sys
import numpy as np
from bench import Bench, ROOT

WORK = ROOT.parents[2]
FULL, W, H = (3440, 1440), 2293, 960
NEAR, FAR, WIDE = 15.0, 353840.0, 95.0
P00 = 1 / np.tan(np.radians(WIDE / 2)); P11 = P00 * W / H
EPIC = dict(NumSlices=8, NumSteps=10, MinScreenRadius=0.01 * W, AORadius=1.0, GIRadius=1.0, EffectRadius=512.0, Thickness=32.0, DepthFadeRange=[40000.0, 50000.0], DepthFadeScaleConst=1e-4,
            GISaturation=0.8, GIDistanceCompensation=0.0, GICompensationMaxDist=512.0, AOPower=1.0, GIStrength=1.0, DepthDisocclusion=0.1, NormalDisocclusion=0.1, MaxAccumFrames=16, BlurRadius=2.0, DistanceNormalisation=2.0, pad=[8.0, 12000.0])   # pad: ours, directions far off and from where (as near by)


def rays():
    x = (np.arange(W) + 0.5) / W * 2 - 1; y = 1 - (np.arange(H) + 0.5) / H * 2
    return np.stack(np.broadcast_arrays(x[None, :] / P00, y[:, None] / P11, 1.0), -1)          # view space, x right, y up, z ahead: times the depth it is the place


def tundra():
    from PIL import Image
    folder = WORK / 'local-tools/looks-distance'
    d = np.load(folder / 'build/plans/000-depth.npz')['units'].astype('f8') * 10; iy = (np.arange(H) + 0.5) * d.shape[0] // H; ix = (np.arange(W) + 0.5) * d.shape[1] // W
    d = d[iy.astype(int)][:, ix.astype(int)]
    c = np.asarray(Image.open(folder / '000-chris-tundra-north-west.png').convert('RGB').resize((W, H), Image.LANCZOS)).astype('f4') / 255
    return np.minimum(d, FAR * 0.99), c


def boxes(count, spread, tall, eye, seed, ground=0.0):
    """Ground and houses, trunks, posts: every dot's depth by where its ray meets a box."""
    rng = np.random.default_rng(seed); r = rays(); d = np.where(r[..., 1] < -1e-4, (ground - eye) / np.minimum(r[..., 1], -1e-4), FAR * 0.99); d = np.where(d > FAR * 0.99, FAR * 0.99, d)
    c = np.broadcast_to(np.array([0.35, 0.32, 0.25]), r.shape).copy()
    hills = 1 + 0.02 * np.sin(r[..., 0] * d / 300) * (d < FAR * 0.9); d = d * hills
    for _ in range(count):
        z = spread * rng.random() ** 1.5 + 250; x = (rng.random() * 2 - 1) * (z * 1.3 + 200); big = rng.random() < 0.4
        s = np.array([rng.uniform(150, 500), rng.uniform(0.5, 1) * tall, rng.uniform(150, 500)]) if big else np.array([rng.uniform(5, 25), rng.uniform(0.2, 0.9) * tall, rng.uniform(5, 25)])
        lo, hi = np.array([x - s[0], ground - eye, z]), np.array([x + s[0], ground - eye + s[1], z + 2 * s[2]])
        with np.errstate(divide='ignore', invalid='ignore'):
            a, b = lo / r, hi / r
        n, f = np.minimum(a, b).max(-1), np.maximum(a, b).min(-1); hit = (n < f) & (n > 20) & (n < d); d = np.where(hit, n, d); c[hit] = rng.uniform(0.1, 0.8, 3)
    c *= np.random.default_rng(seed + 1).uniform(0.7, 1.2, (H, W, 1)); c[d > 2e5] = [0.5, 0.65, 0.85]
    return d, np.clip(c, 0, 1).astype('f4')


SCENES = {'tundra': tundra, 'town': lambda: boxes(90, 6000, 700, 128, 3), 'far': lambda: boxes(220, 60000, 2500, 4000, 5)}


def normals(d):
    p = rays() * d[..., None]; gx = np.gradient(p, axis=1); gy = np.gradient(p, axis=0); n = np.cross(gx, gy); n /= np.linalg.norm(n, axis=-1, keepdims=True) + 1e-20
    n = np.where((n * p).sum(-1, keepdims=True) > 0, -n, n); n = np.where(np.isfinite(n), n, [0, 0, -1.0])
    g = np.random.default_rng(9).normal(0, 1, (H, W, 3)); g = (g + np.roll(g, 1, 0) + np.roll(g, 1, 1) + np.roll(g, (1, 1), (0, 1))) / 2          # the roughness of a normal map
    n = n + g * 0.2 * np.clip(6000 / d[..., None], 0, 1); n /= np.linalg.norm(n, axis=-1, keepdims=True)
    m = -n; m = m / np.abs(m).sum(-1, keepdims=True); wrap = (1 - np.abs(m[..., 1::-1])) * np.where(m[..., :2] >= 0, 1, -1)
    return np.where(m[..., 2:] >= 0, m[..., :2], wrap) * 0.5 + 0.5


def whole(a, fill=0.0):
    """The game draws the smaller picture into the corner of a full one."""
    out = np.full((FULL[1], FULL[0]) + a.shape[2:], fill, a.dtype); out[:H, :W] = a; return out


def f11(v, bits):
    v = np.maximum(v, 0); e = np.clip(np.floor(np.log2(np.maximum(v, 1e-9))), -14, 15); m = np.round((v / 2.0 ** e - 1) * (1 << bits)); up = m == (1 << bits); e, m = e + up, np.where(up, 0, m)
    return np.where(v < 2.0 ** -14, 0, ((e + 15).astype('u4') << bits) | m.astype('u4')).astype('u4')


def frame(b, scene):
    d, c = SCENES[scene](); b.depth = d
    ndc = FAR / (FAR - NEAR) * (1 - NEAR / d)
    b.texture('depth', '2d', *FULL, 1, 1, 'r32f', whole(ndc, 1.0))
    b.texture('main', '2d', *FULL, 1, 1, 'rg11b10', whole(f11(c[..., 0], 6) | f11(c[..., 1], 6) << 11 | f11(c[..., 2], 5) << 22))
    n = normals(d); b.texture('normal', '2d', *FULL, 1, 1, 'rgb10', whole((np.round(n[..., 0] * 1023).astype('u4') | np.round(n[..., 1] * 1023).astype('u4') << 10 | (300 << 20) | (3 << 30)).astype('u4')))
    b.texture('motion', '2d', *FULL, 1, 1, 'rg16f')
    raw = np.fromfile(ROOT / 'features/Screen Space GI/Shaders/ScreenSpaceGI/fast_2uges.dds', '<u1'); b.texture('noise', '2d', 128, 8192, 1, 1, 'rg8', raw[-128 * 8192 * 2:])
    b.say('sampler point point clamp'); b.say('sampler linear linear clamp')


def constants(b, shader_of, frames, settings):
    """shader_of: {buffer: a compiled shader that has it}. One set for each frame that differs."""
    turn = np.eye(4); a, e = 0.6, -0.1; ca, sa, ce, se = np.cos(a), np.sin(a), np.cos(e), np.sin(e)
    right = [ca, -sa, 0]; ahead = [sa * ce, ca * ce, se]; up = np.cross(right, ahead); turn[:3, 0], turn[:3, 1], turn[:3, 2] = right, up, ahead    # view to world
    proj = np.array([[P00, 0, 0, 0], [0, P11, 0, 0], [0, 0, FAR / (FAR - NEAR), -NEAR * FAR / (FAR - NEAR)], [0, 0, 1, 0]])
    b.fill('b12', shader_of['PerFrame'], 'PerFrame', {'CameraView': turn.T, 'CameraViewInverse': turn, 'CameraProj': proj, 'CameraViewProj': proj @ turn.T, 'CameraProjUnjittered': proj, 'CameraPosAdjust': [100.0, 200.0, 300.0, 0.0], 'CameraPreviousPosAdjust': [100.0, 200.0, 300.0, 0.0]})
    b.fill('b5', shader_of['SharedData'], 'SharedData', {'CameraData': [FAR, NEAR, FAR - NEAR, FAR * NEAR], 'BufferDim': [FULL[0], FULL[1], 1 / FULL[0], 1 / FULL[1]]})
    b.ssgi = {'PrevInvViewMat': turn.T, 'NDCToViewMul': [2 / P00, -2 / P11, 0, 0], 'NDCToViewAdd': [-1 / P00, 1 / P11, 0, 0], 'TexDim': [float(v) for v in FULL], 'RcpTexDim': [1 / v for v in FULL],
              'FrameDim': [float(W), float(H)], 'RcpFrameDim': [1 / W, 1 / H], **settings}
    for f in range(frames):
        b.fill(f'b1_{f}', shader_of['SSGICB'], 'SSGICB', {**b.ssgi, 'FrameIndex': 100 + f})


FILES = {'depths': 'prefilterDepths.cs.hlsl', 'fetch': 'radianceDisocc.cs.hlsl', 'radiance': 'prefilterRadiance.cs.hlsl', 'normals': 'prefilterNormal.cs.hlsl', 'gi': 'gi.cs.hlsl', 'blur': 'blur.cs.hlsl'}


class Chain:
    """The passes of one version, with textures of its own."""
    def __init__(self, b, tag, files=None, defines=(), change=None):
        self.b, self.tag, self.count, self.spare = b, tag, {}, 'w' if 'spare' in defines else None
        for k, f in FILES.items():
            self.count[k] = b.shader(f'{tag}_{k}', f'ScreenSpaceGI/{(files or {}).get(k, f)}', ['TEMPORAL_DENOISER', 'GI', *[d for d in defines if d != 'spare'], *(['LINEAR_FILTER'] if k == 'depths' else [])], (change or {}).get(k, ()))
        for n, mips, fmt in (('w', 5, 'r16f'), ('rad', 5, 'rg11b10'), ('radt', 1, 'rg11b10'), ('nrm', 5, 'rg8'), ('y0', 1, 'rgba16f'), ('y1', 1, 'rgba16f'), ('c0', 1, 'rg16f'), ('c1', 1, 'rg16f'), ('ao0', 1, 'r8'), ('ao1', 1, 'r8'), ('sp0', 1, 'rgba16f'), ('sp1', 1, 'rgba16f'), ('ac0', 1, 'r8'), ('ac1', 1, 'r8'), ('geo', 1, 'rg11b10')):
            b.texture(f'{tag}_{n}', '2d', *FULL, 1, mips, fmt)
        self.ao = self.il = self.ac = 0

    def frame(self, f):
        b, t = self.b, self.tag; n = lambda s, i='': f'{t}_{s}{i}'; mips = lambda s: {f'u{i}': f'{t}_{s}@{i}' for i in range(5)}
        c = dict(b1=f'b1_{f}', b5='b5', b12='b12', s0='point', s1='linear'); half, eighth = ((W + 15) // 16, (H + 15) // 16), ((W + 7) // 8, (H + 7) // 8)
        ao, il, ac = self.ao, self.il, self.ac
        b.go(n('depths'), n('depths'), *half, t0='depth', **mips('w'), **c)
        b.go(n('fetch'), n('fetch'), *eighth, t0='main', t1=n('w'), t2='normal', t3=n('geo'), t4='motion', t5=n('ac', ac), t6=n('ao', ao), t7=n('y', il), t8=n('c', il), t9=n('sp', ao),
             u0=n('radt'), u1=n('ac', 1 - ac), u2=n('ao', 1 - ao), u3=n('y', 1 - il), u4=n('c', 1 - il), u5=n('sp', 1 - ao), **c)
        b.go(n('radiance'), n('radiance'), *half, t0=n('radt'), **mips('rad'), **c)
        ao, il, ac = 1 - ao, 1 - il, 1 - ac
        b.go(n('normals'), n('normals'), *half, t0='normal', **mips('nrm'), **c)
        b.go(n('gi'), n('gi'), *eighth, t0=n('w'), t1='normal', t2=n('rad'), t3='noise', t4=n('ac', ac), t5=n('y', il), t6=n('c', il), t7=n('sp', ao), t8=n('nrm'),
             u0=n('ao', 1 - ao), u1=n('y', 1 - il), u2=n('c', 1 - il), u3=n('sp', 1 - ao), u4=n('geo'), **c)
        ao, il = 1 - ao, 1 - il
        b.go(n('blur'), n('blur'), *eighth, t0=n('w'), t1='normal', t2=n('ac', ac), t3=n('y', il), t4=n('c', il), u0=n('ac', 1 - ac), u1=n('y', 1 - il), u2=n('c', 1 - il), **c)
        self.ao, self.il, self.ac = ao, 1 - il, 1 - ac

    def results(self):
        return {'ao': self.b.save(f'{self.tag}_ao{self.ao}'), 'y': self.b.save(f'{self.tag}_y{self.il}'), 'c': self.b.save(f'{self.tag}_c{self.il}')}


def run(scene, versions, frames=24, settings=None, repeat=240):
    """versions: {tag: Chain's own words}. -> depth, {tag: {pass: ms}}, {tag: {ao, y, c}}, {tag: instructions}"""
    b = Bench(); frame(b, scene); chains = {t: Chain(b, t, **k) for t, k in versions.items()}; first = next(iter(chains))
    constants(b, {'PerFrame': f'{first}_blur', 'SharedData': f'{first}_depths', 'SSGICB': f'{first}_gi'}, frames, {**EPIC, **(settings or {})})
    for f in range(frames):
        for c in chains.values():
            c.frame(f)
        b.say('run 1'); b.say('forget')
    out = {t: c.results() for t, c in chains.items()}
    for f in range(2):                                              # an even count of frames: the textures lie as they did
        for c in chains.values():
            c.frame(f)
    b.say(f'run {repeat}')
    times = b.run(); cost = {t: {k: times[f'{t}_{k}'][0] / 2 for k in FILES} for t in versions}
    return b.depth, cost, {t: {k: read()[:H, :W] for k, read in r.items()} for t, r in out.items()}, {t: c.count for t, c in chains.items()}


def light(scene, variants, settings=None, repeat=300, warm=8, sweep=1):
    """The light pass alone, every variant on the same frame. variants: {tag: dict(file=, change=, far=[directions, from])}. -> depth, {tag: (median, least,
    nine in ten) ms}, {tag: {ao, y, c}}. sweep: so many frames' noise one after the other (their mean is given back)."""
    b = Bench(); frame(b, scene); c = Chain(b, 'o')
    for t, v in variants.items():
        b.shader(f'v_{t}', f"ScreenSpaceGI/{v.get('file', FILES['gi'])}", ['TEMPORAL_DENOISER', 'GI'], v.get('change', ()))
    of = {'PerFrame': 'o_blur', 'SharedData': 'o_depths', 'SSGICB': 'o_gi'}; constants(b, of, warm + 1, {**EPIC, **(settings or {})})
    for f in range(warm):
        c.frame(f); b.say('run 1'); b.say('forget')
    c.frame(warm); at = max(i for i, l in enumerate(b.lines) if l.startswith('pass o_gi ')); rest = b.lines[at:]; del b.lines[at:]
    b.say('run 1'); b.say('forget'); own = rest[:next(i for i, l in enumerate(rest[1:], 1) if l.startswith('pass'))]
    out = {'u0': 'ao', 'u1': 'y', 'u2': 'c', 'u3': 's', 'u4': 'g'}; fmt = {'ao': 'r8', 'y': 'rgba16f', 'c': 'rg16f', 's': 'rgba16f', 'g': 'rg11b10'}; saved = {t: [] for t in variants}
    for t in variants:
        for n, f in fmt.items():
            b.texture(f'x_{t}_{n}', '2d', *FULL, 1, 1, f)
    for k in range(sweep):
        for j, v in enumerate(variants.values()):
            b.fill(f'x1_{j}', 'o_gi', 'SSGICB', {**b.ssgi, 'FrameIndex': 100 + warm + k, **({'pad': [float(x) for x in v['far']]} if 'far' in v else {})})
        for j, t in enumerate(variants):
            for l in own:
                w = l.split(); b.say(f'pass {t} v_{t} ' + ' '.join(w[3:]) if w[0] == 'pass' else f'{w[0]} x_{t}_{out[w[0]]}' if w[0] in out else f'b1 x1_{j}' if w[0] == 'b1' else l)
        b.say(f'run {repeat}'); [saved[t].append({n: b.save(f'x_{t}_{n}') for n in ('ao', 'y', 'c')}) for t in variants]; b.say('forget')
    times = b.run(); return b.depth, times, {t: {n: np.mean([one[n]()[:H, :W] for one in v], 0) for n in ('ao', 'y', 'c')} for t, v in saved.items()}


if __name__ == '__main__':
    ap = argparse.ArgumentParser(); ap.add_argument('scene', nargs='*'); ap.add_argument('--frames', type=int, default=24); ap.add_argument('--pictures')
    args = ap.parse_args()
    for scene in args.scene or SCENES:
        d, cost, pic, count = run(scene, {'official': {}}, args.frames)
        print(scene, 'dots nearer than 12,000 units %.0f in 100, further to 50,000 %.0f, sky and beyond %.0f' % ((d < 12000).mean() * 100, ((d >= 12000) & (d < 50000)).mean() * 100, (d >= 50000).mean() * 100))
        for t in cost:
            print(' ', t, ', '.join(f'{k} {v:.3f} ({count[t][k]})' for k, v in cost[t].items()), 'ms, together %.3f' % sum(cost[t].values()), 'AO mean %.3f, light mean %.4f' % (pic[t]['ao'].mean(), pic[t]['y'][..., 0].mean()))
        if args.pictures:
            from PIL import Image
            p = pathlib.Path(args.pictures); p.mkdir(parents=True, exist_ok=True)
            for t in pic:
                Image.fromarray((255 * (1 - np.clip(pic[t]['ao'][..., 0], 0, 1))).astype('u1')).save(p / f'{scene}-{t}-ao.png'); Image.fromarray((255 * np.clip(pic[t]['y'][..., 0] * 1.5, 0, 1) ** (1 / 2.2)).astype('u1')).save(p / f'{scene}-{t}-light.png')
