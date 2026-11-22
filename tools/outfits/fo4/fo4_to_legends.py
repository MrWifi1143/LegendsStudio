# blender -b --python fo4_to_legends.py -- <base.glb> <out.glb> <texture.png> <shape-name> <nif> [<nif shape filter>...]
# A Fallout 4 outfit (.nif, BSTriShape skinned to the FO4 skeleton) refitted onto a Legends player body:
#   - the base game garment's glb (Studio's export: the player skeleton, rest pose T) gives the joints
#   - each FO4 bone is a segment (its origin -> the next bone's) matched with a player segment; a vertex moves with the
#     segments it is skinned to (the FO4 weights): axial lengths scaled per segment, cross-sections by one thickness
#     scale, rotated from the FO4 bind pose (arms 40 degrees down, Z up, -X left) onto the player's (T pose, Y up, +X left)
#   - the FO4 weights become player-joint weights by the same matching
#   - written as one mesh named <shape-name> (the base's other meshes but the skin dropped), the texture as its material
import bpy, bmesh, math, re, sys, os
import numpy as np
from mathutils import Vector, Matrix

a = sys.argv[sys.argv.index('--') + 1:]
base, out, tex, shape_name, nifp = a[:5]
filters = a[5:]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nif4

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=base)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
J = {b.name: (arm.matrix_world @ b.head_local) for b in arm.data.bones}  # (Blender Z up: x left, -y forward)


def jp(n):  # (a joint's rest position, as glTF Y-up: x, z, -y of Blender)
    v = J[n]
    return np.array([v.x, v.z, -v.y])


nif = nif4.Nif(nifp)
shapes = [s for s in nif.shapes if s['verts'] and s['bones'] and (not filters or any(f in s['name'] for f in filters))]
print('shapes', [s['name'] for s in shapes])


def fo4_bone_pos(sh, b):
    rot, t, sc = sh['bone_bind'][b]
    R = np.array(rot).reshape(3, 3)
    p = -(R.T @ np.array(t)) / (sc or 1)
    return p


def conv(p):  # FO4 (Z up, +Y forward, -X left) -> glTF (Y up, +Z forward, +X left), still FO4 units
    return np.array([-p[0], p[2], p[1]])


# segment table: key -> (FO4 start bone pattern, FO4 end bone pattern, player start joint, player end joint)
SEG = {
    'pelvis': (r'^Pelvis', r'^SPINE2', 'waist', 'spine_02'),
    'spine1': (r'^SPINE1', r'^SPINE2', 'spine_01', 'spine_02'),
    'spine2': (r'^SPINE2', r'^Chest$', 'spine_02', 'spine_03'),
    'chest': (r'^Chest$', r'^Neck$', 'spine_03', 'neck'),
    'neck': (r'^Neck$', r'^Head', 'neck', 'head'),
    'head': (r'(?i)^Head', None, 'head', None),
}
for s, S in (('L', 'left'), ('R', 'right')):
    SEG[s + 'collar'] = (r'^%sArm_Collarbone$' % s, r'^%sArm_UpperArm' % s, S + '_shoulder', S + '_arm_01')
    SEG[s + 'upper'] = (r'^%sArm_UpperArm' % s, r'^%sArm_ForeArm1' % s, S + '_arm_01', S + '_arm_02')
    SEG[s + 'fore'] = (r'^%sArm_ForeArm1' % s, r'^%sArm_Hand$' % s, S + '_arm_02', S + '_hand')
    SEG[s + 'hand'] = (r'^%sArm_Hand$' % s, None, S + '_hand', None)
    SEG[s + 'thigh'] = (r'^%sLeg_Thigh_skin$|^%sLeg_Thigh$' % (s, s), r'^%sLeg_Calf_skin$|^%sLeg_Calf$' % (s, s), S + '_leg_01', S + '_leg_02')
    SEG[s + 'calf'] = (r'^%sLeg_Calf_skin$|^%sLeg_Calf$' % (s, s), r'^%sLeg_Foot' % s, S + '_leg_02', S + '_foot')
    SEG[s + 'foot'] = (r'^%sLeg_Foot' % s, None, S + '_foot', None)


def seg_of(b):  # which segment an FO4 bone moves with
    n = b
    for s in ('L', 'R'):
        if n.startswith(s + 'Arm_'):
            if 'Collar' in n: return s + 'collar'
            if 'UpperArm' in n or 'UpperTwist' in n or 'Bicep' in n or 'Shoulder' in n: return s + 'upper'
            if 'ForeArm' in n or 'Elbow' in n: return s + 'fore'
            return s + 'hand'
        if n.startswith(s + 'Leg_'):
            if 'Thigh' in n or 'Knee' in n: return s + 'thigh' if 'Knee' not in n else s + 'calf'
            if 'Calf' in n: return s + 'calf'
            return s + 'foot'
    if n.startswith('Pelvis') or 'Butt' in n: return 'pelvis'
    if n.upper().startswith('SPINE1') or 'Belly' in n or 'Stomach' in n: return 'spine1'
    if n.upper().startswith('SPINE2'): return 'spine2'
    if n.startswith('Chest') or 'Breast' in n or 'Rib' in n: return 'chest'
    if n.upper().startswith('NECK'): return 'neck'
    if n.upper().startswith('HEAD') or 'Hat' in n: return 'head'
    return None


# the FO4 bone positions (all shapes), glTF axes
fpos = {}
for sh in shapes:
    for b in sh['bones']:
        if b in sh['bone_bind']: fpos[b] = conv(fo4_bone_pos(sh, b))


def find(pat):
    for b, p in fpos.items():
        if re.search(pat, b): return p
    return None


# thickness: shoulder half-width ratio
ua = find(r'^LArm_UpperArm')
k = abs(jp('left_arm_01')[0]) / max(1e-6, abs(ua[0])) if ua is not None else 0.0085  # (no arm: about the body's)
print('thickness scale %.5f m per FO4 unit' % k)
xf = {}
for key, (fs, fe, ps, pe) in SEG.items():
    f0 = find(fs)
    if f0 is None: print('no FO4 bone for', key); continue
    p0 = jp(ps)
    if fe and pe and find(fe) is not None:
        fd = find(fe) - f0
        pd = jp(pe) - p0
        axial = np.linalg.norm(pd) / max(1e-6, np.linalg.norm(fd))
        fu, pu = fd / np.linalg.norm(fd), pd / np.linalg.norm(pd)
        R = np.array(Vector(fu).rotation_difference(Vector(pu)).to_matrix())
    else:
        fu = np.array([0, 1.0, 0]); axial = k; R = np.eye(3)
    xf[key] = (f0, p0, fu, axial, R)


def nearest_seg(p):  # (a bone of the outfit's own - cloth, helpers: the body segment nearest its origin)
    best, bd = None, 1e9
    for key, (fs, fe, ps, pe) in SEG.items():
        if key not in xf or key.endswith(('hand', 'foot', 'head')): continue
        a0 = find(fs); a1 = find(fe) if fe else None
        if a0 is None: continue
        if a1 is None: d = np.linalg.norm(p - a0)
        else:
            u = a1 - a0; t = np.clip(np.dot(p - a0, u) / max(1e-9, np.dot(u, u)), 0, 1); d = np.linalg.norm(p - (a0 + t * u))
        if d < bd: best, bd = key, d
    return best


def move(p, key):
    f0, p0, fu, axial, R = xf[key]
    q = p - f0
    pr = np.dot(q, fu) * fu
    return p0 + R @ (pr * axial + (q - pr) * k)


JOINT = {'pelvis': 'waist', 'spine1': 'spine_01', 'spine2': 'spine_02', 'chest': 'spine_03', 'neck': 'neck', 'head': 'head'}
for s, S in (('L', 'left'), ('R', 'right')):
    JOINT.update({s + 'collar': S + '_shoulder', s + 'upper': S + '_arm_01', s + 'fore': S + '_arm_02', s + 'hand': S + '_hand',
                  s + 'thigh': S + '_leg_01', s + 'calf': S + '_leg_02', s + 'foot': S + '_foot'})

verts, faces, uvs, groups = [], [], [], []
missing = set()
for sh in shapes:
    T = np.array(sh['translate']); sc = sh['scale'] or 1
    base_i = len(verts)
    for i, v in enumerate(sh['verts']):
        p = conv(np.array(v))  # (the vertices are in the skin space the bones' binds use: the shape transform not applied)
        ws = sh['weights'][i] if i < len(sh['weights']) else []
        acc, tot, g = np.zeros(3), 0.0, {}
        for bi, w in ws:
            b = sh['bones'][bi] if bi < len(sh['bones']) else ''
            key = seg_of(b)
            if (key is None or key not in xf) and b in fpos: key = nearest_seg(fpos[b]); missing.add(b + '->' + str(key))
            if key is None or key not in xf: missing.add(b); continue
            acc += w * move(p, key); tot += w
            g[JOINT[key]] = g.get(JOINT[key], 0) + w
        if tot <= 0: acc, tot, g = move(p, 'spine2'), 1.0, {'spine_02': 1.0}
        verts.append(acc / tot)
        groups.append({j: w / tot for j, w in g.items()})
        uvs.append(sh['uvs'][i] if i < len(sh['uvs']) else (0, 0))
    faces += [(base_i + a_, base_i + b_, base_i + c_) for a_, b_, c_ in sh['tris']]
FIT = os.environ.get('FIT_MESH')  # (a head piece: scaled uniformly to this base mesh's bounds - x width times FIT_PAD,
if FIT:                            #  centred on it in x / z, its top FIT_TOP above the base's top - and on the head joint)
    bo = [o for o in bpy.data.objects if o.type == 'MESH' and o.name.startswith(FIT)][0]
    bb = np.array([bo.matrix_world @ Vector(c) for c in bo.bound_box])
    bb = np.stack([bb[:, 0], bb[:, 2], -bb[:, 1]], 1)  # (Blender -> glTF axes)
    lo, hi = bb.min(0), bb.max(0)
    V = np.array(verts)
    vlo, vhi = V.min(0), V.max(0)
    s_ = (hi[0] - lo[0]) * float(os.environ.get('FIT_PAD', '1.08')) / (vhi[0] - vlo[0])
    c_, vc = (lo + hi) / 2, (vlo + vhi) / 2
    V = (V - vc) * s_
    V[:, 0] += c_[0]; V[:, 2] += c_[2] + float(os.environ.get('FIT_FWD', '0'))
    V[:, 1] += hi[1] + float(os.environ.get('FIT_TOP', '0.01')) - V[:, 1].max()
    verts = list(V)
    groups = [{'head': 1.0} for _ in verts]
    print('fitted to %s: scale %.4f, bounds %s .. %s' % (bo.name, s_, V.min(0), V.max(0)))
print('FO4 bones with no player segment (their weight dropped):', sorted(missing))

# the base's meshes out, but the skin (neck, hands)
for o in [o for o in bpy.data.objects if o.type == 'MESH']:
    if 'skin' not in o.name: bpy.data.objects.remove(o, do_unlink=True)
me = bpy.data.meshes.new(shape_name)
bv = [(v[0], -v[2], v[1]) for v in verts]  # (glTF Y up -> Blender Z up)
me.from_pydata(bv, [], faces)
me.update()
uvl = me.uv_layers.new(name='UVMap')
for poly in me.polygons:
    for li in poly.loop_indices:
        u, v = uvs[me.loops[li].vertex_index]
        uvl.data[li].uv = (u, 1 - v)
ob = bpy.data.objects.new(shape_name, me)
bpy.context.collection.objects.link(ob)
for j in J:
    ob.vertex_groups.new(name=j)
for i, g in enumerate(groups):
    for j, w in g.items(): ob.vertex_groups[j].add([i], w, 'REPLACE')
ob.parent = arm
mod = ob.modifiers.new('Armature', 'ARMATURE'); mod.object = arm
mat = bpy.data.materials.new(shape_name + '_mat'); mat.use_nodes = True
img = bpy.data.images.load(tex)
tn = mat.node_tree.nodes.new('ShaderNodeTexImage'); tn.image = img
mat.node_tree.links.new(tn.outputs['Color'], mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'])
me.materials.append(mat)
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB')
print('wrote', out, len(verts), 'vertices', len(faces), 'triangles')
