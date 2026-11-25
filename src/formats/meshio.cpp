#include "meshio.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#include "../fb/builder.h"
#include "../fb/flatbuf.h"
#include "../fb/raw.h"
#include "model.h"
#include "rig.h"

namespace ls {

static bool read_path(Game &g, const std::string &path, Bytes &out, std::string &err) {
    int i = g.find(fnv1a64(path));
    if (i < 0) { err = "no file " + path; return false; }
    return g.read(g.files()[i], out, err);
}

static float half_to_float(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? std::ldexp((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}

static uint16_t float_to_half(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000;
    int e = (int)((x >> 23) & 0xff) - 127 + 15;
    uint32_t m = x & 0x7fffff;
    if (((x >> 23) & 0xff) == 0xff) return (uint16_t)(s | 0x7c00 | (m ? 0x200 : 0));
    if (e >= 31) return (uint16_t)(s | 0x7c00);
    if (e <= 0) {  // subnormal / zero
        if (e < -10) return (uint16_t)s;
        m |= 0x800000;
        uint32_t sh = (uint32_t)(14 - e);
        uint32_t hm = m >> sh;
        if ((m >> (sh - 1)) & 1) hm++;
        return (uint16_t)(s | hm);
    }
    uint32_t h = s | ((uint32_t)e << 10) | (m >> 13);
    if (m & 0x1000) h++;  // (round half up; a carry rolls into the exponent correctly)
    return (uint16_t)h;
}

// Trinity vertex formats (DXGI-like numbering)
int attr_size(uint32_t f) {
    switch (f) {
    case 20: case 22: return 4;    // RGBA8 unorm / uint
    case 39: case 43: case 41: return 8;  // RGBA16 unorm / float / uint
    case 48: return 8;             // RG32F
    case 51: return 12;            // RGB32F
    case 54: return 16;            // RGBA32F
    default: return 0;
    }
}

void attr_decode(uint32_t f, const uint8_t *p, float o[4]) {
    o[0] = o[1] = o[2] = 0, o[3] = 0;
    switch (f) {
    case 20: for (int i = 0; i < 4; i++) o[i] = p[i] / 255.0f; break;
    case 22: for (int i = 0; i < 4; i++) o[i] = p[i]; break;
    case 39: for (int i = 0; i < 4; i++) { uint16_t v; std::memcpy(&v, p + 2 * i, 2); o[i] = v / 65535.0f; } break;
    case 41: for (int i = 0; i < 4; i++) { uint16_t v; std::memcpy(&v, p + 2 * i, 2); o[i] = v; } break;
    case 43: for (int i = 0; i < 4; i++) { uint16_t v; std::memcpy(&v, p + 2 * i, 2); o[i] = half_to_float(v); } break;
    case 48: std::memcpy(o, p, 8); break;
    case 51: std::memcpy(o, p, 12); break;
    case 54: std::memcpy(o, p, 16); break;
    default: break;
    }
}

void attr_encode(uint32_t f, const float v[4], uint8_t *p) {
    auto un = [](float x, float mx) { return (uint32_t)std::lround(std::clamp(x, 0.0f, 1.0f) * mx); };
    switch (f) {
    case 20: for (int i = 0; i < 4; i++) p[i] = (uint8_t)un(v[i], 255); break;
    case 22: for (int i = 0; i < 4; i++) p[i] = (uint8_t)std::clamp(std::lround(v[i]), 0L, 255L); break;
    case 39: for (int i = 0; i < 4; i++) { uint16_t x = (uint16_t)un(v[i], 65535); std::memcpy(p + 2 * i, &x, 2); } break;
    case 41: for (int i = 0; i < 4; i++) { uint16_t x = (uint16_t)std::clamp(std::lround(v[i]), 0L, 65535L); std::memcpy(p + 2 * i, &x, 2); } break;
    case 43: for (int i = 0; i < 4; i++) { uint16_t x = float_to_half(v[i]); std::memcpy(p + 2 * i, &x, 2); } break;
    case 48: std::memcpy(p, v, 8); break;
    case 51: std::memcpy(p, v, 12); break;
    case 54: std::memcpy(p, v, 16); break;
    default: break;
    }
}

const std::vector<float> *Shape::find(uint32_t kind, uint32_t layer) const {
    for (size_t i = 0; i < attrs.size(); i++)
        if (attrs[i].kind == kind && attrs[i].layer == layer) return &data[i];
    return nullptr;
}

static int64_t at_field(const fb::Table &t, int i) {
    uint16_t o = t.field_off(i);
    return o ? (int64_t)(t.pos + o) : -1;
}

bool read_mesh(Game &g, const std::string &msh_path, MeshFile &out, std::string &err) {
    out = MeshFile();
    out.msh_path = msh_path;
    if (!read_path(g, msh_path, out.msh, err)) return false;
    fb::Table m = fb::Table::root(fb::Buf{out.msh.data(), out.msh.size()});
    fb::Vec shapes = m.vec(1);
    if (!m.ok || !shapes || !shapes.fits(4)) { err = msh_path + ": not a mesh"; return false; }
    out.mbf_path = path_normalize(path_dir(msh_path) + std::string(m.string(2)));
    if (!read_path(g, out.mbf_path, out.mbf, err)) return false;
    fb::Table bf = fb::Table::root(fb::Buf{out.mbf.data(), out.mbf.size()});
    fb::Vec bufs = bf.vec(1);
    if (!bf.ok || !bufs || !bufs.fits(4) || bufs.count < shapes.count) { err = out.mbf_path + ": not a mesh buffer"; return false; }
    for (uint32_t si = 0; si < shapes.count; si++) {
        fb::Table sh = shapes.table(si), bu = bufs.table(si);
        Shape s;
        s.name = sh.string(0), s.mesh_name = sh.string(12);
        s.index_type = sh.scalar<uint32_t>(2), s.at_index_type = at_field(sh, 2);
        fb::Table bounds = sh.table(1);
        if (bounds.ok && bounds.field_off(0) && bounds.field_off(1) == bounds.field_off(0) + 12) s.at_bounds = at_field(bounds, 0);
        s.at_sphere = at_field(sh, 9);
        fb::Vec lays = sh.vec(3);
        if (!lays.count || !lays.fits(4)) { err = msh_path + ": shape " + s.name + " has no vertex layout"; return false; }
        if (lays.count > 1) { err = msh_path + ": shape " + s.name + " has several vertex layouts (not supported)"; return false; }
        fb::Table lay = lays.table(0);
        fb::Vec attrs = lay.vec(0), strides = lay.vec(1);
        if (!attrs.fits(4) || !strides.fits(4)) { err = msh_path + ": bad layout"; return false; }
        for (uint32_t a = 0; a < attrs.count; a++) {
            fb::Table at = attrs.table(a);
            VAttr va;
            va.stream = at.scalar<uint32_t>(0), va.kind = at.scalar<uint32_t>(1), va.layer = at.scalar<uint32_t>(2);
            va.format = at.scalar<uint32_t>(3), va.offset = at.scalar<uint32_t>(4);
            s.attrs.push_back(va);
        }
        for (uint32_t k = 0; k < strides.count; k++) s.strides.push_back(strides.table(k).scalar<uint32_t>(0));
        fb::Vec parts = sh.vec(4);
        for (uint32_t k = 0; k < parts.count && parts.fits(4); k++) {
            fb::Table pt = parts.table(k);
            ShapePart p;
            p.count = pt.scalar<uint32_t>(0), p.first = pt.scalar<uint32_t>(1), p.material = pt.string(3);
            p.at_count = at_field(pt, 0), p.at_first = at_field(pt, 1);
            s.parts.push_back(p);
        }
        fb::Vec infl = sh.vec(10);
        for (uint32_t k = 0; k < infl.count && infl.fits(4); k++) {
            fb::Table it = infl.table(k);
            s.influences.push_back({it.scalar<uint32_t>(0), it.scalar<float>(1), at_field(it, 1)});
        }
        // the buffers
        s.zero_stream_field = bu.has(2);
        fb::Vec ibs = bu.vec(0), vbs = bu.vec(1);
        if (!ibs.count || !ibs.fits(4) || !vbs.fits(4) || vbs.count < s.strides.size()) { err = out.mbf_path + ": shape " + s.name + " buffers missing"; return false; }
        fb::Vec ib = ibs.table(0).vec(0);
        if (!ib.bytes_ok()) { err = out.mbf_path + ": bad index buffer"; return false; }
        int isz = s.index_type == 0 ? 1 : s.index_type == 2 ? 4 : 2;
        s.idx.resize(ib.count / isz);
        for (size_t i = 0; i < s.idx.size(); i++)
            s.idx[i] = isz == 1 ? ib.bytes()[i] : isz == 2 ? rd<uint16_t>(ib.bytes(), ib.count, 2 * i) : rd<uint32_t>(ib.bytes(), ib.count, 4 * i);
        std::vector<fb::Vec> streams;
        for (size_t k = 0; k < s.strides.size(); k++) {
            streams.push_back(vbs.table((uint32_t)k).vec(0));
            if (!streams.back().bytes_ok() || !s.strides[k]) { err = out.mbf_path + ": bad vertex buffer"; return false; }
        }
        s.nverts = streams.empty() ? 0 : streams[0].count / s.strides[0];
        for (size_t k = 1; k < streams.size(); k++) s.nverts = std::min(s.nverts, streams[k].count / s.strides[k]);
        s.data.resize(s.attrs.size());
        for (size_t a = 0; a < s.attrs.size(); a++) {
            const VAttr &va = s.attrs[a];
            int sz = attr_size(va.format);
            std::vector<float> &d = s.data[a];
            d.assign((size_t)s.nverts * 4, 0.0f);
            if (!sz || va.stream >= streams.size() || va.offset + sz > s.strides[va.stream]) continue;
            for (uint32_t v = 0; v < s.nverts; v++) attr_decode(va.format, streams[va.stream].bytes() + (size_t)v * s.strides[va.stream] + va.offset, &d[v * 4]);
        }
        out.shapes.push_back(std::move(s));
    }
    return true;
}

static void put(Bytes &b, int64_t at, const void *p, size_t n) {
    if (at >= 0 && (size_t)at + n <= b.size()) std::memcpy(b.data() + at, p, n);
}

bool write_mesh(const MeshFile &m, Bytes &msh, Bytes &mbf, std::string &err) {
    msh = m.msh;
    std::vector<fb::NodeP> bufs;
    for (const Shape &s : m.shapes) {
        if (s.dropped) continue;  // (its buffers left out - the .trmsh's shape list is rebuilt below)
        uint32_t maxi = 0;
        for (uint32_t i : s.idx) maxi = std::max(maxi, i);
        if (!s.idx.empty() && maxi >= s.nverts) { err = s.name + ": an index past the vertices"; return false; }
        uint32_t itype = s.index_type;
        if (itype == 0 && s.nverts > 256) itype = 1;
        if (itype == 1 && s.nverts > 65536) itype = 2;
        if (itype != s.index_type) {
            if (s.at_index_type < 0) { err = s.name + ": too many vertices for its index type"; return false; }
            put(msh, s.at_index_type, &itype, 4);
        }
        int isz = itype == 0 ? 1 : itype == 2 ? 4 : 2;
        Bytes ib(s.idx.size() * isz);
        for (size_t i = 0; i < s.idx.size(); i++) {
            if (isz == 1) ib[i] = (uint8_t)s.idx[i];
            else if (isz == 2) { uint16_t x = (uint16_t)s.idx[i]; std::memcpy(&ib[2 * i], &x, 2); }
            else std::memcpy(&ib[4 * i], &s.idx[i], 4);
        }
        std::vector<Bytes> vbs(s.strides.size());
        for (size_t k = 0; k < vbs.size(); k++) vbs[k].assign((size_t)s.nverts * s.strides[k], 0);
        for (size_t a = 0; a < s.attrs.size(); a++) {
            const VAttr &va = s.attrs[a];
            int sz = attr_size(va.format);
            if (!sz || va.stream >= vbs.size() || va.offset + sz > s.strides[va.stream]) continue;
            for (uint32_t v = 0; v < s.nverts; v++)
                attr_encode(va.format, &s.data[a][v * 4], vbs[va.stream].data() + (size_t)v * s.strides[va.stream] + va.offset);
        }
        // the .trmsh values: parts, bounds, sphere, influence sums
        for (const ShapePart &p : s.parts) {
            if (p.added || p.dropped) continue;  // (written below, with the .trmsh rebuilt)
            if (p.first && p.at_first < 0) { err = s.name + ": part " + p.material + " can't move (its start isn't stored)"; return false; }
            put(msh, p.at_first, &p.first, 4);
            put(msh, p.at_count, &p.count, 4);
        }
        const std::vector<float> *pos = s.find(1);
        if (pos && s.nverts) {
            float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
            for (uint32_t v = 0; v < s.nverts; v++)
                for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], (*pos)[v * 4 + c]), hi[c] = std::max(hi[c], (*pos)[v * 4 + c]);
            float b[6] = {lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]};
            put(msh, s.at_bounds, b, 24);
            float sp[4] = {(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2, 0};
            for (uint32_t v = 0; v < s.nverts; v++) {
                float d = 0;
                for (int c = 0; c < 3; c++) d += ((*pos)[v * 4 + c] - sp[c]) * ((*pos)[v * 4 + c] - sp[c]);
                sp[3] = std::max(sp[3], std::sqrt(d));
            }
            put(msh, s.at_sphere, sp, 16);
        }
        const std::vector<float> *ji = s.find(7), *jw = s.find(8);
        if (ji && jw)
            for (const Influence &in : s.influences) {
                float sum = 0;
                for (uint32_t v = 0; v < s.nverts; v++)
                    for (int c = 0; c < 4; c++) if ((uint32_t)(*ji)[v * 4 + c] == in.joint) sum += (*jw)[v * 4 + c];
                put(msh, in.at_value, &sum, 4);
            }
        auto b = fb::node();
        auto ibn = fb::node();
        ibn->bytes(0, ib.data(), ib.size());
        b->tables(0, {ibn});
        std::vector<fb::NodeP> streams;
        for (const Bytes &vb : vbs) {
            auto n = fb::node();
            n->bytes(0, vb.data(), vb.size());
            streams.push_back(n);
        }
        b->tables(1, streams);
        if (s.zero_stream_field) b->tables(2, {});
        bufs.push_back(b);
    }
    fb::WNode root;
    root.tables(1, bufs);
    mbf = fb::build(root);
    // joints the shapes now use that their influence lists don't name (new bones): the .trmsh rebuilt with every
    // skinned shape's list worked out again ({joint, weight sum}, the heaviest first, as the game's files have them)
    std::vector<std::vector<std::pair<uint32_t, float>>> lists(m.shapes.size());
    bool rebuild = false;
    for (size_t si = 0; si < m.shapes.size(); si++) {
        const Shape &s = m.shapes[si];
        const std::vector<float> *ji = s.find(7), *jw = s.find(8);
        if (!ji || !jw || s.influences.empty()) continue;
        std::map<uint32_t, float> sum;
        for (uint32_t v = 0; v < s.nverts; v++)
            for (int c = 0; c < 4; c++) if ((*jw)[v * 4 + c] > 0) sum[(uint32_t)(*ji)[v * 4 + c]] += (*jw)[v * 4 + c];
        for (auto &[j, w] : sum) {
            bool listed = false;
            for (const Influence &in : s.influences) listed |= in.joint == j;
            rebuild |= !listed;
            lists[si].emplace_back(j, w);
        }
        std::stable_sort(lists[si].begin(), lists[si].end(), [](auto &a, auto &b) { return a.second > b.second; });
    }
    bool added = false;  // (parts of new materials: each a copy of its shape's first part, with its own material / range)
    for (const Shape &s : m.shapes)
        for (const ShapePart &p : s.parts) added |= p.added || p.dropped;
    bool shapes_dropped = false;
    for (const Shape &s : m.shapes) shapes_dropped |= s.dropped;
    if (rebuild || added || shapes_dropped) {
        fb::Table mr = fb::Table::root(fb::Buf{msh.data(), msh.size()});
        fb::NodeP r = fb::raw_read(mr, trmsh_shape());
        fb::Field *shapes = fb::raw_field(*r, 1);
        if (!shapes || shapes->tables.size() != m.shapes.size()) { err = m.msh_path + ": its shapes changed"; return false; }
        for (size_t si = 0; si < m.shapes.size() && added; si++) {
            const Shape &s = m.shapes[si];
            fb::Field *pf = fb::raw_field(*shapes->tables[si], 4);
            if (!pf || pf->tables.empty()) continue;
            fb::NodeP first = pf->tables[0];
            {  // (dropped parts out: the file's own parts come first, in order)
                std::vector<fb::NodeP> keep;
                size_t own = 0;
                for (const ShapePart &p : s.parts) {
                    if (p.added) continue;
                    if (own < pf->tables.size() && !p.dropped) keep.push_back(pf->tables[own]);
                    own++;
                }
                pf->tables = std::move(keep);
            }
            for (const ShapePart &p : s.parts) {
                if (!p.added) continue;
                fb::NodeP n = std::make_shared<fb::WNode>(*first);
                fb::Field c, f0, st;
                c.kind = f0.kind = fb::Field::Scalar, c.align = f0.align = 4;
                c.id = 0, c.raw.resize(4), std::memcpy(c.raw.data(), &p.count, 4);
                f0.id = 1, f0.raw.resize(4), std::memcpy(f0.raw.data(), &p.first, 4);
                st.kind = fb::Field::String, st.id = 3, st.str = p.material;
                fb::raw_set(*n, c), fb::raw_set(*n, f0), fb::raw_set(*n, st);
                pf->tables.push_back(n);
            }
            size_t kept = 0;
            for (const ShapePart &p : s.parts) kept += !p.dropped;
            if (pf->tables.size() != kept) { err = m.msh_path + ": " + s.name + "'s parts don't add up"; return false; }
        }
        for (size_t si = 0; si < m.shapes.size(); si++) {
            if (lists[si].empty()) continue;
            std::vector<fb::NodeP> infl;
            for (auto &[j, w] : lists[si]) {
                fb::NodeP n = fb::node();
                n->u32(0, j).f32(1, w);
                infl.push_back(n);
            }
            fb::Field f;
            f.kind = fb::Field::Tables, f.id = 10, f.tables = std::move(infl);
            fb::raw_set(*shapes->tables[si], f);
        }
        if (shapes_dropped) {  // (the shapes left out: out of the list, as their buffers are)
            std::vector<fb::NodeP> keep;
            for (size_t si = 0; si < m.shapes.size(); si++)
                if (!m.shapes[si].dropped) keep.push_back(shapes->tables[si]);
            shapes->tables = std::move(keep);
        }
        msh = fb::build(*r);
    }
    return true;
}

bool read_model_file(Game &g, const std::string &path, ModelFile &out, std::string &err) {
    out = ModelFile();
    out.path = path;
    if (!read_path(g, path, out.data, err)) return false;
    fb::Table m = fb::Table::root(fb::Buf{out.data.data(), out.data.size()});
    fb::Vec meshes = m.vec(1);
    if (!m.ok || !meshes.count || !meshes.fits(4)) { err = path + ": no meshes"; return false; }
    std::string dir = path_dir(path);
    for (uint32_t i = 0; i < meshes.count; i++) out.meshes.push_back(path_normalize(dir + std::string(meshes.table(i).string(0))));
    std::string skl(m.table(2).string(0));
    if (!skl.empty()) out.skeleton = path_normalize(dir + skl);
    fb::Table bounds = m.table(5);
    if (bounds.ok && bounds.field_off(0) && bounds.field_off(1) == bounds.field_off(0) + 12) out.at_bounds = at_field(bounds, 0);
    out.at_sphere = at_field(m, 6);
    return true;
}

}  // namespace ls
