#include "lightbake.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

#include "../../third_party/xatlas/xatlas.h"
#include "../core/json.h"
#include "../vfs/game.h"
#include "bc6h.h"
#include "texture.h"

namespace ls {
namespace {

struct V3 {
    float x = 0, y = 0, z = 0;
    V3() = default;
    V3(float a, float b, float c) : x(a), y(b), z(c) {}
    explicit V3(const float *p) : x(p[0]), y(p[1]), z(p[2]) {}
    V3 operator+(const V3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float s) const { return {x * s, y * s, z * s}; }
    V3 operator*(const V3 &o) const { return {x * o.x, y * o.y, z * o.z}; }
    V3 &operator+=(const V3 &o) { x += o.x, y += o.y, z += o.z; return *this; }
    float operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
};
inline float dot(const V3 &a, const V3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(const V3 &a, const V3 &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(const V3 &a) { return std::sqrt(dot(a, a)); }
inline V3 norm(const V3 &a) { float l = len(a); return l > 1e-20f ? a * (1 / l) : V3(0, 1, 0); }
inline V3 vmin(const V3 &a, const V3 &b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline V3 vmax(const V3 &a, const V3 &b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
inline float lum(const V3 &c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
inline void basis(const V3 &n, V3 &t, V3 &b) {  // (Duff et al.)
    float s = n.z >= 0 ? 1.0f : -1.0f, a = -1 / (s + n.z), c = n.x * n.y * a;
    t = {1 + s * n.x * n.x * a, s * c, -s * n.x};
    b = {c, s + n.y * n.y * a, -n.y};
}

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) { next(); }
    uint32_t next() {
        uint64_t old = s;
        s = old * 6364136223846793005ull + 1442695040888963407ull;
        uint32_t x = (uint32_t)(((old >> 18) ^ old) >> 27), r = (uint32_t)(old >> 59);
        return (x >> r) | (x << ((32 - r) & 31));
    }
    float f() { return (next() >> 8) * (1.0f / 16777216.0f); }
};

// ---- triangles and a BVH ----
struct Tri {
    V3 a, e1, e2, ng;  // (ng: unit geometric normal, from the winding)
    uint32_t prim;     // (scene prim; ~0u - k: occluder k)
    uint32_t face;     // the prim's triangle
    bool clear = false;  // (a see-through material - glTF alphaMode BLEND: casts no shadow, as VRAD's $translucent; rays still bounce off it)
};
struct Node {
    float lo[3], hi[3];
    uint32_t first;  // leaf: first triangle; inner: right child (left = this + 1)
    uint16_t count;  // leaf: > 0
    uint16_t axis;
};
struct Hit {
    float t = 1e30f, u = 0, v = 0;
    int tri = -1;
};

class Bvh {
public:
    std::vector<Tri> tris;
    std::vector<Node> nodes;
    void build() {
        std::vector<uint32_t> ids(tris.size());
        cent.resize(tris.size()), blo.resize(tris.size()), bhi.resize(tris.size());
        for (size_t i = 0; i < tris.size(); i++) {
            ids[i] = (uint32_t)i;
            const Tri &t = tris[i];
            V3 b = t.a + t.e1, c = t.a + t.e2;
            blo[i] = vmin(t.a, vmin(b, c)), bhi[i] = vmax(t.a, vmax(b, c));
            cent[i] = (blo[i] + bhi[i]) * 0.5f;
        }
        nodes.clear();
        nodes.reserve(tris.size() * 2);
        if (!tris.empty()) split(ids, 0, ids.size());
        std::vector<Tri> sorted(tris.size());
        for (size_t i = 0; i < ids.size(); i++) sorted[i] = tris[ids[i]];
        tris.swap(sorted);
        cent.clear(), blo.clear(), bhi.clear();
    }
    // closest hit
    bool hit(const V3 &o, const V3 &d, float tmax, Hit &h) const {
        if (nodes.empty()) return false;
        V3 inv(1 / (std::fabs(d.x) > 1e-12f ? d.x : 1e-12f), 1 / (std::fabs(d.y) > 1e-12f ? d.y : 1e-12f), 1 / (std::fabs(d.z) > 1e-12f ? d.z : 1e-12f));
        uint32_t stack[64];
        int sp = 0;
        uint32_t n = 0;
        h.t = tmax;
        bool any = false;
        for (;;) {
            const Node &nd = nodes[n];
            if (nd.count) {
                for (uint32_t i = nd.first; i < nd.first + nd.count; i++) any |= tri_hit(i, o, d, h);
                if (!sp) break;
                n = stack[--sp];
                continue;
            }
            uint32_t l = n + 1, r = nd.first;
            float tl = box(nodes[l], o, inv, h.t), tr = box(nodes[r], o, inv, h.t);
            if (tl > tr) std::swap(l, r), std::swap(tl, tr);
            if (tl == 1e30f) { if (!sp) break; n = stack[--sp]; continue; }
            if (tr != 1e30f) stack[sp++] = r;
            n = l;
        }
        return any;
    }
    // any hit before tmax
    bool occluded(const V3 &o, const V3 &d, float tmax) const {
        if (nodes.empty()) return false;
        V3 inv(1 / (std::fabs(d.x) > 1e-12f ? d.x : 1e-12f), 1 / (std::fabs(d.y) > 1e-12f ? d.y : 1e-12f), 1 / (std::fabs(d.z) > 1e-12f ? d.z : 1e-12f));
        uint32_t stack[64];
        int sp = 0;
        uint32_t n = 0;
        Hit h;
        h.t = tmax;
        for (;;) {
            const Node &nd = nodes[n];
            if (nd.count) {
                for (uint32_t i = nd.first; i < nd.first + nd.count; i++)
                    if (!tris[i].clear && tri_hit(i, o, d, h)) return true;
                if (!sp) break;
                n = stack[--sp];
                continue;
            }
            uint32_t l = n + 1, r = nd.first;
            float tl = box(nodes[l], o, inv, tmax), tr = box(nodes[r], o, inv, tmax);
            if (tl != 1e30f && tr != 1e30f) stack[sp++] = r, n = l;
            else if (tl != 1e30f) n = l;
            else if (tr != 1e30f) n = r;
            else { if (!sp) break; n = stack[--sp]; }
        }
        return false;
    }

private:
    std::vector<V3> cent, blo, bhi;
    static float box(const Node &b, const V3 &o, const V3 &inv, float tmax) {
        float t0 = 0, t1 = tmax;
        for (int k = 0; k < 3; k++) {
            float a = (b.lo[k] - o[k]) * inv[k], c = (b.hi[k] - o[k]) * inv[k];
            if (a > c) std::swap(a, c);
            t0 = std::max(t0, a), t1 = std::min(t1, c);
        }
        return t0 <= t1 ? t0 : 1e30f;
    }
    bool tri_hit(uint32_t i, const V3 &o, const V3 &d, Hit &h) const {
        const Tri &t = tris[i];
        V3 p = cross(d, t.e2);
        float det = dot(t.e1, p);
        if (std::fabs(det) < 1e-14f) return false;
        float id = 1 / det;
        V3 s = o - t.a;
        float u = dot(s, p) * id;
        if (u < 0 || u > 1) return false;
        V3 q = cross(s, t.e1);
        float v = dot(d, q) * id;
        if (v < 0 || u + v > 1) return false;
        float tt = dot(t.e2, q) * id;
        if (tt <= 0 || tt >= h.t) return false;
        h.t = tt, h.u = u, h.v = v, h.tri = (int)i;
        return true;
    }
    void split(std::vector<uint32_t> &ids, size_t b, size_t e) {
        size_t me = nodes.size();
        nodes.push_back({});
        V3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f), clo = lo, chi = hi;
        for (size_t i = b; i < e; i++) lo = vmin(lo, blo[ids[i]]), hi = vmax(hi, bhi[ids[i]]), clo = vmin(clo, cent[ids[i]]), chi = vmax(chi, cent[ids[i]]);
        for (int k = 0; k < 3; k++) nodes[me].lo[k] = lo[k], nodes[me].hi[k] = hi[k];
        size_t n = e - b;
        auto leaf = [&]() { nodes[me].first = (uint32_t)b, nodes[me].count = (uint16_t)n; };
        if (n <= 4) return leaf();
        // binned SAH over the widest centroid axis
        int axis = 0;
        V3 ext = chi - clo;
        if (ext.y > ext[axis]) axis = 1;
        if (ext.z > ext[axis]) axis = 2;
        if (ext[axis] < 1e-9f) {
            if (n <= 60000) return leaf();  // (all at one spot: can't be split)
        }
        const int NB = 16;
        size_t mid = b;
        if (ext[axis] >= 1e-9f) {
            struct Bin { V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f}; size_t n = 0; } bins[NB];
            float sc = NB / ext[axis];
            auto bin_of = [&](uint32_t id) { return std::min(NB - 1, (int)((cent[id][axis] - clo[axis]) * sc)); };
            for (size_t i = b; i < e; i++) {
                Bin &bn = bins[bin_of(ids[i])];
                bn.lo = vmin(bn.lo, blo[ids[i]]), bn.hi = vmax(bn.hi, bhi[ids[i]]), bn.n++;
            }
            auto area = [](const V3 &l, const V3 &h) { V3 d = h - l; return d.x < 0 ? 0.0f : 2 * (d.x * d.y + d.y * d.z + d.z * d.x); };
            float rcost[NB];
            V3 rl(1e30f, 1e30f, 1e30f), rh(-1e30f, -1e30f, -1e30f);
            size_t rn = 0;
            for (int k = NB - 1; k > 0; k--) {
                rl = vmin(rl, bins[k].lo), rh = vmax(rh, bins[k].hi), rn += bins[k].n;
                rcost[k] = area(rl, rh) * (float)rn;
            }
            V3 ll(1e30f, 1e30f, 1e30f), lh(-1e30f, -1e30f, -1e30f);
            size_t ln = 0;
            float best = 1e30f;
            int bk = -1;
            for (int k = 0; k < NB - 1; k++) {
                ll = vmin(ll, bins[k].lo), lh = vmax(lh, bins[k].hi), ln += bins[k].n;
                float c = area(ll, lh) * (float)ln + rcost[k + 1];
                if (ln && ln < n && c < best) best = c, bk = k;
            }
            if (bk >= 0) mid = (size_t)(std::partition(ids.begin() + (long)b, ids.begin() + (long)e, [&](uint32_t id) { return bin_of(id) <= bk; }) - ids.begin());
        }
        if (mid == b || mid == e) {  // (median split)
            mid = b + n / 2;
            std::nth_element(ids.begin() + (long)b, ids.begin() + (long)mid, ids.begin() + (long)e, [&](uint32_t x, uint32_t y) { return cent[x][axis] < cent[y][axis]; });
        }
        nodes[me].axis = (uint16_t)axis;
        split(ids, b, mid);
        nodes[me].first = (uint32_t)nodes.size();
        split(ids, mid, e);
    }
};

// ---- materials: a base colour (picture or factor) and emission ----
struct Mat {
    V3 base{0.6f, 0.6f, 0.6f}, emit;
    bool clear = false;   // (alphaMode BLEND: glass - lets the light through)
    std::vector<V3> img;  // linear, small
    uint32_t w = 0, h = 0;
    V3 at(float u, float v) const {
        if (img.empty()) return base;
        u -= std::floor(u), v -= std::floor(v);
        uint32_t x = std::min(w - 1, (uint32_t)(u * w)), y = std::min(h - 1, (uint32_t)(v * h));
        return img[(size_t)y * w + x] * base;
    }
};
inline float srgb_lin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

template <class F> void parallel(int threads, size_t n, F fn) {
    std::atomic<size_t> next{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < threads; t++)
        ts.emplace_back([&]() {
            for (;;) {
                size_t i = next.fetch_add(1);
                if (i >= n) break;
                fn(i);
            }
        });
    for (auto &t : ts) t.join();
}

}  // namespace

bool light_bake(ImportScene &sc, const std::function<bool(const std::string &)> &lightmapped, const std::vector<BakeOccluder> &occ,
                const BakeSettings &s, BakeOutput &out, std::string &err, const std::function<void(const std::string &, float)> &progress) {
    std::mutex say_mu;
    auto say = [&](const std::string &st, float f) {
        if (!progress) return;
        std::lock_guard<std::mutex> lk(say_mu);
        progress(st, f);
    };
    out = BakeOutput();
    int threads = s.threads > 0 ? s.threads : (int)std::max(1u, std::thread::hardware_concurrency());
    // ---- 1. the atlas
    std::vector<size_t> lm;  // (lightmapped prims)
    for (size_t i = 0; i < sc.prims.size(); i++)
        if (lightmapped(sc.prims[i].material) && sc.prims[i].idx.size() >= 3) lm.push_back(i);
    if (lm.empty()) { err = "nothing to bake: no material takes a light map"; return false; }
    say("atlas", 0);
    xatlas::Atlas *atlas = xatlas::Create();
    // (parts: each prim's faces, split by the focus box - faces outside it get fewer texels: their positions scaled down
    // for the charts, which xatlas packs by size)
    struct Part { size_t prim; float scale; std::vector<uint32_t> verts, idx; std::vector<float> pos; };
    std::vector<Part> parts;
    for (size_t i : lm) {
        const ImportPrim &p = sc.prims[i];
        for (int side = 0; side < 2; side++) {
            Part pt;
            pt.prim = i, pt.scale = side ? s.outside : 1;
            std::vector<uint32_t> local(p.verts(), ~0u);
            for (size_t f = 0; f + 2 < p.idx.size(); f += 3) {
                bool in = true;
                if (s.focus) {
                    float c[3] = {0, 0, 0};
                    for (int k = 0; k < 3; k++)
                        for (int a = 0; a < 3; a++) c[a] += p.pos[p.idx[f + k] * 3 + a] / 3;
                    for (int a = 0; a < 3; a++) in &= c[a] >= s.focus_lo[a] && c[a] <= s.focus_hi[a];
                }
                if (in != (side == 0)) continue;
                for (int k = 0; k < 3; k++) {
                    uint32_t v = p.idx[f + k];
                    if (local[v] == ~0u) {
                        local[v] = (uint32_t)pt.verts.size(), pt.verts.push_back(v);
                        for (int a = 0; a < 3; a++) pt.pos.push_back(p.pos[v * 3 + a] * pt.scale);
                    }
                    pt.idx.push_back(local[v]);
                }
            }
            if (!pt.idx.empty()) parts.push_back(std::move(pt));
        }
    }
    for (const Part &pt : parts) {
        const ImportPrim &p = sc.prims[pt.prim];
        std::vector<float> nrm;
        if (p.nrm.size() == p.pos.size())
            for (uint32_t v : pt.verts) nrm.insert(nrm.end(), &p.nrm[v * 3], &p.nrm[v * 3] + 3);
        xatlas::MeshDecl md;
        md.vertexPositionData = pt.pos.data(), md.vertexPositionStride = 12, md.vertexCount = (uint32_t)pt.verts.size();
        if (!nrm.empty()) md.vertexNormalData = nrm.data(), md.vertexNormalStride = 12;
        md.indexData = pt.idx.data(), md.indexCount = (uint32_t)pt.idx.size(), md.indexFormat = xatlas::IndexFormat::UInt32;
        xatlas::AddMeshError e = xatlas::AddMesh(atlas, md, (uint32_t)parts.size());
        if (e != xatlas::AddMeshError::Success) {
            xatlas::Destroy(atlas);
            err = "light map uvs: " + p.material + ": " + xatlas::StringForEnum(e);
            return false;
        }
    }
    xatlas::ChartOptions co;
    co.maxIterations = 2;
    xatlas::ComputeCharts(atlas, co);
    xatlas::PackOptions po;
    po.padding = 2, po.bilinear = true, po.blockAlign = true, po.texelsPerUnit = s.density;
    // (a chart longer than half the atlas is scaled down to that, not the whole map's density: one long strip of a converted
    // map's cliffs - 5 km of charts unrolled - took gm_blighthouse from 8 texels a metre to 0.8)
    po.maxChartSize = (uint32_t)s.max_size / 2;
    float density = s.density;
    for (int tries = 0; tries < 8; tries++) {
        po.texelsPerUnit = density;
        xatlas::PackCharts(atlas, po);
        uint32_t big = std::max(atlas->width, atlas->height);
        if (big <= (uint32_t)s.max_size && atlas->atlasCount <= 1) break;
        density *= 0.97f * (float)s.max_size / (float)big;
    }
    uint32_t W = (atlas->width + 3) & ~3u, H = (atlas->height + 3) & ~3u;
    if (!W || !H || std::max(W, H) > (uint32_t)s.max_size + 4) {
        xatlas::Destroy(atlas);
        err = "light map uvs: the atlas doesn't fit " + std::to_string(s.max_size) + " texels (lower the density)";
        return false;
    }
    out.w = W, out.h = H;
    char lb[256];
    std::snprintf(lb, sizeof lb, "light map %ux%u, %u charts, %.1f texels per metre, %.0f%% used\n", W, H, atlas->chartCount, density,
                  atlas->utilization ? 100.0 * atlas->utilization[0] : 0.0);
    out.log += lb;
    // the prims rebuilt: vertices split along the charts' seams, uv1 = the atlas
    for (size_t i : lm) {
        ImportPrim &p = sc.prims[i];
        ImportPrim q;
        q.mesh = p.mesh, q.material = p.material, q.skin_joints = p.skin_joints;
        for (size_t k = 0; k < parts.size(); k++) {
            if (parts[k].prim != i) continue;
            const xatlas::Mesh &m = atlas->meshes[k];
            uint32_t base = (uint32_t)q.verts();
            for (uint32_t v = 0; v < m.vertexCount; v++) {
                uint32_t o = parts[k].verts[m.vertexArray[v].xref];
                auto put = [&](const std::vector<float> &src, std::vector<float> &dst, size_t comps) {
                    if (src.size() == p.verts() * comps) dst.insert(dst.end(), &src[o * comps], &src[o * comps] + comps);
                };
                put(p.pos, q.pos, 3), put(p.nrm, q.nrm, 3), put(p.uv0, q.uv0, 2), put(p.col, q.col, 4), put(p.weights, q.weights, 4);
                if (p.joints.size() == p.verts() * 4) q.joints.insert(q.joints.end(), &p.joints[o * 4], &p.joints[o * 4] + 4);
                q.uv1.push_back(m.vertexArray[v].uv[0] / (float)W), q.uv1.push_back(m.vertexArray[v].uv[1] / (float)H);
            }
            for (uint32_t x = 0; x < m.indexCount; x++) q.idx.push_back(base + m.indexArray[x]);
        }
        p = std::move(q);
    }
    xatlas::Destroy(atlas);

    // ---- 2. the scene: materials, triangles, BVH
    say("scene", 0);
    std::map<std::string, int> mat_of;
    std::vector<Mat> mats;
    for (const ImportPrim &p : sc.prims) {
        if (mat_of.count(p.material)) continue;
        Mat mt;
        for (const auto &ml : sc.rig.material_light)
            if (ml.name == p.material) {
                mt.base = V3(ml.base[0], ml.base[1], ml.base[2]);
                mt.emit = V3(ml.emissive) * s.emissive;
                mt.clear = ml.alpha == 2 && s.clear_blend;
            }
        if (p.material.rfind("lz_beam", 0) == 0) mt.clear = true;  // (Studio's light beams: glowing see-through cones cast no baked shadow)
        auto em = s.emissive_materials.find(p.material);
        if (em != s.emissive_materials.end()) mt.emit = V3(em->second[0], em->second[1], em->second[2]);
        for (const auto &[n, im] : sc.rig.material_image)
            if (n == p.material && im >= 0 && im < (int)sc.rig.images.size()) {
                std::vector<uint8_t> px;
                uint32_t w, h;
                std::string e2;
                if (!png_read(sc.rig.images[(size_t)im].data, px, w, h, e2)) break;
                uint32_t step = 1;  // (at most ~256 px: only the colour matters)
                while (w / step > 256 || h / step > 256) step *= 2;
                mt.w = std::max(1u, w / step), mt.h = std::max(1u, h / step);
                mt.img.assign((size_t)mt.w * mt.h, V3());
                for (uint32_t y = 0; y < mt.h; y++)
                    for (uint32_t x = 0; x < mt.w; x++) {
                        V3 acc;
                        for (uint32_t yy = 0; yy < step; yy++)
                            for (uint32_t xx = 0; xx < step; xx++) {
                                const uint8_t *c = &px[(((size_t)(y * step + yy)) * w + x * step + xx) * 4];
                                acc += V3(srgb_lin(c[0] / 255.f), srgb_lin(c[1] / 255.f), srgb_lin(c[2] / 255.f));
                            }
                        mt.img[(size_t)y * mt.w + x] = acc * (1.0f / (float)(step * step));
                    }
                break;
            }
        mat_of[p.material] = (int)mats.size();
        mats.push_back(std::move(mt));
    }
    Bvh bvh;
    std::vector<int> prim_mat(sc.prims.size());
    std::vector<char> prim_lm(sc.prims.size(), 0);
    for (size_t k : lm) prim_lm[k] = 1;
    double scene_area = 0;
    V3 slo(1e30f, 1e30f, 1e30f), shi(-1e30f, -1e30f, -1e30f);
    for (size_t pi = 0; pi < sc.prims.size(); pi++) {
        const ImportPrim &p = sc.prims[pi];
        prim_mat[pi] = mat_of[p.material];
        for (size_t f = 0; f + 2 < p.idx.size(); f += 3) {
            V3 a(&p.pos[p.idx[f] * 3]), b(&p.pos[p.idx[f + 1] * 3]), c(&p.pos[p.idx[f + 2] * 3]);
            V3 n = cross(b - a, c - a);
            float l = len(n);
            if (l < 1e-12f) continue;
            bvh.tris.push_back({a, b - a, c - a, n * (1 / l), (uint32_t)pi, (uint32_t)(f / 3), mats[(size_t)prim_mat[pi]].clear});
            scene_area += l / 2;
            slo = vmin(slo, vmin(a, vmin(b, c))), shi = vmax(shi, vmax(a, vmax(b, c)));
        }
    }
    for (size_t k = 0; k < occ.size(); k++)
        for (size_t f = 0; f + 2 < occ[k].idx.size(); f += 3) {
            V3 a(&occ[k].pos[occ[k].idx[f] * 3]), b(&occ[k].pos[occ[k].idx[f + 1] * 3]), c(&occ[k].pos[occ[k].idx[f + 2] * 3]);
            V3 n = cross(b - a, c - a);
            float l = len(n);
            if (l < 1e-12f) continue;
            bvh.tris.push_back({a, b - a, c - a, n * (1 / l), ~(uint32_t)k, (uint32_t)(f / 3)});
        }
    // emissive triangles (sampled as area lights)
    struct Emit { V3 a, e1, e2, n, le; float area; };
    std::vector<Emit> emit;
    std::vector<float> emit_cdf;
    float emit_total = 0;
    for (const Tri &t : bvh.tris) {
        if (t.prim >= sc.prims.size()) continue;
        const Mat &mt = mats[(size_t)prim_mat[t.prim]];
        if (lum(mt.emit) <= 0) continue;
        float area = len(cross(t.e1, t.e2)) / 2;
        emit.push_back({t.a, t.e1, t.e2, t.ng, mt.emit, area});
        emit_total += area * lum(mt.emit);
        emit_cdf.push_back(emit_total);
    }
    bvh.build();
    float scale = std::max(1.0f, len(shi - slo));
    float eps = 2e-4f * scale;
    std::snprintf(lb, sizeof lb, "scene: %zu triangles (%zu prims, %zu props), %.0f m2, %zu emissive triangles, %zu lights, %d threads\n",
                  bvh.tris.size(), sc.prims.size(), occ.size(), scene_area, emit.size(), s.lights.size(), threads);
    out.log += lb;

    // ---- 3. the texels: where each lies on the room (rasterized in the atlas)
    say("texels", 0);
    const size_t NT = (size_t)W * H;
    struct Texel { V3 p, n, ng; float ws = 0, d = 1e30f; uint32_t prim = 0, face = 0; };
    std::vector<Texel> tx(NT);
    for (size_t k : lm) {
        const ImportPrim &p = sc.prims[k];
        bool has_n = p.nrm.size() == p.pos.size();
        for (size_t f = 0; f + 2 < p.idx.size(); f += 3) {
            uint32_t i0 = p.idx[f], i1 = p.idx[f + 1], i2 = p.idx[f + 2];
            V3 P[3] = {V3(&p.pos[i0 * 3]), V3(&p.pos[i1 * 3]), V3(&p.pos[i2 * 3])};
            V3 N[3];
            float U[3], Vv[3];
            uint32_t ii[3] = {i0, i1, i2};
            for (int c = 0; c < 3; c++) U[c] = p.uv1[ii[c] * 2] * W, Vv[c] = p.uv1[ii[c] * 2 + 1] * H, N[c] = has_n ? V3(&p.nrm[ii[c] * 3]) : V3();
            V3 ng = cross(P[1] - P[0], P[2] - P[0]);
            float wa = len(ng) / 2;
            if (wa < 1e-14f) continue;
            ng = ng * (1 / (2 * wa));
            float ta = std::fabs((U[1] - U[0]) * (Vv[2] - Vv[0]) - (U[2] - U[0]) * (Vv[1] - Vv[0])) / 2;
            float ws = ta > 1e-12f ? std::sqrt(wa / ta) : 0.01f;  // (metres per texel)
            float den = (Vv[1] - Vv[2]) * (U[0] - U[2]) + (U[2] - U[1]) * (Vv[0] - Vv[2]);
            if (std::fabs(den) < 1e-12f) continue;
            int x0 = std::max(0, (int)std::floor(std::min({U[0], U[1], U[2]})) - 1), x1 = std::min((int)W - 1, (int)std::ceil(std::max({U[0], U[1], U[2]})) + 1);
            int y0 = std::max(0, (int)std::floor(std::min({Vv[0], Vv[1], Vv[2]})) - 1), y1 = std::min((int)H - 1, (int)std::ceil(std::max({Vv[0], Vv[1], Vv[2]})) + 1);
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    float cx = x + 0.5f, cy = y + 0.5f;
                    float a = ((Vv[1] - Vv[2]) * (cx - U[2]) + (U[2] - U[1]) * (cy - Vv[2])) / den;
                    float b = ((Vv[2] - Vv[0]) * (cx - U[2]) + (U[0] - U[2]) * (cy - Vv[2])) / den;
                    float c = 1 - a - b;
                    float d = 0;
                    if (a < 0 || b < 0 || c < 0) {  // (outside: the nearest point of the triangle, if it's within the texel)
                        a = std::max(a, 0.0f), b = std::max(b, 0.0f), c = std::max(c, 0.0f);
                        float sum = a + b + c;
                        a /= sum, b /= sum, c /= sum;
                        float qx = a * U[0] + b * U[1] + c * U[2], qy = a * Vv[0] + b * Vv[1] + c * Vv[2];
                        d = std::max(std::fabs(qx - cx), std::fabs(qy - cy));
                        if (d > 0.5f) continue;
                        d += 0.01f;
                    }
                    Texel &t = tx[(size_t)y * W + x];
                    if (d >= t.d) continue;
                    t.d = d, t.p = P[0] * a + P[1] * b + P[2] * c, t.ng = ng, t.ws = ws, t.prim = (uint32_t)k, t.face = (uint32_t)(f / 3);
                    V3 n = has_n ? N[0] * a + N[1] * b + N[2] * c : ng;
                    t.n = dot(n, n) > 1e-12f ? norm(n) : ng;
                    if (dot(t.n, ng) < 0.05f) t.n = ng;  // (normals pointing away from their face: the face's own)
                }
        }
    }
    // texels inside geometry: short rays along the surface hitting a back face move the texel out in front of it
    std::vector<char> valid(NT, 0);
    std::atomic<size_t> moved{0};
    parallel(threads, H, [&](size_t y) {
        for (uint32_t x = 0; x < W; x++) {
            Texel &t = tx[y * W + x];
            if (t.d > 1e29f) continue;
            valid[y * W + x] = 1;
            V3 tg, bt;
            basis(t.ng, tg, bt);
            V3 o = t.p + t.ng * eps;
            float reach = std::max(t.ws * 0.75f, eps * 4);
            for (V3 d : {tg, tg * -1, bt, bt * -1, norm(tg + bt), norm(tg - bt), norm(bt - tg), norm((tg + bt) * -1)}) {
                Hit h;
                if (bvh.hit(o, d, reach, h) && dot(bvh.tris[(size_t)h.tri].ng, d) > 0) {
                    t.p = o + d * (h.t + eps * 2);
                    moved++;
                    break;
                }
            }
        }
    });
    size_t nvalid = 0;
    for (char v : valid) nvalid += v;
    std::snprintf(lb, sizeof lb, "texels: %zu on the room (%.0f%%), %zu moved out of walls\n", nvalid, 100.0 * nvalid / NT, moved.load());
    out.log += lb;

    // ---- 4. direct light
    auto direct = [&](const V3 &p, const V3 &n, const V3 &ng, Rng &r, int ns, bool emissive) {
        V3 sum;
        V3 o = p + ng * eps;
        for (const BakeLight &L : s.lights) {
            if (emissive) break;
            V3 col = V3(L.color) * L.intensity, acc;
            for (int k = 0; k < ns; k++) {
                float u1 = (k + r.f()) / ns, u2 = r.f();
                if (L.type == BakeLight::Sun) {
                    V3 d = norm(V3(L.dir) * -1), t, b;
                    basis(d, t, b);
                    float ang = L.radius * 3.14159265f / 180 * std::sqrt(u1), ph = 6.2831853f * u2;
                    V3 w = norm(d + t * (std::tan(ang) * std::cos(ph)) + b * (std::tan(ang) * std::sin(ph)));
                    float c = dot(n, w);
                    if (c <= 0 || dot(ng, w) <= 0) continue;
                    if (!bvh.occluded(o, w, 1e30f)) acc += col * c;
                    continue;
                }
                // point / spot: shaded from the light's middle (smooth); its size only softens the shadow - shadow rays to
                // points of a disc facing the texel, the fraction that gets through
                V3 dv = V3(L.pos) - o;
                float d2 = dot(dv, dv), d = std::sqrt(d2);
                if (d < 1e-6f) break;
                V3 w = dv * (1 / d);
                float c = dot(n, w);
                if (c <= 0 || dot(ng, w) <= -0.2f) break;
                float den = L.atten[0] + L.atten[1] * d + L.atten[2] * d2;
                float att = 1 / std::max(den, L.atten[2] * L.radius * L.radius + 1e-4f);
                if (L.range > 0) {
                    float f = d / L.range;
                    if (f >= 1) break;
                    float g = 1 - f * f * f * f;
                    att *= g * g;
                }
                if (L.type == BakeLight::Spot) {
                    float ca = dot(w * -1, norm(V3(L.dir))), co = std::cos(L.cone * 3.14159265f / 180), ci = std::cos(std::min(L.cone_inner, L.cone) * 3.14159265f / 180);
                    if (ca <= co) break;
                    float t = ci > co ? std::min(1.0f, (ca - co) / (ci - co)) : 1;
                    att *= t * t * (3 - 2 * t);
                }
                V3 t1, t2;
                basis(w, t1, t2);
                int vis = 0;
                for (int q = 0; q < ns; q++) {
                    float a1 = (q + r.f()) / ns, a2 = r.f(), rr = L.radius * std::sqrt(a1), ph = 6.2831853f * a2;
                    V3 to = dv + t1 * (rr * std::cos(ph)) + t2 * (rr * std::sin(ph));
                    float dl = len(to);
                    V3 wq = to * (1 / dl);
                    if (dot(ng, wq) <= 0) continue;
                    if (!bvh.occluded(o, wq, dl - eps)) vis++;
                }
                acc += col * (c * att / 3.14159265f * (float)vis);
                break;
            }
            sum += acc * (1.0f / ns);
        }
        if (emissive && !emit.empty()) {  // (emissive surfaces: points picked by power)
            V3 acc;
            int ne = std::max(4, ns);
            for (int k = 0; k < ne; k++) {
                float x = (k + r.f()) / ne * emit_total;
                size_t i = (size_t)(std::lower_bound(emit_cdf.begin(), emit_cdf.end(), x) - emit_cdf.begin());
                if (i >= emit.size()) i = emit.size() - 1;
                const Emit &e = emit[i];
                float a = r.f(), b = r.f();
                if (a + b > 1) a = 1 - a, b = 1 - b;
                V3 q = e.a + e.e1 * a + e.e2 * b, dv = q - o;
                float d2 = dot(dv, dv), d = std::sqrt(d2);
                if (d < 1e-5f) continue;
                V3 w = dv * (1 / d);
                float cr = dot(n, w), cl = -dot(e.n, w);
                if (cr <= 0 || cl <= 0 || dot(ng, w) <= 0) continue;
                float pdf = lum(e.le) / emit_total;  // (per area: x 1/area, which the area cancels)
                d2 = std::max(d2, 0.25f * e.area);
                if (bvh.occluded(o, w, d - 2 * eps)) continue;
                acc += e.le * (cr * cl / d2 / pdf / 3.14159265f);
            }
            sum += acc * (1.0f / ne);
        }
        return sum * s.exposure;
    };
    std::vector<V3> dir(NT), ind(NT), cur(NT);
    std::vector<V3> emi(NT);
    std::vector<float> ao(NT, 1);  // (how open each texel is within a metre: the denoiser keeps contact shadows by it)
    std::atomic<size_t> rows{0};
    say("direct", 0);
    parallel(threads, H, [&](size_t y) {
        for (uint32_t x = 0; x < W; x++) {
            size_t i = y * W + x;
            if (!valid[i]) continue;
            Rng r(i * 7919 + 17);
            dir[i] = direct(tx[i].p, tx[i].n, tx[i].ng, r, s.light_samples, false);
            if (!emit.empty()) emi[i] = direct(tx[i].p, tx[i].n, tx[i].ng, r, s.light_samples * 4, true);
        }
        say("direct", (float)(++rows) / H);
    });
    std::vector<V3> lights_only = dir;  // (layer 1)
    for (size_t i = 0; i < NT; i++) dir[i] += emi[i];  // (emissive light: noisy until the first bounce has the occlusion to denoise it by)

    // ---- 5. bounces: each texel gathers the light the surfaces it sees reflect (the previous pass), the sky past them
    auto lookup = [&](const std::vector<V3> &img, float u, float v) {  // (bilinear, valid texels only)
        float fx = u * W - 0.5f, fy = v * H - 0.5f;
        int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
        float ax = fx - x0, ay = fy - y0;
        V3 acc;
        float wsum = 0;
        for (int k = 0; k < 4; k++) {
            int x = x0 + (k & 1), y = y0 + (k >> 1);
            if (x < 0 || y < 0 || x >= (int)W || y >= (int)H) continue;
            size_t i = (size_t)y * W + x;
            if (!valid[i]) continue;
            float w = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
            acc += img[i] * w, wsum += w;
        }
        return wsum > 1e-6f ? acc * (1 / wsum) : V3();
    };
    auto dilate = [&](std::vector<V3> &img, std::vector<char> ok, int passes) {
        std::vector<char> next = ok;
        for (int it = 0; it < passes; it++) {
            bool any = false;
            for (uint32_t y = 0; y < H; y++)
                for (uint32_t x = 0; x < W; x++) {
                    size_t i = (size_t)y * W + x;
                    if (ok[i]) continue;
                    V3 acc;
                    int n = 0;
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++) {
                            int xx = (int)x + dx, yy = (int)y + dy;
                            if (xx < 0 || yy < 0 || xx >= (int)W || yy >= (int)H || !ok[(size_t)yy * W + xx]) continue;
                            acc += img[(size_t)yy * W + xx], n++;
                        }
                    if (n) img[i] = acc * (1.0f / n), next[i] = 1, any = true;
                }
            ok = next;
            if (!any) break;
        }
    };
    // an edge-stopping filter (a-trous, 3 rounds): neighbours on the same surface (normal, position) averaged
    auto denoise = [&](std::vector<V3> &img, int max_step) {
        std::vector<V3> tmp(NT);
        const float k5[5] = {1 / 16.f, 1 / 4.f, 3 / 8.f, 1 / 4.f, 1 / 16.f};
        for (int step : {1, 2, 4}) {
            if (step > max_step) break;
            parallel(threads, H, [&](size_t y) {
                for (uint32_t x = 0; x < W; x++) {
                    size_t i = y * W + x;
                    if (!valid[i]) { tmp[i] = img[i]; continue; }
                    const Texel &c = tx[i];
                    V3 acc;
                    float wsum = 0;
                    float sig = std::max(c.ws, 1e-4f) * 2.5f * step;
                    for (int dy = -2; dy <= 2; dy++)
                        for (int dx = -2; dx <= 2; dx++) {
                            int xx = (int)x + dx * step, yy = (int)y + dy * step;
                            if (xx < 0 || yy < 0 || xx >= (int)W || yy >= (int)H) continue;
                            size_t j = (size_t)yy * W + xx;
                            if (!valid[j]) continue;
                            const Texel &q = tx[j];
                            float nd = std::max(0.0f, dot(c.n, q.n));
                            nd *= nd, nd *= nd, nd *= nd, nd *= nd;  // (^16)
                            V3 pd = q.p - c.p;
                            float da = (ao[i] - ao[j]) / 0.06f;
                            float w = k5[dx + 2] * k5[dy + 2] * nd * std::exp(-dot(pd, pd) / (2 * sig * sig) - 0.5f * da * da);
                            acc += img[j] * w, wsum += w;
                        }
                    tmp[i] = wsum > 1e-12f ? acc * (1 / wsum) : img[i];
                }
            });
            img.swap(tmp);
        }
    };
    V3 sky(s.sky);
    sky = sky * s.exposure;
    std::atomic<size_t> inside{0};
    std::vector<char> leak(NT, 0);
    for (int bounce = 0; bounce < s.bounces; bounce++) {
        for (size_t i = 0; i < NT; i++) cur[i] = dir[i] + ind[i];
        dilate(cur, valid, 4);
        // what the props reflect: the room's mean light on them (they have no map)
        V3 mean;
        size_t nm = 0;
        for (size_t i = 0; i < NT; i++) if (valid[i]) mean += cur[i], nm++;
        if (nm) mean = mean * (1.0f / nm);
        std::vector<V3> next(NT);
        rows = 0;
        int ns = std::max(1, s.samples);
        parallel(threads, H, [&](size_t y) {
            for (uint32_t x = 0; x < W; x++) {
                size_t i = y * W + x;
                if (!valid[i]) continue;
                const Texel &t = tx[i];
                Rng r(i * 2654435761ull + (uint64_t)bounce * 97 + 1);
                V3 tg, bt;
                basis(t.n, tg, bt);
                V3 o = t.p + t.ng * eps, acc;
                int back = 0;
                float open = 0;
                int side = (int)std::ceil(std::sqrt((float)ns));  // (stratified: a jittered grid)
                for (int k = 0; k < ns; k++) {
                    float u1 = ((k % side) + r.f()) / side, u2 = (((k / side) % side) + r.f()) / side;
                    float rr = std::sqrt(u1), ph = 6.2831853f * u2;
                    V3 d = norm(tg * (rr * std::cos(ph)) + bt * (rr * std::sin(ph)) + t.n * std::sqrt(std::max(0.0f, 1 - u1)));
                    if (dot(d, t.ng) <= 0) d = d - t.ng * (2 * dot(d, t.ng));
                    Hit h;
                    if (!bvh.hit(o, d, 1e30f, h)) { acc += sky; open += 1; continue; }
                    open += std::min(h.t, 1.0f);
                    const Tri &ht = bvh.tris[(size_t)h.tri];
                    if (dot(ht.ng, d) > 0) {  // (a back face: inside something, or a one-sided wall seen from behind)
                        back++;
                        continue;
                    }
                    if (ht.prim >= sc.prims.size()) {
                        const BakeOccluder &oc = occ[~ht.prim];
                        acc += V3(oc.albedo) * mean * s.albedo_scale;
                        continue;
                    }
                    const ImportPrim &hp = sc.prims[ht.prim];
                    const uint32_t *fi = &hp.idx[(size_t)ht.face * 3];
                    float w0 = 1 - h.u - h.v;
                    V3 alb;
                    const Mat &mt = mats[(size_t)prim_mat[ht.prim]];
                    if (hp.uv0.size() == hp.pos.size() / 3 * 2) {
                        float u = hp.uv0[fi[0] * 2] * w0 + hp.uv0[fi[1] * 2] * h.u + hp.uv0[fi[2] * 2] * h.v;
                        float v = hp.uv0[fi[0] * 2 + 1] * w0 + hp.uv0[fi[1] * 2 + 1] * h.u + hp.uv0[fi[2] * 2 + 1] * h.v;
                        alb = mt.at(u, v);
                    } else alb = mt.base;
                    alb = vmin(alb * s.albedo_scale, V3(0.95f, 0.95f, 0.95f));
                    if (!prim_lm[ht.prim]) { acc += alb * mean; continue; }
                    float u = hp.uv1[fi[0] * 2] * w0 + hp.uv1[fi[1] * 2] * h.u + hp.uv1[fi[2] * 2] * h.v;
                    float v = hp.uv1[fi[0] * 2 + 1] * w0 + hp.uv1[fi[1] * 2 + 1] * h.u + hp.uv1[fi[2] * 2 + 1] * h.v;
                    acc += alb * lookup(cur, u, v);
                }
                if (bounce == 0 && back * 10 > ns * 4) leak[i] = 1, inside++;  // (sees mostly back faces: inside geometry)
                if (bounce == 0) ao[i] = open / ns;
                next[i] = acc * (1.0f / ns);
            }
            say("bounce " + std::to_string(bounce + 1), (float)(++rows) / H);
        });
        if (s.denoise) denoise(next, 4);
        ind.swap(next);
        if (bounce == 0) {
            for (size_t i = 0; i < NT; i++) if (leak[i]) valid[i] = 0;  // (dropped: filled from their neighbours)
            if (s.denoise) {  // (now the occlusion is known: emissive light smoothed, soft shadows' penumbrae a little)
                if (!emit.empty()) denoise(emi, 4);
                denoise(lights_only, 2);
                for (size_t i = 0; i < NT; i++) dir[i] = lights_only[i] + emi[i];
            }
        }
    }
    if (s.bounces == 0 && s.denoise) {
        if (!emit.empty()) denoise(emi, 4);
        denoise(lights_only, 2);
        for (size_t i = 0; i < NT; i++) dir[i] = lights_only[i] + emi[i];
    }
    if (s.bounces > 0) {
        std::snprintf(lb, sizeof lb, "%zu texels inside geometry dropped; %d bounces of %d rays\n", inside.load(), s.bounces, s.samples);
        out.log += lb;
    }
    // ---- 6. the maps: dilated over the whole atlas (BC6H blocks and filtering see no black)
    for (size_t i = 0; i < NT; i++) cur[i] = dir[i] + ind[i];
    std::vector<V3> d1 = lights_only;
    float floor_median = 0;
    {  // the floors' light (texels facing up): what the exposure is judged by, and "auto" sets it
        std::vector<float> fl;
        for (size_t i = 0; i < NT; i++)
            if (valid[i] && tx[i].n[1] > 0.7f) fl.push_back(lum(cur[i]));
        if (!fl.empty()) {
            std::sort(fl.begin(), fl.end());
            auto pc = [&](float q) { return fl[std::min(fl.size() - 1, (size_t)(q * (float)fl.size()))]; };
            float k = 1;
            floor_median = pc(0.5f);
            if (s.auto_exposure && pc(0.5f) > 1e-6f) {
                k = s.exposure_target / pc(0.5f);
                floor_median *= k;
                for (size_t i = 0; i < NT; i++) cur[i] = cur[i] * k, d1[i] = d1[i] * k;
            }
            std::snprintf(lb, sizeof lb, "floors (%zu texels facing up): light p10 %.3f, median %.3f, p90 %.3f%s\n", fl.size(), pc(0.1f) * k,
                          pc(0.5f) * k, pc(0.9f) * k, s.auto_exposure ? (" (auto exposure x" + std::to_string(k * s.exposure) + ")").c_str() : "");
            out.log += lb;
        }
    }
    dilate(cur, valid, 64), dilate(d1, valid, 64);
    out.l0.resize(NT * 3), out.l1.resize(NT * 3);
    double mean[3] = {0, 0, 0};
    float mx = 0;
    for (size_t i = 0; i < NT; i++) {
        for (int c = 0; c < 3; c++) {
            float v = std::max(0.0f, cur[i][c]);
            out.l0[i * 3 + c] = std::isfinite(v) ? v : 0;
            out.l1[i * 3 + c] = std::max(0.0f, d1[i][c]) * s.layer1;
            if (valid[i]) mean[c] += v;
        }
        if (valid[i]) mx = std::max(mx, lum(cur[i]));
    }
    out.valid.assign(valid.begin(), valid.end());
    // the probe: irradiance (/ pi) at the room's middle for every direction of a cube, from the finished light map
    if (s.probe) {
        const int PS = 64;
        V3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
        for (size_t k : lm)
            for (size_t v = 0; v + 2 < sc.prims[k].pos.size(); v += 3) lo = vmin(lo, V3(&sc.prims[k].pos[v])), hi = vmax(hi, V3(&sc.prims[k].pos[v]));
        V3 c = (lo + hi) * 0.5f;
        if (s.focus) c = (V3(s.focus_lo) + V3(s.focus_hi)) * 0.5f;
        {  // (1.2 m over the floor under the middle)
            Hit h;
            if (bvh.hit(c, V3(0, -1, 0), 1e30f, h)) c = c + V3(0, -1, 0) * h.t + V3(0, 1.2f, 0);
        }
        // the radiance around it, once (2048 directions), then each probe texel's cosine-weighted sum
        const int ND = 2048;
        std::vector<V3> dirs(ND), rad(ND);
        for (int k = 0; k < ND; k++) {  // (a Fibonacci sphere)
            float z = 1 - 2 * (k + 0.5f) / ND, r = std::sqrt(std::max(0.0f, 1 - z * z)), ph = 2.39996323f * k;
            dirs[k] = V3(r * std::cos(ph), z, r * std::sin(ph));
        }
        parallel(threads, ND, [&](size_t k) {
            V3 acc;
            Rng r(k * 31 + 7);
            const int NS = 16;
            for (int q = 0; q < NS; q++) {
                V3 d = norm(dirs[k] + V3(r.f() - 0.5f, r.f() - 0.5f, r.f() - 0.5f) * 0.08f);
                Hit h;
                if (!bvh.hit(c, d, 1e30f, h)) { acc += sky; continue; }
                const Tri &ht = bvh.tris[(size_t)h.tri];
                if (dot(ht.ng, d) > 0 || ht.prim >= sc.prims.size()) continue;
                const ImportPrim &hp = sc.prims[ht.prim];
                const uint32_t *fi = &hp.idx[(size_t)ht.face * 3];
                float w0 = 1 - h.u - h.v;
                const Mat &mt = mats[(size_t)prim_mat[ht.prim]];
                V3 alb = mt.base;
                if (hp.uv0.size() == hp.pos.size() / 3 * 2)
                    alb = mt.at(hp.uv0[fi[0] * 2] * w0 + hp.uv0[fi[1] * 2] * h.u + hp.uv0[fi[2] * 2] * h.v, hp.uv0[fi[0] * 2 + 1] * w0 + hp.uv0[fi[1] * 2 + 1] * h.u + hp.uv0[fi[2] * 2 + 1] * h.v);
                V3 e = mt.emit;
                if (prim_lm[ht.prim]) {
                    float u = hp.uv1[fi[0] * 2] * w0 + hp.uv1[fi[1] * 2] * h.u + hp.uv1[fi[2] * 2] * h.v;
                    float v = hp.uv1[fi[0] * 2 + 1] * w0 + hp.uv1[fi[1] * 2 + 1] * h.u + hp.uv1[fi[2] * 2 + 1] * h.v;
                    e += vmin(alb, V3(0.95f, 0.95f, 0.95f)) * lookup(cur, u, v);
                }
                acc += e;
            }
            rad[k] = acc * (1.0f / NS);
        });
        out.probe_size = PS;
        out.probe.assign((size_t)6 * PS * PS * 3, 0);
        double sum = 0;
        parallel(threads, 6 * PS, [&](size_t row) {
            int f = (int)(row / PS), y = (int)(row % PS);
            for (int x = 0; x < PS; x++) {
                float sx = 2 * (x + 0.5f) / PS - 1, ty = 2 * (y + 0.5f) / PS - 1;
                V3 n = f == 0 ? V3(1, -ty, -sx) : f == 1 ? V3(-1, -ty, sx) : f == 2 ? V3(sx, 1, ty) : f == 3 ? V3(sx, -1, -ty) : f == 4 ? V3(sx, -ty, 1) : V3(-sx, -ty, -1);
                n = norm(n);
                V3 acc;
                float wsum = 0;
                for (int k = 0; k < ND; k++) {
                    float w = dot(n, dirs[k]);
                    if (w > 0) acc += rad[k] * w, wsum += w;
                }
                if (wsum > 0) acc = acc * (1 / wsum);
                std::memcpy(&out.probe[(((size_t)f * PS + y) * PS + x) * 3], &acc, 12);
            }
        });
        for (float v : out.probe) sum += v;
        double mean = sum / out.probe.size();
        float level = s.probe_floors ? floor_median : s.probe_level;
        float k = mean > 1e-6 ? (float)(level / mean) : 1;
        for (float &v : out.probe) v = mean > 1e-6 ? v * k : level;
        for (size_t i = 0; i + 2 < out.probe.size(); i += 3) {  // (its colour halved toward grey: the walls' tint, not a wash)
            float l = (out.probe[i] + out.probe[i + 1] + out.probe[i + 2]) / 3;
            for (int c = 0; c < 3; c++) out.probe[i + c] = l + 0.5f * (out.probe[i + c] - l);
        }
        std::snprintf(lb, sizeof lb, "probe at %.2f %.2f %.2f: the room's light there %.3f (scaled x%.2f to %s %.3f)\n", c.x, c.y, c.z, mean, k, s.probe_floors ? "the floors'" : "the game's", level);
        out.log += lb;
    }
    // previews: base colour x the light map (bilinear), tone mapped as the light map viewer does
    std::vector<V3> fin(NT);
    for (size_t i = 0; i < NT; i++) fin[i] = V3(&out.l0[i * 3]);
    std::vector<char> all(NT, 1);
    for (const BakeSettings::Camera &cam : s.previews) {
        std::vector<uint8_t> img((size_t)cam.w * cam.h * 4, 255);
        V3 f = norm(V3(cam.at) - V3(cam.pos)), rt = norm(cross(f, V3(0, 1, 0))), up = cross(rt, f);
        float th = std::tan(cam.fov * 3.14159265f / 360);
        parallel(threads, (size_t)cam.h, [&](size_t y) {
            for (int x = 0; x < cam.w; x++) {
                float sx = (2 * (x + 0.5f) / cam.w - 1) * th * cam.w / cam.h, sy = (1 - 2 * (y + 0.5f) / cam.h) * th;
                V3 d = norm(f + rt * sx + up * sy), c(0.02f, 0.02f, 0.03f);
                Hit h;
                if (bvh.hit(V3(cam.pos), d, 1e30f, h)) {
                    const Tri &ht = bvh.tris[(size_t)h.tri];
                    if (ht.prim < sc.prims.size()) {
                        const ImportPrim &hp = sc.prims[ht.prim];
                        const uint32_t *fi = &hp.idx[(size_t)ht.face * 3];
                        float w0 = 1 - h.u - h.v;
                        const Mat &mt = mats[(size_t)prim_mat[ht.prim]];
                        V3 alb = mt.base;
                        if (hp.uv0.size() == hp.pos.size() / 3 * 2)
                            alb = mt.at(hp.uv0[fi[0] * 2] * w0 + hp.uv0[fi[1] * 2] * h.u + hp.uv0[fi[2] * 2] * h.v,
                                        hp.uv0[fi[0] * 2 + 1] * w0 + hp.uv0[fi[1] * 2 + 1] * h.u + hp.uv0[fi[2] * 2 + 1] * h.v);
                        V3 light(1, 1, 1);
                        if (prim_lm[ht.prim]) {
                            float u = hp.uv1[fi[0] * 2] * w0 + hp.uv1[fi[1] * 2] * h.u + hp.uv1[fi[2] * 2] * h.v;
                            float v = hp.uv1[fi[0] * 2 + 1] * w0 + hp.uv1[fi[1] * 2 + 1] * h.u + hp.uv1[fi[2] * 2 + 1] * h.v;
                            float fx = u * W - 0.5f, fy = v * H - 0.5f;  // (bilinear over every texel, as the GPU does)
                            int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
                            float ax = fx - x0, ay = fy - y0;
                            light = V3();
                            for (int k = 0; k < 4; k++) {
                                int xx = std::clamp(x0 + (k & 1), 0, (int)W - 1), yy = std::clamp(y0 + (k >> 1), 0, (int)H - 1);
                                light += fin[(size_t)yy * W + xx] * (((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay));
                            }
                        }
                        c = alb * light + mt.emit;
                    } else c = V3(occ[~ht.prim].albedo) * 0.3f;
                    if (dot(ht.ng, d) > 0) c = V3(0.3f, 0, 0.3f);  // (back faces: magenta)
                }
                uint8_t *o = &img[((size_t)y * cam.w + x) * 4];
                for (int k = 0; k < 3; k++) {
                    float v = std::max(0.0f, c[k]);
                    v = v / (1 + v);
                    o[k] = (uint8_t)std::lround(std::pow(v, 1 / 2.2f) * 255);
                }
            }
        });
        out.previews.emplace_back(cam.name, std::move(img));
    }
    (void)all;
    std::snprintf(lb, sizeof lb, "light: mean %.3f %.3f %.3f, brightest %.2f\n", mean[0] / std::max<size_t>(1, nvalid), mean[1] / std::max<size_t>(1, nvalid),
                  mean[2] / std::max<size_t>(1, nvalid), mx);
    out.log += lb;
    say("done", 1);
    return true;
}

bool za_lightmap_file(Game &g, const BakeOutput &b, Bytes &out, std::string &err) {
    static const char *kTemplate = "field/model/t1/t1_i/t1_i003/t1_i003_lmg01_obj_lgt.bntx";
    int fi = g.find(fnv1a64(kTemplate));
    Bytes tb;
    Bntx t;
    if (fi < 0 || !g.read_original(g.files()[(size_t)fi], tb, err) || !t.parse(tb, err)) { err = std::string(kTemplate) + ": " + (fi < 0 ? "missing" : err); return false; }
    if (b.w % 4 || b.h % 4 || b.l0.size() != (size_t)b.w * b.h * 3) { err = "the light map's size isn't a multiple of 4"; return false; }
    std::vector<Bytes> layers(2);
    size_t wb = b.w / 4, hb = b.h / 4;
    for (int L = 0; L < 2; L++) {
        const std::vector<float> &src = L ? b.l1 : b.l0;
        Bytes &blocks = layers[(size_t)L];
        blocks.resize(wb * hb * 16);
        std::vector<std::thread> ts;
        int nt = (int)std::max(1u, std::thread::hardware_concurrency());
        std::atomic<size_t> next{0};
        for (int k = 0; k < nt; k++)
            ts.emplace_back([&]() {
                for (;;) {
                    size_t by = next.fetch_add(1);
                    if (by >= hb) break;
                    for (size_t bx = 0; bx < wb; bx++) {
                        float px[48];
                        for (int p = 0; p < 16; p++) std::memcpy(&px[p * 3], &src[((by * 4 + p / 4) * b.w + bx * 4 + p % 4) * 3], 12);
                        bc6h_encode_block(px, &blocks[(by * wb + bx) * 16]);
                    }
                }
            });
        for (auto &th : ts) th.join();
    }
    return t.replaced_layers(0, b.w, b.h, layers, out, err);
}

bool za_probe_file(Game &g, const BakeOutput &b, Bytes &out, std::string &err) {
    static const char *kTemplate = "light/env/env_t1_i003/probemain_diffuse.bntx";
    int fi = g.find(fnv1a64(kTemplate));
    Bytes tb;
    Bntx t;
    if (fi < 0 || !g.read_original(g.files()[(size_t)fi], tb, err) || !t.parse(tb, err)) { err = std::string(kTemplate) + ": " + (fi < 0 ? "missing" : err); return false; }
    int ps = b.probe_size;
    if (ps <= 0 || ps % 4 || b.probe.size() != (size_t)6 * ps * ps * 3) { err = "no probe baked"; return false; }
    std::vector<Bytes> faces(6);
    size_t wb = (size_t)ps / 4;
    for (int f = 0; f < 6; f++) {
        faces[(size_t)f].resize(wb * wb * 16);
        for (size_t by = 0; by < wb; by++)
            for (size_t bx = 0; bx < wb; bx++) {
                float px[48];
                for (int p = 0; p < 16; p++) std::memcpy(&px[p * 3], &b.probe[(((size_t)f * ps + by * 4 + p / 4) * ps + bx * 4 + p % 4) * 3], 12);
                bc6h_encode_block(px, &faces[(size_t)f][(by * wb + bx) * 16]);
            }
    }
    if (!t.replaced_layers(0, (uint32_t)ps, (uint32_t)ps, faces, out, err)) return false;
    uint32_t fmt = 0x1f0a;  // (our blocks are unsigned BC6H; the game's probe is the signed kind)
    std::memcpy(&out[t.tex[0].at + 0x1c], &fmt, 4);
    return true;
}

bool bake_settings_from_json(const Json &j, BakeSettings &s, std::string &err) {
    if (j.type != Json::Obj) { err = "\"bake\" isn't an object"; return false; }
    auto v3 = [](const Json &a, float *o) {
        if (a.size() < 3) return false;
        for (size_t k = 0; k < 3; k++) o[k] = (float)a[k].number(o[k]);
        return true;
    };
    for (size_t i = 0; i < j["lights"].size(); i++) {
        const Json &l = j["lights"][i];
        BakeLight L;
        std::string t = l["type"].string();
        L.type = t == "spot" ? BakeLight::Spot : t == "sun" ? BakeLight::Sun : BakeLight::Point;
        if (L.type == BakeLight::Sun) L.radius = 0.5f, L.intensity = 2;
        if (!v3(l["pos"], L.pos) && L.type != BakeLight::Sun) { err = "a light needs pos [x, y, z]"; return false; }
        v3(l["dir"], L.dir), v3(l["color"], L.color);
        L.intensity = (float)l["intensity"].number(L.intensity), L.radius = (float)l["radius"].number(L.radius);
        L.range = (float)l["range"].number(0), L.cone = (float)l["cone"].number(45), L.cone_inner = (float)l["cone_inner"].number(L.cone * 0.7);
        v3(l["atten"], L.atten);
        s.lights.push_back(L);
    }
    s.density = (float)j["density"].number(s.density), s.max_size = j["max_size"].integer(s.max_size);
    s.bounces = j["bounces"].integer(s.bounces), s.samples = j["samples"].integer(s.samples), s.light_samples = j["light_samples"].integer(s.light_samples);
    v3(j["sky"], s.sky);
    if (j["exposure"].type == Json::Str) s.auto_exposure = j["exposure"].string() == "auto";
    else s.exposure = (float)j["exposure"].number(s.exposure);
    s.exposure_target = (float)j["exposure_target"].number(s.exposure_target);
    s.emissive = (float)j["emissive"].number(s.emissive);
    s.albedo_scale = (float)j["albedo"].number(s.albedo_scale), s.layer1 = (float)j["layer1"].number(s.layer1);
    if (j.has("denoise")) s.denoise = j["denoise"].b;
    if (j.has("probe")) s.probe = j["probe"].b;
    if (j.has("cast_shadows")) s.cast_shadows = j["cast_shadows"].b;
    if (j.has("clear_blend")) s.clear_blend = j["clear_blend"].b;
    if (j["probe_level"].type == Json::Str) s.probe_floors = j["probe_level"].string() == "floors";
    else s.probe_level = (float)j["probe_level"].number(s.probe_level);
    if (j["focus"].type == Json::Obj) {  // ({"min": [..], "max": [..], "outside": 0.25})
        s.focus = v3(j["focus"]["min"], s.focus_lo) && v3(j["focus"]["max"], s.focus_hi);
        s.outside = std::clamp((float)j["focus"]["outside"].number(0.25), 0.01f, 1.0f);
    }
    s.threads = j["threads"].integer(0);
    for (size_t i = 0; i < j["previews"].size(); i++) {
        const Json &c = j["previews"][i];
        BakeSettings::Camera cam;
        cam.name = c["name"].type == Json::Str ? c["name"].string() : "view" + std::to_string(i + 1);
        v3(c["pos"], cam.pos), v3(c["at"], cam.at);
        cam.fov = (float)c["fov"].number(70), cam.w = c["w"].integer(960), cam.h = c["h"].integer(540);
        s.previews.push_back(cam);
    }
    for (const auto &[k, v] : j["emissive_materials"].obj) {
        std::array<float, 3> c = {0, 0, 0};
        v3(v, c.data());
        s.emissive_materials[k] = c;
    }
    s.max_size = std::clamp(s.max_size, 64, 8192), s.bounces = std::clamp(s.bounces, 0, 16), s.samples = std::clamp(s.samples, 1, 65536);
    s.light_samples = std::clamp(s.light_samples, 1, 4096);
    return true;
}

}  // namespace ls
