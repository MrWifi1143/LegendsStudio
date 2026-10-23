#include "importer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>

#include "level.h"
#include "meshio.h"
#include "skeleton.h"

namespace ls {

// "pm0025_00_00_body_mesh_lod1_shape.001" -> "pm0025_00_00_body"
static std::string name_key(std::string n) {
    for (char &c : n) c = (char)std::tolower((unsigned char)c);
    size_t d = n.rfind('.');
    if (d != std::string::npos && d + 1 < n.size() && std::all_of(n.begin() + (long)d + 1, n.end(), ::isdigit)) n.resize(d);
    for (const char *suf : {"_shape", "_mesh"})
        if (n.size() > std::strlen(suf) && n.compare(n.size() - std::strlen(suf), std::strlen(suf), suf) == 0) n.resize(n.size() - std::strlen(suf));
    for (size_t p; (p = n.find("_lod")) != std::string::npos;) {
        size_t e = p + 4;
        while (e < n.size() && std::isdigit((unsigned char)n[e])) e++;
        if (e == p + 4) break;
        n.erase(p, e - p);
    }
    for (const char *suf : {"_shape", "_mesh"})
        if (n.size() > std::strlen(suf) && n.compare(n.size() - std::strlen(suf), std::strlen(suf), suf) == 0) n.resize(n.size() - std::strlen(suf));
    return n;
}

// smooth normals from the triangles (area weighted)
static void face_normals(const std::vector<float> &pos, const std::vector<uint32_t> &idx, std::vector<float> &nrm) {
    nrm.assign(pos.size(), 0.0f);
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const float *a = &pos[idx[t] * 3], *b = &pos[idx[t + 1] * 3], *c = &pos[idx[t + 2] * 3];
        float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        for (int k = 0; k < 3; k++)
            for (int c2 = 0; c2 < 3; c2++) nrm[idx[t + k] * 3 + c2] += n[c2];
    }
    for (size_t v = 0; v < nrm.size() / 3; v++) {
        float *n = &nrm[v * 3], l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 1e-12f) n[0] /= l, n[1] /= l, n[2] /= l;
        else n[1] = 1;
    }
}

// per-vertex tangents along +u (Trinity stores w = 1)
static void tangents(const std::vector<float> &pos, const std::vector<float> &nrm, const std::vector<float> &uv,
                     const std::vector<uint32_t> &idx, std::vector<float> &tan) {
    size_t nv = pos.size() / 3;
    tan.assign(nv * 3, 0.0f);
    if (uv.size() == nv * 2)
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            uint32_t i0 = idx[t], i1 = idx[t + 1], i2 = idx[t + 2];
            float e1[3], e2[3];
            for (int c = 0; c < 3; c++) e1[c] = pos[i1 * 3 + c] - pos[i0 * 3 + c], e2[c] = pos[i2 * 3 + c] - pos[i0 * 3 + c];
            float du1 = uv[i1 * 2] - uv[i0 * 2], dv1 = uv[i1 * 2 + 1] - uv[i0 * 2 + 1];
            float du2 = uv[i2 * 2] - uv[i0 * 2], dv2 = uv[i2 * 2 + 1] - uv[i0 * 2 + 1];
            float det = du1 * dv2 - du2 * dv1;
            if (std::fabs(det) < 1e-12f) continue;
            float r = 1 / det, T[3];
            for (int c = 0; c < 3; c++) T[c] = (e1[c] * dv2 - e2[c] * dv1) * r;
            for (uint32_t i : {i0, i1, i2})
                for (int c = 0; c < 3; c++) tan[i * 3 + c] += T[c];
        }
    for (size_t v = 0; v < nv; v++) {  // Gram-Schmidt against the normal; any perpendicular when there's no uv
        float *t = &tan[v * 3];
        const float *n = &nrm[v * 3];
        float d = t[0] * n[0] + t[1] * n[1] + t[2] * n[2];
        for (int c = 0; c < 3; c++) t[c] -= n[c] * d;
        float l = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        if (l < 1e-8f) {
            float a[3] = {std::fabs(n[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(n[0]) < 0.9f ? 0.0f : 1.0f, 0};
            t[0] = a[1] * n[2] - a[2] * n[1], t[1] = a[2] * n[0] - a[0] * n[2], t[2] = a[0] * n[1] - a[1] * n[0];
            l = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        }
        for (int c = 0; c < 3; c++) t[c] /= l;
    }
}

namespace {

// an import primitive ready for a shape: normals and tangents worked out, joints as the skeleton's joint indices
struct Prepared {
    const ImportPrim *p = nullptr;
    std::vector<float> pos, nrm, tan;
    std::vector<int> joints;  // 4 per vertex (skeleton joint indices), empty when unskinned
    std::vector<float> weights;
};

}  // namespace

bool import_model(Game &g, const std::string &trmdl, const ImportScene &in, const ImportOptions &opt, ImportResult &out,
                  std::string &err) {
    out = ImportResult();
    ModelFile mf;
    if (!read_model_file(g, trmdl, mf, err)) return false;
    Skeleton sk;
    bool has_sk = false;
    if (!mf.skeleton.empty()) {
        int si = g.find(fnv1a64(mf.skeleton));
        Bytes sb;
        std::string e2;
        has_sk = si >= 0 && g.read(g.files()[si], sb, e2) && sk.parse(sb, e2) && !sk.inverse_bind.empty();
    }
    // joints' bind positions (for weights the file didn't bring)
    std::vector<std::array<float, 3>> joint_at;
    if (has_sk)
        for (const std::vector<float> &ib : sk.inverse_bind) {
            float w[16];
            if (!mat_invert(ib.data(), w)) w[12] = w[13] = w[14] = 0;
            joint_at.push_back({w[12], w[13], w[14]});
        }
    auto nearest_joint = [&](const float *p) {
        int best = 0;
        float bd = INFINITY;
        for (size_t j = 0; j < joint_at.size(); j++) {
            float d = 0;
            for (int c = 0; c < 3; c++) d += (p[c] - joint_at[j][c]) * (p[c] - joint_at[j][c]);
            if (d < bd) bd = d, best = (int)j;
        }
        return best;
    };
    std::vector<Prepared> prep;
    size_t unmapped = 0, total_tris = 0;
    std::map<std::string, int> unmapped_names;
    for (const ImportPrim &ip : in.prims) {
        Prepared p;
        p.p = &ip;
        p.pos = ip.pos;
        for (float &x : p.pos) x *= opt.scale;
        if (ip.nrm.size() == ip.pos.size()) p.nrm = ip.nrm;
        else face_normals(p.pos, ip.idx, p.nrm);
        tangents(p.pos, p.nrm, ip.uv0, ip.idx, p.tan);
        size_t nv = ip.verts();
        if (has_sk && !ip.joints.empty()) {
            std::vector<int> map(ip.skin_joints.size(), 0);
            for (size_t k = 0; k < ip.skin_joints.size(); k++) {
                int b = sk.find(ip.skin_joints[k]);
                while (b >= 0 && sk.bones[b].joint < 0) b = sk.bones[b].parent;
                if (b >= 0) map[k] = sk.bones[b].joint;
                else unmapped_names[ip.skin_joints[k]]++, map[k] = -1;
            }
            p.joints.resize(nv * 4), p.weights.resize(nv * 4);
            for (size_t v = 0; v < nv; v++) {
                // the four strongest, joints the skeleton lacks given to the nearest joint
                std::pair<float, int> w[4];
                for (int c = 0; c < 4; c++) {
                    int j = map[ip.joints[v * 4 + c]];
                    if (j < 0) j = nearest_joint(&p.pos[v * 3]), unmapped++;
                    w[c] = {ip.weights[v * 4 + c], j};
                }
                for (int a = 0; a < 4; a++)  // (merge repeats of a joint)
                    for (int b = a + 1; b < 4; b++)
                        if (w[b].second == w[a].second && w[b].first > 0) w[a].first += w[b].first, w[b].first = 0;
                std::sort(w, w + 4, [](auto &x, auto &y) { return x.first > y.first; });
                float sum = 0;
                for (auto &x : w) sum += std::max(x.first, 0.0f);
                if (sum <= 0) w[0] = {1, nearest_joint(&p.pos[v * 3])}, sum = 1;
                for (int c = 0; c < 4; c++) p.joints[v * 4 + c] = w[c].first > 0 ? w[c].second : 0, p.weights[v * 4 + c] = std::max(w[c].first, 0.0f) / sum;
            }
        }
        total_tris += ip.idx.size() / 3;
        prep.push_back(std::move(p));
    }
    for (auto &[n, c] : unmapped_names) out.notes.push_back("joint \"" + n + "\" isn't in the skeleton: its weights go to the nearest joint");
    // every LOD
    for (size_t li = 0; li < mf.meshes.size(); li++) {
        MeshFile m;
        if (!read_mesh(g, mf.meshes[li], m, err)) return false;
        if (m.shapes.empty()) continue;
        size_t biggest = 0;
        for (size_t s = 1; s < m.shapes.size(); s++) if (m.shapes[s].nverts > m.shapes[biggest].nverts) biggest = s;
        std::vector<std::vector<const Prepared *>> to(m.shapes.size());
        for (const Prepared &p : prep) {
            std::string k = name_key(p.p->mesh);
            size_t dst = biggest;
            for (size_t s = 0; s < m.shapes.size(); s++)
                if (name_key(m.shapes[s].name) == k || (!m.shapes[s].mesh_name.empty() && name_key(m.shapes[s].mesh_name) == k)) { dst = s; break; }
            to[dst].push_back(&p);
        }
        for (size_t si = 0; si < m.shapes.size(); si++) {
            Shape &s = m.shapes[si];
            if (to[si].empty() && opt.keep_unmatched) continue;
            // the parts' triangles: imported primitives by material name
            std::vector<std::vector<uint32_t>> part_idx(s.parts.size());
            std::vector<std::vector<float>> data(s.attrs.size());
            uint32_t nv = 0;
            bool skinned_shape = s.find(7) && s.find(8);
            for (const Prepared *p : to[si]) {
                size_t part = 0;
                for (size_t k = 0; k < s.parts.size(); k++) if (s.parts[k].material == p->p->material) { part = k; break; }
                for (uint32_t x : p->p->idx) part_idx[part].push_back(nv + x);
                size_t pv = p->p->verts();
                for (size_t a = 0; a < s.attrs.size(); a++) {
                    const VAttr &va = s.attrs[a];
                    std::vector<float> &d = data[a];
                    for (size_t v = 0; v < pv; v++) {
                        float x[4] = {0, 0, 0, 0};
                        switch (va.kind) {
                        case 1: std::memcpy(x, &p->pos[v * 3], 12), x[3] = 1; break;
                        case 2: std::memcpy(x, &p->nrm[v * 3], 12); break;
                        case 3: std::memcpy(x, &p->tan[v * 3], 12), x[3] = 1; break;
                        case 5:
                            if (p->p->col.size() == pv * 4) std::memcpy(x, &p->p->col[v * 4], 16);
                            else x[0] = x[1] = x[2] = x[3] = 1;
                            break;
                        case 6: {
                            const std::vector<float> &uv = va.layer == 1 && p->p->uv1.size() == pv * 2 ? p->p->uv1 : p->p->uv0;
                            if (uv.size() == pv * 2) x[0] = uv[v * 2], x[1] = 1 - uv[v * 2 + 1];  // (the game's v runs up)
                            break;
                        }
                        case 7:
                            if (!p->joints.empty()) for (int c = 0; c < 4; c++) x[c] = (float)p->joints[v * 4 + c];
                            else if (has_sk) x[0] = (float)nearest_joint(&p->pos[v * 3]);
                            break;
                        case 8:
                            if (!p->weights.empty()) std::memcpy(x, &p->weights[v * 4], 16);
                            else x[0] = 1;
                            break;
                        default: break;
                        }
                        d.insert(d.end(), x, x + 4);
                    }
                }
                nv += (uint32_t)pv;
            }
            if (!skinned_shape && !to[si].empty() && std::any_of(to[si].begin(), to[si].end(), [](const Prepared *p) { return !p->joints.empty(); }))
                out.notes.push_back(s.name + " has no skin weights in the game: its imported weights were left out");
            // parts nothing went to (and emptied shapes) keep one degenerate triangle, so their records stay valid
            for (size_t k = 0; k < s.parts.size(); k++)
                if (part_idx[k].empty()) {
                    if (!nv) {
                        for (size_t a = 0; a < s.attrs.size(); a++) {
                            float x[4] = {0, 0, 0, s.attrs[a].kind == 8 ? 0.0f : 0.0f};
                            if (s.attrs[a].kind == 8) x[0] = 1;
                            for (int r = 0; r < 3; r++) data[a].insert(data[a].end(), x, x + 4);
                        }
                        nv = 3;
                    }
                    part_idx[k] = {0, 0, 0};
                }
            s.nverts = nv;
            s.data = std::move(data);
            s.idx.clear();
            for (size_t k = 0; k < s.parts.size(); k++) {
                s.parts[k].first = (uint32_t)s.idx.size(), s.parts[k].count = (uint32_t)part_idx[k].size();
                s.idx.insert(s.idx.end(), part_idx[k].begin(), part_idx[k].end());
            }
        }
        Bytes msh, mbf;
        if (!write_mesh(m, msh, mbf, err)) { err = mf.meshes[li] + ": " + err; return false; }
        out.files.emplace_back(m.msh_path, std::move(msh));
        out.files.emplace_back(m.mbf_path, std::move(mbf));
        if (li == 0) {  // the model's own bounds from its most detailed mesh
            float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
            for (const Shape &s : m.shapes)
                if (const std::vector<float> *pos = s.find(1))
                    for (uint32_t v = 0; v < s.nverts; v++)
                        for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], (*pos)[v * 4 + c]), hi[c] = std::max(hi[c], (*pos)[v * 4 + c]);
            if (lo[0] <= hi[0]) {
                Bytes md = mf.data;
                float b[6] = {lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]};
                if (mf.at_bounds >= 0 && (size_t)mf.at_bounds + 24 <= md.size()) std::memcpy(&md[mf.at_bounds], b, 24);
                float sp[4] = {(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2, 0};
                for (int c = 0; c < 3; c++) sp[3] += (hi[c] - lo[c]) * (hi[c] - lo[c]) / 4;
                sp[3] = std::sqrt(sp[3]);
                if (mf.at_sphere >= 0 && (size_t)mf.at_sphere + 16 <= md.size()) std::memcpy(&md[mf.at_sphere], sp, 16);
                out.files.emplace_back(trmdl, std::move(md));
            }
        }
    }
    if (unmapped) out.notes.push_back(std::to_string(unmapped) + " weights went to the nearest joint");
    out.notes.insert(out.notes.begin(), std::to_string(in.prims.size()) + " meshes, " + std::to_string(total_tris) + " triangles into " +
                                            std::to_string(mf.meshes.size()) + " LOD(s) of " + trmdl);
    return true;
}

}  // namespace ls
