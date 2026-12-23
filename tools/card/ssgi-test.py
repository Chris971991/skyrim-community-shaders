"""Dovakarn (2026-12-23): holds our light pass of Screen Space GI (giDovakarn.cs.hlsl) against Community Shaders' own, dot by dot on this PC's graphics
card, over a tundra, a town and a far land, and then plants faults in ours, each of which has to be found. Offline: no game.
    python tools/card/ssgi-test.py [--no-faults] [a part of a fault's name ...]"""
import sys
import numpy as np
import ssgi

OURS, FAR = 'giDovakarn.cs.hlsl', 12000.0
FAULTS = {
    'the thickness is forgotten': ('(dv - Thickness) * rsqrt', '(dv - 0.5 * Thickness) * rsqrt'),
    'the back of the light is as thin as the hollows': ('(dv - 300) * rsqrt(dd + 300 * (300 - 2 * dv))', '(dv - Thickness) * rsqrt(dd + Thickness * (Thickness - 2 * dv))'),
    'the two sides are the same one': ('LookAt(centreTex + omegaTex * s, float3(centreRay + omegaRay * s, 1)', 'LookAt(centreTex - omegaTex * s, float3(centreRay - omegaRay * s, 1)'),
    'the place does not fit the depth': ('float3(centreRay - omegaRay * s, 1)', 'float3(centreRay - 0.9 * omegaRay * s, 1)'),
    'too much is left out': ('front <= 0.07 : front >= 0.93', 'front <= 0.2 : front >= 0.8'),
    'what is a little way off is left out': ('dd > 12000.0 * 12000.0', 'dd > 400.0 * 400.0'),
    'the edge of the picture is not seen': ('min(AORadius, float2(', '(AORadius + 0 * float2('),
    'the light is not turned': ('mul((float3x3)FrameBuffer::CameraViewInverse, way * share)', '(way * share)'),
    'light from faces that look away': ('along + dot(centre, normalSample) > 0 ? rcpLength : -rcpLength', 'along + dot(centre, normalSample) > 0 ? rcpLength : rcpLength'),
    'the same light twice': ('bits.y & ~bitmaskGI', 'bits.y'),
    'the colour is too strong': ('o_currCoCg = yCoCg.yz * GISaturation', 'o_currCoCg = yCoCg.yz'),
    'the light is too strong': ('4 * Math::PI * 0.03125', '4.1 * Math::PI * 0.03125'),
    'red counts as green': ('float3(0.25, 0.5, 0.25)', 'float3(0.5, 0.25, 0.25)'),
    'too sharp a level of the picture': ('max(mipLevel, 1)', 'mipLevel'),
    'fewer steps instead of fewer directions': ('step < NumSteps; step++', 'step < (viewspaceZ > FarFrom ? 5 : NumSteps); step++'),
    'fewer directions near by too': ('(viewspaceZ - FarFrom) / (0.5 * FarFrom)', '(viewspaceZ - 0.1 * FarFrom) / (0.5 * FarFrom)'),
    'a cosine a hair over one': ('fastSqrtNR0(1.000001 - x)', 'fastSqrtNR0(1 - x)'),
    'fewer directions, divided by all': ('rcpNumSlices = rcp((float)slices)', 'rcpNumSlices = rcp((float)NumSlices)'),
}


# Community Shaders' own, its cosines held between -1 and 1: rounding puts some a hair over, and its quick root then turns a whole direction of the dot
HELD = [(f'FastMath::ACos(dot({n}, viewVec))', f'FastMath::ACos(clamp(dot({n}, viewVec), -1, 1))') for n in ('sampleHorizonVec', 'sampleBackHorizonVec', 'sampleBackHorizonVecGI')]


def share(a, b, where, least):
    return (np.abs(a - b)[where].max(-1) > least).mean() * 100


def wrong(d, official, same, far):
    """What does not hold, in words. same: ours with as many directions everywhere; far: as players get it."""
    out = []; near, off, seen = d < FAR, d >= FAR, d < 50000
    for name, pic, where in (('all as near by', same, seen), ('as served, nearer than 12,000 units', far, near)):
        if where.sum() < 1000:
            continue
        for k, least, word in (('ao', 1.5 / 255, 'hollows'), ('y', 0.004, 'light'), ('c', 0.004, 'colour')):
            s = share(pic[k], official[k], where, least); m = (pic[k][where][:, 0].mean() - official[k][where][:, 0].mean()) / max(np.abs(official[k][where][:, 0]).mean(), 1e-4) * 100
            if s > 0.3 or abs(m) > 0.4:
                out.append(f'{name}: {word} differs in {s:.2f} of 100 dots, by {m:+.2f} in 100 on the whole')
    band = off & seen
    if band.sum() > 20000:
        a, b = official['ao'][band].mean(), far['ao'][band].mean()
        if abs(b - a) > 0.004:                                      # one step of the 255 the hollows are kept in
            out.append(f'far off the hollows go from {a:.4f} to {b:.4f}')
        a, b = official['y'][band][:, 0].mean(), far['y'][band][:, 0].mean()
        if abs(b / a - 1) > 0.01:
            out.append(f'far off the light is {b / a * 100 - 100:+.1f} in 100')
    return out


def frames(scene, change=(), repeat=1, sweep=4):
    return ssgi.light(scene, {'official': {}, 'same': dict(file=OURS, change=change), 'far': dict(file=OURS, change=change, far=[4, FAR])}, repeat=repeat, sweep=sweep, warm=0)                                     # a first frame: this frame's light alone, nothing kept from before


def turned(scene, change=()):
    """Near dots of one frame of which a whole direction (an eighth) is other than it should be."""
    d, _, p = ssgi.light(scene, {'held': dict(change=HELD), 'same': dict(file=OURS, change=change)}, repeat=1, warm=0)
    many = int((np.abs(p['same']['ao'] - p['held']['ao'])[d < FAR] > 0.1).sum())
    return many, [f'a whole direction is wrong in {many} near dots'] if many > 15 else []


if __name__ == '__main__':
    failed = 0
    for scene in ssgi.SCENES:
        d, t, p = frames(scene, repeat=200); many, odd = turned(scene); bad = wrong(d, p['official'], p['same'], p['far']) + odd; failed += bool(bad); o = t['official'][0]
        print(f"{scene}: {'FAILED ' + '; '.join(bad) if bad else 'the same picture'}. Community Shaders' {o:.3f} ms, ours {t['same'][0]:.3f} ({t['same'][0] / o * 100:.0f} in 100), with fewer directions far off {t['far'][0]:.3f} ({t['far'][0] / o * 100:.0f} in 100); a whole direction other in {many} near dots", flush=True)
    only = [a for a in sys.argv[1:] if not a.startswith('--')]
    if '--no-faults' not in sys.argv and not failed:
        for name, change in FAULTS.items():
            if only and not any(o in name for o in only):
                continue
            found = next((f'{s}: {w[0]}' for s in ssgi.SCENES if (w := (lambda r: wrong(r[0], r[2]['official'], r[2]['same'], r[2]['far']))(frames(s, [change])) or turned(s, [change])[1])), None)
            failed += not found; print(('found: ' if found else 'NOT FOUND: ') + name + (f' ({found})' if found else ''), flush=True)
    print(f'{failed} failed'); sys.exit(1 if failed else 0)
