#include "navmesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace ls {

namespace {

struct Range { size_t at = 0, end = 0; bool ok() const { return end > at; } };

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
template <class T> T rd(const Bytes &b, size_t o) { T v{}; if (o + sizeof v <= b.size()) std::memcpy(&v, b.data() + o, sizeof v); return v; }

// the sections in [at, end): the first of each tag (the leaves' contents)
void sections(const Bytes &b, size_t at, size_t end, std::map<std::string, Range> &out, int depth = 0) {
    while (at + 8 <= end && depth < 8) {
        uint32_t h = be32(b.data() + at), size = h & 0x3fffffff;
        if (size < 8 || at + size > end) break;
        std::string tag((const char *)b.data() + at + 4, 4);
        if (!out.count(tag)) out[tag] = Range{at + 8, at + size};
        if (!(h >> 30)) sections(b, at + 8, at + size, out, depth + 1);
        at += size;
    }
}

// the type names, by index (TST1 strings, TNA1: [packed name index, packed template count, (name, value) pairs])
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
    auto pk = [&]() -> uint32_t {  // (Havok's packed integers: the first byte's top bits say how many follow)
        if (o >= end) return 0;
        uint32_t x = b[o++];
        if (!(x & 0x80)) return x;
        uint32_t h = x >> 3;
        if (h >= 0x10 && h <= 0x17) { uint32_t v = (x << 8 | (o < end ? b[o] : 0)) & 0x3fff; o += 1; return v; }
        if (h >= 0x18 && h <= 0x1b) { uint32_t v = (x << 16 | (uint32_t)b[o] << 8 | b[o + 1]) & 0x1fffff; o += 2; return v; }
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

void meshes_of(const Bytes &b, const std::map<std::string, Range> &s, const std::vector<std::string> &names, std::vector<NavMesh> &out) {
    auto da = s.find("DATA"), it = s.find("ITEM");
    if (da == s.end() || it == s.end()) return;
    struct Item { std::string type; size_t off; uint32_t count; };
    std::vector<Item> items;
    for (size_t o = it->second.at; o + 12 <= it->second.end; o += 12) {
        uint32_t t = rd<uint32_t>(b, o) & 0xffffff;
        items.push_back({t < names.size() ? names[t] : "?", da->second.at + rd<uint32_t>(b, o + 4), rd<uint32_t>(b, o + 8)});
    }
    for (size_t i = 0; i + 2 < items.size(); i++) {
        const Item &fi = items[i], &ei = items[i + 1], &vi = items[i + 2];
        if (fi.type != "hkaiNavMesh::Face" || ei.type != "hkaiNavMesh::Edge" || vi.type != "hkVector4" || !fi.count) continue;
        size_t fsz = ei.off > fi.off ? (ei.off - fi.off) / fi.count : 16;
        fsz = fsz >= 16 ? 16 : 12;  // (Arceus: + cluster index, padding)
        if (fi.off + fsz * fi.count > b.size() || ei.off + 20ull * ei.count > b.size() || vi.off + 16ull * vi.count > b.size()) continue;
        NavMesh m;
        m.pos.resize(vi.count * 3ull);
        for (uint32_t k = 0; k < vi.count; k++)
            for (int c = 0; c < 3; c++) m.pos[k * 3 + c] = rd<float>(b, vi.off + 16ull * k + 4 * c);
        for (int c = 0; c < 3; c++) m.lo[c] = INFINITY, m.hi[c] = -INFINITY;
        for (uint32_t k = 0; k < vi.count; k++)
            for (int c = 0; c < 3; c++) m.lo[c] = std::min(m.lo[c], m.pos[k * 3 + c]), m.hi[c] = std::max(m.hi[c], m.pos[k * 3 + c]);
        bool ok = true;
        for (uint32_t f = 0; f < fi.count && ok; f++) {
            size_t fo = fi.off + fsz * f;
            int32_t se = rd<int32_t>(b, fo);
            int16_t ne = rd<int16_t>(b, fo + 8);
            if (se < 0 || ne < 3 || (uint64_t)se + (uint64_t)ne > ei.count) { ok = false; break; }
            m.first.push_back((uint32_t)m.poly.size());
            for (int k = 0; k < ne; k++) {
                size_t eo = ei.off + 20ull * (se + k);
                uint32_t a = rd<uint32_t>(b, eo), of = rd<uint32_t>(b, eo + 12);
                if (a >= vi.count) { ok = false; break; }
                m.poly.push_back(a);
                m.outer.push_back(of == 0xffffffffu);
            }
        }
        if (!ok || m.poly.empty()) continue;
        m.first.push_back((uint32_t)m.poly.size());
        out.push_back(std::move(m));
    }
}

}  // namespace

bool parse_navmeshes(const Bytes &b, std::vector<NavMesh> &out, std::string &err) {
    out.clear();
    if (b.size() < 16) { err = "too short"; return false; }
    if (!std::memcmp(b.data() + 4, "TAG0", 4)) {  // (Arceus: one tagfile)
        std::map<std::string, Range> s;
        sections(b, 0, b.size(), s);
        meshes_of(b, s, type_names(b, s), out);
    } else {  // (Z-A: named tagfiles; the types in "TypeCompendium")
        uint32_t n = rd<uint32_t>(b, 0);
        std::map<std::string, Range> entries;
        size_t o = 4;
        for (uint32_t i = 0; i < n && i < 64; i++) {
            uint32_t len = rd<uint32_t>(b, o);
            if (len > 256 || o + 8 + len > b.size()) break;
            std::string name((const char *)b.data() + o + 4, len);
            uint32_t size = rd<uint32_t>(b, o + 4 + len);
            size_t at = o + 8 + len;
            if (at + size > b.size()) break;
            entries[name] = Range{at, at + size};
            o = at + size;
        }
        auto tc = entries.find("TypeCompendium"), rl = entries.find("RootLevelContainer");
        if (tc == entries.end() || rl == entries.end()) { err = "not a navmesh file (no TypeCompendium / RootLevelContainer)"; return false; }
        std::map<std::string, Range> ts, s;
        sections(b, tc->second.at, tc->second.end, ts);
        sections(b, rl->second.at, rl->second.end, s);
        meshes_of(b, s, type_names(b, ts), out);
    }
    if (out.empty()) { err = "no navmesh in it"; return false; }
    return true;
}

std::vector<std::string> navmesh_files(Game &g, const std::string &level) {
    std::vector<std::string> all, first;
    for (const FileRef &f : g.files())
        if (f.path.size() > 5 && f.path.compare(f.path.size() - 5, 5, ".trnm") == 0) all.push_back(f.path);
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    std::string want;
    if (g.kind() == GameKind::Arceus) want = "bin/field/terrain/" + level + "/navmesh/navmesh.trnm";
    else {
        size_t a = level.find("/area/"), e = a == std::string::npos ? a : level.find('/', a + 6);
        if (e != std::string::npos) want = "field/navmesh/navmesh/" + level.substr(a + 6, e - a - 6) + "_navmesh.trnm";
    }
    std::vector<std::string> rest;
    for (const std::string &p : all) (p == want ? first : rest).push_back(p);
    first.insert(first.end(), rest.begin(), rest.end());
    return first;
}

}  // namespace ls
