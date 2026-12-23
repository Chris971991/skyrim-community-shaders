# Dovakarn: holds the ground's relief (package/Shaders/Ground/Ground.hlsli) on this PC's graphics card, without the game, with height pictures made here.
#   python tools/ground/ground-test.py [--only-real]
# Every check is run against the real shader and has to find its planted faults.
import pathlib, struct, subprocess, sys, tempfile
import numpy as np
import kit

W, H, TILE = 640, 360, 341.3333
FILE = "Ground/Ground.hlsli"
LONG = [(FILE, "clamp(ceil(texels * 0.25), 3.0, (float)MostSteps())", "400.0")]  # so finely that what it finds is the truth
FAULTS = {
    "the maker's grey": (FILE, "h = (h - mean) * rcp(kReach);", "h = (h - 0.5) * rcp(kReach);"),
    "too few looks": (FILE, "clamp(ceil(texels * 0.25), 3.0, (float)MostSteps())", "2.0"),
    "no finer looks": (FILE, "k < 2; k++", "k < 0; k++"),
    "a high place taken as if nothing were there": (FILE, "gap = 1.0 - h;", "gap = 1.0;"),
    "no end with distance": (FILE, "return Depth() * (1.0 - smoothstep(far * 0.5, far, distance));", "return Depth();"),
    "a height without a picture": (FILE, "(Permutation::ExtraFeatureDescriptor & (1 << N)) != 0 && WEIGHT", "WEIGHT"),
    "shadows beside their stones": (FILE, "const float2 along = light.xy", "const float2 along = -light.xy"),
    "shadows that never end": (FILE, "dark = max(dark, (h - height - rise)", "dark = max(dark, (h - height)"),
    "heights cut off": (FILE, "return h * rsqrt(1.0 + h * h);", "return clamp(h, -0.5, 0.5) * 2.0;"),
    "swims": (FILE, "sqrt(eye.z * eye.z + kFlat * kFlat)", "1.0"),
}

def picture(path, h):
    """A height picture as a .dds (BC4, one height for every 4 x 4 dots) with all its smaller sizes."""
    h = np.clip(h, 0, 1)
    data, n = b"", h.shape[0] * 4
    head = struct.pack("<4s7I44x", b"DDS ", 124, 0xA1007, n, n, n * n // 2, 0, int(np.log2(n)) + 1) + struct.pack("<2I4s5I", 32, 4, b"DX10", 0, 0, 0, 0, 0) + struct.pack("<5I", 0x401008, 0, 0, 0, 0) + struct.pack("<5I", 80, 3, 0, 1, 0)
    size = n
    while size:
        v = np.round(h * 255).astype(np.uint8)
        blocks = np.zeros((*v.shape, 8), np.uint8)
        blocks[..., 0] = blocks[..., 1] = v
        data += blocks.tobytes()
        if h.shape[0] > 1:
            h = h.reshape(h.shape[0] // 2, 2, -1, 2).mean((1, 3))
        size //= 2
    path.write_bytes(head + data)
    return path

def stones(seed, count, size, low, high):
    """Round stones on a flat floor, going round at the edges."""
    n, r = 256, np.random.default_rng(seed)
    y, x = np.mgrid[:n, :n] / n
    h = np.full((n, n), low)
    for _ in range(count):
        cx, cy, s, top = r.random(), r.random(), size * (0.5 + r.random()), low + (high - low) * (0.4 + 0.6 * r.random())
        d = np.hypot((x - cx + 0.5) % 1 - 0.5, (y - cy + 0.5) % 1 - 0.5) / s
        h = np.maximum(h, low + (top - low) * np.sqrt(np.clip(1 - d * d, 0, 1)))
    return h

failed = 0
with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)
    exe = kit.build("ground-picture", pathlib.Path(tempfile.gettempdir()) / "dovakarn-ground")
    P = {"stones": picture(tmp / "stones.dds", stones(3, 60, 0.07, 0.35, 0.9)), "table": picture(tmp / "table.dds", stones(5, 5, 0.22, 0.15, 5.0)),
         "grey": picture(tmp / "grey.dds", np.full((256, 256), 0.2)), "white": picture(tmp / "white.dds", np.full((256, 256), 1.0))}

    def draw(top, first, other="-", out=1, **how):
        names = [str(P["grey"]), str(P["grey"]), str(P[first]) if first != "-" else "-", str(P["grey"]), str(P["grey"]), str(P[other]) if other != "-" else "-"]
        how = {"pitch": -14, "wide": 80, "depth": 80, "steps": 8, "shadows": 1, "still": 1, "sunHeight": 58, "out": out, **how}
        r = subprocess.run([str(exe), str(top), str(tmp / "o.bin"), str(W), str(H), "1", *names, *[f"{k}={v}" for k, v in how.items()]], capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout + r.stderr)
        return np.fromfile(tmp / "o.bin", np.float32).reshape(H, W, 4)

    long_, flat = kit.shaders(tmp / "long", LONG), {}
    far = lambda **how: draw(long_, "stones", out=2, **how)[..., 1]
    distance = far()
    ground = distance > 0
    near, middle = ground & (distance < 700), ground & (distance > 1800) & (distance < 2900)
    shift = lambda a, b: np.hypot(a[..., 0] - b[..., 0], a[..., 1] - b[..., 1]) * TILE
    none = draw(long_, "stones", depth=0)
    truth = {k: draw(long_, k) for k in ("stones", "table")}
    low = draw(long_, "stones", sunHeight=16)

    def checks(top):
        """Everything that is wrong with the shaders in top."""
        bad = []
        def hold(what, ok, said):
            if not ok:
                bad.append(f"{what} ({said})")
        off = draw(top, "stones", depth=0)
        hold("with Depth 0 nothing moves and nothing is dark", np.abs(off - none)[ground].max() < 1e-6 and off[ground][:, 3].min() == 1, "it does")
        for grey in ("grey", "white"):
            a = draw(top, grey)
            hold("ground of one height is where the land is, whatever grey its maker took", shift(a, none)[ground].max() < 0.02 and a[ground][:, 3].min() > 0.99, f"{grey}: {shift(a, none)[ground].max():.2f} units, light {a[ground][:, 3].min():.2f}")
        a = draw(top, "stones", "stones", second=1, layers=2)  # what lies in the first one's place is left from another piece of land
        first = draw(top, "stones", "stones", second=1, layers=2, out=2)[..., 2] < 0.001
        hold("a picture without heights lies flat beside one with", shift(a, none)[ground & first].max() < 0.02, f"{shift(a, none)[ground & first].max():.2f} units")
        a = draw(top, "stones")
        e = shift(a, truth["stones"])[near]
        hold("it finds the place the eye sees", e.mean() < 0.4 and np.percentile(e, 95) < 1.5, f"off by {e.mean():.2f} units, 95 in 100 within {np.percentile(e, 95):.2f}")
        s = shift(a, none)
        hold("stones stand up by as much as Depth says", 9 < 2 * np.abs(a[near][:, 2]).max() * TILE < 28, f"{np.abs(a[near][:, 2]).max() * TILE:.1f} units")
        ends = ground & (distance > 2950)
        hold("it goes back to flat before Far", s[ends].max() < 0.5, f"still {s[ends].max():.1f} units at the end")
        t = draw(top, "table")
        smear = (t[..., 3] < truth["table"][..., 3] - 0.1)[middle].mean()
        hold("no dark smears far away", smear < 0.015, f"{100 * smear:.1f} in 100 dots are dark that are not")
        hold("a high place is where it is", shift(t, truth["table"])[middle].mean() < 0.5, f"off by {shift(t, truth['table'])[middle].mean():.2f} units")
        l = draw(top, "stones", sunHeight=16)
        hold("a low sun throws shadows, and as the truth does", 0.05 < (l[near][:, 3] < 0.5).mean() < 0.7 and np.abs(l[near][:, 3] - low[near][:, 3]).mean() < 0.06, f"{100 * (l[near][:, 3] < 0.5).mean():.0f} in 100 dark, off by {np.abs(l[near][:, 3] - low[near][:, 3]).mean():.2f}")
        hold("a stone lies between light and dark: its top is lit", l[near & (l[..., 2] > np.percentile(l[near][:, 2], 97))][:, 3].mean() > 0.9, "it is not")
        reads = draw(top, "stones", "table", second=1, out=2)[..., 0]
        hold("not more looks than it costs on paper", reads[ground].mean() < 30 and reads.max() <= 64, f"{reads[ground].mean():.0f} and {reads.max():.0f}")
        return bad

    bad = checks(kit.shaders(tmp / "real"))
    failed += len(bad)
    print("\n".join(f"FAIL {b}" for b in bad) or "ok   the shader as it is: 13 checks")
    if "--only-real" not in sys.argv:
        for name, fault in FAULTS.items():
            found = checks(kit.shaders(tmp / "fault", [fault]))
            failed += not found
            print(f"{'ok  ' if found else 'FAIL'} planted: {name}: {found[0] if found else 'not found'}", flush=True)
sys.exit(failed > 0)
