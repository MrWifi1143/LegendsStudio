# custom.py <out.glb> [height]: a fully custom rigged test creature made from scratch - its own mesh, skeleton
# (root > body > head / ears, body > tail_1 > tail_2 > tail_3), a painted PNG texture and an "idle" action (tail wag,
# head bob, ear flick, a breath) - to import over a game Pokemon with Legends Studio's own-skeleton mode
import bpy, sys, math, bmesh
from mathutils import Vector, Matrix
argv = sys.argv[sys.argv.index("--")+1:]
dst = argv[0]
H = float(argv[1]) if len(argv) > 1 else 0.6   # total height (m)
s = H / 0.6
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
# Blender is Z up; forward = -Y (the game's +Z after export: glTF +Y up, the model faces +Z)
# ---- armature
arm_data = bpy.data.armatures.new('CritterRig')
arm = bpy.data.objects.new('CritterRig', arm_data)
bpy.context.scene.collection.objects.link(arm)
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='EDIT')
def bone(name, head, tail, parent=None):
    b = arm_data.edit_bones.new(name)
    b.head, b.tail = Vector(head) * s, Vector(tail) * s
    if parent: b.parent = arm_data.edit_bones[parent]
    return b
bone('root', (0, 0, 0), (0, 0, 0.08))
bone('body', (0, 0, 0.20), (0, 0, 0.34), 'root')
bone('head', (0, -0.02, 0.36), (0, -0.02, 0.52), 'body')
bone('ear_l', (0.07, -0.02, 0.50), (0.12, -0.02, 0.60), 'head')
bone('ear_r', (-0.07, -0.02, 0.50), (-0.12, -0.02, 0.60), 'head')
bone('tail_1', (0, 0.14, 0.16), (0, 0.24, 0.20), 'body')
bone('tail_2', (0, 0.24, 0.20), (0, 0.32, 0.27), 'tail_1')
bone('tail_3', (0, 0.32, 0.27), (0, 0.37, 0.37), 'tail_2')
bpy.ops.object.mode_set(mode='OBJECT')
# ---- texture: orange body, cream belly band, dark blue stripes, a yellow tail tip (by v)
W = 256
img = bpy.data.images.new('critter_tex', W, W, alpha=False)
px = [0.0] * (W * W * 4)
for y in range(W):
    for x in range(W):
        v = y / W
        c = (1.0, 0.45, 0.08)
        if 0.40 < v < 0.55: c = (1.0, 0.9, 0.7)
        if (x // 16) % 4 == 0 and v < 0.40: c = (0.08, 0.12, 0.55)
        if v > 0.80: c = (1.0, 0.9, 0.1)
        if 0.60 < v < 0.80: c = (0.15, 0.6, 1.0)
        i = (y * W + x) * 4
        px[i:i + 4] = [c[0], c[1], c[2], 1.0]
img.pixels = px
img.filepath_raw = dst.rsplit('/', 1)[0] + '/critter_tex.png'
img.file_format = 'PNG'
img.save()
mat = bpy.data.materials.new('critter_mat')
mat.use_nodes = True
bsdf = mat.node_tree.nodes.get('Principled BSDF')
tex = mat.node_tree.nodes.new('ShaderNodeTexImage')
tex.image = img
mat.node_tree.links.new(tex.outputs['Color'], bsdf.inputs['Base Color'])
# ---- mesh: primitives, each in a uv band of the texture (v ranges above), weighted to its bone(s)
bm = bmesh.new()
uvl = bm.loops.layers.uv.new('UVMap')
dl = bm.verts.layers.deform.new()
names = ['root', 'body', 'head', 'ear_l', 'ear_r', 'tail_1', 'tail_2', 'tail_3']
gi = {n: i for i, n in enumerate(names)}
def add(geom_fn, center, vband, weights_fn):
    before = set(bm.verts)
    geom_fn()
    new = [v for v in bm.verts if v not in before]
    for v in new:
        v.co = v.co + Vector(center) * s
        for n, w in weights_fn(v.co).items():
            if w > 0: v[dl][gi[n]] = w
    newset = set(new)
    for f in bm.faces:
        if f.verts[0] in newset:
            for l in f.loops:
                p = l.vert.co - Vector(center) * s
                u = (math.atan2(p.y, p.x) / (2 * math.pi)) % 1.0
                l[uvl].uv = (u, vband[0] + (vband[1] - vband[0]) * min(1, max(0, (p.z / (0.25 * s)) * 0.5 + 0.5)))
def sphere(r, segs=24, rings=14):
    return lambda: bmesh.ops.create_uvsphere(bm, u_segments=segs, v_segments=rings, radius=r * s)
def cone(r1, r2, d, segs=16):
    return lambda: bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=r1 * s, radius2=r2 * s, depth=d * s)
add(sphere(0.17), (0, 0.02, 0.22), (0.05, 0.55), lambda p: {'body': 1.0})
add(sphere(0.13), (0, -0.03, 0.46), (0.40, 0.55), lambda p: {'head': 1.0})
for side, n in ((1, 'ear_l'), (-1, 'ear_r')):
    before = set(bm.verts)
    bmesh.ops.create_cone(bm, cap_ends=True, segments=10, radius1=0.035 * s, radius2=0.0, depth=0.12 * s)
    new = [v for v in bm.verts if v not in before]
    rot = Matrix.Rotation(-side * 0.45, 3, 'Y')
    for v in new:
        v.co = rot @ v.co + Vector((0.09 * side, -0.02, 0.58)) * s
        v[dl][gi[n]] = 1.0
    newset = set(new)
    for f in bm.faces:
        if f.verts[0] in newset:
            for l in f.loops: l[uvl].uv = (0.5, 0.7)
# the tail: a bent tube along tail_1..3, rings blended between the bones
pts = [Vector(p) * s for p in [(0, 0.12, 0.16), (0, 0.24, 0.20), (0, 0.32, 0.27), (0, 0.37, 0.37), (0, 0.38, 0.44)]]
ring = []
NR, NS = 12, 10
for k in range(NS + 1):
    t = k / NS * 4
    i = min(int(t), 3)
    a = t - i
    c = pts[i].lerp(pts[i + 1], a)
    d = (pts[i + 1] - pts[i]).normalized()
    side = d.cross(Vector((1, 0, 0))).normalized()
    up = d.cross(side).normalized()
    r = (0.06 - 0.035 * k / NS) * s
    vs = []
    for j in range(NR):
        ang = j / NR * 2 * math.pi
        v = bm.verts.new(c + (side * math.cos(ang) + up * math.sin(ang)) * r)
        bi = min(int(t / 4 * 3), 2)
        f = t / 4 * 3 - bi
        bones = ['tail_1', 'tail_2', 'tail_3']
        v[dl][gi[bones[bi]]] = 1 - f * 0.5 if bi < 2 else 1.0
        if bi < 2: v[dl][gi[bones[bi + 1]]] = f * 0.5
        vs.append(v)
    ring.append(vs)
for k in range(NS):
    for j in range(NR):
        a, b = ring[k][j], ring[k][(j + 1) % NR]
        c2, d2 = ring[k + 1][(j + 1) % NR], ring[k + 1][j]
        f = bm.faces.new((a, b, c2, d2))
        for l, (uu, vv) in zip(f.loops, [(j / NR, k / NS), ((j + 1) / NR, k / NS), ((j + 1) / NR, (k + 1) / NS), (j / NR, (k + 1) / NS)]):
            l[uvl].uv = (uu, 0.60 + 0.39 * vv)
tip = bm.verts.new(pts[4] + (pts[4] - pts[3]).normalized() * 0.02 * s)
tip[dl][gi['tail_3']] = 1.0
for j in range(NR):
    f = bm.faces.new((ring[NS][j], ring[NS][(j + 1) % NR], tip))
    for l in f.loops: l[uvl].uv = (0.5, 0.95)
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
me = bpy.data.meshes.new('critter')
bm.to_mesh(me)
bm.free()
me.materials.append(mat)
for p in me.polygons: p.use_smooth = True
obj = bpy.data.objects.new('critter', me)
bpy.context.scene.collection.objects.link(obj)
for n in names: obj.vertex_groups.new(name=n)
obj.parent = arm
mod = obj.modifiers.new('Armature', 'ARMATURE')
mod.object = arm
# ---- the idle: 2 s at 30 fps
act = bpy.data.actions.new('idle')
arm.animation_data_create()
arm.animation_data.action = act
def key(bname, frame, angle, axis):
    pb = arm.pose.bones[bname]
    pb.rotation_mode = 'QUATERNION'
    B = arm_data.bones[bname].matrix_local.to_3x3()
    pb.rotation_quaternion = (B.inverted() @ Matrix.Rotation(angle, 3, axis) @ B).to_quaternion()
    pb.keyframe_insert('rotation_quaternion', frame=frame)
for f in range(0, 61, 5):
    ph = f / 60 * 2 * math.pi
    key('tail_1', f, math.radians(25) * math.sin(ph), 'Z')
    key('tail_2', f, math.radians(25) * math.sin(ph - 0.7), 'Z')
    key('tail_3', f, math.radians(30) * math.sin(ph - 1.4), 'Z')
    key('head', f, math.radians(10) * math.sin(2 * ph), 'X')
    key('ear_l', f, math.radians(20) * max(0, math.sin(3 * ph)), 'Y')
    key('ear_r', f, -math.radians(20) * max(0, math.sin(3 * ph + 1)), 'Y')
    pb = arm.pose.bones['body']
    pb.scale = (1, 1, 1 + 0.04 * math.sin(ph))
    pb.keyframe_insert('scale', frame=f)
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, 60
bpy.context.scene.render.fps = 30
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", dst, len(me.vertices), "vertices")
