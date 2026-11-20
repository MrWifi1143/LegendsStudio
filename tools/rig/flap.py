# flap.py <in.glb> <out.glb> <bone> <axis> <degrees>: an action "flap" swinging <bone> 0 -> degrees -> 0 twice in 2 s
import bpy, sys, math
from mathutils import Matrix
argv = sys.argv[sys.argv.index("--")+1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=argv[0])
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
if arm.animation_data: arm.animation_data.action = None
for a in list(bpy.data.actions): bpy.data.actions.remove(a)
act = bpy.data.actions.new('flap')
arm.animation_data_create()
arm.animation_data.action = act
pb = arm.pose.bones[argv[2]]
pb.rotation_mode = 'QUATERNION'
B = arm.data.bones[argv[2]].matrix_local.to_3x3()
for f, k in [(0, 0), (15, 1), (30, 0), (45, 1), (60, 0)]:
    pb.rotation_quaternion = (B.inverted() @ Matrix.Rotation(math.radians(float(argv[4]) * k), 3, argv[3]) @ B).to_quaternion()
    pb.keyframe_insert('rotation_quaternion', frame=f)
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, 60
bpy.context.scene.render.fps = 30
bpy.ops.export_scene.gltf(filepath=argv[1], export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", argv[1])
