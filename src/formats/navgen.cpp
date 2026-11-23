#include "navgen.h"

#include <Recast.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>

#include "../vfs/game.h"
#include "gltf.h"
#include "havokcol.h"

namespace ls {

void navgen_box(const std::array<float, 6> &b, std::vector<float> &tris) {
    float c[8][3];
    for (int i = 0; i < 8; i++) c[i][0] = b[(i & 1) ? 3 : 0], c[i][1] = b[(i & 2) ? 4 : 1], c[i][2] = b[(i & 4) ? 5 : 2];
    // (faces wound outwards: Recast only looks at the up-facing ones as floor; the rest rasterize as solid)
    static const int q[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (auto &f : q)
        for (int t : {0, 1}) {
            int v[3] = {f[0], f[1 + t], f[2 + t]};
            for (int k : v) tris.insert(tris.end(), c[k], c[k] + 3);
        }
}

bool navgen_load(const std::string &path, float scale, std::vector<float> &tris, std::string &err) {
    std::string ext = path.size() > 6 ? path.substr(path.size() - 6) : path;
    if (ext == ".trcol") {
        Bytes f;
        HkCol c;
        if (!read_file(path, f)) { err = "can't read " + path; return false; }
        if (!hkcol_read(f, c, err)) return false;
        for (const ColTri &t : hkcol_triangles(c))
            for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) tris.push_back(t.p[j][k] * scale);
        return true;
    }
    ImportScene sc;
    if (!load_import(path, sc, err)) return false;
    for (const ImportPrim &p : sc.prims) {
        // (water surfaces - materials "water...", Z-A attr_mizu_..., Arceus attribute_water...: not floors to walk on)
        std::string m = p.material;
        for (char &c : m) c = (char)std::tolower((unsigned char)c);
        if (m.rfind("water", 0) == 0 || m.rfind("attr_mizu", 0) == 0 || m.rfind("attribute_water", 0) == 0) continue;
        for (size_t i = 0; i + 2 < p.idx.size(); i += 3)
            for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) tris.push_back(p.pos[3 * p.idx[i + j] + k] * scale);
    }
    return true;
}

namespace {
struct Ctx : rcContext { Ctx() : rcContext(false) {} };
template <class T, void (*F)(T *)> struct Del { void operator()(T *p) const { F(p); } };
}  // namespace

bool navgen_build(const NavGenInput &in, const NavAgent &a, bool za, HkNavMesh &out, std::string &log, std::string &err) {
    out = HkNavMesh();
    if (!za) out.fstride = 1;
    out.erosion = a.radius;  // (how far it is eroded already: the game's runtime keeps characters off its edges by their size less this)
    // ---- the triangles (clipped to the box when asked: whole triangles outside it dropped)
    std::vector<float> v;
    for (size_t t = 0; t + 8 < in.tris.size(); t += 9) {
        if (in.clip) {
            bool outside = false;
            for (int k = 0; k < 3 && !outside; k++) {
                float lo = std::min({in.tris[t + k], in.tris[t + 3 + k], in.tris[t + 6 + k]}), hi = std::max({in.tris[t + k], in.tris[t + 3 + k], in.tris[t + 6 + k]});
                outside = hi < in.lo[k] || lo > in.hi[k];
            }
            if (outside) continue;
        }
        v.insert(v.end(), in.tris.begin() + (long)t, in.tris.begin() + (long)t + 9);
    }
    int nt = (int)(v.size() / 9);
    if (!nt) { err = "no triangles to walk on"; return false; }
    std::vector<int> idx((size_t)nt * 3);
    for (int i = 0; i < nt * 3; i++) idx[(size_t)i] = i;
    float bmin[3], bmax[3];
    rcCalcBounds(v.data(), nt * 3, bmin, bmax);
    if (in.clip) for (int k = 0; k < 3; k++) bmin[k] = std::max(bmin[k], in.lo[k]), bmax[k] = std::min(bmax[k], in.hi[k]);
    // ---- voxel sizes: 0.1 m for a room, up to ~5000 cells a side for a big map; heights fitting Recast's 13 bits
    float area = (bmax[0] - bmin[0]) * (bmax[2] - bmin[2]);
    float cs = a.cell > 0 ? a.cell : std::max(0.1f, std::sqrt(area / 4e6f));  // (Recast's watershed gives up past ~3000 cells a side)
    float ch = a.cell_h > 0 ? a.cell_h : std::max(0.05f, (bmax[1] - bmin[1]) / 8000.f);
    rcConfig cfg{};
    cfg.cs = cs, cfg.ch = ch;
    cfg.walkableSlopeAngle = a.slope;
    cfg.walkableHeight = (int)std::ceil(a.height / ch);
    cfg.walkableClimb = (int)std::floor(a.climb / ch);
    cfg.walkableRadius = (int)std::ceil(a.radius / cs);
    cfg.maxEdgeLen = (int)(std::max(a.max_edge, 4 * cs) / cs);
    cfg.maxSimplificationError = 1.3f;
    cfg.minRegionArea = (int)std::ceil(0.5f / (cs * cs));    // (islands under 0.5 m2 dropped)
    cfg.mergeRegionArea = (int)std::ceil(4.f / (cs * cs));
    cfg.maxVertsPerPoly = std::clamp(a.max_verts, 3, 24);
    cfg.detailSampleDist = cs * 6;
    cfg.detailSampleMaxError = ch;
    rcVcopy(cfg.bmin, bmin), rcVcopy(cfg.bmax, bmax);
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);
    if ((double)cfg.width * cfg.height > 60e6) { err = "the area is too big for that voxel size (give a coarser cell= or clip)"; return false; }
    Ctx ctx;
    std::unique_ptr<rcHeightfield, Del<rcHeightfield, rcFreeHeightField>> hf(rcAllocHeightfield());
    if (!hf || !rcCreateHeightfield(&ctx, *hf, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) { err = "heightfield"; return false; }
    std::vector<unsigned char> areas((size_t)nt, 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, v.data(), nt * 3, idx.data(), nt, areas.data());
    if (!rcRasterizeTriangles(&ctx, v.data(), nt * 3, idx.data(), areas.data(), nt, *hf, cfg.walkableClimb)) { err = "rasterize"; return false; }
    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *hf);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *hf);
    std::unique_ptr<rcCompactHeightfield, Del<rcCompactHeightfield, rcFreeCompactHeightfield>> chf(rcAllocCompactHeightfield());
    if (!chf || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *hf, *chf)) { err = "compact heightfield"; return false; }
    hf.reset();
    if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) { err = "erode"; return false; }
    if (!rcBuildDistanceField(&ctx, *chf) || !rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea)) { err = "regions"; return false; }
    std::unique_ptr<rcContourSet, Del<rcContourSet, rcFreeContourSet>> cset(rcAllocContourSet());
    if (!cset || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) { err = "contours"; return false; }
    if (!cset->nconts && chf->spanCount) {  // (the watershed gives up on very big flat areas: monotone partitions then)
        if (!rcBuildRegionsMonotone(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea)) { err = "regions"; return false; }
        cset.reset(rcAllocContourSet());
        if (!cset || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) { err = "contours"; return false; }
    }
    std::unique_ptr<rcPolyMesh, Del<rcPolyMesh, rcFreePolyMesh>> pm(rcAllocPolyMesh());
    if (!pm || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pm)) { err = "polygons"; return false; }
    std::unique_ptr<rcPolyMeshDetail, Del<rcPolyMeshDetail, rcFreePolyMeshDetail>> dm(rcAllocPolyMeshDetail());
    if (!dm || !rcBuildPolyMeshDetail(&ctx, *pm, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dm)) { err = "detail mesh"; return false; }
    if (getenv("NAVGEN_DEBUG")) {
        int spans = 0;
        for (int i = 0; i < chf->spanCount; i++) spans += chf->areas[i] != RC_NULL_AREA;
        std::fprintf(stderr, "navgen: %d walkable triangles, compact spans %d (walkable %d), regions %d, contours %d, polys %d\n",
                     (int)std::count(areas.begin(), areas.end(), RC_WALKABLE_AREA), chf->spanCount, spans, chf->maxRegions, cset->nconts, pm->npolys);
    }
    if (!pm->npolys) { err = "nothing walkable (check the agent's size and the floor)"; return false; }
    // ---- vertices: x z from the polygon mesh, y from the detail mesh (the polygons' own corners, averaged where they meet)
    const int nvp = pm->nvp;
    std::vector<double> ysum((size_t)pm->nverts, 0);
    std::vector<int> yn((size_t)pm->nverts, 0);
    for (int p = 0; p < pm->npolys; p++) {
        const unsigned short *pv = pm->polys + (size_t)p * nvp * 2;
        const unsigned int *sub = dm->meshes + (size_t)p * 4;
        for (int k = 0; k < nvp && pv[k] != RC_MESH_NULL_IDX; k++)
            if ((unsigned)k < sub[1]) ysum[pv[k]] += dm->verts[(sub[0] + (unsigned)k) * 3 + 1], yn[pv[k]]++;
    }
    std::vector<std::array<float, 4>> verts((size_t)pm->nverts);
    for (int i = 0; i < pm->nverts; i++) {
        const unsigned short *iv = pm->verts + (size_t)i * 3;
        verts[(size_t)i] = {pm->bmin[0] + iv[0] * pm->cs, yn[(size_t)i] ? (float)(ysum[(size_t)i] / yn[(size_t)i]) : pm->bmin[1] + iv[1] * pm->ch,
                            pm->bmin[2] + iv[2] * pm->cs, 1.f};
    }
    // ---- polygons: wound as the game's (x z' - x' z negative), drop the ones the seeds can't reach
    std::vector<std::vector<int>> polys;
    for (int p = 0; p < pm->npolys; p++) {
        const unsigned short *pv = pm->polys + (size_t)p * nvp * 2;
        std::vector<int> P;
        for (int k = 0; k < nvp && pv[k] != RC_MESH_NULL_IDX; k++) P.push_back(pv[k]);
        if (P.size() < 3) continue;
        double ar = 0;
        for (size_t k = 0; k < P.size(); k++) {
            const auto &A = verts[(size_t)P[k]], &B = verts[(size_t)P[(k + 1) % P.size()]];
            ar += (double)A[0] * B[2] - (double)B[0] * A[2];
        }
        if (ar > 0) std::reverse(P.begin(), P.end());
        if (std::fabs(ar) < 1e-8) continue;
        polys.push_back(P);
    }
    // adjacency by shared corner pairs
    std::map<std::pair<int, int>, std::pair<int, int>> owner;  // (a, b) -> (poly, edge)
    for (size_t p = 0; p < polys.size(); p++)
        for (size_t k = 0; k < polys[p].size(); k++) owner[{polys[p][k], polys[p][(k + 1) % polys[p].size()]}] = {(int)p, (int)k};
    size_t before = polys.size();
    if (!in.seeds.empty()) {
        std::vector<char> keep(polys.size(), 0);
        std::vector<int> stack;
        for (const auto &s : in.seeds) {  // (the polygon under the seed: inside on x z, the nearest in height within 3 m)
            int best = -1;
            float bd = 3.f;
            for (size_t p = 0; p < polys.size(); p++) {
                bool inside = true;
                double hy = 0;
                for (size_t k = 0; k < polys[p].size() && inside; k++) {
                    const auto &A = verts[(size_t)polys[p][k]], &B = verts[(size_t)polys[p][(k + 1) % polys[p].size()]];
                    if ((B[0] - A[0]) * (s[2] - A[2]) - (B[2] - A[2]) * (s[0] - A[0]) > 1e-4f) inside = false;
                    hy += A[1];
                }
                if (!inside) continue;
                float d = std::fabs((float)(hy / polys[p].size()) - s[1]);
                if (d < bd) bd = d, best = (int)p;
            }
            if (best >= 0 && !keep[(size_t)best]) keep[(size_t)best] = 1, stack.push_back(best);
        }
        if (stack.empty()) { err = "none of the seed spots is on the walkable area"; return false; }
        while (!stack.empty()) {
            int p = stack.back();
            stack.pop_back();
            for (size_t k = 0; k < polys[(size_t)p].size(); k++) {
                auto o = owner.find({polys[(size_t)p][(k + 1) % polys[(size_t)p].size()], polys[(size_t)p][k]});
                if (o != owner.end() && !keep[(size_t)o->second.first]) keep[(size_t)o->second.first] = 1, stack.push_back(o->second.first);
            }
        }
        std::vector<std::vector<int>> kept;
        for (size_t p = 0; p < polys.size(); p++) if (keep[p]) kept.push_back(polys[p]);
        polys.swap(kept);
        owner.clear();
        for (size_t p = 0; p < polys.size(); p++)
            for (size_t k = 0; k < polys[p].size(); k++) owner[{polys[p][k], polys[p][(k + 1) % polys[p].size()]}] = {(int)p, (int)k};
    }
    // ---- the Havok mesh: used vertices only, faces with their edges in order, opposites
    std::vector<int> remap(verts.size(), -1);
    for (auto &P : polys)
        for (int &i : P) {
            if (remap[(size_t)i] < 0) remap[(size_t)i] = (int)out.verts.size(), out.verts.push_back(verts[(size_t)i]);
        }
    std::vector<int> first(polys.size());
    for (size_t p = 0; p < polys.size(); p++) {
        HkNavFace F;
        F.edge = (int32_t)out.edges.size(), F.n = (int16_t)polys[p].size();
        if (za) F.pad = 0xcdcd;
        first[p] = F.edge;
        for (size_t k = 0; k < polys[p].size(); k++) {
            HkNavEdge E;
            E.a = remap[(size_t)polys[p][k]], E.b = remap[(size_t)polys[p][(k + 1) % polys[p].size()]];
            out.edges.push_back(E);
        }
        out.faces.push_back(F);
    }
    size_t linked = 0;
    for (size_t p = 0; p < polys.size(); p++)
        for (size_t k = 0; k < polys[p].size(); k++) {
            auto o = owner.find({polys[p][(k + 1) % polys[p].size()], polys[p][k]});
            if (o == owner.end()) continue;
            HkNavEdge &E = out.edges[(size_t)first[p] + k];
            E.opp_face = (uint32_t)o->second.first, E.opp_edge = (uint32_t)(first[(size_t)o->second.first] + o->second.second);
            linked++;
        }
    out.fdata.assign(out.faces.size() * (size_t)out.fstride, 0);
    out.edata.assign(out.edges.size() * (size_t)out.estride, 0);
    hknav_build_tree(out, za);
    char ln[320];
    std::snprintf(ln, sizeof ln,
                  "navmesh: %d triangles in, voxels %.2f x %.2f m (%d x %d), agent r %.2f h %.2f climb %.2f slope %.0f edge %.1f; %d polygons%s -> %zu faces, "
                  "%zu edges (%zu linked), %zu vertices, %.1f..%.1f x %.1f..%.1f z\n",
                  nt, cs, ch, cfg.width, cfg.height, a.radius, a.height, a.climb, a.slope, a.max_edge, pm->npolys,
                  in.seeds.empty() ? "" : (" (" + std::to_string(before - polys.size()) + " not reached from the seeds dropped)").c_str(), out.faces.size(),
                  out.edges.size(), linked, out.verts.size(), out.domain[0], out.domain[4], out.domain[2], out.domain[6]);
    log += ln;
    if (out.faces.empty()) { err = "no faces left"; return false; }
    std::string chk = hknav_check(out);
    if (!chk.empty()) { err = "the made navmesh fails its check: " + chk; return false; }
    return true;
}

void navgen_step_ramps(const std::vector<float> &tris, float climb, float slope, float cs, std::vector<float> &ramps, int &cells) {
    cells = 0;
    if (tris.size() < 9 || cs <= 0) return;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (size_t i = 0; i + 2 < tris.size(); i += 3) lo[0] = std::min(lo[0], tris[i]), lo[1] = std::min(lo[1], tris[i + 2]), hi[0] = std::max(hi[0], tris[i]), hi[1] = std::max(hi[1], tris[i + 2]);
    int W = (int)std::ceil((hi[0] - lo[0]) / cs) + 1, H = (int)std::ceil((hi[1] - lo[1]) / cs) + 1;
    if ((double)W * H > 16e6) return;
    const float NONE = -1e30f;
    std::vector<float> h((size_t)W * H, NONE);
    // the ground at each grid point: the highest up-facing surface there (floors, treads, slopes up to 60 degrees)
    for (size_t t = 0; t + 8 < tris.size(); t += 9) {
        const float *A = &tris[t], *B = &tris[t + 3], *C = &tris[t + 6];
        float e1[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, e2[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
        float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (nl <= 0 || std::fabs(n[1]) / nl < 0.5f) continue;  // (walls and steep faces: no ground; either winding)
        float d = (B[0] - A[0]) * (C[2] - A[2]) - (C[0] - A[0]) * (B[2] - A[2]);
        int x0 = std::max(0, (int)std::floor((std::min({A[0], B[0], C[0]}) - lo[0]) / cs)), x1 = std::min(W - 1, (int)std::ceil((std::max({A[0], B[0], C[0]}) - lo[0]) / cs));
        int z0 = std::max(0, (int)std::floor((std::min({A[2], B[2], C[2]}) - lo[1]) / cs)), z1 = std::min(H - 1, (int)std::ceil((std::max({A[2], B[2], C[2]}) - lo[1]) / cs));
        for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++) {
                float px = lo[0] + x * cs, pz = lo[1] + z * cs;
                float u = ((px - A[0]) * (C[2] - A[2]) - (C[0] - A[0]) * (pz - A[2])) / d, v = ((B[0] - A[0]) * (pz - A[2]) - (px - A[0]) * (B[2] - A[2])) / d;
                if (u < -1e-4f || v < -1e-4f || u + v > 1 + 1e-4f) continue;
                float y = A[1] + u * e1[1] + v * e2[1];
                float &cell = h[(size_t)z * W + x];
                if (y > cell) cell = y;
            }
    }
    // the slopes: raised from neighbours (not across rises over `climb`), until nothing changes
    const float k = std::tan(slope * 3.14159265f / 180.f) * cs, kd = k * 1.41421356f;
    std::vector<float> r = h;
    for (int pass = 0; pass < 400; pass++) {
        bool changed = false;
        for (int dir = 0; dir < 2; dir++)
            for (int i0 = 0; i0 < W * H; i0++) {
                int i = dir ? W * H - 1 - i0 : i0, x = i % W, z = i / W;
                if (h[(size_t)i] == NONE) continue;
                for (int dz = -1; dz <= 1; dz++)
                    for (int dx = -1; dx <= 1; dx++) {
                        if (!dx && !dz) continue;
                        int qx = x + dx, qz = z + dz;
                        if (qx < 0 || qz < 0 || qx >= W || qz >= H) continue;
                        size_t q = (size_t)qz * W + qx;
                        if (h[q] == NONE || h[q] - h[(size_t)i] > climb || h[(size_t)i] - h[q] > climb) continue;
                        // (only from a rise - a jump up steeper than 60 degrees: a riser - or from ground lifted already: slopes stay)
                        float step = (dx && dz ? 1.41421356f : 1.f) * cs * 1.7320508f;
                        if (!(h[q] - h[(size_t)i] > step || r[q] > h[q] + 1e-4f)) continue;
                        float want = r[q] - (dx && dz ? kd : k);
                        if (want > r[(size_t)i] + 1e-4f && want - h[(size_t)i] <= climb) r[(size_t)i] = want, changed = true;
                    }
            }
        if (!changed) break;
    }
    if (const char *dbg = getenv("NAVGEN_RAMPS_PGM")) {  // (a picture of the lift, to look at: grey = ground, white = lifted)
        std::ofstream o(dbg, std::ios::binary);
        o << "P5 " << W << " " << H << " 255\n";
        for (size_t i = 0; i < h.size(); i++) o.put((char)(h[i] == NONE ? 0 : r[i] - h[i] > 0.01f ? 255 : 90));
    }
    // triangles where the ground was lifted
    for (int z = 0; z + 1 < H; z++)
        for (int x = 0; x + 1 < W; x++) {
            size_t c[4] = {(size_t)z * W + x, (size_t)z * W + x + 1, (size_t)(z + 1) * W + x + 1, (size_t)(z + 1) * W + x};
            bool any = false, all = true;
            for (size_t i : c) { all = all && h[i] != NONE; any = any || r[i] - h[i] > 0.01f; }
            if (!all || !any) continue;
            float P[4][3];
            for (int j = 0; j < 4; j++) P[j][0] = lo[0] + (float)(c[j] % W) * cs, P[j][1] = r[c[j]], P[j][2] = lo[1] + (float)(c[j] / W) * cs;
            for (int t : {0, 1}) {  // (wound to face up)
                const float *v[3] = {P[0], P[2 + t], P[1 + t]};
                for (const float *q : v) ramps.insert(ramps.end(), q, q + 3);
            }
            cells++;
        }
}

bool navgen_file(Game &g, HkNavMesh mesh, Bytes &out, std::string &err) {
    bool za = g.kind() == GameKind::ZA;
    const char *tp = za ? "field/navmesh/navmesh/t1_i003_navmesh.trnm" : "bin/field/terrain/ha_area00_s01/navmesh/navmesh.trnm";
    int fi = g.find(fnv1a64(tp));
    Bytes tpl;
    if (fi < 0 || !g.read_original(g.files()[(size_t)fi], tpl, err)) { err = std::string("no ") + tp + " (the type template)"; return false; }
    HkNavGraph gr;
    hknav_build_graph(mesh, gr, za);
    HkNavFile f = hknav_single(za, std::move(mesh), std::move(gr));
    if (!hknav_write(f, tpl, out, err)) return false;
    HkNavFile back;  // (read back: the same)
    if (!hknav_read(out, back, err)) { err = "read back: " + err; return false; }
    return true;
}

bool navgen_obj(const HkNavMesh &m, const std::string &path) {
    std::ofstream o(path, std::ios::trunc);
    if (!o) return false;
    for (const auto &v : m.verts) o << "v " << v[0] << " " << v[1] << " " << v[2] << "\n";
    for (const auto &F : m.faces) {
        o << "f";
        for (int k = 0; k < F.n; k++) o << " " << m.edges[(size_t)(F.edge + k)].a + 1;
        o << "\n";
    }
    return (bool)o;
}

}  // namespace ls
