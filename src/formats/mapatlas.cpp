#include "mapatlas.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <thread>
#include <unordered_map>
#include <vector>

#include "texture.h"

namespace ls {
namespace {

struct MatInfo {
    int img = -1;
    std::array<float, 4> base = {0.8f, 0.8f, 0.8f, 1};  // (as the room model's plain colour: 0.8 grey without a glTF factor)
    int alpha = 0;
    bool known = false;
};

std::map<std::string, MatInfo> mat_info(const ImportScene &sc) {
    std::map<std::string, MatInfo> m;
    for (auto &[n, i] : sc.rig.material_image) {
        MatInfo &x = m[n];
        x.known = true;
        if (i >= 0 && i < (int)sc.rig.images.size()) x.img = i;
    }
    for (auto &ml : sc.rig.material_light) {
        MatInfo &x = m[ml.name];
        x.known = true, x.alpha = ml.alpha;
        x.base = {ml.base[0], ml.base[1], ml.base[2], ml.base[3]};
    }
    return m;
}

// UV unit squares a triangle covers (its UV bounds'): 1 = it lies in one already
double tri_cells(const float *a, const float *b, const float *c) {
    double r = 1;
    for (int k = 0; k < 2; k++) {
        float lo = std::min({a[k], b[k], c[k]}), hi = std::max({a[k], b[k], c[k]});
        if (!std::isfinite(lo) || !std::isfinite(hi)) return 1e12;
        r *= std::max(1.0, std::ceil((double)hi - 1e-4) - std::floor((double)lo + 1e-4));
    }
    return r;
}

// a group's materials sorted into what can be merged (per kind: 0 opaque, 1 cut-out) and what stays
struct GroupSel {
    std::vector<std::string> kind[2];
    size_t kept = 0;
};
GroupSel select(const ImportScene &sc, const std::map<std::string, std::vector<size_t>> &mats, const std::map<std::string, MatInfo> &info,
                const AtlasOptions &o) {
    GroupSel s;
    for (auto &[m, prims] : mats) {
        auto it = info.find(m);
        bool ok = it != info.end() && it->second.known && !o.keep.count(m);
        if (ok && it->second.img >= 0) {  // (a picture: every prim needs uvs, and not too many pieces)
            double cells = 0, tris = 0;
            for (size_t pi : prims) {
                const ImportPrim &p = sc.prims[pi];
                if (p.uv0.size() < p.verts() * 2 || !p.joints.empty()) { ok = false; break; }
                for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
                    cells += tri_cells(&p.uv0[2 * (size_t)p.idx[t]], &p.uv0[2 * (size_t)p.idx[t + 1]], &p.uv0[2 * (size_t)p.idx[t + 2]]);
                    tris++;
                }
            }
            ok = ok && cells <= o.max_growth * tris + 512;
        } else if (ok)
            for (size_t pi : prims) ok = ok && sc.prims[pi].joints.empty();
        if (ok) s.kind[it->second.alpha != 0 ? 1 : 0].push_back(m);
        else s.kept++;
    }
    for (auto &k : s.kind)
        if (k.size() < 2) s.kept += k.size(), k.clear();  // (alone in its kind: nothing to merge with)
    return s;
}

std::map<std::string, std::map<std::string, std::vector<size_t>>> by_group(const ImportScene &sc,
                                                                            const std::function<std::string(const std::string &)> &group_of) {
    std::map<std::string, std::map<std::string, std::vector<size_t>>> g;
    for (size_t i = 0; i < sc.prims.size(); i++) g[group_of(sc.prims[i].mesh)][sc.prims[i].material].push_back(i);
    return g;
}

size_t per_atlas(const AtlasOptions &o) {
    size_t n = std::max<uint32_t>(1, o.max_side / o.cell);
    return n * n;
}

// a vertex while cutting: pos 3, nrm 3, uv0 2, uv1 2, col 4
using V = std::array<float, 14>;
constexpr int U0 = 6;

void split(const std::vector<V> &poly, int ax, float k, std::vector<V> &lo, std::vector<V> &hi) {
    const size_t n = poly.size();
    for (size_t i = 0; i < n; i++) {
        const V &a = poly[i], &b = poly[(i + 1) % n];
        float da = a[(size_t)ax] - k, db = b[(size_t)ax] - k;
        if (da <= 0) lo.push_back(a);
        if (da >= 0) hi.push_back(a);
        if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
            float t = da / (da - db);
            V c;
            for (size_t j = 0; j < c.size(); j++) c[j] = a[j] + (b[j] - a[j]) * t;
            c[(size_t)ax] = k;
            lo.push_back(c), hi.push_back(c);
        }
    }
}

struct Job {  // an atlas picture to make
    std::vector<std::string> mats;  // (its cells' materials, in order)
    int img = 0, kind = 0;
    uint32_t cols = 1, rows = 1;
};

}  // namespace

AtlasPlan atlas_plan(const ImportScene &sc, const std::function<std::string(const std::string &)> &group_of, const AtlasOptions &o) {
    AtlasPlan pl;
    auto info = mat_info(sc);
    const size_t cap = per_atlas(o);
    for (auto &[g, mats] : by_group(sc, group_of)) {
        GroupSel s = select(sc, mats, info, o);
        pl.parts_before += mats.size();
        pl.parts_after += s.kept, pl.kept += s.kept;
        for (auto &k : s.kind) pl.cells += k.size(), pl.atlases += (k.size() + cap - 1) / cap;
        pl.parts_after = pl.kept + pl.atlases;
    }
    return pl;
}

bool atlas_scene(ImportScene &sc, const std::function<std::string(const std::string &)> &group_of, const AtlasOptions &o,
                 AtlasStats &st, std::string &err) {
    st = AtlasStats();
    if (o.cell < 16 || (o.cell & (o.cell - 1))) { err = "atlas: the cell size must be a power of two (16 or more)"; return false; }
    auto info = mat_info(sc);
    const size_t cap = per_atlas(o);
    const uint32_t cell = o.cell, gut = cell / 16, pic = cell - 2 * gut;
    std::vector<Job> jobs;
    std::vector<ImportPrim> added;
    std::vector<bool> gone(sc.prims.size(), false);
    size_t serial = 0;
    for (auto &[g, mats] : by_group(sc, group_of)) {
        GroupSel s = select(sc, mats, info, o);
        st.kept += s.kept;
        bool any = false;
        for (int kind = 0; kind < 2; kind++) {
            const std::vector<std::string> &L = s.kind[kind];
            for (size_t c0 = 0; c0 < L.size(); c0 += cap) {
                Job jb;
                jb.kind = kind;
                jb.mats.assign(L.begin() + (long)c0, L.begin() + (long)std::min(L.size(), c0 + cap));
                const uint32_t n = (uint32_t)jb.mats.size();
                jb.cols = (uint32_t)std::ceil(std::sqrt((double)n));
                jb.rows = (n + jb.cols - 1) / jb.cols;
                const float W = (float)(jb.cols * cell), H = (float)(jb.rows * cell);
                const std::string name = "lzat" + std::to_string(serial++);
                jb.img = (int)sc.rig.images.size();
                sc.rig.images.push_back(GltfImage{name, "image/png", {}});
                sc.rig.material_image.emplace_back(name, jb.img);
                GltfRig::MaterialLight ml;
                ml.name = name, ml.alpha = kind ? 1 : 0;
                sc.rig.material_light.push_back(ml);
                // the prims: per mesh one new prim of the atlas material
                std::map<std::string, size_t> out_of;  // (mesh -> index in added)
                bool has_nrm = false, has_uv1 = false, has_col = false;
                for (const std::string &m : jb.mats)
                    for (size_t pi : mats.at(m)) {
                        const ImportPrim &p = sc.prims[pi];
                        has_nrm |= !p.nrm.empty(), has_uv1 |= !p.uv1.empty(), has_col |= !p.col.empty();
                    }
                for (uint32_t e = 0; e < n; e++) {
                    const std::string &m = jb.mats[e];
                    const bool pictured = info[m].img >= 0;
                    const float cx = (float)((e % jb.cols) * cell + gut), cy = (float)((e / jb.cols) * cell + gut);
                    auto at = [&](float u, float v, float &ou, float &ov) {  // (a UV inside the unit square -> the atlas)
                        u = std::clamp(u, 0.f, 1.f), v = std::clamp(v, 0.f, 1.f);
                        ou = (cx + u * (float)pic) / W, ov = (cy + v * (float)pic) / H;
                    };
                    for (size_t pi : mats.at(m)) {
                        const ImportPrim &p = sc.prims[pi];
                        auto oit = out_of.find(p.mesh);
                        if (oit == out_of.end()) {
                            ImportPrim q;
                            q.mesh = p.mesh, q.material = name;
                            added.push_back(std::move(q));
                            oit = out_of.emplace(p.mesh, added.size() - 1).first;
                        }
                        ImportPrim &q = added[oit->second];
                        const size_t nv = p.verts();
                        auto vert = [&](uint32_t i) {
                            V v{};
                            for (int k = 0; k < 3; k++) v[(size_t)k] = p.pos[3 * (size_t)i + k];
                            if (p.nrm.size() >= 3 * nv) for (int k = 0; k < 3; k++) v[(size_t)(3 + k)] = p.nrm[3 * (size_t)i + k];
                            else v[4] = 1;
                            if (pictured) v[6] = p.uv0[2 * (size_t)i], v[7] = p.uv0[2 * (size_t)i + 1];
                            else v[6] = v[7] = 0.5f;
                            if (p.uv1.size() >= 2 * nv) v[8] = p.uv1[2 * (size_t)i], v[9] = p.uv1[2 * (size_t)i + 1];
                            if (p.col.size() >= 4 * nv) for (int k = 0; k < 4; k++) v[(size_t)(10 + k)] = p.col[4 * (size_t)i + k];
                            else v[10] = v[11] = v[12] = v[13] = 1;
                            return v;
                        };
                        auto emit = [&](const V &v, float su, float sv) {
                            uint32_t id = (uint32_t)q.verts();
                            q.pos.insert(q.pos.end(), v.begin(), v.begin() + 3);
                            if (has_nrm) {
                                float l = std::sqrt(v[3] * v[3] + v[4] * v[4] + v[5] * v[5]);
                                if (l < 1e-12f) l = 1;
                                q.nrm.insert(q.nrm.end(), {v[3] / l, v[4] / l, v[5] / l});
                            }
                            float ou, ov;
                            at(v[6] - su, v[7] - sv, ou, ov);
                            q.uv0.insert(q.uv0.end(), {ou, ov});
                            if (has_uv1) q.uv1.insert(q.uv1.end(), {v[8], v[9]});
                            if (has_col) q.col.insert(q.col.end(), v.begin() + 10, v.begin() + 14);
                            return id;
                        };
                        std::unordered_map<uint64_t, uint32_t> seen;  // (a whole triangle's vertex in its square: (index, shift) -> new)
                        for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
                            st.tris_in++;
                            V tri[3] = {vert(p.idx[t]), vert(p.idx[t + 1]), vert(p.idx[t + 2])};
                            float lo[2], hi[2];
                            for (int k = 0; k < 2; k++)
                                lo[k] = std::min({tri[0][(size_t)(U0 + k)], tri[1][(size_t)(U0 + k)], tri[2][(size_t)(U0 + k)]}),
                                hi[k] = std::max({tri[0][(size_t)(U0 + k)], tri[1][(size_t)(U0 + k)], tri[2][(size_t)(U0 + k)]});
                            const float su = std::floor(lo[0] + 1e-4f), sv = std::floor(lo[1] + 1e-4f);
                            if (hi[0] - su <= 1 + 1e-4f && hi[1] - sv <= 1 + 1e-4f) {  // (in one square: moved whole)
                                const bool key = std::fabs(su) < 30000 && std::fabs(sv) < 30000;
                                for (int j = 0; j < 3; j++) {
                                    uint32_t vi = p.idx[t + (size_t)j];
                                    if (key) {
                                        uint64_t kk = (uint64_t)vi << 32 | (uint64_t)(uint16_t)(int16_t)su << 16 | (uint16_t)(int16_t)sv;
                                        auto f = seen.find(kk);
                                        if (f != seen.end()) { q.idx.push_back(f->second); continue; }
                                        q.idx.push_back(seen[kk] = emit(tri[j], su, sv));
                                    } else
                                        q.idx.push_back(emit(tri[j], su, sv));
                                }
                                st.tris_out++;
                                continue;
                            }
                            // (cut along whole units of u, then of v; each piece into its own square)
                            std::vector<std::vector<V>> pieces = {{tri[0], tri[1], tri[2]}};
                            for (int k = 0; k < 2; k++)
                                for (float line = std::floor(lo[k] + 1e-4f) + 1; line < hi[k] - 1e-4f; line += 1) {
                                    std::vector<std::vector<V>> next;
                                    for (auto &pc : pieces) {
                                        std::vector<V> a, b;
                                        split(pc, U0 + k, line, a, b);
                                        if (a.size() >= 3) next.push_back(std::move(a));
                                        if (b.size() >= 3) next.push_back(std::move(b));
                                    }
                                    pieces = std::move(next);
                                }
                            for (auto &pc : pieces) {
                                float cu = 0, cv = 0;
                                for (const V &v : pc) cu += v[U0], cv += v[U0 + 1];
                                const float pu = std::floor(cu / (float)pc.size()), pv = std::floor(cv / (float)pc.size());
                                uint32_t first = emit(pc[0], pu, pv), prev = emit(pc[1], pu, pv);
                                for (size_t j = 2; j < pc.size(); j++) {
                                    uint32_t cur = emit(pc[j], pu, pv);
                                    q.idx.insert(q.idx.end(), {first, prev, cur});
                                    prev = cur;
                                    st.tris_out++;
                                }
                            }
                        }
                        gone[pi] = true;
                        st.merged++;
                    }
                }
                st.pixels += (size_t)jb.cols * jb.rows * cell * cell;
                jobs.push_back(std::move(jb));
                st.atlases++;
                any = true;
            }
        }
        st.groups += any;
    }
    // (merged counts model materials: prims of one material in a group were counted each - make it per material)
    st.merged = 0;
    for (const Job &j : jobs) st.merged += j.mats.size();
    if (jobs.empty()) return true;
    // the pictures: each material's picture fitted to its cell (decoded once, on all cores), then the atlases drawn and encoded
    std::map<int, size_t> slot_of;  // (image -> its fitted picture)
    for (const Job &j : jobs)
        for (const std::string &m : j.mats)
            if (info[m].img >= 0 && !slot_of.count(info[m].img)) slot_of.emplace(info[m].img, slot_of.size());
    std::vector<int> imgs(slot_of.size());
    for (auto &[i, k] : slot_of) imgs[k] = i;
    std::vector<std::vector<uint8_t>> fitted(imgs.size());
    const unsigned nt = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    {
        std::atomic<size_t> next{0};
        std::vector<std::thread> th;
        for (unsigned t = 0; t < nt; t++)
            th.emplace_back([&] {
                for (size_t k; (k = next++) < imgs.size();) {
                    std::vector<uint8_t> px;
                    uint32_t w = 0, h = 0;
                    std::string e2;
                    if (!png_read(sc.rig.images[(size_t)imgs[k]].data, px, w, h, e2) || !w || !h) continue;  // (unreadable: grey)
                    rgba_fit(px, w, h, pic * 2, true);
                    std::vector<uint8_t> out((size_t)pic * pic * 4);
                    for (uint32_t y = 0; y < pic; y++)  // (bilinear, wrapping: the picture repeats)
                        for (uint32_t x = 0; x < pic; x++) {
                            float fx = ((float)x + 0.5f) * (float)w / (float)pic - 0.5f, fy = ((float)y + 0.5f) * (float)h / (float)pic - 0.5f;
                            int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
                            float ax = fx - (float)x0, ay = fy - (float)y0;
                            auto px_at = [&](int xx, int yy, int c) {
                                xx = ((xx % (int)w) + (int)w) % (int)w, yy = ((yy % (int)h) + (int)h) % (int)h;
                                return (float)px[((size_t)yy * w + (size_t)xx) * 4 + (size_t)c];
                            };
                            for (int c = 0; c < 4; c++) {
                                float v = (px_at(x0, y0, c) * (1 - ax) + px_at(x0 + 1, y0, c) * ax) * (1 - ay) +
                                          (px_at(x0, y0 + 1, c) * (1 - ax) + px_at(x0 + 1, y0 + 1, c) * ax) * ay;
                                out[((size_t)y * pic + x) * 4 + (size_t)c] = (uint8_t)std::lround(std::clamp(v, 0.f, 255.f));
                            }
                        }
                    fitted[k] = std::move(out);
                }
            });
        for (auto &t : th) t.join();
    }
    {
        std::atomic<size_t> next{0};
        std::atomic<bool> bad{false};
        std::vector<std::thread> th;
        for (unsigned t = 0; t < nt; t++)
            th.emplace_back([&] {
                for (size_t k; (k = next++) < jobs.size();) {
                    const Job &j = jobs[k];
                    const uint32_t W = j.cols * cell, H = j.rows * cell;
                    std::vector<uint8_t> px((size_t)W * H * 4, 0);
                    for (size_t e = 0; e < j.mats.size(); e++) {
                        const MatInfo &mi = info.at(j.mats[e]);
                        const std::vector<uint8_t> *f = mi.img >= 0 && !fitted[slot_of.at(mi.img)].empty() ? &fitted[slot_of.at(mi.img)] : nullptr;
                        uint8_t plain[4];
                        for (int c = 0; c < 4; c++)
                            plain[c] = (uint8_t)std::lround(std::clamp(c < 3 ? std::pow(mi.base[(size_t)c], 1 / 2.2f) : mi.base[3], 0.f, 1.f) * 255);
                        const uint32_t ox = (uint32_t)(e % j.cols) * cell, oy = (uint32_t)(e / j.cols) * cell;
                        for (uint32_t y = 0; y < cell; y++)
                            for (uint32_t x = 0; x < cell; x++) {
                                uint8_t *d = &px[((size_t)(oy + y) * W + ox + x) * 4];
                                if (f) {  // (the border: the picture's own texels, wrapped)
                                    uint32_t sx = (x + pic - gut) % pic, sy = (y + pic - gut) % pic;
                                    std::memcpy(d, &(*f)[((size_t)sy * pic + sx) * 4], 4);
                                } else
                                    std::memcpy(d, plain, 4);
                                if (!j.kind) d[3] = 255;
                            }
                    }
                    Bytes png = png_encode(px.data(), W, H);
                    if (png.empty()) bad = true;
                    sc.rig.images[(size_t)j.img].data = std::move(png);
                }
            });
        for (auto &t : th) t.join();
        if (bad) { err = "atlas: a picture couldn't be encoded"; return false; }
    }
    std::vector<ImportPrim> keep;
    keep.reserve(sc.prims.size() - (size_t)std::count(gone.begin(), gone.end(), true) + added.size());
    for (size_t i = 0; i < sc.prims.size(); i++)
        if (!gone[i]) keep.push_back(std::move(sc.prims[i]));
    for (ImportPrim &q : added) keep.push_back(std::move(q));
    sc.prims = std::move(keep);
    return true;
}

}  // namespace ls
