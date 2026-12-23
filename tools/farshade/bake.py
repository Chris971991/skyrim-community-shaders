# Dovakarn: bakes one world's far shade map (src/Dovakarn/FarShade.h) out of the generated distant views, so what throws shade is
# exactly what a player sees far off. Run it again after every new set of distant views.
#   python tools/farshade/bake.py --objects <DynDOLOD output>\meshes\terrain --land <xLODGen output>\meshes\terrain --out <Data> [--world Tamriel] [--fine 128,64]
# Without --world: every world that has distant objects. Writes <Data>\textures\dovakarn\farshade\<world>.<fine>.far (format: src/Dovakarn/FarShadeMap.h).
# fine: units between two points, 64 or 128. A world of more than WIDE points a side at 64 units (Solstheim, with Vvardenfell behind it)
# gets points twice as far apart under the same names; the file says what it holds.
import argparse, json, pathlib, struct, subprocess, sys, tempfile, time
import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import columns

TEXCONV = r'C:\tools\texconv\texconv.exe'
TREE_RANGE = 2048.0
SMALL_TREE = 250.0     # units: lower ones are bushes, the ground's own colour has them
SKY_UNITS = 128
WIDE = 8192
FLAT0, FLAT1 = 1.7724538509, 1.5349900619
HEAD = '<8s6f3I1I2I2I'


SKY_CS = '''#version 430
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D heights;
layout(rgba32f, binding = 0) uniform writeonly image2D sky;
uniform vec2 size;      // points of the height map
uniform float point;    // its units a point
uniform float scale;    // its points for one of the sky's
uniform ivec2 from;
const int AROUND = 32, OUT = 44;
void main() {
	ivec2 at = from + ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(at, imageSize(sky)))) return;
	vec2 here = (vec2(at) + 0.5) * scale;
	float level = log2(scale);
	float z = textureLod(heights, here / size, level).r;
	vec4 sum = vec4(0);
	for (int a = 0; a < AROUND; ++a) {
		float turn = (float(a) + 0.5) * 6.28318530718 / float(AROUND);
		vec2 way = vec2(cos(turn), sin(turn));
		float steepest = 0.0, d = point * scale * 0.75;
		for (int i = 0; i < OUT; ++i) {
			vec2 uv = (here + way * d / point) / size;
			if (any(lessThan(uv, vec2(0))) || any(greaterThan(uv, vec2(1)))) break;
			float h = textureLod(heights, uv, max(0.0, log2(d * 0.1 / point))).r;
			steepest = max(steepest, (h - z) / d);
			d *= 1.145;     // 96 to 32,000 units
		}
		float up = atan(steepest), s = sin(up), c = cos(up);
		// What is left of the sky over the horizon that way, as the first four numbers of a function on the sphere
		sum += vec4(0.28209479 * (1.0 - s), 0.48860251 * way.x * 0.5 * (1.57079633 - up - s * c), 0.48860251 * way.y * 0.5 * (1.57079633 - up - s * c), 0.48860251 * 0.5 * (1.0 - s * s));
	}
	imageStore(sky, at, sum * 6.28318530718 / float(AROUND));
}'''


def halve(a):
    h, w = a.shape[0] // 2, a.shape[1] // 2
    return a[:h * 2, :w * 2].reshape(h, 2, w, 2, *a.shape[2:]).mean((1, 3))


def fill(solid):
    """Ground nobody drew (past the world's edge) takes the lowest there is, so it throws no shade."""
    a = solid.copy(); hole = np.isnan(a); a[hole] = np.nanmin(a); return a


def sky_of(solid, gl=None):
    """[y][x][first, x, y, up] at SKY_UNITS from the 64-unit heights."""
    import moderngl
    gl = gl or moderngl.create_standalone_context(require=430)
    h, w = solid.shape; k = SKY_UNITS // 64
    tex = gl.texture((w, h), 1, solid.astype('f4').tobytes(), dtype='f4'); tex.build_mipmaps(); tex.filter = moderngl.LINEAR_MIPMAP_LINEAR, moderngl.LINEAR
    tex.repeat_x = tex.repeat_y = False
    out = gl.texture((w // k, h // k), 4, dtype='f4'); cs = gl.compute_shader(SKY_CS)
    cs['size'] = (float(w), float(h)); cs['point'] = 64.0; cs['scale'] = float(k)
    tex.use(0); out.bind_to_image(0, read=False, write=True)
    for y in range(0, h // k, 512):
        for x in range(0, w // k, 512):
            cs['from'] = (x, y); cs.run(64, 64); gl.finish()
    got = np.frombuffer(out.read(), 'f4').reshape(h // k, w // k, 4).copy()
    tex.release(); out.release()
    return got


def store_sky(sh):
    """To 0..1 as FarShade.hlsli UnpackSky reads it: first number, then its y (turned), up, x (turned), as our shaders order them."""
    a = np.empty(sh.shape, np.float32)
    a[..., 0] = sh[..., 0] / FLAT0
    a[..., 1] = -sh[..., 2] / FLAT1 * 0.5 + 0.5
    a[..., 2] = sh[..., 3] / FLAT1 * 0.5 + 0.5
    a[..., 3] = -sh[..., 1] / FLAT1 * 0.5 + 0.5
    return np.clip(a, 0, 1)


def trees_of(trees, ground, units, x0, y0):
    """[y][x][height over the ground / TREE_RANGE, cover]: every tree a cone, closer together the denser."""
    h, w = ground.shape
    top = np.zeros((h, w), np.float32); thick = np.zeros((h, w), np.float32)
    t = trees[trees[:, 3] - trees[:, 2] > SMALL_TREE]
    if not len(t):
        return np.zeros((h, w, 2), np.float32)
    px, py = (t[:, 0] - x0 * 4096) / units - 0.5, (t[:, 1] - y0 * 4096) / units - 0.5
    r = np.maximum(t[:, 4] * 0.8, units * 0.9) / units
    # A spruce fills 0.33 to 0.45 of its picture and shuts out the sun; a bare tree 0.22 to 0.25 and hardly does
    full = 1.3 * np.clip((t[:, 5] - 0.21) / 0.13, 0.05, 1)
    n = int(np.ceil(r.max())) + 1
    for dy in range(-n, n + 1):
        for dx in range(-n, n + 1):
            ix, iy = np.rint(px).astype(int) + dx, np.rint(py).astype(int) + dy
            away = np.hypot(ix - px, iy - py) / r
            ok = (away < 1) & (ix >= 0) & (iy >= 0) & (ix < w) & (iy < h)
            if not ok.any():
                continue
            i, a = (iy[ok], ix[ok]), away[ok]
            tall = t[ok, 3] - t[ok, 2]
            np.maximum.at(top, i, t[ok, 2] + tall * (1 - 0.7 * a))
            np.add.at(thick, i, np.minimum(1, (1 - a) * 1.6) * full[ok])
    cover = 1 - np.exp(-thick)
    over = np.where(thick > 0, np.clip(top - ground, 60, TREE_RANGE), 0)
    return np.stack([over / TREE_RANGE, cover], 2).astype(np.float32)


def spread(a):
    """Ground without trees takes the height of the trees beside it (its cover stays 0), so an edge does not shrink them."""
    out = a.copy()
    for _ in range(2):
        empty = out[..., 0] <= 0
        best = np.zeros(empty.shape, np.float32)
        for ax, s in ((0, 1), (0, -1), (1, 1), (1, -1)):
            best = np.maximum(best, np.roll(out[..., 0], s, ax))
        out[..., 0] = np.where(empty, best, out[..., 0])
    return out


def tree_levels(a, mips):
    levels = [spread(a)]
    for _ in range(mips - 1):
        c = halve(a[..., 1]); tall = halve(a[..., 0] * a[..., 1])
        a = np.stack([np.where(c > 1e-4, tall / np.maximum(c, 1e-4), 0), c], 2).astype(np.float32)
        levels.append(spread(a))
    return levels


def blocks(a, fmt, folder):
    """One level packed by texconv; returns the blocks alone."""
    h, w, n = a.shape
    f = pathlib.Path(folder) / 'one.dds'
    data = (np.clip(a, 0, 1) * 65535 + 0.5).astype('<u2')
    full = np.zeros((h, w, 4), '<u2'); full[..., :n] = data
    if n < 4: full[..., 3] = 65535
    head = struct.pack('<4s7I11I', b'DDS ', 124, 0x100f, h, w, w * 8, 1, 1, *([0] * 11)) + struct.pack('<2I4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0) + struct.pack('<5I', 0x1000, 0, 0, 0, 0) + struct.pack('<5I', 11, 3, 0, 1, 0)
    (pathlib.Path(folder) / 'out').mkdir(exist_ok=True)
    f.write_bytes(head + full.tobytes())
    r = subprocess.run([TEXCONV, '-nologo', '-y', '-m', '1', '-f', fmt, '-dx10', '-o', str(pathlib.Path(folder) / 'out'), *(['-bc', 'q'] if 'BC7' in fmt else []), str(f)], capture_output=True, text=True)
    got = (pathlib.Path(folder) / 'out' / 'one.dds')
    want = ((w + 3) // 4) * ((h + 3) // 4) * 16
    b = got.read_bytes() if got.exists() else b''
    if len(b) != 148 + want:
        raise RuntimeError(f'texconv {fmt} {w}x{h}: {len(b)} bytes, {148 + want} expected\n{r.stdout}{r.stderr}')
    got.unlink()
    return b[148:]


def write(path, solid, trees, sky, x0, y0, fine):
    """solid at 64 units a point; fine: units a point of the map."""
    ground = fill(solid)
    for _ in range(int(np.log2(fine // 64))):
        ground = halve(ground)
    ground = ground.astype(np.float32); h, w = ground.shape
    low, high = float(np.floor(ground.min())), float(np.ceil(ground.max()))
    levels = [ground]
    while min(levels[-1].shape) >= 32:
        levels.append(halve(levels[-1]))
    canopy = tree_levels(trees_of(trees, ground, fine, x0, y0), min(7, len(levels)))
    path = pathlib.Path(path); path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        parts = [((np.clip((a - low) / (high - low), 0, 1)) * 65535 + 0.5).astype('<u2').tobytes() for a in levels]
        parts += [blocks(a, 'BC5_UNORM', tmp) for a in canopy]
        parts += [blocks(store_sky(sky), 'BC7_UNORM', tmp)]
    head = struct.pack(HEAD, b'DOVFAR01', x0 * 4096.0, y0 * 4096.0, float(fine), low, high, TREE_RANGE, w, h, len(levels), len(canopy), sky.shape[1], sky.shape[0], 0, 0)
    assert len(head) == 64
    path.write_bytes(head + b''.join(parts))
    return path.stat().st_size


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--objects', required=True); ap.add_argument('--land', required=True); ap.add_argument('--out', required=True, help='a Data folder')
    ap.add_argument('--world', action='append'); ap.add_argument('--fine', default='128,64')
    ap.add_argument('--drawn', help='a .npz of columns.py instead of drawing again (one world)')
    ap.add_argument('--trees', help='take the trees from this other set of objects (one whose second ring has pictures of trees)')
    ap.add_argument('--plants', help='a json with more trees, {"trees": [[x, y, z, ...]]}: Tamriel only'); ap.add_argument('--keep', help='write what was drawn to this .npz')
    a = ap.parse_args()
    worlds = a.world or sorted(p.name for p in pathlib.Path(a.objects).iterdir() if (p / 'Objects').is_dir())
    for world in worlds:
        t = time.time()
        if a.drawn:
            d = np.load(a.drawn); solid, x0, y0, trees = d['solid'], int(d['x0']), int(d['y0']), d['trees']
        else:
            if not columns.world_files(world, a.objects, a.land)[1]:
                print(f'{world}: no land in the distant views, left out'); continue
            solid, bare, x0, y0, trees = columns.draw(world, a.objects, a.land, trees_from=a.trees)
            if a.plants and world == 'Tamriel':
                trees = columns.planted(trees, json.loads(pathlib.Path(a.plants).read_text())['trees'])
            if a.keep:
                np.savez(a.keep, solid=solid, land=bare, x0=x0, y0=y0, trees=trees)
        sky = sky_of(fill(solid)); wide = max(solid.shape) > WIDE
        if wide:
            sky = halve(sky)
        for fine in (int(f) for f in a.fine.split(',')):
            f = pathlib.Path(a.out) / 'textures' / 'dovakarn' / 'farshade' / f'{world}.{fine}.far'
            n = write(f, solid, trees, sky, x0, y0, fine * (2 if wide else 1))
            print(f'{f}: {n / 1048576:.1f} MB, {time.time() - t:.0f} s', flush=True)


if __name__ == '__main__':
    main()
