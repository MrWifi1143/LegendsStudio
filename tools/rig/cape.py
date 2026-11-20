# cape.py <in.glb> <out.glb> <parent bone> <mesh object for the material and uv>: a character (as Legends Studio exports
# it) + a cape: three NEW bones cape_01..03 hanging behind <parent bone>, a cape mesh skinned to them (blended along its
# length), and an action "capesway" swinging them back and forth (one swing per PERIOD frames at FPS)
import bpy, sys, math, bmesh
from mathutils import Vector, Matrix
argv = sys.argv[sys.argv.index("--")+1:]
src, dst, pbone, uvmesh = argv[0], argv[1], argv[2], argv[3]
FPS = int(argv[4]) if len(argv) > 4 else 30      # (the sway: one swing per PERIOD frames at FPS - match the motion it
PERIOD = int(argv[5]) if len(argv) > 5 else 60   #  merges into, so the loop closes: Arceus wait01_loop = 81 at 60)
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=src)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
src_mesh = bpy.data.objects[uvmesh]
top = arm.data.bones[pbone].head_local.copy()
print("PARENT", pbone, tuple(round(x, 3) for x in top))
back = Vector((0, 1, 0))  # (the game's models face +Z: Blender's -Y; the back is +Y)
src_mesh = bpy.data.objects[uvmesh]
mw0 = arm.matrix_world.inverted() @ src_mesh.matrix_world
ys = [(mw0 @ v.co).y for v in src_mesh.data.vertices if abs((mw0 @ v.co).z - top.z) < 0.08 and abs((mw0 @ v.co).x) < 0.12]
start = Vector((top.x, (max(ys) if ys else top.y + 0.11) + 0.025, top.z + 0.02))  # (just off the clothes' back)
L = max(0.3, start.z - 0.45)  # (down to about knee height)
pts = [start + Vector((0, 0.03 * i, -L * i / 3)) for i in range(4)]
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='EDIT')
prev = arm.data.edit_bones[pbone]
names = []
for i in range(3):
    eb = arm.data.edit_bones.new('cape_%02d' % (i + 1))
    eb.head, eb.tail = pts[i], pts[i + 1]
    eb.parent = prev
    prev = eb
    names.append(eb.name)
bpy.ops.object.mode_set(mode='OBJECT')
# a uv of the source mesh near the back of the parent bone (a colour from the outfit)
mw = arm.matrix_world.inverted() @ src_mesh.matrix_world
best, buv = 1e9, (0.5, 0.5)
uvl = src_mesh.data.uv_layers.active
for poly in src_mesh.data.polygons:
    for li in poly.loop_indices:
        p = mw @ src_mesh.data.vertices[src_mesh.data.loops[li].vertex_index].co
        d = (p - start).length
        if d < best: best, buv = d, tuple(uvl.data[li].uv)
me = bpy.data.meshes.new(src_mesh.data.name)  # (Blender makes it ".001": the importer puts it in that shape)
bm = bmesh.new()
W, rows = 0.36, 7
for side, dy in ((0, 0.0), (1, 0.008)):  # (two sheets a few mm apart, facing out and in: seen from both sides)
    verts = []
    for r in range(rows + 1):
        t = r / rows
        c = pts[0].lerp(pts[3], t) + Vector((0, dy, 0))
        w = W * (0.7 + 0.5 * t)
        verts.append([bm.verts.new(c + Vector((x * w / 2, 0, 0))) for x in (-1, 0, 1)])
    for r in range(rows):
        for k in range(2):
            q = (verts[r][k], verts[r][k + 1], verts[r + 1][k + 1], verts[r + 1][k])
            bm.faces.new(q if side == 0 else q[::-1])
bm.to_mesh(me)
bm.free()
me.uv_layers.new(name='UVMap')
for d in me.uv_layers[0].data: d.uv = buv
me.materials.append(src_mesh.data.materials[0])
cape = bpy.data.objects.new('cape', me)
bpy.context.scene.collection.objects.link(cape)
cape.parent = arm
for n in names: cape.vertex_groups.new(name=n)
for v in me.vertices:
    t = (pts[0].z - v.co.z) / L * 3  # 0..3 along the cape
    i = min(int(t), 2)
    f = t - i
    cape.vertex_groups[names[i]].add([v.index], 1 - f * 0.5 if i < 2 else 1.0, 'REPLACE')
    if i < 2: cape.vertex_groups[names[i + 1]].add([v.index], f * 0.5, 'REPLACE')
mod = cape.modifiers.new('Armature', 'ARMATURE'); mod.object = arm
if arm.animation_data: arm.animation_data.action = None
for a in list(bpy.data.actions): bpy.data.actions.remove(a)
act = bpy.data.actions.new('capesway')
arm.animation_data_create(); arm.animation_data.action = act
def key(b, f, ang):
    pb = arm.pose.bones[b]; pb.rotation_mode = 'QUATERNION'
    B = arm.data.bones[b].matrix_local.to_3x3()
    pb.rotation_quaternion = (B.inverted() @ Matrix.Rotation(ang, 3, 'X') @ B).to_quaternion()
    pb.keyframe_insert('rotation_quaternion', frame=f)
for f in list(range(0, PERIOD, 4)) + [PERIOD]:
    ph = f / PERIOD * 2 * math.pi
    for i, n in enumerate(names): key(n, f, math.radians(18 + 7 * i) * math.sin(ph - 0.6 * i) + math.radians(12))
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, PERIOD
bpy.context.scene.render.fps = FPS
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", dst)
