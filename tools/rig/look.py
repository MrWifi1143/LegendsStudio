# look.py <in.glb> <out.png> [yaw degrees]: a Workbench render (texture colours) of a model at rest, from the front
import bpy, sys, math
from mathutils import Vector
argv = sys.argv[sys.argv.index("--")+1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
for o in list(bpy.data.objects): bpy.data.objects.remove(o)
bpy.ops.import_scene.gltf(filepath=argv[0])
for o in bpy.data.objects:
    if o.type == 'MESH' and o.name.startswith('Icosphere'): o.hide_render = True
yaw = math.radians(float(argv[2]) if len(argv) > 2 else 0)
sc = bpy.context.scene
sc.render.engine = 'BLENDER_WORKBENCH'
sc.display.shading.light = 'STUDIO'
sc.display.shading.color_type = 'TEXTURE'
sc.render.resolution_x, sc.render.resolution_y = 480, 640
cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam'))
sc.collection.objects.link(cam); sc.camera = cam
cam.data.type = 'ORTHO'; cam.data.ortho_scale = 2.2
c = Vector((0, 0, 0.95)); d = 4
cam.location = c + Vector((math.sin(yaw) * d, -math.cos(yaw) * d, 0))
cam.rotation_euler = (math.pi / 2, 0, yaw)
sc.render.filepath = argv[1]
bpy.ops.render.render(write_still=True)
