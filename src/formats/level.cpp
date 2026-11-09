#include "level.h"

#include "events.h"

#include "../fb/grow.h"

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <ctime>
#include <unordered_map>

#include "../fb/doc.h"
#include "../fb/flatbuf.h"
#include "arceus_tables.h"
#include "model.h"

namespace ls {

void mat_identity(float m[16]) {
    std::memset(m, 0, 64);
    m[0] = m[5] = m[10] = m[15] = 1;
}

void mat_mul(const float a[16], const float b[16], float o[16]) {
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k * 4 + rr] * b[c * 4 + k];
            r[c * 4 + rr] = s;
        }
    std::memcpy(o, r, 64);
}

// rotation from Euler angles in radians, applied z, then x, then y (Unity's order: the scenes come from Unity)
static void rot_zxy(const float r[3], float m[9]) {
    float cx = std::cos(r[0]), sx = std::sin(r[0]), cy = std::cos(r[1]), sy = std::sin(r[1]), cz = std::cos(r[2]), sz = std::sin(r[2]);
    // R = Ry * Rx * Rz, row-major m[row*3+col]
    m[0] = cy * cz + sy * sx * sz; m[1] = -cy * sz + sy * sx * cz; m[2] = sy * cx;
    m[3] = cx * sz;                m[4] = cx * cz;                 m[5] = -sx;
    m[6] = -sy * cz + cy * sx * sz; m[7] = sy * sz + cy * sx * cz; m[8] = cy * cx;
}

void mat_from_srt(const float s[3], const float r[3], const float t[3], float m[16]) {
    float R[9];
    rot_zxy(r, R);
    mat_identity(m);
    for (int col = 0; col < 3; col++)
        for (int row = 0; row < 3; row++) m[col * 4 + row] = R[row * 3 + col] * s[col];
    m[12] = t[0], m[13] = t[1], m[14] = t[2];
}

void mat_to_srt(const float m[16], float s[3], float r[3], float t[3]) {
    for (int c = 0; c < 3; c++) s[c] = std::sqrt(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] + m[c * 4 + 2] * m[c * 4 + 2]);
    float R[9];  // row-major, scale removed
    for (int col = 0; col < 3; col++)
        for (int row = 0; row < 3; row++) R[row * 3 + col] = s[col] > 1e-12f ? m[col * 4 + row] / s[col] : 0;
    // R = Ry Rx Rz: R[5] = -sin(x), R[2] = sin(y) cos(x), R[8] = cos(y) cos(x), R[3] = cos(x) sin(z), R[4] = cos(x) cos(z)
    float sxv = -R[5];
    sxv = sxv > 1 ? 1 : sxv < -1 ? -1 : sxv;
    r[0] = std::asin(sxv);
    if (std::fabs(sxv) < 0.9999f) {
        r[1] = std::atan2(R[2], R[8]);
        r[2] = std::atan2(R[3], R[4]);
    } else {  // (gimbal lock: z folded into y)
        r[1] = std::atan2(-R[6], R[0]);
        r[2] = 0;
    }
    t[0] = m[12], t[1] = m[13], t[2] = m[14];
}

bool mat_invert(const float m[16], float o[16]) {
    float inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (std::fabs(det) < 1e-20f) return false;
    for (int i = 0; i < 16; i++) o[i] = inv[i] / det;
    return true;
}

// a model instancer's instances (.trins) are placed in the world, not in the instancing object: every Lumiose
// instance sits by its instancer's world position, so multiplying by it put them at twice their place
static bool world_placed(const LevelObject &o) { return o.type == "instance"; }

namespace {

struct Loader {
    Game &g;
    Level &lv;
    int depth = 0, layer = 0;
    std::vector<std::string> stack;  // (scenes being read: no loops)

    int file(const std::string &path) {
        for (size_t i = 0; i < lv.files.size(); i++) if (lv.files[i].path == path) return (int)i;
        int fi = g.find(fnv1a64(path));
        if (fi < 0) return -1;
        LevelFile f;
        f.path = path;
        std::string err;
        auto ov = lv.overlay.find(path);
        if (ov != lv.overlay.end()) f.data = ov->second, f.dirty = true;  // (changed, not saved yet)
        else if (!g.read(g.files()[fi], f.data, err)) { lv.warnings.push_back(path + ": " + err); return -1; }
        lv.files.push_back(std::move(f));
        return (int)lv.files.size() - 1;
    }
    // "dir/name.ext", or as the game stores it, "dir/name_/name_0.ext" ... "dir/name_0.ext"
    int file_any(const std::string &path) {
        int f = file(path);
        if (f >= 0) return f;
        size_t dot = path.rfind('.');
        if (dot == std::string::npos) return -1;
        std::string stem = path.substr(0, dot), ext = path.substr(dot);
        if ((f = file(stem + "_0" + ext)) >= 0) return f;
        size_t sl = stem.rfind('/');
        std::string base = sl == std::string::npos ? stem : stem.substr(sl + 1);
        return file(stem + "_/" + base + "_0" + ext);
    }
    int model_index(const std::string &m) {
        for (size_t i = 0; i < lv.models.size(); i++) if (lv.models[i] == m) return (int)i;
        lv.models.push_back(m);
        return (int)lv.models.size() - 1;
    }
    void update_world(LevelObject &o) {
        if (o.parent >= 0 && !world_placed(o)) mat_mul(lv.objects[o.parent].world, o.local, o.world);
        else std::memcpy(o.world, o.local, 64);
    }
    // a nested SceneObject's placement (absolute offsets in the file) -> local matrix
    bool srt(int fi, size_t base, size_t size, LevelObject &o) {
        const Bytes &d = lv.files[fi].data;
        if (base + size > d.size()) return false;
        fb::Table so = fb::Table::root(fb::Buf{d.data() + base, size});
        if (!so.ok) return false;
        o.name = so.string(0);
        fb::Table tr = so.table(1);
        float s[3] = {1, 1, 1}, r[3] = {0, 0, 0}, t[3] = {0, 0, 0};
        bool all = tr.ok;
        for (int k = 0; k < 3 && tr.ok; k++) {
            uint16_t fo = tr.field_off(k);
            if (!fo) { all = false; continue; }
            float *dst = k == 0 ? s : k == 1 ? r : t;
            std::memcpy(dst, d.data() + base + tr.pos + fo, 12);
            o.at[k] = (int64_t)(base + tr.pos + fo);
        }
        mat_from_srt(s, r, t, o.local);
        if (all) o.kind = PlaceKind::Srt, o.file = fi;
        return true;
    }
    static std::string component_string(const Bytes &d, const SceneEntry &e) {
        if (e.data + e.size > d.size()) return "";
        fb::Table t = fb::Table::root(fb::Buf{d.data() + e.data, e.size});
        return t.ok ? std::string(t.string(0)) : "";
    }
    void instances(const std::string &path, const std::string &model, int parent) {
        int fi = file(path);
        if (fi < 0) { lv.warnings.push_back("no instance file " + path); return; }
        const Bytes &d = lv.files[fi].data;
        fb::Table r = fb::Table::root(fb::Buf{d.data(), d.size()});
        fb::Vec v = r.table(4).vec(0);  // {0 type name "SrtInstanceBuffer", ..., 4 {0 matrices: [ubyte]}}
        if (!v || !v.bytes_ok()) { lv.warnings.push_back(path + ": unexpected layout"); return; }
        for (uint32_t i = 0; i + 64 <= v.count; i += 64) {
            LevelObject o;
            o.name = lv.objects[parent].name + " #" + std::to_string(i / 64);
            o.type = "instance";
            o.model = model;
            o.model_id = model_index(model);
            std::memcpy(o.local, v.bytes() + i, 64);
            o.parent = parent;
            o.kind = PlaceKind::Matrix;
            o.file = fi;
            o.at[0] = (int64_t)(v.bytes() - d.data()) + i;
            o.owner = (int)lv.objects.size();
            o.layer = layer;
            update_world(o);
            lv.objects.push_back(o);
        }
    }
    std::vector<uint32_t> path_;  // (the entry being read: its index path in its file)
    void walk(int fi, const std::string &dir, const std::vector<SceneEntry> &es, int parent, int owner) {
        if (++depth > 24) { depth--; return; }
        path_.push_back(0);
        for (size_t ei = 0; ei < es.size(); ei++) {
            const SceneEntry &e = es[ei];
            path_.back() = (uint32_t)ei;
            const Bytes &d = lv.files[fi].data;
            if (e.type == "trinity_SceneObject") {
                LevelObject o;
                o.type = "group";
                o.parent = parent;
                mat_identity(o.local);
                if (!srt(fi, e.data, e.size, o)) continue;
                std::string model, inst;
                for (const SceneEntry &k : e.kids) {
                    if (k.type == "trinity_ModelComponent") model = component_string(d, k);
                    else if (k.type == "trinity_ModelInstancerComponent") inst = component_string(d, k);
                }
                if (!model.empty() && inst.empty()) o.type = "object", o.model = model, o.model_id = model_index(model);
                if (owner >= 0) o.kind = PlaceKind::None, o.type = "template part";
                o.scene_file = fi, o.entry = path_, o.entry_data = (int64_t)e.data;
                int me = (int)lv.objects.size();
                o.owner = owner >= 0 ? owner : me;
                o.layer = layer;
                update_world(o);
                lv.objects.push_back(o);
                if (!inst.empty() && !model.empty()) instances(inst, model, me);
                walk(fi, dir, e.kids, me, owner);
            } else if (e.type == "trinity_ObjectTemplate") {
                if (e.data + e.size > d.size()) continue;
                fb::Table ot = fb::Table::root(fb::Buf{d.data() + e.data, e.size});
                fb::Vec so = ot.vec(5);
                if (!ot.ok) continue;
                LevelObject o;
                o.type = owner >= 0 ? "template part" : "template";
                o.parent = parent;
                mat_identity(o.local);
                if (so && so.bytes_ok()) srt(fi, e.data + so.pos, so.count, o);
                o.name = ot.string(0);
                if (owner >= 0) o.kind = PlaceKind::None;
                o.scene_file = fi, o.entry = path_, o.entry_data = (int64_t)e.data;
                int me = (int)lv.objects.size();
                o.owner = owner >= 0 ? owner : me;
                o.layer = layer;
                update_world(o);
                lv.objects.push_back(o);
                std::string tpath = path_normalize(dir + std::string(ot.string(2)));
                int tf = file_any(tpath);
                if (tf < 0) { lv.warnings.push_back("no template " + tpath); continue; }
                Scene ts;
                std::string err;
                if (!ts.parse(lv.files[tf].data, err)) { lv.warnings.push_back(tpath + ": " + err); continue; }
                std::vector<uint32_t> keep_path;
                keep_path.swap(path_);
                walk(tf, path_dir(lv.files[tf].path), ts.entries, me, o.owner);
                path_.swap(keep_path);
            } else if (e.type == "SubScene") {
                std::string sp = path_normalize(dir + component_string(d, e));
                int sf = file_any(sp);
                if (sf < 0) { lv.warnings.push_back("no sub-scene " + sp); continue; }
                const std::string &real = lv.files[sf].path;
                if (std::find(stack.begin(), stack.end(), real) != stack.end()) continue;
                Scene ss;
                std::string err;
                if (!ss.parse(lv.files[sf].data, err)) { lv.warnings.push_back(real + ": " + err); continue; }
                LevelLayer L;
                L.path = real;
                L.parent = layer;
                L.visible = real.find("_replace") == std::string::npos;  // (alternative states: off at first)
                lv.layers.push_back(L);
                int keep = layer;
                layer = (int)lv.layers.size() - 1;
                stack.push_back(real);
                std::vector<uint32_t> keep_path;
                keep_path.swap(path_);
                walk(sf, path_dir(real), ss.entries, parent, owner);
                path_.swap(keep_path);
                stack.pop_back();
                layer = keep;
            } else {
                walk(fi, dir, e.kids, parent, owner);  // (other components: their children may hold objects)
            }
        }
        path_.pop_back();
        depth--;
    }
};

}  // namespace

bool Level::load(Game &g, const std::string &path, std::string &err) {
    std::map<std::string, Bytes> ov = std::move(overlay);
    *this = Level();
    overlay = std::move(ov);
    game = &g;
    scene_path = path;
    Loader ld{g, *this, 0, 0, {}};
    int fi = ld.file(path);
    if (fi < 0) { err = "no scene " + path; return false; }
    Scene sc;
    if (!sc.parse(files[fi].data, err)) return false;
    layers.push_back(LevelLayer{path, -1, true, 0});
    ld.stack.push_back(path);
    ld.walk(fi, path_dir(path), sc.entries, -1, -1);
    for (const LevelObject &o : objects) layers[o.layer].objects++;
    if (objects.empty()) { err = "no objects in " + path; return false; }
    return true;
}

bool Level::add_scene(Game &g, const std::string &path, bool visible, std::string &err) {
    Loader ld{g, *this, 0, (int)layers.size(), {}};
    int fi = ld.file(path);
    if (fi < 0) { err = "no scene " + path; return false; }
    Scene sc;
    if (!sc.parse(files[fi].data, err)) return false;
    layers.push_back(LevelLayer{path, -1, visible, 0});
    size_t before = objects.size();
    ld.stack.push_back(path);
    ld.walk(fi, path_dir(path), sc.entries, -1, -1);
    for (size_t i = before; i < objects.size(); i++) layers[objects[i].layer].objects++;
    return true;
}

int Level::add_part(int obj, const std::string &model) {
    int mi = -1;
    for (size_t i = 0; i < models.size(); i++) if (models[i] == model) mi = (int)i;
    if (mi < 0) models.push_back(model), mi = (int)models.size() - 1;
    LevelObject o;
    o.name = objects[obj].name + " part";
    o.type = "npc part";
    o.model = model;
    o.model_id = mi;
    o.parent = obj;
    o.owner = objects[obj].owner;
    o.layer = objects[obj].layer;
    mat_identity(o.local);
    mat_mul(objects[obj].world, o.local, o.world);
    objects.push_back(o);
    return (int)objects.size() - 1;
}

void Level::clear_parts(int obj) {
    for (LevelObject &o : objects)
        if (o.parent == obj && o.type == "npc part") o.model_id = -1, o.type = "npc part (old)";
}

int Level::marker_model() {
    if (marker_ >= 0) return marker_;
    Model m;  // a body (box) and a head (box), 1.7 m tall, facing +z
    auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
        const float c[2][3] = {{x0, y0, z0}, {x1, y1, z1}};
        static const int f[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
        static const float n[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
        for (int s = 0; s < 6; s++) {
            uint32_t base = (uint32_t)(m.pos.size() / 3);
            for (int k = 0; k < 4; k++) {
                int v = f[s][k];
                m.pos.insert(m.pos.end(), {c[v & 1][0], c[(v >> 1) & 1][1], c[(v >> 2) & 1][2]});
                m.nrm.insert(m.nrm.end(), n[s], n[s] + 3);
                m.uv.insert(m.uv.end(), {0, 0});
            }
            m.idx.insert(m.idx.end(), {base, base + 2, base + 1, base, base + 3, base + 2});  // (counter-clockwise outside)
        }
    };
    box(-0.25f, 0, -0.15f, 0.25f, 1.3f, 0.15f);
    box(-0.15f, 1.32f, -0.15f, 0.15f, 1.7f, 0.15f);
    box(-0.05f, 1.45f, 0.15f, 0.05f, 1.55f, 0.3f);  // (a nose: which way it faces)
    m.parts.push_back(MeshPart{0, (uint32_t)m.idx.size(), "npc_marker"});
    m.lo[0] = -0.25f, m.lo[1] = 0, m.lo[2] = -0.15f, m.hi[0] = 0.25f, m.hi[1] = 1.7f, m.hi[2] = 0.3f;
    inline_models.push_back(std::move(m));
    models.push_back("@" + std::to_string(inline_models.size() - 1));
    marker_ = (int)models.size() - 1;
    return marker_;
}

// ---- Arceus
// bin/field/terrain/<area>/<area>_terrain_table.bin {0 terrain base path}; <base>.trhf {..., 1 cell size {x, height, z},
// 3 / 4 samples per side, 5 heights: [f32] 0..1}; <base>.trtrr {..., 4 [{0 model, 1 [.trins]}]} (trees, beside it);
// bin/field/param/placement/<area>/bg_parts/bg_parts.bin {0 [{0 name, 2 FNV of the model's name, 4 [{7 position,
// 8 rotation (degrees), 9 scale: {0 x, 1 y, 2 z}}]}]}: models in bin/field/model/pack/<name>.trmdl
static bool read_path(Game &g, const std::string &path, Bytes &out) {
    int i = g.find(fnv1a64(path));
    std::string err;
    return i >= 0 && g.read(g.files()[i], out, err);
}

bool Level::load_area(Game &g, const std::string &area, std::string &err) {
    std::map<std::string, Bytes> ov = std::move(overlay);
    *this = Level();
    overlay = std::move(ov);
    game = &g;
    scene_path = area;
    layers.push_back(LevelLayer{area, -1, true, 0});
    Loader ld{g, *this, 0, 0, {}};
    // terrain
    Bytes tt;
    std::string tdir = "bin/field/terrain/" + area + "/";
    if (read_path(g, tdir + area + "_terrain_table.bin", tt)) {
        // {2 width, 3 depth, 4 [{0 [chunk base paths]}]}: chunk "<name>_<x>_<z>"
        fb::Table r = fb::Table::root(fb::Buf{tt.data(), tt.size()});
        std::vector<std::string> bases;
        std::vector<std::pair<int, int>> cells;  // (each chunk's place in the table's grid: row, column)
        fb::Vec rows = r.vec(4);
        for (uint32_t i = 0; i < rows.count; i++) {
            fb::Vec cs = rows.table(i).vec(0);
            for (uint32_t k = 0; k < cs.count; k++) bases.emplace_back(cs.string(k)), cells.emplace_back((int)i, (int)k);
        }
        for (size_t bi = 0; bi < bases.size(); bi++) {
        const std::string &base = bases[bi];
        float ox = 0, oz = 0;  // (the chunk's corner: its place in the table's grid. Not its name's "_x_z": ha_area06's
                               // one chunk is "terrain_1_1")
        Bytes hf;
        if (!base.empty() && read_path(g, base + ".trhf", hf)) {
            fb::Table h = fb::Table::root(fb::Buf{hf.data(), hf.size()});
            fb::Table cell = h.table(1);
            float cx = cell.scalar<float>(0, 1), cy = cell.scalar<float>(1, 1), cz = cell.scalar<float>(2, 1);
            uint32_t nx = h.scalar<uint32_t>(3), nz = h.scalar<uint32_t>(4);
            fb::Vec hv = h.vec(5);
            if (nx > 1 && nz > 1 && hv.count >= nx * nz && hv.bytes_ok()) {
                Model m;  // every sample (up to 1025 a side: the trees and props stand on the exact heights)
                const uint32_t step = std::max(1u, (std::max(nx, nz) - 1) / 1024);
                uint32_t gx = (nx - 1) / step + 1, gz = (nz - 1) / step + 1;
                auto H = [&](uint32_t x, uint32_t z) { return hv.scalar<float>(std::min(z, nz - 1) * nx + std::min(x, nx - 1)) * cy; };
                for (uint32_t z = 0; z < gz; z++)
                    for (uint32_t x = 0; x < gx; x++) {
                        uint32_t sx = x * step, sz = z * step;
                        float y = H(sx, sz);
                        m.pos.insert(m.pos.end(), {sx * cx, y, sz * cz});
                        float dx = (H(sx + step, sz) - H(sx >= step ? sx - step : 0, sz)) / (2 * step * cx);
                        float dz = (H(sx, sz + step) - H(sx, sz >= step ? sz - step : 0)) / (2 * step * cz);
                        float l = std::sqrt(dx * dx + 1 + dz * dz);
                        m.nrm.insert(m.nrm.end(), {-dx / l, 1 / l, -dz / l});
                        m.uv.insert(m.uv.end(), {(float)sx / (float)(nx - 1), (float)sz / (float)(nz - 1)});  // (the splat map over the chunk)
                    }
                for (uint32_t z = 0; z + 1 < gz; z++)
                    for (uint32_t x = 0; x + 1 < gx; x++) {
                        uint32_t a = z * gx + x, b = a + 1, c = a + gx, d = c + 1;
                        m.idx.insert(m.idx.end(), {a, c, b, b, c, d});
                    }
                m.parts.push_back(MeshPart{0, (uint32_t)m.idx.size(), "TerrainMaterial"});
                m.material_file = base + ".trmtr";  // (its layers: textures blended by a splat map)
                ox = cells[bi].second * (nx - 1) * cx, oz = cells[bi].first * (nz - 1) * cz;
                for (int c = 0; c < 3; c++) m.lo[c] = 0, m.hi[c] = c == 1 ? cy : (c == 0 ? nx * cx : nz * cz);
                inline_models.push_back(std::move(m));
                models.push_back("@" + std::to_string(inline_models.size() - 1));
                LevelObject o;
                o.name = area + " terrain";
                o.type = "terrain";
                o.model = base + ".trhf";
                o.model_id = (int)models.size() - 1;
                mat_identity(o.local);
                o.local[12] = ox, o.local[14] = oz;
                std::memcpy(o.world, o.local, 64);
                o.owner = (int)objects.size();
                objects.push_back(o);
            }
        }
        // the terrain's trees: instancers beside it
        Bytes tr;
        if (!base.empty() && read_path(g, base + ".trtrr", tr)) {
            fb::Table r2 = fb::Table::root(fb::Buf{tr.data(), tr.size()});
            fb::Vec groups = r2.vec(4);
            std::string dir = path_dir(base);
            for (uint32_t i = 0; i < groups.count; i++) {
                fb::Table gt = groups.table(i);
                std::string model = dir + std::string(gt.string(0));
                fb::Vec ins = gt.vec(1);
                LevelObject grp;
                grp.name = std::string(gt.string(0));
                grp.type = "group";
                mat_identity(grp.local);
                std::memcpy(grp.world, grp.local, 64);
                int me = (int)objects.size();
                grp.owner = me;
                objects.push_back(grp);
                for (uint32_t k = 0; k < ins.count; k++) ld.instances(dir + std::string(ins.string(k)), model, me);
            }
        }
        }
    } else warnings.push_back("no terrain table for " + area);
    // placed props
    std::unordered_map<uint64_t, std::string> by_stem;  // FNV of a model's name -> its .trmdl
    for (const FileRef &f : g.files()) {
        const std::string &p = f.path;
        if (p.size() > 6 && p.compare(p.size() - 6, 6, ".trmdl") == 0) {
            size_t sl = p.rfind('/');
            by_stem.emplace(fnv1a64(p.substr(sl + 1, p.size() - 6 - sl - 1)), p);
        }
    }
    std::string bp = "bin/field/param/placement/" + area + "/bg_parts/bg_parts.bin";
    int fi = ld.file(bp);
    if (fi >= 0) {
        const Bytes &d = files[fi].data;
        fb::Table r = fb::Table::root(fb::Buf{d.data(), d.size()});
        fb::Vec parts = r.vec(0);
        for (uint32_t i = 0; i < parts.count; i++) {
            fb::Table pt = parts.table(i);
            std::string pname(pt.string(0));
            auto mi = by_stem.find(pt.scalar<uint64_t>(2));
            std::string model = mi == by_stem.end() ? "" : mi->second;
            fb::Vec inst = pt.vec(4);
            for (uint32_t k = 0; k < inst.count; k++) {
                fb::Table it = inst.table(k);
                LevelObject o;
                o.name = pname + (inst.count > 1 ? " #" + std::to_string(k) : "");
                o.type = "object";
                o.model = model;
                if (!model.empty()) o.model_id = ld.model_index(model);
                float v[9] = {0, 0, 0, 0, 0, 0, 1, 1, 1};
                for (int t = 0; t < 3; t++) {
                    fb::Table vt = it.table(7 + t);
                    for (int c = 0; c < 3; c++) {
                        uint16_t fo = vt.ok ? vt.field_off(c) : 0;
                        if (!fo) { o.at[t * 3 + c] = -1; continue; }
                        o.at[t * 3 + c] = (int64_t)(vt.pos + fo);
                        std::memcpy(&v[t * 3 + c], d.data() + vt.pos + fo, 4);
                    }
                }
                float rr[3] = {v[3] / 57.2957795f, v[4] / 57.2957795f, v[5] / 57.2957795f};
                mat_from_srt(v + 6, rr, v, o.local);
                std::memcpy(o.world, o.local, 64);
                o.kind = PlaceKind::Fields;
                o.file = fi;
                o.scene_file = fi, o.entry = {i, k};  // (part, placement: what a copy or a removal changes)
                o.owner = (int)objects.size();
                objects.push_back(o);
            }
        }
    } else warnings.push_back("no placement " + bp);
    // the NPCs: one object per variant (where it stands at a stage of the story), drawn as markers
    std::string np = "bin/field/param/placement/" + area + "/npc/npc.bin";
    int nf = ld.file(np);
    if (nf >= 0) {
        const Bytes &d = files[nf].data;
        fb::Table r = fb::Table::root(fb::Buf{d.data(), d.size()});
        fb::Vec npcs = r.vec(0);
        int marker = -1;
        for (uint32_t i = 0; i < npcs.count && npcs.fits(4); i++) {
            fb::Table nt = npcs.table(i);
            std::string name(nt.string(0));
            uint64_t chara = nt.scalar<uint64_t>(2), name_label = nt.scalar<uint64_t>(3);
            fb::Vec vars = nt.vec(4);
            for (uint32_t k = 0; k < vars.count && vars.fits(4); k++) {
                fb::Table it = vars.table(k);
                if (!it.table(7).ok) continue;
                LevelObject o;
                std::string work(it.string(2)), from(it.string(3)), to(it.string(4));
                o.name = name;
                o.type = "npc";
                o.chara = chara, o.name_label = name_label;
                o.note = work.empty() ? "always" : work + " " + from + (to.empty() ? "" : " - " + to);  // (when it stands there)
                o.story_from = from.empty() ? 0 : std::atoi(from.c_str());
                o.story_to = to.empty() ? -1 : std::atoi(to.c_str());
                o.cond_kind = it.scalar<uint64_t>(0), o.cond_op = it.scalar<uint64_t>(1), o.cond_name = work, o.cond_value = from;
                if (const char *op = EventData::compare_op(o.cond_op); *op && !work.empty())
                    o.note = work + " " + op + " " + from + (to.empty() ? "" : " - " + to);
                if (marker < 0) marker = marker_model();
                o.model_id = marker;
                float v[9] = {0, 0, 0, 0, 0, 0, 1, 1, 1};
                for (int t = 0; t < 3; t++) {
                    fb::Table vt = it.table(7 + t);
                    for (int c = 0; c < 3; c++) {
                        uint16_t fo = vt.ok ? vt.field_off(c) : 0;
                        if (!fo) { o.at[t * 3 + c] = -1; continue; }
                        o.at[t * 3 + c] = (int64_t)(vt.pos + fo);
                        std::memcpy(&v[t * 3 + c], d.data() + vt.pos + fo, 4);
                    }
                }
                float rr[3] = {v[3] / 57.2957795f, v[4] / 57.2957795f, v[5] / 57.2957795f};
                mat_from_srt(v + 6, rr, v, o.local);
                std::memcpy(o.world, o.local, 64);
                o.kind = PlaceKind::Fields;
                o.file = nf;
                o.scene_file = nf, o.entry = {i, k};  // (NPC, variant: what a copy changes)
                o.owner = (int)objects.size();
                objects.push_back(o);
            }
        }
    }
    layers[0].objects = (int)objects.size();
    if (objects.empty()) { err = "nothing found for " + area; return false; }
    return true;
}

void Level::set_world(int k, const float m[16]) {
    LevelObject &o = objects[k];
    if (o.kind == PlaceKind::None || o.file < 0) return;
    float pinv[16], local[16];
    if (o.parent >= 0 && !world_placed(o)) { if (!mat_invert(objects[o.parent].world, pinv)) return; mat_mul(pinv, m, local); }
    else std::memcpy(local, m, 64);
    std::memcpy(o.local, local, 64);
    LevelFile &f = files[o.file];
    if (o.kind == PlaceKind::Matrix) std::memcpy(f.data.data() + o.at[0], local, 64);
    else if (o.kind == PlaceKind::Fields) {
        float s[3], r[3], t[3], v[9];
        mat_to_srt(local, s, r, t);
        for (int c = 0; c < 3; c++) v[c] = t[c], v[3 + c] = r[c] * 57.2957795f, v[6 + c] = s[c];
        for (int k = 0; k < 9; k++) {
            float def = k >= 6 ? 1.0f : 0.0f;
            if (o.at[k] >= 0) std::memcpy(f.data.data() + o.at[k], &v[k], 4);
            else if (std::fabs(v[k] - def) > 1e-4f) {  // (the file has no field for it: it stays at its default)
                v[k] = def;
                if (warnings.empty() || warnings.back().rfind("can't store", 0)) warnings.push_back("can't store every rotation / scale axis of " + o.name);
            }
        }
        for (int c = 0; c < 3; c++) t[c] = v[c], r[c] = v[3 + c] / 57.2957795f, s[c] = v[6 + c];
        mat_from_srt(s, r, t, o.local);
    } else {
        float s[3], r[3], t[3];
        mat_to_srt(local, s, r, t);
        std::memcpy(f.data.data() + o.at[0], s, 12);
        std::memcpy(f.data.data() + o.at[1], r, 12);
        std::memcpy(f.data.data() + o.at[2], t, 12);
        mat_from_srt(s, r, t, o.local);  // (what the game will rebuild)
    }
    f.dirty = true;
    update_world(k);
}

Level::Placement Level::placement(int k) const {
    Placement p;
    const LevelObject &o = objects[k];
    p.obj = k;
    std::memcpy(p.local, o.local, 64);
    if (o.file < 0 || o.kind == PlaceKind::None) return p;
    const LevelFile &f = files[o.file];
    p.dirty = f.dirty;
    auto take = [&](int64_t at, size_t n) {
        if (at >= 0 && (size_t)at + n <= f.data.size()) p.bytes.emplace_back(at, std::vector<uint8_t>(f.data.begin() + at, f.data.begin() + at + (long)n));
    };
    if (o.kind == PlaceKind::Matrix) take(o.at[0], 64);
    else if (o.kind == PlaceKind::Fields) for (int i = 0; i < 9; i++) take(o.at[i], 4);
    else for (int i = 0; i < 3; i++) take(o.at[i], 12);
    return p;
}

void Level::restore(const Placement &p) {
    if (p.obj < 0 || p.obj >= (int)objects.size()) return;
    LevelObject &o = objects[p.obj];
    std::memcpy(o.local, p.local, 64);
    if (o.file >= 0) {
        LevelFile &f = files[o.file];
        for (auto &[at, b] : p.bytes) std::memcpy(f.data.data() + at, b.data(), b.size());
        f.dirty = true;  // (it differs from what was saved, or may: saving again is harmless)
    }
    update_world(p.obj);
}

void Level::update_world(int k) {
    // it and everything inside it (children come after their parents)
    for (size_t i = (size_t)k; i < objects.size(); i++) {
        LevelObject &x = objects[i];
        if (i != (size_t)k) {
            bool inside = false;
            for (int p = x.parent; p >= 0; p = objects[p].parent) if (p == k) { inside = true; break; }
            if (!inside) continue;
        }
        if (x.parent >= 0 && !world_placed(x)) mat_mul(objects[x.parent].world, x.local, x.world);
        else std::memcpy(x.world, x.local, 64);
    }
}

// ---- objects added, copied, removed (Z-A scenes)

bool Level::can_restructure(int k) const {
    if (k < 0 || k >= (int)objects.size()) return false;
    const LevelObject &o = objects[k];
    return o.owner == k && o.scene_file >= 0 && !o.entry.empty() && (o.type == "object" || o.type == "group" || o.type == "template" || o.type == "npc" || o.type == "pokemon");
}

static uint64_t new_id() {  // (splitmix64 of a counter started from the clock)
    static uint64_t seq = 0x9e3779b97f4a7c15ull ^ (uint64_t)std::time(nullptr);
    uint64_t z = (seq += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull, z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

static void renew_ids(SceneNode &n) {  // (a copy: ids of its own - other entries may refer to the original's)
    if (n.has_id) n.id = new_id();
    for (SceneNode &k : n.kids) renew_ids(k);
}

// Arceus: object k's placement in its area's bg_parts.bin, as an editable table ("parts/<i>/placements" and <k>)
static bool arceus_entry(Level &lv, int k, fb::Doc &d, std::string &vec, size_t &idx, std::string &err) {
    const LevelObject &o = lv.objects[k];
    const fb::Schema *sc = arceus_schema(lv.files[o.scene_file].path);
    if (!sc || o.entry.size() != 2) { err = "this can't be copied or removed"; return false; }
    const Bytes &b = lv.files[o.scene_file].data;
    if (!d.read(*sc, b.data(), b.size(), err)) return false;
    if (d.unknown) { err = "its file has fields the editor doesn't know: not rewritten"; return false; }
    vec = "parts/" + std::to_string(o.entry[0]) + "/placements", idx = o.entry[1];
    return true;
}

static bool is_arceus(const Level &lv, int k) { return arceus_schema(lv.files[lv.objects[k].scene_file].path) != nullptr; }

// the entry of object k in its scene, read as a tree
static SceneNode *entry_of(Level &lv, int k, SceneTree &t, std::vector<SceneNode> **in, size_t *idx, std::string &err) {
    if (!lv.can_restructure(k)) { err = "this can't be copied or removed (a part of a template, an instance, or not in a scene)"; return nullptr; }
    const LevelObject &o = lv.objects[k];
    if (!t.read(lv.files[o.scene_file].data, err)) return nullptr;
    SceneNode *n = t.at(o.entry, in, idx);
    if (!n || !n->has_data) err = "its scene entry wasn't found";
    return n && n->has_data ? n : nullptr;
}

// a SceneObject's placement inside its entry's data (offsets from the data's start; -1 absent)
static void place_in(const LevelObject &o, int64_t rel[3]) {
    for (int c = 0; c < 3; c++) rel[c] = o.kind == PlaceKind::Srt && o.at[c] >= o.entry_data ? o.at[c] - o.entry_data : -1;
}

static uint64_t fnv64(const std::string &s) {
    uint64_t h = 0xcbf29ce484222645ull;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

static bool put_u64(Bytes &b, const fb::Table &t, int field, uint64_t v) {
    uint16_t fo = t.field_off(field);
    if (!fo) return false;
    std::memcpy(b.data() + t.pos + fo, &v, 8);
    return true;
}

static fb::GrowShape npc_shape() {  // (an NPC copy: its name, variants, their strings and places its own; behaviour shared)
    fb::GrowShape sh;
    sh.strs = {0}, sh.share = {5};
    fb::GrowShape var;
    var.list = true, var.strs = {2, 3, 4, 5, 6};
    for (int t = 7; t <= 9; t++) var.deep[t] = fb::GrowShape{};
    sh.deep[4] = var;
    return sh;
}

// the copy (the last entry of out's list): its name (and the name's hash, field 1)
static bool npc_rename(Bytes &out, const std::string &name) {
    fb::Vec npcs = fb::Table::root(fb::Buf{out.data(), out.size()}).vec(0);
    fb::Table c = npcs.table(npcs.count - 1);
    put_u64(out, c, 1, fnv64(name));
    return c.field_off(0) && fb::set_string(out, c.pos + c.field_off(0), name);
}

static std::string free_npc_name(const Bytes &b, const std::string &base) {
    fb::Vec npcs = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    std::set<std::string> names;
    for (uint32_t i = 0; i < npcs.count; i++) names.insert(std::string(npcs.table(i).string(0)));
    std::string name = base;
    for (int n = 2; names.count(name); n++) name = base + std::to_string(n);
    return name;
}

// Arceus: an NPC copied (npc.bin grown: the game's entries kept as they were, the copy after them), with a name of
// its own (talking to it, triggers, events name it) and its places (every story variant) moved by off
static bool arceus_npc_copy(Level &lv, int k, const float off[3], std::string &err, int *file, std::vector<uint32_t> *entry) {
    const LevelObject &o = lv.objects[k];
    LevelFile &f = lv.files[o.scene_file];
    fb::GrowShape sh = npc_shape();  // (its name and behaviour shared until changed; its variants and their places its own)
    if (false) {
    }
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(f.data, 0, {o.entry[0]}, sh, out, made, err)) return false;
    fb::Table r = fb::Table::root(fb::Buf{out.data(), out.size()});
    fb::Vec npcs = r.vec(0);
    std::string name = free_npc_name(f.data, o.name + "_copy");
    fb::Table c = npcs.table(npcs.count - 1);
    fb::Vec vars = c.vec(4);
    for (uint32_t v = 0; v < vars.count; v++) {  // (every variant: the copy stands beside the original at each stage)
        fb::Table pt = vars.table(v).table(7);
        for (int a = 0; a < 3 && pt.ok; a++) {
            uint16_t fo = pt.field_off(a);
            if (!fo || off[a] == 0) continue;
            float x;
            std::memcpy(&x, out.data() + pt.pos + fo, 4);
            x += off[a];
            std::memcpy(out.data() + pt.pos + fo, &x, 4);
        }
    }
    if (!npc_rename(out, name)) { err = "its name can't be set"; return false; }
    f.data = std::move(out), f.dirty = true;
    if (file) *file = o.scene_file;
    if (entry) *entry = {npcs.count - 1, o.entry[1]};
    return true;
}

bool Level::add_npc(const float pos[3], uint64_t chara, std::string &err, int *file, std::vector<uint32_t> *entry) {
    int nf = -1;
    for (size_t i = 0; i < files.size(); i++) if (files[i].path.find("/npc/npc.bin") != std::string::npos) nf = (int)i;
    if (nf < 0) { err = "this area has no NPC file to add to"; return false; }
    LevelFile &f = files[nf];
    fb::Vec npcs = fb::Table::root(fb::Buf{f.data.data(), f.data.size()}).vec(0);
    // the NPC copied: one standing always (one variant, no condition) if the area has one, else its first
    const uint64_t force = 0x344570c1301a7584ull;  // (the condition kind "force": always)
    uint32_t like = 0;
    for (uint32_t i = 0; i < npcs.count; i++) {
        fb::Vec v = npcs.table(i).vec(4);
        if (v.count == 1 && v.table(0).scalar<uint64_t>(0) == force && v.table(0).table(7).ok) { like = i; break; }
    }
    if (!npcs.count) { err = "this area has no NPC to make one from"; return false; }
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(f.data, 0, {like}, npc_shape(), out, made, err)) return false;
    std::string area = scene_path.rfind("ha_", 0) == 0 ? scene_path.substr(3) : scene_path;
    std::string name = free_npc_name(out, area + "_npc_new_1");
    fb::Vec on = fb::Table::root(fb::Buf{out.data(), out.size()}).vec(0);
    fb::Table c = on.table(on.count - 1);
    if (chara) put_u64(out, c, 2, chara);
    put_u64(out, c, 3, 0);  // (not the copied one's name: its character's, the name box follows a new look)
    fb::Vec vars = c.vec(4);
    if (!vars.count) { err = "the NPC copied has no place"; return false; }
    uint32_t one = 1;
    std::memcpy(out.data() + vars.pos - 4, &one, 4);  // (its list cut to its first variant: the list is the copy's own)
    fb::Table v = vars.table(0);
    put_u64(out, v, 0, force), put_u64(out, v, 1, 0xcbf29ce484222645ull);  // (always: no comparison)
    fb::Table pt = v.table(7), rt = v.table(8);
    for (int a = 0; a < 3 && pt.ok; a++) if (uint16_t fo = pt.field_off(a)) std::memcpy(out.data() + pt.pos + fo, &pos[a], 4);
    for (int a = 0; a < 3 && rt.ok; a++) if (uint16_t fo = rt.field_off(a)) { float z = 0; std::memcpy(out.data() + rt.pos + fo, &z, 4); }
    std::vector<size_t> slots;  // (its condition's strings emptied: the slots first, the strings set after - appends move nothing)
    for (int t = 2; t <= 6; t++) if (uint16_t fo = v.field_off(t)) slots.push_back(v.pos + fo);
    for (size_t sl : slots) fb::set_string(out, sl, "");
    if (!npc_rename(out, name)) { err = "its name can't be set"; return false; }
    f.data = std::move(out), f.dirty = true;
    if (file) *file = nf;
    if (entry) *entry = {on.count - 1, 0};
    return true;
}

bool Level::set_npc_chara(int k, uint64_t chara, std::string &err) {
    if (k < 0 || k >= (int)objects.size() || objects[k].type != "npc" || objects[k].entry.empty() || objects[k].scene_file < 0) { err = "not an NPC"; return false; }
    LevelFile &f = files[objects[k].scene_file];
    fb::Vec npcs = fb::Table::root(fb::Buf{f.data.data(), f.data.size()}).vec(0);
    if (objects[k].entry[0] >= npcs.count || !put_u64(f.data, npcs.table(objects[k].entry[0]), 2, chara)) { err = "its character can't be set"; return false; }
    f.dirty = true;
    return true;
}

bool Level::set_npc_name(int k, uint64_t name_label, std::string &err) {
    if (k < 0 || k >= (int)objects.size() || objects[k].type != "npc" || objects[k].entry.empty() || objects[k].scene_file < 0) { err = "not an NPC"; return false; }
    LevelFile &f = files[objects[k].scene_file];
    fb::Vec npcs = fb::Table::root(fb::Buf{f.data.data(), f.data.size()}).vec(0);
    if (objects[k].entry[0] >= npcs.count || !put_u64(f.data, npcs.table(objects[k].entry[0]), 3, name_label)) {
        err = "its name can't be set (the game's file leaves this one's out: it has its character's)";  // (Laventon's, the like)
        return false;
    }
    f.dirty = true;
    return true;
}

bool Level::duplicate(int k, const float off[3], std::string &err, int *file, std::vector<uint32_t> *entry) {
    if (can_restructure(k) && objects[k].type == "npc" && files[objects[k].scene_file].path.find("/npc/npc.bin") != std::string::npos)
        return arceus_npc_copy(*this, k, off, err, file, entry);
    if (can_restructure(k) && is_arceus(*this, k)) {
        // a part of its own (a new id, this placement only): the game keeps one object per part id - another placement
        // in the same part showed nothing
        fb::Doc d;
        std::string vec;
        size_t idx;
        if (!arceus_entry(*this, k, d, vec, idx, err)) return false;
        std::string part = "parts/" + std::to_string(objects[k].entry[0]), copy = "parts/" + std::to_string(objects[k].entry[0] + 1);
        if (!d.duplicate("parts", objects[k].entry[0])) { err = "its part can't be copied"; return false; }
        fb::DVal *pl = d.at(copy + "/placements");
        if (!pl || pl->kind != fb::DVal::Vector || idx >= pl->items.size()) { err = "its placement wasn't found"; return false; }
        fb::DVal keep = pl->items[idx];
        pl->items.assign(1, std::move(keep));
        if (!d.set_scalar(copy + "/id", std::to_string(new_id()))) { err = "its part has no id"; return false; }
        static const char *const axis[] = {"x", "y", "z"};
        std::string at = copy + "/placements/0/position/";
        for (int c = 0; c < 3; c++)
            if (off[c] != 0 && !d.set_scalar(at + axis[c], std::to_string(objects[k].local[12 + c] + off[c]))) { err = "its position can't be set"; return false; }
        LevelFile &f = files[objects[k].scene_file];
        f.data = d.write(), f.dirty = true;
        if (file) *file = objects[k].scene_file;
        if (entry) *entry = {objects[k].entry[0] + 1, 0};
        return true;
    }
    SceneTree t;
    std::vector<SceneNode> *in = nullptr;
    size_t idx = 0;
    SceneNode *n = entry_of(*this, k, t, &in, &idx, err);
    if (!n) return false;
    SceneNode c = *n;
    renew_ids(c);
    int64_t rel[3];
    place_in(objects[k], rel);
    if (rel[2] >= 0 && (size_t)rel[2] + 12 <= c.data.size()) {
        float p[3];
        std::memcpy(p, c.data.data() + rel[2], 12);
        for (int i = 0; i < 3; i++) p[i] += off[i];
        std::memcpy(c.data.data() + rel[2], p, 12);
    }
    in->insert(in->begin() + (long)idx + 1, std::move(c));
    LevelFile &f = files[objects[k].scene_file];
    f.data = t.write(), f.dirty = true;
    if (file) *file = objects[k].scene_file;
    if (entry) *entry = objects[k].entry, entry->back()++;
    return true;
}

bool Level::remove(int k, std::string &err) {
    if (can_restructure(k) && objects[k].type == "npc" && files[objects[k].scene_file].path.find("/npc/npc.bin") != std::string::npos) {
        // the NPC out of npc.bin's list: every story stage's placement of it (its variants) goes with it
        LevelFile &f = files[objects[k].scene_file];
        if (objects[k].entry.empty() || !fb::remove_entry(f.data, 0, objects[k].entry[0], err)) return false;
        f.dirty = true;
        return true;
    }
    if (can_restructure(k) && is_arceus(*this, k)) {
        fb::Doc d;
        std::string vec;
        size_t idx;
        if (!arceus_entry(*this, k, d, vec, idx, err) || !d.remove(vec, idx)) return false;
        LevelFile &f = files[objects[k].scene_file];
        f.data = d.write(), f.dirty = true;
        return true;
    }
    SceneTree t;
    std::vector<SceneNode> *in = nullptr;
    size_t idx = 0;
    if (!entry_of(*this, k, t, &in, &idx, err)) return false;
    in->erase(in->begin() + (long)idx);
    LevelFile &f = files[objects[k].scene_file];
    f.data = t.write(), f.dirty = true;
    return true;
}

bool Level::add_model(int like, const std::string &model, const float pos[3], std::string &err, int *file, std::vector<uint32_t> *entry) {
    if (like < 0 || like >= (int)objects.size() || objects[like].type != "object") { err = "nothing to copy the new object from (an object with a model)"; return false; }
    std::string stem = model.substr(model.rfind('/') + 1);
    stem = stem.substr(0, stem.rfind('.'));
    if (can_restructure(like) && is_arceus(*this, like)) {
        // a copy of a placement of that model, moved there: a part with only the model changed showed nothing in the
        // game (its other fields go with its model), so only the models the area already places can be added
        int src = -1;
        for (size_t i = 0; i < objects.size() && src < 0; i++)
            if (objects[i].model == model && can_restructure((int)i) && is_arceus(*this, (int)i)) src = (int)i;
        if (src < 0) { err = "Arceus: only models this area already places can be added (copied from one of them)"; return false; }
        float off[3];
        for (int c = 0; c < 3; c++) off[c] = pos[c] - objects[src].local[12 + c];
        return duplicate(src, off, err, file, entry);
    }
    SceneTree t;
    std::vector<SceneNode> *in = nullptr;
    size_t idx = 0;
    SceneNode *n = entry_of(*this, like, t, &in, &idx, err);
    if (!n) return false;
    SceneNode c = *n;
    std::vector<SceneNode> keep;  // (only its model - the original's other parts are its own - and the new model's
                                  // collision, when it has one)
    for (SceneNode &x : c.kids)
        if (x.type == "trinity_ModelComponent") {
            if (!nested_set_string(x.data, 0, model)) { err = "its model component has no model path"; return false; }
            keep.push_back(std::move(x));
            break;
        }
    if (keep.empty()) { err = "the object copied has no model component"; return false; }
    // its collision: <model>_col.trcol beside the model (as the game's own objects have it) in a collision component -
    // the copied object's, or any in the scene (without one the new object can be walked through)
    std::string col = model.substr(0, model.rfind('.')) + "_col.trcol";
    if (game && game->find(fnv1a64(col)) >= 0) {
        const SceneNode *cc = nullptr;
        for (const SceneNode &x : n->kids) if (x.type == "trinity_CollisionComponent") { cc = &x; break; }
        std::function<const SceneNode *(const std::vector<SceneNode> &)> any = [&](const std::vector<SceneNode> &v) -> const SceneNode * {
            for (const SceneNode &x : v) {
                if (x.type == "trinity_CollisionComponent") return &x;
                if (const SceneNode *k = any(x.kids)) return k;
            }
            return nullptr;
        };
        if (!cc) cc = any(t.entries);
        if (cc) {
            SceneNode cn = *cc;
            if (nested_set_string_at(cn.data, {1, 1, 0}, col)) {
                // (its shape's own place in the object: none - the other object's offset, if it had one, doesn't apply)
                fb::Table sh = fb::Table::root(fb::Buf{cn.data.data(), cn.data.size()}).table(1).table(1);
                static const float zero[3] = {0, 0, 0}, one[3] = {1, 1, 1};
                for (int f = 1; f <= 3 && sh.ok; f++)
                    if (uint16_t fo = sh.field_off(f)) std::memcpy(cn.data.data() + sh.pos + fo, f == 3 ? one : zero, 12);
                keep.push_back(std::move(cn));
            }
        }
    }
    c.kids = std::move(keep);
    renew_ids(c);
    int64_t rel[3];
    place_in(objects[like], rel);
    const float one[3] = {1, 1, 1}, zero[3] = {0, 0, 0};
    const float *v[3] = {one, zero, pos};
    for (int i = 0; i < 3; i++)
        if (rel[i] >= 0 && (size_t)rel[i] + 12 <= c.data.size()) std::memcpy(c.data.data() + rel[i], v[i], 12);
    nested_set_string(c.data, 0, stem);  // (its name; after the placement: that stays where it was in the data)
    in->insert(in->begin() + (long)idx + 1, std::move(c));
    LevelFile &f = files[objects[like].scene_file];
    f.data = t.write(), f.dirty = true;
    if (file) *file = objects[like].scene_file;
    if (entry) *entry = objects[like].entry, entry->back()++;
    return true;
}

bool Level::reload(Game &g, std::string &err) {
    std::map<std::string, Bytes> ov;
    for (const LevelFile &f : files) if (f.dirty) ov[f.path] = f.data;
    overlay = std::move(ov);
    std::string path = scene_path;
    bool ok = g.kind() == GameKind::Arceus ? load_area(g, path, err) : load(g, path, err);
    return ok;
}

int Level::find_entry(int file, const std::vector<uint32_t> &entry) const {
    if (file < 0 || file >= (int)files.size()) return -1;
    for (size_t i = 0; i < objects.size(); i++)
        if (objects[i].scene_file == file && objects[i].entry == entry && objects[i].owner == (int)i) return (int)i;
    return -1;
}

}  // namespace ls
