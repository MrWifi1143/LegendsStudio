#include "importer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <map>

#include "level.h"
#include "meshio.h"
#include "material.h"
#include "rig.h"
#include "skeleton.h"
#include "texture.h"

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

// the file's base colour images put in the game materials' colour maps (the materials the meshes went to); their layer
// masks cleared, so the game's layer colours don't tint the picture
static void import_textures(Game &g, const std::string &trmdl, const ImportScene &in,
                            const std::map<std::string, std::string> &used, ImportResult &out) {
    std::map<std::string, Material> mats;
    std::string err;
    if (!load_materials(g, trmdl, mats, err)) { out.notes.push_back("textures: " + err); return; }
    std::map<std::string, bool> done;
    for (auto &[game_mat, file_mat] : used) {
        int img = -1;
        for (auto &[n, i] : in.rig.material_image) if (n == file_mat) img = i;
        auto mt = mats.find(game_mat);
        if (img < 0 || img >= (int)in.rig.images.size() || mt == mats.end()) continue;
        auto tx = mt->second.textures.find("BaseColorMap");
        if (tx == mt->second.textures.end() || done[tx->second]) continue;
        const GltfImage &gi = in.rig.images[(size_t)img];
        std::vector<uint8_t> px;
        uint32_t w = 0, h = 0;
        if (!png_read(gi.data, px, w, h, err)) { out.notes.push_back("texture of " + file_mat + ": " + err + " (PNG only)"); continue; }
        auto replace = [&](const std::string &path, const uint8_t *rgba, uint32_t iw, uint32_t ih) {
            int fi = g.find(fnv1a64(path));
            Bytes b, nb;
            Bntx t;
            std::string e2;
            if (fi < 0 || !g.read(g.files()[(size_t)fi], b, e2) || !t.parse(b, e2) || !t.replaced(0, rgba, iw, ih, nb, e2)) {
                out.notes.push_back(path + ": " + (fi < 0 ? "no such texture" : e2));
                return false;
            }
            out.files.emplace_back(path, std::move(nb));
            done[path] = true;
            return true;
        };
        if (!replace(tx->second, px.data(), w, h)) continue;
        out.notes.push_back(file_mat + "'s picture (" + std::to_string(w) + "x" + std::to_string(h) + ") -> " + tx->second);
        // the maps painted for the game's own uvs no longer fit: layer masks cleared (no layer colours over the
        // picture), normal maps flat, occlusion white
        auto plain = [&](const char *slot, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            auto it = mt->second.textures.find(slot);
            if (it == mt->second.textures.end() || done[it->second]) return;
            std::vector<uint8_t> px2(16 * 16 * 4);
            for (size_t i = 0; i < px2.size(); i += 4) px2[i] = r, px2[i + 1] = g, px2[i + 2] = b, px2[i + 3] = a;
            replace(it->second, px2.data(), 16, 16);
        };
        plain("LayerMaskMap", 0, 0, 0, 0);
        plain("NormalMap", 128, 128, 255, 255);
        plain("OcclusionMap", 255, 255, 255, 255);
    }
}

bool import_model(Game &g, const std::string &trmdl, const ImportScene &in, const ImportOptions &opt, ImportResult &out,
                  std::string &err) {
    out = ImportResult();
    ModelFile mf;
    if (!read_model_file(g, trmdl, mf, err)) return false;
    RigFiles rf = rig_files(g, trmdl, opt.skeleton, opt.motions);
    // a character's part: its blend indices count the body's skeleton - with the part's own attached (new bones go
    // into that, at its palette slots); a part with no skeleton of its own shares the body with every character
    bool shared_body = mf.skeleton.empty() && !rf.skeleton.empty();
    mf.skeleton = rf.skeleton;
    Skeleton sk, part;
    bool has_sk = false, new_part_skeleton = false;
    if (!mf.skeleton.empty()) {
        std::string e2;
        has_sk = rig_skeleton(g, rf, sk, rf.part.empty() ? nullptr : &part, e2) && !sk.inverse_bind.empty();
    }
    // the file's joints -> the skeleton's bones (new bones made here)
    std::map<std::string, int> joint_bone;
    std::map<std::string, std::string> follow;  // (a new bone -> the bone it moves with, when that isn't its parent)
    size_t bones_before = sk.bones.size();
    if (has_sk && opt.bones && !in.rig.nodes.empty()) {
        const GltfRig &rig = in.rig;
        std::vector<int> order;  // (joints, parents first)
        std::vector<int> depth(rig.nodes.size(), 0);
        for (size_t i = 0; i < rig.nodes.size(); i++) {
            for (int p = rig.nodes[i].parent; p >= 0 && depth[i] < 1000; p = rig.nodes[(size_t)p].parent) depth[i]++;
            if (rig.nodes[i].joint) order.push_back((int)i);
        }
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return depth[(size_t)a] < depth[(size_t)b]; });
        // (Arceus Pokemon: new bones flat under "origin", see below; a part's new bones hang from the bones they
        // name - at rest, following them: no motion has tracks for a part's bones)
        bool may_new_part = g.kind() == GameKind::Arceus && shared_body && !opt.shared_body && !opt.no_new_part;  // (below)
        bool flat_new = opt.flat_new < 0 ? g.kind() == GameKind::Arceus && rf.part.empty() && !may_new_part : opt.flat_new > 0;
        int attach = opt.attach.empty() ? default_attach_bone(sk) : sk.find(opt.attach);
        if (attach < 0) { err = "no bone " + opt.attach + " to put the new bones under"; return false; }
        std::vector<int> made;
        for (int n : order) {
            const std::string &name = rig.nodes[(size_t)n].name;
            if (opt.bones == 1 && sk.find(name) >= 0) { joint_bone[name] = sk.find(name); continue; }
            // its parent: the nearest joint above it that is (now) a bone. Arceus: every new bone hangs from "origin" -
            // a motion's track for a new bone is applied there whatever its parent (a flag under the tail came out
            // detached; parts of a custom chain thrown apart; all under "origin" right - in game), so the bone it
            // should move with is remembered (follow) and its motion baked into the tracks
            bool flat = flat_new;
            int parent = -1;
            for (int p = rig.nodes[(size_t)n].parent; p >= 0 && parent < 0; p = rig.nodes[(size_t)p].parent) {
                auto it = joint_bone.find(rig.nodes[(size_t)p].name);
                if (rig.nodes[(size_t)p].joint && it != joint_bone.end()) parent = it->second;
            }
            if (parent < 0) parent = attach;
            if (flat && parent != attach) follow[name] = sk.bones[(size_t)parent].name, parent = attach;  // (moves with it: baked)
            float w[16];
            std::memcpy(w, rig.nodes[(size_t)n].world, 64);
            for (int c = 12; c < 15; c++) w[c] *= opt.scale;
            std::string bname = name;
            if (sk.find(bname) >= 0) bname += "_cm";
            for (int k = 2; sk.find(bname) >= 0; k++) bname = name + "_cm" + std::to_string(k);
            joint_bone[name] = add_bone(sk, bname, parent, w, true);
            made.push_back(joint_bone[name]);
        }
        if (!made.empty() && shared_body && !opt.shared_body) {
            // (a part with no skeleton of its own: the new bones go into the body every character shares - its new
            // joints must stay below the palette slots the other parts worn on it take)
            std::string who;
            int floor = palette_floor(g, mf.skeleton, &who);
            if ((int)sk.inverse_bind.size() > floor && g.kind() == GameKind::Arceus && !opt.no_new_part &&
                (int)(sk.inverse_bind.size() - made.size()) <= kArceusPartPalette) {
                // (Arceus: a skeleton of its own for the part instead - the new bones' joints at the outfits' palette
                // slot, past the face's; the model names it)
                size_t j0 = sk.inverse_bind.size() - made.size();
                std::vector<std::vector<float>> ib(sk.inverse_bind.begin(), sk.inverse_bind.begin() + (long)j0);
                std::vector<int> jb(sk.joint_bone.begin(), sk.joint_bone.begin() + (long)j0);
                ib.resize((size_t)kArceusPartPalette, std::vector<float>(16, 0.0f)), jb.resize((size_t)kArceusPartPalette, -1);
                for (size_t k = 0; k < made.size(); k++) {
                    Bone &b = sk.bones[(size_t)made[k]];
                    ib.push_back(sk.inverse_bind[(size_t)b.joint]), jb.push_back(made[k]);
                    b.joint = kArceusPartPalette + (int)k;
                }
                sk.inverse_bind = std::move(ib), sk.joint_bone = std::move(jb);
                std::string dir = path_dir(trmdl), stem = trmdl.substr(dir.size());
                stem.resize(stem.size() - 6);
                rf.part = dir + stem + ".trskl";
                part = Skeleton();
                part.palette_offset = kArceusPartPalette;
                new_part_skeleton = true;
                out.notes.push_back(trmdl.substr(trmdl.rfind('/') + 1) + " had no skeleton of its own: it gets one (" + stem + ".trskl, palette " +
                                    std::to_string(kArceusPartPalette) + "+), the shared body stays as it is");
            } else if ((int)sk.inverse_bind.size() > floor) {
                err = trmdl + " has no skeleton of its own: its new bones would go into the body every character shares (" + mf.skeleton +
                      "), and their joints (to " + std::to_string(sk.inverse_bind.size() - 1) + ") into the palette slots from " +
                      std::to_string(floor) + " that " + who + " takes. Import onto a part with a skeleton of its own (palettes lists them), or keep the bones";
                return false;
            }
            else out.notes.push_back("the new bones are the body's (" + mf.skeleton.substr(mf.skeleton.rfind('/') + 1) + ", shared by every character on it; joints below " +
                                     (floor == INT32_MAX ? std::string("any part's") : std::to_string(floor)) + ")");
        }
        if ((int)sk.inverse_bind.size() > kMaxJoints) {
            err = "the skeleton would have " + std::to_string(sk.inverse_bind.size()) + " joints (at most " + std::to_string(kMaxJoints) + ")";
            return false;
        }
        if (!made.empty()) {
            std::string list;
            for (size_t i = 0; i < made.size() && i < 12; i++) list += (i ? ", " : "") + sk.bones[(size_t)made[i]].name;
            if (made.size() > 12) list += "...";
            out.notes.push_back(std::to_string(made.size()) + " new bones (" + std::to_string(sk.inverse_bind.size()) + " joints now): " + list);
        }
    }
    auto bone_of = [&](const std::string &jn) {  // a file joint's bone (-1: none)
        auto it = joint_bone.find(jn);
        return it != joint_bone.end() ? it->second : opt.bones == 2 ? -1 : sk.find(jn);
    };
    // joints' bind positions (for weights the file didn't bring)
    std::vector<std::array<float, 3>> joint_at;
    if (has_sk)
        for (size_t j = 0; j < sk.inverse_bind.size(); j++) {
            float w[16];
            if (!mat_invert(sk.inverse_bind[j].data(), w)) w[12] = w[13] = w[14] = 0;
            if (j < sk.joint_bone.size() && sk.joint_bone[j] < 0) w[12] = w[13] = w[14] = 1e9f;  // (another part's slot)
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
                int b = bone_of(ip.skin_joints[k]);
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
    std::map<std::string, std::string> used_materials;  // game material -> the file's (the most detailed LOD's)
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
        size_t filled = 0;
        for (size_t si = 0; si < m.shapes.size(); si++) filled += !to[si].empty();
        for (size_t si = 0; si < m.shapes.size(); si++) {
            Shape &s = m.shapes[si];
            if (to[si].empty() && opt.keep_unmatched) continue;
            if (to[si].empty() && opt.new_parts && opt.drop_unused && filled) { s.dropped = true; continue; }  // (an emptied shape: out)
            // the parts' triangles: imported primitives by material name
            std::vector<std::vector<uint32_t>> part_idx(s.parts.size());
            std::vector<std::vector<float>> data(s.attrs.size());
            uint32_t nv = 0;
            bool skinned_shape = s.find(7) && s.find(8);
            for (const Prepared *p : to[si]) {
                size_t part = s.parts.size();
                for (size_t k = 0; k < s.parts.size(); k++) if (s.parts[k].material == p->p->material) { part = k; break; }
                if (part == s.parts.size() && opt.new_parts && !s.parts.empty()) {
                    ShapePart np;
                    np.material = p->p->material, np.added = true;
                    s.parts.push_back(np), part_idx.emplace_back();
                } else if (part == s.parts.size()) part = 0;
                if (li == 0 && part < s.parts.size()) used_materials.emplace(s.parts[part].material, p->p->material);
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
            if (opt.new_parts && opt.drop_unused) {  // (parts nothing went to: out of the mesh - at least one kept)
                size_t used = 0;
                for (size_t k = 0; k < s.parts.size(); k++) used += !part_idx[k].empty();
                for (size_t k = 0; k < s.parts.size() && used; k++)
                    if (part_idx[k].empty() && !s.parts[k].added) s.parts[k].dropped = true;
            }
            for (size_t k = 0; k < s.parts.size(); k++)
                if (part_idx[k].empty() && !s.parts[k].dropped) {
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
                if (const std::vector<float> *pos = s.dropped ? nullptr : s.find(1))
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
    if (sk.bones.size() > bones_before && !rf.part.empty()) {
        // a part's new bones: into its own skeleton - parents of its own by index, the body's by name (field 6), joints
        // counted from its palette offset
        Skeleton p2 = part;
        for (size_t c = bones_before; c < sk.bones.size(); c++) {
            Bone b = sk.bones[c];
            int pc = b.parent;
            int pp = pc >= 0 ? p2.find(sk.bones[(size_t)pc].name) : -1;
            if (pp >= 0) b.parent = pp, b.parent_name.clear();
            else b.parent = -1, b.parent_name = pc >= 0 ? sk.bones[(size_t)pc].name : "";
            int gj = b.joint;
            b.joint = gj - part.palette_offset;
            b.at[0] = b.at[1] = b.at[2] = -1;
            if (gj < 0 || b.joint != (int)p2.inverse_bind.size()) { err = "bone " + b.name + ": its joint isn't the part's next"; return false; }
            p2.inverse_bind.push_back(sk.inverse_bind[(size_t)gj]);
            p2.joint_bone.push_back((int)p2.bones.size());
            p2.bones.push_back(b);
        }
        Bytes pkb;
        if (new_part_skeleton) {
            out.needs_part_set = true;
            if (!make_part_skeleton(p2, pkb, err)) { err = rf.part + ": " + err; return false; }
            bool named = false;
            for (auto &[path, data] : out.files)  // (the model names its new skeleton)
                if (path == trmdl) {
                    Bytes md2;
                    if (!trmdl_with_skeleton(data, rf.part.substr(rf.part.rfind('/') + 1), md2, err)) return false;
                    data = std::move(md2), named = true;
                }
            if (!named) {
                Bytes md2;
                if (!trmdl_with_skeleton(mf.data, rf.part.substr(rf.part.rfind('/') + 1), md2, err)) return false;
                out.files.emplace_back(trmdl, std::move(md2));
            }
        } else if (!write_skeleton(p2, pkb, err)) { err = rf.part + ": " + err; return false; }
        if (!rf.part_motions.empty()) {  // (the part's own motion set: its node list and motions take the new bones)
            std::pair<std::string, Bytes> tl;
            std::string e2;
            if (tracl_with_nodes(g, rf.part_motions, pkb, tl, e2)) out.files.push_back(std::move(tl));
            else if (!e2.empty()) out.notes.push_back("part motion layers: " + e2);
            RigFiles prf;
            prf.skeleton = rf.part, prf.motions = rf.part_motions, prf.sets = {rf.part_motions};
            std::vector<std::pair<std::string, Bytes>> mo;
            if (motions_with_new_bones(g, prf, pkb, mo, e2, {})) {
                if (!mo.empty()) out.notes.push_back(std::to_string(mo.size()) + " of the part's own motions given rest tracks (import an animation into \"part\" to move them)");
                for (auto &m : mo) out.files.push_back(std::move(m));
            } else if (!e2.empty()) out.notes.push_back("part motions: " + e2);
        }
        out.files.emplace_back(rf.part, std::move(pkb));
        out.notes.push_back("the new bones are the part's (" + rf.part.substr(rf.part.rfind('/') + 1) + ", palette " +
                            std::to_string(part.palette_offset) + "+): they follow the bones they hang from");
    } else if (sk.bones.size() > bones_before) {
        Bytes skb;
        if (!write_skeleton(sk, skb, err)) { err = mf.skeleton + ": " + err; return false; }
        std::pair<std::string, Bytes> tl;  // (the motions' node list: the new bones in it, or they won't move)
        std::string e2;
        for (const std::string &set : rf.sets) {
            tl = {}, e2.clear();
            if (tracl_with_nodes(g, set, skb, tl, e2)) out.files.push_back(std::move(tl));
            else if (!e2.empty()) out.notes.push_back("motion layers: " + e2 + " (the new bones won't follow motions)");
        }
        if (rf.sets.size() > 1) out.notes.push_back(std::to_string(rf.sets.size()) + " motion sets (every character wearing it)");
        std::vector<std::pair<std::string, Bytes>> mo;  // (every motion: the new bones held at rest, until an animation is imported)
        std::map<std::string, std::string> fol;  // (by the new bones' names in the skeleton)
        for (auto &[fn, pn] : follow)
            if (auto it = joint_bone.find(fn); it != joint_bone.end()) fol[sk.bones[(size_t)it->second].name] = pn;
        if (motions_with_new_bones(g, rf, skb, mo, e2, fol)) {
            if (!mo.empty()) out.notes.push_back(std::to_string(mo.size()) + " motions given rest tracks for the new bones (import an animation to move them)");
            for (auto &m : mo) out.files.push_back(std::move(m));
        } else if (!e2.empty()) out.notes.push_back("motions: " + e2);
        out.files.emplace_back(mf.skeleton, std::move(skb));
    }
    if (opt.textures && !in.rig.images.empty()) import_textures(g, trmdl, in, used_materials, out);
    if (unmapped) out.notes.push_back(std::to_string(unmapped) + " weights went to the nearest joint");
    out.notes.insert(out.notes.begin(), std::to_string(in.prims.size()) + " meshes, " + std::to_string(total_tris) + " triangles into " +
                                            std::to_string(mf.meshes.size()) + " LOD(s) of " + trmdl);
    return true;
}

bool finish_import(Game &g, const std::string &trmdl, const ImportResult &r, std::vector<std::string> &notes, std::string &err) {
    if (!r.needs_part_set) return true;
    if (!rig_files(g, trmdl).part_motions.empty()) return true;  // (an earlier import made it)
    std::string like = like_part_model(g, trmdl);
    if (like.empty()) { err = "no part of its kind has a motion set to copy for it (the game would hang at the title)"; return false; }
    notes.push_back("its own motion set, like " + like.substr(like.rfind('/') + 1) + "'s:");
    return make_part_set(g, trmdl, like, notes, err);
}

}  // namespace ls
