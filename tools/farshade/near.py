# Dovakarn: is anything near a player wrongly dark? Walks the real far shadow shader (FarShadowCS.hlsl) round the places where that
# could go wrong and asks the game's own lookup (Terrain Shadows') about them, at five hours, with and without Terrain Shadows' own land.
# Places: the squares of the world with the most ground under a roof, a bridge, an arch or overhanging rock (found in the map, so towns,
# forts and gates come by themselves), the steepest ones, and some by chance. Two people are asked for at every point: one on the
# lowest ground there, one on top of whatever stands there.
#   python tools/farshade/near.py --map Tamriel.64.far --drawn Tamriel.npz [--places 10] [--end 12000] [--plant]
# --plant: the old fault back in (roofs counted as ground near the camera); the check must then fail.
import argparse, sys
import numpy as np
import far


def squares(solid, land, n, seed=7):
    """Middle points (map index y, x) of n squares of each kind, 4,096 units wide, no two next to each other."""
    k = 64; h, w = (v // k * k for v in solid.shape); cut = lambda a: a[:h, :w].reshape(h // k, k, w // k, k)
    known = cut((land > -1e4).astype(np.float32)).mean((1, 3)) == 1
    over = cut((solid - land > 300).astype(np.float32)).mean((1, 3)) * known; steep = cut(land).max((1, 3)) - cut(land).min((1, 3)); steep[~known] = 0
    rng = np.random.default_rng(seed); taken, out = np.zeros(over.shape, bool), []
    for kind, score in (('under something', over), ('steep', steep), ('by chance', rng.random(over.shape) * known)):
        score = score.copy(); score[:4] = score[-4:] = 0; score[:, :4] = score[:, -4:] = 0
        for _ in range(n):
            j, i = np.unravel_index(np.argmax(np.where(taken, -1, score)), score.shape); taken[max(j - 1, 0):j + 2, max(i - 1, 0):i + 2] = True
            out.append((kind, j * k + k // 2, i * k + k // 2))
    return out


def seen(solid, i, j, z, way, high, soft, start, step=64, lower=100):
    """How much of the sun (0..1) is seen from heights z over the points, past all that stands further off than start: worked out plainly
    in the heights, step by step. high: the sun's height in radians, soft: half its width. lower: so much lower than drawn things count."""
    horizon = np.full(len(i), -1e9, np.float32); top = solid.max(); lowest = np.tan(max(high - soft, 0.03))
    for r in np.arange(start, min((top - z.min()) / lowest, 200000), step):
        a, b = (i + way[0] * r / 64).astype(int), (j + way[1] * r / 64).astype(int); ok = (a >= 0) & (b >= 0) & (a < solid.shape[1]) & (b < solid.shape[0])
        horizon[ok] = np.maximum(horizon[ok], (solid[b[ok], a[ok]] - lower - z[ok]) / r)
    return 1 - np.clip((np.arctan(horizon) - (high - soft)) / (2 * soft), 0, 1)


def clock(hour):
    return f'{int(hour):2d}:{int(hour % 1 * 60):02d}'


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--map', required=True); ap.add_argument('--drawn', required=True); ap.add_argument('--places', type=int, default=10)
    ap.add_argument('--end', type=float, default=12000); ap.add_argument('--soft', type=float, default=2.0); ap.add_argument('--plant', action='store_true'); a = ap.parse_args()
    d = np.load(a.drawn); solid, land, x0, y0 = d['solid'].astype(np.float32), d['land'].astype(np.float32), int(d['x0']) * 4096, int(d['y0']) * 4096; gpu = far.Gpu(a.map)
    if a.plant:
        f = gpu.shaders / 'FarShade' / 'FarShadowCS.hlsl'; t = f.read_text(); assert t.count('HeightRange.x - 256.0), bottom, farAway)') == 1
        f.write_text(t.replace('bottom = lerp(min(bottom, HasLand ? land.x : HeightRange.x - 256.0), bottom, farAway);', ''))
    head = gpu.head; step = head[2] if isinstance(head[2], float) else 128; w, h = head[7], head[8]; every = round((d['x1'] - d['x0']) * 64 / w) if 'x1' in d else round(solid.shape[1] / w)
    coarse = np.where(land[::every, ::every] > -1e4, land[::every, ::every], 0)[:h, :w]
    n = int(0.59 * a.end / 64); yy, xx = np.mgrid[-n:n + 1:3, -n:n + 1:3]; near = np.hypot(xx, yy) < n; xx, yy = xx[near], yy[near]; worst, sums = 0, {}
    for kind, j, i in squares(solid, land, a.places):
        jj, ii = np.clip(yy + j, 0, solid.shape[0] - 1), np.clip(xx + i, 0, solid.shape[1] - 1); low, top = np.minimum(solid, land)[jj, ii], np.maximum(solid, land)[jj, ii]; ok = low > -1e4; jj, ii, low, top = jj[ok], ii[ok], low[ok], top[ok]
        base = np.column_stack([ii * 64 + x0 + 32, jj * 64 + y0 + 32]).astype(np.float32); camera = (i * 64 + x0, j * 64 + y0)
        for hour in (8, 10, 12.75, 16, 18):
            sun = far.sun_at(hour, 'south'); z = np.concatenate([low, top]) + 60; two = lambda v: np.tile(v, 2)
            true = seen(solid, two(ii), two(jj), z, sun[:2] / np.hypot(*sun[:2]), np.arcsin(sun[2]), np.radians(a.soft), 2600)
            for with_land in (False, True):
                gpu.shadow(sun=sun, camera=camera, end=a.end, soft=a.soft, land=coarse if with_land else None)
                p = np.column_stack([np.tile(base, (2, 1)), z]); s, _ = gpu.light(p, np.tile([0, 0, 1.0], (len(p), 1)))
                wrong = s < true - 0.35; share = 100 * wrong.mean(); worst = max(worst, share); t = sums.setdefault((kind, hour), [[], []]); t[0].append(100 * (s < 0.5).mean()); t[1].append(share)
                if share > 1:
                    print(f'  {kind} at {camera[0]:.0f}, {camera[1]:.0f}, {clock(hour)}, {"with" if with_land else "without"} the land: {share:.1f}% wrongly dark')
    for (kind, hour), (dark, wrong) in sums.items():
        print(f'{kind:16s} {clock(hour)}  {np.mean(dark):5.1f}% in the shade of something far off, too dark by more than 0.35 of the sun: {np.mean(wrong):.2f}% (worst place {np.max(wrong):.2f}%)')
    print('PASS' if worst <= 1 else 'FAIL', f'worst {worst:.2f}%'); return int(worst > 1)


if __name__ == '__main__':
    sys.exit(main())
