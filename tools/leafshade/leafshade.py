"""Dovakarn (2026-12-23): draws the near sun shadow map of a place in the woods on this PC's graphics card, without the game: the trees and plants that
stand there with their own models and pictures, the shader's sum for a leaf, 8192 dots a side. Times ways to draw it and counts the dots that change.
Opens no window; needs the workshop's game folder, the lodgen cache and Visual Studio.
  python tools/leafshade/leafshade.py [--at 7100,-52000,100] [--heading 180] [--sun 60,200] [--bias -1] [--runs 60] [--keep <folder>]"""
import argparse, collections, math, os, pathlib, pickle, struct, subprocess, sys, tempfile
import numpy as np
sys.dont_write_bytecode = True
TREES = r'C:\Users\Chris\Documents\Dovahzul\local-tools\lodgen\trees'; sys.path.insert(0, TREES)
from crown import turn
from forest_plugin import OUT, model, trees as recs
from nif import Nif
from plan import CACHE
from textures import Reader
HERE = pathlib.Path(__file__).resolve().parent

DX10 = {71: 71, 74: 74, 77: 77, 72: 71, 75: 74, 78: 77, 98: 98, 99: 98, 80: 80, 28: 28, 87: 87}
def dds(b):
    """(format, width, height, mips, where the first starts)"""
    h, w = struct.unpack_from('<II', b, 12); mips = max(1, struct.unpack_from('<I', b, 28)[0]); cc = b[84:88]
    if cc == b'DX10': return struct.unpack_from('<I', b, 128)[0], w, h, mips, 148
    if cc in (b'DXT1', b'DXT3', b'DXT5'): return {b'DXT1': 71, b'DXT3': 74, b'DXT5': 77}[cc], w, h, mips, 128
    return 87, w, h, mips, 128  # BGRA8

def main():
    a = argparse.ArgumentParser(); a.add_argument('--at', default='7100,-52000,100'); a.add_argument('--heading', type=float, default=180); a.add_argument('--sun', default='60,200'); a.add_argument('--bias', type=float, default=-1); a.add_argument('--runs', type=int, default=60); a.add_argument('--slice', type=float, default=3000); a.add_argument('--fov', type=float, default=100); a.add_argument('--keep')
    o = a.parse_args(); X, Y, Z = (float(v) for v in o.at.split(',')); high, way = (math.radians(float(v)) for v in o.sun.split(','))
    # the light looks down along `ahead`; the map covers what the camera sees up to --slice, and reaches back towards the sun
    ahead = -np.array([math.sin(way) * math.cos(high), math.cos(way) * math.cos(high), math.sin(high)]); right = np.cross(ahead, [0, 0, 1.0]); right /= np.linalg.norm(right); up = np.cross(right, ahead); V = np.stack([right, up, ahead])
    h = math.radians(o.heading); f = np.array([math.sin(h), math.cos(h), 0]); r = np.array([math.cos(h), -math.sin(h), 0]); tx = math.tan(math.radians(o.fov) / 2); ty = tx * 1440 / 3440; eye = np.array([X, Y, Z])
    see = np.array([eye + d * (f + sx * tx * r + sz * ty * np.array([0, 0, 1.0])) for d in (15, o.slice) for sx in (-1, 1) for sz in (-1, 1)]) @ V.T
    lo, hi = see.min(0), see.max(0); lo[2] -= 15000
    print('the map covers %.0f by %.0f units, %.2f units a dot across' % (hi[0] - lo[0], hi[1] - lo[1], (hi[0] - lo[0]) / 8192))
    D = pickle.load(open(os.path.join(CACHE, 'world.pkl'), 'rb')); B = D['bases']; R = D['rows']; _, l = np.unique(R['id'][::-1], return_index=True); W = R[len(R) - 1 - l]; W = W[(W['fl'] & 0x820) == 0]
    swap = {i & 0xFFFFFF: model(f) for i, (_, _, f) in recs(OUT)[0].items()}; read = Reader(); have = {}; tex = {}; draws = []; parts = []; sun = []; top = []; at = 0; names = collections.Counter()
    for q in W[(abs(W['x'] - X) < 20000) & (abs(W['y'] - Y) < 20000)]:
        b = B.get(int(q['base']))
        if not b or b['sig'] != 'TREE' or not b.get('nif'): continue
        nif = swap.get(int(q['base']), b['nif']); p = np.array([q['x'], q['y'], q['z']], float); c = V @ p
        if (c < lo - 3000).any() or (c > hi + 3000).any(): continue
        if nif not in have:
            have[nif] = []
            m = read.any('meshes\\' + nif)
            if m is None: continue
            for s in Nif(m).shapes():
                if not s.nv or not s.nt or s.uv is None or not s.material() or not s.material()[3]: continue
                blend = s.blend(); have[nif].append((s.world(), s.uv, s.tri.astype(np.uint32), s.material()[3][0], (blend[1] if blend and blend[0] & 0x200 else -1), bool(s.material()[2] & 0x10)))
        M = turn(*np.degrees([q['rx'], q['ry'], q['rz']])); sc = float(q['sc'])
        for w, uv, tri, t, cut, two in have[nif]:
            g = ((M @ w.T).T * sc + p) @ V.T; mid = (g.min(0) + g.max(0)) / 2; rad = np.linalg.norm(g - mid, axis=1).max()
            if (mid < lo - rad).any() or (mid > hi + rad).any(): continue
            n = (g - lo) / (hi - lo); v = np.empty((len(g), 5), np.float32); v[:, 0] = n[:, 0] * 2 - 1; v[:, 1] = n[:, 1] * 2 - 1; v[:, 2] = np.maximum(n[:, 2], 0); v[:, 3:] = uv
            if t not in tex: tex[t] = len(tex)
            i = v[tri.ravel()]; parts.append(i); c3 = i.reshape(-1, 3, 5); sun.append(c3[np.argsort(c3[:, :, 2].mean(1), kind='stable')].reshape(-1, 5)); top.append(c3[np.argsort(-w[tri][:, :, 2].mean(1), kind='stable')].reshape(-1, 5)); draws.append((at, len(i), tex[t] if cut >= 0 else -1, cut / 255 if cut >= 0 else 0, two, float(n[:, 2].min()))); at += len(i); names[nif.split('\\')[-1]] += 1
    print('%d draws, %d triangles, %d pictures; most: %s' % (len(draws), at // 3, len(tex), ', '.join('%s %d' % x for x in names.most_common(8))))
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(o.keep or t); t.mkdir(parents=True, exist_ok=True)
        for n, p in (('corners', parts), ('corners-sun', sun), ('corners-top', top)): np.concatenate(p).tofile(t / (n + '.bin'))
        with open(t / 'scene.txt', 'w') as s:
            for name, i in tex.items():
                b = read(name); assert b, name
                f, w, hh, mips, start = dds(b); (t / ('%d.bin' % i)).write_bytes(b[start:]); s.write('picture %d %d %d %d %d.bin\n' % (f, w, hh, mips, i)); print('  %2d %s %dx%d format %d, %d levels' % (i, name, w, hh, f, mips))
            for d in draws: s.write('draw %d %d %d %.6f %d %.6f\n' % (*d[:4], d[4], d[5]))
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-property', 'installationPath'], capture_output=True, text=True, check=True).stdout.strip()
        bat = t / 'go.cmd'; bat.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@cl /nologo /std:c++20 /O2 /EHsc /W4 /DNOMINMAX "{HERE}\\leafshade.cpp" /Fe:"{t}\\leafshade.exe" /Fo:"{t}\\\\" d3d11.lib d3dcompiler.lib\r\n')
        c = subprocess.run(['cmd', '/c', str(bat)], capture_output=True, text=True)
        if c.returncode: sys.exit(c.stdout + c.stderr)
        sys.exit(subprocess.run([str(t / 'leafshade.exe'), str(t), str(o.bias), str(o.runs)]).returncode)

if __name__ == '__main__': main()
