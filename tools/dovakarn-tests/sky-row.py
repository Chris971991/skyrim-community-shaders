"""Dovakarn (2026-12-23): how soon a probe of Community Shaders' skylighting gives the right light, without the game: its row of directions, the four
quarters of its height map in turn and its shader's sum (UpdateProbesCS.hlsl: a running average, faded in from open sky over 15 looks),
in six made up places whose true light is worked out from a million directions.  python tools/dovakarn-tests/sky-row.py"""
import numpy as np
A = np.array([0.245122333753, 0.430159709002]); LOOKS = 255; RUNS = 400
rng = np.random.default_rng(5)
def dirs(p):
    p = p % 1.0; r = np.sqrt(p[..., 0]); a = p[..., 1] * 2 * np.pi
    return np.stack([r * np.cos(a), r * np.sin(a), np.sqrt(np.maximum(0, 1 - r * r))], -1)
def sh(d): return np.stack([np.full(d.shape[:-1], 0.28209479), -0.48860251 * d[..., 1], 0.48860251 * d[..., 2], -0.48860251 * d[..., 0]], -1)
PLACES = {
    'by a wall 35 degrees high': lambda d: ~((np.abs(np.arctan2(d[..., 1], d[..., 0])) < 1.22) & (d[..., 2] < 0.574)),
    'close under a tall wall': lambda d: d[..., 0] < 0.25 * d[..., 2],
    'an alley': lambda d: np.abs(d[..., 0]) < 0.5 * d[..., 2],
    'under an eave': lambda d: ~((d[..., 2] > 0.55) & (d[..., 0] > -0.2)),
    'a hole in a roof': lambda d: d[..., 2] > 0.9,
    'under a tree': lambda d: np.sin(9 * np.arctan2(d[..., 1], d[..., 0])) * np.sin(14 * d[..., 2]) > -0.1,
}
def light(c, n):  # what a surface facing n gets, 0 to 1
    k = np.array([0.28209479, 0.66666667 * 0.48860251, 0.66666667 * 0.48860251, 0.66666667 * 0.48860251])
    return (c * k * np.array([1, -n[1], n[2], -n[0]])).sum(-1)
u = (np.arange(1024) + .5) / 1024; D = dirs(np.stack(np.meshgrid(u, u), -1)); UNIT = np.array([np.sqrt(4 * np.pi), 0, 0, 0]); n = np.arange(1, LOOKS + 1)
def error(step):
    """rms error of the light over places, ways to face and starts, after 1..255 looks of the probe's own; step: points between two of them"""
    total = np.zeros(LOOKS)
    for f in PLACES.values():
        truth = (sh(D) * f(D)[..., None] * 4 * np.pi).mean((0, 1)); start = rng.random((RUNS, 1, 1)) + rng.integers(0, 250, RUNS)[:, None, None] * A
        d = dirs(start + (np.arange(LOOKS) * step)[None, :, None] * A); average = np.cumsum(sh(d) * f(d)[..., None] * 4 * np.pi, 1) / n[None, :, None]
        fade = (np.minimum(15, n) / 15)[None, :, None]; shown = UNIT * (1 - fade) + average * fade
        for way in ([0, 0, 1], [-1, 0, 0]): total += ((light(shown, way) - light(truth, way)) ** 2).mean(0)
    return 100 * np.sqrt(total / len(PLACES) / 2)
if __name__ == '__main__':
    old, even = error(4), error(1); at = lambda e, looks: e[max(1, min(LOOKS, int(looks))) - 1]
    print('light off by, in hundredths of full sky light, after N looks of the probe itself')
    print('  %-34s' % 'looks', *('%6d' % k for k in (8, 15, 25, 37, 51, 75, 100, 150, 255)))
    for name, e in (('a new point for each quarter (0)', old), ('one point for all four (1)', even)): print('  %-34s' % name, *('%6.1f' % at(e, k) for k in (8, 15, 25, 37, 51, 75, 100, 150, 255)))
    print('the same by frames since the ground came in at the edge, 5,000 units off (a run at 60 FPS: 6.2 units a frame, 800 frames)')
    print('  %-34s' % 'frames', *('%6d' % k for k in (100, 200, 300, 400, 600, 800)))
    for name, e, every in (('as it is: every frame, 0', old, 1), ('every 4th frame, 0', old, 4), ('every 4th frame, 1', even, 4), ('every 2nd frame, 1', even, 2), ('every frame, 1', even, 1)):
        print('  %-34s' % name, *('%6.1f' % at(e, k / 4 / every) for k in (100, 200, 300, 400, 600, 800)))
