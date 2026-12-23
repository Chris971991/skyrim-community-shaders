"""Dovakarn (2026-12-23): drives bench.cpp: compiles compute shaders as the plugin does, hands them textures made with numpy, runs them on this
PC's graphics card, and reads back times and pictures. Offline: no game. Used by the measuring scripts beside it."""
import pathlib, re, shutil, subprocess, sys, tempfile
import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
FXC = str(sorted(pathlib.Path(r'C:/Program Files (x86)/Windows Kits/10/bin').glob('*/x64/fxc.exe'))[-1])
TYPES = {'r8': ('<u1', 1), 'rg8': ('<u1', 2), 'rgba8': ('<u1', 4), 'rgb10': ('<u4', 1), 'rg11b10': ('<u4', 1), 'r16f': ('<f2', 1), 'rg16f': ('<f2', 2), 'rgba16f': ('<f2', 4),
         'r16': ('<u2', 1), 'rg16': ('<u2', 2), 'r32f': ('<f4', 1), 'rg32f': ('<f4', 2), 'rgba32f': ('<f4', 4)}


def gather(dest):
    """One Shaders folder, as the game has it: the package's, and every feature's over it."""
    keep = lambda folder, names: [n for n in names if not (pathlib.Path(folder) / n).is_dir() and not n.endswith(('.hlsl', '.hlsli'))]
    for d in [ROOT / 'package/Shaders'] + sorted(p for p in (ROOT / 'features').glob('*/Shaders') if p.is_dir()):
        shutil.copytree(d, dest, dirs_exist_ok=True, ignore=keep)
    return pathlib.Path(dest)


def unpack_rg11b10(a):
    """R11G11B10_FLOAT as three floats."""
    out = []
    for shift, bits in ((0, 6), (11, 6), (22, 5)):
        v = (a >> shift) & ((1 << (bits + 5)) - 1); e = v >> bits; m = (v & ((1 << bits) - 1)) / (1 << bits)
        out.append(np.where(e == 0, m * 2.0 ** -14, (1 + m) * 2.0 ** (e.astype(np.int64) - 15)))
    return np.stack(out, -1).astype('f4')


class Bench:
    exe = None                                                       # built once, for every bench of this run

    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory(); self.dir = pathlib.Path(self.tmp.name); self.lines = []; self.made = {}; self.n = 0
        self.shaders = gather(self.dir / 'Shaders')
        if Bench.exe:
            return
        Bench.home = tempfile.TemporaryDirectory(); home = pathlib.Path(Bench.home.name)
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True, check=True).stdout.strip()
        (home / 'b.cmd').write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>nul\r\n@cl /nologo /utf-8 /std:c++latest /O2 /EHsc /W4 "{HERE}\\bench.cpp" /Fe:"{home}\\bench.exe" /Fo:"{home}\\\\"\r\n')
        r = subprocess.run(['cmd', '/c', str(home / 'b.cmd')], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(r.stdout + r.stderr)
        Bench.exe = str(home / 'bench.exe')

    def shader(self, name, file, defines=(), change=()):
        """change: [(old, new)] in that file only, each there exactly once. Returns its count of instructions."""
        src = self.shaders / file; at = src
        if change:
            text = src.read_text(encoding='utf-8')
            for a, b in change:
                if text.count(a) != 1:
                    raise RuntimeError(f'{file}: there {text.count(a)} times: {a!r}')
                text = text.replace(a, b)
            at = src.with_name(f'{name}-changed.hlsl'); at.write_text(text, encoding='utf-8')
        out = self.dir / f'{name}.cso'
        r = subprocess.run([FXC, '/nologo', '/T', 'cs_5_0', '/E', 'main', '/O3', '/Ges', '/Fo', str(out), '/Fc', str(out.with_suffix('.asm'))] + [x for d in (*defines, 'COMPUTESHADER', 'CSHADER', 'WINPC', 'DX11') for x in ('/D', d)] + ['/I', str(self.shaders), str(at)], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(r.stdout + r.stderr)
        self.lines.append(f'shader {name} {out}')
        asm = out.with_suffix('.asm').read_text(); return int(asm.split('Approximately ')[1].split(' ')[0])

    def fill(self, name, shader, buffer, values):
        """Constants as that shader lays them out: {name in the shader: number or list}. Names of structures' members count, the first one wins;
        "outer.member" for one of a certain structure."""
        asm = (self.dir / f'{shader}.asm').read_text(); body = re.split(rf'// cbuffer (?:\w+::)*{buffer}\n', asm, maxsplit=1)[1].replace('SharedData::', '').replace('FrameBuffer::', ''); at = {}; size = 0; inner = []
        for l in body.splitlines():
            if m := re.match(r'//\s+}\s*(\w+)(\[\d+\])?;\s*// Offset:\s*(\d+) Size:\s*(\d+)', l):
                at |= {f'{m[1]}.{n}': o for n, o in inner}; at |= {n: o for n, o in inner if n not in at}; inner = []; size = max(size, int(m[3]) + int(m[4]))
            elif m := re.match(r'//\s+[\w ]+?\s(\w+)(\[\d+\])?;\s*// Offset:\s*(\d+)(?: Size:\s*(\d+))?', l):
                if m[4]:
                    at.setdefault(m[1], int(m[3])); size = max(size, int(m[3]) + int(m[4]))
                else:
                    inner.append((m[1], int(m[3])))
            elif l.startswith('// }'):
                break
        out = bytearray((size + 15) // 16 * 16)
        for n, v in values.items():
            v = np.asarray(v); v = v.astype('<u4' if v.dtype.kind in 'iub' else '<f4').tobytes(); out[at[n]:at[n] + len(v)] = v
        self.constants(name, bytes(out))

    def _file(self, a):
        self.n += 1; p = self.dir / f'd{self.n}.bin'; np.ascontiguousarray(a).tofile(p); return p

    def texture(self, name, kind, w, h, d, mips, fmt, data=None):
        self.made[name] = (kind, w, h, d, mips, fmt)
        self.lines.append(f'texture {name} {kind} {w} {h} {d} {mips} {fmt}' + (f' {self._file(np.asarray(data).astype(TYPES[fmt][0]))}' if data is not None else ''))

    def constants(self, name, data):
        self.lines.append(f'constants {name} {self._file(np.frombuffer(data, "<u1"))}')

    def list(self, name, stride, data):
        self.lines.append(f'list {name} {stride} {self._file(np.frombuffer(data, "<u1"))}')

    def say(self, text):
        self.lines.append(text)

    def go(self, label, shader, x, y, z=1, **binds):
        self.lines.append(f'pass {label} {shader} {x} {y} {z}'); self.lines += [f'{k} {v}' for k, v in binds.items()]

    def save(self, name, mip=0):
        self.n += 1; p = self.dir / f'o{self.n}.bin'; self.lines.append(f'save {name} {mip} {p}')
        kind, w, h, d, mips, fmt = self.made[name]; w, h = max(1, w >> mip), max(1, h >> mip); d = max(1, d >> mip) if kind == '3d' else d
        t, n = TYPES[fmt]
        def read():
            a = np.fromfile(p, t).reshape(d, h, w, n); a = a[0] if d == 1 else a
            return unpack_rg11b10(a[..., 0]) if fmt == 'rg11b10' else a.astype('f4') / 255 if t == '<u1' else a.astype('f4') / 65535 if t == '<u2' else a.astype('f4')
        return read

    def run(self):
        """Runs what was written down so far. Returns {label: (median, least, nine in ten)} in ms."""
        p = self.dir / 'script.txt'; p.write_text('\n'.join(self.lines), encoding='utf-8')
        r = subprocess.run([Bench.exe, str(p)], capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(r.stdout + r.stderr)
        return {l.split()[1]: tuple(map(float, l.split()[2:])) for l in r.stdout.splitlines() if l.startswith('time ')}
