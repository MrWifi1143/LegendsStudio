#include "havokcol.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include "../vfs/game.h"

namespace ls {

namespace {

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
template <class T> T rd(const Bytes &b, size_t o) { T v{}; if (o + sizeof v <= b.size()) std::memcpy(&v, b.data() + o, sizeof v); return v; }
template <class T> void put(Bytes &b, T v) { size_t o = b.size(); b.resize(o + sizeof v); std::memcpy(b.data() + o, &v, sizeof v); }
void pad(Bytes &b, size_t a) { while (b.size() % a) b.push_back(0); }

const float kFMax = [] { uint32_t u = 0x7f7fffee; float f; std::memcpy(&f, &u, 4); return f; }();  // (the game's "empty" box)

struct Tag {
    struct Range { size_t at = 0, end = 0; };
    std::map<std::string, Range> sec;     // first of each tag
    std::map<std::string, Range> raw;     // whole section (header included)
    std::vector<std::string> types;       // by index
    struct Item { uint32_t type, flags, off, count; };
    std::vector<Item> items;
    size_t data = 0;
    const Bytes *b = nullptr;

    void sections(size_t at, size_t end, int depth) {
        while (at + 8 <= end && depth < 6) {
            uint32_t h = be32(b->data() + at), size = h & 0x3fffffff;
            if (size < 8 || at + size > end) break;
            std::string t((const char *)b->data() + at + 4, 4);
            if (!sec.count(t)) sec[t] = {at + 8, at + size}, raw[t] = {at, at + size};
            if (!(h >> 30)) sections(at + 8, at + size, depth + 1);
            at += size;
        }
    }
    bool parse(const Bytes &file, std::string &err) {
        b = &file;
        if (file.size() < 16 || std::memcmp(file.data() + 4, "TAG0", 4)) { err = "not a Havok tagfile (no TAG0)"; return false; }
        sections(0, file.size(), 0);
        for (const char *t : {"SDKV", "DATA", "TST1", "TNA1", "ITEM"})
            if (!sec.count(t)) { err = std::string("no ") + t + " section"; return false; }
        std::vector<std::string> strs;
        for (size_t o = sec["TST1"].at; o < sec["TST1"].end;) {
            size_t e = o;
            while (e < sec["TST1"].end && file[e]) e++;
            strs.emplace_back((const char *)file.data() + o, e - o);
            o = e + 1;
        }
        size_t o = sec["TNA1"].at, end = sec["TNA1"].end;
        auto pk = [&]() -> uint32_t {  // (Havok's packed integers: the first byte's top bits say how many follow)
            if (o >= end) return 0;
            uint32_t x = file[o++];
            if (x < 0x80) return x;
            if (x < 0xc0) { uint32_t v = (x << 8 | file[o]) & 0x3fff; o += 1; return v; }
            if (x < 0xe0) { uint32_t v = (x << 16 | (uint32_t)file[o] << 8 | file[o + 1]) & 0x1fffff; o += 2; return v; }
            uint32_t v = (x << 24 | (uint32_t)file[o] << 16 | (uint32_t)file[o + 1] << 8 | file[o + 2]) & 0x7ffffff;
            o += 3;
            return v;
        };
        uint32_t n = pk();
        types.assign(1, "");
        for (uint32_t i = 1; i < n && o < end; i++) {
            uint32_t name = pk(), tc = pk();
            for (uint32_t k = 0; k < tc; k++) pk(), pk();
            types.push_back(name < strs.size() ? strs[name] : "?");
        }
        data = sec["DATA"].at;
        for (size_t p = sec["ITEM"].at; p + 12 <= sec["ITEM"].end; p += 12) {
            uint32_t t = rd<uint32_t>(file, p);
            items.push_back({t & 0xffffff, t >> 24, rd<uint32_t>(file, p + 4), rd<uint32_t>(file, p + 8)});
        }
        return true;
    }
    int type_index(const std::string &name) const {
        for (size_t i = 1; i < types.size(); i++) if (types[i] == name) return (int)i;
        return -1;
    }
    const std::string &type_of(uint32_t item) const { static std::string none; return item < items.size() && items[item].type < types.size() ? types[items[item].type] : none; }
    size_t at(uint32_t item) const { return item < items.size() ? data + items[item].off : 0; }
    uint32_t count(uint32_t item) const { return item < items.size() ? items[item].count : 0; }
    std::string str(uint32_t item) const {
        if (!item || item >= items.size()) return "";
        size_t a = at(item), e = a;
        while (e < b->size() && e < a + items[item].count && (*b)[e]) e++;
        return std::string((const char *)b->data() + a, e - a);
    }
};

}  // namespace

bool hkcol_read(const Bytes &f, HkCol &c, std::string &err) {
    c = HkCol();
    Tag t;
    if (!t.parse(f, err)) return false;
    std::string sdk((const char *)f.data() + t.sec["SDKV"].at, t.sec["SDKV"].end - t.sec["SDKV"].at);
    c.za = sdk.compare(0, 4, "2022") == 0;
    if (!c.za && sdk.compare(0, 4, "2020")) { err = "Havok " + sdk + ": only 2022 (Z-A) and 2020 (Arceus) files are known"; return false; }
    uint32_t mesh = 0, pal = 0;
    if (t.items.size() < 3 || t.type_of(2) != "hkRootLevelContainer::NamedVariant") { err = "no root level container"; return false; }
    for (uint32_t i = 0; i < t.count(2); i++) {
        size_t v = t.at(2) + 12 * i;
        std::string cls = t.str(rd<uint32_t>(f, v + 4));
        uint32_t p = rd<uint32_t>(f, v + 8);
        if (cls == "hknpMeshShape") mesh = p;
        if (cls == "hknpMaterialPalette") pal = p;
    }
    if (!mesh || t.type_of(mesh) != "hknpMeshShape") { err = "no hknpMeshShape in it"; return false; }
    const std::string P = c.za ? "hknpMeshShape" : "hknpMeshShapeData";
    size_t m = t.at(mesh), d = m;
    c.type = f[m], c.dispatch = f[m + 1], c.flags = rd<uint16_t>(f, m + 2), c.key_bits = f[m + 4];
    c.convex_radius = rd<float>(f, m + 8), c.user_data = rd<uint64_t>(f, m + 12), c.tag_codec = rd<uint32_t>(f, m + 24);
    if (c.za) {
        d = m + 32;
        if (rd<uint32_t>(f, m + 80)) { err = "a primitive mapping (not supported)"; return false; }
    } else {
        uint32_t di = rd<uint32_t>(f, m + 28);
        c.mesh_data_size = rd<int32_t>(f, m + 32);
        if (t.type_of(di) != "hknpMeshShapeData") { err = "no hknpMeshShapeData"; return false; }
        d = t.at(di);
    }
    for (int k = 0; k < 4; k++) c.scale16[k] = rd<float>(f, d + 4 * k), c.inv16[k] = rd<float>(f, d + 16 + 4 * k);
    uint32_t tags = rd<uint32_t>(f, d + 32), nodes = rd<uint32_t>(f, d + 36), gs = rd<uint32_t>(f, d + 44);
    c.compact = f[d + 40] != 0;
    for (uint32_t i = 0; tags && i < t.count(tags); i++) c.tags.push_back({rd<uint32_t>(f, t.at(tags) + 8 * i), rd<uint16_t>(f, t.at(tags) + 8 * i + 4)});
    for (uint32_t i = 0; nodes && i < t.count(nodes); i++) {
        size_t a = t.at(nodes) + 128 * i;
        HkColTopNode n;
        for (int k = 0; k < 6; k++) for (int s = 0; s < 4; s++) n.box[k][s] = rd<float>(f, a + 16 * k + 4 * s);
        for (int s = 0; s < 4; s++) n.data[s] = rd<uint32_t>(f, a + 96 + 4 * s);
        n.leaf = f[a + 112] != 0;
        c.top.push_back(n);
    }
    if (gs && t.type_of(gs) != P + "::GeometrySection") { err = "no geometry sections"; return false; }  // (0: an empty mesh)
    for (uint32_t i = 0; gs && i < t.count(gs); i++) {
        size_t a = t.at(gs) + 48 * i;
        HkColSection s;
        uint32_t bv = rd<uint32_t>(f, a), pr = rd<uint32_t>(f, a + 4), vb = rd<uint32_t>(f, a + 8), bi = rd<uint32_t>(f, a + 12);
        for (int k = 0; k < 3; k++) s.so[k] = rd<int32_t>(f, a + 16 + 4 * k), s.bs[k] = rd<float>(f, a + 28 + 4 * k), s.bo[k] = rd<int16_t>(f, a + 40 + 2 * k);
        for (uint32_t k = 0; bv && k < t.count(bv); k++) {
            HkColSection::Node n;
            std::memcpy(n.box, f.data() + t.at(bv) + 28 * k, 24), std::memcpy(n.data, f.data() + t.at(bv) + 28 * k + 24, 4);
            s.bvh.push_back(n);
        }
        for (uint32_t k = 0; pr && k < t.count(pr); k++) {
            std::array<uint8_t, 4> p;
            std::memcpy(p.data(), f.data() + t.at(pr) + 4 * k, 4);
            s.prims.push_back(p);
        }
        size_t nv = vb ? (c.za ? t.count(vb) / 6 : t.count(vb)) : 0;
        for (size_t k = 0; k < nv; k++) s.verts.push_back({rd<uint16_t>(f, t.at(vb) + 6 * k), rd<uint16_t>(f, t.at(vb) + 6 * k + 2), rd<uint16_t>(f, t.at(vb) + 6 * k + 4)});
        if (vb && c.za) s.vextra.assign(f.begin() + (long)(t.at(vb) + 6 * nv), f.begin() + (long)(t.at(vb) + t.count(vb)));
        if (bi) s.bits.assign(f.begin() + (long)t.at(bi), f.begin() + (long)(t.at(bi) + t.count(bi)));
        for (auto &p : s.prims)
            for (uint8_t v : p)
                if (v >= s.verts.size()) { err = "a primitive's vertex out of range"; return false; }
        c.sections.push_back(std::move(s));
    }
    if (pal && t.type_of(pal) == "hknpMaterialPalette") {
        uint32_t de = rd<uint32_t>(f, t.at(pal) + 4);
        for (uint32_t i = 0; de && i < t.count(de); i++) {
            c.mats.push_back(t.str(rd<uint32_t>(f, t.at(de) + 12 * i)));
            c.mat_ids.push_back(rd<uint16_t>(f, t.at(de) + 12 * i + 8));
        }
    }
    return true;
}

bool hkcol_write(const HkCol &c, const Bytes &tpl, Bytes &out, std::string &err) {
    Tag t;
    if (!t.parse(tpl, err)) { err = "type template: " + err; return false; }
    if (!t.raw.count("TYPE")) { err = "type template: no TYPE section"; return false; }
    std::string sdk((const char *)tpl.data() + t.sec["SDKV"].at, t.sec["SDKV"].end - t.sec["SDKV"].at);
    if ((sdk.compare(0, 4, "2022") == 0) != c.za) { err = "the type template is for the other game"; return false; }
    const std::string P = c.za ? "hknpMeshShape" : "hknpMeshShapeData";
    struct It { int type; uint32_t flags, count; size_t align; Bytes d; };
    std::vector<It> items(1, It{0, 0, 0, 1, {}});
    std::string missing;
    auto alloc = [&](const std::string &type, uint32_t flags, size_t count, size_t align) -> uint32_t {
        if (!count) return 0;
        int ti = t.type_index(type);
        if (ti < 0) missing = type;
        items.push_back(It{ti, flags, (uint32_t)count, align, {}});
        return (uint32_t)items.size() - 1;
    };
    const auto &S = c.sections;
    uint32_t root = alloc("hkRootLevelContainer", 0x10, 1, 4), var = alloc("hkRootLevelContainer::NamedVariant", 0x20, 2, 4);
    uint32_t mesh = alloc("hknpMeshShape", 0x10, 1, c.za ? 16 : 4), pal = alloc("hknpMaterialPalette", 0x10, 1, 4);
    uint32_t s_mesh = alloc("char", 0x20, 14, 1), s_pal = alloc("char", 0x20, 20, 1);
    std::vector<uint32_t> order = {root, var, s_mesh, s_pal, mesh};
    uint32_t desc = 0, md = 0, tags = 0, nodes = 0, gs = 0;
    std::vector<uint32_t> names, bv, pr, vb, bi;
    auto alloc_pal = [&] {
        desc = alloc("hknpMaterialDescriptor", 0x20, c.mats.size(), 4);
        for (const std::string &n : c.mats) names.push_back(alloc("char", 0x20, n.size() + 1, 1));
    };
    auto alloc_mesh = [&] {
        tags = alloc(P + "::ShapeTagTableEntry", 0x20, c.tags.size(), 4);
        nodes = alloc("hkcdSimdTree::Node", 0x20, c.top.size(), 16);
        gs = alloc(P + "::GeometrySection", 0x20, S.size(), 4);
        for (auto &s : S) bv.push_back(alloc("hknpAabb8TreeNode", 0x20, s.bvh.size(), 4));
        for (auto &s : S) pr.push_back(alloc(P + "::GeometrySection::Primitive", 0x20, s.prims.size(), 1));
        for (auto &s : S)
            vb.push_back(c.za ? alloc("hkUint8", 0x20, s.verts.empty() ? 0 : 6 * s.verts.size() + s.vextra.size(), 1)
                              : alloc(P + "::GeometrySection::Vertex16_3", 0x20, s.verts.size(), 2));
        for (auto &s : S) bi.push_back(alloc("hkUint8", 0x20, s.bits.size(), 1));
    };
    auto add = [&](std::initializer_list<uint32_t> l) { for (uint32_t x : l) order.push_back(x); };
    auto addv = [&](const std::vector<uint32_t> &l) { for (uint32_t x : l) order.push_back(x); };
    if (c.za) {
        alloc_mesh(), alloc_pal();
        add({tags, nodes, gs}), addv(bv), addv(pr), addv(vb), addv(bi), add({pal, desc}), addv(names);
    } else {
        md = alloc("hknpMeshShapeData", 0x10, 1, 16);
        alloc_pal(), alloc_mesh();
        add({pal, desc}), addv(names), add({md, tags, nodes, gs}), addv(bv), addv(pr), addv(vb), addv(bi);
    }
    if (!missing.empty()) { err = "the type template has no type " + missing; return false; }
    // ---- contents
    auto &R = items[root].d;
    put<uint32_t>(R, var);
    for (uint32_t x : {s_mesh, s_mesh, mesh, s_pal, s_pal, pal}) put<uint32_t>(items[var].d, x);
    items[s_mesh].d.assign((const uint8_t *)"hknpMeshShape", (const uint8_t *)"hknpMeshShape" + 14);
    items[s_pal].d.assign((const uint8_t *)"hknpMaterialPalette", (const uint8_t *)"hknpMaterialPalette" + 20);
    Bytes head;
    put<uint8_t>(head, c.type), put<uint8_t>(head, c.dispatch), put<uint16_t>(head, c.flags), put<uint8_t>(head, c.key_bits);
    head.resize(8), put<float>(head, c.convex_radius), put<uint64_t>(head, c.user_data), put<uint32_t>(head, 0), put<uint32_t>(head, c.tag_codec);
    Bytes body;
    for (float v : c.scale16) put<float>(body, v);
    for (float v : c.inv16) put<float>(body, v);
    put<uint32_t>(body, tags), put<uint32_t>(body, nodes), put<uint8_t>(body, c.compact ? 1 : 0), body.resize(body.size() + 3), put<uint32_t>(body, gs);
    if (c.za) {
        Bytes &M = items[mesh].d;
        M = head, M.resize(32), M.insert(M.end(), body.begin(), body.end()), put<uint32_t>(M, 0), M.resize(96);
    } else {
        Bytes &M = items[mesh].d;
        M = head, put<uint32_t>(M, md), put<int32_t>(M, c.mesh_data_size);
        items[md].d = body, items[md].d.resize(48);
    }
    put<uint16_t>(items[pal].d, 61697), put<uint16_t>(items[pal].d, 0), put<uint32_t>(items[pal].d, desc);
    for (size_t i = 0; i < c.mats.size(); i++) {
        put<uint32_t>(items[desc].d, names[i]), put<uint32_t>(items[desc].d, 0);
        put<uint16_t>(items[desc].d, i < c.mat_ids.size() ? c.mat_ids[i] : 0xffff), put<uint16_t>(items[desc].d, 0);
        items[names[i]].d.assign(c.mats[i].begin(), c.mats[i].end()), items[names[i]].d.push_back(0);
    }
    for (auto &[k, v] : c.tags) put<uint32_t>(items[tags].d, k), put<uint16_t>(items[tags].d, v), put<uint16_t>(items[tags].d, 0);
    for (const HkColTopNode &n : c.top) {
        Bytes &N = items[nodes].d;
        for (int k = 0; k < 6; k++) for (int s = 0; s < 4; s++) put<float>(N, n.box[k][s]);
        for (int s = 0; s < 4; s++) put<uint32_t>(N, n.data[s]);
        put<uint8_t>(N, n.leaf ? 1 : 0), N.resize(N.size() + 15);
    }
    for (size_t i = 0; i < S.size(); i++) {
        const HkColSection &s = S[i];
        Bytes &G = items[gs].d;
        for (uint32_t x : {bv[i], pr[i], vb[i], bi[i]}) put<uint32_t>(G, x);
        for (int k = 0; k < 3; k++) put<int32_t>(G, s.so[k]);
        for (int k = 0; k < 3; k++) put<float>(G, s.bs[k]);
        for (int k = 0; k < 3; k++) put<int16_t>(G, s.bo[k]);
        put<uint16_t>(G, 0);
        for (auto &n : s.bvh) items[bv[i]].d.insert(items[bv[i]].d.end(), n.box, n.box + 24), items[bv[i]].d.insert(items[bv[i]].d.end(), n.data, n.data + 4);
        for (auto &p : s.prims) items[pr[i]].d.insert(items[pr[i]].d.end(), p.begin(), p.end());
        if (vb[i]) {
            for (auto &v : s.verts) for (uint16_t x : v) put<uint16_t>(items[vb[i]].d, x);
            if (c.za) items[vb[i]].d.insert(items[vb[i]].d.end(), s.vextra.begin(), s.vextra.end());
        }
        if (bi[i]) items[bi[i]].d = s.bits;
    }
    // ---- DATA, ITEM
    Bytes data;
    std::vector<uint32_t> offs(items.size(), 0);
    for (uint32_t ix : order) {
        if (!ix) continue;
        pad(data, items[ix].align);
        offs[ix] = (uint32_t)data.size();
        data.insert(data.end(), items[ix].d.begin(), items[ix].d.end());
    }
    pad(data, 16);
    Bytes item;
    for (size_t i = 0; i < items.size(); i++) {
        put<uint32_t>(item, i ? (uint32_t)items[i].type | items[i].flags << 24 : 0);
        put<uint32_t>(item, offs[i]), put<uint32_t>(item, i ? items[i].count : 0);
    }
    auto section = [](const char *tag, const Bytes &payload, bool leaf) {
        Bytes s;
        uint32_t h = (uint32_t)(payload.size() + 8) | (leaf ? 0x40000000u : 0);
        uint8_t hb[4] = {(uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h};
        s.insert(s.end(), hb, hb + 4), s.insert(s.end(), tag, tag + 4), s.insert(s.end(), payload.begin(), payload.end());
        return s;
    };
    Bytes inner;
    auto app = [&](const Bytes &x) { inner.insert(inner.end(), x.begin(), x.end()); };
    app(Bytes(tpl.begin() + (long)t.raw["SDKV"].at, tpl.begin() + (long)t.raw["SDKV"].end));
    app(section("DATA", data, true));
    app(Bytes(tpl.begin() + (long)t.raw["TYPE"].at, tpl.begin() + (long)t.raw["TYPE"].end));
    app(section("INDX", section("ITEM", item, true), false));
    out = section("TAG0", inner, false);
    return true;
}

std::vector<ColTri> hkcol_triangles(const HkCol &c) {
    std::vector<ColTri> out;
    for (size_t si = 0; si < c.sections.size(); si++) {
        const HkColSection &s = c.sections[si];
        auto W = [&](uint8_t v, int k) { return (float)((double)(s.so[k] + s.verts[v][k]) * c.inv16[k]); };
        for (size_t pi = 0; pi < s.prims.size(); pi++) {
            const auto &p = s.prims[pi];
            int n = p[2] == p[3] ? 1 : 2;
            for (int q = 0; q < n; q++) {
                uint8_t ids[3] = {p[0], q ? p[2] : p[1], q ? p[3] : p[2]};
                ColTri tr;
                for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) tr.p[j][k] = W(ids[j], k);
                uint32_t key = (uint32_t)si << 9 | (uint32_t)pi << 1 | (uint32_t)q;
                for (auto &[kk, tg] : c.tags) { if (kk <= key) tr.mat = tg; else break; }
                out.push_back(tr);
            }
        }
    }
    return out;
}

// ------------------------------------------------------------------ building
namespace {

int q8(double x, float s, int16_t bo, bool up) { double v = x / s; return (int)(up ? std::ceil(v) : std::floor(v)) - bo; }

// the game's builder's leaf flag (main 0x7003000a6c in Z-A 2.0.2): leaf when data[2] > data[3], made so by swapping slots
// 2 / 3 or setting an empty slot's data
void set_flag(int slots[4][6], bool valid[4], uint8_t data[4], bool leaf) {
    auto swap = [&](int i, int j) { std::swap(valid[i], valid[j]), std::swap(data[i], data[j]); for (int k = 0; k < 6; k++) std::swap(slots[i][k], slots[j][k]); };
    if ((data[2] > data[3]) == leaf) return;
    if (valid[2]) {
        if (valid[3]) swap(2, 3);
        else if (leaf) {
            if (data[2] == 0) swap(1, 2);
            data[3] = (uint8_t)(data[2] - 1);
        } else data[3] = data[2];
    } else data[2] = 1;
}

struct Grid { int32_t v[3]; bool operator<(const Grid &o) const { return std::memcmp(v, o.v, 12) < 0; } bool operator==(const Grid &o) const { return !std::memcmp(v, o.v, 12); } };
struct BTri { Grid p[3]; uint16_t mat; double c[3]; };

}  // namespace

bool hkcol_build(const std::vector<ColTri> &tris, const std::vector<std::string> &mats, bool za, HkCol &c, std::string &err) {
    c = HkCol();
    c.za = za;
    c.type = za ? 7 : 8, c.dispatch = za ? 2 : 3, c.flags = 4;
    c.mats = mats.empty() ? std::vector<std::string>{za ? "attr_dairiseki" : "attribute_wood"} : mats;
    c.mat_ids.assign(c.mats.size(), 0xffff);
    const double inv = 1.0 / 512;
    std::vector<BTri> T;
    for (const ColTri &t : tris) {
        BTri b;
        for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) b.p[j].v[k] = (int32_t)std::lround(t.p[j][k] * 512.0);
        if (b.p[0] == b.p[1] || b.p[1] == b.p[2] || b.p[0] == b.p[2]) continue;
        int64_t e1[3], e2[3];
        for (int k = 0; k < 3; k++) e1[k] = b.p[1].v[k] - b.p[0].v[k], e2[k] = b.p[2].v[k] - b.p[0].v[k];
        if (!(e1[1] * e2[2] - e1[2] * e2[1]) && !(e1[2] * e2[0] - e1[0] * e2[2]) && !(e1[0] * e2[1] - e1[1] * e2[0])) continue;
        b.mat = t.mat < c.mats.size() ? t.mat : 0;
        for (int k = 0; k < 3; k++) b.c[k] = (b.p[0].v[k] + b.p[1].v[k] + b.p[2].v[k]) / 3.0;
        T.push_back(b);
    }
    if (T.empty()) { err = "no triangles (all degenerate on the 1/512 m grid?)"; return false; }
    // (a section's vertices are 16-bit offsets: triangles over ~120 m across are cut into four until they fit)
    for (size_t i = 0; i < T.size(); i++) {
        int64_t ext = 0;
        for (int k = 0; k < 3; k++) {
            int32_t lo = std::min({T[i].p[0].v[k], T[i].p[1].v[k], T[i].p[2].v[k]}), hi = std::max({T[i].p[0].v[k], T[i].p[1].v[k], T[i].p[2].v[k]});
            ext = std::max<int64_t>(ext, (int64_t)hi - lo);
        }
        if (ext <= 60000) continue;
        if (T.size() > 4000000) { err = "too many triangles"; return false; }
        BTri t = T[i];
        Grid m[3];
        for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) m[j].v[k] = (int32_t)(((int64_t)t.p[j].v[k] + t.p[(j + 1) % 3].v[k]) / 2);
        Grid q[4][3] = {{t.p[0], m[0], m[2]}, {m[0], t.p[1], m[1]}, {m[2], m[1], t.p[2]}, {m[0], m[1], m[2]}};
        for (int n = 0; n < 4; n++) {
            BTri b = t;
            for (int j = 0; j < 3; j++) b.p[j] = q[n][j];
            for (int k = 0; k < 3; k++) b.c[k] = (b.p[0].v[k] + b.p[1].v[k] + b.p[2].v[k]) / 3.0;
            if (n == 0) T[i] = b; else T.push_back(b);
        }
        i--;
    }
    // ---- sections: halved along their longest axis until each fits (<= 255 primitives and vertices, 16-bit extent)
    std::vector<std::vector<BTri>> groups;
    std::function<void(std::vector<BTri> &)> split = [&](std::vector<BTri> &ts) {
        std::set<Grid> vs;
        int32_t lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
        for (auto &t : ts) for (auto &p : t.p) { vs.insert(p); for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], p.v[k]), hi[k] = std::max(hi[k], p.v[k]); }
        bool ext_ok = true;
        for (int k = 0; k < 3; k++) ext_ok = ext_ok && (int64_t)hi[k] - lo[k] <= 65000;
        if ((ts.size() <= 255 && vs.size() <= 255 && ext_ok) || ts.size() < 2) { groups.push_back(ts); return; }
        double cl[3] = {1e300, 1e300, 1e300}, ch[3] = {-1e300, -1e300, -1e300};
        for (auto &t : ts) for (int k = 0; k < 3; k++) cl[k] = std::min(cl[k], t.c[k]), ch[k] = std::max(ch[k], t.c[k]);
        int ax = 0;
        for (int k = 1; k < 3; k++) if (ch[k] - cl[k] > ch[ax] - cl[ax]) ax = k;
        std::sort(ts.begin(), ts.end(), [&](const BTri &a, const BTri &b) { return a.c[ax] < b.c[ax]; });
        std::vector<BTri> a(ts.begin(), ts.begin() + (long)ts.size() / 2), b(ts.begin() + (long)ts.size() / 2, ts.end());
        split(a), split(b);
    };
    split(T);
    if (groups.size() > (1u << 14)) { err = "too many triangles (over 16384 sections)"; return false; }
    std::vector<std::pair<uint32_t, uint16_t>> keytags;
    std::vector<std::array<double, 6>> secbox;
    for (size_t si = 0; si < groups.size(); si++) {
        auto &ts = groups[si];
        std::stable_sort(ts.begin(), ts.end(), [](const BTri &a, const BTri &b) { return a.mat < b.mat; });
        std::vector<Grid> vs;
        for (auto &t : ts) for (auto &p : t.p) vs.push_back(p);
        std::sort(vs.begin(), vs.end()), vs.erase(std::unique(vs.begin(), vs.end()), vs.end());
        HkColSection s;
        int32_t mx[3] = {0, 0, 0};
        for (int k = 0; k < 3; k++) { s.so[k] = INT32_MAX; for (auto &v : vs) s.so[k] = std::min(s.so[k], v.v[k]); }
        for (auto &v : vs) {
            s.verts.push_back({(uint16_t)(v.v[0] - s.so[0]), (uint16_t)(v.v[1] - s.so[1]), (uint16_t)(v.v[2] - s.so[2])});
            for (int k = 0; k < 3; k++) mx[k] = std::max(mx[k], v.v[k] - s.so[k]);
        }
        auto id = [&](const Grid &g) { return (uint8_t)(std::lower_bound(vs.begin(), vs.end(), g) - vs.begin()); };
        for (size_t pi = 0; pi < ts.size(); pi++) {
            uint8_t a = id(ts[pi].p[0]), b = id(ts[pi].p[1]), cc = id(ts[pi].p[2]);
            s.prims.push_back({a, b, cc, cc});
            keytags.push_back({(uint32_t)si << 9 | (uint32_t)pi << 1, ts[pi].mat});
        }
        for (int k = 0; k < 3; k++) {
            double ext = mx[k] * inv, off = s.so[k] * inv;
            double sc = std::max({ext / 253 * (1 + 1e-4) + 1e-6, std::fabs(off) / 32000, 1e-5});
            s.bs[k] = (float)sc;
            s.bo[k] = (int16_t)((int)(off / s.bs[k]) - 1);
        }
        secbox.push_back({s.so[0] * inv, s.so[1] * inv, s.so[2] * inv, (s.so[0] + mx[0]) * inv, (s.so[1] + mx[1]) * inv, (s.so[2] + mx[2]) * inv});
        // primitive boxes, quantized
        std::vector<std::array<int, 6>> pb;
        for (auto &p : s.prims) {
            std::array<int, 6> q;
            for (int k = 0; k < 3; k++) {
                double lo = 1e300, hi = -1e300;
                for (int j = 0; j < 3; j++) { double w = (s.so[k] + s.verts[p[j]][k]) * inv; lo = std::min(lo, w), hi = std::max(hi, w); }
                q[2 * k] = std::clamp(q8(lo, s.bs[k], s.bo[k], false), 0, 255), q[2 * k + 1] = std::clamp(q8(hi, s.bs[k], s.bo[k], true), 1, 255);
            }
            pb.push_back(q);
        }
        // the section's tree: 4-wide, preorder (children after their parent)
        std::function<std::array<int, 6>(std::vector<int>)> node = [&](std::vector<int> it) -> std::array<int, 6> {
            size_t ni = s.bvh.size();
            s.bvh.push_back({});
            int slots[4][6];
            bool valid[4] = {false, false, false, false};
            uint8_t data[4] = {0, 0, 0, 0};
            if (it.size() <= 4) {
                for (size_t k = 0; k < it.size(); k++) { valid[k] = true, data[k] = (uint8_t)it[k]; std::copy(pb[it[k]].begin(), pb[it[k]].end(), slots[k]); }
                set_flag(slots, valid, data, true);
            } else {
                // two median splits on the longest axis: up to 4 groups
                auto halve = [&](std::vector<int> g) {
                    std::vector<std::vector<int>> o;
                    if (g.size() < 2) { o.push_back(g); return o; }
                    int lo[3] = {9999, 9999, 9999}, hi[3] = {-1, -1, -1};
                    for (int i : g) for (int k = 0; k < 3; k++) { int cc = pb[i][2 * k] + pb[i][2 * k + 1]; lo[k] = std::min(lo[k], cc), hi[k] = std::max(hi[k], cc); }
                    int ax = 0;
                    for (int k = 1; k < 3; k++) if (hi[k] - lo[k] > hi[ax] - lo[ax]) ax = k;
                    std::stable_sort(g.begin(), g.end(), [&](int a, int b) { return pb[a][2 * ax] + pb[a][2 * ax + 1] < pb[b][2 * ax] + pb[b][2 * ax + 1]; });
                    o.emplace_back(g.begin(), g.begin() + (long)g.size() / 2), o.emplace_back(g.begin() + (long)g.size() / 2, g.end());
                    return o;
                };
                std::vector<std::vector<int>> gs;
                for (auto &h : halve(it)) for (auto &q : halve(h)) if (!q.empty()) gs.push_back(q);
                for (size_t k = 0; k < gs.size(); k++) {
                    data[k] = (uint8_t)s.bvh.size(), valid[k] = true;
                    auto u = node(gs[k]);
                    std::copy(u.begin(), u.end(), slots[k]);
                }
                set_flag(slots, valid, data, false);
            }
            std::array<int, 6> u = {255, 0, 255, 0, 255, 0};
            HkColSection::Node &n = s.bvh[ni];
            for (int sl = 0; sl < 4; sl++) {
                static const int empty[6] = {255, 0, 255, 0, 255, 0};
                const int *b = valid[sl] ? slots[sl] : empty;
                for (int k = 0; k < 6; k++) n.box[k * 4 + sl] = (uint8_t)b[k];
                if (valid[sl]) for (int k = 0; k < 3; k++) u[2 * k] = std::min(u[2 * k], b[2 * k]), u[2 * k + 1] = std::max(u[2 * k + 1], b[2 * k + 1]);
            }
            std::memcpy(n.data, data, 4);
            return u;
        };
        std::vector<int> all(s.prims.size());
        for (size_t i = 0; i < all.size(); i++) all[i] = (int)i;
        node(all);
        if (s.bvh.size() > 256) { err = "a section tree over 256 nodes"; return false; }
        s.bits.assign(za ? (2 * s.prims.size() + 7) / 8 : (s.prims.size() + 7) / 8, 0);
        c.sections.push_back(std::move(s));
    }
    // ---- the top level tree (node 0 unused, node 1 the root, leaves of up to 4 sections)
    auto blank = [&](bool leaf) {
        HkColTopNode n;
        for (int k = 0; k < 6; k++) for (int s = 0; s < 4; s++) n.box[k][s] = k % 2 ? -kFMax : kFMax;
        for (int s = 0; s < 4; s++) n.data[s] = leaf ? 0xffffffffu : 0;
        n.leaf = leaf;
        return n;
    };
    c.top.push_back(blank(false));
    std::function<size_t(size_t, size_t, bool)> tb = [&](size_t a, size_t e, bool root) -> size_t {
        size_t ni = c.top.size();
        if (e - a <= 4 && !root) {
            c.top.push_back(blank(true));
            for (size_t s = a; s < e; s++) {
                for (int k = 0; k < 3; k++) c.top[ni].box[2 * k][s - a] = (float)secbox[s][k], c.top[ni].box[2 * k + 1][s - a] = (float)secbox[s][3 + k];
                c.top[ni].data[s - a] = (uint32_t)s;
            }
            return ni;
        }
        c.top.push_back(blank(false));
        size_t per = 4;
        while (per * 4 < e - a) per *= 4;
        if (e - a <= 4) per = 4;
        int slot = 0;
        for (size_t g = a; g < e; g += per, slot++) {
            size_t ch = tb(g, std::min(e, g + per), false);
            c.top[ni].data[slot] = (uint32_t)ch;
            for (int k = 0; k < 6; k++) {
                float v = k % 2 ? -kFMax : kFMax;
                for (int q = 0; q < 4; q++) {
                    float x = c.top[ch].box[k][q];
                    if (std::fabs(x) >= kFMax) continue;
                    v = k % 2 ? std::max(v, x) : std::min(v, x);
                }
                c.top[ni].box[k][slot] = v;
            }
        }
        return ni;
    };
    tb(0, c.sections.size(), true);
    // ---- shape tags: a run per material, the end mark
    for (auto &[k, tg] : keytags) if (c.tags.empty() || c.tags.back().second != tg) c.tags.push_back({k, tg});
    c.tags.push_back({(uint32_t)c.sections.size() << 9 | 0x1fe, 0xffff});
    size_t ns = c.sections.size();
    c.key_bits = (uint8_t)(9 + (ns > 1 ? (int)std::ceil(std::log2((double)ns)) : 0));
    if (!za) {  // (the in-memory size of the data: every array 16-aligned after a 112-byte head; sections 64 bytes there)
        auto a16 = [](size_t x) { return (x + 15) / 16 * 16; };
        size_t sz = 112 + a16(c.tags.size() * 8) + c.top.size() * 128 + a16(ns * 64);
        for (auto &s : c.sections) sz += a16(s.bvh.size() * 28) + a16(s.prims.size() * 4) + a16(s.verts.size() * 6) + a16(s.bits.size());
        c.mesh_data_size = (int32_t)sz;
    }
    return true;
}

bool hkcol_template(Game &g, Bytes &out, std::string &err) {
    const char *p = g.kind() == GameKind::ZA ? "field/model/t1/t1_i/t1_i003/t1_i003_hicol_col.trcol" : "bin/field/model/pack/room_area00_s09_col.trcol";
    int fi = g.find(fnv1a64(p));
    if (fi < 0) { err = std::string("no ") + p + " (the type template)"; return false; }
    return g.read_original(g.files()[(size_t)fi], out, err);
}

// ------------------------------------------------------------------ ray casts (tests)
namespace {
bool ray_box(const float o[3], const float d[3], const float lo[3], const float hi[3], float tmax) {
    float t0 = 0, t1 = tmax;
    for (int k = 0; k < 3; k++) {
        if (std::fabs(d[k]) < 1e-12f) { if (o[k] < lo[k] - 1e-5f || o[k] > hi[k] + 1e-5f) return false; continue; }
        float a = (lo[k] - o[k]) / d[k], b = (hi[k] - o[k]) / d[k];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a), t1 = std::min(t1, b);
        if (t0 > t1 + 1e-5f) return false;
    }
    return true;
}
float ray_tri(const float o[3], const float d[3], const float *a, const float *b, const float *c) {
    double e1[3], e2[3], p[3], t0[3], q[3];
    for (int k = 0; k < 3; k++) e1[k] = b[k] - a[k], e2[k] = c[k] - a[k], t0[k] = o[k] - a[k];
    p[0] = d[1] * e2[2] - d[2] * e2[1], p[1] = d[2] * e2[0] - d[0] * e2[2], p[2] = d[0] * e2[1] - d[1] * e2[0];
    double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (std::fabs(det) < 1e-12) return -1;
    double iv = 1 / det, u = (t0[0] * p[0] + t0[1] * p[1] + t0[2] * p[2]) * iv;
    if (u < -1e-9 || u > 1 + 1e-9) return -1;
    q[0] = t0[1] * e1[2] - t0[2] * e1[1], q[1] = t0[2] * e1[0] - t0[0] * e1[2], q[2] = t0[0] * e1[1] - t0[1] * e1[0];
    double v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * iv;
    if (v < -1e-9 || u + v > 1 + 1e-9) return -1;
    double t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * iv;
    return t >= 0 ? (float)t : -1;
}
}  // namespace

float hkcol_raycast(const HkCol &c, const float o[3], const float d[3]) {
    float best = -1;
    std::function<void(size_t)> sec = [&](size_t si) {
        const HkColSection &s = c.sections[si];
        std::function<void(size_t)> visit = [&](size_t ni) {
            if (ni >= s.bvh.size()) return;
            const auto &n = s.bvh[ni];
            bool leaf = n.data[2] > n.data[3];
            for (int sl = 0; sl < 4; sl++) {
                if (!n.box[4 + sl]) continue;
                float lo[3], hi[3];
                for (int k = 0; k < 3; k++) lo[k] = (n.box[8 * k + sl] + s.bo[k]) * s.bs[k], hi[k] = (n.box[8 * k + 4 + sl] + s.bo[k]) * s.bs[k];
                if (!ray_box(o, d, lo, hi, best < 0 ? 1e30f : best)) continue;
                if (!leaf) { visit(n.data[sl]); continue; }
                const auto &p = s.prims[n.data[sl]];
                float W[4][3];
                for (int j = 0; j < 4; j++) for (int k = 0; k < 3; k++) W[j][k] = (float)((double)(s.so[k] + s.verts[p[j]][k]) * c.inv16[k]);
                float h = ray_tri(o, d, W[0], W[1], W[2]);
                if (h >= 0 && (best < 0 || h < best)) best = h;
                if (p[2] != p[3]) { h = ray_tri(o, d, W[0], W[2], W[3]); if (h >= 0 && (best < 0 || h < best)) best = h; }
            }
        };
        visit(0);
    };
    std::function<void(size_t)> tv = [&](size_t ni) {
        if (ni >= c.top.size()) return;
        const HkColTopNode &n = c.top[ni];
        for (int s = 0; s < 4; s++) {
            if (n.box[0][s] > n.box[1][s]) continue;
            float lo[3] = {n.box[0][s], n.box[2][s], n.box[4][s]}, hi[3] = {n.box[1][s], n.box[3][s], n.box[5][s]};
            if (!ray_box(o, d, lo, hi, 1e30f)) continue;
            if (n.leaf) { if (n.data[s] < c.sections.size()) sec(n.data[s]); }
            else tv(n.data[s]);
        }
    };
    tv(1);
    return best;
}

// ------------------------------------------------------------------ any tagfile, items replaced; navmeshes
bool hktag_rewrite(const Bytes &in, const std::map<uint32_t, std::pair<uint32_t, Bytes>> &repl, Bytes &out, std::string &err) {
    Tag t;
    if (!t.parse(in, err)) return false;
    if (!t.raw.count("TYPE")) { err = "no TYPE section"; return false; }
    size_t n = t.items.size();
    std::vector<Bytes> data(n);
    std::vector<uint32_t> count(n), align(n, 1);
    std::vector<size_t> order;
    for (size_t i = 1; i < n; i++) {
        uint32_t off = t.items[i].off;
        align[i] = off ? std::min<uint32_t>(16, off & (~off + 1)) : 16;  // (its old alignment: the lowest bit of its old place)
        auto r = repl.find((uint32_t)i);
        if (r != repl.end()) count[i] = r->second.first, data[i] = r->second.second;
        else {
            size_t next = t.sec["DATA"].end - t.data;  // (its old bytes: up to the next item's start)
            for (size_t k = 1; k < n; k++) if (t.items[k].off > off && t.items[k].off < next) next = t.items[k].off;
            count[i] = t.items[i].count;
            data[i].assign(in.begin() + (long)(t.data + off), in.begin() + (long)(t.data + next));
            // (trailing padding is taken along; harmless - the next item is aligned again)
        }
        order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return t.items[a].off < t.items[b].off; });
    Bytes d;
    std::vector<uint32_t> offs(n, 0);
    for (size_t i : order) {
        pad(d, align[i]);
        offs[i] = (uint32_t)d.size();
        d.insert(d.end(), data[i].begin(), data[i].end());
    }
    pad(d, 16);
    Bytes item;
    for (size_t i = 0; i < n; i++) {
        put<uint32_t>(item, i ? t.items[i].type | t.items[i].flags << 24 : 0);
        put<uint32_t>(item, offs[i]), put<uint32_t>(item, i ? count[i] : 0);
    }
    auto section = [](const char *tag, const Bytes &payload, bool leaf) {
        Bytes s;
        uint32_t h = (uint32_t)(payload.size() + 8) | (leaf ? 0x40000000u : 0);
        uint8_t hb[4] = {(uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h};
        s.insert(s.end(), hb, hb + 4), s.insert(s.end(), tag, tag + 4), s.insert(s.end(), payload.begin(), payload.end());
        return s;
    };
    Bytes inner(in.begin() + (long)t.raw["SDKV"].at, in.begin() + (long)t.raw["SDKV"].end);
    Bytes ds = section("DATA", d, true);
    inner.insert(inner.end(), ds.begin(), ds.end());
    inner.insert(inner.end(), in.begin() + (long)t.raw["TYPE"].at, in.begin() + (long)t.raw["TYPE"].end);
    Bytes ix = section("INDX", section("ITEM", item, true), false);
    inner.insert(inner.end(), ix.begin(), ix.end());
    out = section("TAG0", inner, false);
    return true;
}

bool hknav_rect(const Bytes &tpl, float x0, float z0, float x1, float z1, float y, Bytes &out, std::string &err) {
    Tag t;
    if (!t.parse(tpl, err)) return false;
    uint32_t nav = 0, graph = 0;
    for (uint32_t i = 0; i < t.count(2); i++) {
        size_t v = t.at(2) + 12 * i;
        std::string cls = t.str(rd<uint32_t>(tpl, v + 4));
        uint32_t p = rd<uint32_t>(tpl, v + 8);
        if (cls == "hkaiNavMesh") nav = p;
        if (cls == "hkaiDirectedGraphExplicitCost") graph = p;
    }
    if (!nav || t.type_of(nav) != "hkaiNavMesh") { err = "the template has no hkaiNavMesh"; return false; }
    size_t nm = t.at(nav);
    uint32_t faces = rd<uint32_t>(tpl, nm), edges = rd<uint32_t>(tpl, nm + 4), verts = rd<uint32_t>(tpl, nm + 8);
    uint32_t fdata = rd<uint32_t>(tpl, nm + 16), edata = rd<uint32_t>(tpl, nm + 20), iter = rd<uint32_t>(tpl, nm + 92);
    uint32_t tree = iter ? rd<uint32_t>(tpl, t.at(iter)) : 0, impl = tree ? rd<uint32_t>(tpl, t.at(tree)) : 0;
    uint32_t codec = impl ? rd<uint32_t>(tpl, t.at(impl)) : 0;
    if (!faces || !edges || !verts || !impl || !codec || t.type_of(faces) != "hkaiNavMesh::Face") { err = "the template's navmesh isn't as expected"; return false; }
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    std::map<uint32_t, std::pair<uint32_t, Bytes>> r;
    // one face of 4 edges, wound as the game's (signed area x z' - x' z negative)
    const float vx[4] = {x0, x1, x1, x0}, vz[4] = {z0, z0, z1, z1};
    float area = 0;
    for (int k = 0; k < 4; k++) area += vx[k] * vz[(k + 1) % 4] - vx[(k + 1) % 4] * vz[k];
    int ord[4] = {0, 1, 2, 3};
    if (area > 0) std::swap(ord[1], ord[3]);
    Bytes F, E, V, FD, ED;
    put<int32_t>(F, 0), put<int32_t>(F, -1), put<int16_t>(F, 4), put<int16_t>(F, 0), put<int16_t>(F, 0), put<uint16_t>(F, 0xcdcd);
    for (int k = 0; k < 4; k++) {
        put<int32_t>(E, k), put<int32_t>(E, (k + 1) % 4), put<uint32_t>(E, 0xffffffffu), put<uint32_t>(E, 0xffffffffu);
        put<uint8_t>(E, 4), put<uint8_t>(E, 0), put<uint16_t>(E, 0);
        put<float>(V, vx[ord[k]]), put<float>(V, y), put<float>(V, vz[ord[k]]), put<float>(V, 1.f);
        put<int32_t>(ED, 0);
    }
    put<int32_t>(FD, 0);
    r[faces] = {1, F}, r[edges] = {4, E}, r[verts] = {4, V};
    if (fdata) r[fdata] = {1, FD};
    if (edata) r[edata] = {4, ED};
    // the navmesh's own box (the face's, 1 m bigger each way - as the game's), the tree: one leaf over the whole domain
    Bytes N(tpl.begin() + (long)nm, tpl.begin() + (long)nm + 112);
    const float mn[4] = {x0 - 1, y - 1, z0 - 1, -1}, mx[4] = {x1 + 1, y + 1, z1 + 1, 1};
    std::memcpy(N.data() + 48, mn, 16), std::memcpy(N.data() + 64, mx, 16);
    r[nav] = {1, N};
    size_t im = t.at(impl);
    Bytes I(tpl.begin() + (long)im, tpl.begin() + (long)im + 48);
    const float dmn[4] = {x0, y, z0, 1}, dmx[4] = {x1, y, z1, 1};
    std::memcpy(I.data() + 16, dmn, 16), std::memcpy(I.data() + 32, dmx, 16);
    r[impl] = {1, I};
    Bytes C = {0x00, 0xff, 0x00, 0x00, 0x00, 0x00};  // (x / z: the whole domain; y flat; leaf, face 0)
    r[codec] = {1, C};
    // the cluster graph: one node at the face's middle
    if (graph && t.type_of(graph) == "hkaiDirectedGraphExplicitCost") {
        uint32_t pos = rd<uint32_t>(tpl, t.at(graph)), nodes = rd<uint32_t>(tpl, t.at(graph) + 4);
        Bytes P, G;
        put<float>(P, (x0 + x1) / 2), put<float>(P, y), put<float>(P, (z0 + z1) / 2), put<float>(P, 1.f);
        put<int32_t>(G, 0), put<int32_t>(G, 0);
        if (pos) r[pos] = {1, P};
        if (nodes) r[nodes] = {1, G};
    }
    return hktag_rewrite(tpl, r, out, err);
}

}  // namespace ls
