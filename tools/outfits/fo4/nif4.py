#!/usr/bin/env python3
"""nif4.py: a Fallout 4 NIF (20.2.0.7, BS 130) reader for skinned clothing - BSTriShape / BSSubIndexTriShape geometry
(packed vertices: position, uv, normal, tangent, colour, skin), its skin (BSSkin::Instance bone names, BSSkin::BoneData
bind transforms), its shader's texture set and material file. Research tool: reads only.
  python3 -I nif4.py <file.nif>      prints the shapes
  as a module: Nif(path).shapes -> [{name, verts[(x,y,z)], uvs, normals, tris, bones[name], weights[[(bone,w)...]],
               bone_bind[name -> 4x4 skin->bone], textures[...], material}]"""
import struct, sys


def half(h):
    return struct.unpack('<e', struct.pack('<H', h))[0]


class R:
    def __init__(s, d, o=0): s.d, s.o = d, o
    def u8(s): v = s.d[s.o]; s.o += 1; return v
    def u16(s): v = struct.unpack_from('<H', s.d, s.o)[0]; s.o += 2; return v
    def u32(s): v = struct.unpack_from('<I', s.d, s.o)[0]; s.o += 4; return v
    def i32(s): v = struct.unpack_from('<i', s.d, s.o)[0]; s.o += 4; return v
    def f32(s): v = struct.unpack_from('<f', s.d, s.o)[0]; s.o += 4; return v
    def u64(s): v = struct.unpack_from('<Q', s.d, s.o)[0]; s.o += 8; return v
    def fs(s, n): v = struct.unpack_from('<%df' % n, s.d, s.o); s.o += 4 * n; return list(v)
    def bstr(s): n = s.u8(); v = s.d[s.o:s.o + n]; s.o += n; return v
    def istr(s): n = s.u32(); v = s.d[s.o:s.o + n].decode('latin1'); s.o += n; return v


class Nif:
    def __init__(s, path):
        d = open(path, 'rb').read()
        s.d = d
        r = R(d, d.index(b'\n') + 1)
        s.version, s.endian, s.user, nblocks, s.bsver = r.u32(), r.u8(), r.u32(), r.u32(), r.u32()
        s.author = r.bstr()
        if s.bsver > 130: r.u32()
        if s.bsver < 131: s.process = r.bstr()
        s.export = r.bstr()
        if s.bsver >= 103: s.maxpath = r.bstr()
        ntypes = r.u16()
        types = [r.istr() for _ in range(ntypes)]
        idx = [r.u16() for _ in range(nblocks)]
        sizes = [r.u32() for _ in range(nblocks)]
        nstr = r.u32(); r.u32()
        s.strings = [r.istr() for _ in range(nstr)]
        ngroups = r.u32()
        for _ in range(ngroups): r.u32()
        s.blocks = []
        o = r.o
        for k in range(nblocks):
            s.blocks.append((types[idx[k] & 0x7fff], o, sizes[k]))
            o += sizes[k]
        s.shapes = [s.shape(k) for k, (t, _, _) in enumerate(s.blocks) if t in ('BSTriShape', 'BSSubIndexTriShape', 'BSMeshLODTriShape')]

    def sref(s, r):
        i = r.i32()
        return s.strings[i] if 0 <= i < len(s.strings) else ''

    def avobject(s, r):  # NiObjectNET + NiAVObject (FO4)
        name = s.sref(r)
        n = r.u32(); [r.i32() for _ in range(n)]  # extra data
        r.i32()  # controller
        r.u32()  # flags
        t = r.fs(3); rot = r.fs(9); sc = r.f32()
        r.i32()  # collision
        return name, t, rot, sc

    def shape(s, k):
        t, o, size = s.blocks[k]
        r = R(s.d, o)
        name, tr, rot, sc = s.avobject(r)
        r.fs(4)  # bounding sphere
        skin = r.i32(); shader = r.i32(); alpha = r.i32()
        desc = r.u64()
        ntri = r.u32() if s.bsver >= 130 else r.u16()
        nv = r.u16()
        vsize = desc & 0xf
        datasize = r.u32()
        attr = (desc >> 44) & 0xfff
        VA_VERTEX, VA_UV, VA_UV2, VA_NORMAL, VA_TANGENT, VA_COLOR, VA_SKIN, VA_LAND, VA_EYE, VA_INST, VA_FULLPREC = [1 << i for i in range(11)]
        full = bool(attr & VA_FULLPREC)
        verts, uvs, norms, wts = [], [], [], []
        for _ in range(nv if datasize else 0):
            vo = r.o
            if attr & VA_VERTEX:
                if full: p = r.fs(3); r.f32()
                else: p = [half(r.u16()) for _ in range(3)]; r.u16()
                verts.append(p)
            if attr & VA_UV: uvs.append((half(r.u16()), half(r.u16())))
            if attr & VA_UV2: r.u32()
            if attr & VA_NORMAL:
                nn = [(r.u8() / 255.0) * 2 - 1 for _ in range(3)]; r.u8(); norms.append(nn)
            if attr & VA_TANGENT: r.u32()
            if attr & VA_COLOR: r.u32()
            if attr & VA_SKIN:
                ws = [half(r.u16()) for _ in range(4)]
                bi = [r.u8() for _ in range(4)]
                wts.append([(b, w) for b, w in zip(bi, ws) if w > 0])
            if attr & VA_EYE: r.f32()
            r.o = vo + vsize * 4
        tris = [(r.u16(), r.u16(), r.u16()) for _ in range(ntri if datasize else 0)]
        out = {'name': name, 'kind': t, 'translate': tr, 'rotate': rot, 'scale': sc, 'verts': verts, 'uvs': uvs,
               'normals': norms, 'tris': tris, 'weights': wts, 'bones': [], 'bone_bind': {}, 'textures': [], 'material': ''}
        if 0 <= skin < len(s.blocks) and s.blocks[skin][0] == 'BSSkin::Instance':
            sr = R(s.d, s.blocks[skin][1])
            sr.i32()  # skeleton root
            bdata = sr.i32()
            nb = sr.u32()
            bones = [sr.i32() for _ in range(nb)]
            out['bones'] = [s.node_name(b) for b in bones]
            if 0 <= bdata < len(s.blocks):
                br = R(s.d, s.blocks[bdata][1])
                n2 = br.u32()
                for j in range(n2):
                    br.fs(4)  # bounding sphere
                    rot2 = br.fs(9); tr2 = br.fs(3); sc2 = br.f32()
                    if j < len(out['bones']): out['bone_bind'][out['bones'][j]] = (rot2, tr2, sc2)
        if 0 <= shader < len(s.blocks) and s.blocks[shader][0] in ('BSLightingShaderProperty', 'BSEffectShaderProperty'):
            sr = R(s.d, s.blocks[shader][1])
            if s.blocks[shader][0] == 'BSLightingShaderProperty': sr.u32()  # (shader type)
            out['material'] = s.sref(sr)  # (FO4: the shader's name is its .bgsm)
            n = sr.u32(); [sr.i32() for _ in range(n)]
            sr.i32()
            if s.blocks[shader][0] == 'BSLightingShaderProperty':
                sr.u32(); sr.u32()  # shader flags 1 / 2
                sr.fs(4)  # uv offset + scale
                ts = sr.i32()
                if 0 <= ts < len(s.blocks) and s.blocks[ts][0] == 'BSShaderTextureSet':
                    tr_ = R(s.d, s.blocks[ts][1])
                    out['textures'] = [tr_.istr() for _ in range(tr_.u32())]
        return out

    def node_name(s, b):
        if not (0 <= b < len(s.blocks)): return ''
        r = R(s.d, s.blocks[b][1])
        return s.sref(r)


if __name__ == '__main__':
    n = Nif(sys.argv[1])
    print('bsver', n.bsver, 'blocks', len(n.blocks))
    for sh in n.shapes:
        print('%-30s %-18s v %5d t %5d uv %d bones %d mat %s tex %s' % (sh['name'], sh['kind'], len(sh['verts']), len(sh['tris']),
              len(sh['uvs']), len(sh['bones']), sh['material'], sh['textures'][:3]))
