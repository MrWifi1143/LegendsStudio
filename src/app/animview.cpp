#include "animview.h"
#include "../formats/rig.h"

#include <set>

#include "../formats/npc.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

#include "../formats/level.h"
#include "gl.h"
#include "undo.h"
#include "imgui.h"

namespace ls {

void AnimView::ensure_gl() {
    if (vao_) return;
    shader_.ensure();
    ls_glGenVertexArrays(1, &vao_);
    ls_glGenBuffers(1, &vbo_);
    ls_glGenBuffers(1, &uv_vbo_);
    ls_glGenBuffers(1, &ibo_);
    ls_glBindVertexArray(vao_);
    ls_glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    ls_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo_);
    const int loc[3] = {0, 1, 3};  // position, normal, colour (the uvs in their own buffer, attribute 2)
    for (int a = 0; a < 3; a++) {
        ls_glEnableVertexAttribArray(loc[a]);
        ls_glVertexAttribPointer(loc[a], 3, GL_FLOAT, GL_FALSE, 36, (void *)(intptr_t)(a * 12));
    }
    ls_glBindBuffer(GL_ARRAY_BUFFER, uv_vbo_);
    ls_glEnableVertexAttribArray(2);
    ls_glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
    ls_glBindVertexArray(0);
}

void AnimView::ensure_target(int w, int h) {
    if (fbo_ && w == tw_ && h == th_) return;
    if (!fbo_) ls_glGenFramebuffers(1, &fbo_), glGenTextures(1, &tex_), ls_glGenRenderbuffers(1, &depth_);
    tw_ = w, th_ = h;
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    ls_glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    ls_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    ls_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
    ls_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static bool read_path(Game &g, const std::string &p, Bytes &out, std::string &err) {
    int i = g.find(fnv1a64(p));
    if (i < 0) { err = "no file " + p; return false; }
    return g.read(g.files()[i], out, err);
}

bool AnimView::open(Game &g, const std::string &path, std::string &err) {
    game_ = &g;
    undo_stack().drop(UndoOwner::Anim);
    gen_++;
    Model m;
    if (!load_model(g, path, m, err)) return false;
    Bytes sb;
    Skeleton sk;  // (a model without one is shown as it is: a prop)
    // a character's part (its own skeleton a palette slice, or none): the body's skeleton with it attached - its
    // blend indices count those; shown and animated with the characters' motions, the skeleton itself read-only
    RigFiles rf;
    bool chara_part = false;
    if (path.find("chara/data/cc/") != std::string::npos || path.find("ik_chara/model_cc") != std::string::npos) {
        rf = rig_files(g, path);
        chara_part = !rf.skeleton.empty() && (!rf.part.empty() || m.skeleton.empty());
    }
    if (chara_part) {
        if (!rig_skeleton(g, rf, sk, nullptr, err)) return false;
    } else if (!m.skeleton.empty() && (!read_path(g, m.skeleton, sb, err) || !sk.parse(sb, err))) return false;
    model_ = std::move(m);
    skel_ = std::move(sk);
    materials_.clear();
    mat_files_.clear(), mat_dirty_.clear();
    load_materials(g, path, materials_, err);
    err.clear();
    part_mats_.clear();
    for (const MeshPart &p : model_.parts) {
        auto it = materials_.find(p.material);
        part_mats_.push_back(draw_material(it == materials_.end() ? nullptr : &it->second, p.material));
    }
    {   // (Z-A Pokemon: the shiny's own material files, its .trmmt's "rare" variation)
        rare_mtr_.clear(), shiny_ = false;
        std::string stem = path.substr(path.rfind('/') + 1);
        Bytes mb;
        std::string e2;
        if (stem.size() > 6 && read_path(g, path_dir(path) + stem.substr(0, stem.size() - 6) + ".trmmt", mb, e2)) {
            NpcPart rp;
            static const std::map<std::string, int> none;
            apply_trmmt(mb, "rare", none, rp, path_dir(path));
            fb::Table mr = fb::Table::root(fb::Buf{mb.data(), mb.size()});
            fb::Vec vars = mr.vec(2);
            for (uint32_t a = 0; a < vars.count && vars.fits(4); a++)
                if (vars.table(a).string(0) == "rare") rare_mtr_ = rp.materials;
        }
    }
    {   // (Z-A: the meshes its idle's .tracm hides - a Pokemon's other ears...)
        std::set<std::string> hide;
        std::string stem = path.substr(path.rfind('/') + 1);
        if (stem.size() > 6) tracm_hidden(g, path_dir(path) + stem.substr(0, stem.size() - 6) + "_00000_defaultwait01_loop.tranm", hide);
        part_hidden_.assign(model_.parts.size(), false);
        for (size_t k = 0; k < model_.parts.size(); k++) part_hidden_[k] = hide.count(model_.parts[k].shape) > 0;
    }
    uv_dirty_ = true;
    if (std::getenv("LS_SHINY") && !rare_mtr_.empty()) set_shiny(g, true);  // (tests)
    skel_path_ = chara_part ? "" : model_.skeleton;  // ("": not saved - a part's combined skeleton)
    model_path_ = path;
    skel_dirty_ = false;
    kids_.assign(skel_.bones.size(), {});
    for (size_t i = 0; i < skel_.bones.size(); i++)
        if (skel_.bones[i].parent >= 0) kids_[skel_.bones[i].parent].push_back((int)i);
    anims_.clear();
    if (!skel_.bones.empty()) find_anims(g, path);
    if (chara_part)  // (the characters' motions)
        for (const std::string &set : rf.sets)
            for (const std::string &mp : motion_set_motions(g, set))
                if (int fi = g.find(fnv1a64(mp)); fi >= 0) {
                    Anim a;
                    a.file = fi, a.label = mp.substr(mp.rfind('/') + 1);
                    anims_.push_back(std::move(a));
                }
    anim_ = -1, frame_ = 0, sel_ = -1;
    float lo = INFINITY, hi = -INFINITY, sz = 0;
    for (size_t i = 0; i + 2 < model_.pos.size(); i += 3) lo = std::min(lo, model_.pos[i + 1]), hi = std::max(hi, model_.pos[i + 1]);
    for (int c = 0; c < 3; c++) sz = std::max(sz, model_.hi[c] - model_.lo[c]);
    target_[0] = (model_.lo[0] + model_.hi[0]) / 2, target_[1] = (lo + hi) / 2, target_[2] = (model_.lo[2] + model_.hi[2]) / 2;
    dist_ = std::max(sz * 1.8f, 0.2f);
    if (const char *y = std::getenv("LS_ANIM_YAW")) yaw_ = (float)std::atof(y);  // (tests: the view from another side, radians)
    if (!anims_.empty()) {  // (start on a "wait" / idle loop when there is one)
        int pick = 0;
        for (size_t i = 0; i < anims_.size(); i++) if (anims_[i].label.find("wait") != std::string::npos) { pick = (int)i; break; }
        if (load_anim(g, pick) >= 0) anim_ = pick;
    }
    status = std::to_string(skel_.bones.size()) + " bones, " + std::to_string(skel_.inverse_bind.size()) + " joints, " +
             std::to_string(anims_.size()) + " animations" + (skel_.bones.empty() ? " (no skeleton: a prop)" : model_.joints.empty() ? " (mesh not skinned)" : "");
    focus_frames_ = 6;
    pose();
    return true;
}

bool AnimView::select_bone(const std::string &name) {
    sel_ = skel_.find(name);
    return sel_ >= 0;
}

// "pm0025_00_00_00000_defaultwait01_loop.tranm" -> "_00000_defaultwait01_loop.tranm" (the part every species shares)
static std::string anim_suffix(const std::string &path) {
    std::string b = path.substr(path.rfind('/') + 1);
    if (b.size() < 20 || b.compare(0, 2, "pm") || b[6] != '_' || b[9] != '_' || b[12] != '_' ||
        b.compare(b.size() - 6, 6, ".tranm"))
        return "";
    return b.substr(12);
}

// The model's animations: the .tranm files in its folder (Z-A) or in the anm folder beside its mdl folder (Arceus).
// Arceus packs a Pokemon's files into one .gfpak whose names are mostly unknown: the names other Pokemon's
// animations have are tried for this one, and what still has no name is read and kept when it is an animation of
// this skeleton.
void AnimView::find_anims(Game &g, const std::string &path) {
    anims_.clear();
    names_learnt = 0;
    std::string dir = path_dir(path), anm = path_normalize(dir + "../anm") + "/";
    std::string base = path.substr(dir.size()), stem = base.substr(0, base.rfind('.'));
    int mi = g.find(fnv1a64(path));
    int box = mi >= 0 ? g.files()[mi].container : -1;
    if (box >= 0) {
        std::unordered_set<std::string> sufs;
        for (const FileRef &f : g.files())
            if (!f.path.empty()) if (std::string x = anim_suffix(f.path); !x.empty()) sufs.insert(x);
        for (const std::string &h : hint_names) if (std::string x = anim_suffix(h); !x.empty()) sufs.insert(x);
        for (const std::string &x : sufs) {
            std::string p = anm + stem + x;
            int fi = g.find(fnv1a64(p));
            if (fi >= 0 && g.files()[fi].path.empty()) g.names().add(p), names_learnt++;
        }
        if (names_learnt) g.refresh_names();
    }
    auto in = [](const std::string &p, const std::string &d) {
        return p.size() > d.size() + 6 && p.rfind(d, 0) == 0 && p.find('/', d.size()) == std::string::npos &&
               p.compare(p.size() - 6, 6, ".tranm") == 0;
    };
    const std::vector<FileRef> &fs = g.files();
    for (size_t i = 0; i < fs.size(); i++)
        if (!fs[i].path.empty() && (in(fs[i].path, dir) || in(fs[i].path, anm))) {
            Anim a;
            a.file = (int)i, a.label = fs[i].path.substr(fs[i].path.rfind('/') + 1);
            anims_.push_back(std::move(a));
        }
    std::sort(anims_.begin(), anims_.end(), [](const Anim &x, const Anim &y) { return x.label < y.label; });
    if (box < 0) return;
    for (size_t i = 0; i < fs.size(); i++) {  // (the pack's unnamed files that are animations of this skeleton)
        if (fs[i].container != box || !fs[i].path.empty()) continue;
        Bytes b;
        std::string err;
        auto a = std::make_unique<Animation>();
        if (!g.read(fs[i], b, err) || b.size() < 16 || !a->parse(b, err) || a->tracks.empty() || !a->frames) continue;
        size_t known = 0;
        for (const BoneTrack &t : a->tracks) known += skel_.find(t.bone) >= 0;
        if (known * 2 < a->tracks.size()) continue;
        Anim e;
        e.file = (int)i, e.label = "#" + hex64(fs[i].hash) + " (" + std::to_string(a->frames) + " frames)";
        a->name = e.label;
        e.a = std::move(a);
        anims_.push_back(std::move(e));
    }
}

int AnimView::load_anim(Game &g, int i) {
    if (i < 0 || i >= (int)anims_.size()) return -1;
    if (anims_[i].a) return i;
    Bytes b;
    std::string err;
    auto a = std::make_unique<Animation>();
    if (!g.read(g.files()[anims_[i].file], b, err) || !a->parse(b, err)) { status = anims_[i].label + ": " + err; return -1; }
    a->name = anims_[i].label;
    anims_[i].a = std::move(a);
    return i;
}

void AnimView::pose() {
    const Animation *a = anim_ >= 0 ? anims_[anim_].a.get() : nullptr;
    evaluate_pose(skel_, a, frame_, world_);
    skin_matrices(skel_, world_, skin_);
}

static void view_proj(float yaw, float pitch, float dist, const float target[3], int w, int h, float out[16]) {
    float eye[3] = {target[0] + dist * std::cos(pitch) * std::sin(yaw), target[1] + dist * std::sin(pitch),
                    target[2] + dist * std::cos(pitch) * std::cos(yaw)};
    float f[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]}, l = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float &x : f) x /= l;
    float s[3] = {f[1] * 0 - f[2] * 1, f[2] * 0 - f[0] * 0, f[0] * 1 - f[1] * 0};
    float sl = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (float &x : s) x /= sl;
    float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    float v[16], p[16];
    mat_identity(v);
    v[0] = s[0], v[4] = s[1], v[8] = s[2], v[1] = u[0], v[5] = u[1], v[9] = u[2], v[2] = -f[0], v[6] = -f[1], v[10] = -f[2];
    v[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    v[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    v[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
    float n = dist * 0.01f, fr = dist * 100, a = (float)w / (float)std::max(h, 1), t = 1.0f / std::tan(0.5f * 45.0f * 3.14159265f / 180);
    std::memset(p, 0, 64);
    p[0] = t / a, p[5] = t, p[10] = (fr + n) / (n - fr), p[11] = -1, p[14] = 2 * fr * n / (n - fr);
    mat_mul(p, v, out);
}

static void heat(float w, float c[3]) {  // 0 blue .. 1 red
    w = std::clamp(w, 0.0f, 1.0f);
    c[0] = std::clamp(w * 2 - 0.5f, 0.0f, 1.0f) * 0.9f + 0.1f;
    c[1] = (1 - std::fabs(w * 2 - 1)) * 0.8f + 0.1f;
    c[2] = std::clamp(1.5f - w * 2, 0.0f, 1.0f) * 0.9f + 0.1f;
}

void AnimView::draw(int w, int h) {
    ensure_target(w, h);
    size_t nv = model_.pos.size() / 3;
    bool skinned = !model_.joints.empty() && !skin_.empty();
    int sel_joint = sel_ >= 0 ? skel_.bones[sel_].joint : -1;
    std::vector<float> v(nv * 9);
    for (size_t i = 0; i < nv; i++) {
        const float *p = &model_.pos[i * 3], *n = &model_.nrm[i * 3];
        float P[3] = {0, 0, 0}, N[3] = {0, 0, 0}, wsel = 0, wsum = 0;
        if (skinned) {
            for (int k = 0; k < 4; k++) {
                float wt = model_.weights[i * 4 + k];
                int j = model_.joints[i * 4 + k];
                if (wt <= 0 || j * 16 + 15 >= (int)skin_.size()) continue;
                const float *M = &skin_[j * 16];
                for (int r = 0; r < 3; r++) {
                    P[r] += wt * (M[r] * p[0] + M[4 + r] * p[1] + M[8 + r] * p[2] + M[12 + r]);
                    N[r] += wt * (M[r] * n[0] + M[4 + r] * n[1] + M[8 + r] * n[2]);
                }
                wsum += wt;
                if (j == sel_joint) wsel += wt;
            }
        }
        if (wsum <= 0) std::memcpy(P, p, 12), std::memcpy(N, n, 12);
        float c[3] = {0.78f, 0.78f, 0.8f};
        if (show_weights_ && sel_joint >= 0) heat(wsel, c);
        std::memcpy(&v[i * 9], P, 12), std::memcpy(&v[i * 9 + 3], N, 12), std::memcpy(&v[i * 9 + 6], c, 12);
    }
    // bones: a line from each bone to its parent, the selected one and its children bright
    std::vector<float> lines;
    if (show_bones_)
        for (size_t i = 0; i < skel_.bones.size(); i++) {
            int p = skel_.bones[i].parent;
            if (p < 0) continue;
            bool hi = (int)i == sel_ || p == sel_;
            float c[3] = {hi ? 1.0f : 1.0f, hi ? 0.8f : 0.45f, hi ? 0.2f : 0.1f};
            for (int e : {p, (int)i}) {
                lines.insert(lines.end(), {world_[e * 16 + 12], world_[e * 16 + 13], world_[e * 16 + 14], 0, 0, 0});
                lines.insert(lines.end(), c, c + 3);
            }
        }
    ls_glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, w, h);
    glClearColor(0.13f, 0.14f, 0.17f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    float mvp[16];
    view_proj(yaw_, pitch_, dist_, target_, w, h, mvp);
    shader_.use(mvp, nullptr);
    float eye[3] = {target_[0] + dist_ * std::cos(pitch_) * std::sin(yaw_), target_[1] + dist_ * std::sin(pitch_),
                    target_[2] + dist_ * std::cos(pitch_) * std::cos(yaw_)};
    shader_.set_view(eye, 0);
    ls_glBindVertexArray(vao_);
    if (uv_dirty_) {  // (the uvs don't move: once per model)
        std::vector<float> uv = model_.uv;
        uv.resize(nv * 2, 0.0f);
        ls_glBindBuffer(GL_ARRAY_BUFFER, uv_vbo_);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(uv.size() * 4), uv.data(), GL_STATIC_DRAW);
        uv_dirty_ = false;
    }
    ls_glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    if (show_mesh_) {
        glEnable(GL_DEPTH_TEST);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(v.size() * 4), v.data(), GL_STREAM_DRAW);
        ls_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo_);
        ls_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (long)(model_.idx.size() * 4), model_.idx.data(), GL_STREAM_DRAW);
        if ((show_weights_ && sel_joint >= 0) || model_.parts.empty()) {
            shader_.set_vertex_colors();
            glDrawElements(GL_TRIANGLES, (int)model_.idx.size(), GL_UNSIGNED_INT, nullptr);
        } else
            for (size_t k = 0; k < model_.parts.size(); k++) {
                const MeshPart &p = model_.parts[k];
                if (part_mats_[k].helper || (k < part_hidden_.size() && part_hidden_[k])) continue;
                shader_.set_material(part_mats_[k], textured_);
                glDrawElements(GL_TRIANGLES, (int)p.count, GL_UNSIGNED_INT, (void *)((size_t)p.first * 4));
            }
    }
    if (!lines.empty()) {  // (over the mesh)
        glDisable(GL_DEPTH_TEST);
        shader_.set_vertex_colors(false);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(lines.size() * 4), lines.data(), GL_STREAM_DRAW);
        glLineWidth(2);
        glDrawArrays(GL_LINES, 0, (int)(lines.size() / 9));
        glPointSize(5);
        glDrawArrays(GL_POINTS, 0, (int)(lines.size() / 9));
    }
    ls_glBindVertexArray(0);
    ls_glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void AnimView::bone_tree(int b) {
    const Bone &bo = skel_.bones[b];
    ImGuiTreeNodeFlags fl = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | (b == sel_ ? ImGuiTreeNodeFlags_Selected : 0);
    if (kids_[b].empty()) fl |= ImGuiTreeNodeFlags_Leaf;
    bool open = ImGui::TreeNodeEx((void *)(intptr_t)b, fl, "%s%s", bo.name.c_str(), bo.joint >= 0 ? "" : "  (no skinning)");
    if (ImGui::IsItemClicked()) sel_ = b;
    if (open) {
        for (int k : kids_[b]) bone_tree(k);
        ImGui::TreePop();
    }
}

static void quat_to_euler_deg(const float q[4], float e[3]) {  // R = Rz Ry Rx
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float sy = std::clamp(2 * (w * y - x * z), -1.0f, 1.0f);
    e[0] = std::atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)) * 57.29578f;
    e[1] = std::asin(sy) * 57.29578f;
    e[2] = std::atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)) * 57.29578f;
}

static void euler_deg_to_quat(const float e[3], float q[4]) {
    float r[3] = {e[0] / 57.29578f, e[1] / 57.29578f, e[2] / 57.29578f};
    float cx = std::cos(r[0] / 2), sx = std::sin(r[0] / 2), cy = std::cos(r[1] / 2), sy = std::sin(r[1] / 2);
    float cz = std::cos(r[2] / 2), sz = std::sin(r[2] / 2);
    q[0] = cz * cy * sx - sz * sy * cx, q[1] = cz * sy * cx + sz * cy * sx, q[2] = sz * cy * cx - cz * sy * sx, q[3] = cz * cy * cx + sz * sy * sx;
}

void AnimView::windows(Game &g) {
    // brought to the front over a few frames, one window per frame (one focus request a frame is kept, and a docked
    // window new this frame can't take it yet): Bone, Bones, then the view last so it keeps the keyboard
    int raise = focus_frames_ > 0 ? focus_frames_-- : 0;
    if (raise == 1 || raise == 2) ImGui::SetNextWindowFocus();
    ImGui::Begin("Animation");
    if (!is_open()) {
        ImGui::TextWrapped("Select a model (.trmdl) in Files and press \"Open in animation editor\".");
        ImGui::End();
        return;
    }
    ensure_gl();
    textures().pump(g, 8);
    Animation *a = anim_ >= 0 ? anims_[anim_].a.get() : nullptr;
    // animation picker + transport
    ImGui::SetNextItemWidth(320);
    if (ImGui::BeginCombo("##anim", a ? a->name.c_str() : "(rest pose)")) {
        if (ImGui::Selectable("(rest pose)", anim_ < 0)) anim_ = -1;
        for (size_t i = 0; i < anims_.size(); i++)
            if (ImGui::Selectable(anims_[i].label.c_str(), (int)i == anim_)) {
                int k = load_anim(g, (int)i);
                if (k >= 0) anim_ = k, frame_ = 0;
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button(playing_ ? "Pause" : "Play")) playing_ = !playing_;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::SliderFloat("speed", &speed_, 0.05f, 2.0f, "%.2fx");
    ImGui::SameLine();
    ImGui::Checkbox("Mesh", &show_mesh_);
    ImGui::SameLine();
    ImGui::Checkbox("Bones", &show_bones_);
    ImGui::SameLine();
    ImGui::Checkbox("Weights", &show_weights_);
    ImGui::SameLine();
    ImGui::Checkbox("Textures", &textured_);
    if (!rare_mtr_.empty() && game_) {
        ImGui::SameLine();
        bool sh = shiny_;
        if (ImGui::Checkbox("Shiny", &sh)) set_shiny(*game_, sh);
        ImGui::SetItemTooltip("Its rare colours: the materials its .trmmt's \"rare\" variation names");
    }
    ImGui::SameLine();
    if (ImGui::Button(" ? ")) want_controls = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Controls");
    a = anim_ >= 0 ? anims_[anim_].a.get() : nullptr;
    if (a && a->frames > 1) {
        if (playing_) {
            frame_ += ImGui::GetIO().DeltaTime * (float)a->fps * speed_;
            if (frame_ > (float)(a->frames - 1)) frame_ = a->loops ? std::fmod(frame_, (float)(a->frames - 1)) : (float)(a->frames - 1);
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderFloat("##frame", &frame_, 0, (float)(a->frames - 1), "frame %.1f")) playing_ = false;
    }
    ImGui::TextDisabled("%s  |  %s", model_path_.c_str(), status.c_str());
    pose();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    int w = std::max(16, (int)avail.x), h = std::max(16, (int)avail.y);
    draw(w, h);
    ImGui::Image((ImTextureID)(intptr_t)tex_, ImVec2((float)w, (float)h), ImVec2(0, 1), ImVec2(1, 0));
    if (ImGui::IsItemHovered()) {
        ImGuiIO &io = ImGui::GetIO();
        if (io.MouseWheel != 0) dist_ *= std::pow(0.88f, io.MouseWheel);
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0))
            yaw_ -= io.MouseDelta.x * 0.008f, pitch_ = std::clamp(pitch_ + io.MouseDelta.y * 0.008f, -1.5f, 1.5f);
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) target_[1] += io.MouseDelta.y * dist_ * 0.002f;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).x == 0 &&
            ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).y == 0) {  // a click: the bone nearest the cursor
            float mvp[16];
            view_proj(yaw_, pitch_, dist_, target_, w, h, mvp);
            ImVec2 o = ImGui::GetItemRectMin(), mp = io.MousePos;
            float best = 14 * 14;
            for (size_t b = 0; b < skel_.bones.size(); b++) {
                const float *p = &world_[b * 16 + 12];
                float c[4];
                for (int r = 0; r < 4; r++) c[r] = mvp[r] * p[0] + mvp[4 + r] * p[1] + mvp[8 + r] * p[2] + mvp[12 + r];
                if (c[3] <= 0) continue;
                float sx = o.x + (c[0] / c[3] * 0.5f + 0.5f) * w, sy = o.y + (0.5f - c[1] / c[3] * 0.5f) * h;
                float d = (sx - mp.x) * (sx - mp.x) + (sy - mp.y) * (sy - mp.y);
                if (d < best) best = d, sel_ = (int)b;
            }
        }
    }
    ImGui::End();

    if (raise == 3 || raise == 4) ImGui::SetNextWindowFocus();
    ImGui::Begin("Bones");
    for (size_t i = 0; i < skel_.bones.size(); i++)
        if (skel_.bones[i].parent < 0) bone_tree((int)i);
    ImGui::End();

    if (raise == 5 || raise == 6) ImGui::SetNextWindowFocus();
    ImGui::Begin("Bone", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (sel_ < 0) { ImGui::TextDisabled("Select a bone."); ImGui::End(); return; }
    Bone &b = skel_.bones[sel_];
    ImGui::Text("%s", b.name.c_str());
    ImGui::TextDisabled("parent %s, joint %d", b.parent >= 0 ? skel_.bones[b.parent].name.c_str() : "(none)", b.joint);
    int verts = 0;
    if (b.joint >= 0)
        for (size_t i = 0; i < model_.joints.size(); i++) verts += model_.joints[i] == b.joint && model_.weights[i] > 0;
    ImGui::TextDisabled("weights on %d vertices", verts);
    ImGui::SeparatorText("Rest pose (skeleton)");
    float s[3], r[3], t[3];
    std::memcpy(s, b.s, 12), std::memcpy(t, b.t, 12);
    for (int c = 0; c < 3; c++) r[c] = b.r[c] * 57.29578f;
    bool ch = ImGui::DragFloat3("Translation", t, 0.001f, 0, 0, "%.4f");
    ch |= ImGui::DragFloat3("Rotation", r, 0.2f, 0, 0, "%.2f deg");
    ch |= ImGui::DragFloat3("Scale", s, 0.005f);
    if (ch) {
        for (int c = 0; c < 3; c++) r[c] /= 57.29578f;
        note_bytes("skeleton", "pose " + b.name, skel_.file, [](AnimView &v, const Bytes &x) {
            Skeleton sk;
            std::string e;
            if (sk.parse(x, e)) v.skel_ = std::move(sk), v.skel_dirty_ = true;
        }, [](AnimView &v) { return v.skel_.file; });
        skel_.set_rest(sel_, s, r, t);
        skel_dirty_ = true;
    }
    if (a) {
        ImGui::SeparatorText("Animation keys");
        int ti = -1;
        for (size_t k = 0; k < a->tracks.size(); k++) if (a->tracks[k].bone == b.name) ti = (int)k;
        if (ti < 0) ImGui::TextDisabled("not animated (holds its rest pose)");
        else {
            RotTrack &rt = a->tracks[ti].r;
            size_t nk = rt.q.size() / 4;
            ImGui::TextDisabled("rotation: %zu value%s%s", nk, nk == 1 ? "" : "s", rt.frames.empty() ? (nk > 1 ? " (every frame)" : " (fixed)") : " (keyed)");
            // the key at or before the current frame
            size_t key = 0;
            if (!rt.frames.empty()) while (key + 1 < rt.frames.size() && rt.frames[key + 1] <= frame_) key++;
            else if (nk > 1) key = std::min((size_t)frame_, nk - 1);
            if (nk) {
                float e[3];
                quat_to_euler_deg(&rt.q[key * 4], e);
                ImGui::Text("key %zu (frame %d)", key, rt.frames.empty() ? (int)key : rt.frames[key]);
                if (ImGui::DragFloat3("Key rotation", e, 0.3f, 0, 0, "%.1f deg")) {
                    float q[4];
                    euler_deg_to_quat(e, q);
                    int ai = anim_;
                    note_bytes("anim " + std::to_string(ai), "key of " + b.name, a->file, [ai](AnimView &v, const Bytes &x) {
                        auto na = std::make_unique<Animation>();
                        std::string e;
                        if (ai < (int)v.anims_.size() && na->parse(x, e)) na->name = v.anims_[ai].label, v.anims_[ai].a = std::move(na), v.anims_[ai].dirty = true;
                    }, [ai](AnimView &v) { return ai < (int)v.anims_.size() && v.anims_[ai].a ? v.anims_[ai].a->file : Bytes(); });
                    if (a->set_rotation_key(ti, key, q)) anims_[anim_].dirty = true, playing_ = false;
                }
                if (!rt.frames.empty()) {
                    ImGui::TextDisabled("keys at frames:");
                    std::string fl;
                    for (uint16_t f : rt.frames) fl += std::to_string(f) + " ";
                    ImGui::TextWrapped("%s", fl.c_str());
                }
            }
        }
    }
    ImGui::End();
}

// thumbnails of a material's textures, its colours editable (written into the .trmtr on save)
void AnimView::textures_window() {
    if (focus_materials > 0 && --focus_materials == 0) ImGui::SetNextWindowFocus();  // (after the editor's own windows came up)
    ImGui::Begin("Materials", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (!is_open()) { ImGui::TextDisabled("Open a model in the animation editor."); ImGui::End(); return; }
    std::map<std::string, bool> shown;
    for (size_t k = 0; k < model_.parts.size(); k++) {
        const std::string &mn = model_.parts[k].material;
        if (shown[mn]) continue;
        shown[mn] = true;
        auto it = materials_.find(mn);
        if (!ImGui::CollapsingHeader((mn + (it == materials_.end() ? "  (no material found)" : "  (" + it->second.shader + ")")).c_str(),
                                     k == 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
            continue;
        if (it == materials_.end()) continue;
        Material &m = it->second;
        ImGui::PushID(mn.c_str());
        for (auto &[slot, path] : m.textures) {
            unsigned id = textures().get(path);
            const TexCache::Entry *e = textures().entry(path);
            if (id) ImGui::Image((ImTextureID)(intptr_t)id, ImVec2(56, 56));
            else ImGui::Dummy(ImVec2(56, 56));
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::Text("%s", slot.c_str());
            ImGui::TextDisabled("%s", path.substr(path.rfind('/') + 1).c_str());
            if (e && e->done && e->id) ImGui::TextDisabled("%ux%u %s, %u mips", e->w, e->h, e->format.c_str(), e->mips);
            else if (e && !e->err.empty()) ImGui::TextColored(ImVec4(1, .55f, .4f, 1), "%s", e->err.c_str());
            ImGui::PushID(slot.c_str());
            if (ImGui::SmallButton("Export PNG...")) want_export = path;
            ImGui::SameLine();
            if (ImGui::SmallButton("Replace with PNG...")) want_replace = path;
            ImGui::PopID();
            ImGui::EndGroup();
        }
        bool changed = false;
        for (auto &[key, at] : m.vec4_at) {
            bool color = key.find("Color") != std::string::npos;
            if (!color) continue;
            std::array<float, 4> &v = m.vec4s[key];
            if (ImGui::ColorEdit4(key.c_str(), v.data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)) {
                Bytes &f = mat_files_[m.file];
                if (f.empty()) {  // (the file as it is, read once)
                    int fi = game_ ? game_->find(fnv1a64(m.file)) : -1;
                    std::string err;
                    if (fi >= 0) game_->read(game_->files()[fi], f, err);
                }
                std::string file = m.file;
                note_bytes("material " + file, key + " of " + mn, f, [file](AnimView &w, const Bytes &x) { w.apply_material_file(file, x); },
                           [file](AnimView &w) { return w.mat_files_[file]; });
                if ((size_t)at + 16 <= f.size()) std::memcpy(&f[at], v.data(), 16), mat_dirty_[m.file] = true, changed = true;
            }
        }
        if (changed)
            for (size_t q = 0; q < model_.parts.size(); q++)
                if (model_.parts[q].material == mn) part_mats_[q] = draw_material(&m, mn);
        ImGui::PopID();
    }
    ImGui::End();
}

void AnimView::forget_texture(const std::string &path) { textures().forget(path); }

// an edit of one of the model's files is about to happen: those bytes are what undo puts back
void AnimView::note_bytes(const std::string &key, const std::string &label, const Bytes &before,
                          std::function<void(AnimView &, const Bytes &)> apply, std::function<Bytes(AnimView &)> now) {
    int gen = gen_;
    undo_stack().change(UndoOwner::Anim, "anim " + key, label,
        [this, gen, before, apply] { if (gen_ == gen) apply(*this, before); },
        [this, gen, apply, now] {
            Bytes after = now(*this);
            return std::function<void()>([this, gen, after, apply] { if (gen_ == gen) apply(*this, after); });
        });
}

void AnimView::apply_material_file(const std::string &file, const Bytes &b) {
    mat_files_[file] = b;
    mat_dirty_[file] = true;
    std::vector<Material> ms;
    std::string err;
    if (!parse_materials(b, file, ms, err)) return;
    for (Material &m : ms) {
        auto it = materials_.find(m.name);
        if (it != materials_.end() && it->second.file == file) it->second.vec4s = m.vec4s;
    }
    for (size_t q = 0; q < model_.parts.size(); q++) {
        auto it = materials_.find(model_.parts[q].material);
        part_mats_[q] = draw_material(it == materials_.end() ? nullptr : &it->second, model_.parts[q].material);
    }
}

bool AnimView::save(Game &g, std::string &err) {
    int saved = 0;
    auto put = [&](int fi, const Bytes &data) {
        if (fi < 0) return false;
        if (!g.write_mod(g.files()[fi], data, err)) return false;
        saved++;
        return true;
    };
    if (skel_dirty_ && skel_path_.empty()) { err = "a character part's skeleton is the body's with the part's: not saved here"; return false; }
    if (skel_dirty_) {
        int fi = g.find(fnv1a64(skel_path_));
        if (fi < 0) { err = "no file " + skel_path_; return false; }
        if (!put(fi, skel_.file)) return false;
        skel_dirty_ = false;
    }
    for (Anim &a : anims_)
        if (a.a && a.dirty) { if (!put(a.file, a.a->file)) return false; a.dirty = false; }
    for (auto &[path, d] : mat_dirty_)
        if (d) {
            int fi = g.find(fnv1a64(path));
            if (fi < 0) { err = "no file " + path; return false; }
            g.names().add(path);
            g.refresh_names();
            if (!put(fi, mat_files_[path])) return false;
            d = false;
        }
    status = std::to_string(saved) + " file(s) saved into the mod";
    return true;
}


void AnimView::set_shiny(Game &g, bool on) {
    shiny_ = on;
    materials_.clear();
    std::string err;
    if (on)
        for (const std::string &f : rare_mtr_) {
            Bytes mb;
            std::vector<Material> ms;
            if (read_path(g, f, mb, err) && parse_materials(mb, f, ms, err)) for (Material &m : ms) materials_.emplace(m.name, std::move(m));
        }
    else load_materials(g, model_path_, materials_, err);
    for (size_t q = 0; q < model_.parts.size() && q < part_mats_.size(); q++) {
        auto it = materials_.find(model_.parts[q].material);
        part_mats_[q] = draw_material(it == materials_.end() ? nullptr : &it->second, model_.parts[q].material);
    }
}

}  // namespace ls
