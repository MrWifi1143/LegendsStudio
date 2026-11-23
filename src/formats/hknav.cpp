#include "hknav.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <queue>
#include <set>

namespace ls {

namespace {

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
template <class T> T rd(const Bytes &b, size_t o) { T v{}; if (o + sizeof v <= b.size()) std::memcpy(&v, b.data() + o, sizeof v); return v; }
template <class T> void put(Bytes &b, T v) { size_t o = b.size(); b.resize(o + sizeof v); std::memcpy(b.data() + o, &v, sizeof v); }
template <class T> void set(Bytes &b, size_t o, T v) { if (o + sizeof v <= b.size()) std::memcpy(b.data() + o, &v, sizeof v); }
void pad(Bytes &b, size_t a) { while (b.size() % a) b.push_back(0); }

struct Range { size_t at = 0, end = 0; };

void sections(const Bytes &b, size_t at, size_t end, std::vector<std::pair<std::string, Range>> &flat, std::map<std::string, Range> &first,
              int depth, std::vector<std::pair<std::string, Range>> *top) {
    while (at + 8 <= end && depth < 6) {
        uint32_t h = be32(b.data() + at), size = h & 0x3fffffff;
        if (size < 8 || at + size > end) break;
        std::string t((const char *)b.data() + at + 4, 4);
        if (!first.count(t)) first[t] = {at + 8, at + size};
        if (top && depth == 1) top->push_back({t, {at, at + size}});  // (the TAG0's own sections, whole)
        flat.push_back({t, {at + 8, at + size}});
        if (!(h >> 30)) sections(b, at + 8, at + size, flat, first, depth + 1, top);
        at += size;
    }
}

std::vector<std::string> type_names(const Bytes &b, const std::map<std::string, Range> &s) {
    std::vector<std::string> names(1);
    auto ts = s.find("TST1"), tn = s.find("TNA1");
    if (ts == s.end() || tn == s.end()) return names;
    std::vector<std::string> strs;
    for (size_t o = ts->second.at; o < ts->second.end;) {
        size_t e = o;
        while (e < ts->second.end && b[e]) e++;
        strs.emplace_back((const char *)b.data() + o, e - o);
        o = e + 1;
    }
    size_t o = tn->second.at, end = tn->second.end;
    auto pk = [&]() -> uint32_t {
        if (o >= end) return 0;
        uint32_t x = b[o++];
        if (x < 0x80) return x;
        if (x < 0xc0) { uint32_t v = (x << 8 | b[o]) & 0x3fff; o += 1; return v; }
        if (x < 0xe0) { uint32_t v = (x << 16 | (uint32_t)b[o] << 8 | b[o + 1]) & 0x1fffff; o += 2; return v; }
        uint32_t v = (x << 24 | (uint32_t)b[o] << 16 | (uint32_t)b[o + 1] << 8 | b[o + 2]) & 0x7ffffff;
        o += 3;
        return v;
    };
    uint32_t n = pk();
    for (uint32_t i = 1; i < n && o < end; i++) {
        uint32_t name = pk(), tc = pk();
        for (uint32_t k = 0; k < tc; k++) pk(), pk();
        names.push_back(name < strs.size() ? strs[name] : "?");
    }
    return names;
}

// The file's parts: Z-A's container entries (name, whole bytes), the root tagfile, its types
struct NavParts {
    bool za = false;
    std::vector<std::pair<std::string, Range>> entries;
    Range root;  // the root level container's TAG0
    std::vector<std::string> types;
    std::vector<std::pair<std::string, Range>> top;  // its sections
    std::map<std::string, Range> sec;
};

bool split(const Bytes &b, NavParts &p, std::string &err) {
    if (b.size() < 16) { err = "too short"; return false; }
    std::vector<std::pair<std::string, Range>> flat;
    if (!std::memcmp(b.data() + 4, "TAG0", 4)) {
        p.za = false, p.root = {0, b.size()};
        sections(b, 0, b.size(), flat, p.sec, 0, &p.top);
        p.types = type_names(b, p.sec);
    } else {
        p.za = true;
        uint32_t n = rd<uint32_t>(b, 0);
        size_t o = 4;
        for (uint32_t i = 0; i < n && i < 64; i++) {
            uint32_t len = rd<uint32_t>(b, o);
            if (len > 256 || o + 8 + len > b.size()) { err = "a bad container entry"; return false; }
            std::string name((const char *)b.data() + o + 4, len);
            uint32_t size = rd<uint32_t>(b, o + 4 + len);
            size_t at = o + 8 + len;
            if (at + size > b.size()) { err = "a bad container entry"; return false; }
            p.entries.push_back({name, {at, at + size}});
            o = at + size;
        }
        Range tc, rl;
        for (auto &[nm, r] : p.entries) {
            if (nm == "TypeCompendium") tc = r;
            if (nm == "RootLevelContainer") rl = r;
        }
        if (!tc.end || !rl.end) { err = "no TypeCompendium / RootLevelContainer"; return false; }
        std::map<std::string, Range> ts;
        std::vector<std::pair<std::string, Range>> f2;
        sections(b, tc.at, tc.end, f2, ts, 0, nullptr);
        p.types = type_names(b, ts);
        p.root = rl;
        sections(b, rl.at, rl.end, flat, p.sec, 0, &p.top);
    }
    for (const char *t : {"SDKV", "DATA", "ITEM"})
        if (!p.sec.count(t)) { err = std::string("no ") + t + " section"; return false; }
    return true;
}

struct Items {
    struct It { std::string type; uint32_t flags, off, count; };
    std::vector<It> v;
    size_t data = 0;
    const Bytes *b = nullptr;
    size_t at(uint32_t i) const { return i < v.size() ? data + v[i].off : 0; }
    uint32_t count(uint32_t i) const { return i < v.size() ? v[i].count : 0; }
    const std::string &type(uint32_t i) const { static std::string none; return i < v.size() ? v[i].type : none; }
    std::string str(uint32_t i) const {
        if (!i || i >= v.size()) return "";
        size_t a = at(i), e = a;
        while (e < b->size() && e < a + v[i].count && (*b)[e]) e++;
        return std::string((const char *)b->data() + a, e - a);
    }
};

}  // namespace

// ------------------------------------------------------------------ read
bool hknav_read(const Bytes &f, HkNavFile &nav, std::string &err) {
    nav = HkNavFile();
    NavParts p;
    if (!split(f, p, err)) return false;
    nav.za = p.za;
    Items it;
    it.b = &f, it.data = p.sec["DATA"].at;
    for (size_t o = p.sec["ITEM"].at; o + 12 <= p.sec["ITEM"].end; o += 12) {
        uint32_t t = rd<uint32_t>(f, o);
        it.v.push_back({(t & 0xffffff) < p.types.size() ? p.types[t & 0xffffff] : "?", t >> 24, rd<uint32_t>(f, o + 4), rd<uint32_t>(f, o + 8)});
    }
    if (it.v.size() < 3 || it.type(1) != "hkRootLevelContainer" || it.type(2) != "hkRootLevelContainer::NamedVariant") { err = "no root level container"; return false; }
    auto arr = [&](uint32_t i, const char *type) -> bool { return !i || it.type(i) == type; };
    auto zero = [&](size_t a, size_t e) { for (size_t o = a; o < e; o++) if (f[o]) return false; return true; };
    uint32_t nv = rd<uint32_t>(f, it.at(1));
    for (uint32_t k = 0; k < it.count(nv); k++) {
        size_t o = it.at(nv) + 12 * k;
        HkNavFile::Variant v;
        v.name = it.str(rd<uint32_t>(f, o)), v.cls = it.str(rd<uint32_t>(f, o + 4));
        uint32_t obj = rd<uint32_t>(f, o + 8);
        size_t a = it.at(obj);
        if (v.cls == "hkaiNavMesh" && it.type(obj) == v.cls) {
            HkNavMesh m;
            uint32_t fi = rd<uint32_t>(f, a), ei = rd<uint32_t>(f, a + 4), vi = rd<uint32_t>(f, a + 8), ss = rd<uint32_t>(f, a + 12);
            uint32_t fd = rd<uint32_t>(f, a + 16), ed = rd<uint32_t>(f, a + 20);
            if (ss) { err = "streaming sets (not kept)"; return false; }
            if (!arr(fi, "hkaiNavMesh::Face") || !arr(ei, "hkaiNavMesh::Edge") || !arr(vi, "hkVector4") || !arr(fd, "hkInt32") || !arr(ed, "hkInt32")) { err = "a navmesh's arrays aren't as expected"; return false; }
            size_t fsz = p.za ? 12 : 16;
            for (uint32_t i = 0; i < it.count(fi); i++) {
                size_t q = it.at(fi) + fsz * i;
                HkNavFace F;
                F.edge = rd<int32_t>(f, q), F.user_edge = rd<int32_t>(f, q + 4), F.n = rd<int16_t>(f, q + 8), F.nuser = rd<int16_t>(f, q + 10);
                if (!p.za) F.cluster = rd<int16_t>(f, q + 12), F.pad = rd<uint16_t>(f, q + 14);
                m.faces.push_back(F);
            }
            for (uint32_t i = 0; i < it.count(ei); i++) {
                size_t q = it.at(ei) + 20 * i;
                HkNavEdge E;
                E.a = rd<int32_t>(f, q), E.b = rd<int32_t>(f, q + 4), E.opp_edge = rd<uint32_t>(f, q + 8), E.opp_face = rd<uint32_t>(f, q + 12);
                E.flags = f[q + 16], E.pad = f[q + 17], E.cost = rd<uint16_t>(f, q + 18);
                m.edges.push_back(E);
            }
            for (uint32_t i = 0; i < it.count(vi); i++) {
                std::array<float, 4> v4;
                for (int c = 0; c < 4; c++) v4[c] = rd<float>(f, it.at(vi) + 16 * i + 4 * c);
                m.verts.push_back(v4);
            }
            for (uint32_t i = 0; i < it.count(fd); i++) m.fdata.push_back(rd<int32_t>(f, it.at(fd) + 4 * i));
            for (uint32_t i = 0; i < it.count(ed); i++) m.edata.push_back(rd<int32_t>(f, it.at(ed) + 4 * i));
            m.fstride = rd<int32_t>(f, a + 24), m.estride = rd<int32_t>(f, a + 28), m.flags = f[a + 32];
            for (int c = 0; c < 8; c++) m.aabb[c] = rd<float>(f, a + 48 + 4 * c);
            m.erosion = rd<float>(f, a + 80);
            uint32_t iter, clr;
            if (p.za) {
                for (int c = 0; c < 4; c++) m.up[c] = rd<float>(f, a + 96 + 4 * c);
                m.user = rd<uint64_t>(f, a + 112), iter = rd<uint32_t>(f, a + 120), clr = rd<uint32_t>(f, a + 124);
                if (!zero(a + 33, a + 48) || !zero(a + 84, a + 96)) { err = "navmesh padding not zero"; return false; }
            } else {
                m.user = rd<uint64_t>(f, a + 84), iter = rd<uint32_t>(f, a + 92), clr = rd<uint32_t>(f, a + 96);
                if (!zero(a + 33, a + 48) || !zero(a + 100, a + 112)) { err = "navmesh padding not zero"; return false; }
            }
            if (clr) { err = "a clearance cache (not kept)"; return false; }
            if (it.type(iter) != "hkaiNavMeshStaticTreeFaceIterator") { err = "no face tree"; return false; }
            uint32_t tree = rd<uint32_t>(f, it.at(iter)), impl = rd<uint32_t>(f, it.at(tree)), codec = rd<uint32_t>(f, it.at(impl));
            if (it.type(tree) != "hkcdStaticAabbTree" || it.type(impl) != "hkcdStaticAabbTree::Impl" || !arr(codec, "hkcdCompressedAabbCodecs::Aabb6BytesCodec")) { err = "the face tree isn't as expected"; return false; }
            if (!zero(it.at(impl) + 4, it.at(impl) + 16)) { err = "tree padding not zero"; return false; }
            for (int c = 0; c < 8; c++) m.domain[c] = rd<float>(f, it.at(impl) + 16 + 4 * c);
            for (uint32_t i = 0; i < it.count(codec); i++) {
                size_t q = it.at(codec) + 6 * i;
                HkNavTreeNode N;
                std::memcpy(N.xyz, f.data() + q, 3), N.hi = f[q + 3], N.lo = rd<uint16_t>(f, q + 4);
                m.tree.push_back(N);
            }
            v.kind = 0, v.index = (int)nav.meshes.size();
            nav.meshes.push_back(std::move(m));
        } else if ((v.cls == "hkaiClusterGraph" || v.cls == "hkaiDirectedGraphExplicitCost") && it.type(obj) == v.cls) {
            HkNavGraph g;
            bool cg = v.cls == "hkaiClusterGraph";
            uint32_t pi = rd<uint32_t>(f, a), ni = rd<uint32_t>(f, a + 4), ei = rd<uint32_t>(f, a + 8), nd = rd<uint32_t>(f, a + 12), ed = rd<uint32_t>(f, a + 16);
            uint32_t fn = cg ? rd<uint32_t>(f, a + 20) : 0, ss = rd<uint32_t>(f, a + (cg ? 32 : 28));
            if (ss) { err = "graph streaming sets (not kept)"; return false; }
            for (uint32_t i = 0; i < it.count(pi); i++) {
                std::array<float, 4> v4;
                for (int c = 0; c < 4; c++) v4[c] = rd<float>(f, it.at(pi) + 16 * i + 4 * c);
                g.pos.push_back(v4);
            }
            for (uint32_t i = 0; i < it.count(ni); i++) g.nodes.push_back({rd<int32_t>(f, it.at(ni) + 8 * i), rd<int32_t>(f, it.at(ni) + 8 * i + 4)});
            for (uint32_t i = 0; i < it.count(ei); i++) {
                size_t q = it.at(ei) + 8 * i;
                g.edges.push_back({rd<uint16_t>(f, q), rd<uint16_t>(f, q + 2), rd<uint32_t>(f, q + 4)});
            }
            for (uint32_t i = 0; i < it.count(nd); i++) g.node_data.push_back(rd<uint32_t>(f, it.at(nd) + 4 * i));
            for (uint32_t i = 0; i < it.count(ed); i++) g.edge_data.push_back(rd<uint32_t>(f, it.at(ed) + 4 * i));
            for (uint32_t i = 0; i < it.count(fn); i++) g.f2n.push_back(rd<int32_t>(f, it.at(fn) + 4 * i));
            g.nstride = rd<int32_t>(f, a + (cg ? 24 : 20)), g.estride = rd<int32_t>(f, a + (cg ? 28 : 24)), g.user = rd<uint64_t>(f, a + (cg ? 36 : 32));
            v.kind = 1, v.index = (int)nav.graphs.size();
            nav.graphs.push_back(std::move(g));
        } else if (v.cls == "hkaiTraversalAnnotationLibrary" && it.type(obj) == v.cls) {
            HkNavLib L;
            for (int c = 0; c < 4; c++) L.up[c] = rd<float>(f, a + 4 * c);
            uint32_t di = rd<uint32_t>(f, a + 16), ri = rd<uint32_t>(f, a + 20), pi = rd<uint32_t>(f, a + 24), ai = rd<uint32_t>(f, a + 28), vi = rd<uint32_t>(f, a + 32);
            if (!zero(a + 36, a + 48)) { err = "traversal library padding not zero"; return false; }
            for (uint32_t i = 0; i < it.count(di); i++) L.data.push_back(rd<float>(f, it.at(di) + 4 * i));
            for (uint32_t i = 0; i < it.count(ri); i++) { std::array<uint8_t, 8> r; std::memcpy(r.data(), f.data() + it.at(ri) + 8 * i, 8); L.records.push_back(r); }
            for (uint32_t i = 0; i < it.count(pi); i++) {
                HkNavLib::Pair P;
                size_t q = it.at(pi) + 80 * i;
                std::memcpy(P.raw.data(), f.data() + q, 80);
                uint32_t ua = rd<uint32_t>(f, q + 64), ub = rd<uint32_t>(f, q + 68);
                std::memset(P.raw.data() + 64, 0, 8);
                for (uint32_t k = 0; k < it.count(ua); k++) P.a.push_back(rd<int32_t>(f, it.at(ua) + 4 * k));
                for (uint32_t k = 0; k < it.count(ub); k++) P.b.push_back(rd<int32_t>(f, it.at(ub) + 4 * k));
                L.pairs.push_back(P);
            }
            for (uint32_t i = 0; i < it.count(ai); i++) { std::array<uint8_t, 48> r; std::memcpy(r.data(), f.data() + it.at(ai) + 48 * i, 48); L.annotations.push_back(r); }
            for (uint32_t i = 0; i < it.count(vi); i++) {
                std::array<float, 4> v4;
                for (int c = 0; c < 4; c++) v4[c] = rd<float>(f, it.at(vi) + 16 * i + 4 * c);
                L.vectors.push_back(v4);
            }
            v.kind = 2, v.index = (int)nav.libs.size();
            nav.libs.push_back(std::move(L));
        } else {
            err = "a root object of class " + v.cls + " (not kept)";
            return false;
        }
        nav.variants.push_back(v);
    }
    if (nav.meshes.empty()) { err = "no navmesh"; return false; }
    return true;
}

// ------------------------------------------------------------------ write
namespace {
struct WItem { std::string type; bool obj = false; uint32_t align = 4, count = 1; Bytes data; std::vector<uint32_t> owned; };
}

bool hknav_write(const HkNavFile &nav, const Bytes &tpl, Bytes &out, std::string &err) {
    NavParts p;
    if (!split(tpl, p, err)) return false;
    if (p.za != nav.za) { err = "the template is the other game's"; return false; }
    const bool za = nav.za;
    std::vector<WItem> W(1);
    auto add = [&](const std::string &type, bool obj, uint32_t align, uint32_t count = 1) { W.push_back({type, obj, align, count, {}, {}}); return (uint32_t)W.size() - 1; };
    auto own = [&](uint32_t owner, uint32_t a) { if (a) W[owner].owned.push_back(a); return a; };
    // 1 the root, 2 its named variants, the variants' objects, their strings (each once)
    uint32_t root = add("hkRootLevelContainer", true, 4), nvi = add("hkRootLevelContainer::NamedVariant", false, 4, (uint32_t)nav.variants.size());
    own(root, nvi);
    std::vector<uint32_t> vobj;
    for (const auto &v : nav.variants)
        vobj.push_back(add(v.kind == 0 ? "hkaiNavMesh" : v.kind == 1 ? (za ? "hkaiClusterGraph" : "hkaiDirectedGraphExplicitCost") : "hkaiTraversalAnnotationLibrary", true, v.kind == 1 ? 4 : 16));
    std::map<std::string, uint32_t> strs;
    auto str = [&](const std::string &s) {
        auto f = strs.find(s);
        if (f != strs.end()) return f->second;
        uint32_t i = own(nvi, add("char", false, 1, (uint32_t)s.size() + 1));
        W[i].data.assign(s.begin(), s.end()), W[i].data.push_back(0);
        return strs[s] = i;
    };
    std::vector<uint32_t> vname, vcls;
    for (const auto &v : nav.variants) vname.push_back(str(v.name));
    for (const auto &v : nav.variants) vcls.push_back(str(v.cls));
    for (size_t k = 0; k < nav.variants.size(); k++) put<uint32_t>(W[nvi].data, vname[k]), put<uint32_t>(W[nvi].data, vcls[k]), put<uint32_t>(W[nvi].data, vobj[k]);
    put<uint32_t>(W[root].data, nvi);
    // the variants' objects in item order: their arrays, then what they point to
    std::vector<std::pair<uint32_t, const HkNavMesh *>> iters;
    for (size_t k = 0; k < nav.variants.size(); k++) {
        const auto &v = nav.variants[k];
        uint32_t o = vobj[k];
        if (v.kind == 0) {
            const HkNavMesh &m = nav.meshes[(size_t)v.index];
            uint32_t fi = 0, ei = 0, vi = 0, fd = 0, ed = 0;
            if (!m.faces.empty()) {
                fi = own(o, add("hkaiNavMesh::Face", false, 4, (uint32_t)m.faces.size()));
                for (const auto &F : m.faces) {
                    Bytes &b = W[fi].data;
                    put(b, F.edge), put(b, F.user_edge), put(b, F.n), put(b, F.nuser);
                    if (!za) put(b, F.cluster), put(b, F.pad);
                }
            }
            if (!m.edges.empty()) {
                ei = own(o, add("hkaiNavMesh::Edge", false, 4, (uint32_t)m.edges.size()));
                for (const auto &E : m.edges) {
                    Bytes &b = W[ei].data;
                    put(b, E.a), put(b, E.b), put(b, E.opp_edge), put(b, E.opp_face), put(b, E.flags), put(b, E.pad), put(b, E.cost);
                }
            }
            if (!m.verts.empty()) {
                vi = own(o, add("hkVector4", false, 16, (uint32_t)m.verts.size()));
                for (const auto &V : m.verts) for (float c : V) put(W[vi].data, c);
            }
            if (!m.fdata.empty()) { fd = own(o, add("hkInt32", false, 4, (uint32_t)m.fdata.size())); for (int32_t x : m.fdata) put(W[fd].data, x); }
            if (!m.edata.empty()) { ed = own(o, add("hkInt32", false, 4, (uint32_t)m.edata.size())); for (int32_t x : m.edata) put(W[ed].data, x); }
            uint32_t iter = add("hkaiNavMeshStaticTreeFaceIterator", true, 4);
            iters.push_back({iter, &m});
            Bytes &d = W[o].data;  // (after the adds: W grows)
            d.assign(za ? 128 : 112, 0);
            set(d, 0, fi), set(d, 4, ei), set(d, 8, vi), set(d, 16, fd), set(d, 20, ed), set(d, 24, m.fstride), set(d, 28, m.estride), d[32] = m.flags;
            for (int c = 0; c < 8; c++) set(d, 48 + 4 * c, m.aabb[c]);
            set(d, 80, m.erosion);
            if (za) {
                for (int c = 0; c < 4; c++) set(d, 96 + 4 * c, m.up[c]);
                set(d, 112, m.user), set(d, 120, iter);
            } else set(d, 84, m.user), set(d, 92, iter);
        } else if (v.kind == 1) {
            const HkNavGraph &g = nav.graphs[(size_t)v.index];
            uint32_t pi = 0, ni = 0, ei = 0, nd = 0, ed = 0, fn = 0;
            if (!g.pos.empty()) { pi = own(o, add("hkVector4", false, 16, (uint32_t)g.pos.size())); for (const auto &V : g.pos) for (float c : V) put(W[pi].data, c); }
            if (!g.nodes.empty()) {
                ni = own(o, add(za ? "hkaiClusterGraph::Node" : "hkaiDirectedGraphExplicitCost::Node", false, 4, (uint32_t)g.nodes.size()));
                for (const auto &N : g.nodes) put(W[ni].data, N[0]), put(W[ni].data, N[1]);
            }
            if (!g.edges.empty()) {
                ei = own(o, add(za ? "hkaiClusterGraph::Edge" : "hkaiDirectedGraphExplicitCost::Edge", false, 4, (uint32_t)g.edges.size()));
                for (const auto &E : g.edges) put(W[ei].data, E.cost), put(W[ei].data, E.flags), put(W[ei].data, E.target);
            }
            if (!g.node_data.empty()) { nd = own(o, add("hkUint32", false, 4, (uint32_t)g.node_data.size())); for (uint32_t x : g.node_data) put(W[nd].data, x); }
            if (!g.edge_data.empty()) { ed = own(o, add("hkUint32", false, 4, (uint32_t)g.edge_data.size())); for (uint32_t x : g.edge_data) put(W[ed].data, x); }
            if (za && !g.f2n.empty()) { fn = own(o, add("hkaiIndex", false, 4, (uint32_t)g.f2n.size())); for (int32_t x : g.f2n) put(W[fn].data, x); }
            Bytes &d = W[o].data;
            d.assign(za ? 44 : 40, 0);
            set(d, 0, pi), set(d, 4, ni), set(d, 8, ei), set(d, 12, nd), set(d, 16, ed);
            if (za) set(d, 20, fn), set(d, 24, g.nstride), set(d, 28, g.estride), set(d, 36, g.user);
            else set(d, 20, g.nstride), set(d, 24, g.estride), set(d, 32, g.user);
        } else {
            const HkNavLib &L = nav.libs[(size_t)v.index];
            uint32_t di = 0, ri = 0, pi = 0, ai = 0, vi = 0;
            if (!L.data.empty()) { di = own(o, add("hkReal", false, 4, (uint32_t)L.data.size())); for (float x : L.data) put(W[di].data, x); }
            if (!L.records.empty()) { ri = own(o, add("hkaiIntervalPartitionLibrary::PartitionRecord", false, 4, (uint32_t)L.records.size())); for (auto &r : L.records) W[ri].data.insert(W[ri].data.end(), r.begin(), r.end()); }
            if (!L.pairs.empty()) pi = own(o, add("hkaiUserEdgeUtils::UserEdgePair", false, 16, (uint32_t)L.pairs.size()));
            if (!L.annotations.empty()) { ai = own(o, add("hkaiTraversalAnnotationLibrary::Annotation", false, 16, (uint32_t)L.annotations.size())); for (auto &r : L.annotations) W[ai].data.insert(W[ai].data.end(), r.begin(), r.end()); }
            if (!L.vectors.empty()) { vi = own(o, add("hkVector4", false, 16, (uint32_t)L.vectors.size())); for (auto &V : L.vectors) for (float c : V) put(W[vi].data, c); }
            // the pairs' own arrays, after the library's: every pair's userDataA, then every pair's userDataB (a member at a time)
            std::vector<uint32_t> ua(L.pairs.size(), 0), ub(L.pairs.size(), 0);
            // (in runs of 1024 pairs, as Havok's writer goes through an array)
            for (size_t c0 = 0; c0 < L.pairs.size(); c0 += 1024) {
                size_t c1 = std::min(L.pairs.size(), c0 + 1024);
                for (size_t q = c0; q < c1; q++)
                    if (!L.pairs[q].a.empty()) { ua[q] = own(pi, add("hkInt32", false, 4, (uint32_t)L.pairs[q].a.size())); for (int32_t x : L.pairs[q].a) put(W[ua[q]].data, x); }
                for (size_t q = c0; q < c1; q++)
                    if (!L.pairs[q].b.empty()) { ub[q] = own(pi, add("hkInt32", false, 4, (uint32_t)L.pairs[q].b.size())); for (int32_t x : L.pairs[q].b) put(W[ub[q]].data, x); }
            }
            for (size_t q = 0; q < L.pairs.size(); q++) {
                size_t at = W[pi].data.size();
                W[pi].data.insert(W[pi].data.end(), L.pairs[q].raw.begin(), L.pairs[q].raw.end());
                set(W[pi].data, at + 64, ua[q]), set(W[pi].data, at + 68, ub[q]);
            }
            Bytes &d = W[o].data;
            d.assign(48, 0);
            for (int c = 0; c < 4; c++) set(d, 4 * c, L.up[c]);
            set(d, 16, di), set(d, 20, ri), set(d, 24, pi), set(d, 28, ai), set(d, 32, vi);
        }
    }
    // the face trees: iterator -> tree -> impl -> nodes, a level at a time (as numbered)
    std::vector<uint32_t> trees, impls;
    for (auto &[iter, m] : iters) trees.push_back(add("hkcdStaticAabbTree", true, 4)), put(W[iter].data, trees.back());
    for (size_t k = 0; k < iters.size(); k++) impls.push_back(add("hkcdStaticAabbTree::Impl", true, 16)), put(W[trees[k]].data, impls.back());
    for (size_t k = 0; k < iters.size(); k++) {
        const HkNavMesh &m = *iters[k].second;
        uint32_t c = m.tree.empty() ? 0 : own(impls[k], add("hkcdCompressedAabbCodecs::Aabb6BytesCodec", false, 2, (uint32_t)m.tree.size()));
        for (const auto &N : m.tree) W[c].data.insert(W[c].data.end(), N.xyz, N.xyz + 3), put(W[c].data, N.hi), put(W[c].data, N.lo);
        Bytes &d = W[impls[k]].data;
        d.assign(48, 0), set(d, 0, c);
        for (int q = 0; q < 8; q++) set(d, 16 + 4 * q, m.domain[q]);
    }
    // DATA: each object in item order, then its arrays (and theirs)
    Bytes D;
    std::vector<uint32_t> off(W.size(), 0);
    auto emit = [&](uint32_t i) {
        pad(D, W[i].align);
        off[i] = (uint32_t)D.size();
        D.insert(D.end(), W[i].data.begin(), W[i].data.end());
    };
    for (uint32_t i = 1; i < W.size(); i++) {
        if (!W[i].obj) continue;
        std::vector<uint32_t> arrays;
        std::function<void(uint32_t)> under = [&](uint32_t x) { for (uint32_t a : W[x].owned) arrays.push_back(a), under(a); };
        under(i);
        std::sort(arrays.begin(), arrays.end());
        emit(i);
        for (uint32_t a : arrays) emit(a);
    }
    pad(D, 16);
    Bytes item(12, 0);
    for (uint32_t i = 1; i < W.size(); i++) {
        int t = -1;
        for (size_t k = 1; k < p.types.size(); k++) if (p.types[k] == W[i].type) { t = (int)k; break; }
        if (t < 0) { err = "the template's types have no " + W[i].type; return false; }
        put<uint32_t>(item, (uint32_t)t | (W[i].obj ? 0x10u : 0x20u) << 24), put<uint32_t>(item, off[i]), put<uint32_t>(item, W[i].count);
    }
    auto section = [](const char *tag, const Bytes &payload, bool leaf) {
        Bytes s;
        uint32_t h = (uint32_t)(payload.size() + 8) | (leaf ? 0x40000000u : 0);
        uint8_t hb[4] = {(uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h};
        s.insert(s.end(), hb, hb + 4), s.insert(s.end(), tag, tag + 4), s.insert(s.end(), payload.begin(), payload.end());
        return s;
    };
    Bytes inner;
    for (auto &[t, r] : p.top) {  // (SDKV, DATA, TYPE / TCRF as they are, INDX)
        if (t == "DATA") { Bytes s = section("DATA", D, true); inner.insert(inner.end(), s.begin(), s.end()); }
        else if (t == "INDX") { Bytes s = section("INDX", section("ITEM", item, true), false); inner.insert(inner.end(), s.begin(), s.end()); }
        else inner.insert(inner.end(), tpl.begin() + (long)r.at, tpl.begin() + (long)r.end);
    }
    Bytes tag = section("TAG0", inner, false);
    if (!za) { out = std::move(tag); return true; }
    out.clear();
    put<uint32_t>(out, (uint32_t)p.entries.size());
    for (auto &[nm, r] : p.entries) {
        put<uint32_t>(out, (uint32_t)nm.size());
        out.insert(out.end(), nm.begin(), nm.end());
        if (nm == "RootLevelContainer") put<uint32_t>(out, (uint32_t)tag.size()), out.insert(out.end(), tag.begin(), tag.end());
        else put<uint32_t>(out, (uint32_t)(r.end - r.at)), out.insert(out.end(), tpl.begin() + (long)r.at, tpl.begin() + (long)r.end);
    }
    return true;
}

// ------------------------------------------------------------------ the face tree
namespace {
struct Box { double lo[3], hi[3]; };
Box face_box(const HkNavMesh &m, size_t f) {
    Box b{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
    const HkNavFace &F = m.faces[f];
    for (int k = 0; k < F.n; k++) {
        const auto &v = m.verts[(size_t)m.edges[(size_t)(F.edge + k)].a];
        for (int c = 0; c < 3; c++) b.lo[c] = std::min(b.lo[c], (double)v[c]), b.hi[c] = std::max(b.hi[c], (double)v[c]);
    }
    return b;
}
// a child's box in its parent's (decompressed) box: the nibbles, and the box the game gets back from them
void squeeze(const Box &parent, const Box &child, uint8_t xyz[3], Box &got) {
    for (int c = 0; c < 3; c++) {
        float pl = (float)parent.lo[c], ph = (float)parent.hi[c], ext = ph - pl;
        int hi = 0, lo = 0;
        if (ext > 0) {
            hi = (int)std::floor(std::sqrt(std::max(0.0, (child.lo[c] - pl) / ext * 226.0)));
            lo = (int)std::floor(std::sqrt(std::max(0.0, (ph - child.hi[c]) / ext * 226.0)));
            hi = std::clamp(hi, 0, 15), lo = std::clamp(lo, 0, 15);
            while (hi > 0 && pl + (float)(hi * hi) * ext / 226.f > (float)child.lo[c] - 1e-6f * ext) hi--;
            while (lo > 0 && ph - (float)(lo * lo) * ext / 226.f < (float)child.hi[c] + 1e-6f * ext) lo--;
        }
        xyz[c] = (uint8_t)(hi << 4 | lo);
        got.lo[c] = pl + (float)(hi * hi) * ext / 226.f, got.hi[c] = ph - (float)(lo * lo) * ext / 226.f;
    }
}
Box unsqueeze(const Box &parent, const uint8_t xyz[3]) {
    Box b;
    for (int c = 0; c < 3; c++) {
        float pl = (float)parent.lo[c], ph = (float)parent.hi[c], ext = ph - pl;
        int hi = xyz[c] >> 4, lo = xyz[c] & 15;
        b.lo[c] = pl + (float)(hi * hi) * ext / 226.f, b.hi[c] = ph - (float)(lo * lo) * ext / 226.f;
    }
    return b;
}
}  // namespace

void hknav_build_tree(HkNavMesh &m, bool za) {
    m.tree.clear();
    std::vector<Box> fb;
    Box all{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
    for (size_t f = 0; f < m.faces.size(); f++) {
        fb.push_back(face_box(m, f));
        for (int c = 0; c < 3; c++) all.lo[c] = std::min(all.lo[c], fb.back().lo[c]), all.hi[c] = std::max(all.hi[c], fb.back().hi[c]);
    }
    if (m.faces.empty()) all = Box{{0, 0, 0}, {0, 0, 0}};
    for (int c = 0; c < 3; c++) {
        m.domain[c] = (float)all.lo[c], m.domain[4 + c] = (float)all.hi[c];
        m.aabb[c] = (float)(all.lo[c] - 0.1), m.aabb[4 + c] = (float)(all.hi[c] + 0.1);
    }
    m.domain[3] = m.domain[7] = 1.f;
    m.aabb[3] = za ? -0.1f : -1.f, m.aabb[7] = za ? 0.1f : 1.f;
    std::vector<int> ids(m.faces.size());
    for (size_t i = 0; i < ids.size(); i++) ids[i] = (int)i;
    Box dom{{m.domain[0], m.domain[1], m.domain[2]}, {m.domain[4], m.domain[5], m.domain[6]}};
    std::function<void(int *, int *, const Box &)> build = [&](int *a, int *e, const Box &parent) {
        size_t ni = m.tree.size();
        m.tree.push_back({});
        Box u{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
        for (int *p = a; p < e; p++) for (int c = 0; c < 3; c++) u.lo[c] = std::min(u.lo[c], fb[(size_t)*p].lo[c]), u.hi[c] = std::max(u.hi[c], fb[(size_t)*p].hi[c]);
        Box got;
        squeeze(parent, u, m.tree[ni].xyz, got);
        if (e - a == 1) {
            m.tree[ni].hi = (uint8_t)(*a >> 16), m.tree[ni].lo = (uint16_t)(*a & 0xffff);
            return;
        }
        // the longest side of the faces' middles, split at the median
        double cl[3] = {1e300, 1e300, 1e300}, ch[3] = {-1e300, -1e300, -1e300};
        for (int *p = a; p < e; p++)
            for (int c = 0; c < 3; c++) {
                double x = (fb[(size_t)*p].lo[c] + fb[(size_t)*p].hi[c]) / 2;
                cl[c] = std::min(cl[c], x), ch[c] = std::max(ch[c], x);
            }
        int ax = 0;
        for (int c = 1; c < 3; c++) if (ch[c] - cl[c] > ch[ax] - cl[ax]) ax = c;
        int *mid = a + (e - a) / 2;
        std::nth_element(a, mid, e, [&](int x, int y) { return fb[(size_t)x].lo[ax] + fb[(size_t)x].hi[ax] < fb[(size_t)y].lo[ax] + fb[(size_t)y].hi[ax]; });
        int left = (int)(mid - a);
        m.tree[ni].hi = (uint8_t)(0x80 | left >> 16), m.tree[ni].lo = (uint16_t)(left & 0xffff);
        build(a, mid, got);
        build(mid, e, got);
    };
    if (!ids.empty()) build(ids.data(), ids.data() + ids.size(), dom);
}

int hknav_find_face(const HkNavMesh &m, float x, float y, float z) {
    if (m.tree.empty()) return -1;
    int best = -1;
    float best_h = -1e30f;
    std::function<void(size_t, const Box &)> walk = [&](size_t i, const Box &parent) {
        if (i >= m.tree.size()) return;
        Box b = unsqueeze(parent, m.tree[i].xyz);
        if (x < b.lo[0] - 1e-4 || x > b.hi[0] + 1e-4 || z < b.lo[2] - 1e-4 || z > b.hi[2] + 1e-4 || b.lo[1] > y + 1) return;
        if (m.tree[i].hi & 0x80) {
            size_t left = (size_t)(m.tree[i].hi & 0x7f) << 16 | m.tree[i].lo;
            walk(i + 1, b), walk(i + 2 * left, b);
            return;
        }
        size_t f = (size_t)m.tree[i].hi << 16 | m.tree[i].lo;
        if (f >= m.faces.size()) return;
        const HkNavFace &F = m.faces[f];
        // inside: every edge has the point on its inner side (the faces wind with negative x z' - x' z)
        bool in = true;
        float hs = 0;
        for (int k = 0; k < F.n && in; k++) {
            const auto &A = m.verts[(size_t)m.edges[(size_t)(F.edge + k)].a], &B = m.verts[(size_t)m.edges[(size_t)(F.edge + k)].b];
            float cr = (B[0] - A[0]) * (z - A[2]) - (B[2] - A[2]) * (x - A[0]);
            if (cr > 1e-5f) in = false;
            hs += A[1];
        }
        if (!in) return;
        float h = hs / F.n;
        if (h <= y + 1 && h > best_h) best_h = h, best = (int)f;
    };
    walk(0, Box{{m.domain[0], m.domain[1], m.domain[2]}, {m.domain[4], m.domain[5], m.domain[6]}});
    return best;
}

std::string hknav_check(const HkNavMesh &m) {
    char e[256];
    for (size_t f = 0; f < m.faces.size(); f++) {
        const HkNavFace &F = m.faces[f];
        if (F.n < 3 || F.edge < 0 || (size_t)(F.edge + F.n) > m.edges.size()) { std::snprintf(e, sizeof e, "face %zu: bad edges", f); return e; }
        double area = 0;
        for (int k = 0; k < F.n; k++) {
            const HkNavEdge &E = m.edges[(size_t)(F.edge + k)], &N = m.edges[(size_t)(F.edge + (k + 1) % F.n)];
            if (E.b != N.a || (size_t)E.a >= m.verts.size()) { std::snprintf(e, sizeof e, "face %zu: edges don't join", f); return e; }
            const auto &A = m.verts[(size_t)E.a], &B = m.verts[(size_t)E.b], &C = m.verts[(size_t)N.b];
            area += (double)A[0] * B[2] - (double)B[0] * A[2];
            double cr = ((double)B[0] - A[0]) * ((double)C[2] - B[2]) - ((double)B[2] - A[2]) * ((double)C[0] - B[0]);
            if (cr > 1e-6) { std::snprintf(e, sizeof e, "face %zu: not convex at edge %d (%.6f)", f, k, cr); return e; }
            if (E.opp_edge != ~0u) {
                if (E.opp_edge >= m.edges.size() || E.opp_face >= m.faces.size()) { std::snprintf(e, sizeof e, "face %zu: bad opposite", f); return e; }
                const HkNavEdge &O = m.edges[E.opp_edge];
                const HkNavFace &OF = m.faces[E.opp_face];
                if (O.a != E.b || O.b != E.a || O.opp_edge != (uint32_t)(F.edge + k) || O.opp_face != f || (int)E.opp_edge < OF.edge || (int)E.opp_edge >= OF.edge + OF.n) {
                    std::snprintf(e, sizeof e, "face %zu edge %d: opposite not paired", f, k);
                    return e;
                }
            } else if (E.opp_face != ~0u) { std::snprintf(e, sizeof e, "face %zu: an outer edge with a face", f); return e; }
        }
        if (area >= 0) { std::snprintf(e, sizeof e, "face %zu: wound the wrong way (%.4f)", f, area); return e; }
    }
    // the tree: every face reached once, its box inside its leaf's
    std::vector<int> seen(m.faces.size(), 0);
    std::string bad;
    size_t count = 0;
    std::function<size_t(size_t, const Box &)> walk = [&](size_t i, const Box &parent) -> size_t {  // (the node after the subtree)
        if (i >= m.tree.size() || !bad.empty()) { if (bad.empty()) bad = "tree runs off its end"; return m.tree.size(); }
        count++;
        Box b = unsqueeze(parent, m.tree[i].xyz);
        if (m.tree[i].hi & 0x80) {
            size_t left = (size_t)(m.tree[i].hi & 0x7f) << 16 | m.tree[i].lo;
            size_t r = walk(i + 1, b);
            if (r != i + 2 * left && bad.empty()) bad = "tree: a right child not where its left subtree ends";
            return walk(r, b);
        }
        size_t f = (size_t)m.tree[i].hi << 16 | m.tree[i].lo;
        if (f >= m.faces.size()) { bad = "tree: a leaf past the faces"; return i + 1; }
        seen[f]++;
        Box fb = face_box(m, f);
        for (int c = 0; c < 3; c++) {
            double tol = 1e-3 + 1e-5 * std::fabs(fb.hi[c]);
            if (fb.lo[c] < b.lo[c] - tol || fb.hi[c] > b.hi[c] + tol) {
                std::snprintf(e, sizeof e, "tree: face %zu outside its leaf on axis %d (%.4f..%.4f in %.4f..%.4f)", f, c, fb.lo[c], fb.hi[c], b.lo[c], b.hi[c]);
                bad = e;
            }
        }
        return i + 1;
    };
    if (!m.faces.empty()) walk(0, Box{{m.domain[0], m.domain[1], m.domain[2]}, {m.domain[4], m.domain[5], m.domain[6]}});
    if (!bad.empty()) return bad;
    if (count != m.tree.size()) return "tree: nodes not all reached";
    for (size_t f = 0; f < seen.size(); f++) if (seen[f] != 1) { std::snprintf(e, sizeof e, "tree: face %zu in %d leaves", f, seen[f]); return e; }
    return "";
}

// ------------------------------------------------------------------ the cluster graph
void hknav_build_graph(HkNavMesh &m, HkNavGraph &g, bool za, int per) {
    g = HkNavGraph();
    size_t nf = m.faces.size();
    std::vector<std::array<double, 3>> mid(nf);
    for (size_t f = 0; f < nf; f++) {
        std::array<double, 3> s = {0, 0, 0};
        const HkNavFace &F = m.faces[f];
        for (int k = 0; k < F.n; k++) for (int c = 0; c < 3; c++) s[c] += m.verts[(size_t)m.edges[(size_t)(F.edge + k)].a][c];
        for (int c = 0; c < 3; c++) s[c] /= F.n;
        mid[f] = s;
    }
    auto dist = [](const std::array<double, 3> &a, const std::array<double, 3> &b) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); };
    // clusters grown from a seed, nearest faces first, up to `per` faces
    std::vector<int> cl(nf, -1);
    int nc = 0;
    for (size_t s = 0; s < nf; s++) {
        if (cl[s] >= 0) continue;
        using Q = std::pair<double, size_t>;
        std::priority_queue<Q, std::vector<Q>, std::greater<Q>> q;
        q.push({0, s});
        int n = 0;
        while (!q.empty() && n < per) {
            auto [d, f] = q.top();
            q.pop();
            if (cl[f] >= 0) continue;
            cl[f] = nc, n++;
            const HkNavFace &F = m.faces[f];
            for (int k = 0; k < F.n; k++) {
                uint32_t o = m.edges[(size_t)(F.edge + k)].opp_face;
                if (o != ~0u && cl[o] < 0) q.push({dist(mid[s], mid[o]), o});
            }
        }
        nc++;
    }
    // each cluster's position: the middle of its face nearest the faces' mean
    std::vector<std::array<double, 3>> mean((size_t)nc, {0, 0, 0});
    std::vector<int> cnt((size_t)nc, 0), centre((size_t)nc, -1);
    for (size_t f = 0; f < nf; f++) { for (int c = 0; c < 3; c++) mean[(size_t)cl[f]][c] += mid[f][c]; cnt[(size_t)cl[f]]++; }
    for (int c = 0; c < nc; c++) for (int k = 0; k < 3; k++) mean[(size_t)c][k] /= cnt[(size_t)c];
    for (size_t f = 0; f < nf; f++) {
        int c = cl[f];
        if (centre[(size_t)c] < 0 || dist(mid[f], mean[(size_t)c]) < dist(mid[(size_t)centre[(size_t)c]], mean[(size_t)c])) centre[(size_t)c] = (int)f;
    }
    // links: clusters sharing an edge; cost: the walk from one's middle through the shared edge's middle to the other's
    std::vector<std::map<int, double>> link((size_t)nc);
    for (size_t f = 0; f < nf; f++) {
        const HkNavFace &F = m.faces[f];
        for (int k = 0; k < F.n; k++) {
            const HkNavEdge &E = m.edges[(size_t)(F.edge + k)];
            if (E.opp_face == ~0u || cl[E.opp_face] == cl[f]) continue;
            int a = cl[f], b = cl[E.opp_face];
            std::array<double, 3> em;
            for (int c = 0; c < 3; c++) em[c] = (m.verts[(size_t)E.a][c] + m.verts[(size_t)E.b][c]) / 2;
            double cost = dist(mid[(size_t)centre[(size_t)a]], em) + dist(em, mid[(size_t)centre[(size_t)b]]);
            auto it = link[(size_t)a].find(b);
            if (it == link[(size_t)a].end() || cost < it->second) link[(size_t)a][b] = cost;
        }
    }
    auto bf16 = [](double v) {  // (rounded up: never less than the walk)
        float x = (float)v;
        uint32_t u;
        std::memcpy(&u, &x, 4);
        if (u & 0xffff) u += 0x10000;
        return (uint16_t)(u >> 16);
    };
    for (int c = 0; c < nc; c++) {
        const auto &p = mid[(size_t)centre[(size_t)c]];
        g.pos.push_back({(float)p[0], (float)p[1], (float)p[2], 1.f});
        g.nodes.push_back({(int32_t)g.edges.size(), (int32_t)link[(size_t)c].size()});
        for (auto &[b, cost] : link[(size_t)c]) {
            double back = link[(size_t)b].count(c) ? link[(size_t)b][c] : cost;
            g.edges.push_back({bf16(std::max(cost, back)), 0, (uint32_t)b});
        }
    }
    if (za) g.f2n.assign(cl.begin(), cl.end());
    else for (size_t f = 0; f < nf; f++) m.faces[f].cluster = (int16_t)cl[f];
}

HkNavFile hknav_single(bool za, HkNavMesh mesh, HkNavGraph graph) {
    HkNavFile f;
    f.za = za;
    f.meshes.push_back(std::move(mesh)), f.graphs.push_back(std::move(graph));
    f.variants.push_back({"NavMesh", "hkaiNavMesh", 0, 0});
    if (za) {
        f.variants.push_back({"Graph", "hkaiClusterGraph", 1, 0});
        f.variants.push_back({"TraversalAnnotation", "hkaiTraversalAnnotationLibrary", 2, 0});
        f.libs.push_back(HkNavLib());
    } else f.variants.push_back({"NavGraph", "hkaiDirectedGraphExplicitCost", 1, 0});
    return f;
}

}  // namespace ls
