# dance.py <in.glb> <out.glb>: an action "dance" for a game model as exported: the waist swaying +-30 degrees and both
# arms (bones named *arm_01*) swung up and down - an unmistakable motion for new-motion tests (1 s loop at 30 fps)
import bpy, sys, math
from mathutils import Matrix
argv = sys.argv[sys.argv.index("--")+1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=argv[0])
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
if arm.animation_data: arm.animation_data.action = None
for a in list(bpy.data.actions): bpy.data.actions.remove(a)
act = bpy.data.actions.new('dance')
arm.animation_data_create(); arm.animation_data.action = act
def key(b, f, ang, axis):
    pb = arm.pose.bones[b]; pb.rotation_mode = 'QUATERNION'
    B = arm.data.bones[b].matrix_local.to_3x3()
    pb.rotation_quaternion = (B.inverted() @ Matrix.Rotation(ang, 3, axis) @ B).to_quaternion()
    pb.keyframe_insert('rotation_quaternion', frame=f)
arms = [b.name for b in arm.data.bones if 'arm_01' in b.name]
print("ARMS", arms)
for f in range(0, 31, 5):
    ph = f / 30 * 2 * math.pi
    key('waist', f, math.radians(30) * math.sin(ph), 'Z')
    for b in arms:
        side = 1 if b.startswith('left') else -1
        key(b, f, math.radians(70) * (0.5 + 0.5 * math.sin(ph * 2)) * side, 'Y')
bpy.context.scene.frame_start, bpy.context.scene.frame_end = 0, 30
bpy.context.scene.render.fps = 30
bpy.ops.export_scene.gltf(filepath=argv[1], export_format='GLB', export_animations=True, export_skins=True)
print("WROTE", argv[1])
