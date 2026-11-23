# blender -b --python glbshot.py -- <in.glb>[,<in2.glb>...] <out prefix>: front / side / back workbench renders (rest pose)
# env GS_SCALE (ortho width, 1.6), GS_Z (camera height, 0.75), GS_SIZE (600x900), GS_ANGLES (0,90,180), GS_HIDE (mesh
# name parts left out, comma separated)
import bpy, sys, math, os
a = sys.argv[sys.argv.index('--') + 1:]
bpy.ops.wm.read_factory_settings(use_empty=True)
for f in a[0].split(','):
    bpy.ops.import_scene.gltf(filepath=f)
for h in [x for x in os.environ.get('GS_HIDE', '').split(',') if x]:
    for o in list(bpy.data.objects):
        if o.type == 'MESH' and h in o.name: bpy.data.objects.remove(o, do_unlink=True)
sc = bpy.context.scene
sc.render.engine = 'BLENDER_WORKBENCH'
sc.display.shading.color_type = 'TEXTURE'
w, h = (int(x) for x in os.environ.get('GS_SIZE', '600x900').split('x'))
sc.render.resolution_x, sc.render.resolution_y = w, h
cam = bpy.data.cameras.new('c'); cam.type = 'ORTHO'; cam.ortho_scale = float(os.environ.get('GS_SCALE', '1.6'))
co = bpy.data.objects.new('c', cam); sc.collection.objects.link(co); sc.camera = co
z = float(os.environ.get('GS_Z', '0.75'))
names = {0: 'front', 90: 'side', 180: 'back'}
for ang in [int(x) for x in os.environ.get('GS_ANGLES', '0,90,180').split(',')]:
    r = math.radians(ang)
    x0 = float(os.environ.get('GS_X', '0'))
    co.location = (x0 * math.cos(r) + 3 * math.sin(r), x0 * math.sin(r) - 3 * math.cos(r), z)
    co.rotation_euler = (math.radians(90), 0, r)
    sc.render.filepath = a[1] + '_' + names.get(ang, str(ang)) + '.png'
    bpy.ops.render.render(write_still=True)
