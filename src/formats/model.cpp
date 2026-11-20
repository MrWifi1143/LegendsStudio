#include "model.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../fb/flatbuf.h"

namespace ls {

std::string path_normalize(const std::string &p) {
    std::vector<std::string> parts;
    size_t s = 0;
    while (s <= p.size()) {
        size_t e = p.find('/', s);
        if (e == std::string::npos) e = p.size();
        std::string seg = p.substr(s, e - s);
        if (seg == "..") { if (!parts.empty()) parts.pop_back(); }
        else if (!seg.empty() && seg != ".") parts.push_back(seg);
        s = e + 1;
    }
    std::string out;
    for (size_t i = 0; i < parts.size(); i++) out += (i ? "/" : "") + parts[i];
    return out;
}

std::string path_dir(const std::string &p) {
    size_t s = p.rfind('/');
    return s == std::string::npos ? std::string() : p.substr(0, s + 1);
}

static bool read_path(Game &g, const std::string &path, Bytes &out, std::string &err) {
    int i = g.find(fnv1a64(path));
    if (i < 0) { err = "no file " + path; return false; }
    return g.read(g.files()[i], out, err);
}

static float half_to_float(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? std::ldexp((float)m, -24) : e == 31 ? INFINITY : std::ldexp((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}

// A vertex attribute's format (.trmsh): 51 RGB 32F, 54 RGBA 32F, 48 RG 32F, 43 RGBA 16F, 39 RGBA 16 unorm,
// 20 RGBA 8 unorm, 22 RGBA 8 uint -> three floats
static bool read3(int fmt, const uint8_t *p, size_t avail, float o[3]) {
    switch (fmt) {
    case 51: case 54:
        if (avail < 12) return false;
        std::memcpy(o, p, 12);
        return true;
    case 43:
        if (avail < 6) return false;
        for (int i = 0; i < 3; i++) o[i] = half_to_float(rd<uint16_t>(p, avail, 2 * i));
        return true;
    case 39:
        if (avail < 6) return false;
        for (int i = 0; i < 3; i++) o[i] = rd<uint16_t>(p, avail, 2 * i) / 65535.0f * 2 - 1;
        return true;
    case 20:
        if (avail < 3) return false;
        for (int i = 0; i < 3; i++) o[i] = p[i] / 255.0f * 2 - 1;
        return true;
    default: return false;
    }
}

// .trmsh: {_, shapes: [Shape], buffer file name}; Shape {0 name, 1 bounds, 2 index type (0 u8, 1 u16, 2 u32),
// 3 accessors: [{0 attributes: [{_, 1 kind (1 position, 2 normal, 3 tangent, 6 uv...), 2 layer, 3 format, 4 offset}],
// 1 strides: [{0 size}]}], 4 materials: [{0 index count, 1 first index, _, 3 material name}]}
// .trmbf: {_, buffers: [{0 index buffers: [{0 bytes}], 1 vertex buffers: [{0 bytes}]}]} - one per shape
bool load_model(Game &g, const std::string &path, Model &out, std::string &err) {
    Bytes mdl, msh, mbf;
    if (!read_path(g, path, mdl, err)) return false;
    fb::Table m = fb::Table::root(fb::Buf{mdl.data(), mdl.size()});
    fb::Vec meshes = m.vec(1);
    if (!m.ok || !meshes || !meshes.count) { err = path + ": no meshes"; return false; }
    std::string dir = path_dir(path), mesh_name(meshes.table(0).string(0));
    std::string skl(m.table(2).string(0));
    std::string mesh_path = path_normalize(dir + mesh_name);
    if (!read_path(g, mesh_path, msh, err)) return false;
    fb::Table s = fb::Table::root(fb::Buf{msh.data(), msh.size()});
    fb::Vec shapes = s.vec(1);
    std::string buf_path = path_normalize(path_dir(mesh_path) + std::string(s.string(2)));
    if (!read_path(g, buf_path, mbf, err)) return false;
    fb::Table bf = fb::Table::root(fb::Buf{mbf.data(), mbf.size()});
    fb::Vec bufs = bf.vec(1);
    if (!shapes || !bufs) { err = path + ": unexpected mesh layout"; return false; }
    out = Model();
    if (!skl.empty()) out.skeleton = path_normalize(dir + skl);
    for (uint32_t si = 0; si < shapes.count && si < bufs.count; si++) {
        fb::Table sh = shapes.table(si), bu = bufs.table(si);
        uint32_t itype = sh.scalar<uint32_t>(2);
        fb::Table acc = sh.vec(3).table(0);
        fb::Vec attrs = acc.vec(0), strides = acc.vec(1);
        uint32_t stride = strides ? strides.table(0).scalar<uint32_t>(0) : 0;
        int pfmt = -1, poff = 0, nfmt = -1, noff = 0, jfmt = -1, joff = 0, wfmt = -1, woff = 0, tfmt = -1, toff = 0;
        for (uint32_t a = 0; a < attrs.count; a++) {
            fb::Table at = attrs.table(a);
            uint32_t kind = at.scalar<uint32_t>(1), layer = at.scalar<uint32_t>(2), fmt = at.scalar<uint32_t>(3), off = at.scalar<uint32_t>(4);
            if (kind == 1 && layer == 0 && pfmt < 0) pfmt = (int)fmt, poff = (int)off;
            if (kind == 2 && layer == 0 && nfmt < 0) nfmt = (int)fmt, noff = (int)off;
            if (kind == 7 && layer == 0 && jfmt < 0) jfmt = (int)fmt, joff = (int)off;
            if (kind == 8 && layer == 0 && wfmt < 0) wfmt = (int)fmt, woff = (int)off;
            if (kind == 6 && layer == 0 && tfmt < 0) tfmt = (int)fmt, toff = (int)off;
        }
        fb::Vec vbs = bu.vec(1), ibs = bu.vec(0);
        if (pfmt < 0 || !stride || !vbs || !ibs) continue;
        fb::Vec vb = vbs.table(0).vec(0), ib = ibs.table(0).vec(0);
        if (!vb.bytes_ok() || !ib.bytes_ok()) continue;
        uint32_t nv = vb.count / stride, base = (uint32_t)(out.pos.size() / 3);
        for (uint32_t v = 0; v < nv; v++) {
            const uint8_t *p = vb.bytes() + (size_t)v * stride;
            size_t avail = vb.count - (size_t)v * stride;
            float xyz[3] = {0, 0, 0}, n[3] = {0, 1, 0};
            read3(pfmt, p + poff, avail > (size_t)poff ? avail - poff : 0, xyz);
            if (nfmt >= 0) read3(nfmt, p + noff, avail > (size_t)noff ? avail - noff : 0, n);
            out.pos.insert(out.pos.end(), xyz, xyz + 3);
            out.nrm.insert(out.nrm.end(), n, n + 3);
            float t[2] = {0, 0};
            if (tfmt == 48) t[0] = rd<float>(p, avail, toff), t[1] = rd<float>(p, avail, toff + 4);
            else if (tfmt == 43) t[0] = half_to_float(rd<uint16_t>(p, avail, toff)), t[1] = half_to_float(rd<uint16_t>(p, avail, toff + 2));
            out.uv.insert(out.uv.end(), t, t + 2);
            if (jfmt >= 0 && wfmt >= 0) {  // skinning: 4 joints (RGBA 8 uint) and 4 weights (RGBA 16 / 8 unorm, or 32F)
                if (out.joints.size() != (out.pos.size() / 3 - 1) * 4) {  // (earlier shapes had none: pad them)
                    out.joints.resize((out.pos.size() / 3 - 1) * 4, 0);
                    out.weights.resize((out.pos.size() / 3 - 1) * 4, 0);
                }
                for (int c = 0; c < 4; c++) out.joints.push_back(rd<uint8_t>(p, avail, joff + c));
                float w[4];
                for (int c = 0; c < 4; c++)
                    w[c] = wfmt == 39 ? rd<uint16_t>(p, avail, woff + 2 * c) / 65535.0f
                         : wfmt == 54 ? rd<float>(p, avail, woff + 4 * c) : rd<uint8_t>(p, avail, woff + c) / 255.0f;
                out.weights.insert(out.weights.end(), w, w + 4);
            }
        }
        int isz = itype == 0 ? 1 : itype == 2 ? 4 : 2;
        uint32_t ni = ib.count / isz, first = (uint32_t)out.idx.size();
        for (uint32_t i = 0; i < ni; i++) {
            uint32_t x = isz == 1 ? ib.bytes()[i] : isz == 2 ? rd<uint16_t>(ib.bytes(), ib.count, 2 * i) : rd<uint32_t>(ib.bytes(), ib.count, 4 * i);
            out.idx.push_back(x < nv ? base + x : base);
        }
        fb::Vec mats = sh.vec(4);
        for (uint32_t k = 0; k < mats.count; k++) {
            fb::Table mi = mats.table(k);
            MeshPart part;
            part.count = mi.scalar<uint32_t>(0);
            part.first = first + mi.scalar<uint32_t>(1);
            part.material = mi.string(3);
            part.shape = sh.string(0);
            if (part.first + part.count <= out.idx.size()) out.parts.push_back(part);
        }
    }
    if (out.idx.empty()) { err = path + ": no triangles read"; return false; }
    if (!out.joints.empty()) {
        out.joints.resize(out.pos.size() / 3 * 4, 0);
        out.weights.resize(out.pos.size() / 3 * 4, 0);
    }
    for (int c = 0; c < 3; c++) out.lo[c] = INFINITY, out.hi[c] = -INFINITY;
    for (size_t i = 0; i < out.pos.size(); i += 3)
        for (int c = 0; c < 3; c++) out.lo[c] = std::min(out.lo[c], out.pos[i + c]), out.hi[c] = std::max(out.hi[c], out.pos[i + c]);
    return true;
}

}  // namespace ls
