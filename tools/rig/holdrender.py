# holdrender.py <in.glb> <action> <frame> <out_hold.glb> <render dir>: the action's pose at <frame> held (an action
# "hold" keyed at 0 and 60 with that pose), exported; and Workbench renders of that pose from 8 directions
import bpy, sys, math
from mathutils import Vector
argv = sys.argv[sys.argv.index("--")+1:]
src, actname, frame, dst, rdir = argv[0], argv[1], int(argv[2]), argv[3], argv[4]
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=src)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
act = bpy.data.actions.get(actname) or [a for a in bpy.data.actions if a.name.startswith(actname)][0]
arm.animation_data.action = act
bpy.context.scene.render.fps = 30
bpy.context.scene.frame_set(frame)
pose = {pb.name: (pb.location.copy(), pb.rotation_quaternion.copy(), pb.scale.copy()) for pb in arm.pose.bones}
hold = bpy.data.actions.new('hold')
arm.animation_data.action = hold
for f in (0, 60):
    for pb in arm.pose.bones:
        l, q, s = pose[pb.name]
        pb.rotation_mode = 'QUATERNION'
        pb.location, pb.rotation_quaternion, pb.scale = l, q, s
        pb.keyframe_insert('location', frame=f); pb.keyframe_insert('rotation_quaternion', frame=f); pb.keyframe_insert('scale', frame=f)
bpy.context.scene.frame_set(0)
bpy.ops.export_scene.gltf(filepath=dst, export_format='GLB', export_animations=True, export_skins=True)
# renders of the held pose
sc = bpy.context.scene
sc.render.engine = 'BLENDER_WORKBENCH'
sc.display.shading.light = 'STUDIO'
sc.display.shading.color_type = 'TEXTURE'
sc.render.resolution_x, sc.render.resolution_y = 400, 400
sc.render.film_transparent = False
world = bpy.data.worlds.new('w'); sc.world = world
cam = bpy.data.cameras.new('cam'); cam.lens = 50
co = bpy.data.objects.new('cam', cam); sc.collection.objects.link(co); sc.camera = co
center = Vector((0, 0.1, 0.28))
for i in range(24):
    a = i * math.pi / 12  # 0 = from the front (-Y), counterclockwise seen from above
    pos = center + Vector((math.sin(a) * 1.5, -math.cos(a) * 1.5, 0.85))
    co.location = pos
    d = center - pos
    co.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
    sc.render.filepath = '%s/blender_hold_%03d.png' % (rdir, i * 15)
    bpy.ops.render.render(write_still=True)
print("DONE")
