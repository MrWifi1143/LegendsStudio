# blender -b --python nif2glb.py -- <out.glb> <scale> <nif>:<texture.png> [<nif>:<texture.png> ...]
# Fallout 4 NIF shapes as they are (bind pose, skin space) -> one glb for reference renders: glTF axes (Y up, +Z the
# character's forward), x scale; each nif's shapes with its texture.
import bpy, sys, os
import numpy as np
a = sys.argv[sys.argv.index('--') + 1:]
out, sc = a[0], float(a[1])
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nif4
bpy.ops.wm.read_factory_settings(use_empty=True)
for spec in a[2:]:
    nifp, tex = spec.rsplit(':', 1)
    img = bpy.data.images.load(tex)
    mat = bpy.data.materials.new(os.path.basename(nifp)); mat.use_nodes = True
    tn = mat.node_tree.nodes.new('ShaderNodeTexImage'); tn.image = img
    mat.node_tree.links.new(tn.outputs['Color'], mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'])
    for sh in nif4.Nif(nifp).shapes:
        if not sh['verts']: continue
        v = np.array(sh['verts']) * sc
        bv = [(-p[0], -p[1], p[2]) for p in v]  # (FO4 x right / y forward / z up -> Blender x left, -y forward, z up)
        me = bpy.data.meshes.new(sh['name']); me.from_pydata(bv, [], sh['tris']); me.update()
        uvl = me.uv_layers.new(name='UVMap')
        for poly in me.polygons:
            for li in poly.loop_indices:
                u, w = sh['uvs'][me.loops[li].vertex_index]; uvl.data[li].uv = (u, 1 - w)
        me.materials.append(mat)
        ob = bpy.data.objects.new(sh['name'], me); bpy.context.collection.objects.link(ob)
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB')
