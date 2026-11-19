# tail.py <in.glb> <out.glb> <parent bone> <mesh for the material and uv> [FPS PERIOD]: a character (as Legends Studio
# exports it) + a tail: three NEW bones tail_01..03 from behind <parent bone>, a tube skinned to them (blended along
# its length, coloured from the mesh's texture at its back) and an action "tailwag" (one swing per PERIOD frames)
import bpy, sys, math, bmesh
from mathutils import Vector, Matrix
argv = sys.argv[sys.argv.index("--")+1:]
src, dst, pbone, uvmesh = argv[0], argv[1], argv[2], argv[3]
FPS = int(argv[4]) if len(argv) > 4 else 30
PERIOD = int(argv[5]) if len(argv) > 5 else 60
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=src)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
src_mesh = bpy.data.objects[uvmesh]
top = arm.data.bones[pbone].head_local.copy()
mw = arm.matrix_world.inverted() @ src_mesh.matrix_world
ys = []
for o in bpy.data.objects:  # (the back of everything at that height: clothes, bags)
    if o.type != 'MESH' or o.name.startswith('Icosphere') or 'obj' in o.name or 'phone' in o.name: continue  # (not bags, props)
    m2 = arm.matrix_world.inverted() @ o.matrix_world
    ys += [(m2 @ v.co).y for v in o.data.vertices if abs((m2 @ v.co).z - top.z) < 0.06 and abs((m2 @ v.co).x) < 0.1]
y0 = (max(ys) if ys else top.y + 0.12) - 0.02
pts = [Vector((0, y0, top.z - 0.02)), Vector((0, y0 + 0.20, top.z - 0.08)), Vector((0, y0 + 0.36, top.z + 0.15)),
       Vector((0, y0 + 0.34, top.z + 0.48))]  # (curling up behind: a squirrel's)
print("PARENT", pbone, tuple(round(x, 3) for x in top), "tail from y", round(y0, 3))
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='EDIT')
prev = arm.data.edit_bones[pbone]
names = []
for i in range(3):
    eb = arm.data.edit_bones.new('tail_%02d' % (i + 1))
    eb.head, eb.tail = pts[i], pts[i + 1]
    eb.parent = prev
    prev = eb
    names.append(eb.name)
bpy.ops.object.mode_set(mode='OBJECT')
best, buv = 1e9, (0.5, 0.5)
uvl = src_mesh.data.uv_layers.active
for poly in src_mesh.data.polygons:
    for li in poly.loop_indices:
        p = mw @ src_mesh.data.vertices[src_mesh.data.loops[li].vertex_index].co
        d = (p - pts[0]).length
        if d < best: best, buv = d, tuple(uvl.data[li].uv)
me = bpy.data.meshes.new(src_mesh.data.name)
bm = bmesh.new()
uv = bm.loops.layers.uv.new('UVMap')
NR, NS = 10, 12
rings = []
for k in range(NS + 1):
    t = k / NS * 3
    i = min(int(t), 2)
    c = pts[i].lerp(pts[i + 1], t - i)
    d = (pts[i + 1] - pts[i]).normalized()
    side = d.cross(Vector((1, 0, 0))).normalized()
    up = d.cross(side).normalized()
    r = 0.07 + 0.03 * math.sin(math.pi * k / NS) - 0.04 * k / NS
    rings.append([bm.verts.new(c + (side * math.cos(a) + up * math.sin(a)) * r) for a in [j / NR * 2 * math.pi for j in range(NR)]])
for k in range(NS):
    for j in range(NR):
        bm.faces.new((rings[k][j], rings[k][(j + 1) % NR], rings[k + 1][(j + 1) % NR], rings[k + 1][j]))
tip = bm.verts.new(pts[3] + (pts[3] - pts[2]).normalized() * 0.03)
for j in range(NR): bm.faces.new((rings[NS][j], rings[NS][(j + 1) % NR], tip))
bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
for f in bm.faces:
    for l in f.loops: l[uv].uv = buv
bm.to_mesh(me)
bm.free()
me.materials.append(src_mesh.data.materials[0])
tail = bpy.data.objects.new('tail', me)
bpy.context.scene.collection.objects.link(tail)
tail.parent = arm
for n in names: tail.vertex_groups.new(name=n)
for v in me.vertices:  # (by distance along the chain)
    best_i, bd = 0, 1e9
    for i in range(3):
        a, b = pts[i], pts[i + 1]
        t = max(0, min(1, (v.co - a).dot(b - a) / (b - a).length_squared))
        dd = (a.lerp(b, t) - v.co).length
        if dd < bd: bd, best_i, bt = dd, i, t
    tail.vertex_groups[names[best_i]].add([v.index], 1 - bt * 0.4 if best_i < 2 else 1.0, 'REPLACE')
    if best_i < 2: tail.vertex_groups[names[best_i + 1]].add([v.index], bt * 0.4, 'REPLACE')
tail.modifiers.new('Armature', 'ARMATURE').object = arm
if arm.animation_data: arm.animation_data.action = None
for a in list(bpy.data.actions): bpy.data.actions.remove(a)
act = bpy.data.actions.new('tailwag')
arm.animation_data_create(); arm.animation_data.action = act
def key(b, f, ang):
    pb = arm.pose.bones[b]; pb.rotation_mode = 'QUATERNION'
    B = arm.data.bones[b].matrix_local.to_3x3()
    pb.rotation_quaternion = (B.inverted() @ Matrix.Rotation(ang, 3, 'Z') @ B).to_quaternion()
    pb.keyframe_insert('rotation_quaternion', frame=f)
for f in list(range(0, PERIOD, 4)) + [PERIOD]:
    ph = f / PERIOD * 2 * math.pi
    for i, n in enumerate(names): key(n, f, math.radians(22 + 6 * i) * math.sin(ph - 0.7 * i))
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, PERIOD
bpy.context.scene.render.fps = FPS
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", dst)
