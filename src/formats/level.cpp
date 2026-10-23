#include "level.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../fb/flatbuf.h"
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
        if (!g.read(g.files()[fi], f.data, err)) { lv.warnings.push_back(path + ": " + err); return -1; }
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
        if (o.parent >= 0) mat_mul(lv.objects[o.parent].world, o.local, o.world);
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
            o.at[k] = base + tr.pos + fo;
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
            o.at[0] = (size_t)(v.bytes() - d.data()) + i;
            o.owner = (int)lv.objects.size();
            o.layer = layer;
            update_world(o);
            lv.objects.push_back(o);
        }
    }
    void walk(int fi, const std::string &dir, const std::vector<SceneEntry> &es, int parent, int owner) {
        if (++depth > 24) { depth--; return; }
        for (const SceneEntry &e : es) {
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
                walk(tf, path_dir(lv.files[tf].path), ts.entries, me, o.owner);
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
                walk(sf, path_dir(real), ss.entries, parent, owner);
                stack.pop_back();
                layer = keep;
            } else {
                walk(fi, dir, e.kids, parent, owner);  // (other components: their children may hold objects)
            }
        }
        depth--;
    }
};

}  // namespace

bool Level::load(Game &g, const std::string &path, std::string &err) {
    *this = Level();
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

void Level::set_world(int k, const float m[16]) {
    LevelObject &o = objects[k];
    if (o.kind == PlaceKind::None || o.file < 0) return;
    float pinv[16], local[16];
    if (o.parent >= 0) { if (!mat_invert(objects[o.parent].world, pinv)) return; mat_mul(pinv, m, local); }
    else std::memcpy(local, m, 64);
    std::memcpy(o.local, local, 64);
    LevelFile &f = files[o.file];
    if (o.kind == PlaceKind::Matrix) std::memcpy(f.data.data() + o.at[0], local, 64);
    else {
        float s[3], r[3], t[3];
        mat_to_srt(local, s, r, t);
        std::memcpy(f.data.data() + o.at[0], s, 12);
        std::memcpy(f.data.data() + o.at[1], r, 12);
        std::memcpy(f.data.data() + o.at[2], t, 12);
        mat_from_srt(s, r, t, o.local);  // (what the game will rebuild)
    }
    f.dirty = true;
    // it and everything inside it (children come after their parents)
    for (size_t i = (size_t)k; i < objects.size(); i++) {
        LevelObject &x = objects[i];
        if (i != (size_t)k) {
            bool inside = false;
            for (int p = x.parent; p >= 0; p = objects[p].parent) if (p == k) { inside = true; break; }
            if (!inside) continue;
        }
        if (x.parent >= 0) mat_mul(objects[x.parent].world, x.local, x.world);
        else std::memcpy(x.world, x.local, 64);
    }
}

}  // namespace ls
