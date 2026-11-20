# newbone.py <in.glb> <out.glb> <parent bone> <tip mesh object>: a game model (as Legends Studio exports it) + a NEW
# bone "tail_flag" past <parent bone> (at the far end of <tip mesh>) with a flag mesh skinned to it, and an action
# "wag" that swings the new bone (and tail_01 a little)
import bpy, sys, math, bmesh
from mathutils import Matrix, Vector, Quaternion
argv = sys.argv[sys.argv.index("--")+1:]
src, dst, pbone, tipmesh = argv[0], argv[1], argv[2], argv[3]
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=src)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
sippo = bpy.data.objects[tipmesh]
# the tip: of the mesh's vertices weighted mostly to the parent bone, the one furthest from that bone's head
hips = arm.data.bones[pbone].head_local
mw = arm.matrix_world.inverted() @ sippo.matrix_world
gi = sippo.vertex_groups[pbone].index if pbone in sippo.vertex_groups else -1
tip, tipv = None, -1
for v in sippo.data.vertices:
    w = max([g.weight for g in v.groups if g.group == gi] or [0])
    if gi >= 0 and w < 0.5: continue
    p = mw @ v.co
    d = (p - hips).length
    if d > tipv: tipv, tip, tipi = d, p, v.index
if tip is None:  # (no vertex mostly on that bone: the mesh's furthest from it)
    for v in sippo.data.vertices:
        p = mw @ v.co
        d = (p - hips).length
        if d > tipv: tipv, tip, tipi = d, p, v.index
tip.x = 0  # (the models are symmetric: the flag on the middle line)
t3 = arm.data.bones[pbone].head_local
print("TIP", tipmesh, tuple(round(x, 3) for x in tip), pbone, tuple(round(x, 3) for x in t3))
# the new bone: from the tip outwards (away from tail_03)
dirv = (tip - t3).normalized()
head = tip + dirv * 0.01
tailp = head + dirv * 0.14
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode='EDIT')
eb = arm.data.edit_bones.new('tail_flag')
eb.head, eb.tail = head, tailp
eb.parent = arm.data.edit_bones[pbone]
bpy.ops.object.mode_set(mode='OBJECT')
# the flag: a thin box along the new bone, every vertex 100% tail_flag, uv of the tail tip's (a colour that's there)
uvl = sippo.data.uv_layers.active
tip_uv = None
for poly in sippo.data.polygons:
    for li in poly.loop_indices:
        if sippo.data.loops[li].vertex_index == tipi: tip_uv = uvl.data[li].uv.copy()
me = bpy.data.meshes.new(sippo.data.name)  # (the importer strips Blender's .001: the flag joins the tip mesh's shape)
bm = bmesh.new()
bmesh.ops.create_cube(bm, size=1.0)
side = dirv.cross(Vector((1, 0, 0)))
if side.length < 0.1: side = dirv.cross(Vector((0, 1, 0)))
side.normalize()
third = dirv.cross(side).normalized()
for v in bm.verts:
    c = v.co.copy()
    v.co = head + dirv * ((c.x + 0.5) * 0.14) + side * (c.y * 0.10) + third * (c.z * 0.025)
bm.to_mesh(me)
bm.free()
me.uv_layers.new(name='UVMap')
for d in me.uv_layers[0].data: d.uv = tip_uv
mat = sippo.data.materials[0]
me.materials.append(mat)
flag = bpy.data.objects.new('flag', me)
bpy.context.scene.collection.objects.link(flag)
flag.parent = arm
flag.matrix_world = arm.matrix_world
vg = flag.vertex_groups.new(name='tail_flag')
vg.add(list(range(len(me.vertices))), 1.0, 'REPLACE')
mod = flag.modifiers.new('Armature', 'ARMATURE')
mod.object = arm
# the action: tail_flag swings +-50 degrees about the up axis (through its head), tail_01 +-12
act = bpy.data.actions.new('wag')
arm.animation_data_create()
arm.animation_data.action = act
def key(bone, frame, ang, axis='Z'):
    pb = arm.pose.bones[bone]
    pb.rotation_mode = 'QUATERNION'
    B = arm.data.bones[bone].matrix_local.to_3x3()
    q = (B.inverted() @ Matrix.Rotation(ang, 3, axis) @ B).to_quaternion()
    pb.rotation_quaternion = q
    pb.keyframe_insert('rotation_quaternion', frame=frame)
for f, a in [(0, 0), (15, 50), (30, 0), (45, -50), (60, 0)]:
    key('tail_flag', f, math.radians(a))
    if 'tail_01' in arm.pose.bones: key('tail_01', f, math.radians(a * 12 / 50))
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, 60
bpy.context.scene.render.fps = 30
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", dst)
