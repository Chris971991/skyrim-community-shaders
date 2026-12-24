# Dovakarn: the lamps that light the far world (src/Dovakarn/FarLamps.h), read out of the load order as it stands: every light that burns out of doors,
# where it is, how far and how strongly it shines, by which region's hours, and the flames and lanterns a point of light is drawn for. Run it again
# whenever a plugin puts a lamp somewhere or takes one away.
#   python tools/farshade/lamps.py --out <Data>            writes <Data>\textures\dovakarn\farshade\<World>.lamps (format: src/Dovakarn/FarLampsMap.h)
#   python tools/farshade/lamps.py --count                 only counts: what a town has in the load order, and what the file has
# --lodgen: the folder with the readers of the load order (lamps\, trees\); --road: the list of Lux Via's road lanterns (skyrp, roadLanternsData.ts)
# --far: the distant views players get (folders with meshes\terrain, best first). A flame with nothing of them near it gets no point, or it would hang in
# the air. --fixes: a DovakarnImmersiveFixes.esp that is not in the Data folder yet.
# One file for each outside world. A walled town stands in its own world at the same coordinates as the land round it, so Tamriel's file holds the
# towns' lamps too, each with the world it burns in, and a town's own file only says "see Tamriel": from the road a town's lamps are all far
# lamps, in its streets Tamriel's are.
import argparse, collections, json, math, os, pathlib, re, struct, sys, time
import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
WORKSPACE = next((p for p in HERE.parents if (p / 'local-tools').is_dir()), HERE)
TOWNS = {'Tamriel': ('WhiterunWorld', 'WhiterunDragonsreachWorld', 'SolitudeWorld', 'WindhelmWorld', 'RiftenWorld', 'MarkarthWorld')}
FAR = [r'C:\tools\lodgen\out\final\grass\set', r'C:\tools\lodgen\out\final\land']
HEAD, LAMP, POINT, REGION = '<8s14I', '<3f f 3f f f HH I HH 3f i', '<3f f 3f i I HHHH i', '<12f'
MAGIC = b'DOVLMP01'
NEVER_FADES, ROAD, WINDOW, SHADOW, SEE = 1, 2, 4, 8, 1
FLICKER, SLOW, PULSE, SPOT, NEGATIVE, INVERSE = 0x8, 0x40, 0x80 | 0x100, 0x400, 0x4, 0x4000
SAME = 64                # units: a lamp in the town's world and one in Tamriel's this near each other are one lamp
LEAST, MOST = 16, 8192   # units: a light that reaches less lights nothing, and one that reaches further is a slip of its plugin
OF_FLAME = 300           # units: the lamp this near a flame is that flame's own
HANGS = 400              # units: further than this from everything the distant view draws, a point of light hangs in the air
REMOVED = -25000         # units: the game's own way to take a thing out of the world is to put it 30,000 units under it
TOGETHER = 48            # units: the candles of one stand are one point of light
SIZES = {'fire': 1.0, 'forge': 1.0, 'torch': .7, 'candle': .5, 'window': .45}
PANE, SOFT = 3.7, .7     # a window light reaches 3.7 x its window's height (local-tools/lodgen, windows_plan.py); its point is softer than a flame's
COLOURS = {'fire': (1, .56, .15), 'forge': (1, .51, .11), 'torch': (1, .57, .16), 'candle': (1, .64, .23)}     # a flame without a lamp: fire.py's own


def road(path):
    """{plugin: {its road lanterns' numbers}} from the client's list"""
    if not path or not os.path.exists(path): return {}
    text = open(path, encoding='utf8').read().split('ROAD_LANTERNS:')[1]
    return {n.lower(): {int(x, 16) for x in ids.split(',') if x} for n, ids in re.findall(r'"([^"]+)":\s*\[([^\]]*)\]', text)}


def twins(worlds, places):
    """[number of the group or -1]: things of two worlds that stand in one place"""
    from scipy.spatial import cKDTree
    out = [-1] * len(places)
    if len(set(worlds)) < 2: return out
    up = list(range(len(places)))
    def top(i):
        while up[i] != i: up[i] = up[up[i]]; i = up[i]
        return i
    # The nearest pairs first, each lamp with one of each other world
    pairs = [(math.dist(places[a], places[b]), a, b) for a, b in cKDTree(places).query_pairs(SAME) if worlds[a] != worlds[b]]; taken = set()
    for _, a, b in sorted(pairs):
        if (a, worlds[b]) in taken or (b, worlds[a]) in taken: continue
        taken |= {(a, worlds[b]), (b, worlds[a])}; up[top(a)] = top(b)
    size = collections.Counter(top(i) for i in range(len(places))); name = {}
    for i in range(len(places)):
        t = top(i)
        if size[t] > 1: out[i] = name.setdefault(t, len(name))
    return out


def read(a):
    """(the World, {place: [lamp]}, {place: [point]}, what was left out)"""
    sys.path[:0] = [os.path.join(a.lodgen, 'lamps'), os.path.join(a.lodgen, 'trees')]
    import fire, lamps_plan, standing
    from plugins import DATA, ORDER, find
    order, data = a.order or ORDER, a.data or DATA; mine = a.fixes or find('DovakarnImmersiveFixes.esp', data)
    w = standing.whole(order, data, mine); L = {k: fire.read(v) for k, v in fire.lights(order, data, ours=open(mine, 'rb').read()).items()}
    lists, regions = standing.emittance(w); via = road(a.road); left = collections.Counter(); lamps, points = collections.defaultdict(list), collections.defaultdict(list)
    name = lambda k: w.names[k >> 24]
    listed = lambda k: k & 0xFFFFFF in via.get(name(k).lower(), ()) or (k & 0xFFF) in via.get(name(k).lower(), ())
    for k, r in w.R.items():
        if w.base(r)['sig'] != 'LIGH' or not r['pos'] or r['world'] is None or not w.on(k): continue
        if r['pos'][2] < REMOVED: left['taken out of the world'] += 1; continue
        z = L.get((name(r['base']).lower(), r['base'] & 0xFFFFFF))
        if z is None: left['no light record'] += 1; continue
        reach, strength = w.reach(r), z['fade'] + (r['xlig'][1] if r['xlig'] and len(r['xlig']) > 1 else 0)
        if z['flags'] & (SPOT | NEGATIVE | INVERSE): left['a spot, or takes light away'] += 1; continue
        if not LEAST <= reach <= MOST: left['reaches nowhere, or over the whole land'] += 1; continue
        if strength <= 0 or not any(z['colour']): left['has no light'] += 1; continue
        em = lists.get(r['base'], r['em']) if r['em'] is None else r['em']; hours = None
        if em is not None:
            if em in regions: hours = tuple(c / 255 for t in regions[em] for c in t[:3])
            elif w.B.get(em, {}).get('sig') == 'LIGH':
                c = L[name(em).lower(), em & 0xFFFFFF]['colour']; hours = tuple(x / 255 for x in c) * 4
            else: left['by a region without a weather'] += 1; continue
            if not any(hours): left['its region is dark at every hour'] += 1; continue
        moving = z['flags'] & (FLICKER | SLOW | PULSE)
        lamps[w.place(r)].append(dict(key=k, at=r['pos'][:3], reach=reach, light=[c / 255 * strength for c in z['colour']], amount=min(z['amount'], .6) if moving else 0, period=z['period'] if moving else 0,
                                      hours=hours, plugin=name(k), window=z['id'].startswith('DovaWindowLight'),
                                      flags=(NEVER_FADES if r['fl'] & 0x10000 else 0) | (ROAD if listed(k) else 0) | (WINDOW if z['id'].startswith('DovaWindowLight') else 0) | (SHADOW if z['flags'] & 0x1C00 else 0)))
        # A lit window shows from afar as a flame does: most far models have dark panes, the College's towers all of them
        if z['id'].startswith('DovaWindowLight'): points[w.place(r)].append(dict(key=k, at=r['pos'][:3], kind='window', plugin=name(k), road=False, many=1, high=reach / PANE))
    for k in lamps_plan.standing_flames(w):
        r = w.R[k]; b = w.base(r); nif = b['nif'].split('\\')[-1]
        if r['world'] is None or r['pos'][2] < REMOVED or fire.ORB.search(b['id'] + b['nif']): continue
        kind = fire.kind_of(nif); points[w.place(r)].append(dict(key=k, at=[float(x) for x in w.flame(k)[0]], kind=kind, plugin=name(k), road=listed(k), many=1))
    return w, lamps, points, left


def gather(points):
    """the flames of one stand as one point, as bright as the root of their number"""
    seen = collections.defaultdict(list); out = []
    for p in sorted(points, key=lambda p: -SIZES[p['kind']]):
        c = [int(math.floor(x / TOGETHER)) for x in p['at']]
        q = next((q for i in (-1, 0, 1) for j in (-1, 0, 1) for l in (-1, 0, 1) for q in seen.get((c[0] + i, c[1] + j, c[2] + l), ()) if math.dist(q['at'], p['at']) <= TOGETHER), None)
        if q: q['many'] += 1; continue
        seen[tuple(c)].append(p); out.append(p)
    return out


def hanging(world, points, far):
    """[True for a point with nothing of the distant view within HANGS units]"""
    from scipy.spatial import cKDTree
    import columns
    out = np.zeros(len(points), bool); block = collections.defaultdict(list); side = 4 * 4096; some = np.random.default_rng(1)
    for i, p in enumerate(points): block[tuple(int(p['at'][k] // side) * 4 for k in (0, 1))].append(i)
    for (x, y), ids in block.items():
        faces = []
        for sub, kind, take in (('Objects', 'bto', columns._objects), ('', 'btr', columns._land)):
            f = next((f for f in (pathlib.Path(d) / 'meshes/terrain' / world / sub / f'{world}.4.{x}.{y}.{kind}' for d in far) if f.is_file()), None)
            if f: faces += [np.asarray(at, float)[np.asarray(tri)].reshape(-1, 3, 3) for _, at, tri in take(f)[1] if len(tri)]
        if not faces: continue
        t = np.concatenate(faces); a, b, c = t[:, 0], t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]; many = np.clip(np.ceil(np.linalg.norm(np.cross(b, c), axis=1) / 12000), 1, 400).astype(int)
        n = np.repeat(np.arange(len(t)), many); u = some.random((len(n), 2)); u[u.sum(1) > 1] = 1 - u[u.sum(1) > 1]
        out[ids] = cKDTree(np.concatenate([t.reshape(-1, 3), a[n] + b[n] * u[:, :1] + c[n] * u[:, 1:]])).query([points[i]['at'] for i in ids])[0] > HANGS
    return out


def pack(root, worlds, lamps, points, far=()):
    """one world's file"""
    from scipy.spatial import cKDTree
    L = [dict(l, world=i) for i, n in enumerate(worlds) for l in lamps.get(n, ())]
    L.sort(key=lambda l: (l['at'][1] // 1024, l['at'][0] // 1024, l['key']))
    P = [dict(p, world=i) for i, n in enumerate(worlds) for p in gather(points.get(n, ()))]; air = hanging(root, P, far); P = [p for p, h in zip(P, air) if not h]
    P.sort(key=lambda p: (p['at'][1] // 1024, p['at'][0] // 1024, p['key']))
    plugins = sorted({x['plugin'] for x in L + P}); regions = sorted({l['hours'] for l in L if l['hours']})
    lt = twins([l['world'] for l in L], [l['at'] for l in L]) if L else []; pt = twins([p['world'] for p in P], [p['at'] for p in P]) if P else []
    trees = {}; own = {(l['world'], l['key']): n for n, l in enumerate(L)}
    for i in range(len(worlds)):
        ids = [n for n, l in enumerate(L) if l['world'] == i and not l['window']]
        if ids: trees[i] = cKDTree([L[n]['at'] for n in ids]), ids
    out = [struct.pack(HEAD, MAGIC, len(L), len(P), len(worlds), len(plugins), len(regions), 0, max(lt, default=-1) + 1, max(pt, default=-1) + 1, *[0] * 6)]
    out += [n.encode('ascii').ljust(64, b'\0') for n in worlds] + [n.encode('cp1252').ljust(64, b'\0') for n in plugins] + [struct.pack(REGION, *h) for h in regions]
    for l, t in zip(L, lt):
        out.append(struct.pack(LAMP, *l['at'], l['reach'], *l['light'], l['amount'], l['period'], regions.index(l['hours']) if l['hours'] else 0xFFFF, l['world'], l['key'] & 0xFFFFFF,
                               plugins.index(l['plugin']), l['flags'], 0, 0, 0, t))
    lone = 0
    for p, t in zip(P, pt):
        lamp = -1; window = p['kind'] == 'window'; size = p['high'] / 140 if window else SIZES[p['kind']]
        if window: lamp = own[p['world'], p['key']]
        elif p['world'] in trees:
            d, n = trees[p['world']][0].query(p['at'])
            if d <= OF_FLAME: lamp = trees[p['world']][1][n]
        lone += lamp < 0
        light = L[lamp]['light'] if lamp >= 0 else COLOURS[p['kind']]; most = max(light) / (SOFT if window else 1)
        out.append(struct.pack(POINT, *p['at'], size * min(p['many'], 6) ** .5, *[x / most for x in light], lamp, p['key'] & 0xFFFFFF, plugins.index(p['plugin']), p['world'], ROAD if p['road'] else 0, 0, t))
    return b''.join(out), L, P, dict(twins=sum(t >= 0 for t in lt), regions=len(regions), lone=lone, air=int(air.sum()))


def see(root, me):
    return struct.pack(HEAD, MAGIC, 0, 0, 1, 0, 0, SEE, 0, 0, *[0] * 6) + root.encode('ascii').ljust(64, b'\0')


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--out'); ap.add_argument('--count', action='store_true'); ap.add_argument('--order'); ap.add_argument('--data')
    ap.add_argument('--fixes'); ap.add_argument('--far', action='append')
    ap.add_argument('--lodgen', default=str(WORKSPACE / 'local-tools' / 'lodgen')); ap.add_argument('--road', default=str(WORKSPACE / 'skyrp/skymp5-client/src/services/services/roadLanternsData.ts'))
    a = ap.parse_args(); begun = time.time()
    if not a.out and not a.count: ap.error('--out <Data>, or --count')
    far = a.far or [d for d in FAR if os.path.isdir(d)]
    if not far: print('WARNING: no distant views found (--far): flames that hang in the air stay in')
    w, lamps, points, left = read(a)
    if not any(l['flags'] & ROAD for q in lamps.values() for l in q): print('WARNING: no road lantern found (%s): the Road lanterns row then leaves their far light on' % a.road)
    town = {t: r for r, q in TOWNS.items() for t in q}; to = pathlib.Path(a.out or '.') / 'textures/dovakarn/farshade'; total = 0
    if a.out: to.mkdir(parents=True, exist_ok=True)
    for root in sorted((set(lamps) | set(points)) - set(town), key=lambda n: -len(lamps.get(n, ()))):
        worlds = [root, *TOWNS.get(root, ())]; b, L, P, more = pack(root, worlds, lamps, points, far)
        if not L: continue
        total += len(b)
        if a.out: (to / (root + '.lamps')).write_bytes(b)
        if len(L) < 20 and not a.count: continue
        print('%-26s %5d lamps (%d on the hours of a region, %d in two worlds at once), %5d points (%d without a lamp, %d more would hang in the air), %.0f KB' % (root, len(L), sum(l['hours'] is not None for l in L), more['twins'], len(P), more['lone'], more['air'], len(b) / 1024))
        for i, n in enumerate(worlds[1:], 1):
            print('    %-26s %4d lamps: %d windows, %d flicker, %d road lanterns; %d points' % (n, sum(l['world'] == i for l in L), sum(l['world'] == i and l['window'] for l in L), sum(l['world'] == i and l['amount'] > 0 for l in L), sum(l['world'] == i and l['flags'] & ROAD > 0 for l in L), sum(p['world'] == i for p in P)))
            if a.out: b = see(root, n); (to / (n + '.lamps')).write_bytes(b); total += len(b)
    print('left out:', dict(left)); print('%.1f MB in all, %.0f s' % (total / 1048576, time.time() - begun))
    return 0


if __name__ == '__main__': sys.exit(main())
