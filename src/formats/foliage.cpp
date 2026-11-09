#include "foliage.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <tuple>
#include <unordered_map>

#include "../core/bytes.h"
#include "../fb/flatbuf.h"
#include "level.h"
#include "model.h"
#include "pokemon.h"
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


// ---- the area's navigation mesh (Havok AI, hkaiNavMesh): where the player and Pokemon can walk
// It is the one Havok tagfile (TAG0) in bin/archive/field/terrain/<area>.gfpak (unnamed). TAG0 = sections {u32 big-endian
// size | flags << 30, 4-char tag}: TAG0 {SDKV, DATA, TYPE {TST1 type-name strings, TNA1 types, ...}, INDX {ITEM: items
// {u32 type | flags << 24, u32 offset in DATA, u32 count}}}. hkaiNavMesh::Face 16 bytes {i32 first edge, i32 first
// user edge, i16 edges, ...}, ::Edge 20 bytes {i32 a, i32 b, ...}, vertices hkVector4. The biggest mesh is the one
// for the player's size (a second, smaller one is for big Pokemon).
struct NavMask {
    int w = 0;              // (1 m cells, w x w from 0, 0)
    std::vector<uint8_t> m;
    bool walk(float x, float z) const {
        int ix = (int)x, iz = (int)z;
        return w && ix >= 0 && iz >= 0 && ix < w && iz < w && m[(size_t)iz * w + ix];
    }
};

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bool read_navmesh(Game &g, const std::string &area, NavMask &nm, std::string &log) {
    std::string pack = "bin/archive/field/terrain/" + area + ".gfpak";
    Bytes d;
    for (const FileRef &f : g.files()) {
        if (f.container < 0 || g.container_path(f.container) != pack) continue;
        Bytes b;
        std::string e;
        if (g.read(f, b, e) && b.size() > 64 && !std::memcmp(b.data() + 4, "TAG0", 4)) { d = std::move(b); break; }
    }
    if (d.empty()) { log += "  no navigation mesh in " + pack + "\n"; return false; }
    struct Sec { std::string tag; size_t a, b; };
    std::vector<Sec> secs;
    std::function<void(size_t, size_t)> walk = [&](size_t o, size_t end) {
        while (o + 8 <= end) {
            size_t sz = be32(d.data() + o) & 0x3fffffff;
            if (sz < 8 || o + sz > end) break;
            std::string tag((const char *)d.data() + o + 4, 4);
            secs.push_back({tag, o + 8, o + sz});
            if (tag == "TAG0" || tag == "TYPE" || tag == "INDX") walk(o + 8, o + sz);
            o += sz;
        }
    };
    walk(0, d.size());
    auto sec = [&](const char *t) -> const Sec * { for (auto &x : secs) if (x.tag == t) return &x; return nullptr; };
    const Sec *tst = sec("TST1"), *tna = sec("TNA1"), *item = sec("ITEM"), *data = sec("DATA");
    if (!tst || !tna || !item || !data) { log += "  navigation mesh: not a tagfile we know\n"; return false; }
    std::vector<std::string> strs;
    for (size_t i = tst->a; i < tst->b;) {
        size_t e = i;
        while (e < tst->b && d[e]) e++;
        strs.emplace_back((const char *)d.data() + i, e - i);
        i = e + 1;
    }
    size_t i = tna->a;
    auto varint = [&](size_t &k) -> uint32_t {
        uint8_t x = d[k];
        if (x < 0x80) return k += 1, x;
        if ((x & 0xc0) == 0x80) return k += 2, (uint32_t)(x & 0x3f) << 8 | d[k - 1];
        if ((x & 0xe0) == 0xc0) return k += 3, (uint32_t)(x & 0x1f) << 16 | d[k - 2] << 8 | d[k - 1];
        return k += 4, (uint32_t)(x & 0x07) << 24 | d[k - 3] << 16 | d[k - 2] << 8 | d[k - 1];
    };
    uint32_t ntypes = varint(i);
    std::vector<std::string> tname(ntypes);
    for (uint32_t t = 1; t < ntypes && i < tna->b; t++) {
        uint32_t sidx = varint(i), tc = varint(i);
        if (sidx < strs.size()) tname[t] = strs[sidx];
        for (uint32_t k = 0; k < tc; k++) varint(i), varint(i);
    }
    struct Item { uint32_t type, off, count; };
    std::vector<Item> items;
    for (size_t o = item->a; o + 12 <= item->b; o += 12) {
        uint32_t f, off, cnt;
        std::memcpy(&f, d.data() + o, 4), std::memcpy(&off, d.data() + o + 4, 4), std::memcpy(&cnt, d.data() + o + 8, 4);
        items.push_back({f & 0xffffff, off, cnt});
    }
    int best = -1;
    for (size_t k = 0; k + 2 < items.size(); k++)
        if (items[k].type < ntypes && tname[items[k].type] == "hkaiNavMesh::Face" && (best < 0 || items[k].count > items[(size_t)best].count)) best = (int)k;
    if (best < 0 || tname[items[(size_t)best + 1].type] != "hkaiNavMesh::Edge" || tname[items[(size_t)best + 2].type] != "hkVector4") {
        log += "  navigation mesh: no faces / edges / vertices\n";
        return false;
    }
    const Item &F = items[(size_t)best], &E = items[(size_t)best + 1], &V = items[(size_t)best + 2];
    const uint8_t *fp = d.data() + data->a + F.off, *ep = d.data() + data->a + E.off, *vp = d.data() + data->a + V.off;
    if (data->a + V.off + (size_t)V.count * 16 > data->b || data->a + E.off + (size_t)E.count * 20 > data->b) { log += "  navigation mesh: out of range\n"; return false; }
    float maxc = 0;
    for (uint32_t v = 0; v < V.count; v++) { float x, z; std::memcpy(&x, vp + v * 16, 4), std::memcpy(&z, vp + v * 16 + 8, 4); maxc = std::max({maxc, x, z}); }
    nm.w = (int)std::ceil(maxc) + 2;
    nm.m.assign((size_t)nm.w * nm.w, 0);
    std::vector<float> px, pz, xs;
    for (uint32_t f = 0; f < F.count; f++) {
        int32_t se;
        int16_t ne;
        std::memcpy(&se, fp + f * 16, 4), std::memcpy(&ne, fp + f * 16 + 8, 2);
        if (ne < 3 || se < 0 || (uint32_t)se + (uint32_t)ne > E.count) continue;
        px.clear(), pz.clear();
        for (int k = 0; k < ne; k++) {
            int32_t a;
            std::memcpy(&a, ep + (size_t)(se + k) * 20, 4);
            if (a < 0 || (uint32_t)a >= V.count) break;
            float x, z;
            std::memcpy(&x, vp + (size_t)a * 16, 4), std::memcpy(&z, vp + (size_t)a * 16 + 8, 4);
            px.push_back(x), pz.push_back(z);
        }
        if (px.size() < 3) continue;
        float z0 = *std::min_element(pz.begin(), pz.end()), z1 = *std::max_element(pz.begin(), pz.end());
        for (int row = std::max(0, (int)std::floor(z0)); row <= std::min(nm.w - 1, (int)std::ceil(z1)); row++) {
            float zc = row + 0.5f;  // (cells whose centre is inside: scanline, even-odd)
            xs.clear();
            for (size_t k = 0, j = px.size() - 1; k < px.size(); j = k++)
                if ((pz[k] > zc) != (pz[j] > zc)) xs.push_back(px[k] + (zc - pz[k]) / (pz[j] - pz[k]) * (px[j] - px[k]));
            std::sort(xs.begin(), xs.end());
            for (size_t k = 0; k + 1 < xs.size(); k += 2)
                for (int col = std::max(0, (int)std::ceil(xs[k] - 0.5f)); col <= std::min(nm.w - 1, (int)std::floor(xs[k + 1] - 0.5f)); col++)
                    nm.m[(size_t)row * nm.w + col] = 1;
        }
    }
    size_t on = 0;
    for (uint8_t c : nm.m) on += c;
    char ln[160];
    std::snprintf(ln, sizeof ln, "  navigation mesh: %u faces, %u vertices, %.0f%% of %d x %d m walkable\n", F.count, V.count, 100.0 * on / nm.m.size(), nm.w, nm.w);
    log += ln;
    return true;
}

static float value_noise(float x, float z, uint32_t seed) {  // (0..1, smooth, one octave on a unit grid)
    auto h = [&](int ix, int iz) {
        uint32_t v = (uint32_t)ix * 0x8da6b343u ^ (uint32_t)iz * 0xd8163841u ^ seed * 0xcb1ab31fu;
        v ^= v >> 13, v *= 0x5bd1e995u, v ^= v >> 15;
        return (float)(v & 0xffffff) / (float)0xffffff;
    };
    int ix = (int)std::floor(x), iz = (int)std::floor(z);
    float fx = x - ix, fz = z - iz;
    fx = fx * fx * (3 - 2 * fx), fz = fz * fz * (3 - 2 * fz);
    float a = h(ix, iz) + (h(ix + 1, iz) - h(ix, iz)) * fx, b = h(ix, iz + 1) + (h(ix + 1, iz + 1) - h(ix, iz + 1)) * fx;
    return a + (b - a) * fz;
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
        for (size_t k = 0; k < te.layers().size(); k++) log("  ground layer %zu: %s\n", k, te.layers()[k].c_str());
        if (const char *hm = std::getenv("LS_HEIGHTS")) {  // (tests: the heights on a 2 m grid, f32 rows of 513)
            FILE *hf = std::fopen(hm, "wb");
            for (int z = 0; hf && z < 513; z++)
                for (int x = 0; x < 513; x++) { float h = te.height_at(x * 2.0f, z * 2.0f); std::fwrite(&h, 4, 1, hf); }
            if (hf) std::fclose(hf);
        }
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
    // the outskirts (FoliageOpts::outskirts): forest clumps of the area's trees where nobody goes
    std::map<int, std::vector<float>> outskirt_mats;  // (lv.files index -> new matrices)
    std::map<std::tuple<int, int, int>, std::vector<float>> new_tiles;  // ({a file of that tree, tile x, tile z} -> matrices: new files)
    if (o.outskirts > 0 && tile > 0) {
        NavMask nm;
        if (read_navmesh(g, area, nm, r.log)) {
            struct Kind { std::string model; int count = 0; int obj = -1; std::vector<int> files; };
            std::map<std::string, Kind> kinds;
            struct Thing { float x, z, r; };
            std::vector<Thing> things;  // (everything the playing area has: props, NPCs, trees, where Pokemon appear)
            for (auto &ob : obstacles) things.push_back({ob.x, ob.z, 0});
            {
                PokemonData &pd = pokemon_data();
                std::string e2;
                int ns = 0;
                if (pd.load(g, e2))
                    for (const PokemonSpawn &sp : pd.arceus_area(g, area)) things.push_back({sp.pos[0], sp.pos[2], std::min(sp.radius, 80.0f)}), ns++;
                log("  %d Pokemon spawners\n", ns);
            }
            for (auto &[fi, ts] : by_file)
                for (auto &t : ts) {
                    things.push_back({t.x, t.z, 0});
                    const std::string &m = lv.objects[t.obj].model;
                    if (m.find("tree") == std::string::npos) continue;
                    Kind &k = kinds[m];
                    k.model = m, k.count++;
                    if (k.obj < 0) k.obj = t.obj;
                    if (std::find(k.files.begin(), k.files.end(), fi) == k.files.end()) k.files.push_back(fi);
                }
            const int S = 4, W = nm.w / S + 1;  // (distance to the nearest thing, on a 4 m grid)
            std::vector<float> dist((size_t)W * W, 1e9f);
            for (auto &p : things) {
                int cx = (int)(p.x / S), cz = (int)(p.z / S), R = (int)((o.out_margin + p.r) / S) + 2;
                for (int z = std::max(0, cz - R); z <= std::min(W - 1, cz + R); z++)
                    for (int x = std::max(0, cx - R); x <= std::min(W - 1, cx + R); x++) {
                        float dx = x * S - p.x, dz = z * S - p.z, dd = std::max(0.0f, std::sqrt(dx * dx + dz * dz) - p.r);
                        float &v = dist[(size_t)z * W + x];
                        v = std::min(v, dd);
                    }
            }
            std::vector<float> near_d((size_t)W * W, 1e9f);  // (the same without the spawners: the steep banks' clearance)
            for (auto &p : things) {
                if (p.r > 0) continue;
                int cx = (int)(p.x / S), cz = (int)(p.z / S), R = 4;
                for (int z = std::max(0, cz - R); z <= std::min(W - 1, cz + R); z++)
                    for (int x = std::max(0, cx - R); x <= std::min(W - 1, cx + R); x++) {
                        float dx = x * S - p.x, dz = z * S - p.z;
                        float &v = near_d[(size_t)z * W + x];
                        v = std::min(v, std::sqrt(dx * dx + dz * dz));
                    }
            }
            int banks = 0;
            if (const char *pr = std::getenv("LS_PROBE")) {  // (tests: "x z": slope, walkable, ground, clearance around there)
                float px = 0, pz = 0;
                std::sscanf(pr, "%f %f", &px, &pz);
                for (float z = pz - 40; z <= pz + 40; z += 10) {
                    std::string row;
                    for (float x = px - 40; x <= px + 40; x += 10) {
                        float hx = te.height_at(x + 1.5f, z) - te.height_at(x - 1.5f, z), hz = te.height_at(x, z + 1.5f) - te.height_at(x, z - 1.5f);
                        int L = te.layer_at(x, z);
                        char c[48];
                        std::snprintf(c, sizeof c, " %4.2f%c%-7.7s", std::sqrt(hx * hx + hz * hz) / 3, nm.walk(x, z) ? 'w' : '-',
                                      L >= 0 ? te.layers()[(size_t)L].c_str() + 10 : "?");
                        row += c;
                    }
                    log("  z %5.0f:%s\n", z, row.c_str());
                }
            }
            std::vector<const Kind *> pick;
            int total = 0;
            for (auto &[m, k] : kinds) pick.push_back(&k), total += k.count;
            Rng orng{o.seed * 0x9e3779b97f4a7c15ull ^ fnv1a64(area) ^ 0x5157u};
            int placed = 0, tried = 0;
            for (float gz = 0; gz < nm.w && total; gz += o.out_gap)
                for (float gx = 0; gx < nm.w; gx += o.out_gap) {
                    float x = gx + orng.uni() * o.out_gap, z = gz + orng.uni() * o.out_gap;
                    tried++;
                    int dx = (int)(x / S), dz = (int)(z / S);
                    if (dx >= W || dz >= W) continue;
                    float h = te.height_at(x, z);
                    float hx = te.height_at(x + 1.5f, z) - te.height_at(x - 1.5f, z), hz = te.height_at(x, z + 1.5f) - te.height_at(x, z - 1.5f);
                    if (std::isnan(h) || std::isnan(hx) || std::isnan(hz)) continue;
                    float slope = std::sqrt(hx * hx + hz * hz) / 3.0f;
                    bool walk = nm.walk(x, z);
                    // two kinds of ground nobody stands on: beyond the playing area (far from all its things - walkable
                    // up to a 0.6 slope, or a hillside off the navigation mesh), and the steep banks off the mesh
                    // anywhere (0.35 .. 1: too steep to walk, not yet a cliff), 8 m clear of props and trees
                    bool far = dist[(size_t)dz * W + dx] >= o.out_margin && (walk ? slope <= 0.6f : slope >= 0.12f && slope <= 1.0f);
                    bool bank = slope >= 0.55f && slope <= 1.0f && near_d[(size_t)dz * W + dx] >= 8.0f;  // (the navigation
                    // mesh - Pokemon's - takes in slopes the player can't climb: 29 .. 45 degrees, mesh or not)
                    if (!far && !bank) continue;
                    // clumps: a smooth 70 m noise over the threshold, a little ragged at its edges (banks: fuller)
                    float n = value_noise(x / 70.0f, z / 70.0f, o.seed) * 0.75f + value_noise(x / 23.0f, z / 23.0f, o.seed + 7) * 0.25f;
                    if (n < 1.0f - std::min(1.0f, o.outskirts * (far ? 1.0f : 1.3f))) continue;
                    if (!far && orng.uni() >= o.banks) continue;
                    int L = te.layer_at(x, z);
                    if (L >= 0 && L < (int)te.layers().size()) {
                        const std::string &ln = te.layers()[(size_t)L];
                        bool bare = false;
                        for (const char *b : {"gravel", "beach", "sand", "lava", "ice", "mountain"}) bare |= ln.find(b) != std::string::npos;
                        bare |= !bank && ln.find("cliff") != std::string::npos;  // (a cliff layer: only its banks, up to 45 degrees)
                        if (bare) continue;
                    }
                    // the species: one per 150 m patch, as many of each as the area has
                    float sp = value_noise(x / 150.0f, z / 150.0f, o.seed + 13) * (float)total;
                    const Kind *kd = pick.back();
                    for (const Kind *k : pick) { if (sp < k->count) { kd = k; break; } sp -= k->count; }
                    // its file: its tile's of that model (the game's own when it has one, else a new one): a tile's
                    // file streams in with the tile - trees heaped into another tile's file cost the frame they came in
                    // (Jubilife: 2,000 in one file, 460 ms)
                    int tx = (int)std::floor(x / tile), tz = (int)std::floor((flip ? extent - z : z) / tile);
                    int best = -1;
                    for (int fi : kd->files) {
                        int fx, fz;
                        if (tile_of(lv.files[fi].path, fx, fz) && fx == tx && fz == tz) { best = fi; break; }
                    }
                    const float *m = lv.objects[kd->obj].world;
                    float yaw = orng.uni() * 6.2831853f, c = std::cos(yaw), sn = std::sin(yaw), sc = 0.8f + 0.4f * orng.uni();
                    float nmx[16];
                    for (int col = 0; col < 3; col++) {
                        const float *v = m + col * 4;
                        nmx[col * 4 + 0] = (c * v[0] + sn * v[2]) * sc;
                        nmx[col * 4 + 1] = v[1] * sc;
                        nmx[col * 4 + 2] = (-sn * v[0] + c * v[2]) * sc;
                        nmx[col * 4 + 3] = v[3];
                    }
                    nmx[12] = x, nmx[13] = h - 0.2f - 0.6f * std::min(slope, 1.0f), nmx[14] = z, nmx[15] = m[15];  // (on a slope: sunk, no root in the air)
                    banks += !far;
                    if (const char *dump = std::getenv("LS_OUT_DUMP")) {  // (tests: where they went, "x z" lines)
                        static FILE *df = nullptr;
                        if (!df) df = std::fopen(dump, "w");
                        if (df) std::fprintf(df, "%.1f %.1f\n", x, z);
                    }
                    auto &vec = best >= 0 ? outskirt_mats[best] : new_tiles[{kd->files[0], tx, tz}];
                    vec.insert(vec.end(), nmx, nmx + 16);
                    placed++;
                }
            log("%s: outskirts: %d trees, %d of them on steep banks (%zu kinds of tree, %d m from the playing area, %d spots looked at)\n", area.c_str(), placed, banks,
                kinds.size(), (int)o.out_margin, tried);
        }
    }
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
        bool farthest = std::getenv("LS_TREE_FAR") != nullptr;  // (tests: the tree's file the farthest one - culling)
        for (auto &[fi, ts] : by_file)
            for (auto &t : ts) {
                float d = (t.x - x) * (t.x - x) + (t.z - z) * (t.z - z);
                if (farthest ? (best > 1e29f || d > best) : d < best) best = d, bf = fi, bt = &t;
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
        if (auto it = outskirt_mats.find(fi); it != outskirt_mats.end()) mats.insert(mats.end(), it->second.begin(), it->second.end());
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
        {
            FoliageResult::PatchOp op;
            op.kind = 0, op.path = lf.path, op.mats = mats;
            int pfi = g.find(fnv1a64(lf.path));
            if (pfi >= 0) op.pack = g.container_path(g.files()[pfi].container);
            r.ops.push_back(std::move(op));
        }
        r.out.emplace_back(lf.path, std::move(nd));
    }
    // the new files: a copy of a file of that tree with only the new matrices, named for its tile; listed in its tree's
    // group of the chunk's .trtrr ({4 [{0 model, 1 [.trins names]}]}: a new names vector appended, the group pointed at it)
    if (!new_tiles.empty()) {
        std::map<std::string, Bytes> trtrr;  // (path -> bytes, as edited so far)
        int nadded = 0;
        for (auto &[key, mats] : new_tiles) {
            auto [tfi, tx, tz] = key;
            const LevelFile &tf = lv.files[tfi];
            std::string dir = tf.path.substr(0, tf.path.rfind('/') + 1), name = tf.path.substr(dir.size());
            size_t xp = name.rfind("_X"), dp = name.find("_d", xp);
            if (xp == std::string::npos || dp == std::string::npos) continue;
            std::string nname = name.substr(0, xp) + "_X" + std::to_string(tx) + "Z" + std::to_string(tz) + name.substr(dp);
            // the file: the template's tables, its matrices replaced
            const Bytes &d = tf.data;
            fb::Table root = fb::Table::root(fb::Buf{d.data(), d.size()});
            fb::Table body = root.table(4);
            uint16_t fo = body.field_off(0), co = root.field_off(2);
            if (!body.ok || !fo || !co) continue;
            Bytes nd(d.begin(), d.end());
            while ((nd.size() + 4) % 16) nd.push_back(0);
            size_t at = nd.size();
            uint32_t nb = (uint32_t)(mats.size() * 4), cnt = (uint32_t)(mats.size() / 16);
            nd.resize(at + 4 + nb);
            std::memcpy(nd.data() + at, &nb, 4), std::memcpy(nd.data() + at + 4, mats.data(), nb);
            uint32_t rel = (uint32_t)(at - (body.pos + fo));
            std::memcpy(nd.data() + body.pos + fo, &rel, 4), std::memcpy(nd.data() + root.pos + co, &cnt, 4);
            // its listing: the chunk's .trtrr whose name starts the file's ("area00_0_0" + "_plants_...")
            std::string tpath;
            for (const TerrainChunk &ch : te.chunks()) {
                std::string bn = ch.base.substr(ch.base.rfind('/') + 1);
                if (name.compare(0, bn.size() + 1, bn + "_") == 0) tpath = ch.base + ".trtrr";
            }
            if (tpath.empty()) continue;
            if (!trtrr.count(tpath)) {
                int ti = g.find(fnv1a64(tpath));
                Bytes tb;
                std::string e2;
                if (ti < 0 || !g.read(g.files()[ti], tb, e2)) continue;
                trtrr[tpath] = std::move(tb);
            }
            Bytes &tb = trtrr[tpath];
            std::string model = lv.objects[by_file[tfi][0].obj].model;
            model = model.substr(model.rfind('/') + 1);
            fb::Table tr = fb::Table::root(fb::Buf{tb.data(), tb.size()});
            fb::Vec groups = tr.vec(4);
            size_t slot = 0;
            std::vector<std::string> names;
            for (uint32_t gi = 0; gi < groups.count && !slot; gi++) {
                fb::Table gt = groups.table(gi);
                if (std::string(gt.string(0)) != model || !gt.field_off(1)) continue;
                fb::Vec v = gt.vec(1);
                for (uint32_t k = 0; k < v.count; k++) names.emplace_back(v.string(k));
                slot = gt.pos + gt.field_off(1);
            }
            if (!slot) continue;
            names.push_back(nname);
            while (tb.size() % 4) tb.push_back(0);
            size_t vp = tb.size();
            tb.resize(vp + 4 + 4 * names.size());
            uint32_t nn = (uint32_t)names.size();
            std::memcpy(tb.data() + vp, &nn, 4);
            for (size_t k = 0; k < names.size(); k++) {
                while (tb.size() % 4) tb.push_back(0);
                size_t sp = tb.size();
                uint32_t len = (uint32_t)names[k].size(), off = (uint32_t)(sp - (vp + 4 + 4 * k));
                tb.resize(sp + 4 + len + 1, 0);
                std::memcpy(tb.data() + sp, &len, 4), std::memcpy(tb.data() + sp + 4, names[k].data(), len);
                std::memcpy(tb.data() + vp + 4 + 4 * k, &off, 4);
            }
            uint32_t vrel = (uint32_t)(vp - slot);
            std::memcpy(tb.data() + slot, &vrel, 4);
            {
                FoliageResult::PatchOp op;
                op.kind = 1, op.path = dir + nname, op.tmpl = tf.path, op.model = model, op.trtrr = tpath, op.mats = mats;
                int pfi = g.find(fnv1a64(tf.path));
                if (pfi >= 0) op.pack = g.container_path(g.files()[pfi].container);
                r.ops.push_back(std::move(op));
            }
            r.new_files.emplace_back(dir + nname, std::move(nd));
            if (r.sibling.empty()) r.sibling = tf.path;
            r.added_trees += (int)cnt, nadded++;
            if (o.verbose) log("  new %s%s: %u\n", dir.c_str(), nname.c_str(), cnt);
        }
        for (auto &[path, bytes] : trtrr) r.out.emplace_back(path, std::move(bytes));
        r.added += r.added_trees;
        log("%s: %d new files for the outskirts' tiles (%d trees)\n", area.c_str(), nadded, r.added_trees);
    }
    log("%s: %d trees added (%d tries; turned away: tile %d, ground %d, gap %d, props %d, not a forest %d, other ground %d)\n",
        area.c_str(), r.added, tried, why[0], why[1], why[2], why[3], why[4], why[5]);
    return true;
}

bool foliage_write_patch(const std::string &file, const std::vector<FoliageResult::PatchOp> &ops, std::string &err) {
    Bytes b;
    auto u8 = [&](uint8_t v) { b.push_back(v); };
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); };
    auto str = [&](const std::string &s) {
        uint16_t n = (uint16_t)s.size();
        b.push_back((uint8_t)n), b.push_back((uint8_t)(n >> 8));
        b.insert(b.end(), s.begin(), s.end());
    };
    b.insert(b.end(), {'L', 'F', 'T', '1'});
    u32((uint32_t)ops.size());
    for (const auto &op : ops) {
        if (op.pack.empty()) { err = op.path + ": its pack isn't known"; return false; }
        u8((uint8_t)op.kind), str(op.pack), str(op.path), str(op.tmpl), str(op.model), str(op.trtrr);
        u32((uint32_t)(op.mats.size() / 16));
        const uint8_t *m = (const uint8_t *)op.mats.data();
        b.insert(b.end(), m, m + op.mats.size() * 4);
    }
    if (!write_file(file, b.data(), b.size())) { err = "can't write " + file; return false; }
    return true;
}

}  // namespace ls
