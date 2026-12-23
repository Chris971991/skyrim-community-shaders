# Dovakarn: the outside world seen from above, from the generated distant views themselves (.btr land, .bto objects), so what
# throws shade is exactly what a player sees far off.
#   solid   height of what stands on the ground without a gap under it (land, mountains, rocks, houses). What a bridge, an arch or
#           an overhanging slab holds up in the air is left out: its underside is seen, and the sun and the sky come in below it.
#   trees   one row a tree (x, y, foot, top, half its width, how much of its picture is leaves and wood, 0 to 1), from the
#           billboards of the middle ring and their texture
import concurrent.futures as cf, functools, pathlib, struct, subprocess, sys, tempfile
import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import lodmesh

SAMPLE = 16.0       # units between two samples of the drawing
TILE = 4            # cells
GAP = 220.0         # units of air under something before the sun is let through

VS = '''#version 430
in vec3 p; uniform vec4 box; out float z;
void main() { z = p.z; gl_Position = vec4((p.xy - box.xy) * box.zw * 2 - 1, 0, 1); }'''
FS = '''#version 430
in float z; out float c; uniform int up; uniform bool under; layout(binding=0) uniform sampler2D ceiling;
void main() {
	if (gl_FrontFacing != (up == 1)) discard;
	if (under && z > texelFetch(ceiling, ivec2(gl_FragCoord.xy), 0).x - 4.0) discard;
	c = z;
}'''
LOW = -1e9


def _objects(path):
    got = []
    for s in lodmesh.read(path.read_bytes()):
        if 'passthru' in s.name.lower():
            continue
        got.append((s.name, s.pos, s.tri))
    return path.name, got


def _land(path):
    world, level, x, y = lodmesh.place(path)
    got = []
    for s in lodmesh.read(path.read_bytes()):
        if s.name.lower() != 'land':
            continue
        # The land's own numbers run from the block's corner; at coarser levels they are in units of the level
        scale = level * 4096 / 16384 if s.pos[:, :2].max() <= 16384.5 and level != 4 else 1
        pos = s.pos * np.float32([scale, scale, 1]) + np.float32([x * 4096, y * 4096, 0])
        got.append((s.name, pos, s.tri))
    return path.name, got


TEXCONV = r'C:\tools\texconv\texconv.exe'
SIDE = 4096


@functools.lru_cache(None)
def _filled(texture):
    """Running sums of 'there is something here' over a tree atlas, SIDE dots a side, or None."""
    f = pathlib.Path(texture)
    if not f.is_file():
        return None
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([TEXCONV, '-nologo', '-y', '-m', '1', '-w', str(SIDE), '-h', str(SIDE), '-f', 'R8G8B8A8_UNORM', '-o', tmp, str(f)], capture_output=True)
        got = list(pathlib.Path(tmp).glob('*.[dD][dD][sS]'))
        if not got:
            return None
        b = got[0].read_bytes()
    a = np.frombuffer(b, np.uint8, SIDE * SIDE * 4, len(b) - SIDE * SIDE * 4).reshape(SIDE, SIDE, 4)[..., 3] >= 110
    return np.pad(np.cumsum(np.cumsum(a, 0, dtype=np.int64), 1), ((1, 0), (1, 0)))


def _fullness(sums, uv):
    """Share of each picture that is not see-through. uv: [picture][corner][2]."""
    lo = np.clip(uv.min(1) * SIDE, 0, SIDE - 1).astype(int); hi = np.clip(np.ceil(uv.max(1) * SIDE), lo + 1, SIDE).astype(int)
    x0, y0, x1, y1 = lo[:, 0], lo[:, 1], hi[:, 0], hi[:, 1]
    return (sums[y1, x1] - sums[y0, x1] - sums[y1, x0] + sums[y0, x0]) / ((x1 - x0) * (y1 - y0))


def _once(s):
    """The triangles of a shape, those drawn from both sides (the same three corners the other way round) only once, in their order."""
    corner = s.pos.round().astype(np.int64) @ np.array([1, 1 << 21, 1 << 42])
    _, first = np.unique(np.sort(corner[s.tri], 1), axis=0, return_index=True); return s.tri[np.sort(first)]


def _trees(path):
    data = path.parents[4]   # <Data>\\meshes\\terrain\\<world>\\Objects\\file
    rows = []
    for s in lodmesh.read(path.read_bytes()):
        if 'treepassthru' not in s.name.lower() or not len(s.tri):
            continue
        # A picture is two triangles over four corners; a tree is two pictures (or more) through one middle
        at, tri = 0, _once(s)
        pair = []
        while at + 1 < len(tri):
            if len(set(tri[at]) & set(tri[at + 1])) == 2:
                pair.append(at); at += 2
            else:
                at += 1
        if not pair:
            continue
        corners = np.stack([tri[pair], tri[np.array(pair) + 1]], 1)
        a = s.pos[corners].reshape(-1, 6, 3)
        sums = _filled(str(data / f'textures/dyndolod/lod/dyndolod_{path.name.split(".")[0].lower()}_alpha.dds'))
        full = np.full(len(a), 0.35) if sums is None else _fullness(sums, s.uv[corners].reshape(-1, 6, 2))
        lo, hi = a.min(1), a.max(1)
        width = np.hypot(hi[:, 0] - lo[:, 0], hi[:, 1] - lo[:, 1])
        mid = (lo + hi) / 2
        rows.append(np.column_stack([mid[:, 0], mid[:, 1], lo[:, 2], hi[:, 2], width / 2, full]))
    if not rows:
        return np.zeros((0, 6), np.float32)
    got = merge_trees(np.concatenate(rows).astype(np.float32)); many = sum(len(_once(s)) for s in lodmesh.read(path.read_bytes()) if 'treepassthru' in s.name.lower())
    if many > 24 * len(got):
        raise RuntimeError(f'{path.name}: {many} triangles for {len(got)} trees: this ring holds whole trees, not pictures of them. Take the trees from a set whose second ring has pictures (--trees).')
    return got


def planted(trees, rows, small=250.0):
    """Trees with those of a list [x, y, z, ...] added, each as tall, wide and full as the nearest conifer there is."""
    model = trees[(trees[:, 5] > 0.3) & (trees[:, 3] - trees[:, 2] > small)]; at = np.asarray([r[:3] for r in rows], np.float32); out = np.zeros((len(at), 6), np.float32)
    for k in range(0, len(at), 256):
        near = model[np.argmin((at[k:k + 256, None, 0] - model[None, :, 0]) ** 2 + (at[k:k + 256, None, 1] - model[None, :, 1]) ** 2, 1)]
        out[k:k + 256] = np.column_stack([at[k:k + 256], at[k:k + 256, 2] + near[:, 3] - near[:, 2], near[:, 4], near[:, 5]])
    return np.concatenate([trees, out])


def merge_trees(rows):
    """One row for each tree: its pictures follow each other in the file, stand on one spot and are as tall as each other."""
    if len(rows) < 2:
        return rows
    away = np.hypot(*(rows[1:, :2] - rows[:-1, :2]).T)
    tall = rows[:, 3] - rows[:, 2]
    same = (away < 0.6 * np.minimum(rows[1:, 4], rows[:-1, 4])) & (np.abs(rows[1:, 3] - rows[:-1, 3]) < 0.2 * tall[1:])
    group = np.concatenate([[0], np.cumsum(~same)])
    out = np.zeros((group[-1] + 1, rows.shape[1]), np.float32)
    n = np.bincount(group)
    for c in range(rows.shape[1]):
        out[:, c] = np.bincount(group, rows[:, c].astype(np.float64)) / n
    return out


def world_files(world, objects, land):
    o = sorted((pathlib.Path(objects) / world / 'Objects').glob(f'{world}.4.*.bto'))
    l = sorted((pathlib.Path(land) / world).glob(f'{world}.4.*.btr'))
    t = sorted((pathlib.Path(objects) / world / 'Objects').glob(f'{world}.8.*.bto'))
    return o, l, t


def draw(world, objects, land, workers=12, log=print, trees_from=None):
    """(heights at SAMPLE*4 = 64 units a point as [y][x] from the south west, land alone, first cell x, first cell y, trees)"""
    import moderngl
    of, lf, tf = world_files(world, objects, land)
    if trees_from:
        tf = world_files(world, trees_from, land)[2]
    with cf.ProcessPoolExecutor(workers) as ex:
        got = {lodmesh.place(pathlib.Path(n))[2:]: s for n, s in ex.map(_objects, of)}
        ground = {lodmesh.place(pathlib.Path(n))[2:]: s for n, s in ex.map(_land, lf)}
        trees = list(ex.map(_trees, tf, chunksize=16))
    trees = np.concatenate(trees) if trees else np.zeros((0, 6), np.float32)
    x0 = min(k[0] for k in ground); y0 = min(k[1] for k in ground)
    x1 = max(k[0] for k in ground) + TILE; y1 = max(k[1] for k in ground) + TILE
    log(f'{world}: {len(got)} object blocks, {len(ground)} land blocks, {len(trees)} trees, cells {x0},{y0} to {x1},{y1}')

    gl = moderngl.create_standalone_context(require=430)
    n = int(TILE * 4096 / SAMPLE)
    prog = gl.program(vertex_shader=VS, fragment_shader=FS)
    targets = [gl.texture((n, n), 1, dtype='f4') for _ in range(4)]
    frames = [gl.framebuffer([t]) for t in targets]

    drawn = {}  # block -> [(lo, hi, vao)]
    def load(where, blocks):
        for k, shapes in blocks.items():
            for name, pos, tri in shapes:
                vbo = gl.buffer(pos.astype('f4').tobytes()); ibo = gl.buffer(tri.astype('i4').tobytes())
                vao = gl.vertex_array(prog, [(vbo, '3f', 'p')], ibo)
                where.setdefault(k, []).append((pos.min(0), pos.max(0), vao))
    things, lands = {}, {}
    load(things, got); load(lands, ground)

    step = 4
    m = n // step
    H = np.full(((y1 - y0) // TILE * m, (x1 - x0) // TILE * m), np.nan, np.float32)
    L = H.copy()
    gaps = 0

    gl.enable(moderngl.BLEND); gl.blend_equation = moderngl.MAX; gl.blend_func = moderngl.ONE, moderngl.ONE
    gl.disable(moderngl.CULL_FACE)
    def layer(i, vaos, up, ceiling=None):
        frames[i].use(); frames[i].clear(LOW)
        prog['up'] = up; prog['under'] = ceiling is not None
        if ceiling is not None:
            targets[ceiling].use(0)
        for v in vaos:
            v.render()
        return np.frombuffer(targets[i].read(), 'f4').reshape(n, n).copy()

    for ty in range(y0, y1, TILE):
        for tx in range(x0, x1, TILE):
            if (tx, ty) not in lands:
                continue
            lo = np.float32([tx, ty]) * 4096; hi = lo + TILE * 4096
            prog['box'] = (float(lo[0]), float(lo[1]), 1 / (TILE * 4096), 1 / (TILE * 4096))
            near = [v for dx in range(-2, 3) for dy in range(-2, 3) for a, b, v in things.get((tx + dx * TILE, ty + dy * TILE), [])
                    if a[0] < hi[0] and b[0] > lo[0] and a[1] < hi[1] and b[1] > lo[1]]
            here = [v for _, _, v in lands[(tx, ty)]]
            bare = layer(0, here, 1)
            top = layer(1, here + near, 1)
            if near:
                # From the top down: a roof seen from below with air under it holds nothing up to the sun
                for _ in range(3):
                    under = layer(2, near, 0, 1)
                    floor = layer(3, here + near, 1, 2)
                    floor = np.maximum(floor, bare)
                    open_ = (under > LOW / 2) & (under - floor > GAP) & (under > bare + GAP) & (floor > LOW / 2)
                    if not open_.any():
                        break
                    gaps += int(open_.sum())
                    top = np.where(open_, floor, top)
                    targets[1].write(top.astype('f4').tobytes())
            j, i = (ty - y0) // TILE * m, (tx - x0) // TILE * m
            for a, where in ((top, H), (bare, L)):
                a = np.where(a < LOW / 2, np.nan, a).reshape(m, step, m, step)
                with np.errstate(all='ignore'):
                    where[j:j + m, i:i + m] = np.nanmean(a.transpose(0, 2, 1, 3).reshape(m, m, -1), 2)
    log(f'{world}: air under something at {gaps * SAMPLE * SAMPLE / 4096 / 4096:.2f} cells\' worth of ground')
    gl.release()
    return H, L, x0, y0, trees


if __name__ == '__main__':
    import argparse, time
    ap = argparse.ArgumentParser()
    ap.add_argument('--world', default='Tamriel')
    ap.add_argument('--objects', required=True, help='...\\meshes\\terrain of the DynDOLOD output')
    ap.add_argument('--land', required=True, help='...\\meshes\\terrain of the xLODGen output')
    ap.add_argument('--out', required=True, help='.npz')
    a = ap.parse_args()
    t = time.time()
    H, L, x0, y0, trees = draw(a.world, a.objects, a.land)
    np.savez(a.out, solid=H, land=L, x0=x0, y0=y0, trees=trees)
    print(f'{time.time() - t:.1f} s, {H.shape}, solid {np.nanmin(H):.0f} to {np.nanmax(H):.0f}, land to {np.nanmax(L):.0f}, holes {np.isnan(H).sum()}')
