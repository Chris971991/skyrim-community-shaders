"""Dovakarn (2026-12-23): the soft copy of the sun's shadow map (VolumetricShadows' DownsampleMip0 and Mip1) without the game: Community Shaders' shader beside ours
(DownsampleShadowDovakarn.hlsl), then the real blur over both, on a made up wood of 8192 x 8192 texels. Says what each costs and how much sun a place
under it gets by each, and plants faults in ours, each of which has to be found. Offline.   python tools/card/shade.py [--no-faults]"""
import sys
import numpy as np
from scipy.ndimage import convolve1d
from bench import Bench

FOLDER, SIZE, OFFICIAL, OURS = 'VolumetricShadows/', 8192, 'DownsampleShadowCS.hlsl', 'DownsampleShadowDovakarn.hlsl'
GAUSS = np.array([0.009302, 0.028002, 0.065984, 0.121703, 0.175713, 0.198596, 0.175713, 0.121703, 0.065984, 0.028002, 0.009302])
FAULTS = {
    'the parts change places': ('static const uint CASCADE = 1;', 'static const uint CASCADE = 0;'),
    'the second map is forgotten': ('min(InputTexture.GatherRed(LinearSampler, place), ESRAMShadow.GatherRed(LinearSampler, place))', 'InputTexture.GatherRed(LinearSampler, place)'),
    'the far part looks at one corner': ('((look >> 4) & 1) * 8 + inBlock * 2', 'inBlock * 2'),
    'the near part looks at one quarter': ('quarter * 16', 'quarter * 0'),
    'a dot too far': ('spot * ACROSS + quarter', '(spot + 1) * ACROSS + quarter'),
    'the second dot of a group is lost': ('uint2(look >> 5, 0)', '0'),
    'the mean of half the looks': ('i < count; i++', 'i < count / 2; i++'),
    'no square': ('dot(depths, depths) * 0.25', 'dot(depths, 0.25)'),
}


def wood(seed=1):
    """Two parts, the near one with large trees and the far one with small. 0: near the sun, 1: far from it."""
    rng = np.random.default_rng(seed); n = 2048; y, x = np.mgrid[0:n, 0:n].astype('f4') / n * 2 * np.pi; out = []
    for trees, big in ((260, 110), (5000, 24)):
        a = 0.6 + 0.08 * np.sin(x) * np.cos(2 * y) + 0.03 * np.sin(5 * x + 3 * y)
        for cx, cy, r, top in zip(rng.integers(0, n, trees), rng.integers(0, n, trees), rng.uniform(0.3, 1, trees) * big, rng.uniform(0.02, 0.12, trees)):
            r = int(r) + 2; at = np.ix_(np.arange(cy - r, cy + r) % n, np.arange(cx - r, cx + r) % n); g = np.hypot(*np.mgrid[-r:r, -r:r]) / r
            a[at] = np.where((g < 1) & (rng.random((2 * r, 2 * r)) < 1.1 - 0.6 * g), a[at] - top * (1.2 - g), a[at])
        a = np.kron(np.tile(a, (2, 2)), np.ones((2, 2), 'f4')); out.append(np.clip(a + rng.normal(0, 0.0004, a.shape).astype('f4'), 0, 1))
    return (np.stack(out) * 65535).astype('<u2')


def second():
    """The other map the engine keeps for the light shafts, smaller here: open but for one roof."""
    a = np.full((2, SIZE // 4, SIZE // 4), 65535, '<u2'); a[:, 700:900, 300:800] = int(0.3 * 65535); return a


def meant(maps, other, dots):
    """The mean of all texels under each dot, blurred as the shader does it."""
    a = np.minimum(maps, np.kron(other, np.ones((4, 4), '<u2'))).astype('f8') / 65535; k = SIZE // dots; m = np.stack([a, a * a], -1).reshape(dots, k, dots, k, 2).mean((1, 3))
    return convolve1d(convolve1d(m, GAUSS, 0, mode='nearest'), GAUSS, 1, mode='nearest')


def lit(moments, depth):
    """VolumetricShadows.hlsli: how much sun a place at that depth gets."""
    v = np.maximum(moments[..., 1] - moments[..., 0] ** 2, 1e-5); d = depth - moments[..., 0]; return np.where(d <= 0, 1, v / (v + d * d))


def apart(a, b):
    """Between two soft maps, for places a little and far under the leaves: how much sun they differ by, on the mean and at the 1000th worst dot in a million."""
    e = np.stack([np.abs(lit(a, a[..., 0] + off) - lit(b, a[..., 0] + off)) for off in (0.002, 0.01, 0.03, 0.08)]); return e.mean(), np.percentile(e, 99.9)


def run(maps, other, variants, repeat=200):
    """variants {tag: (file, change)} -> times, {tag: [the far part's means, the near part's]} after the blur"""
    b = Bench(); b.texture('sun', 'array', SIZE, SIZE, 2, 1, 'r16', maps); b.texture('second', 'array', SIZE // 4, SIZE // 4, 2, 1, 'r16', other); b.say('sampler lin linear clamp')
    b.shader('h', FOLDER + 'BlurShadowCS.hlsl', ['BLUR_HORIZONTAL']); b.shader('v', FOLDER + 'BlurShadowCS.hlsl', ['BLUR_VERTICAL'])
    for t, (f, change) in variants.items():
        for m in (0, 1):
            b.shader(f'{t}{m}', FOLDER + f, [f'DOWNSAMPLE_SHADOW_MIP{m}'], change)
        b.texture(f'copy_{t}', '2d', 512, 512, 1, 2, 'rg16'); b.texture(f'temp_{t}', '2d', 512, 512, 1, 2, 'rg16')
    for t, (f, _) in variants.items():
        for m, dots in ((0, 512), (1, 256)):
            groups = (SIZE // 16, SIZE // 16) if f == OFFICIAL else ((256, 512), (256, 256))[m]           # as VolumetricShadows.cpp has it
            b.go(f'{t}_mip{m}', f'{t}{m}', *groups, 1, t0='sun', t1='second', s0='lin', u0=f'copy_{t}@{m}')
            b.go(f'{t}_blur', 'h', (dots + 127) // 128, dots, 1, t0=f'copy_{t}@{m}', u0=f'temp_{t}@{m}'); b.go(f'{t}_blur', 'v', dots, (dots + 127) // 128, 1, t0=f'temp_{t}@{m}', u0=f'copy_{t}@{m}')
    b.say(f'run {repeat}'); saved = {t: [b.save(f'copy_{t}', m) for m in (0, 1)] for t in variants}; times = b.run()
    return times, {t: [r() for r in v] for t, v in saved.items()}


def wrong(soft, goal):
    out = []
    for m, word, most in ((0, 'far', (0.005, 0.05)), (1, 'near', (0.006, 0.05))):
        mean, worst = apart(goal[m], soft['ours'][m])
        if mean > most[0] or worst > most[1]:
            out.append(f'{word} part: the sun differs by {mean:.4f} on the mean, {worst:.3f} at its worst')
        if (soft['ours'][m] != soft['again'][m]).any():
            out.append(f'{word} part: not the same twice')
    return out


if __name__ == '__main__':
    maps, other = wood(), second(); goal = [meant(maps[1], other[1], 512), meant(maps[0], other[0], 256)]
    times, soft = run(maps, other, {'official': (OFFICIAL, ()), 'official2': (OFFICIAL, ()), 'ours': (OURS, ()), 'again': (OURS, ())}); bad = wrong(soft, goal)
    for t, word in (('official', "Community Shaders'"), ('ours', 'ours')):
        print(f'{word}: far part {times[t + "_mip0"][0]:.3f} ms, near part {times[t + "_mip1"][0]:.3f}, blur {times[t + "_blur"][0]:.3f}; the sun is off by', ', '.join('%.4f (worst %.3f) in the %s part' % (*apart(goal[m], soft[t][m]), w) for m, w in ((0, 'far'), (1, 'near'))))
    print('two runs of the same map: dots that differ in the near part,', *('%s %.1f in 100' % (w, (soft[a][1] != soft[b][1]).any(-1).mean() * 100) for w, a, b in (("Community Shaders'", 'official', 'official2'), ('ours', 'ours', 'again'))))
    print('FAILED: ' + '; '.join(bad) if bad else 'ours holds'); failed = len(bad)
    if '--no-faults' not in sys.argv and not failed:
        for name, change in FAULTS.items():
            w = wrong(run(maps, other, {'ours': (OURS, [change]), 'again': (OURS, [change])}, 1)[1], goal); failed += not w; print(('found: ' if w else 'NOT FOUND: ') + name + (f' ({w[0]})' if w else ''), flush=True)
    print(f'{failed} failed'); sys.exit(1 if failed else 0)
