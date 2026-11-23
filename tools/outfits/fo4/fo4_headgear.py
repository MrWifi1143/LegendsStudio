# blender -b --python fo4_headgear.py -- <base hat.glb> <face.glb> <out.glb> <texture.png> <mesh name> <nif>...
# A Fallout 4 head piece (helmet + mask...) put on a Legends player's head RIGIDLY: one uniform scale and a translation
# (FO4 skin space and the game's model space are both upright with the same forward), every vertex 100% on "head".
#   scale: the game face's width (face mesh, x) over the FO4 mask's (a shape named *Mask*; else the piece / FIT_RATIO)
#          times HG_WIDTH (1.08)
#   place: the FO4 goggle glass (a shape named *glass*, else the mask) centred on the game's eyes (eye mesh) in x / y,
#          HG_FWD metres in front of the eyes' front (z), plus HG_DY
# The base hat's meshes are dropped (the item's shape is <mesh name>); the face glb is read for bounds only.
import bpy, sys, os
import numpy as np
from mathutils import Vector
a = sys.argv[sys.argv.index('--') + 1:]
base, face, out, tex, shape_name = a[:5]
nifs = a[5:]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nif4

def bounds(objs):
    pts = np.array([list(o.matrix_world @ v.co) for o in objs for v in o.data.vertices])
    pts = np.stack([pts[:, 0], pts[:, 2], -pts[:, 1]], 1)  # (Blender -> glTF axes)
    return pts.min(0), pts.max(0)

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=face)
fobjs = [o for o in bpy.data.objects if o.type == 'MESH']
fm = [o for o in fobjs if o.name.startswith('face')] or fobjs
em = [o for o in fobjs if o.name.startswith('eye_') and 'm_mesh' not in o.name] or fm  # (eye_default / eye_mesh)
flo, fhi = bounds(fm[:1]); elo, ehi = bounds(em[:1])
eye = (elo + ehi) / 2
print('game face', flo, fhi, 'eyes', elo, ehi)
for o in list(bpy.data.objects): bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=base)
arm = [o for o in bpy.data.objects if o.type == 'ARMATURE'][0]
for o in [o for o in bpy.data.objects if o.type == 'MESH']: bpy.data.objects.remove(o, do_unlink=True)

# the FO4 pieces, glTF axes, FO4 units, relative to the head bone's origin
verts, faces, uvs, parts = [], [], [], {}
for nf in nifs:
    for sh in nif4.Nif(nf).shapes:
        if not sh['verts']: continue
        hb = [b for b in sh['bone_bind'] if b.upper() == 'HEAD'] or list(sh['bone_bind'])
        rot, t, s_ = sh['bone_bind'][hb[0]]
        R = np.array(rot).reshape(3, 3); org = -(R.T @ np.array(t))
        v = np.array(sh['verts']) - org
        v = np.stack([-v[:, 0], v[:, 2], v[:, 1]], 1)
        i0 = len(verts)
        verts += list(v); uvs += list(sh['uvs'])
        faces += [(i0 + x, i0 + y, i0 + z) for x, y, z in sh['tris']]
        parts[sh['name']] = (i0, len(verts))
V = np.array(verts)
def part(key):
    for n, (i, j) in parts.items():
        if key in n.lower(): return V[i:j]
    return None
mask, glass = part('mask'), part('glass')
ref = mask if mask is not None else V
k = (fhi[0] - flo[0]) / (ref[:, 0].max() - ref[:, 0].min()) * float(os.environ.get('HG_WIDTH', '1.08'))
if mask is None: k /= float(os.environ.get('FIT_RATIO', '1.3'))
g = glass if glass is not None else ref
gc = np.array([(g[:, 0].min() + g[:, 0].max()) / 2, (g[:, 1].min() + g[:, 1].max()) / 2, g[:, 2].min()])
target = np.array([eye[0], eye[1] + float(os.environ.get('HG_DY', '0')), ehi[2] + float(os.environ.get('HG_FWD', '0.012'))])
V = (V - gc) * k + target
print('scale %.5f m/unit; piece bounds %s .. %s' % (k, V.min(0).round(3), V.max(0).round(3)))
me = bpy.data.meshes.new(shape_name)
me.from_pydata([(p[0], -p[2], p[1]) for p in V], [], faces); me.update()
uvl = me.uv_layers.new(name='UVMap')
for poly in me.polygons:
    for li in poly.loop_indices:
        u, w = uvs[me.loops[li].vertex_index]; uvl.data[li].uv = (u, 1 - w)
ob = bpy.data.objects.new(shape_name, me); bpy.context.collection.objects.link(ob)
vg = ob.vertex_groups.new(name='head'); vg.add(list(range(len(V))), 1.0, 'REPLACE')
ob.parent = arm; md = ob.modifiers.new('Armature', 'ARMATURE'); md.object = arm
mat = bpy.data.materials.new(shape_name + '_mat'); mat.use_nodes = True
tn = mat.node_tree.nodes.new('ShaderNodeTexImage'); tn.image = bpy.data.images.load(tex)
mat.node_tree.links.new(tn.outputs['Color'], mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'])
me.materials.append(mat)
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB')
print('wrote', out, len(V), 'vertices')
