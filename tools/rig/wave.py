# wave.py <in.glb> <out.glb> [frames] [fps]: an action "wave" for a game character's body (as Legends Studio exports a
# character part, the body's bones): the right arm raised and waving, a sway at the waist - a looping test motion
import bpy, sys, math
from mathutils import Matrix
argv = sys.argv[sys.argv.index("--")+1:]
src, dst = argv[0], argv[1]
N = int(argv[2]) if len(argv) > 2 else 120
FPS = int(argv[3]) if len(argv) > 3 else 60
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=src)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
if arm.animation_data: arm.animation_data.action = None
for a in list(bpy.data.actions): bpy.data.actions.remove(a)
act = bpy.data.actions.new('wave')
arm.animation_data_create(); arm.animation_data.action = act
def key(b, f, ang, axis):  # (a rotation about a world axis, in the bone's rest frame)
    pb = arm.pose.bones[b]; pb.rotation_mode = 'QUATERNION'
    B = arm.data.bones[b].matrix_local.to_3x3()
    pb.rotation_quaternion = (B.inverted() @ Matrix.Rotation(ang, 3, axis) @ B).to_quaternion()
    pb.keyframe_insert('rotation_quaternion', frame=f)
for f in list(range(0, N, 6)) + [N]:
    ph = f / N * 2 * math.pi
    key('right_arm_01', f, math.radians(100), 'Y')                       # (raised: Blender +Y is the model's back)
    key('right_arm_02', f, math.radians(30) * math.sin(2 * ph), 'Y')     # (waving, twice a loop)
    key('waist', f, math.radians(10) * math.sin(ph), 'Z')                # (a sway)
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, N
bpy.context.scene.render.fps = FPS
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", dst)
