# npcbody.py <in.glb> <out.glb> [helmet size m]: a fully custom character for a game character's body - <in.glb> is a character part
# as Legends Studio exports it (the body's bones). Every original mesh is dropped; a new one is built from scratch on
# the body's bones (a boxy robot: torso, helmet, limbs, rigid per bone, its own painted PNG texture) plus NEW bones of
# its own: an antenna (antenna_01..02 under "head") and a tail (tail_01..03 under "waist"). The game's motions move it.
import bpy, sys, math, bmesh
from mathutils import Vector, Matrix
argv = sys.argv[sys.argv.index("--")+1:]
src, dst = argv[0], argv[1]
HS = float(argv[2]) if len(argv) > 2 else 0.34  # (the helmet: big enough to hide the character's own face / hair)
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=src)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
keep_name = None
for o in list(bpy.data.objects):
    if o.type == 'MESH':
        if keep_name is None or len(o.data.vertices) > len(bpy.data.objects[keep_name].data.vertices): keep_name = o.name
mesh_name = bpy.data.objects[keep_name].data.name
for o in list(bpy.data.objects):
    if o.type == 'MESH': bpy.data.objects.remove(o)
B = arm.data.bones
P = lambda n: (arm.matrix_world @ B[n].head_local)
# ---- new bones
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='EDIT')
eb = arm.data.edit_bones
head_top = P('head') + Vector((0, 0, 0.13 + HS / 2))
a1 = eb.new('antenna_01'); a1.head, a1.tail = head_top, head_top + Vector((0, 0, 0.12)); a1.parent = eb['head']
a2 = eb.new('antenna_02'); a2.head, a2.tail = a1.tail, a1.tail + Vector((0, 0, 0.12)); a2.parent = a1
w0 = P('waist') + Vector((0, 0.16, -0.02))
tails = [w0 + Vector((0, 0.16 * i, -0.10 * i + 0.02 * i * i)) for i in range(4)]
prev = eb['waist']
for i in range(3):
    t = eb.new('tail_%02d' % (i + 1)); t.head, t.tail = tails[i], tails[i + 1]; t.parent = prev; prev = t
bpy.ops.object.mode_set(mode='OBJECT')
# ---- texture: bands by v - steel blue body, yellow trim, red helmet with a dark visor, green antenna/tail
W = 256
img = bpy.data.images.new('robot_tex', W, W, alpha=False)
px = [0.0] * (W * W * 4)
band = {}
def col(v, x):
    if v < 0.25: return (0.20, 0.35, 0.85) if (x // 32) % 2 else (0.25, 0.42, 0.95)   # body
    if v < 0.35: return (1.0, 0.85, 0.1)                                               # trim
    if v < 0.60: return (0.08, 0.08, 0.1) if 0.45 < v < 0.52 else (0.9, 0.12, 0.1)     # helmet + visor
    if v < 0.80: return (0.15, 0.85, 0.3)                                              # antenna / tail
    return (0.85, 0.85, 0.9)                                                           # limbs
for y in range(W):
    for x in range(W):
        c = col(y / W, x)
        i = (y * W + x) * 4
        px[i:i + 4] = [c[0], c[1], c[2], 1.0]
img.pixels = px
img.filepath_raw = dst.rsplit('/', 1)[0] + '/robot_tex.png'
img.file_format = 'PNG'
img.save()
mat = bpy.data.materials.new('robot_mat')
mat.use_nodes = True
tex = mat.node_tree.nodes.new('ShaderNodeTexImage'); tex.image = img
mat.node_tree.links.new(tex.outputs['Color'], mat.node_tree.nodes.get('Principled BSDF').inputs['Base Color'])
# ---- mesh
bm = bmesh.new()
uvl = bm.loops.layers.uv.new('UVMap')
dl = bm.verts.layers.deform.new()
groups = []
def gi(n):
    if n not in groups: groups.append(n)
    return groups.index(n)
def box(c, size, rot, bone, v0, v1, weights=None):
    before = set(bm.verts)
    bmesh.ops.create_cube(bm, size=1.0)
    new = [v for v in bm.verts if v not in before]
    for v in new:
        v.co = c + rot @ Vector((v.co.x * size[0], v.co.y * size[1], v.co.z * size[2]))
        for n, w in (weights(v.co) if weights else {bone: 1.0}).items():
            if w > 0: v[dl][gi(n)] = w
    ns = set(new)
    for f in bm.faces:
        if f.verts[0] in ns:
            for l in f.loops:
                p = rot.inverted() @ (l.vert.co - c)
                l[uvl].uv = ((p.x / size[0] + p.y / size[1]) * 0.5 + 0.5, v0 + (v1 - v0) * (p.z / size[2] + 0.5))
def seg(a, b, r, bone, v0=0.8, v1=1.0):  # a box between two points
    d = b - a
    rot = d.to_track_quat('Z', 'Y').to_matrix()
    box((a + b) / 2, (r, r, d.length + r * 0.5), rot, bone, v0, v1)
I = Matrix.Identity(3)
# torso: blended up the spine
z0, z1 = P('waist').z - 0.05, P('neck').z
def spine_w(p):
    t = (p.z - z0) / (z1 - z0)
    return {'spine_01': max(0, 1 - abs(t - 0.1) * 3), 'spine_02': max(0, 1 - abs(t - 0.5) * 3), 'spine_03': max(0, 1 - abs(t - 0.9) * 3), 'waist': max(0, -t * 3 + 0.3)}
box(Vector((0, 0, (z0 + z1) / 2)), (0.40, 0.26, z1 - z0), I, None, 0.0, 0.25, spine_w)
box(Vector((0, 0, z0 - 0.06)), (0.36, 0.24, 0.14), I, 'waist', 0.25, 0.35)          # belt
box(P('neck') + Vector((0, 0, 0.04)), (0.12, 0.12, 0.10), I, 'neck', 0.80, 1.0)
box(P('head') + Vector((0, -0.01, 0.13)), (HS, HS, HS), I, 'head', 0.35, 0.60)  # helmet (over the face)
seg(head_top - Vector((0, 0, 0.02)), head_top + Vector((0, 0, 0.12)), 0.025, 'antenna_01', 0.6, 0.8)
seg(head_top + Vector((0, 0, 0.12)), head_top + Vector((0, 0, 0.24)), 0.025, 'antenna_02', 0.6, 0.8)
box(head_top + Vector((0, 0, 0.27)), (0.07, 0.07, 0.07), I, 'antenna_02', 0.25, 0.35)
for s in ('left', 'right'):
    seg(P(s + '_arm_01'), P(s + '_arm_02'), 0.11, s + '_arm_01')
    seg(P(s + '_arm_02'), P(s + '_hand'), 0.09, s + '_arm_02')
    h = P(s + '_hand'); d = (P(s + '_hand') - P(s + '_arm_02')).normalized()
    seg(h, h + d * 0.12, 0.09, s + '_hand', 0.25, 0.35)
    seg(P(s + '_leg_01'), P(s + '_leg_02'), 0.14, s + '_leg_01')
    seg(P(s + '_leg_02'), P(s + '_foot'), 0.12, s + '_leg_02')
    f = P(s + '_foot'); t = P(s + '_toe')
    box(Vector(((f.x + t.x) / 2, (f.y + t.y) / 2 - 0.03, f.z * 0.5)), (0.12, abs(t.y - f.y) + 0.16, max(0.06, f.z)), I, s + '_foot', 0.25, 0.35)
for i in range(3):
    seg(tails[i], tails[i + 1], 0.09 - 0.02 * i, 'tail_%02d' % (i + 1), 0.6, 0.8)
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
me = bpy.data.meshes.new(mesh_name)  # (the original's name: its shape in the model)
bm.to_mesh(me)
bm.free()
me.materials.append(mat)
obj = bpy.data.objects.new('robot', me)
bpy.context.scene.collection.objects.link(obj)
for n in groups: obj.vertex_groups.new(name=n)
obj.parent = arm
obj.modifiers.new('Armature', 'ARMATURE').object = arm
if arm.animation_data: arm.animation_data.action = None
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=False, export_skins=True)
print("WROTE", dst, len(me.vertices), "vertices", len(groups), "bones used")
