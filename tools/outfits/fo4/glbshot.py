# blender -b --python glbshot.py -- <in.glb> <out prefix>: front / side / back workbench renders of a glb (posed at rest)
import bpy, sys, math
a = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=a[0])
sc = bpy.context.scene
sc.render.engine = 'BLENDER_WORKBENCH'
sc.display.shading.color_type = 'TEXTURE'
sc.render.resolution_x, sc.render.resolution_y = 600, 900
cam = bpy.data.cameras.new('c'); cam.type = 'ORTHO'; cam.ortho_scale = 1.6
co = bpy.data.objects.new('c', cam); sc.collection.objects.link(co); sc.camera = co
for name, ang in (('front', 0), ('side', 90), ('back', 180)):
    r = math.radians(ang)
    co.location = (3 * math.sin(r), -3 * math.cos(r), 0.75)
    co.rotation_euler = (math.radians(90), 0, r)
    sc.render.filepath = a[1] + '_' + name + '.png'
    bpy.ops.render.render(write_still=True)
