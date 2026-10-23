#include "levelview.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstring>

#include "imgui.h"
// (after imgui.h)
#include "ImGuizmo.h"
#include "gl.h"

namespace ls {

static const char *kVs = R"(#version 330 core
in vec3 a_pos;
in vec3 a_nrm;
uniform mat4 u_mvp, u_model;
out vec3 v_n;
void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_n = mat3(u_model) * a_nrm; }
)";
static const char *kFs = R"(#version 330 core
in vec3 v_n;
uniform vec4 u_color;
out vec4 o;
void main() {
    vec3 n = length(v_n) > 0.0 ? normalize(v_n) : vec3(0.0, 1.0, 0.0);
    float d = abs(dot(n, normalize(vec3(0.35, 1.0, 0.25))));  // (both sides: some meshes face inwards)
    o = vec4(u_color.rgb * (0.35 + 0.65 * d), 1.0);
}
)";

static unsigned compile(unsigned kind, const char *src, std::string &log) {
    unsigned s = ls_glCreateShader(kind);
    ls_glShaderSource(s, 1, &src, nullptr);
    ls_glCompileShader(s);
    int ok = 0;
    ls_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char b[1024]; ls_glGetShaderInfoLog(s, sizeof b, nullptr, b); log = b; }
    return s;
}

LevelView::~LevelView() {
    for (GpuModel &m : gpu_) if (m.ok) ls_glDeleteBuffers(1, &m.vbo), ls_glDeleteBuffers(1, &m.ibo), ls_glDeleteVertexArrays(1, &m.vao);
}

void LevelView::ensure_gl() {
    if (prog_) return;
    std::string log;
    unsigned vs = compile(GL_VERTEX_SHADER, kVs, log), fs = compile(GL_FRAGMENT_SHADER, kFs, log);
    prog_ = ls_glCreateProgram();
    ls_glAttachShader(prog_, vs);
    ls_glAttachShader(prog_, fs);
    ls_glBindAttribLocation(prog_, 0, "a_pos");
    ls_glBindAttribLocation(prog_, 1, "a_nrm");
    ls_glLinkProgram(prog_);
    u_mvp_ = ls_glGetUniformLocation(prog_, "u_mvp");
    u_model_ = ls_glGetUniformLocation(prog_, "u_model");
    u_color_ = ls_glGetUniformLocation(prog_, "u_color");
    if (!log.empty()) status = "shader: " + log;
}

void LevelView::ensure_target(int w, int h) {
    if (fbo_ && w == tw_ && h == th_) return;
    if (!fbo_) {
        ls_glGenFramebuffers(1, &fbo_);
        glGenTextures(1, &tex_);
        ls_glGenRenderbuffers(1, &depth_);
    }
    tw_ = w, th_ = h;
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ls_glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    ls_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    ls_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
    ls_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool LevelView::open(Game &g, const std::string &scene, std::string &err) {
    auto lv = std::make_unique<Level>();
    if (g.kind() == GameKind::Arceus ? !lv->load_area(g, scene, err) : !lv->load(g, scene, err)) return false;
    for (GpuModel &m : gpu_) if (m.ok) ls_glDeleteBuffers(1, &m.vbo), ls_glDeleteBuffers(1, &m.ibo), ls_glDeleteVertexArrays(1, &m.vao);
    gpu_.assign(lv->models.size(), GpuModel{});
    level_ = std::move(lv);
    sel_ = -1;
    // the camera on the middle of what's placed
    float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (const LevelObject &o : level_->objects)
        for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], o.world[12 + c]), hi[c] = std::max(hi[c], o.world[12 + c]);
    for (int c = 0; c < 3; c++) target_[c] = (lo[c] + hi[c]) / 2;
    float ext = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 10.0f});
    dist_ = ext * 1.2f;
    status = std::to_string(level_->objects.size()) + " objects, " + std::to_string(level_->models.size()) + " models";
    focus = true;
    return true;
}

void LevelView::upload_some(Game &g, int budget) {
    for (size_t i = 0; i < gpu_.size() && budget > 0; i++) {
        GpuModel &gm = gpu_[i];
        if (gm.tried) continue;
        gm.tried = true;
        budget--;
        Model m;
        std::string err;
        const std::string &mp = level_->models[i];
        if (!mp.empty() && mp[0] == '@') m = level_->inline_models[std::stoi(mp.substr(1))];
        else if (!load_model(g, mp, m, err)) { level_->warnings.push_back(err); continue; }
        std::vector<float> v(m.pos.size() * 2);
        for (size_t k = 0; k < m.pos.size() / 3; k++) {
            std::memcpy(&v[k * 6], &m.pos[k * 3], 12);
            std::memcpy(&v[k * 6 + 3], &m.nrm[k * 3], 12);
        }
        ls_glGenVertexArrays(1, &gm.vao);
        ls_glBindVertexArray(gm.vao);
        ls_glGenBuffers(1, &gm.vbo);
        ls_glBindBuffer(GL_ARRAY_BUFFER, gm.vbo);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(v.size() * 4), v.data(), GL_STATIC_DRAW);
        ls_glGenBuffers(1, &gm.ibo);
        ls_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gm.ibo);
        ls_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (long)(m.idx.size() * 4), m.idx.data(), GL_STATIC_DRAW);
        ls_glEnableVertexAttribArray(0);
        ls_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void *)0);
        ls_glEnableVertexAttribArray(1);
        ls_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void *)12);
        ls_glBindVertexArray(0);
        gm.count = (int)m.idx.size();
        for (const MeshPart &p : m.parts) {  // a colour per material; shadow casters, occluders and the like flagged
            GpuPart gp{(int)p.first, (int)p.count, {0, 0, 0}};
            uint32_t h = (uint32_t)fnv1a64(p.material);
            gp.color[0] = 0.5f + (h & 255) / 255.0f * 0.4f;
            gp.color[1] = 0.5f + ((h >> 8) & 255) / 255.0f * 0.4f;
            gp.color[2] = 0.5f + ((h >> 16) & 255) / 255.0f * 0.4f;
            std::string mn = p.material;
            for (char &ch : mn) ch = (char)std::tolower((unsigned char)ch);
            bool helper = false;
            for (const char *k : {"shadow", "dither", "occlu", "_col", "mask", "invisible", "hologram", "glare", "light"})
                helper |= mn.find(k) != std::string::npos;
            if (helper) gp.color[0] = -1;  // (drawn only with "helpers")
            gm.parts.push_back(gp);
        }
        if (gm.parts.empty()) gm.parts.push_back(GpuPart{0, gm.count, {0.7f, 0.7f, 0.72f}});
        std::memcpy(gm.lo, m.lo, 12);
        std::memcpy(gm.hi, m.hi, 12);
        gm.ok = true;
    }
}

static void look_at(const float eye[3], const float at[3], float m[16]) {
    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float &x : f) x /= fl;
    float up[3] = {0, 1, 0}, s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    float sl = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (float &x : s) x /= sl;
    float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    mat_identity(m);
    m[0] = s[0], m[4] = s[1], m[8] = s[2];
    m[1] = u[0], m[5] = u[1], m[9] = u[2];
    m[2] = -f[0], m[6] = -f[1], m[10] = -f[2];
    m[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    m[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
}

void LevelView::view_proj(int w, int h, float view[16], float proj[16]) {
    float eye[3] = {target_[0] + dist_ * std::cos(pitch_) * std::sin(yaw_), target_[1] + dist_ * std::sin(pitch_),
                    target_[2] + dist_ * std::cos(pitch_) * std::cos(yaw_)};
    look_at(eye, target_, view);
    float n = std::max(0.05f, dist_ * 0.002f), fr = std::max(5000.0f, dist_ * 20), a = (float)w / (float)std::max(h, 1);
    float t = 1.0f / std::tan(0.5f * 60.0f * 3.14159265f / 180.0f);
    std::memset(proj, 0, 64);
    proj[0] = t / a, proj[5] = t, proj[10] = (fr + n) / (n - fr), proj[11] = -1, proj[14] = 2 * fr * n / (n - fr);
}

[[maybe_unused]] static void color_of(int model, bool sel, float c[3]) {
    if (sel) { c[0] = 1.0f, c[1] = 0.62f, c[2] = 0.2f; return; }
    uint32_t h = (uint32_t)model * 2654435761u;
    c[0] = 0.45f + (h & 255) / 255.0f * 0.35f;
    c[1] = 0.45f + ((h >> 8) & 255) / 255.0f * 0.35f;
    c[2] = 0.5f + ((h >> 16) & 255) / 255.0f * 0.3f;
}

void LevelView::render(int w, int h) {
    ensure_target(w, h);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, w, h);
    glClearColor(0.16f, 0.18f, 0.22f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    if (see_in_) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(getenv("LS_CW") ? GL_CW : GL_CCW);
    } else glDisable(GL_CULL_FACE);
    float view[16], proj[16], vp[16];
    view_proj(w, h, view, proj);
    mat_mul(proj, view, vp);
    ls_glUseProgram(prog_);
    for (size_t i = 0; i < level_->objects.size(); i++) {
        const LevelObject &o = level_->objects[i];
        if (o.model_id < 0 || !gpu_[o.model_id].ok || !shown(o.layer)) continue;
        const GpuModel &gm = gpu_[o.model_id];
        float mvp[16];
        mat_mul(vp, o.world, mvp);
        bool sel = sel_ >= 0 && o.owner == sel_;
        ls_glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, mvp);
        ls_glUniformMatrix4fv(u_model_, 1, GL_FALSE, o.world);
        ls_glBindVertexArray(gm.vao);
        for (const GpuPart &p : gm.parts) {
            if (p.color[0] < 0 && !helpers_) continue;
            if (sel) ls_glUniform4f(u_color_, 1.0f, 0.62f, 0.2f, 1);
            else if (p.color[0] < 0) ls_glUniform4f(u_color_, 0.35f, 0.5f, 0.9f, 1);
            else ls_glUniform4f(u_color_, p.color[0], p.color[1], p.color[2], 1);
            glDrawElements(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, (void *)((size_t)p.first * 4));
        }
    }
    ls_glBindVertexArray(0);
    ls_glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// the object under the mouse: a ray against each model's box in the object's own space; returns its owner
int LevelView::pick(float mx, float my, int w, int h) {
    float view[16], proj[16], vp[16], inv[16];
    view_proj(w, h, view, proj);
    mat_mul(proj, view, vp);
    if (!mat_invert(vp, inv)) return -1;
    float nx = mx / w * 2 - 1, ny = 1 - my / h * 2, p0[4], p1[4];
    for (int k = 0; k < 2; k++) {
        float z = k ? 1.0f : -1.0f, *p = k ? p1 : p0;
        for (int r = 0; r < 4; r++) p[r] = inv[r] * nx + inv[4 + r] * ny + inv[8 + r] * z + inv[12 + r];
        for (int r = 0; r < 3; r++) p[r] /= p[3];
    }
    float best = INFINITY;
    int hit = -1;
    for (size_t i = 0; i < level_->objects.size(); i++) {
        const LevelObject &o = level_->objects[i];
        if (o.model_id < 0 || !gpu_[o.model_id].ok || !shown(o.layer)) continue;
        float wi[16];
        if (!mat_invert(o.world, wi)) continue;
        float a[3], b[3];
        for (int r = 0; r < 3; r++) {
            a[r] = wi[r] * p0[0] + wi[4 + r] * p0[1] + wi[8 + r] * p0[2] + wi[12 + r];
            b[r] = wi[r] * p1[0] + wi[4 + r] * p1[1] + wi[8 + r] * p1[2] + wi[12 + r];
        }
        const GpuModel &gm = gpu_[o.model_id];
        float t0 = 0, t1 = 1;
        bool miss = false;
        for (int c = 0; c < 3 && !miss; c++) {
            float d = b[c] - a[c];
            if (std::fabs(d) < 1e-12f) { if (a[c] < gm.lo[c] || a[c] > gm.hi[c]) miss = true; continue; }
            float u = (gm.lo[c] - a[c]) / d, v = (gm.hi[c] - a[c]) / d;
            if (u > v) std::swap(u, v);
            t0 = std::max(t0, u), t1 = std::min(t1, v);
            if (t0 > t1) miss = true;
        }
        if (!miss && t0 < best) best = t0, hit = o.owner;
    }
    return hit;
}

void LevelView::select(int obj) { sel_ = obj; }

bool LevelView::shown(int layer) const {
    for (int l = layer; l >= 0; l = level_->layers[l].parent) if (!level_->layers[l].visible) return false;
    return true;
}

void LevelView::frame_selection() {
    if (!level_ || sel_ < 0) return;
    const LevelObject &o = level_->objects[sel_];
    for (int c = 0; c < 3; c++) target_[c] = o.world[12 + c];
    float ext = 6;
    for (const LevelObject &x : level_->objects)
        if (x.owner == sel_ && x.model_id >= 0 && gpu_[x.model_id].ok)
            for (int c = 0; c < 3; c++) ext = std::max(ext, gpu_[x.model_id].hi[c] - gpu_[x.model_id].lo[c]);
    dist_ = ext * 2;
}

bool LevelView::window(Game &g) {
    bool changed = false;
    if (focus) ImGui::SetNextWindowFocus(), focus = false;
    ImGui::Begin("Level");
    if (!level_) {
        ImGui::TextWrapped("Open a scene (.trscn) to edit it: select one in Files and press \"Open in level editor\", or Level > Open scene.");
        ImGui::End();
        return false;
    }
    ensure_gl();
    upload_some(g, 4);
    if (ImGui::RadioButton("Move (W)", op_ == 0)) op_ = 0;
    ImGui::SameLine();
    if (ImGui::RadioButton("Rotate (E)", op_ == 1)) op_ = 1;
    ImGui::SameLine();
    if (ImGui::RadioButton("Scale (R)", op_ == 2)) op_ = 2;
    ImGui::SameLine();
    ImGui::Checkbox("Local axes", &local_);
    ImGui::SameLine();
    ImGui::Checkbox("Helper meshes", &helpers_);
    ImGui::SameLine();
    ImGui::Checkbox("See inside", &see_in_);
    ImGui::SameLine();
    if (ImGui::Button("Frame (F)")) frame_selection();
    ImGui::SameLine();
    int loaded = 0;
    for (const GpuModel &m : gpu_) loaded += m.tried;
    ImGui::TextDisabled("%s  |  %.0f fps  |  models %d / %zu  |  right-drag: look, middle-drag: pan, wheel: zoom, WASD: fly", status.c_str(), ImGui::GetIO().Framerate, loaded, gpu_.size());
    ImVec2 avail = ImGui::GetContentRegionAvail();
    int w = std::max(16, (int)avail.x), h = std::max(16, (int)avail.y);
    render(w, h);
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)(intptr_t)tex_, ImVec2((float)w, (float)h), ImVec2(0, 1), ImVec2(1, 0));
    bool hovered = ImGui::IsItemHovered();
    ImGuiIO &io = ImGui::GetIO();
    // camera
    if (hovered && io.MouseWheel != 0) dist_ *= std::pow(0.88f, io.MouseWheel);
    if (hovered || ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0)) {
            yaw_ -= io.MouseDelta.x * 0.006f;
            pitch_ = std::clamp(pitch_ + io.MouseDelta.y * 0.006f, -1.5f, 1.5f);
        }
        float fwd[3] = {-std::sin(yaw_), 0, -std::cos(yaw_)}, right[3] = {std::cos(yaw_), 0, -std::sin(yaw_)};
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) {
            float k = dist_ * 0.0016f;
            for (int c = 0; c < 3; c++) target_[c] -= right[c] * io.MouseDelta.x * k;
            target_[1] += io.MouseDelta.y * k;
        }
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            float k = dist_ * 0.9f * io.DeltaTime * (ImGui::IsKeyDown(ImGuiKey_LeftShift) ? 4.0f : 1.0f);
            for (int c = 0; c < 3; c++) {
                if (ImGui::IsKeyDown(ImGuiKey_W)) target_[c] += fwd[c] * k;
                if (ImGui::IsKeyDown(ImGuiKey_S)) target_[c] -= fwd[c] * k;
                if (ImGui::IsKeyDown(ImGuiKey_D)) target_[c] += right[c] * k;
                if (ImGui::IsKeyDown(ImGuiKey_A)) target_[c] -= right[c] * k;
            }
            if (ImGui::IsKeyDown(ImGuiKey_E)) target_[1] += k;
            if (ImGui::IsKeyDown(ImGuiKey_Q)) target_[1] -= k;
        } else if (ImGui::IsWindowFocused()) {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) op_ = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) op_ = 1;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) op_ = 2;
            if (ImGui::IsKeyPressed(ImGuiKey_F, false)) frame_selection();
        }
    }
    // the gizmo
    float view[16], proj[16];
    view_proj(w, h, view, proj);
    bool on_gizmo = false;
    if (sel_ >= 0 && level_->objects[sel_].kind != PlaceKind::None) {
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(at.x, at.y, (float)w, (float)h);
        float m[16];
        std::memcpy(m, level_->objects[sel_].world, 64);
        ImGuizmo::OPERATION op = op_ == 0 ? ImGuizmo::TRANSLATE : op_ == 1 ? ImGuizmo::ROTATE : ImGuizmo::SCALE;
        if (ImGuizmo::Manipulate(view, proj, op, local_ || op_ == 2 ? ImGuizmo::LOCAL : ImGuizmo::WORLD, m)) {
            level_->set_world(sel_, m);
            changed = true;
        }
        on_gizmo = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
    }
    if (hovered && !on_gizmo && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        sel_ = pick(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h);
    ImGui::End();
    return changed;
}

void LevelView::objects_window() {
    ImGui::Begin("Objects");
    if (!level_) { ImGui::End(); return; }
    if (level_->layers.size() > 1 && ImGui::CollapsingHeader("Layers (sub-scenes)")) {
        for (size_t i = 0; i < level_->layers.size(); i++) {
            LevelLayer &L = level_->layers[i];
            if (!L.objects) continue;
            size_t sl = L.path.rfind('/');
            std::string nm = sl == std::string::npos ? L.path : L.path.substr(sl + 1);
            ImGui::PushID((int)i);
            ImGui::Checkbox("##v", &L.visible);
            ImGui::SameLine();
            ImGui::Text("%s  (%d)", nm.c_str(), L.objects);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", L.path.c_str());
            ImGui::PopID();
        }
    }
    ImGui::InputTextWithHint("##f", "filter", filter_, sizeof filter_);
    ImGui::BeginChild("objs");
    for (size_t i = 0; i < level_->objects.size(); i++) {
        const LevelObject &o = level_->objects[i];
        if (o.owner != (int)i || !shown(o.layer)) continue;  // (parts of a template are listed with it)
        if (filter_[0] && o.name.find(filter_) == std::string::npos && o.model.find(filter_) == std::string::npos) continue;
        char label[256];
        std::snprintf(label, sizeof label, "%s  [%s]##%zu", o.name.c_str(), o.type.c_str(), i);
        if (ImGui::Selectable(label, sel_ == (int)i)) sel_ = (int)i, frame_selection();
    }
    ImGui::EndChild();
    ImGui::End();
}

void LevelView::properties_window(Game &) {
    ImGui::Begin("Properties");
    if (!level_ || sel_ < 0) { ImGui::TextDisabled("Click an object in the level."); ImGui::End(); return; }
    LevelObject &o = level_->objects[sel_];
    ImGui::Text("%s", o.name.c_str());
    ImGui::TextDisabled("%s%s%s", o.type.c_str(), o.model.empty() ? "" : "  -  ", o.model.c_str());
    for (const LevelObject &x : level_->objects)
        if (x.owner == sel_ && &x != &o && !x.model.empty()) ImGui::TextDisabled("  part: %s", x.model.c_str());
    if (o.file >= 0) ImGui::TextDisabled("stored in %s", level_->files[o.file].path.c_str());
    if (o.kind == PlaceKind::None) { ImGui::TextDisabled("(this placement isn't stored where it can be changed)"); ImGui::End(); return; }
    float s[3], r[3], t[3];
    mat_to_srt(o.world, s, r, t);
    float deg[3] = {r[0] * 57.29578f, r[1] * 57.29578f, r[2] * 57.29578f};
    bool ch = ImGui::DragFloat3("Position", t, 0.05f);
    ch |= ImGui::DragFloat3("Rotation", deg, 0.5f);
    ch |= ImGui::DragFloat3("Scale", s, 0.01f);
    if (ch) {
        for (int c = 0; c < 3; c++) r[c] = deg[c] / 57.29578f;
        float m[16];
        mat_from_srt(s, r, t, m);
        level_->set_world(sel_, m);
    }
    ImGui::End();
}

}  // namespace ls
