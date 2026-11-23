#include "interior.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <cstring>
#include <map>
#include <set>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "../vfs/game.h"
#include "../fb/doc.h"
#include "../fb/reflection.h"
#include "message.h"
#include "gltf.h"
#include "importer.h"
#include "model.h"
#include "texture.h"

namespace ls {

namespace {

bool read_orig(Game &g, const std::string &path, Bytes &b, std::string &err) {
    int fi = g.find(fnv1a64(path));
    if (fi < 0) { err = "no " + path; return false; }
    return g.read_original(g.files()[(size_t)fi], b, err);
}

// every string of a FlatBuffer equal to a key renamed (an offset slot is any 4-aligned word pointing at a length-prefixed,
// zero-ended string with that text) - as the Outfit Builder's
void fb_rename(Bytes &b, const std::map<std::string, std::string> &to) {
    for (int pass = 0; pass < 4096; pass++) {
        bool hit = false;
        for (size_t p = 4; p + 4 <= b.size() && !hit; p += 4) {
            uint32_t o;
            std::memcpy(&o, b.data() + p, 4);
            size_t sp = p + o;
            if (!o || sp + 4 > b.size()) continue;
            uint32_t len;
            std::memcpy(&len, b.data() + sp, 4);
            if (len == 0 || len > 512 || sp + 4 + len >= b.size() || b[sp + 4 + len]) continue;
            auto x = to.find(std::string((const char *)b.data() + sp + 4, len));
            if (x == to.end()) continue;
            fb::set_string(b, p, x->second);
            hit = true;
        }
        if (!hit) break;
    }
}

std::vector<std::string> names_with(const Bytes &d, const char *ext) {
    std::vector<std::string> out;
    size_t n = std::strlen(ext);
    for (size_t a = 0; a + 4 < d.size(); a++) {
        size_t b = a;
        while (b < d.size() && (std::isalnum(d[b]) || d[b] == '_' || d[b] == '.' || d[b] == '-')) b++;
        if (b - a > n && !std::memcmp(d.data() + b - n, ext, n)) {
            std::string w((const char *)d.data() + a, b - a);
            if (std::find(out.begin(), out.end(), w) == out.end()) out.push_back(w);
        }
        a = b;
    }
    return out;
}

std::string tagged(const std::string &file, const std::string &tag) {
    size_t d = file.rfind('.');
    return file.substr(0, d) + "_" + tag + file.substr(d);
}

// material `mi`'s texture in `slot` pointed at `name` (a file beside the .trmtr)
bool retex(Bytes &tr, uint32_t mi, const std::string &slot, const std::string &name) {
    fb::Table r = fb::Table::root({tr.data(), tr.size()});
    fb::Vec mats = r.vec(1);
    if (mi >= mats.count || !mats.fits(4)) return false;
    fb::Vec tex = mats.table(mi).vec(2);
    for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) {
        fb::Table tt = tex.table(t);
        if (std::string(tt.string(0)) != slot) continue;
        return fb::set_string(tr, tt.pos + tt.field_off(1), name);
    }
    return false;
}

// material `mi`'s shader option `name` set to `value` ({1 [shader {0 name, 1 [option {0 name, 1 value}]}]})
bool set_option(Bytes &tr, uint32_t mi, const std::string &name, const std::string &value) {
    fb::Table r = fb::Table::root({tr.data(), tr.size()});
    fb::Vec mats = r.vec(1);
    if (mi >= mats.count || !mats.fits(4)) return false;
    fb::Vec sh = mats.table(mi).vec(1);
    for (uint32_t k = 0; k < sh.count && sh.fits(4); k++) {
        fb::Vec op = sh.table(k).vec(1);
        for (uint32_t q = 0; q < op.count && op.fits(4); q++) {
            fb::Table o = op.table(q);
            if (std::string(o.string(0)) == name) return fb::set_string(tr, o.pos + o.field_off(1), value);
        }
    }
    return false;
}

}  // namespace

bool za_interior_model(Game &g, const std::string &base, const std::string &glb, const std::string &tag, InteriorModel &out,
                       std::string &err, int lightmap_level) {
    out = InteriorModel();
    ImportScene sc;
    if (!load_import(glb, sc, err)) return false;
    ImportOptions opt;
    ImportResult ir;
    if (!import_model(g, base, sc, opt, ir, err)) return false;
    for (const std::string &n : ir.notes) out.log += "  " + n + "\n";
    std::string dir = path_dir(base);
    std::map<std::string, Bytes> mine;
    for (auto &[p, b] : ir.files) mine[p] = std::move(b);
    auto load = [&](const std::string &p, Bytes &o) {
        auto m = mine.find(p);
        if (m != mine.end()) { o = m->second; return true; }
        return read_orig(g, p, o, err);
    };
    Bytes mdl;
    if (!load(base, mdl)) return false;
    std::map<std::string, std::string> ren;  // (file names in the model -> its own)
    std::vector<std::string> meshes = names_with(mdl, ".trmsh"), mtrs = names_with(mdl, ".trmtr");
    for (const std::string &n : meshes) ren[n] = tagged(n, tag);
    for (const std::string &n : mtrs) ren[n] = tagged(n, tag);
    fb_rename(mdl, ren);
    out.trmdl = tagged(base, tag);
    out.files.emplace_back(out.trmdl, mdl);
    for (const std::string &ms : meshes) {
        Bytes sh;
        if (!load(dir + ms, sh)) return false;
        std::map<std::string, std::string> bufs;
        for (const std::string &n : names_with(sh, ".trmbf")) bufs[n] = tagged(n, tag);
        fb_rename(sh, bufs);
        out.files.emplace_back(dir + tagged(ms, tag), sh);
        for (auto &[bf, nb] : bufs) {
            Bytes bb;
            if (!load(dir + bf, bb)) return false;
            out.files.emplace_back(dir + nb, std::move(bb));
        }
    }
    // the materials: every one that got a picture gets textures of its own
    std::map<std::string, int> pic;  // (material name -> image)
    for (auto &[n, i] : sc.rig.material_image) pic[n] = i;
    std::map<std::string, Bytes> made;  // (new texture file name -> BNTX)
    auto bntx = [&](const std::string &like, const std::string &name, const uint8_t *px, uint32_t w, uint32_t h) {
        if (made.count(name)) return true;
        Bytes ob, nb;
        Bntx bx;
        if (!read_orig(g, like, ob, err) || !bx.parse(ob, err) || bx.tex.empty() || !bx.replaced(0, px, w, h, nb, err)) {
            err = like + ": " + err;
            return false;
        }
        made[name] = std::move(nb);
        return true;
    };
    auto plain = [&](const std::string &like, const std::string &name, uint8_t r, uint8_t gg, uint8_t b, uint8_t a) {
        std::vector<uint8_t> px(16 * 16 * 4);
        for (size_t k = 0; k < px.size(); k += 4) px[k] = r, px[k + 1] = gg, px[k + 2] = b, px[k + 3] = a;
        return bntx(like, name, px.data(), 16, 16);
    };
    for (const std::string &mt : mtrs) {
        Bytes tr;
        if (!read_orig(g, dir + mt, tr, err)) return false;
        fb::Table r = fb::Table::root({tr.data(), tr.size()});
        fb::Vec mats = r.vec(1);
        struct Job { uint32_t mi; std::string slot, name; };
        std::vector<Job> jobs, opts;
        for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) {
            fb::Table m = mats.table(i);
            std::string mname(m.string(0));
            auto p = pic.find(mname);
            if (p == pic.end() || p->second < 0 || p->second >= (int)sc.rig.images.size()) continue;
            std::vector<uint8_t> px;
            uint32_t w = 0, h = 0;
            if (!png_read(sc.rig.images[(size_t)p->second].data, px, w, h, err)) { err = mname + "'s picture: " + err + " (PNG only)"; return false; }
            fb::Vec tex = m.vec(2);
            for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) {
                std::string slot(tex.table(t).string(0)), old(tex.table(t).string(1));
                std::string like = path_normalize(dir + old), nn;
                bool ok = true;
                if (slot == "BaseColorMap") nn = tag + "_" + mname + "_alb.bntx", ok = bntx(like, nn, px.data(), w, h);
                else if (slot == "LightMap") { (void)lightmap_level; opts.push_back({i, "EnableLightMap", "False"}); }  // (an array texture: the
                // baked light is turned off instead - the material's shader variant without it, lit by the scene)
                else if (slot == "NormalMap") nn = tag + "_nrm.bntx", ok = plain(like, nn, 128, 128, 255, 255);
                else if (slot == "RoughnessMap") nn = tag + "_rgn.bntx", ok = plain(like, nn, 230, 230, 230, 255);
                else if (slot == "MetallicMap") nn = tag + "_mtl.bntx", ok = plain(like, nn, 0, 0, 0, 255);
                else if (slot == "EmissionColorMap") nn = tag + "_emv.bntx", ok = plain(like, nn, 0, 0, 0, 255);
                else if (slot == "AOMap") nn = tag + "_ao.bntx", ok = plain(like, nn, 255, 255, 255, 255);
                if (!ok) return false;
                if (!nn.empty()) jobs.push_back({i, slot, nn});
            }
            out.log += "  " + mname + ": " + std::to_string(w) + "x" + std::to_string(h) + " picture\n";
        }
        for (const Job &j : jobs)
            if (!retex(tr, j.mi, j.slot, j.name)) { err = mt + ": material " + std::to_string(j.mi) + "'s " + j.slot + " can't be repointed"; return false; }
        for (const Job &j : opts)
            if (!set_option(tr, j.mi, j.slot, j.name)) { err = mt + ": material " + std::to_string(j.mi) + "'s option " + j.slot + " can't be set"; return false; }
            else out.log += "  material " + std::to_string(j.mi) + ": " + j.slot + " = " + j.name + "\n";
        out.files.emplace_back(dir + tagged(mt, tag), std::move(tr));
    }
    for (auto &[n, b] : made) out.files.emplace_back(dir + n, std::move(b));
    return true;
}

}  // namespace ls

// ------------------------------------------------------------------ scenes
#include "../fb/builder.h"
#include "scene.h"

namespace ls {
namespace {

// a [ubyte] vector field (path of table fields, the last one the vector) as bytes; empty when absent
Bytes get_vec(const Bytes &d, const std::vector<int> &path) {
    fb::Table t = fb::Table::root(fb::Buf{d.data(), d.size()});
    for (size_t i = 0; i + 1 < path.size() && t.ok; i++) t = t.table(path[i]);
    if (!t.ok) return {};
    fb::Vec v = t.vec(path.back());
    if (!v || !v.bytes_ok()) return {};
    return Bytes(v.bytes(), v.bytes() + v.count);
}
// the vector replaced: a new one appended (its data 16-aligned, as nested FlatBuffers want), the field pointed at it
bool set_vec(Bytes &d, const std::vector<int> &path, const Bytes &v) {
    fb::Table t = fb::Table::root(fb::Buf{d.data(), d.size()});
    for (size_t i = 0; i + 1 < path.size() && t.ok; i++) t = t.table(path[i]);
    uint16_t fo = t.ok ? t.field_off(path.back()) : 0;
    if (!fo) return false;
    size_t slot = t.pos + fo;
    while ((d.size() + 4) % 16) d.push_back(0);
    size_t at = d.size();
    uint32_t n = (uint32_t)v.size(), rel = (uint32_t)(at - slot);
    d.resize(at + 4 + n);
    std::memcpy(d.data() + at, &n, 4);
    std::memcpy(d.data() + at + 4, v.data(), n);
    while (d.size() % 16) d.push_back(0);
    std::memcpy(d.data() + slot, &rel, 4);
    return true;
}
// n floats written at a field (an inline struct or scalar) of a nested table, in place
bool set_floats(Bytes &d, const std::vector<int> &path, const float *f, int n) {
    fb::Table t = fb::Table::root(fb::Buf{d.data(), d.size()});
    for (size_t i = 0; i + 1 < path.size() && t.ok; i++) t = t.table(path[i]);
    uint16_t fo = t.ok ? t.field_off(path.back()) : 0;
    if (!fo || t.pos + fo + 4 * (size_t)n > d.size()) return false;
    std::memcpy(d.data() + t.pos + fo, f, 4 * (size_t)n);
    return true;
}
bool read_scene(Game &g, const std::string &path, SceneTree &t, std::string &err) {
    Bytes b;
    int fi = g.find(fnv1a64(path));
    if (fi < 0) { err = "no " + path; return false; }
    if (!g.read(g.files()[(size_t)fi], b, err)) return false;  // (a mod's copy when it has one)
    if (!t.read(b, err)) { err = path + ": " + err; return false; }
    return true;
}
// the first entry (depth first) whose component data has the string `name` at root field 0
SceneNode *find_named(std::vector<SceneNode> &v, const std::string &type, const std::string &name) {
    for (SceneNode &n : v) {
        if (n.type == type && n.has_data) {
            fb::Table r = fb::Table::root(fb::Buf{n.data.data(), n.data.size()});
            if (r.ok && std::string(r.string(0)) == name) return &n;
        }
        if (SceneNode *k = find_named(n.kids, type, name)) return k;
    }
    return nullptr;
}

// a map change door (an ObjectTemplate of map_change_door.trsot, as the game's) made from `n`: name, place, glue
bool make_door(SceneNode &n, const InteriorDoor &d, std::string &err) {
    if (!nested_set_string(n.data, 0, d.name)) { err = "the door template has no name"; return false; }
    // (field 5: the object's own SceneObject {0 name, 1 transform {0 scale, 1 rotation (radians), 2 position}})
    Bytes so = get_vec(n.data, {5});
    if (so.empty()) { err = "the door template has no object"; return false; }
    float rot[3] = {0, d.yaw * 3.14159265f / 180.f, 0};
    if (!nested_set_string(so, 0, d.name) || !set_floats(so, {1, 1}, rot, 3) || !set_floats(so, {1, 2}, d.pos, 3)) { err = "the door object's place can't be set"; return false; }
    if (!set_vec(n.data, {5}, so)) { err = "the door object can't be written"; return false; }
    n.id = fnv1a64("lz_door_" + d.name);
    for (SceneNode &k : n.kids) {
        if (k.type == "trinity_ScenePoint") {
            fb::Table r = fb::Table::root(fb::Buf{k.data.data(), k.data.size()});
            if (std::string(r.string(0)) == "ExitPoint" && !set_floats(k.data, {1}, d.exit_point, 3)) { err = "the door's exit point can't be set"; return false; }
        }
        if (k.type == "ik_TagComponent") {  // ("InteractDoor#IsEntrance=N": the same length, in place)
            static const char tag[] = "InteractDoor#IsEntrance=";
            for (size_t p = 0; p + sizeof tag < k.data.size(); p++)
                if (!std::memcmp(k.data.data() + p, tag, sizeof tag - 1)) k.data[p + sizeof tag - 1] = d.entrance ? '1' : '0';
        }
        if (k.type != "trinity_GluePlugin") continue;
        // glue {0 id, 1 guid, 2 [ubyte] {0 hash, 2 {1 map, 2 door, 3 fade, 4, 5 open cmd, 6}, 3 {1 close cmd, 2, 3 yaw (degrees), 4}, 4 {..}}}
        Bytes gl = get_vec(k.data, {2});
        if (gl.empty()) { err = "the door's glue has no data"; return false; }
        bool ok = nested_set_string_at(gl, {2, 1}, d.to_map) && nested_set_string_at(gl, {2, 2}, d.to_door) &&
                  nested_set_string_at(gl, {2, 5}, d.open_cmd) && nested_set_string_at(gl, {3, 1}, d.close_cmd);
        if (!ok) { err = "the door's glue strings can't be set"; return false; }
        if (!set_floats(gl, {3, 3}, &d.yaw, 1)) err = "";  // (a glue without its yaw keeps 0)
        if (!set_vec(k.data, {2}, gl)) { err = "the door's glue can't be written"; return false; }
    }
    return true;
}

}  // namespace

static const char *kDoorScene = "world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn";
static const char *kDoorTemplate = "mj_t1_1a";  // (Hotel Z's front door: its glue has every field)
static const char *kBoxScene = "world/ik_scene/field/area/t1/sub_scene/t1_bk04_subq01_sa_replace01_/t1_bk04_subq01_sa_replace01_0.trscn";
static const char *kBoxObject = "bk_subq01_sa_replace01_col";  // (a solid box: a cafe table's)
static const char *kTemplateArea = "world/ik_scene/field/area/t1_i003_/t1_i003_0.trscn";

bool za_add_door(Game &g, const std::string &scene_path, const std::string &copy_of, const InteriorDoor &d, Bytes &out, std::string &log,
                 std::string &err) {
    SceneTree t;
    if (!read_scene(g, scene_path, t, err)) return false;
    for (size_t i = 0; i < t.entries.size(); i++)  // (made again: an older copy of this door out)
        if (t.entries[i].type == "trinity_ObjectTemplate") {
            fb::Table r = fb::Table::root(fb::Buf{t.entries[i].data.data(), t.entries[i].data.size()});
            if (std::string(r.string(0)) == d.name) { t.entries.erase(t.entries.begin() + (long)i); i--; }
        }
    SceneNode *src = find_named(t.entries, "trinity_ObjectTemplate", copy_of);
    if (!src) { err = scene_path + " has no door " + copy_of; return false; }
    SceneNode n = *src;
    if (!make_door(n, d, err)) return false;
    t.entries.push_back(std::move(n));
    out = t.write();
    char ln[256];
    std::snprintf(ln, sizeof ln, "  door %s at %.2f %.2f %.2f facing %.1f -> %s %s\n", d.name.c_str(), d.pos[0], d.pos[1], d.pos[2], d.yaw,
                  d.to_map.c_str(), d.to_door.c_str());
    log += ln;
    return true;
}

bool za_interior_scenes(Game &g, const InteriorSpec &s, std::vector<std::pair<std::string, Bytes>> &files, std::string &log, std::string &err) {
    const std::string area = "world/ik_scene/field/area/";
    std::string gim_rel = "../" + s.map + "/sub_scene/" + s.map + "_gimmick/" + s.map + "_map_change_gimmick_/" + s.map + "_map_change_gimmick.trscn";
    std::string gim_path = area + s.map + "/sub_scene/" + s.map + "_gimmick/" + s.map + "_map_change_gimmick_/" + s.map + "_map_change_gimmick_0.trscn";
    // ---- the way out: a scene of its own with one door
    SceneTree doors, gim;
    if (!read_scene(g, kDoorScene, doors, err)) return false;
    SceneNode *dsrc = find_named(doors.entries, "trinity_ObjectTemplate", kDoorTemplate);
    if (!dsrc) { err = std::string("no door ") + kDoorTemplate; return false; }
    SceneNode door = *dsrc;
    InteriorDoor ex = s.exit;
    ex.entrance = false;
    if (!make_door(door, ex, err)) return false;
    gim.name = s.map + "_map_change_gimmick", gim.has_name = true;
    gim.label = "---- Default ----", gim.has_label = true;
    gim.flag = 1, gim.has_flag = true;
    gim.entries.push_back(std::move(door)), gim.has_entries = true;
    files.emplace_back(gim_path, gim.write());
    // ---- the area: the template's layout, its own content
    SceneTree t, boxes;
    if (!read_scene(g, kTemplateArea, t, err) || !read_scene(g, kBoxScene, boxes, err)) return false;
    SceneNode *bsrc = find_named(boxes.entries, "trinity_SceneObject", kBoxObject);
    if (!bsrc) { err = "no box template"; return false; }
    std::vector<SceneNode> es;
    for (SceneNode &e : t.entries) {
        fb::Table r = fb::Table::root(fb::Buf{e.data.data(), e.data.size()});
        std::string nm = r.ok ? std::string(r.string(0)) : "";
        if (e.type == "trinity_SceneObject" && nm == "t1_i003") {  // (the model object: ours, without the template's collision meshes)
            SceneNode m = e;
            nested_set_string(m.data, 0, s.map);
            m.id = fnv1a64("lz_area_" + s.map);
            std::vector<SceneNode> kids;
            for (SceneNode &k : m.kids)
                if (k.type == "trinity_ModelComponent") {
                    nested_set_string(k.data, 0, s.model);
                    nested_set_string(k.data, 1, s.map + "_ModelComponentT");
                    kids.push_back(k);
                }
            m.kids = std::move(kids);
            for (size_t x = 0; x < s.extra_models.size(); x++) {  // (copies of the model object with another model)
                SceneNode o = m;
                nested_set_string(o.data, 0, s.map + "_extra" + std::to_string(x));
                o.id = fnv1a64("lz_extra_" + s.map + s.extra_models[x]);
                for (SceneNode &k : o.kids) nested_set_string(k.data, 0, s.extra_models[x]), nested_set_string(k.data, 1, s.map + "_extra_ModelComponentT");
                es.push_back(std::move(o));
            }
            es.insert(es.end() - (long)s.extra_models.size() - 0, std::move(m));
        }
    }
    if (es.empty()) { err = "the template area has no model object"; return false; }
    for (size_t i = 0; i < s.boxes.size(); i++) {
        const auto &b = s.boxes[i];
        SceneNode o = *bsrc;
        char nm[64];
        std::snprintf(nm, sizeof nm, "%s_col%03zu", s.map.c_str(), i);
        nested_set_string(o.data, 0, nm);
        float one[3] = {1, 1, 1}, zero[3] = {0, 0, 0};
        float c[3] = {(b[0] + b[3]) / 2, (b[1] + b[4]) / 2, (b[2] + b[5]) / 2};
        float k = s.half_extents ? 0.5f : 1.f;
        float ext[3] = {(b[3] - b[0]) * k, (b[4] - b[1]) * k, (b[5] - b[2]) * k};
        if (!set_floats(o.data, {1, 0}, one, 3) || !set_floats(o.data, {1, 1}, zero, 3) || !set_floats(o.data, {1, 2}, c, 3)) { err = "box place"; return false; }
        o.id = fnv1a64(std::string("lz_box_") + nm);
        for (SceneNode &kc : o.kids)
            if (kc.type == "trinity_CollisionComponent" &&
                (!set_floats(kc.data, {1, 1, 0}, zero, 3) || !set_floats(kc.data, {1, 1, 1}, ext, 3) || !set_floats(kc.data, {1, 1, 2}, zero, 3))) {
                err = "box size";
                return false;
            }
        es.push_back(std::move(o));
    }
    SceneNode sub;
    sub.type = "SubScene", sub.has_type = true;
    {
        fb::NodeP r = fb::node();
        r->string(0, gim_rel).u32(1, 4);
        sub.data = fb::build(*r), sub.has_data = true;
    }
    es.push_back(std::move(sub));
    t.entries = std::move(es);
    t.name = s.map;
    t.refs = {gim_rel}, t.has_refs = true;
    files.emplace_back(area + s.map + "_/" + s.map + "_0.trscn", t.write());
    char ln[200];
    std::snprintf(ln, sizeof ln, "  area %s: model %s, %zu collision boxes, way out %s -> %s %s\n", s.map.c_str(), s.model.c_str(), s.boxes.size(),
                  s.exit.name.c_str(), s.exit.to_map.c_str(), s.exit.to_door.c_str());
    log += ln;
    return true;
}

std::string za_door_map(const std::string &scene_path) {
    const std::string pre = "world/ik_scene/field/area/";
    if (scene_path.compare(0, pre.size(), pre)) return "";
    size_t e = scene_path.find('/', pre.size());
    if (e == std::string::npos || scene_path.compare(e, 11, "/sub_scene/")) return "";
    return scene_path.substr(pre.size(), e - pre.size());
}

bool maps_ini_set(const std::string &path, const InteriorDoor &d, const std::string &at, std::string &err) {
    std::vector<std::string> keep;
    {
        std::ifstream in(path);
        for (std::string ln; std::getline(in, ln);) {
            size_t a = ln.find_first_not_of(" \t"), eq = ln.find('=');
            if (a != std::string::npos && eq != std::string::npos && ln[a] != '#') {
                std::string k = ln.substr(a, eq - a);
                k.erase(k.find_last_not_of(" \t") + 1);
                if (k == d.to_map) continue;
            }
            keep.push_back(ln);
        }
    }
    if (keep.empty()) keep.push_back("# Legends Studio: where to stand outside the door into each of this mod's maps (<map> = <outside map> x y z yaw).");
    float h = d.yaw * 3.14159265f / 180.f;  // (the door's ExitPoint, in front of it: its own +z turned by its yaw)
    float x = d.pos[0] + d.exit_point[0] * std::cos(h) + d.exit_point[2] * std::sin(h);
    float z = d.pos[2] - d.exit_point[0] * std::sin(h) + d.exit_point[2] * std::cos(h);
    char ln[256];
    std::snprintf(ln, sizeof ln, "%s = %s %.3f %.3f %.3f %.2f", d.to_map.c_str(), at.c_str(), x, d.pos[1] + d.exit_point[1], z, d.yaw);
    keep.push_back(ln);
    std::ofstream out(path, std::ios::trunc);
    if (!out) { err = "can't write"; return false; }
    for (const std::string &l : keep) out << l << "\n";
    return true;
}

namespace {
const char *kAreaTable = "world/ik_data/field/area/field_scene_area/field_scene_area_array.bin";
const char *const kLangs[] = {"English", "French", "German", "Italian", "Spanish", "JPN", "JPN_KANJI", "Korean", "Simp_Chinese", "Trad_Chinese"};
bool area_doc(Game &g, fb::Schema &sc, fb::Doc &doc, int &fi, std::string &err) {
    std::string path = kAreaTable;
    g.names().add(path), g.names().add(path.substr(0, path.rfind('.')) + ".bfbs"), g.refresh_names();
    fi = g.find(fnv1a64(path));
    int si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
    Bytes d, sb;
    if (fi < 0 || si < 0 || !g.read(g.files()[(size_t)fi], d, err) || !g.read(g.files()[(size_t)si], sb, err) || !sc.parse(sb.data(), sb.size(), err)) {
        if (err.empty()) err = "no map table";
        return false;
    }
    return doc.read(sc, d.data(), d.size(), err);
}
}  // namespace

bool za_area_settings(Game &g, const std::string &map, const std::string &copy_of, const std::vector<std::pair<std::string, std::string>> &kv,
                      std::string &log, std::string &err) {
    fb::Schema sc;
    fb::Doc doc;
    int fi;
    if (!area_doc(g, sc, doc, fi, err)) return false;
    fb::DVal *vals = doc.at("values");
    int row = -1, src = -1;
    for (size_t i = 0; vals && i < vals->items.size(); i++) {
        std::string n = doc.get_string("values/" + std::to_string(i) + "/areaInfo/areaName");
        if (n == map) row = (int)i;
        if (n == copy_of) src = (int)i;
    }
    if (row < 0) {
        if (src < 0) { err = "no map " + map + (copy_of.empty() ? "" : " and no map " + copy_of + " to copy"); return false; }
        doc.duplicate("values", (size_t)src);
        vals = doc.at("values");
        fb::DVal cp = vals->items[(size_t)src + 1];  // (the copy last: the game's own rows keep their places)
        vals->items.erase(vals->items.begin() + src + 1);
        vals->items.push_back(cp);
        doc.reshaped = true;
        row = (int)vals->items.size() - 1;
        std::string at = "values/" + std::to_string(row) + "/areaInfo/";
        if (!doc.set_string(at + "areaName", map) || !doc.set_string(at + "scenePath", "world/ik_scene/field/area/" + map + "_/" + map + ".trscn")) {
            err = "the copied row can't be renamed";
            return false;
        }
        log += "  " + map + ": a copy of " + copy_of + "'s row\n";
    }
    std::string at = "values/" + std::to_string(row) + "/areaInfo/";
    std::vector<std::pair<std::string, std::string>> raw;  // (row field, value)
    auto flag = [](const std::string &v) { return v == "1" || v == "true" || v == "yes" || v == "on" ? std::string("true") : std::string("false"); };
    auto notflag = [&](const std::string &v) { return flag(v) == "true" ? std::string("false") : std::string("true"); };
    for (const auto &[k, v] : kv) {
        if (k == "name") {
            size_t n = 0;
            for (const char *l : kLangs) {
                std::string dat = std::string("ik_message/dat/") + l + "/common/place_name.dat";
                g.names().add(dat), g.names().add(dat.substr(0, dat.size() - 4) + ".tbl");
                g.refresh_names();
                if (g.find(fnv1a64(dat)) < 0) continue;
                MsgFile *m = messages().get(g, dat);
                int i = m ? m->find("PLACENAME_" + map) : -1;
                bool ok = i >= 0 ? messages().set(dat, (size_t)i, v) : messages().add_line(g, dat, "PLACENAME_" + map, v);
                n += ok;
            }
            if (!n) { err = "no place_name.dat to write the name into"; return false; }
            if (!messages().save(g, err)) return false;
            raw.push_back({"mainAreaName", "PLACENAME_" + map});
            log += "  name \"" + v + "\" (PLACENAME_" + map + ", " + std::to_string(n) + " languages)\n";
        } else if (k == "music") raw.push_back({"bgm", v == "none" ? "" : v});
        else if (k == "ambience") raw.push_back({"soundEffect", v == "none" ? "" : v});
        else if (k == "weather") raw.push_back({"weatherTable", v == "main" ? "weather_table_main" : v});
        else if (k == "time") {
            if (v == "clock") raw.push_back({"lightFile_p1", ""});
            else if (v == "interior") raw.push_back({"lightFile_p1", "env_interior_24h"});
            else if (v == "night") raw.push_back({"lightFile_p1", "env_t1_tower_bousou2"});
            else raw.push_back({"lightFile_p1", v});
        } else if (k == "light") raw.push_back({"lightFile_p2", v == "none" ? "" : v});
        else if (k == "outdoor") {
            bool o = flag(v) == "true";
            raw.push_back({"areaType", o ? "2" : "4"}), raw.push_back({"isRoom", o ? "false" : "true"});
            raw.push_back({"shadowPresetName", o ? "field" : "room"}), raw.push_back({"areaCategory", o ? "outdoor" : "room"});
        } else if (k == "ride") raw.push_back({"canRide", flag(v)});
        else if (k == "balls") raw.push_back({"prohibitReadyBallThrow", notflag(v)});
        else if (k == "partner") raw.push_back({"prohibitPartnerPutout", notflag(v)});
        else if (k == "safe") raw.push_back({"isSafety", flag(v)});
        else if (k == "start") {
            float p[4] = {0, 0, 0, 0};
            if (std::sscanf(v.c_str(), "%f,%f,%f,%f", &p[0], &p[1], &p[2], &p[3]) < 3) { err = "start=x,y,z[,yaw]"; return false; }
            const char *ax[3] = {"x", "y", "z"};
            for (int i = 0; i < 3; i++) raw.push_back({std::string("defaultStartPosition/") + ax[i], std::to_string(p[i])});
            raw.push_back({"defaultStartYaw", std::to_string(p[3])});
        } else raw.push_back({k, v});
    }
    for (const auto &[k, v] : raw) {
        const fb::DVal *cur = doc.at(at + k);
        bool ok = cur && cur->kind == fb::DVal::String ? doc.set_string(at + k, v) : doc.set_scalar(at + k, v);
        if (!ok) { err = k + ": not a field of the row (or a bad value: " + v + ")"; return false; }
        log += "  " + k + " = \"" + v + "\"\n";
    }
    Bytes out = doc.write();
    return g.write_mod(g.files()[(size_t)fi], out, err);
}

std::vector<std::string> za_area_values(Game &g, const std::string &what, std::string &err) {
    std::vector<std::string> out;
    fb::Schema sc;
    fb::Doc doc;
    int fi;
    if (!area_doc(g, sc, doc, fi, err)) return out;
    std::string field = what == "music" ? "bgm" : what == "ambience" ? "soundEffect" : what == "time" ? "lightFile_p1" : what == "light" ? "lightFile_p2"
                       : what == "weather" ? "weatherTable" : what;
    std::map<std::string, std::vector<std::string>> by;
    fb::DVal *vals = doc.at("values");
    for (size_t i = 0; vals && i < vals->items.size(); i++) {
        std::string p = "values/" + std::to_string(i) + "/areaInfo/";
        by[doc.get_string(p + field)].push_back(doc.get_string(p + "areaName"));
    }
    for (auto &[v, rows] : by) {
        std::string l = (v.empty() ? "\"\"" : v) + "  (" + std::to_string(rows.size()) + ":";
        for (size_t i = 0; i < rows.size() && i < 6; i++) l += " " + rows[i];
        out.push_back(l + (rows.size() > 6 ? " ...)" : ")"));
    }
    return out;
}

}  // namespace ls
