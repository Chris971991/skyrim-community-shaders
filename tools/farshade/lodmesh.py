# Dovakarn: reads the shapes of a generated distant view block (.bto objects, .btr land; Skyrim SE NIF 20.2.0.7) as plain
# arrays: name, places in the world, triangles, and what else a vertex holds. Reads only what the generators write.
import re, struct
from dataclasses import dataclass, field
import numpy as np

CELL = 4096.0


@dataclass
class Shape:
    name: str
    block: str
    pos: np.ndarray             # n x 3, world units
    tri: np.ndarray             # m x 3
    uv: np.ndarray | None = None
    normal: np.ndarray | None = None    # n x 3
    colour: np.ndarray | None = None    # n x 4, 0 to 1
    alpha: bool = False                 # it has an alpha property (leaves, billboards)
    chain: list = field(default_factory=list)


def _sized(b, o, fmt='<I'):
    n = struct.unpack_from(fmt, b, o)[0]
    o += struct.calcsize(fmt)
    return b[o:o + n], o + n


def read(data):
    """All shapes of one file, with every node above them applied (the block's own corner included)."""
    end = data.index(b'\n') + 1
    ver, endian, user, count = struct.unpack_from('<IBII', data, end)
    if ver != 0x14020007 or user != 12:
        raise ValueError('not a Skyrim NIF')
    o = end + 13
    bs = struct.unpack_from('<I', data, o)[0]; o += 4
    if bs != 100:
        raise ValueError(f'not a Skyrim SE NIF (stream {bs})')
    for _ in range(3):
        _, o = _sized(data, o, '<B')
    ntypes = struct.unpack_from('<H', data, o)[0]; o += 2
    types = []
    for _ in range(ntypes):
        s, o = _sized(data, o); types.append(s.decode('latin1'))
    index = np.frombuffer(data, '<u2', count, o) & 0x7FFF; o += 2 * count
    sizes = np.frombuffer(data, '<u4', count, o); o += 4 * count
    nstr, _ = struct.unpack_from('<II', data, o); o += 8
    strings = []
    for _ in range(nstr):
        s, o = _sized(data, o); strings.append(s.decode('latin1'))
    ngroups = struct.unpack_from('<I', data, o)[0]; o += 4 + 4 * ngroups
    starts = o + np.concatenate([[0], np.cumsum(sizes.astype(np.int64))])

    def av(o):  # NiObjectNET + NiAVObject
        name, nextra = struct.unpack_from('<iI', data, o); o += 8 + 4 * nextra + 4
        flags, = struct.unpack_from('<I', data, o); o += 4
        t = np.frombuffer(data, '<f4', 3, o); o += 12
        r = np.frombuffer(data, '<f4', 9, o).reshape(3, 3); o += 36
        s, = struct.unpack_from('<f', data, o); o += 8
        return (strings[name] if 0 <= name < nstr else ''), t, r, s, o

    shapes = []

    def walk(i, R, T, S, chain):
        kind = types[index[i]]
        o = int(starts[i])
        if kind in ('NiNode', 'BSFadeNode', 'BSMultiBoundNode', 'BSLeafAnimNode', 'BSTreeNode', 'BSOrderedNode', 'BSValueNode', 'NiSwitchNode'):
            name, t, r, s, o = av(o)
            n, = struct.unpack_from('<I', data, o); o += 4
            for c in struct.unpack_from(f'<{n}i', data, o):
                if c >= 0:
                    walk(c, R @ r, R @ t * S + T, S * s, chain + [name])
            return
        if kind not in ('BSTriShape', 'BSSubIndexTriShape', 'BSMeshLODTriShape'):
            return
        name, t, r, s, o = av(o)
        o += 16
        _, _, alpha = struct.unpack_from('<iii', data, o); o += 12
        desc, ntri, nvert, size = struct.unpack_from('<QHHI', data, o); o += 16
        if not size or not ntri:
            return
        stride = (desc & 0xF) * 4
        v = np.frombuffer(data, np.uint8, nvert * stride, o).reshape(nvert, stride)
        tri = np.frombuffer(data, '<u2', ntri * 3, o + nvert * stride).reshape(ntri, 3)
        flags = desc >> 44
        pos = v[:, :12].copy().view('<f4').reshape(nvert, 3)
        world = (pos * s) @ r.T + t
        world = (world * S) @ R.T + T
        full = R @ r
        shape = Shape(name, chain[-1] if chain else '', world.astype(np.float32), tri.astype(np.int32), alpha=alpha >= 0, chain=chain)
        if flags & 2:
            at = ((desc >> 8) & 0xF) * 4
            shape.uv = v[:, at:at + 4].copy().view('<f2').reshape(nvert, 2).astype(np.float32)
        if flags & 8:
            at = ((desc >> 16) & 0xF) * 4
            shape.normal = ((v[:, at:at + 3] / 127.5 - 1) @ full.T).astype(np.float32)
        if flags & 32:
            at = ((desc >> 24) & 0xF) * 4
            shape.colour = (v[:, at:at + 4] / 255).astype(np.float32)
        shapes.append(shape)

    walk(0, np.eye(3), np.zeros(3), 1.0, [])
    return shapes


NAME = re.compile(r'(?i)^(.+?)\.(\d+)\.(-?\d+)\.(-?\d+)\.(bto|btr)$')


def place(path):
    """World, level and south west cell of a block from its file name."""
    m = NAME.match(path.name)
    return (m[1], int(m[2]), int(m[3]), int(m[4])) if m else None
