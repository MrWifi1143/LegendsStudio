# blender -b --python fo4_to_legends.py -- <base.glb> <out.glb> <texture.png> <shape name> <nif>[|<shape filter>][@<tile>]...
# A Fallout 4 outfit (.nif, BSTriShape skinned to the FO4 skeleton) refitted onto a Legends player body:
#   - the base game garment's glb (Studio's export: the player skeleton at rest) gives the joints
#   - each FO4 bone segment (its origin -> the next bone's: spine, arms, legs, hand -> middle finger, finger joints) is
#     matched with the player's; a vertex moves with the segments it is skinned to (the FO4 weights): length scaled per
#     segment, cross-sections by one thickness scale (shoulder width), rotated from FO4's bind pose onto the player's.
#     Segments with no end (hand without finger joints, finger tips, feet, head) turn with their parent segment.
#   - the outfit's own bones (cloth, helpers) go with the nearest body segment
#   - FO4 weights become player-joint weights by the same matching (fingers onto the game's finger joints when it has
#     them, else the hand)
#   - each NIF's shapes use their own skin space (bone binds read per shape)
#   - <tile> (0, 1): a 2-wide texture atlas - that NIF's uvs go into its half (u / 2 + tile / 2); give the atlas PNG
#   - written as one mesh named <shape name>; the base's other meshes dropped (its skin meshes kept unless DROP_SKIN=1)
import bpy, re, sys, os
import numpy as np
from mathutils import Vector

a = sys.argv[sys.argv.index('--') + 1:]
base, out, tex, shape_name = a[:4]
specs = a[4:]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nif4

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=base)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
J = {b.name: (arm.matrix_world @ b.head_local) for b in arm.data.bones}


def jp(n):  # (a joint's rest position, glTF Y-up axes)
    v = J[n]
    return np.array([v.x, v.z, -v.y])


def conv(p):  # FO4 (Z up, +Y forward, +X right) -> glTF (Y up, +Z forward, +X left)
    return np.array([-p[0], p[2], p[1]])


FINGERS = [('1', 'thumb'), ('2', 'index'), ('3', 'middle'), ('4', 'ring'), ('5', 'pinky')]
# key -> (FO4 start bone, FO4 end bone | None, game start joint, game end joint | None, parent key)
SEG = {
    'pelvis': (r'^Pelvis', r'^SPINE2', 'waist', 'spine_02', None),
    'spine1': (r'^SPINE1', r'^SPINE2', 'spine_01', 'spine_02', None),
    'spine2': (r'^SPINE2', r'^Chest$', 'spine_02', 'spine_03', None),
    'chest': (r'^Chest$', r'^Neck$', 'spine_03', 'neck', None),
    'neck': (r'(?i)^Neck$', r'(?i)^Head', 'neck', 'head', None),
    'head': (r'(?i)^Head', None, 'head', None, 'neck'),
}
for s, S in (('L', 'left'), ('R', 'right')):
    SEG[s + 'collar'] = (r'^%sArm_Collarbone$' % s, r'^%sArm_UpperArm' % s, S + '_shoulder', S + '_arm_01', None)
    SEG[s + 'upper'] = (r'^%sArm_UpperArm' % s, r'^%sArm_ForeArm1' % s, S + '_arm_01', S + '_arm_02', None)
    SEG[s + 'fore'] = (r'^%sArm_ForeArm1' % s, r'^%sArm_Hand$' % s, S + '_arm_02', S + '_hand', None)
    has_f = S + '_middle_01' in J
    SEG[s + 'hand'] = (r'^%sArm_Hand$' % s, r'^%sArm_Finger31$' % s if has_f else None, S + '_hand', S + '_middle_01' if has_f else None, s + 'fore')
    for d, fn in FINGERS:
        for j in (1, 2, 3):
            if S + '_%s_0%d' % (fn, j) not in J: continue
            end = (r'^%sArm_Finger%s%d$' % (s, d, j + 1), S + '_%s_0%d' % (fn, j + 1)) if j < 3 else (None, None)
            SEG['%sf%s%d' % (s, d, j)] = (r'^%sArm_Finger%s%d$' % (s, d, j), end[0], S + '_%s_0%d' % (fn, j), end[1],
                                         '%sf%s%d' % (s, d, j - 1) if j > 1 else s + 'hand')
    SEG[s + 'thigh'] = (r'^%sLeg_Thigh_skin$|^%sLeg_Thigh$' % (s, s), r'^%sLeg_Calf_skin$|^%sLeg_Calf$' % (s, s), S + '_leg_01', S + '_leg_02', None)
    SEG[s + 'calf'] = (r'^%sLeg_Calf_skin$|^%sLeg_Calf$' % (s, s), r'^%sLeg_Foot' % s, S + '_leg_02', S + '_foot', None)
    SEG[s + 'foot'] = (r'^%sLeg_Foot' % s, None, S + '_foot', None, s + 'calf')


def seg_of(n):  # the segment an FO4 bone moves with
    for s in ('L', 'R'):
        if n.startswith(s + 'Arm_'):
            m = re.search(r'Finger(\d)(\d)', n)
            if m:
                k = '%sf%s%s' % (s, m.group(1), m.group(2))
                return k if k in SEG else s + 'hand'
            if 'Collar' in n: return s + 'collar'
            if 'UpperArm' in n or 'UpperTwist' in n or 'Bicep' in n or 'Shoulder' in n: return s + 'upper'
            if 'ForeArm' in n or 'Elbow' in n: return s + 'fore'
            return s + 'hand'
        if n.startswith(s + 'Leg_'):
            if 'Knee' in n or 'Calf' in n: return s + 'calf'
            if 'Thigh' in n: return s + 'thigh'
            return s + 'foot'
    if n.startswith('Pelvis') or 'Butt' in n: return 'pelvis'
    if n.upper().startswith('SPINE1') or 'Belly' in n or 'Stomach' in n: return 'spine1'
    if n.upper().startswith('SPINE2'): return 'spine2'
    if n.startswith('Chest') or 'Breast' in n or 'Rib' in n: return 'chest'
    if n.upper().startswith('NECK'): return 'neck'
    if n.upper().startswith('HEAD') or 'Hat' in n: return 'head'
    return None


def bone_pos(sh):  # (the shape's bones, its own skin space, glTF axes)
    out = {}
    for b, (rot, t, sc) in sh['bone_bind'].items():
        R = np.array(rot).reshape(3, 3)
        out[b] = conv(-(R.T @ np.array(t)) / (sc or 1))
    return out


shapes = []
for spec in specs:
    tile = None
    if '@' in spec: spec, tile = spec.rsplit('@', 1); tile = int(tile)
    filt = None
    if '|' in spec: spec, filt = spec.split('|', 1)
    for sh in nif4.Nif(spec).shapes:
        if sh['verts'] and sh['bones'] and (not filt or filt in sh['name']):
            shapes.append((sh, tile, bone_pos(sh)))
print('shapes', [s[0]['name'] for s in shapes])

# thickness: shoulder half-width ratio (the first shape with an upper arm)
k = None
for sh, _, fp in shapes:
    ua = [p for b, p in fp.items() if b.startswith('LArm_UpperArm')]
    if ua: k = abs(jp('left_arm_01')[0]) / max(1e-6, abs(ua[0][0])); break
k = k or 0.0085
print('thickness scale %.5f m per FO4 unit' % k)


def transforms(fp):  # the shape's segment transforms: key -> (FO4 origin, game origin, FO4 axis, axial scale, rotation)
    def find(pat):
        if not pat: return None
        for b, p in fp.items():
            if re.search(pat, b): return p
        return None
    xf = {}
    def get(key):
        if key in xf: return xf[key]
        fs, fe, ps, pe, parent = SEG[key]
        f0 = find(fs)
        if f0 is None or ps not in J: xf[key] = None; return None
        p0 = jp(ps)
        f1 = find(fe)
        if f1 is not None and pe and pe in J:
            fd, pd = f1 - f0, jp(pe) - p0
            fu = fd / np.linalg.norm(fd)
            axial = np.linalg.norm(pd) / max(1e-6, np.linalg.norm(fd))
            R = np.array(Vector(fu).rotation_difference(Vector(pd / np.linalg.norm(pd))).to_matrix())
        elif parent and get(parent) is not None:
            _, _, fu, axial, R = get(parent)
        else:
            fu, axial, R = np.array([0, 1.0, 0]), k, np.eye(3)
        xf[key] = (f0, p0, fu, axial, R)
        return xf[key]
    for key in SEG: get(key)
    return xf, find


JOINT = {'pelvis': 'waist', 'spine1': 'spine_01', 'spine2': 'spine_02', 'chest': 'spine_03', 'neck': 'neck', 'head': 'head'}
for s, S in (('L', 'left'), ('R', 'right')):
    JOINT.update({s + 'collar': S + '_shoulder', s + 'upper': S + '_arm_01', s + 'fore': S + '_arm_02', s + 'hand': S + '_hand',
                  s + 'thigh': S + '_leg_01', s + 'calf': S + '_leg_02', s + 'foot': S + '_foot'})
    for d, fn in FINGERS:
        for j in (1, 2, 3): JOINT['%sf%s%d' % (s, d, j)] = S + '_%s_0%d' % (fn, j)

verts, faces, uvs, groups = [], [], [], []
notes = set()
for sh, tile, fp in shapes:
    xf, find = transforms(fp)
    def nearest(p):  # (an outfit bone of its own: the body segment nearest its origin)
        best, bd = None, 1e9
        for key, (fs, fe, ps, pe, par) in SEG.items():
            if xf.get(key) is None or key.endswith(('hand', 'foot', 'head')) or re.match(r'^[LR]f\d', key): continue
            a0, a1 = find(fs), find(fe)
            if a1 is None: d = np.linalg.norm(p - a0)
            else:
                u = a1 - a0; t = np.clip(np.dot(p - a0, u) / max(1e-9, np.dot(u, u)), 0, 1); d = np.linalg.norm(p - (a0 + t * u))
            if d < bd: best, bd = key, d
        return best
    # (hands and fingers: their own thickness scale - the knuckle spread, index to pinky, game over FO4 - times HAND_THICK)
    HT = float(os.environ.get('HAND_THICK', '1'))
    i1, p1 = find(r'^LArm_Finger21$'), find(r'^LArm_Finger51$')
    if i1 is not None and p1 is not None and 'left_index_01' in J and 'left_pinky_01' in J:
        HT *= np.linalg.norm(jp('left_index_01') - jp('left_pinky_01')) / np.linalg.norm(i1 - p1) / k
        print('hand thickness x%.2f' % HT)
    def move(p, key):
        f0, p0, fu, axial, R = xf[key]
        q = p - f0
        pr = np.dot(q, fu) * fu
        kk = k * HT if key[1:] == 'hand' or re.match(r'^[LR]f\d', key) else k
        return p0 + R @ (pr * axial + (q - pr) * kk)
    # (DROP_FEET=1: the outfit's own shoes left out - its separate mesh islands mostly on the feet / calves with a share
    # on the feet - for the game's shoes to be worn instead)
    keep = None
    if os.environ.get('DROP_FEET'):
        nv = len(sh['verts']); par = list(range(nv))
        def root(x):
            while par[x] != x: par[x] = par[par[x]]; x = par[x]
            return x
        for x, y, z in sh['tris']: par[root(x)] = root(y); par[root(y)] = root(z)
        comp = {}
        for i in range(nv): comp.setdefault(root(i), []).append(i)
        keep = [True] * nv
        for ix in comp.values():
            foot = calf = tot = 0.0
            for i in ix:
                for bi, w in sh['weights'][i]:
                    b = sh['bones'][bi]; tot += w
                    if 'Foot' in b: foot += w
                    elif 'Calf' in b or 'Knee' in b: calf += w
            if tot and foot / tot >= 0.15 and (foot + calf) / tot >= 0.6:
                for i in ix: keep[i] = False
        notes.add('feet: %d of %d vertices left out' % (keep.count(False), nv))
    remap = {}
    base_i = len(verts)
    for i, v in enumerate(sh['verts']):
        if keep is not None and not keep[i]: continue
        remap[i] = len(verts) - base_i
        p = conv(np.array(v))  # (vertices in the skin space the binds use)
        acc, tot, g = np.zeros(3), 0.0, {}
        for bi, w in (sh['weights'][i] if i < len(sh['weights']) else []):
            b = sh['bones'][bi] if bi < len(sh['bones']) else ''
            key = seg_of(b)
            if (key is None or xf.get(key) is None) and b in fp: key = nearest(fp[b]); notes.add(b + '->' + str(key))
            if key is None or xf.get(key) is None: notes.add(b + ' dropped'); continue
            acc += w * move(p, key); tot += w
            g[JOINT[key]] = g.get(JOINT[key], 0) + w
        if tot <= 0: acc, tot, g = move(p, 'spine2'), 1.0, {'spine_02': 1.0}
        verts.append(acc / tot)
        groups.append({j: w / tot for j, w in g.items()})
        u, w = sh['uvs'][i] if i < len(sh['uvs']) else (0, 0)
        if tile is not None: u = u / 2 + tile / 2
        uvs.append((u, w))
    faces += [(base_i + remap[x], base_i + remap[y], base_i + remap[z]) for x, y, z in sh['tris'] if x in remap and y in remap and z in remap]
print('notes:', sorted(n for n in notes if 'CLOTH' not in n)[:40], len(notes))

for o in [o for o in bpy.data.objects if o.type == 'MESH']:
    if 'skin' not in o.name or os.environ.get('DROP_SKIN'): bpy.data.objects.remove(o, do_unlink=True)
    elif os.environ.get('SKIN_NO_HANDS'):  # (the kept skin without its hands and forearms: the outfit's gloves instead)
        import bmesh
        names = {g.index: g.name for g in o.vertex_groups}
        bm = bmesh.new(); bm.from_mesh(o.data)
        dl = bm.verts.layers.deform.active
        gone = []
        for v in bm.verts:
            ws = v[dl] if dl else {}
            best = max(ws.items(), key=lambda kv: kv[1])[0] if ws else None
            if best is not None and any(x in names.get(best, '') for x in ('hand', 'arm_02', 'finger', 'thumb', 'index', 'middle', 'ring', 'pinky')):
                gone.append(v)
        bmesh.ops.delete(bm, geom=gone, context='VERTS')
        bm.to_mesh(o.data); bm.free()
        print('skin', o.name, len(gone), 'hand vertices left out')
me = bpy.data.meshes.new(shape_name)
me.from_pydata([(v[0], -v[2], v[1]) for v in verts], [], faces)
me.update()
uvl = me.uv_layers.new(name='UVMap')
for poly in me.polygons:
    for li in poly.loop_indices:
        u, w = uvs[me.loops[li].vertex_index]
        uvl.data[li].uv = (u, 1 - w)
ob = bpy.data.objects.new(shape_name, me)
bpy.context.collection.objects.link(ob)
for j in J: ob.vertex_groups.new(name=j)
for i, g in enumerate(groups):
    for j, w in g.items(): ob.vertex_groups[j].add([i], w, 'REPLACE')
ob.parent = arm
md = ob.modifiers.new('Armature', 'ARMATURE'); md.object = arm
mat = bpy.data.materials.new(shape_name + '_mat'); mat.use_nodes = True
tn = mat.node_tree.nodes.new('ShaderNodeTexImage'); tn.image = bpy.data.images.load(tex)
mat.node_tree.links.new(tn.outputs['Color'], mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'])
me.materials.append(mat)
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB')
print('wrote', out, len(verts), 'vertices', len(faces), 'triangles')
