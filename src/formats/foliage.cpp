#include "foliage.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>

#include "../core/bytes.h"
#include "../fb/flatbuf.h"
#include "level.h"
#include "model.h"
#include "terrain.h"

namespace ls {

namespace {

struct Rng {
    uint64_t s;
    uint64_t next() {
        uint64_t z = (s += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    float uni() { return (float)(next() >> 40) / (float)(1ull << 24); }  // [0, 1)
};

// points on the ground plane, bucketed by cell
struct Grid {
    float cell;
    std::unordered_map<uint64_t, std::vector<std::pair<float, float>>> m;  // (x, z) by cell
    explicit Grid(float c) : cell(c) {}
    static uint64_t key(int x, int z) { return ((uint64_t)(uint32_t)x << 32) | (uint32_t)z; }
    void add(float x, float z) { m[key((int)std::floor(x / cell), (int)std::floor(z / cell))].emplace_back(x, z); }
    // how many points within r of x z (stops counting at cap)
    int count(float x, float z, float r, int cap = 1 << 30) const {
        int n = 0, cx = (int)std::floor(x / cell), cz = (int)std::floor(z / cell), k = (int)std::ceil(r / cell);
        for (int i = cx - k; i <= cx + k; i++)
            for (int j = cz - k; j <= cz + k; j++) {
                auto it = m.find(key(i, j));
                if (it == m.end()) continue;
                for (auto &p : it->second) {
                    float dx = p.first - x, dz = p.second - z;
                    if (dx * dx + dz * dz < r * r && ++n >= cap) return n;
                }
            }
        return n;
    }
};

// a placed prop or NPC: the ground it takes (a circle)
struct Obstacle { float x, z, r; };

bool tile_of(const std::string &name, int &tx, int &tz) {  // ("..._X6Z0_d0.trins")
    size_t p = name.rfind("_X");
    return p != std::string::npos && std::sscanf(name.c_str() + p, "_X%dZ%d_", &tx, &tz) == 2;
}

}  // namespace

bool foliage_area(Game &g, const std::string &area, const FoliageOpts &o, FoliageResult &r, std::string &err) {
    Level lv;
    if (!lv.load_area(g, area, err)) return false;
    std::vector<std::pair<int, std::vector<float>>> forced_;  // (LS_TREE_AT's tree: file, matrix)
    TerrainEdit te;
    if (!te.load(g, area, err, true)) return false;
    char line[512];
    auto log = [&](const char *fmt, auto... a) {
        std::snprintf(line, sizeof line, fmt, a...);
        r.log += line;
    };

    if (const char *at = std::getenv("LS_AT")) {  // ("x z": the terrain's height and ground layer there - which area a save is in)
        float x = 0, z = 0;
        std::sscanf(at, "%f %f", &x, &z);
        int l = te.layer_at(x, z);
        log("%s at %.1f %.1f: height %.2f, ground %s\n", area.c_str(), x, z, te.height_at(x, z), l >= 0 && l < (int)te.layers().size() ? te.layers()[l].c_str() : "-");
    }
    // the trees (instances, by file) and what stands around them
    struct Tree { int obj; float x, y, z; };
    std::map<int, std::vector<Tree>> by_file;  // lv.files index -> its trees
    Grid trees(8.0f);
    std::vector<Obstacle> obstacles;
    std::map<std::string, float> radius_of;  // (a prop model's half width, metres)
    for (size_t i = 0; i < lv.objects.size(); i++) {
        const LevelObject &ob = lv.objects[i];
        float x = ob.world[12], y = ob.world[13], z = ob.world[14];
        if (ob.type == "instance" && ob.file >= 0) {
            const std::string &m = ob.model;
            size_t sl = m.rfind('/');
            std::string stem = m.substr(sl == std::string::npos ? 0 : sl + 1);
            bool tree = stem.find("tree") != std::string::npos, shrub = stem.find("shrub") != std::string::npos;
            trees.add(x, z);  // (every instance keeps others away, copied or not)
            if (tree || (shrub && o.shrubs)) by_file[ob.file].push_back(Tree{(int)i, x, y, z});
            r.before++;
        } else if (ob.type == "object" || ob.type == "npc") {
            float rad = 0.5f;
            if (ob.type == "object" && !ob.model.empty()) {
                auto it = radius_of.find(ob.model);
                if (it == radius_of.end()) {
                    Model md;
                    std::string e2;
                    float w = load_model(g, ob.model, md, e2) ? std::max(md.hi[0] - md.lo[0], md.hi[2] - md.lo[2]) * 0.5f : 2.0f;
                    it = radius_of.emplace(ob.model, std::min(w, 60.0f)).first;
                }
                float s = std::sqrt(ob.world[0] * ob.world[0] + ob.world[1] * ob.world[1] + ob.world[2] * ob.world[2]);
                rad = it->second * std::max(s, 0.1f);
            }
            obstacles.push_back(Obstacle{x, z, rad + o.clear});
        }
    }
    std::sort(obstacles.begin(), obstacles.end(), [](const Obstacle &a, const Obstacle &b) { return a.x < b.x; });
    float max_r = 0;
    for (auto &ob : obstacles) max_r = std::max(max_r, ob.r);
    auto blocked = [&](float x, float z) {
        auto lo = std::lower_bound(obstacles.begin(), obstacles.end(), x - max_r, [](const Obstacle &a, float v) { return a.x < v; });
        for (auto it = lo; it != obstacles.end() && it->x <= x + max_r; ++it) {
            float dx = it->x - x, dz = it->z - z;
            if (dx * dx + dz * dz < it->r * it->r) return true;
        }
        return false;
    };

    // the map tiles: what puts every tree inside its file's "_X<x>Z<z>_" tile. 64 m in Arceus, x counted from the
    // area's west edge, z from its far edge (ha_area01: Z1 holds z 896..960 of 1024)
    float extent = 0;
    for (const TerrainChunk &c : te.chunks()) extent = std::max(extent, c.oz + (float)(c.nz - 1) * c.cz);
    float tile = 0;
    bool flip = false;
    for (float t : {64.0f, 32.0f, 128.0f, 256.0f})
        for (bool f : {true, false}) {
            if (tile) break;
            int ok = 0, all = 0;
            for (auto &[fi, ts] : by_file) {
                int tx, tz;
                if (!tile_of(lv.files[fi].path, tx, tz)) continue;
                for (auto &tr : ts) all++, ok += (int)std::floor(tr.x / t) == tx && (int)std::floor((f ? extent - tr.z : tr.z) / t) == tz;
            }
            if (all && ok * 100 >= all * 98) tile = t, flip = f;
        }
    log("%s: %d instances, %zu files with trees, %zu props / NPCs, tiles %g m%s\n", area.c_str(), r.before, by_file.size(),
        obstacles.size(), tile, tile ? (flip ? " (z from the far edge)" : "") : " (not found: copies kept to their file's own extent)");
    // (tests: LS_TREE_SINK="x z": the tree nearest there put 500 m underground - a walk with and without it)
    if (const char *at = std::getenv("LS_TREE_SINK")) {
        float x = 0, z = 0, best = 1e30f;
        std::sscanf(at, "%f %f", &x, &z);
        int bo = -1;
        for (auto &[fi, ts] : by_file)
            for (auto &t : ts) {
                float d = (t.x - x) * (t.x - x) + (t.z - z) * (t.z - z);
                if (d < best) best = d, bo = t.obj;
            }
        if (bo >= 0) {
            const LevelObject &ob = lv.objects[bo];
            LevelFile &lf = lv.files[ob.file];
            float y = ob.world[13] - 500.0f;
            std::memcpy(lf.data.data() + ob.at[0] + 13 * 4, &y, 4);
            r.out.emplace_back(lf.path, lf.data);
            log("test: %s at %.1f %.1f sunk\n", ob.model.c_str(), ob.world[12], ob.world[14]);
        }
        if (!std::getenv("LS_TREE_AT")) return true;
    }
    // (tests: LS_TREE_AT="x z": one more tree there, a copy of the nearest - its file - whatever stands around)
    if (const char *at = std::getenv("LS_TREE_AT")) {
        float x = 0, z = 0, best = 1e30f;
        std::sscanf(at, "%f %f", &x, &z);
        int bf = -1;
        const Tree *bt = nullptr;
        for (auto &[fi, ts] : by_file)
            for (auto &t : ts) {
                float d = (t.x - x) * (t.x - x) + (t.z - z) * (t.z - z);
                if (d < best) best = d, bf = fi, bt = &t;
            }
        if (bt) {
            Tree c = *bt;
            c.x = x, c.z = z, c.y = te.height_at(x, z) + (bt->y - te.height_at(bt->x, bt->z));
            float *m = lv.objects[c.obj].world;
            float keep[3] = {m[12], m[13], m[14]};
            m[12] = x, m[13] = c.y, m[14] = z;  // (the matrix written below is the tree's: moved here first)
            forced_.push_back({bf, std::vector<float>(m, m + 16)});
            m[12] = keep[0], m[13] = keep[1], m[14] = keep[2];
            log("test tree at %.1f %.1f %.1f: a copy of %s (%.1f m away)\n", x, c.y, z, lv.objects[c.obj].model.c_str(), std::sqrt(best));
        }
    }
    Rng rng{o.seed * 0x2545f4914f6cdd1dull ^ fnv1a64(area)};
    const float extra = std::max(0.0f, o.trees - 1.0f);
    int tried = 0, why[6] = {0};  // (rejections: tile, ground, gap, prop, forest, layer)
    for (auto &[fi, ts] : by_file) {
        LevelFile &lf = lv.files[fi];
        float bx0, bz0, bx1, bz1;  // where copies may stand: the tile (or the file's own extent)
        int tx, tz;
        if (tile && tile_of(lf.path, tx, tz)) {
            bx0 = tx * tile, bx1 = bx0 + tile;
            bz0 = flip ? extent - (tz + 1) * tile : tz * tile, bz1 = bz0 + tile;
        }
        else {
            bx0 = bz0 = 1e30f, bx1 = bz1 = -1e30f;
            for (auto &t : ts) bx0 = std::min(bx0, t.x), bx1 = std::max(bx1, t.x), bz0 = std::min(bz0, t.z), bz1 = std::max(bz1, t.z);
        }
        std::vector<float> mats;  // (the new matrices, 16 floats each)
        for (auto &fm : forced_) if (fm.first == fi) mats.insert(mats.end(), fm.second.begin(), fm.second.end());
        for (const Tree &t : ts) {
            int want = (int)extra + (rng.uni() < extra - (float)(int)extra ? 1 : 0);
            float h0 = te.height_at(t.x, t.z);
            int layer0 = te.layer_at(t.x, t.z);
            if (std::isnan(h0)) continue;
            float sink = std::clamp(t.y - h0, -1.0f, 0.3f);  // (how the game set it into the ground)
            for (int k = 0, tries = 0; k < want && tries < 12; tries++) {
                tried++;
                float an = rng.uni() * 6.2831853f, d = o.min_gap + (o.reach - o.min_gap) * std::sqrt(rng.uni());
                float x = t.x + d * std::cos(an), z = t.z + d * std::sin(an);
                if (x < bx0 + 1 || x > bx1 - 1 || z < bz0 + 1 || z > bz1 - 1) { why[0]++; continue; }
                float h = te.height_at(x, z);
                if (std::isnan(h) || std::fabs(h - h0) > 2.5f) { why[1]++; continue; }
                float hx = te.height_at(x + 1.5f, z) - te.height_at(x - 1.5f, z), hz = te.height_at(x, z + 1.5f) - te.height_at(x, z - 1.5f);
                if (std::isnan(hx) || std::isnan(hz) || std::sqrt(hx * hx + hz * hz) / 3.0f > 0.45f) { why[1]++; continue; }
                if (trees.count(x, z, o.min_gap, 1)) { why[2]++; continue; }
                if (blocked(x, z)) { why[3]++; continue; }
                if (trees.count(x, z, 20.0f, 4) < 4) { why[4]++; continue; }  // (a forest: three others besides its own)
                if (layer0 >= 0 && te.layer_at(x, z) != layer0) { why[5]++; continue; }
                // the copy: the tree's matrix turned about the up axis, scaled, moved
                const float *m = lv.objects[t.obj].world;
                float yaw = rng.uni() * 6.2831853f, c = std::cos(yaw), s = std::sin(yaw), sc = 0.85f + 0.3f * rng.uni();
                float nm[16];
                for (int col = 0; col < 3; col++) {  // (R_y * column) * sc
                    const float *v = m + col * 4;
                    nm[col * 4 + 0] = (c * v[0] + s * v[2]) * sc;
                    nm[col * 4 + 1] = v[1] * sc;
                    nm[col * 4 + 2] = (-s * v[0] + c * v[2]) * sc;
                    nm[col * 4 + 3] = v[3];
                }
                nm[12] = x, nm[13] = h + sink * sc, nm[14] = z, nm[15] = m[15];
                mats.insert(mats.end(), nm, nm + 16);
                trees.add(x, z);
                k++;
            }
        }
        if (mats.empty()) continue;
        // the file grown: a new [ubyte] vector (the old matrices and the new) appended, the table's offset and the
        // count changed
        const Bytes &d = lf.data;
        fb::Table root = fb::Table::root(fb::Buf{d.data(), d.size()});
        fb::Table body = root.table(4);
        fb::Vec v = body.vec(0);
        uint16_t fo = body.field_off(0), co = root.field_off(2);
        if (!v || !v.bytes_ok() || !fo || !co || v.count % 64) { log("  %s: unexpected layout, left as it is\n", lf.path.c_str()); continue; }
        uint32_t count = 0;
        std::memcpy(&count, d.data() + root.pos + co, 4);
        if (count * 64 != v.count) { log("  %s: count %u for %u bytes, left as it is\n", lf.path.c_str(), count, v.count); continue; }
        Bytes nd(d.begin(), d.end());
        while ((nd.size() + 4) % 16) nd.push_back(0);
        size_t at = nd.size();
        uint32_t n = (uint32_t)(v.count + mats.size() * 4);
        nd.resize(at + 4 + n);
        std::memcpy(nd.data() + at, &n, 4);
        std::memcpy(nd.data() + at + 4, v.bytes(), v.count);
        std::memcpy(nd.data() + at + 4 + v.count, mats.data(), mats.size() * 4);
        size_t field = body.pos + fo;
        uint32_t rel = (uint32_t)(at - field);
        std::memcpy(nd.data() + field, &rel, 4);
        uint32_t nc = count + (uint32_t)(mats.size() / 16);
        std::memcpy(nd.data() + root.pos + co, &nc, 4);
        r.added += (int)(mats.size() / 16);
        r.files++;
        if (o.verbose) log("  %s: %u + %zu\n", lf.path.c_str(), count, mats.size() / 16);
        r.out.emplace_back(lf.path, std::move(nd));
    }
    log("%s: %d trees added (%d tries; turned away: tile %d, ground %d, gap %d, props %d, not a forest %d, other ground %d)\n",
        area.c_str(), r.added, tried, why[0], why[1], why[2], why[3], why[4], why[5]);
    return true;
}

}  // namespace ls
