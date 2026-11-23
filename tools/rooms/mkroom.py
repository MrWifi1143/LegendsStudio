#!/usr/bin/env python3
"""mkroom.py <out dir> [w d h] - a small furnished test room as a GLB + collision boxes (own geometry, procedural textures).

The room is centred on the origin, floor at y=0, x in [-w/2, w/2], z in [-d/2, d/2], walls h high, a ceiling, a door
panel in the middle of the south wall (z=-d/2, facing +z) and one in the north wall (facing -z), a table, a rug, two
pillars and a shelf. Every face's front points into the room (counter-clockwise seen from inside). Materials are named
after t1_i003's (floor01, floor02, wall01..04, obj01, symbol01) so Studio's interiormodel puts each on its own part.
Writes <out>/room.glb, <out>/collision.json ([{"min":[..],"max":[..]}]), <out>/room.json (doors, spawn)."""
import json, math, struct, sys, os, io
from PIL import Image, ImageDraw, ImageFilter
import random

out = sys.argv[1]
W, D, H = (float(a) for a in sys.argv[2:5]) if len(sys.argv) > 4 else (10.0, 8.0, 4.0)
os.makedirs(out, exist_ok=True)
rng = random.Random(7)


# ---------------------------------------------------------------- textures (256-512 px, tiling)
def planks():
    im = Image.new('RGB', (512, 512)); d = ImageDraw.Draw(im)
    for r in range(8):
        y0 = r * 64; off = rng.randrange(0, 512)
        base = (150 + rng.randrange(-15, 15), 100 + rng.randrange(-10, 10), 60 + rng.randrange(-10, 10))
        d.rectangle([0, y0, 511, y0 + 63], fill=base)
        for k in range(40):  # grain
            yy = y0 + rng.randrange(2, 62); c = tuple(max(0, v - rng.randrange(10, 30)) for v in base)
            d.line([0, yy, 511, yy + rng.randrange(-2, 3)], fill=c, width=1)
        d.line([0, y0, 511, y0], fill=(70, 45, 25), width=3)
        for x in (off, (off + 256) % 512): d.line([x, y0, x, y0 + 63], fill=(70, 45, 25), width=3)
    return im.filter(ImageFilter.SMOOTH)


def tiles():
    im = Image.new('RGB', (256, 256), (230, 228, 220)); d = ImageDraw.Draw(im)
    for i in range(4):
        for j in range(4):
            c = (40, 60, 90) if (i + j) % 2 else (225, 222, 212)
            d.rectangle([i * 64 + 2, j * 64 + 2, i * 64 + 61, j * 64 + 61], fill=c)
    return im


def plaster(col):
    im = Image.new('RGB', (256, 256), col); px = im.load()
    for y in range(256):
        for x in range(256):
            n = rng.randrange(-8, 9); r, g, b = col; px[x, y] = (r + n, g + n, b + n)
    return im.filter(ImageFilter.SMOOTH_MORE)


def wainscot():
    im = Image.new('RGB', (256, 256), (95, 60, 40)); d = ImageDraw.Draw(im)
    for x in range(0, 256, 64):
        d.rectangle([x + 8, 20, x + 56, 236], outline=(60, 38, 25), width=4)
    d.line([0, 4, 255, 4], fill=(140, 100, 70), width=8)
    return im


def ceiling():
    im = Image.new('RGB', (256, 256), (240, 238, 232)); d = ImageDraw.Draw(im)
    d.rectangle([0, 0, 255, 255], outline=(200, 196, 188), width=6)
    return im


def wood_dark():
    im = Image.new('RGB', (256, 256), (80, 50, 30)); d = ImageDraw.Draw(im)
    for k in range(60):
        y = rng.randrange(256); d.line([0, y, 255, y], fill=(60 + rng.randrange(20), 38, 22))
    return im


def sign():
    im = Image.new('RGB', (256, 256), (180, 30, 40)); d = ImageDraw.Draw(im)
    d.ellipse([28, 28, 228, 228], outline=(255, 230, 120), width=14)
    d.polygon([(128, 50), (150, 110), (215, 110), (162, 148), (182, 210), (128, 172), (74, 210), (94, 148), (41, 110), (106, 110)],
              fill=(255, 230, 120))
    return im


MATS = [  # name, image, metres per texture repeat
    ('t1_i003_floor01', planks(), 2.0),
    ('t1_i003_floor02', tiles(), 1.0),
    ('t1_i003_wall01', plaster((214, 200, 170)), 2.0),
    ('t1_i003_wall02', wainscot(), 1.2),
    ('t1_i003_wall03', ceiling(), 1.5),
    ('t1_i003_wall04', plaster((120, 140, 160)), 2.0),
    ('t1_i003_obj01', wood_dark(), 1.0),
    ('t1_i003_symbol01', sign(), 1.0),
]
MI = {m[0]: i for i, m in enumerate(MATS)}
prims = {m[0]: ([], [], [], []) for m in MATS}  # pos, nrm, uv, idx


def quad(mat, p0, p1, p2, p3, n, rep=None, uvs=None):
    """a quad p0..p3 counter-clockwise seen from its front (normal n)"""
    P, N, U, I = prims[mat]
    b = len(P) // 3
    r = rep or [m[2] for m in MATS if m[0] == mat][0]
    if uvs is None:  # planar: the quad's own edges
        ex = [p1[k] - p0[k] for k in range(3)]; ey = [p3[k] - p0[k] for k in range(3)]
        lx = math.sqrt(sum(v * v for v in ex)); ly = math.sqrt(sum(v * v for v in ey))
        uvs = [(0, 0), (lx / r, 0), (lx / r, ly / r), (0, ly / r)]
    e1 = [p1[k] - p0[k] for k in range(3)]; e2 = [p2[k] - p0[k] for k in range(3)]
    cr = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
    if sum(cr[k] * n[k] for k in range(3)) < 0:  # (wound the other way: turned so the front faces n)
        p0, p1, p2, p3 = p3, p2, p1, p0; uvs = [uvs[3], uvs[2], uvs[1], uvs[0]]
    for p, uv in zip((p0, p1, p2, p3), uvs):
        P.extend(p); N.extend(n); U.extend((uv[0], 1 - uv[1]))
    I.extend([b, b + 1, b + 2, b, b + 2, b + 3])


def box(mat, lo, hi, faces='xXyYzZ', inward=False):
    """an axis box's faces (outward fronts; inward=True: seen from inside)"""
    x0, y0, z0 = lo; x1, y1, z1 = hi
    F = {
        'x': ([x0, y0, z1], [x0, y0, z0], [x0, y1, z0], [x0, y1, z1], [-1, 0, 0]),
        'X': ([x1, y0, z0], [x1, y0, z1], [x1, y1, z1], [x1, y1, z0], [1, 0, 0]),
        'y': ([x0, y0, z1], [x1, y0, z1], [x1, y0, z0], [x0, y0, z0], [0, -1, 0]),
        'Y': ([x0, y1, z0], [x1, y1, z0], [x1, y1, z1], [x0, y1, z1], [0, 1, 0]),
        'z': ([x1, y0, z0], [x0, y0, z0], [x0, y1, z0], [x1, y1, z0], [0, 0, -1]),
        'Z': ([x0, y0, z1], [x1, y0, z1], [x1, y1, z1], [x0, y1, z1], [0, 0, 1]),
    }
    for f in faces:
        a, b, c, d, n = F[f]
        if inward: quad(mat, d, c, b, a, [-v for v in n])
        else: quad(mat, a, b, c, d, n)


hw, hd = W / 2, D / 2
WAIN = 1.0  # wainscot height
# floor (planks), a tiled rug in the middle
quad('t1_i003_floor01', [-hw, 0, hd], [hw, 0, hd], [hw, 0, -hd], [-hw, 0, -hd], [0, 1, 0])
box('t1_i003_floor02', [-2, 0, -1.5], [2, 0.01, 1.5], 'Y')
# ceiling (seen from below)
quad('t1_i003_wall03', [-hw, H, -hd], [hw, H, -hd], [hw, H, hd], [-hw, H, hd], [0, -1, 0])
# walls: wainscot below, plaster above; fronts into the room
def wall(a, b, n):  # a, b: floor corners (x, z) left to right seen from inside
    (ax, az), (bx, bz) = a, b
    quad('t1_i003_wall02', [ax, 0, az], [bx, 0, bz], [bx, WAIN, bz], [ax, WAIN, az], n)
    quad('t1_i003_wall01', [ax, WAIN, az], [bx, WAIN, bz], [bx, H, bz], [ax, H, az], n)
wall((-hw, -hd), (hw, -hd), [0, 0, 1])    # south
wall((hw, hd), (-hw, hd), [0, 0, -1])     # north
wall((-hw, hd), (-hw, -hd), [1, 0, 0])    # west
wall((hw, -hd), (hw, hd), [-1, 0, 0])     # east
# door panels on the south and north walls (dark wood, a frame), 1.4 x 2.4 m, 3 cm off the wall
def door(z, n):
    s = 1 if n[2] > 0 else -1
    zz = z + 0.03 * s
    x0, x1 = (-0.7, 0.7) if s > 0 else (0.7, -0.7)
    quad('t1_i003_obj01', [x0, 0, zz], [x1, 0, zz], [x1, 2.4, zz], [x0, 2.4, zz], n, uvs=[(0, 0), (1, 0), (1, 2.4), (0, 2.4)])
    knob = 0.5 * (1 if s > 0 else -1)
    box('t1_i003_symbol01', [knob - 0.05, 1.05, min(zz, zz + 0.08 * s)], [knob + 0.05, 1.15, max(zz, zz + 0.08 * s)])
if os.environ.get('MKROOM_DOORS') == '1':  # (flat door panels: off by default - the rooms place the game's door models instead)
    door(-hd, [0, 0, 1])
    door(hd, [0, 0, -1])
# a table (top + 4 legs), two pillars, a shelf against the east wall, a sign on the west wall
box('t1_i003_obj01', [-1.0, 0.72, -0.6], [1.0, 0.8, 0.6])
for lx in (-0.9, 0.85):
    for lz in (-0.5, 0.45):
        box('t1_i003_obj01', [lx, 0, lz], [lx + 0.05, 0.72, lz + 0.05], 'xXzZ')
PILLARS = os.environ.get('MKROOM_PILLARS') == '1'  # (off by default: plain blue boxes read as stray geometry in game)
for px in ((-hw + 2, hw - 2) if PILLARS else ()):
    box('t1_i003_wall04', [px - 0.25, 0, -0.25], [px + 0.25, H, 0.25], 'xXzZ')
box('t1_i003_obj01', [hw - 0.4, 0, 1.5], [hw, 1.8, 3.2], 'xyYzZ')
quad('t1_i003_symbol01', [-hw + 0.02, 1.4, 1.0], [-hw + 0.02, 1.4, -1.0], [-hw + 0.02, 3.4, -1.0], [-hw + 0.02, 3.4, 1.0], [1, 0, 0],
     uvs=[(0, 0), (1, 0), (1, 1), (0, 1)])

# every triangle's winding matches its normal (fronts counter-clockwise)
bad = 0
for name, (P, N, U, I) in prims.items():
    for t in range(0, len(I), 3):
        a, b, c = (P[3 * I[t + k]:3 * I[t + k] + 3] for k in range(3))
        e1 = [b[k] - a[k] for k in range(3)]; e2 = [c[k] - a[k] for k in range(3)]
        cr = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]]
        n = N[3 * I[t]:3 * I[t] + 3]
        if sum(cr[k] * n[k] for k in range(3)) <= 0: bad += 1
assert not bad, '%d triangles wound against their normal' % bad
# ---------------------------------------------------------------- GLB
bufs = bytearray(); views = []; accs = []
def add_view(data, target=None):
    while len(bufs) % 4: bufs.append(0)
    views.append({'buffer': 0, 'byteOffset': len(bufs), 'byteLength': len(data), **({'target': target} if target else {})})
    bufs.extend(data); return len(views) - 1
def add_acc(vals, comp, typ, n, target, minmax=False):
    fmt = {'f': 5126, 'I': 5125}[comp]
    v = add_view(struct.pack('<%d%s' % (len(vals), comp), *vals), target)
    a = {'bufferView': v, 'componentType': fmt, 'count': len(vals) // n, 'type': typ}
    if minmax:
        a['min'] = [min(vals[i::n]) for i in range(n)]; a['max'] = [max(vals[i::n]) for i in range(n)]
    accs.append(a); return len(accs) - 1
images, textures, materials, primitives = [], [], [], []
for i, (name, im, _) in enumerate(MATS):
    b = io.BytesIO(); im.save(b, 'PNG')
    images.append({'bufferView': add_view(bytes(b.getvalue())), 'mimeType': 'image/png', 'name': name})
    textures.append({'source': i})
    materials.append({'name': name, 'pbrMetallicRoughness': {'baseColorTexture': {'index': i}, 'metallicFactor': 0, 'roughnessFactor': 0.9}})
    P, N, U, I = prims[name]
    if not I: continue
    primitives.append({'attributes': {'POSITION': add_acc(P, 'f', 'VEC3', 3, 34962, True), 'NORMAL': add_acc(N, 'f', 'VEC3', 3, 34962),
                                      'TEXCOORD_0': add_acc(U, 'f', 'VEC2', 2, 34962)},
                       'indices': add_acc(I, 'I', 'SCALAR', 1, 34963), 'material': i})
gl = {'asset': {'version': '2.0', 'generator': 'mkroom.py'}, 'scene': 0, 'scenes': [{'nodes': [0]}],
      'nodes': [{'name': 'room', 'mesh': 0}], 'meshes': [{'name': 'room', 'primitives': primitives}],
      'materials': materials, 'textures': textures, 'images': images, 'samplers': [{}],
      'accessors': accs, 'bufferViews': views, 'buffers': [{'byteLength': len(bufs)}]}
for t in textures: t['sampler'] = 0
js = json.dumps(gl).encode()
js += b' ' * ((4 - len(js) % 4) % 4)
while len(bufs) % 4: bufs.append(0)
glb = struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(bufs)) + struct.pack('<II', len(js), 0x4E4F534A) + js + struct.pack('<II', len(bufs), 0x004E4942) + bufs
open(os.path.join(out, 'room.glb'), 'wb').write(glb)
T = 0.5
boxes = [  # solid boxes (full extents), metres
    {'min': [-hw - T, -1, -hd - T], 'max': [hw + T, 0, hd + T]},          # floor
    {'min': [-hw - T, H, -hd - T], 'max': [hw + T, H + T, hd + T]},       # ceiling
    {'min': [-hw - T, 0, -hd - T], 'max': [-hw, H, hd + T]},              # west
    {'min': [hw, 0, -hd - T], 'max': [hw + T, H, hd + T]},                # east
    {'min': [-hw, 0, -hd - T], 'max': [hw, H, -hd]},                      # south
    {'min': [-hw, 0, hd], 'max': [hw, H, hd + T]},                        # north
    {'min': [-1.0, 0, -0.6], 'max': [1.0, 0.8, 0.6]},                     # table
    {'min': [hw - 0.4, 0, 1.5], 'max': [hw, 1.8, 3.2]},                   # shelf
]
json.dump(boxes, open(os.path.join(out, 'collision.json'), 'w'))
info = {'size': [W, D, H], 'south_door': [0, 0, -hd + 0.05, 0], 'north_door': [0, 0, hd - 0.05, 180], 'spawn': [0, 0, -hd + 2, 0]}
json.dump(info, open(os.path.join(out, 'room.json'), 'w'), indent=1)
print('room.glb %d bytes, %d triangles, %d boxes' % (len(glb), sum(len(prims[m[0]][3]) for m in MATS) // 3, len(boxes)))
