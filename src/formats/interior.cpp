#include "interior.h"
#include "navgen.h"
#include "lightbake.h"
#include "mapatlas.h"
#include "havokcol.h"
#include "gltf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <functional>
#include <cstring>
#include <map>
#include <set>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "../fb/raw.h"
#include "../vfs/game.h"
#include "../fb/doc.h"
#include "../fb/reflection.h"
#include "message.h"
#include "npc.h"
#include "gltf.h"
#include "importer.h"
#include "model.h"
#include "texture.h"
#include "../core/json.h"
#include "rig.h"
#include "skeleton.h"
#include "skybox.h"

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

// material `mi`'s int parameter `name` (field 9: [{0 name, 1 value}]) set: in place when its value is stored, else (a default 0
// is left out) a new entry {name, value} appended to the buffer and the list's slot pointed at it (offsets point forward)
// material `mi`'s value `name` set in place: a float (list 4), a vector of 4 (list 7) or an int (list 9) that the file stores
// (n values: 1 or 4); false when the material has no stored value of that name
bool set_param(Bytes &tr, uint32_t mi, const std::string &name, const float *v, int n) {
    fb::Table r = fb::Table::root({tr.data(), tr.size()});
    fb::Vec mats = r.vec(1);
    if (mi >= mats.count || !mats.fits(4)) return false;
    for (int list : {4, 7, 9}) {
        fb::Vec l = mats.table(mi).vec(list);
        for (uint32_t k = 0; k < l.count && l.fits(4); k++) {
            fb::Table t = l.table(k);
            if (std::string(t.string(0)) != name) continue;
            uint16_t fo = t.field_off(1);
            size_t bytes = list == 7 ? 16 : 4;
            if (!fo || t.pos + fo + bytes > tr.size()) return false;
            if (list == 9) { int32_t iv = (int32_t)std::lround(v[0]); std::memcpy(tr.data() + t.pos + fo, &iv, 4); return true; }
            if (list == 7 && n < 4) return false;
            std::memcpy(tr.data() + t.pos + fo, v, bytes);
            return true;
        }
    }
    return false;
}

// (list 9 ints, list 4 floats: the same {0 name, 1 value} entries - a value equal to the default isn't stored)
static bool put_scalar_param(Bytes &tr, uint32_t mi, int list, const std::string &name, const void *value4);
bool set_int_param(Bytes &tr, uint32_t mi, const std::string &name, int32_t value) { return put_scalar_param(tr, mi, 9, name, &value); }
bool set_float_param(Bytes &tr, uint32_t mi, const std::string &name, float value) { return put_scalar_param(tr, mi, 4, name, &value); }
static bool put_scalar_param(Bytes &tr, uint32_t mi, int list, const std::string &name, const void *value) {
    fb::Table r = fb::Table::root({tr.data(), tr.size()});
    fb::Vec mats = r.vec(1);
    if (mi >= mats.count || !mats.fits(4)) return false;
    fb::Vec in = mats.table(mi).vec(list);
    for (uint32_t k = 0; k < in.count && in.fits(4); k++) {
        fb::Table t = in.table(k);
        if (std::string(t.string(0)) != name) continue;
        uint16_t fo = t.field_off(1);
        if (fo && t.pos + fo + 4 <= tr.size()) {
            std::memcpy(tr.data() + t.pos + fo, value, 4);
            return true;
        }
        size_t slot = in.pos + 4 * (size_t)k;
        while (tr.size() % 4) tr.push_back(0);
        size_t vt = tr.size();
        const uint16_t vtab[4] = {8, 12, 4, 8};  // (vtable: its size, the table's, field 0 at +4, field 1 at +8)
        tr.insert(tr.end(), (const uint8_t *)vtab, (const uint8_t *)vtab + 8);
        size_t tb = tr.size();
        int32_t so = (int32_t)(tb - vt);
        uint32_t str_rel = 12 - 4;  // (the name: right after the table, from field 0's spot)
        tr.insert(tr.end(), (const uint8_t *)&so, (const uint8_t *)&so + 4);
        tr.insert(tr.end(), (const uint8_t *)&str_rel, (const uint8_t *)&str_rel + 4);
        tr.insert(tr.end(), (const uint8_t *)value, (const uint8_t *)value + 4);
        uint32_t n = (uint32_t)name.size();
        tr.insert(tr.end(), (const uint8_t *)&n, (const uint8_t *)&n + 4);
        tr.insert(tr.end(), name.begin(), name.end());
        tr.push_back(0);
        while (tr.size() % 4) tr.push_back(0);
        uint32_t rel = (uint32_t)(tb - slot);
        std::memcpy(tr.data() + slot, &rel, 4);
        return true;
    }
    return false;
}

}  // namespace

// a game path as seen from folder `from` ("a/b/c/" + "a/x/y.bntx" -> "../../x/y.bntx")
static std::string rel_path(const std::string &from, const std::string &to) {
    std::vector<std::string> f, t;
    for (size_t a = 0, b; (b = from.find('/', a)) != std::string::npos; a = b + 1) f.push_back(from.substr(a, b - a));
    size_t a = 0;
    for (size_t b; (b = to.find('/', a)) != std::string::npos; a = b + 1) t.push_back(to.substr(a, b - a));
    size_t c = 0;
    while (c < f.size() && c < t.size() && f[c] == t[c]) c++;
    std::string r;
    for (size_t i = c; i < f.size(); i++) r += "../";
    for (size_t i = c; i < t.size(); i++) r += t[i] + "/";
    return r + to.substr(a);
}

// "<mesh>#lod<k>" -> "<mesh>" (and k; 0 for a mesh without it): a lower level of detail of that mesh's model (group_by_mesh)
static std::string lod_key(const std::string &mesh, int *lod = nullptr) {
    size_t at = mesh.rfind("#lod");
    if (lod) *lod = 0;
    if (at == std::string::npos || at + 4 >= mesh.size()) return mesh;
    if (lod) *lod = std::atoi(mesh.c_str() + at + 4);
    return mesh.substr(0, at);
}

// a model file: .glb / .gltf / .obj as Studio reads them; .fbx (and .dae, .3ds, .blend) through Blender, when it's installed,
// converted to a GLB beside the system's temporary files first
bool load_fbx_or_import(const std::string &file, ImportScene &sc, std::string &err) {
    std::string e = file.substr(file.rfind('.') + 1);
    for (char &c : e) c = (char)std::tolower((unsigned char)c);
    if (e != "fbx" && e != "dae" && e != "3ds" && e != "blend") return load_import(file, sc, err);
    std::string tmp = (std::filesystem::temp_directory_path() / ("ls_import_" + std::to_string(std::hash<std::string>()(file)) + ".glb")).string();
    std::string py = (std::filesystem::temp_directory_path() / "ls_to_glb.py").string();
    {
        std::ofstream f(py);
        f << "import bpy, sys\na = sys.argv[sys.argv.index('--') + 1:]\nbpy.ops.wm.read_factory_settings(use_empty=True)\n"
             "x = a[0].lower()\n"
             "if x.endswith('.fbx'): bpy.ops.import_scene.fbx(filepath=a[0])\n"
             "elif x.endswith('.dae'): bpy.ops.wm.collada_import(filepath=a[0])\n"
             "elif x.endswith('.3ds'): bpy.ops.import_scene.max3ds(filepath=a[0])\n"
             "else: bpy.ops.wm.open_mainfile(filepath=a[0])\n"
             "bpy.ops.export_scene.gltf(filepath=a[1], export_format='GLB', export_image_format='AUTO')\n";
    }
    std::string cmd = "blender -b --python \"" + py + "\" -- \"" + file + "\" \"" + tmp + "\" > /dev/null 2>&1";
#ifdef _WIN32
    cmd = "blender.exe -b --python \"" + py + "\" -- \"" + file + "\" \"" + tmp + "\" > NUL 2>&1";
#endif
    if (std::system(cmd.c_str()) != 0 || !std::filesystem::exists(tmp)) {
        err = file + ": ." + e + " files are read through Blender (blender on the PATH), which couldn't convert it - export a .glb from your 3D program instead";
        return false;
    }
    bool ok = load_import(tmp, sc, err);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return ok;
}

// a material's name made safe for the game's files ("<tag>_<n>_<name>": letters, digits and _, at most 48 characters)
static std::string clone_name(const std::string &tag, size_t n, const std::string &name) {
    std::string c = tag + "_" + std::to_string(n) + "_";
    for (char ch : name) {
        if (c.size() >= 48) break;
        c.push_back(std::isalnum((unsigned char)ch) ? (char)std::tolower((unsigned char)ch) : '_');
    }
    return c;
}

// a builder tree copied whole (its tables its own: editing the copy leaves the original)
static fb::NodeP deep_copy(const fb::NodeP &n) {
    if (!n) return n;
    fb::NodeP c = std::make_shared<fb::WNode>(*n);
    for (fb::Field &f : c->fields) {
        if (f.table) f.table = deep_copy(f.table);
        for (fb::NodeP &t : f.tables) t = deep_copy(t);
    }
    return c;
}

// copies of materials added to a .trmtr: clones[k] = {template's index, new name}, each a whole copy of its template under its own
// name. The file is written again from its tables (fb/raw.h), laid out as the game's own. (Copies drew their template's
// textures in game until every new texture got a name of its own inside its BNTX: bntx_rename.) Material table: {0 name, 1 [shader {0 name, 1 [option {0 name, 1 value}]}], 2 [texture {0 slot, 1 file, 2 index}],
// 3 [sampler (numbers)], 4-12 [{0 name, 1 value}] parameter lists, 13 / 14 tables, 15 render type}.
struct MtrCopy {
    uint32_t from;            // the template's index
    std::string name;         // the copy's name
    const Bytes *src = nullptr;  // (the template's .trmtr when it's another file's - a game water material: its textures' paths are
                                 // relative to its folder, ../../../../share_tex/..., the same from every field/model/<a>/<b>/<c>/)
};
// (keep: only the materials named in it stay - the base's own that no part uses would each load their textures with every model)
static const fb::RawShape &trmtr_shape();
static bool trmtr_clone_into(Bytes &tr, fb::NodeP &r, fb::Field *mats, const std::vector<MtrCopy> &clones, std::string &err,
                             const std::set<std::string> *keep);
// a material's render type (field 15: "Opaque", "Blend", "Add"...) set
static bool trmtr_set_render(Bytes &tr, const std::string &mat, const std::string &render, std::string &err) {
    fb::Table root = fb::Table::root({tr.data(), tr.size()});
    if (!root.ok) { err = "not a material file"; return false; }
    fb::NodeP r = fb::raw_read(root, trmtr_shape());
    fb::Field *mats = fb::raw_field(*r, 1);
    if (!mats) { err = "no materials"; return false; }
    bool done = false;
    for (fb::NodeP &m : mats->tables) {
        const fb::Field *nf = fb::raw_field(*m, 0);
        if (!nf || nf->str != mat) continue;
        fb::Field rf;
        rf.kind = fb::Field::String, rf.id = 15, rf.str = render;
        fb::raw_set(*m, rf);
        done = true;
    }
    if (!done) { err = "no material " + mat; return false; }
    tr = fb::build(*r);
    return true;
}
static bool trmtr_clone(Bytes &tr, const std::vector<MtrCopy> &clones, std::string &err, const std::set<std::string> *keep = nullptr) {
    if (clones.empty() && !keep) return true;
    const fb::RawShape &shape = trmtr_shape();
    fb::Table root = fb::Table::root({tr.data(), tr.size()});
    if (!root.ok) { err = "not a material file"; return false; }
    fb::NodeP r = fb::raw_read(root, shape);
    fb::Field *mats = fb::raw_field(*r, 1);
    if (!mats) { err = "no materials"; return false; }
    return trmtr_clone_into(tr, r, mats, clones, err, keep);
}
static const fb::RawShape &trmtr_shape() {
    static const fb::RawShape shape = [] {
        fb::RawShape opt, shader, tex, named, mat, r;
        opt.str(0).str(1);
        shader.str(0).tabs(1, opt);
        tex.str(0).str(1);
        named.str(0);
        mat.str(0).tabs(1, shader).tabs(2, tex).tabs(3).tab(13).tab(14).str(15);
        for (int f : {4, 5, 6, 7, 8, 9, 10, 11, 12}) mat.tabs(f, named);
        r.tabs(1, mat);
        return r;
    }();
    return shape;
}
static bool trmtr_clone_into(Bytes &tr, fb::NodeP &r, fb::Field *mats, const std::vector<MtrCopy> &clones, std::string &err,
                             const std::set<std::string> *keep) {
    const fb::RawShape &shape = trmtr_shape();
    size_t n0 = mats->tables.size();
    std::map<const Bytes *, fb::NodeP> others;  // (other files' material lists)
    for (const MtrCopy &mc : clones) {
        const std::vector<fb::NodeP> *from = &mats->tables;
        if (mc.src) {
            fb::NodeP &o = others[mc.src];
            if (!o) {
                fb::Table sr = fb::Table::root({mc.src->data(), mc.src->size()});
                if (!sr.ok) { err = "the template material file isn't one"; return false; }
                o = fb::raw_read(sr, shape);
            }
            fb::Field *om = fb::raw_field(*o, 1);
            if (!om) { err = "the template material file has no materials"; return false; }
            from = &om->tables;
        }
        if (mc.from >= (mc.src ? from->size() : n0)) { err = "no material " + std::to_string(mc.from); return false; }
        const std::string &name = mc.name;
        fb::NodeP c = deep_copy((*from)[mc.from]);
        fb::Field nf;
        nf.kind = fb::Field::String, nf.id = 0, nf.str = name;
        fb::raw_set(*c, nf);
        mats->tables.push_back(c);
    }
    if (keep) {
        std::vector<fb::NodeP> kept;
        for (const fb::NodeP &m : mats->tables) {
            const fb::Field *nf = fb::raw_field(*m, 0);
            if (nf && keep->count(nf->str)) kept.push_back(m);
        }
        if (!kept.empty()) mats->tables = std::move(kept);
    }
    tr = fb::build(*r);
    return true;
}

bool za_interior_model(Game &g, const std::string &base, const std::string &glb, const std::string &tag, InteriorModel &out,
                       std::string &err, const BakeSettings *bake, const std::vector<BakeOccluder> *occluders, int per_model,
                       const InteriorTextures &topt) {
    ImportScene sc;
    if (glb != "-" && !load_fbx_or_import(glb, sc, err)) return false;
    return za_interior_model(g, base, glb == "-" ? nullptr : &sc, tag, out, err, bake, occluders, per_model, topt);
}

bool za_interior_model(Game &g, const std::string &base, ImportScene *scp, const std::string &tag, InteriorModel &out,
                       std::string &err, const BakeSettings *bake, const std::vector<BakeOccluder> *occluders, int per_model,
                       const InteriorTextures &topt) {
    out = InteriorModel();
    ImportScene none_;
    ImportScene &sc = scp ? *scp : none_;
    const bool have = scp != nullptr;
    std::map<std::string, Bytes> foreign_files;  // (other models' .trmtr: topt.foreign's templates)
    BakeSettings bake_own;
    if (bake) bake_own = *bake;
    // the base's materials: its opaque ones (slots a glTF material named after one goes to) and those with a light map
    std::vector<std::string> slots;
    std::set<std::string> takes;  // (with a light map)
    std::vector<std::string> cutouts;  // (alpha-tested ones: templates for glTF MASK / BLEND materials)
    {
        Bytes mb;
        if (read_orig(g, base, mb, err))
            for (const std::string &mt : names_with(mb, ".trmtr")) {
                Bytes tr;
                std::string e2;
                if (!read_orig(g, path_dir(base) + mt, tr, e2)) continue;
                fb::Table r = fb::Table::root({tr.data(), tr.size()});
                fb::Vec mats = r.vec(1);
                for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) {
                    std::string n(mats.table(i).string(0));
                    bool alpha = n.find("_alp") != std::string::npos || n.find("glow") != std::string::npos || n.find("light") != std::string::npos || n.find("emi") != std::string::npos;
                    if (!alpha && std::find(slots.begin(), slots.end(), n) == slots.end()) slots.push_back(n);
                    fb::Vec tex = mats.table(i).vec(2);
                    for (uint32_t t = 0; t < tex.count && tex.fits(4); t++)
                        if (std::string(tex.table(t).string(0)) == "LightMap") takes.insert(n);
                    fb::Vec sh = mats.table(i).vec(1);
                    bool at = false;
                    for (uint32_t k = 0; k < sh.count && sh.fits(4); k++) {
                        fb::Vec op = sh.table(k).vec(1);
                        for (uint32_t q = 0; q < op.count && op.fits(4); q++)
                            at |= std::string(op.table(q).string(0)) == "EnableAlphaTest" && std::string(op.table(q).string(1)) == "True";
                    }
                    if (at && std::string(mats.table(i).string(15)) == "Opaque") cutouts.push_back(n);
                }
            }
        err.clear();
    }
    // every other material of the file: a copy of one of the base's (the template: t1_i003_floor01, a plain opaque material with
    // a light map - else the first opaque one) under a name of its own, with its own textures. Any number of them: the model
    // is split into several (per_model materials each) - the game's own models have at most ~100
    std::string tpl;
    for (const char *want : {"t1_i003_floor01", ""})
        for (const std::string &sl : slots)
            if (tpl.empty() && (sl == want || (!*want && takes.count(sl)))) tpl = sl;
    if (tpl.empty() && !slots.empty()) tpl = slots[0];
    // (cut-outs - glTF alphaMode MASK, and BLEND drawn as cut-outs too: an alpha-tested one - t1_i003_plant02_alp01, DiscardValue
    // 0.5 - else any alpha-tested one with a light map)
    std::string tpl_cut;
    for (const char *want : {"t1_i003_plant02_alp01", ""})
        for (const std::string &c : cutouts)
            if (tpl_cut.empty() && (c == want || (!*want && takes.count(c)))) tpl_cut = c;
    if (tpl_cut.empty()) tpl_cut = tpl;
    std::map<std::string, int> alpha_of;  // (the file's material -> its alphaMode)
    for (auto &ml : sc.rig.material_light) alpha_of[ml.name] = ml.alpha;
    size_t ncut = 0;
    std::map<std::string, std::string> clone_of;  // (new material -> its template)
    std::vector<std::string> order;               // (the file's materials, by their names in the game, in order)
    if (have) {
        std::map<std::string, std::string> to;
        for (const ImportPrim &p : sc.prims) {
            if (to.count(p.material)) continue;
            bool own = std::find(slots.begin(), slots.end(), p.material) != slots.end() || topt.foreign.count(p.material);
            std::string nn = own || tpl.empty() ? p.material : clone_name(tag, clone_of.size(), p.material);
            if (!own && !tpl.empty()) {
                bool cut = alpha_of.count(p.material) && alpha_of[p.material] > 0;
                clone_of[nn] = cut ? tpl_cut : tpl;
                ncut += cut;
            }
            to[p.material] = nn;
            order.push_back(nn);
        }
        for (ImportPrim &p : sc.prims) p.material = to[p.material];
        for (auto &mi : sc.rig.material_image) if (to.count(mi.first)) mi.first = to[mi.first];
        for (auto &ml : sc.rig.material_light) if (to.count(ml.name)) ml.name = to[ml.name];
        if (bake) {  // (the bake's emissive materials by their new names)
            std::map<std::string, std::array<float, 3>> em;
            for (auto &[k, v] : bake_own.emissive_materials) em[to.count(k) ? to[k] : k] = v;
            bake_own.emissive_materials = em;
        }
        for (auto &[nn, t] : clone_of)
            if (takes.count(t)) takes.insert(nn);
        if (!clone_of.empty())
            out.log += "  " + std::to_string(clone_of.size()) + " materials of the file: copies of " + tpl +
                       (ncut ? " (" + std::to_string(ncut) + " cut-outs: of " + tpl_cut + ")" : std::string()) + "\n";
    }
    // the light baked (the prims get their light map uvs before the import writes them)
    Bytes lightmap;
    if (bake) {
        if (!have) { err = "a bake needs the room's own model (a glTF)"; return false; }
        BakeOutput bo;
        static const std::vector<BakeOccluder> none;
        if (!light_bake(sc, [&](const std::string &m) { return takes.count(m) > 0; }, occluders ? *occluders : none, bake_own, bo, err)) {
            err = "light bake: " + err;
            return false;
        }
        if (!za_lightmap_file(g, bo, lightmap, err)) { err = "light map: " + err; return false; }
        if (bo.probe_size && !za_probe_file(g, bo, out.probe, err)) { err = "probe: " + err; return false; }
        for (std::string line; !bo.log.empty();) {
            size_t nl = bo.log.find('\n');
            line = bo.log.substr(0, nl), bo.log.erase(0, nl == std::string::npos ? std::string::npos : nl + 1);
            out.log += "  bake: " + line + "\n";
        }
        auto pic = [&](const std::string &name, const std::vector<uint8_t> &rgba, uint32_t w, uint32_t h) {
            std::string tmp = (std::filesystem::temp_directory_path() / ("ls_bake_" + std::to_string(std::rand()) + ".png")).string();
            Bytes f;
            if (png_write(tmp, rgba.data(), w, h) && read_file(tmp, f)) out.pictures.emplace_back(name, std::vector<uint8_t>(f.begin(), f.end()));
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
        };
        std::vector<uint8_t> px((size_t)bo.w * bo.h * 4, 255);
        for (size_t i = 0; i < (size_t)bo.w * bo.h; i++)
            for (int c = 0; c < 3; c++) {
                float v = bo.l0[i * 3 + c];
                px[i * 4 + c] = (uint8_t)std::lround(std::pow(v / (1 + v), 1 / 2.2f) * 255);
            }
        pic("lightmap.png", px, bo.w, bo.h);
        for (auto &[n, img] : bo.previews)
            for (const auto &c : bake->previews)
                if (c.name == n) pic(n + ".png", img, (uint32_t)c.w, (uint32_t)c.h);
    }
    // the models: the file's materials in groups of per_model (the first model also takes the base-named ones), each group
    // imported over a copy of the base ("<base>_<tag>", then "<base>_<tag>_2"...), its prims in parts of their own
    if (per_model < 1) per_model = 64;
    std::vector<std::vector<std::string>> groups(1);
    std::vector<std::string> group_key, group_mesh;  // (group_by_mesh: each group's mesh name with its chunk's suffix, and without)
    std::map<std::pair<std::string, std::string>, size_t> group_of_mm;  // ((mesh, material) -> group)
    if (topt.group_by_mesh && have) {
        groups.clear();
        std::vector<std::string> keys;
        std::map<std::string, std::vector<std::string>> mats;
        for (const ImportPrim &p : sc.prims) {
            const std::string pk = lod_key(p.mesh);
            auto it = mats.find(pk);
            if (it == mats.end()) keys.push_back(pk), it = mats.emplace(pk, std::vector<std::string>()).first;
            if (std::find(it->second.begin(), it->second.end(), p.material) == it->second.end()) it->second.push_back(p.material);
        }
        for (const std::string &k : keys) {
            size_t first = groups.size(), nc = 0;
            groups.emplace_back();
            for (const std::string &m : mats[k]) {
                if (clone_of.count(m) && nc >= (size_t)per_model) groups.emplace_back(), nc = 0;
                nc += clone_of.count(m);
                groups.back().push_back(m);
                group_of_mm[{k, m}] = groups.size() - 1;
            }
            std::string safe = k;  // (in file names: letters, digits, _)
            for (char &c : safe) c = std::isalnum((unsigned char)c) ? (char)std::tolower((unsigned char)c) : '_';
            for (size_t gi = first; gi < groups.size(); gi++)
                group_key.push_back(gi == first ? safe : safe + "_" + std::to_string(gi - first + 1)), group_mesh.push_back(k);
        }
        if (groups.empty()) groups.emplace_back(), group_key.push_back(""), group_mesh.push_back("");
    } else
        for (const std::string &m : order) {
            if (!clone_of.count(m)) { groups[0].push_back(m); continue; }
            size_t nc = 0;
            for (const std::string &x : groups.back()) nc += clone_of.count(x);
            if (nc >= (size_t)per_model) groups.emplace_back();
            groups.back().push_back(m);
        }
    const bool quiet = groups.size() > 8;  // (a big map: a line per model, not per material)
    std::map<std::string, int> pic;  // (material name -> image)
    for (auto &[n, i] : sc.rig.material_image) pic[n] = i;
    std::map<std::string, std::array<float, 4>> factor;  // (material name -> base colour factor: a plain colour map without a picture)
    for (auto &ml : sc.rig.material_light) factor[ml.name] = {ml.base[0], ml.base[1], ml.base[2], ml.base[3]};
    // (new texture file name -> BNTX; shared by the models). Each texture inside gets a name of its own: the game keeps textures by
    // the name in the file, so copies of one template texture would all show whichever was loaded first
    std::map<std::string, Bytes> made;
    auto bntx = [&](const std::string &like, const std::string &name, const uint8_t *px, uint32_t w, uint32_t h, bool bc7 = false) {
        if (made.count(name)) return true;
        Bytes ob, nb;
        Bntx bx;
        if (!read_orig(g, like, ob, err) || !bx.parse(ob, err) || bx.tex.empty() || !bx.replaced(0, px, w, h, nb, err, bc7) ||
            !bntx_rename(nb, bntx_unique_name(bx.tex[0].name, (topt.out_dir.empty() ? path_dir(base) : topt.out_dir) + name), err)) {  // (a name of its own: below)
            err = like + ": " + err;
            return false;
        }
        made[name] = std::move(nb);
        return true;
    };
    // (the flat maps' size: Arceus doesn't create a field model whose textures are 16 x 16 - checked in game, 128 works)
    const uint32_t ps = g.kind() == GameKind::Arceus ? 128 : 16;
    auto plain = [&](const std::string &like, const std::string &name, uint8_t r, uint8_t gg, uint8_t b, uint8_t a) {
        std::vector<uint8_t> px((size_t)ps * ps * 4);
        for (size_t k = 0; k < px.size(); k += 4) px[k] = r, px[k + 1] = gg, px[k + 2] = b, px[k + 3] = a;
        return bntx(like, name, px.data(), ps, ps);
    };
    // the pictures' size: at most topt.max_side, halved further while all of them (BC7, with mips) would pass topt.budget_mb
    uint32_t cap = topt.max_side ? topt.max_side : 8192;
    {
        std::vector<std::pair<uint32_t, uint32_t>> dims;
        std::set<std::string> used;  // (pictures of materials no prim has - a map's merged into atlases - don't count)
        for (const ImportPrim &p : sc.prims) used.insert(p.material);
        for (auto &[n, i] : pic)
            if (used.count(n) && i >= 0 && i < (int)sc.rig.images.size() && sc.rig.images[(size_t)i].data.size() > 24 && !topt.exact_images.count(i)) {
                const uint8_t *d = sc.rig.images[(size_t)i].data.data();
                dims.push_back({(uint32_t)d[16] << 24 | d[17] << 16 | d[18] << 8 | d[19], (uint32_t)d[20] << 24 | d[21] << 16 | d[22] << 8 | d[23]});
            }
        auto total = [&](uint32_t c) {
            double b = 0;
            for (auto [w, h] : dims) {
                while (std::max(w, h) > c && w > 1 && h > 1) w /= 2, h /= 2;
                b += (double)w * h * (topt.bc7 ? 1.0 : 4.0) * 4 / 3;
            }
            return b / (1024 * 1024);
        };
        while (topt.budget_mb > 0 && cap > 64 && total(cap) > topt.budget_mb) cap /= 2;
        if (!dims.empty())
            out.log += "  textures: " + std::to_string(dims.size()) + " pictures, at most " + std::to_string(cap) + " px (" +
                       std::to_string((int)total(cap)) + " MB" + (topt.bc7 ? " BC7" : " RGBA8") + ")\n";
    }
    std::string dir = path_dir(base);
    const std::string odir = topt.out_dir.empty() ? dir : (topt.out_dir.back() == '/' ? topt.out_dir : topt.out_dir + "/");
    if (bake) {  // (the light map's texture named after its file too: the game keeps textures by their name inside the file)
        Bntx lb;
        std::string e2;
        if (lb.parse(lightmap, e2) && !lb.tex.empty() && !bntx_rename(lightmap, bntx_unique_name(lb.tex[0].name, odir + tag + "_lgt.bntx"), e2))
            out.log += "  (light map not renamed: " + e2 + ")\n";
    }
    std::vector<ImportScene> parts(groups.size());  // (each model's prims; the pictures stay in sc)
    std::vector<std::map<int, ImportScene>> lod_parts(groups.size());  // (group_by_mesh: "<mesh>#lod<k>" prims - its lower levels of detail)
    {
        std::map<std::string, size_t> group_of;
        for (size_t gi = 0; gi < groups.size(); gi++)
            for (const std::string &m : groups[gi]) group_of[m] = gi;
        for (ImportPrim &p : sc.prims) {
            size_t gi = 0;
            int lod = 0;
            if (!group_key.empty()) {
                const std::string pk = lod_key(p.mesh, &lod);
                auto it = group_of_mm.find({pk, p.material});
                gi = it == group_of_mm.end() ? 0 : it->second;
            } else gi = group_of.count(p.material) ? group_of[p.material] : 0;
            if (lod > 0) lod_parts[gi][lod].prims.push_back(std::move(p));
            else parts[gi].prims.push_back(std::move(p));
        }
        sc.prims.clear();
    }
    bool lod_capped_said = false;
    for (size_t gi = 0; gi < groups.size(); gi++) {
        const std::string ctag = !group_key.empty() ? tag + "_" + group_key[gi] : gi ? tag + "_" + std::to_string(gi + 1) : tag;
        std::set<std::string> here(groups[gi].begin(), groups[gi].end());
        ImportScene &part = parts[gi];
        ImportOptions opt;
        opt.new_parts = true;
        opt.drop_unused = true;  // (the base's own parts nothing went to: out - each would be an empty draw call)
        ImportResult ir;
        if (have) {  // (none: the base's own geometry - a renamed copy of the model)
            if (!import_model(g, base, part, opt, ir, err)) return false;
        }
        part.prims.clear(), part.prims.shrink_to_fit();
        if (!quiet) for (const std::string &n : ir.notes) out.log += "  " + n + "\n";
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
        for (const std::string &n : meshes) ren[n] = tagged(n, ctag);
        for (const std::string &n : mtrs) ren[n] = tagged(n, ctag);
        fb_rename(mdl, ren);
        // its lower levels of detail ("<mesh>#lod<k>"): each imported over the base too, its mesh files "..._lod<k>", listed in the
        // model after the most detailed one with one LOD entry naming them all - the game switches at its ModelLodSetting's distances
        // At most 3 levels (the most detailed + 2): the game's instancing culls into one bucket per level, and a model with 4
        // (Source LOD 0-3) got no switch distances (inf) and its 4th bucket's count was never reset - it grew every frame,
        // the draw's instance count with it: past the copies' list, garbage transforms (huge dark sheets, stretched ground)
        // and 45 ms of GPU (Harvest Hollow, Z-A). Of more lower levels, the next one and the lowest are kept.
        if (lod_parts[gi].size() > 2) {
            auto first = lod_parts[gi].begin(), last = std::prev(lod_parts[gi].end());
            std::map<int, ImportScene> keep;
            keep[1] = std::move(first->second), keep[2] = std::move(last->second);
            if (!quiet || !lod_capped_said)
                out.log += "  " + ctag + ": " + std::to_string(lod_parts[gi].size() + 1) + " levels of detail, 3 kept (levels 0, " +
                           std::to_string(first->first) + ", " + std::to_string(last->first) + ")" + (quiet ? " - and so for every such model" : "") + "\n";
            lod_capped_said = true;
            lod_parts[gi] = std::move(keep);
        }
        if (!lod_parts[gi].empty() && meshes.size() == 1) {
            std::vector<std::string> names = {tagged(meshes[0], ctag)};
            for (auto &[k, lsc] : lod_parts[gi]) {
                ImportResult lr;
                if (!import_model(g, base, lsc, opt, lr, err)) { err = "LOD " + std::to_string(k) + ": " + err; return false; }
                lsc.prims.clear();
                const std::string lt = ctag + "_lod" + std::to_string(k);
                for (auto &[p, b] : lr.files) {
                    if (p.size() > 6 && p.compare(p.size() - 6, 6, ".trmsh") == 0) {
                        std::map<std::string, std::string> bufs;
                        for (const std::string &n : names_with(b, ".trmbf")) bufs[n] = tagged(n, lt);
                        fb_rename(b, bufs);
                        out.files.emplace_back(odir + tagged(meshes[0], lt), std::move(b));
                    } else if (p.size() > 6 && p.compare(p.size() - 6, 6, ".trmbf") == 0)
                        out.files.emplace_back(odir + tagged(p.substr(p.rfind('/') + 1), lt), std::move(b));
                }
                names.push_back(tagged(meshes[0], lt));
            }
            // .trmdl {1 [mesh {0 file}], 2 skeleton, 3 [material files], 4 [lod {0 [{0 mesh index}], 1 kind}], 5 bounds, 6 sphere}
            fb::Table root = fb::Table::root(fb::Buf{mdl.data(), mdl.size()});
            fb::RawShape mesh, skel, lod, entry, bounds, r;
            mesh.str(0), skel.str(0), lod.tabs(0, entry).str(1);
            r.tabs(1, mesh).tab(2, skel).strs(3).tabs(4, lod).tab(5, bounds);
            fb::NodeP n = fb::raw_read(root, r);
            std::vector<fb::NodeP> ms, idx;
            for (size_t i = 0; i < names.size(); i++) {
                fb::NodeP m = fb::node(), e = fb::node();
                m->string(0, names[i]), e->u32(0, (uint32_t)i);
                ms.push_back(m), idx.push_back(e);
            }
            fb::NodeP l = fb::node();
            l->tables(0, idx).string(1, "Custom");
            fb::Field f1, f4;
            f1.kind = f4.kind = fb::Field::Tables, f1.id = 1, f4.id = 4, f1.tables = ms, f4.tables = {l};
            fb::raw_set(*n, f1), fb::raw_set(*n, f4);
            mdl = fb::build(*n);
        }
        std::string trmdl = odir + tagged(base.substr(dir.size()), ctag);
        if (gi == 0) out.trmdl = trmdl;
        else out.more_trmdl.push_back(trmdl);
        if (!group_key.empty()) out.groups.emplace_back(group_mesh[gi], trmdl);
        out.files.emplace_back(trmdl, mdl);
        for (const std::string &ms : meshes) {
            Bytes sh;
            if (!load(dir + ms, sh)) return false;
            std::map<std::string, std::string> bufs;
            for (const std::string &n : names_with(sh, ".trmbf")) bufs[n] = tagged(n, ctag);
            fb_rename(sh, bufs);
            out.files.emplace_back(odir + tagged(ms, ctag), sh);
            for (auto &[bf, nb] : bufs) {
                Bytes bb;
                if (!load(dir + bf, bb)) return false;
                out.files.emplace_back(odir + nb, std::move(bb));
            }
        }
        // the materials: the group's copies added (to the .trmtr holding their template), then every one that got a picture
        // (or a colour) gets textures of its own
        for (size_t mi_ = 0; mi_ < mtrs.size(); mi_++) {
            const std::string &mt = mtrs[mi_];
            Bytes tr;
            if (!read_orig(g, dir + mt, tr, err)) return false;
            {
                fb::Table r = fb::Table::root({tr.data(), tr.size()});
                fb::Vec mats = r.vec(1);
                std::map<std::string, uint32_t> at;
                for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) at[std::string(mats.table(i).string(0))] = i;
                std::vector<MtrCopy> cl;
                for (const std::string &m : groups[gi])
                    if (clone_of.count(m) && at.count(clone_of[m])) cl.push_back({at[clone_of[m]], m});
                // (materials from other files - topt.foreign: copies of a game material, its textures its own as they are)
                for (const std::string &m : groups[gi]) {
                    auto f = topt.foreign.find(m);
                    if (f == topt.foreign.end() || at.count(m) || mi_) continue;
                    Bytes &src = foreign_files[f->second.first];
                    if (src.empty() && !read_orig(g, f->second.first, src, err)) return false;
                    fb::Table sr = fb::Table::root({src.data(), src.size()});
                    fb::Vec sm = sr.vec(1);
                    uint32_t k = 0;
                    while (k < sm.count && sm.fits(4) && std::string(sm.table(k).string(0)) != f->second.second) k++;
                    if (k >= sm.count) { err = f->second.first + " has no material " + f->second.second; return false; }
                    cl.push_back({k, m, &src});
                }
                if (!trmtr_clone(tr, cl, err, have ? &here : nullptr)) { err = mt + ": " + err; return false; }
            }
            fb::Table r = fb::Table::root({tr.data(), tr.size()});
            fb::Vec mats = r.vec(1);
            struct Job { uint32_t mi; std::string slot, name; };
            std::vector<Job> jobs, opts;
            size_t pictured = 0;
            for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) {
                fb::Table m = mats.table(i);
                std::string mname(m.string(0));
                if (bake) {  // (every material with a light map: the baked one)
                    fb::Vec tex = m.vec(2);
                    for (uint32_t t = 0; t < tex.count && tex.fits(4); t++)
                        if (std::string(tex.table(t).string(0)) == "LightMap") jobs.push_back({i, "LightMap", tag + "_lgt.bntx"});
                }
                auto p = pic.find(mname);
                bool has_pic = p != pic.end() && p->second >= 0 && p->second < (int)sc.rig.images.size();
                bool mine_ = clone_of.count(mname) > 0 || has_pic;  // (a copy without a picture: its base colour, plain)
                if (!mine_ || !here.count(mname)) continue;
                std::vector<uint8_t> px;
                uint32_t w = 0, h = 0;
                if (has_pic) {
                    if (!png_read(sc.rig.images[(size_t)p->second].data, px, w, h, err)) { err = mname + "'s picture: " + err + " (PNG only)"; return false; }
                    if (!topt.exact_images.count(p->second)) rgba_fit(px, w, h, cap, true);
                } else {
                    auto f = factor.count(mname) ? factor[mname] : std::array<float, 4>{0.8f, 0.8f, 0.8f, 1};
                    w = h = ps;
                    px.resize((size_t)w * h * 4);
                    for (size_t k = 0; k < px.size(); k += 4)
                        for (int c = 0; c < 4; c++) px[k + c] = (uint8_t)std::lround(std::clamp(c < 3 ? std::pow(f[c], 1 / 2.2f) : f[c], 0.f, 1.f) * 255);
                }
                fb::Vec tex = m.vec(2);
                for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) {
                    std::string slot(tex.table(t).string(0)), old(tex.table(t).string(1));
                    std::string like = path_normalize(dir + old), nn;
                    if (topt.foreign.count(mname)) {  // (a copy of another file's material: its textures are beside that file - an
                        // ik_chara material names its own folder's; a field one's ../../ paths are the same from here)
                        const std::string fl = path_normalize(path_dir(topt.foreign.at(mname).first) + old);
                        if (g.find(fnv1a64(fl)) >= 0) like = fl;
                    }
                    bool ok = true;
                    const bool emis = topt.emissive_pic.count(mname) && has_pic;
                    if (slot == "BaseColorMap" && emis) nn = tag + "_black_alb.bntx", ok = plain(like, nn, 0, 0, 0, 255);
                    else if (slot == "EmissionColorMap" && topt.emission_image.count(mname)) {
                        const int ei = topt.emission_image.at(mname);
                        std::vector<uint8_t> epx;
                        uint32_t ew = 0, eh = 0;
                        if (ei < 0 || ei >= (int)sc.rig.images.size() || !png_read(sc.rig.images[(size_t)ei].data, epx, ew, eh, err)) {
                            err = mname + "'s emission picture: " + err;
                            return false;
                        }
                        nn = (clone_of.count(mname) ? mname : tag + "_" + mname) + "_emv.bntx", ok = bntx(like, nn, epx.data(), ew, eh, topt.bc7);
                    }
                    else if (slot == "EmissionColorMap" && emis)
                        nn = (clone_of.count(mname) ? mname : tag + "_" + mname) + "_emv.bntx", ok = bntx(like, nn, px.data(), w, h, topt.bc7);
                    else if (slot == "BaseColorMap") nn = (clone_of.count(mname) ? mname : tag + "_" + mname) + "_alb.bntx", ok = bntx(like, nn, px.data(), w, h, topt.bc7 && has_pic);
                    else if (slot == "LightMap") { if (!bake) opts.push_back({i, "EnableLightMap", "False"}); }  // (no bake: the base's map
                    // doesn't fit the room - turned off, the material's shader variant without it, lit by the scene)
                    else if (slot == "NormalMap") nn = tag + "_nrm.bntx", ok = plain(like, nn, 128, 128, 255, 255);
                    else if (slot == "RoughnessMap") nn = tag + "_rgn.bntx", ok = plain(like, nn, 230, 230, 230, 255);
                    else if (slot == "MetallicMap") nn = tag + "_mtl.bntx", ok = plain(like, nn, 0, 0, 0, 255);
                    else if (slot == "EmissionColorMap") nn = tag + "_emv.bntx", ok = plain(like, nn, 0, 0, 0, 255);
                    else if (slot == "AOMap") {
                        auto ap = topt.ao_pic.find(mname);
                        if (ap != topt.ao_pic.end() && ap->second >= 0 && ap->second < (int)sc.rig.images.size()) {  // (a baked one: pla_bake_room)
                            std::vector<uint8_t> apx;
                            uint32_t aw = 0, ah = 0;
                            if (!png_read(sc.rig.images[(size_t)ap->second].data, apx, aw, ah, err)) return false;
                            nn = tag + "_" + mname + "_ao.bntx", ok = bntx(like, nn, apx.data(), aw, ah, topt.bc7);
                        } else nn = tag + "_ao.bntx", ok = plain(like, nn, 255, 255, 255, 255);
                    }
                    if (!ok) return false;
                    if (!nn.empty()) jobs.push_back({i, slot, nn});
                }
                pictured++;
                if (here.size() <= 16 && !quiet) out.log += "  " + mname + ": " + std::to_string(w) + "x" + std::to_string(h) + (has_pic ? " picture\n" : " colour\n");
            }
            if (here.size() > 16 && pictured && !quiet) out.log += "  " + tagged(mt, ctag) + ": " + std::to_string(pictured) + " materials with textures of their own\n";
            for (const Job &j : jobs)
                if (!retex(tr, j.mi, j.slot, j.name)) { err = mt + ": material " + std::to_string(j.mi) + "'s " + j.slot + " can't be repointed"; return false; }
            size_t nopt = 0;
            for (const Job &j : opts)
                if (!set_option(tr, j.mi, j.slot, j.name)) { err = mt + ": material " + std::to_string(j.mi) + "'s option " + j.slot + " can't be set"; return false; }
                else nopt++;
            if (nopt && !quiet) out.log += "  " + std::to_string(nopt) + " materials: EnableLightMap = False\n";
            if (topt.distance_dither >= 0) {  // (EnableDistanceDither: the game's own props dither out near their culling distance)
                fb::Table r2 = fb::Table::root({tr.data(), tr.size()});
                fb::Vec ms = r2.vec(1);
                for (uint32_t i = 0; i < ms.count && ms.fits(4); i++)
                    if (here.count(std::string(ms.table(i).string(0)))) set_int_param(tr, i, "EnableDistanceDither", topt.distance_dither);
            }
            if (!topt.params.empty()) {  // (values set on every material of the group: a room's "water": {"params": {...}})
                fb::Table r2 = fb::Table::root({tr.data(), tr.size()});
                fb::Vec ms = r2.vec(1);
                for (uint32_t i = 0; i < ms.count && ms.fits(4); i++) {
                    if (!here.count(std::string(ms.table(i).string(0)))) continue;
                    for (auto &[pn, pv] : topt.params)
                        if (!set_param(tr, i, pn, pv.data(), (int)pv.size())) out.log += "  (" + pn + ": not a stored value of the material - left)\n";
                }
            }
            if (bake && bake_own.cast_shadows) {  // (the baked room casts the game's real-time shadows too: people in its shade get shaded)
                int n = 0;
                for (const Job &j : jobs)
                    if (j.slot == "LightMap") n += set_int_param(tr, j.mi, "CastShadow", 1);
                out.log += "  " + std::to_string(n) + " materials cast real-time shadows\n";
            }
            if (odir != dir) {  // (textures it doesn't write: pointed at from its own folder - "../" back to the base's)
                fb::Table r3 = fb::Table::root({tr.data(), tr.size()});
                fb::Vec ms3 = r3.vec(1);
                std::vector<Job> re;
                for (uint32_t i = 0; i < ms3.count && ms3.fits(4); i++) {
                    fb::Vec tex = ms3.table(i).vec(2);
                    for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) {
                        std::string slot(tex.table(t).string(0)), file(tex.table(t).string(1));
                        if (made.count(file) || (bake && file == tag + "_lgt.bntx")) continue;
                        re.push_back({i, slot, rel_path(odir, path_normalize(dir + file))});
                    }
                }
                for (const Job &j : re)
                    if (!retex(tr, j.mi, j.slot, j.name)) { err = mt + ": material " + std::to_string(j.mi) + "'s " + j.slot + " can't be repointed"; return false; }
            }
            out.files.emplace_back(odir + tagged(mt, ctag), std::move(tr));
        }
    }
    if (!group_key.empty()) out.log += "  " + std::to_string(clone_of.size()) + " materials, " + std::to_string(groups.size()) + " models (one per mesh / tile)\n";
    else if (groups.size() > 1) out.log += "  " + std::to_string(clone_of.size()) + " materials in " + std::to_string(groups.size()) + " models (" + std::to_string(per_model) + " each)\n";
    for (auto &[n, b] : made) out.files.emplace_back(odir + n, std::move(b));
    if (bake) out.files.emplace_back(odir + tag + "_lgt.bntx", std::move(lightmap));
    return true;
}

size_t split_tiles(ImportScene &sc, float size, bool keep_mesh) {
    if (size <= 0) return 0;
    std::vector<ImportPrim> out;
    std::set<std::pair<int, int>> all;
    std::vector<int64_t> remap;  // (a prim's vertex -> the tile prim's; stamped per tile)
    std::vector<uint32_t> stamp;
    uint32_t cur = 0;
    auto num = [](int v) { return v < 0 ? "m" + std::to_string(-v) : std::to_string(v); };
    for (ImportPrim &p : sc.prims) {
        const size_t nv = p.verts();
        std::map<std::pair<int, int>, std::vector<uint32_t>> by;  // (tile -> its triangles' first index)
        for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
            float cx = 0, cz = 0;
            for (int j = 0; j < 3; j++) cx += p.pos[3 * (size_t)p.idx[t + j]], cz += p.pos[3 * (size_t)p.idx[t + j] + 2];
            by[{(int)std::floor(cx / 3 / size), (int)std::floor(cz / 3 / size)}].push_back((uint32_t)t);
        }
        if (remap.size() < nv) remap.resize(nv), stamp.resize(nv, 0);
        auto copy = [&](const std::vector<float> &src, std::vector<float> &dst, size_t v, int n) {
            if (src.size() >= (v + 1) * n) dst.insert(dst.end(), src.begin() + (long)(v * n), src.begin() + (long)((v + 1) * n));
        };
        auto copy16 = [&](const std::vector<uint16_t> &src, std::vector<uint16_t> &dst, size_t v) {
            if (src.size() >= (v + 1) * 4) dst.insert(dst.end(), src.begin() + (long)(v * 4), src.begin() + (long)((v + 1) * 4));
        };
        for (auto &[k, tris] : by) {
            all.insert(k);
            cur++;
            ImportPrim q;
            q.mesh = (keep_mesh ? p.mesh : std::string("t")) + "_x" + num(k.first) + "z" + num(k.second);
            q.material = p.material, q.skin_joints = p.skin_joints;
            for (uint32_t t : tris)
                for (int j = 0; j < 3; j++) {
                    uint32_t v = p.idx[t + j];
                    if (stamp[v] != cur) {
                        stamp[v] = cur, remap[v] = (int64_t)q.verts();
                        copy(p.pos, q.pos, v, 3), copy(p.nrm, q.nrm, v, 3), copy(p.uv0, q.uv0, v, 2), copy(p.uv1, q.uv1, v, 2);
                        copy(p.col, q.col, v, 4), copy16(p.joints, q.joints, v), copy(p.weights, q.weights, v, 4);
                    }
                    q.idx.push_back((uint32_t)remap[v]);
                }
            out.push_back(std::move(q));
        }
        p = ImportPrim();  // (freed as we go: a big map's world is millions of vertices)
    }
    sc.prims = std::move(out);
    return all.size();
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

static const char *kTemplateArea0 = "world/ik_scene/field/area/t1_i003_/t1_i003_0.trscn";
// a SceneObject with one model, placed (a copy of the template interior's model object)
static bool model_object(Game &g, const std::string &name, const std::string &model, const float pos[3], float yaw, float scale, SceneNode &out,
                         std::string &err) {
    SceneTree t;
    if (!read_scene(g, kTemplateArea0, t, err)) return false;
    for (SceneNode &e : t.entries) {
        fb::Table r = fb::Table::root(fb::Buf{e.data.data(), e.data.size()});
        if (e.type != "trinity_SceneObject" || !r.ok || std::string(r.string(0)) != "t1_i003") continue;
        out = e;
        nested_set_string(out.data, 0, name);
        out.id = fnv1a64("lz_model_" + name);
        std::vector<SceneNode> kids;
        for (SceneNode &k : out.kids)
            if (k.type == "trinity_ModelComponent") {
                nested_set_string(k.data, 0, model), nested_set_string(k.data, 1, name + "_ModelComponentT");
                kids.push_back(k);
            }
        out.kids = std::move(kids);
        float sc[3] = {scale, scale, scale}, rot[3] = {0, yaw * 3.14159265f / 180.f, 0};
        if (!set_floats(out.data, {1, 0}, sc, 3) || !set_floats(out.data, {1, 1}, rot, 3) || !set_floats(out.data, {1, 2}, pos, 3)) {
            err = "the model object has no transform";
            return false;
        }
        return true;
    }
    err = "no model object in the template";
    return false;
}
static bool door_model_object(Game &g, const InteriorDoor &d, SceneNode &out, std::string &err) {
    float h = d.yaw * 3.14159265f / 180.f, p[3] = {d.pos[0] - d.model_back * std::sin(h), d.pos[1], d.pos[2] - d.model_back * std::cos(h)};
    return model_object(g, d.name + "_model", d.model, p, d.yaw, 1, out, err);
}

const std::vector<std::pair<std::string, std::string>> &za_door_models() {
    static const std::vector<std::pair<std::string, std::string>> v = {
        {"field/model/t1/t1_i/t1_i001/t1_i001_elevatordoor.trmdl", "Hotel Z's elevator door (1.8 x 2.9 m, wood and glass)"},
        {"field/model/t1/t1_i/t1_i011_door_close/t1_i011_door_close.trmdl", "a plain interior door (1.3 x 2.4 m; modelled in its room - placed by its middle)"},
        {"field/model/t3/t3_door/t3_door_close/t3_door_close.trmdl", "the sewers' big shutter (10 x 10 m)"},
        {"field/model/t1/t1_b/t1_b_passage_gate/t1_b_passage_gate_door_l.trmdl", "a passage gate's left wing"},
        {"field/model/t1/t1_b/t1_b_passage_gate/t1_b_passage_gate_door_r.trmdl", "a passage gate's right wing"},
    };
    return v;
}

static const char *kNpcScene = "world/ik_scene/field/area/t1_i003/sub_scene/t1_i003_placement_npc_spawner_/t1_i003_placement_npc_spawner_0.trscn";
static const char *kNpcObject = "spawner_npc_talk_t1_i003_0001_01";  // (a visitor standing in Quasartico's lobby who talks)
std::string za_npc_object(const std::string &map, size_t i) { return "spawner_lz_" + map + "_" + std::to_string(i + 1); }
static const char *kItemScene = "world/ik_scene/field/area/t1_i004b/sub_scene/t1_i004b_gimmick/t1_i004b_item_ball_spawner_/t1_i004b_item_ball_spawner_0.trscn";
static const char *kItemObject = "itb_t1_i004b_01";
static const char *kItemSpawners = "world/ik_data/field/item_ball/item_ball_spawner_data/item_ball_spawner_data/item_ball_spawner_data_array.bin";
static const char *kNpcPlaces = "world/ik_data/field/spawner_transform_data/placement_npc_spawner_transform/placement_npc_spawner_transform/placement_npc_spawner_transform_array.bin";
static const char *kItemPlaces = "world/ik_data/field/spawner_transform_data/itemball_spawner_transform/itemball_spawner_transform/itemball_spawner_transform_array.bin";
static const char *kItemTables = "world/ik_data/field/item_ball/item_ball_item_data/item_ball_item_data/item_ball_item_data_array.bin";
std::string za_item_object(const std::string &map, size_t i) { return "itb_lz_" + map + "_" + std::to_string(i + 1); }
static bool item_ball_objects(Game &g, const std::vector<InteriorItem> &items, const std::function<std::string(size_t)> &name,
                              std::vector<SceneNode> &out, std::string &err);
static const char *kPokeScene = "world/ik_scene/field/area/t2/sub_scene/t2_gimmick/t2_pokemon_spawner_/t2_pokemon_spawner_0.trscn";
static const char *kPokeObject = "spn_d01_01_001";
static const char *kPokeSpawners = "world/ik_data/field/pokemon_spawner/pokemon_spawner_data/pokemon_spawner_data_array.bin";
static const char *kEncounts = "world/ik_data/field/pokemon/encount_data/encount_data/encount_data_array.bin";
std::string za_pokemon_object(const std::string &map, size_t i) { return "spn_lz_" + map + "_" + std::to_string(i + 1); }

static const char *kDoorScene = "world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn";
static const char *kDoorTemplate = "mj_t1_1a";  // (Hotel Z's front door: its glue has every field)
static const char *kBoxScene = "world/ik_scene/field/area/t1/sub_scene/t1_bk04_subq01_sa_replace01_/t1_bk04_subq01_sa_replace01_0.trscn";
static const char *kBoxObject = "bk_subq01_sa_replace01_col";  // (a solid box: a cafe table's)
static const char *kTemplateArea = "world/ik_scene/field/area/t1_i003_/t1_i003_0.trscn";
static const char *kInsScene = "world/ik_scene/field/unity_output/t1_lb_bk17_streaming_s_/t1_lb_bk17_streaming_s_0.trscn";
static const size_t kInsMaxCopies = 1024;  // (an instancer's copies: the 64 KB constant buffer its matrices are read from, 64 bytes each)
static const char *kInsObject = "ins_root_t1_pl010_010_X00_Z00";  // (a plant's instancer: ModelComponent + ModelInstancerComponent)
static const char *kInsObjectOwn = "ins_root_t1_ar041_000_X00_Z00";  // (a column's: its ModelComponent has field 4 set and distances of its own)
static const char *kResidentScene = "world/ik_scene/parts/common_resident_/common_resident_0.trscn";  // (model culling / LOD settings)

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
    for (size_t i = 0; i < t.entries.size(); i++)  // (its model made again too)
        if (t.entries[i].id == fnv1a64("lz_model_" + d.name + "_model")) t.entries.erase(t.entries.begin() + (long)i--);
    if (!d.model.empty()) {
        SceneNode mo;
        if (!door_model_object(g, d, mo, err)) return false;
        t.entries.push_back(std::move(mo));
    }
    out = t.write();
    char ln[256];
    std::snprintf(ln, sizeof ln, "  door %s at %.2f %.2f %.2f facing %.1f -> %s %s\n", d.name.c_str(), d.pos[0], d.pos[1], d.pos[2], d.yaw,
                  d.to_map.c_str(), d.to_door.c_str());
    log += ln;
    return true;
}

// an AnimationComponent {0 .tracn, 1 its name, 3..10 distance / update-rate pairs (20 m: every frame, 30: 2, 40: 3, 60: 5), 11}
// - the one on a Lumiose boat (t1_ar038b_1, t1_rose_streaming_s), pointed at our motion set; rate scales its distances
static const char *kAnimScene = "world/ik_scene/field/unity_output/t1_rose_streaming_s_/t1_rose_streaming_s_0.trscn";
static const char *kAnimObject = "t1_ar038b_1";
bool za_anim_component(Game &g, const std::string &tracn, const std::string &name, float rate, SceneNode &out, std::string &err) {
    static SceneNode cached;
    static bool have = false;
    if (!have) {
        SceneTree t;
        if (!read_scene(g, kAnimScene, t, err)) return false;
        SceneNode *o = find_named(t.entries, "trinity_ObjectTemplate", kAnimObject);
        if (!o) { err = std::string("no ") + kAnimObject; return false; }
        for (const SceneNode &k : o->kids)
            if (k.type == "trinity_AnimationComponent") cached = k, have = true;
        if (!have) { err = std::string(kAnimObject) + " has no AnimationComponent"; return false; }
    }
    out = cached;
    if (!nested_set_string(out.data, 0, tracn) || !nested_set_string(out.data, 1, name)) { err = "the animation component can't be pointed at " + tracn; return false; }
    if (rate != 1) {
        fb::Table r = fb::Table::root(fb::Buf{out.data.data(), out.data.size()});
        for (int f : {3, 5, 7, 9}) {
            float d = r.ok && r.has(f) ? r.scalar<float>(f) * rate : 0;
            if (d > 0) set_floats(out.data, {f}, &d, 1);
        }
    }
    return true;
}

// a ManagedParticle {0 .ptcl, 1 distance (m), 2 1, 3 "<name>_ParticleComponentT", 4 "Field"} - a Lumiose fountain's (t1_ar007_0, t1_bk09)
// (a night sky's object template: a copy of this one - a Lumiose fountain's: its object, its model; collision and effect left out)
static const char *kSkyTemplate = "world/ik_obj_template/field/t1_ar/t1_ar019_objtemp_/t1_ar019_objtemp_0.trsot";
static const char *kFxScene = "world/ik_scene/field/unity_output/t1_bk09_streaming_s_/t1_bk09_streaming_s_0.trscn";
static const char *kFxObject = "t1_ar007_0";
bool za_particle_component(Game &g, const std::string &ptcl, float distance, SceneNode &out, std::string &err) {
    static SceneNode cached;
    static bool have = false;
    if (!have) {
        SceneTree t;
        if (!read_scene(g, kFxScene, t, err)) return false;
        SceneNode *o = find_named(t.entries, "trinity_ObjectTemplate", kFxObject);
        if (!o) { err = std::string("no ") + kFxObject; return false; }
        for (const SceneNode &k : o->kids)
            if (k.type == "ManagedParticle") cached = k, have = true;
        if (!have) { err = std::string(kFxObject) + " has no ManagedParticle"; return false; }
    }
    if (g.find(fnv1a64(ptcl)) < 0) { err = "no effect " + ptcl; return false; }
    out = cached;
    std::string stem = ptcl.substr(ptcl.rfind('/') + 1);
    stem = stem.substr(0, stem.rfind('.'));
    uint32_t d = (uint32_t)std::lround(std::max(1.f, distance));
    if (!nested_set_string(out.data, 0, ptcl) || !nested_set_string(out.data, 3, stem + "_ParticleComponentT") || !set_floats(out.data, {1}, (const float *)&d, 1)) {
        err = "the particle component can't be pointed at " + ptcl;
        return false;
    }
    return true;
}
std::string za_effect_preset(const std::string &name) {
    static const std::map<std::string, std::string> m = {
        {"fire", "ik_effect/data/field/gimmick/mega_yadorigi/fire.ptcl"},
        {"smoke", "ik_effect/data/field/enviroment/cmn/field_smoke_one.ptcl"},
        {"steam", "ik_effect/data/field/event/cafe/cafe_steam01.ptcl"},
        {"fountain", "ik_effect/data/field/enviroment/fountain/fountain02.ptcl"},
        {"rain", "ik_effect/data/field/weather/et001/et001_rain_wide_range.ptcl"},
        {"mist", "ik_effect/data/field/weather/et008/et008_fog_wide_range.ptcl"},
    };
    auto it = m.find(name);
    return it == m.end() ? "" : it->second;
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
    for (const InteriorDoor &d : s.doors) {  // (more doors: copies of the same template)
        SceneNode more = *dsrc;
        if (!make_door(more, d, err)) return false;
        gim.entries.push_back(std::move(more));
    }
    if (!s.items.empty() && !item_ball_objects(g, s.items, [&](size_t i) { return za_item_object(s.map, i); }, gim.entries, err)) return false;
    if (!s.pokemon.empty()) {  // (wild Pokemon: copies of a sewers spawner box)
        SceneTree ps;
        if (!read_scene(g, kPokeScene, ps, err)) return false;
        SceneNode *psrc = find_named(ps.entries, "trinity_ObjectTemplate", kPokeObject);
        if (!psrc) { err = std::string("no ") + kPokeObject; return false; }
        for (size_t i = 0; i < s.pokemon.size(); i++) {
            SceneNode n = *psrc;
            std::string nm = za_pokemon_object(s.map, i);
            Bytes so = get_vec(n.data, {5});
            float rot[3] = {0, s.pokemon[i].yaw * 3.14159265f / 180.f, 0};
            if (!nested_set_string(n.data, 0, nm) || so.empty() || !nested_set_string(so, 0, nm) || !set_floats(so, {1, 1}, rot, 3) ||
                !set_floats(so, {1, 2}, s.pokemon[i].pos, 3) || !set_vec(n.data, {5}, so)) {
                err = "the Pokemon spawner can't be placed";
                return false;
            }
            n.id = fnv1a64("lz_poke_" + nm);
            gim.entries.push_back(std::move(n));
        }
    }
    std::vector<InteriorDoor> all = s.doors;
    all.push_back(ex);
    for (const InteriorDoor &d : all)  // (the doors' models, beside them)
        if (!d.model.empty()) {
            SceneNode mo;
            if (!door_model_object(g, d, mo, err)) return false;
            gim.entries.push_back(std::move(mo));
        }
    files.emplace_back(gim_path, gim.write());
    // (people: copies of a Quasartico visitor's spawner object, in a sub scene of their own as the game's interiors have them:
    // world/ik_scene/field/area/<map>/sub_scene/<map>_placement_npc_spawner_/<map>_placement_npc_spawner_0.trscn)
    std::string npc_rel = "../" + s.map + "/sub_scene/" + s.map + "_placement_npc_spawner_/" + s.map + "_placement_npc_spawner.trscn";
    if (!s.npcs.empty()) {
        SceneTree ns, people;
        if (!read_scene(g, kNpcScene, ns, err)) return false;
        SceneNode *nsrc = find_named(ns.entries, "trinity_ObjectTemplate", kNpcObject);
        if (!nsrc) { err = std::string("no ") + kNpcObject; return false; }
        for (size_t i = 0; i < s.npcs.size(); i++) {
            SceneNode n = *nsrc;
            std::string nm = za_npc_object(s.map, i);
            Bytes so = get_vec(n.data, {5});
            float rot[3] = {0, s.npcs[i].yaw * 3.14159265f / 180.f, 0};
            if (!nested_set_string(n.data, 0, nm) || so.empty() || !nested_set_string(so, 0, nm) || !set_floats(so, {1, 1}, rot, 3) ||
                !set_floats(so, {1, 2}, s.npcs[i].pos, 3) || !set_vec(n.data, {5}, so)) {
                err = "the person's spawner can't be placed";
                return false;
            }
            n.id = fnv1a64("lz_npc_" + nm);
            people.entries.push_back(std::move(n));
        }
        people.name = s.map + "_placement_npc_spawner", people.has_name = true;
        people.label = "---- Default ----", people.has_label = true;
        people.flag = 1, people.has_flag = true;
        people.has_entries = true;
        files.emplace_back(area + s.map + "/sub_scene/" + s.map + "_placement_npc_spawner_/" + s.map + "_placement_npc_spawner_0.trscn", people.write());
    }
    // ---- the area: the template's layout, its own content
    SceneTree t, boxes;
    if (!read_scene(g, kTemplateArea, t, err) || !read_scene(g, kBoxScene, boxes, err)) return false;
    SceneNode *bsrc = find_named(boxes.entries, "trinity_SceneObject", kBoxObject);
    if (!bsrc) { err = "no box template"; return false; }
    std::vector<SceneNode> es;
    for (SceneNode &e : t.entries) {
        fb::Table r = fb::Table::root(fb::Buf{e.data.data(), e.data.size()});
        std::string nm = r.ok ? std::string(r.string(0)) : "";
        bool texts = false;  // (the object that loads the message files its people's lines are in: kept - the room's people use them)
        for (const SceneNode &k : e.kids) texts |= k.type == "pe_TextComponent";
        if (e.type == "trinity_SceneObject" && texts && !s.npcs.empty()) {
            SceneNode tx = e;
            tx.id = fnv1a64("lz_texts_" + s.map);
            es.push_back(std::move(tx));
            continue;
        }
        if (e.type == "trinity_SceneObject" && nm == "t1_i003") {  // (the model object: ours, without the template's collision meshes)
            SceneNode m = e;
            nested_set_string(m.data, 0, s.map);
            m.id = fnv1a64("lz_area_" + s.map);
            std::vector<SceneNode> kids, cols;
            for (SceneNode &k : m.kids)
                if (k.type == "trinity_ModelComponent") {
                    nested_set_string(k.data, 0, s.model);
                    nested_set_string(k.data, 1, s.map + "_ModelComponentT");
                    kids.push_back(k);
                } else if (k.type == "trinity_CollisionComponent" && !s.mesh_col.empty()) {
                    // (the template's mesh collisions {0 1, 1 {0 shape 4, 1 {0 .trcol, 1, 2, 3 scale}, 6 layer, 9 name}}: _col on
                    // layer 1 and _allchrcol on layer 18 kept, pointed at ours; _hicol (layer 11) left out)
                    fb::Table r = fb::Table::root(fb::Buf{k.data.data(), k.data.size()});
                    fb::Table sh = r.ok ? r.table(1) : r;
                    uint32_t layer = sh.ok ? sh.scalar<uint32_t>(6) : 0;
                    if (layer != 1 && layer != 18) continue;
                    SceneNode kc = k;
                    if (!nested_set_string_at(kc.data, {1, 1, 0}, s.mesh_col)) { err = "the template's collision path can't be set"; return false; }
                    cols.push_back(std::move(kc));
                }
            if (!s.mesh_col.empty() && cols.size() != 2) { err = "the template area's model object lacks its two mesh collisions"; return false; }
            kids.insert(kids.end(), cols.begin(), cols.end());
            SceneNode model_obj = m;  // (as the template had it: the water object is made from it)
            m.kids = std::move(kids);
            if (!s.water_model.empty() || !s.water_col.empty()) {  // (the water: an object of its own, its model and the surface on layer 2 - as the game's
                // ponds and rivers are placed: t1_rose_water's object, {ModelComponent, CollisionComponent {shape 4, its _col, layer 2}})
                SceneNode o = model_obj;
                nested_set_string(o.data, 0, s.map + "_water");
                o.id = fnv1a64("lz_water_" + s.map);
                std::vector<SceneNode> wk;
                bool col_done = s.water_col.empty();
                for (SceneNode &k : o.kids)
                    if (k.type == "trinity_ModelComponent") {
                        if (s.water_model.empty()) continue;
                        nested_set_string(k.data, 0, s.water_model);
                        nested_set_string(k.data, 1, s.map + "_water_ModelComponentT");
                        wk.push_back(k);
                    } else if (k.type == "trinity_CollisionComponent") {
                        fb::Table r = fb::Table::root(fb::Buf{k.data.data(), k.data.size()});
                        fb::Table sh = r.ok ? r.table(1) : r;
                        if (sh.ok && sh.field_off(6) && sh.scalar<uint32_t>(6) == 18 && !s.water_wall_col.empty()) {  // (the wall: layer 18)
                            SceneNode kc = k;
                            if (!nested_set_string_at(kc.data, {1, 1, 0}, s.water_wall_col) || !nested_set_string_at(kc.data, {1, 9}, s.map + "_water_wall_col")) {
                                err = "the water's wall can't be set";
                                return false;
                            }
                            wk.push_back(std::move(kc));
                            continue;
                        }
                        if (col_done || !sh.ok || sh.scalar<uint32_t>(6) != 1 || !sh.field_off(6)) continue;
                        SceneNode kc = k;
                        uint32_t two = 2;
                        if (!nested_set_string_at(kc.data, {1, 1, 0}, s.water_col) || !nested_set_string_at(kc.data, {1, 9}, s.map + "_water_col") ||
                            !set_floats(kc.data, {1, 6}, (const float *)&two, 1)) {
                            err = "the water's collision can't be set";
                            return false;
                        }
                        wk.push_back(std::move(kc));
                        col_done = true;
                    }
                if (!col_done) { err = "the template area's model object has no layer 1 mesh collision to copy for the water"; return false; }
                o.kids = std::move(wk);
                es.push_back(std::move(o));
            }
            for (size_t x = 0; x < s.extra_models.size(); x++) {  // (copies of the model object with another model)
                SceneNode o = m;
                nested_set_string(o.data, 0, s.map + "_extra" + std::to_string(x));
                o.id = fnv1a64("lz_extra_" + s.map + s.extra_models[x]);
                o.kids.erase(std::remove_if(o.kids.begin(), o.kids.end(), [](const SceneNode &k) { return k.type != "trinity_ModelComponent"; }), o.kids.end());
                for (SceneNode &k : o.kids) nested_set_string(k.data, 0, s.extra_models[x]), nested_set_string(k.data, 1, s.map + "_extra_ModelComponentT");
                es.push_back(std::move(o));
            }
            for (size_t x = 0; x < s.props.size(); x++) {  // (props: copies of the model object, placed)
                const InteriorProp &p = s.props[x];
                SceneNode o = m;
                char nm[64];
                std::snprintf(nm, sizeof nm, "%s_prop%03zu", s.map.c_str(), x);
                nested_set_string(o.data, 0, nm);
                o.id = fnv1a64(std::string("lz_prop_") + nm);
                // (its model only - not the room's mesh collisions the model object carries)
                o.kids.erase(std::remove_if(o.kids.begin(), o.kids.end(), [](const SceneNode &k) { return k.type != "trinity_ModelComponent"; }), o.kids.end());
                for (SceneNode &k : o.kids) nested_set_string(k.data, 0, p.model), nested_set_string(k.data, 1, std::string(nm) + "_ModelComponentT");
                if (!p.anim.empty()) {  // (a moving part: the game's AnimationComponent - a copy of a Lumiose boat's, t1_ar038b)
                    SceneNode an;
                    if (!za_anim_component(g, p.anim, p.anim_name, p.anim_rate, an, err)) return false;
                    an.id = fnv1a64(std::string("lz_anim_") + nm);
                    o.kids.push_back(std::move(an));
                }
                float sc[3] = {p.scale, p.scale, p.scale}, rot[3] = {0, p.yaw * 3.14159265f / 180.f, 0};
                if (!set_floats(o.data, {1, 0}, sc, 3) || !set_floats(o.data, {1, 1}, rot, 3) || !set_floats(o.data, {1, 2}, p.pos, 3)) {
                    err = "the prop's place can't be set (the model object has no transform)";
                    return false;
                }
                es.push_back(std::move(o));
            }
            for (size_t x = 0; x < s.effects.size(); x++) {  // (particle effects: objects with a fountain's ManagedParticle, pointed at theirs)
                const InteriorEffect &fx = s.effects[x];
                SceneNode pc;
                if (!za_particle_component(g, fx.ptcl, fx.distance, pc, err)) return false;
                SceneNode o = m;
                char nm[64];
                std::snprintf(nm, sizeof nm, "%s_fx%03zu", s.map.c_str(), x);
                nested_set_string(o.data, 0, nm);
                o.id = fnv1a64(std::string("lz_fx_") + nm);
                pc.id = fnv1a64(std::string("lz_fxc_") + nm);
                o.kids = {pc};
                float sc[3] = {fx.scale, fx.scale, fx.scale}, rot[3] = {0, fx.yaw * 3.14159265f / 180.f, 0};
                if (!set_floats(o.data, {1, 0}, sc, 3) || !set_floats(o.data, {1, 1}, rot, 3) || !set_floats(o.data, {1, 2}, fx.pos, 3)) {
                    err = "the effect's place can't be set";
                    return false;
                }
                es.push_back(std::move(o));
            }
            es.insert(es.end() - (long)s.extra_models.size() - (long)s.props.size() - (long)s.effects.size(), std::move(m));
        }
    }
    if (es.empty()) { err = "the template area has no model object"; return false; }
    if (!s.instancers.empty()) {  // (repeated models: copies of a Lumiose block's instancer object - a plant's, ModelComponent + ModelInstancerComponent)
        SceneTree is;
        if (!read_scene(g, kInsScene, is, err)) return false;
        SceneNode *isrc = find_named(is.entries, "trinity_SceneObject", kInsObject);
        SceneNode *isrc2 = find_named(is.entries, "trinity_SceneObject", kInsObjectOwn);
        if (!isrc || !isrc2) { err = std::string("no ") + kInsObject; return false; }
        for (const InteriorInstancer &in : s.instancers) {
            const bool own = in.lod[0] > 0;
            SceneNode o = own ? *isrc2 : *isrc;
            nested_set_string(o.data, 0, in.name);
            o.id = fnv1a64("lz_ins_" + in.name);
            if (!set_floats(o.data, {1, 2}, in.center, 3) || !set_floats(o.data, {9, 1}, &in.radius, 1)) { err = "the instancer's place can't be set"; return false; }
            for (SceneNode &k : o.kids) {
                if (k.type == "trinity_ModelComponent") {
                    if (!nested_set_string(k.data, 0, in.model) || !nested_set_string(k.data, 1, in.name + "_ModelComponentT") ||
                        !nested_set_string(k.data, 22, in.name)) { err = "the instancer's model can't be set"; return false; }
                    for (int f = 0; f < 3 && own; f++)
                        if (!set_floats(k.data, {5 + f}, &in.lod[f], 1)) { err = "the instancer's distances can't be set"; return false; }
                } else if (k.type == "trinity_ModelInstancerComponent" && !nested_set_string(k.data, 0, in.trins)) {
                    err = "the instancer's file can't be set";
                    return false;
                }
            }
            es.push_back(std::move(o));
        }
    }
    if (!s.culls.empty() || !s.lods.empty()) {  // (drawing distances: copies of common_resident's settings, first in the scene)
        SceneTree rs;
        if (!read_scene(g, kResidentScene, rs, err)) return false;
        const SceneNode *cs = nullptr, *ls_ = nullptr;
        for (const SceneNode &e : rs.entries) {
            if (!cs && e.type == "trinity_ModelCullingSetting") cs = &e;
            if (!ls_ && e.type == "trinity_ModelLodSetting") ls_ = &e;
        }
        if ((!s.culls.empty() && !cs) || (!s.lods.empty() && !ls_)) { err = "common_resident has no model culling / LOD setting to copy"; return false; }
        std::vector<SceneNode> settings;
        for (size_t i = 0; i < s.culls.size(); i++) {
            SceneNode n = *cs;
            std::string nm = s.map + "_cull" + std::to_string(i);
            if (!nested_set_string(n.data, 0, nm) || !nested_set_string(n.data, 1, s.culls[i].first) || !set_floats(n.data, {2}, &s.culls[i].second, 1)) {
                err = "the culling setting can't be set";
                return false;
            }
            n.id = fnv1a64("lz_cull_" + nm);
            settings.push_back(std::move(n));
        }
        for (size_t i = 0; i < s.lods.size(); i++) {
            SceneNode n = *ls_;
            std::string nm = s.map + "_lod" + std::to_string(i);
            fb::Table r = fb::Table::root(fb::Buf{n.data.data(), n.data.size()});
            fb::Vec v = r.vec(2);
            if (!nested_set_string(n.data, 0, nm) || !nested_set_string(n.data, 1, s.lods[i].first) || !v || v.count != 3) {
                err = "the LOD setting can't be set";
                return false;
            }
            std::memcpy(n.data.data() + v.pos, s.lods[i].second.data(), 12);
            n.id = fnv1a64("lz_lod_" + nm);
            settings.push_back(std::move(n));
        }
        es.insert(es.begin(), settings.begin(), settings.end());
        char ln[96];
        std::snprintf(ln, sizeof ln, "  %zu drawing distances, %zu LOD distances\n", s.culls.size(), s.lods.size());
        log += ln;
    }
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
    if (s.navmesh) {  // (its navigation mesh: a "navmesh" object as the arenas' resident scenes have, and the file)
        SceneTree rs;
        if (!read_scene(g, "world/ik_scene/field/area/t1/sub_scene/t1_battle1_resident_/t1_battle1_resident_0.trscn", rs, err)) return false;
        SceneNode *nv = find_named(rs.entries, "trinity_SceneObject", "navmesh");
        if (!nv) { err = "no navmesh object to copy"; return false; }
        SceneNode o = *nv;
        float zero[3] = {0, 0, 0};
        set_floats(o.data, {1, 2}, zero, 3);
        o.id = fnv1a64("lz_navmesh_" + s.map);
        std::string path = "field/navmesh/navmesh/" + s.map + "_navmesh.trnm";
        for (SceneNode &k : o.kids)
            if (k.type == "trinity_NavmeshComponent") nested_set_string(k.data, 0, path), nested_set_string(k.data, 1, s.map + "_navmesh");
        Bytes nm = s.navmesh_file;
        if (nm.empty() && !za_navmesh_rect(g, s.navmesh_lo, s.navmesh_hi, s.navmesh_y, nm, err)) return false;
        char ln[160];
        if (s.navmesh_file.empty())
            std::snprintf(ln, sizeof ln, "  navmesh %s: %.1f..%.1f x %.1f..%.1f z at %.2f\n", path.c_str(), s.navmesh_lo[0], s.navmesh_hi[0], s.navmesh_lo[1],
                          s.navmesh_hi[1], s.navmesh_y);
        else std::snprintf(ln, sizeof ln, "  navmesh %s: generated (%zu bytes)\n", path.c_str(), nm.size());
        files.emplace_back(path, std::move(nm));
        es.push_back(std::move(o));
        log += ln;
    }
    std::string imap_rel;
    SceneNode sub;
    sub.type = "SubScene", sub.has_type = true;
    {
        fb::NodeP r = fb::node();
        r->string(0, gim_rel).u32(1, 4);
        sub.data = fb::build(*r), sub.has_data = true;
    }
    es.push_back(std::move(sub));
    if (!s.imap.empty()) {  // (an AI influence map: a game interior's own, by reference - what its people's AI reads)
        SceneNode is;
        is.type = "SubScene", is.has_type = true;
        std::string rel = "../" + s.imap + "/sub_scene/" + s.imap + "_imap_/" + s.imap + "_imap.trscn";
        fb::NodeP r = fb::node();
        r->string(0, rel).u32(1, 4);
        is.data = fb::build(*r), is.has_data = true;
        es.push_back(std::move(is));
        imap_rel = rel;
    }
    if (!s.npcs.empty()) {
        SceneNode ps;
        ps.type = "SubScene", ps.has_type = true;
        fb::NodeP r = fb::node();
        r->string(0, npc_rel).u32(1, 4);
        ps.data = fb::build(*r), ps.has_data = true;
        es.push_back(std::move(ps));
    }
    t.entries = std::move(es);
    t.name = s.map;
    t.refs = {gim_rel}, t.has_refs = true;
    if (!s.npcs.empty()) t.refs.push_back(npc_rel);
    if (!imap_rel.empty()) t.refs.push_back(imap_rel);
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
            fb::DVal *sv = doc.at(at + "defaultStartPosition");  // (a struct: its 12 bytes)
            if (!sv || sv->kind != fb::DVal::Struct || sv->raw.size() < 12) { err = "the row has no defaultStartPosition"; return false; }
            std::memcpy(sv->raw.data(), p, 12);
            doc.reshaped = true;
            char b[80];
            std::snprintf(b, sizeof b, "  defaultStartPosition = %.2f %.2f %.2f\n", p[0], p[1], p[2]);
            log += b;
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

namespace {
bool vec3(const Json &j, float out[3]) {
    if (j.size() < 3) return false;
    for (int k = 0; k < 3; k++) out[k] = (float)j[(size_t)k].number();
    return true;
}
std::string rel_to(const std::string &dir, const std::string &p) {
    if (p.empty() || p[0] == '/' || dir.empty()) return p;
    return dir + "/" + p;
}
bool door_of(const Json &j, InteriorDoor &d, std::string &err) {
    d.name = j["name"].string(), d.to_map = j["to_map"].string(), d.to_door = j["to_door"].string();
    if (!vec3(j["pos"], d.pos) || d.name.empty() || d.to_map.empty() || d.to_door.empty()) {
        err = "a door needs name, pos [x,y,z], to_map and to_door";
        return false;
    }
    d.yaw = (float)j["yaw"].number();
    if (j.has("open")) d.open_cmd = j["open"].string();
    if (j.has("close")) d.close_cmd = j["close"].string();
    if (j.has("exit_point")) vec3(j["exit_point"], d.exit_point);
    d.model = j["model"].string(), d.model_back = (float)j["model_back"].number();
    return true;
}
}  // namespace

namespace {
// A "DB array" table ({values [{root [row {id ...}]}]}) read with its schema, edited, written into the mod
struct DbTable {
    fb::Schema sc;
    fb::Doc doc;
    int fi = -1;
    bool load(Game &g, const std::string &path, std::string &err) {
        g.names().add(path), g.names().add(path.substr(0, path.rfind('.')) + ".bfbs"), g.refresh_names();
        fi = g.find(fnv1a64(path));
        int si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        Bytes d, sb;
        if (fi < 0 || si < 0 || !g.read(g.files()[(size_t)fi], d, err) || !g.read(g.files()[(size_t)si], sb, err) || !sc.parse(sb.data(), sb.size(), err)) {
            if (err.empty()) err = "no " + path;
            return false;
        }
        return doc.read(sc, d.data(), d.size(), err);
    }
    std::string key = "id";
    std::string find(const std::string &id) {  // ("values/<i>/root/<k>" of the row with that id; "" none)
        for (size_t v = 0; doc.at("values/" + std::to_string(v)); v++)
            for (size_t r = 0; doc.at("values/" + std::to_string(v) + "/root/" + std::to_string(r)); r++) {
                std::string p = "values/" + std::to_string(v) + "/root/" + std::to_string(r);
                if (doc.get_string(p + "/" + key) == id) return p;
            }
        return "";
    }
    std::string copy_row(const std::string &like, const std::string &id) {  // (a copy of `like` right after it, its id set; made again: the old one)
        std::string p = find(id);
        if (!p.empty()) return p;
        std::string q = find(like);
        if (q.empty()) return "";
        size_t sl = q.rfind('/');
        size_t k = (size_t)std::atoi(q.c_str() + sl + 1);
        if (!doc.duplicate(q.substr(0, sl), k)) return "";
        p = q.substr(0, sl) + "/" + std::to_string(k + 1);
        doc.set_string(p + "/" + key, id);
        return p;
    }
    bool save(Game &g, std::string &err) { Bytes out = doc.write(); return g.write_mod(g.files()[(size_t)fi], out, err); }
};
}  // namespace

// The script that draws a mod's rooms' minimaps (written by za_room_build with the rooms' list between head and tail)
static const char *za_minimap_lua_head =
    "-- Legends Studio (room builder): this mod's rooms' minimaps, drawn over the game's minimap (blank in a new map).\n"
    "-- Made again on every room build from minimap/maps.txt; the pictures are minimap/<map>.png.\n"
    "local ROOMS = {\n";
static const char *za_minimap_lua_tail =
    "}\n"
    "local imgs = {}\n"
    "local heading, last = 0, nil  -- (where the player faces: from how they move - Z-A's player.yaw() isn't kept)\n"
    "local function here() return game.level and game.level() or nil end\n"
    "hud.add(function()\n"
    "  local lv = here()\n"
    "  if not lv or (game.menu_up and game.menu_up()) then return end\n"
    "  local r\n"
    "  for _, x in ipairs(ROOMS) do if x.map == lv then r = x end end\n"
    "  if not r then return end\n"
    "  local p = player.pos()\n"
    "  if not p then return end\n"
    "  imgs[r.map] = imgs[r.map] or image.load(\"minimap/\" .. r.map .. \".png\")\n"
    "  local img = imgs[r.map]\n"
    "  if not img then return end\n"
    "  local bx, by, bw, bh = draw.box()\n"
    "  local s = draw.scale()\n"
    "  local cx, cy, rad = bx + 175 * s, by + 173 * s, 127 * s  -- (the game's minimap circle, at 1920 x 1080)\n"
    "  local w, d = r.hi[1] - r.lo[1], r.hi[2] - r.lo[2]\n"
    "  local span = math.max(w, d)\n"
    "  local view = span <= 30 and span or 30  -- (metres across the circle: a small room whole, a big one around the player)\n"
    "  local mx, mz = (r.lo[1] + r.hi[1]) / 2, (r.lo[2] + r.hi[2]) / 2\n"
    "  if span > 30 then mx, mz = p.x, p.z end\n"
    "  local u0, v0 = (mx - view / 2 - r.lo[1]) / w, (mz - view / 2 - r.lo[2]) / d\n"
    "  draw.circle(cx, cy, rad, 0x1c2330f0)\n"
    "  draw.image(img, cx - rad, cy - rad, 2 * rad, 2 * rad, {uv = {u0, v0, u0 + view / w, v0 + view / d}, rounding = rad})\n"
    "  draw.circle_outline(cx, cy, rad, 0xffffffd0, 3 * s)\n"
    "  local k = 2 * rad / view\n"
    "  local px, py = cx + (p.x - mx) * k, cy + (p.z - mz) * k\n"
    "  if last then\n"
    "    local dx, dz = p.x - last.x, p.z - last.z\n"
    "    if dx * dx + dz * dz > 0.0004 then heading = math.atan(dx, dz) end\n"
    "  end\n"
    "  last = p\n"
    "  local fx, fy = math.sin(heading), math.cos(heading)\n"
    "  local t = 13 * s\n"
    "  draw.triangle(px + fx * t, py + fy * t, px - fx * t * 0.6 + fy * t * 0.7, py - fy * t * 0.6 - fx * t * 0.7,\n"
    "    px - fx * t * 0.6 - fy * t * 0.7, py - fy * t * 0.6 + fx * t * 0.7, 0x2f7dffff)\n"
    "  draw.text(\"N\", cx, cy - rad + 4 * s, {size = 18 * s, color = \"white\", align = \"center\", shadow = true})\n"
    "end)\n";

// ------------------------------------------------------------------ water
// The game's water: a Water shader material (waves, flow, foam, depth fade, refraction, screen space reflections) on its own
// model (t1_rose_water, t1_blue_water...: vertex colours - red the foam mask, alpha the opacity), and a mesh collision of the
// surface on layer 2 with attr_mizu_ike (ponds, lakes, fountains, the sea) or attr_mizu_kawa (rivers) - checked in
// world/ik_scene/field/unity_output (every water object is that pair).
bool water_material(const std::string &name, std::string &kind) {
    std::string n = name;
    for (char &c : n) c = (char)std::tolower((unsigned char)c);
    if (n.rfind("water", 0) != 0) return false;
    if (n.size() == 5 || n[5] == '.' || n[5] == '-') { kind.clear(); return true; }  // ("water", Blender's "water.001")
    if (n[5] != '_') return false;
    kind = n.substr(6);
    size_t d = kind.find('.');
    if (d != std::string::npos) kind.resize(d);
    return true;
}

bool za_water_kind(Game &g, const std::string &name, WaterKind &out, std::string &err) { return water_kind(g, name, out, err); }

bool water_kind(Game &g, const std::string &name, WaterKind &out, std::string &err) {
    if (g.kind() == GameKind::Arceus) {  // (Arceus: UVs over the whole surface 0..1, the material's UVScaleOffset tiles it - uv_scale
        // = 1 / the game model's size keeps its tiling; surfaces attribute_water / attribute_pond)
        static const std::string pk = "bin/field/model/pack/";
        static const std::map<std::string, WaterKind> kinds = {
            {"pond", {pk + "ground_area01_s01_water01.trmtr", "ground_area01_s01_water01_01", "attribute_water", 1 / 30.f}},
            {"lake", {pk + "ground_area00_water02.trmtr", "ground_area00_water02_01", "attribute_water", 1 / 17.8f}},
            {"river", {pk + "ground_area02_water01.trmtr", "ground_area02_water01_01", "attribute_water", 1 / 419.7f}},
            {"marsh", {pk + "ground_area02_water07.trmtr", "ground_area02_water02_01", "attribute_pond", 1 / 21.9f}},
            {"sea", {pk + "ground_area01_water01.trmtr", "ground_area01_water01_01", "attribute_water", 1 / 3450.9f}},
        };
        auto k = kinds.find(name.empty() ? "pond" : name);
        if (k == kinds.end()) { err = "no Arceus water kind \"" + name + "\" (pond, lake, river, marsh, sea)"; return false; }
        out = k->second;
        return true;
    }
    static const std::string blue = "field/model/t1/t1_g/t1_blue_water/t1_blue_water.trmtr", veil = "field/model/t1/t1_g/t1_veil_water/t1_veil_water.trmtr";
    static const std::map<std::string, WaterKind> kinds = {
        {"pond", {veil, "water_t1_g_water_river01_ssr03", "attr_mizu_ike"}},  // (Wild Zone 2's pond: calm, translucent, screen space reflections)
        {"school", {"field/model/t1/t1_b/t1_b_school/t1_b_school_water.trmtr", "t1_b_water", "attr_mizu_ike"}},  // (the school's pond)
        {"lake", {veil, "t1_g_water01_lake", "attr_mizu_ike"}},              // (the ponds by Hotel Z)
        {"fountain", {blue, "t1_g_water_fountain", "attr_mizu_ike"}},       // (the plazas' basins)
        {"river", {blue, "t1_g_water_river01", "attr_mizu_kawa"}},          // (Lumiose's canals: screen space reflections)
        {"stream", {blue, "t1_g_water_river02", "attr_mizu_kawa"}},
        {"shore", {blue, "t1_g_water_lake02_edge", "attr_mizu_ike"}},       // (the strips along their edges: foam)
        {"waterfall", {veil, "water_t1_g_waterfall01", "attr_mizu_kawa"}},
        {"sea", {"field/model/t4/t4_sp/t4_sp04/t4_sp05_water.trmtr", "t4_sp05_water01_sea01", "attr_mizu_ike"}},
    };
    std::string n = name.empty() ? "pond" : name;
    auto k = kinds.find(n);
    if (k != kinds.end()) { out = k->second; return true; }
    // (any of the game's Water materials by its name: the water models' material files)
    static const char *files[] = {
        "field/model/t1/t1_g/t1_blue_water/t1_blue_water", "field/model/t1/t1_g/t1_veil_water/t1_veil_water", "field/model/t1/t1_g/t1_rose_water/t1_rose_water",
        "field/model/t1/t1_b/t1_b_school/t1_b_school_water", "field/model/t1/t1_net_battle/t1_net_battle01/t1_nb01_veil_water",
        "field/model/t1/t1_ev/t1_ev001/t1_ev001_water", "field/model/t1/t1_g/t1_g13_5/t1_g13_5_replace01_water",
        "field/model/t1/t1_g/t1_g02_dungeonentrance/t1_g02_1_dungeon_water01", "field/model/t1/t1_g/t1_g02_dungeonentrance/t1_g02_1_dungeon_water02",
        "field/model/t3/t3_road_line/t3_road_line_e/t3_road_line_e_water", "field/model/t3/t3_room_s/t3_room_s_a/t3_room_s_a_water",
        "field/model/t4/t4_g/t4_02_water/t4_02_water", "field/model/t4/t4_g/t4_04_water/t4_04_water", "field/model/t4/t4_sp/t4_sp04/t4_sp05_water"};
    for (const char *f : files) {
        Bytes b;
        std::string e2, path = std::string(f) + ".trmtr";
        if (!read_orig(g, path, b, e2)) continue;
        fb::Table r = fb::Table::root({b.data(), b.size()});
        fb::Vec mats = r.vec(1);
        for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) {
            if (std::string(mats.table(i).string(0)) != n) continue;
            bool flowing = n.find("river") != std::string::npos || n.find("fall") != std::string::npos;
            out = {path, n, flowing ? "attr_mizu_kawa" : "attr_mizu_ike", 0.2f};
            return true;
        }
    }
    // (an unknown kind - a converted map's own material name after "water_" - is a pond: river-like names flow)
    bool flowing = n.find("river") != std::string::npos || n.find("stream") != std::string::npos || n.find("fall") != std::string::npos;
    out = kinds.at(flowing ? "river" : "pond");
    (void)err;
    return true;
}

WaterOptions water_options(const Json &wj) {
    WaterOptions o;
    o.uv_scale = (float)wj["uv_scale"].number(0), o.uv_angle = (float)wj["uv_angle"].number(0);
    o.foam = (float)wj["foam"].number(o.foam), o.opacity = (float)wj["opacity"].number(o.opacity);
    o.keep_uv = wj["keep_uv"].b;
    if (wj["surface"].type == Json::Str) o.surface = wj["surface"].string();
    for (const auto &[k, v] : wj["params"].obj) {
        std::vector<float> f;
        if (v.type == Json::Num) f.push_back((float)v.num);
        for (size_t i = 0; i < v.size(); i++) f.push_back((float)v[i].number());
        if (!f.empty()) o.params[k] = f;
    }
    return o;
}

bool water_model(Game &g, ImportScene &sc, const std::vector<std::string> &kinds, const WaterOptions &o, const std::string &tag,
                 InteriorModel &out, std::string &err) {
    const bool pla = g.kind() == GameKind::Arceus;
    // (the base: a game water model - its mesh's vertex layout is what the Water shader reads)
    const std::string base = pla ? "bin/field/model/pack/ground_area01_s01_water01.trmdl" : "field/model/t1/t1_g/t1_blue_water/t1_blue_water.trmdl";
    const std::string base_mtr = base.substr(0, base.size() - 6) + ".trmtr";
    InteriorTextures wt;
    wt.params = o.params;
    std::map<std::string, size_t> count;
    std::set<std::string> texfiles;  // (Arceus: the materials' textures, copied into the area's pack - they live in other areas' packs)
    for (size_t i = 0; i < sc.prims.size(); i++) {
        ImportPrim &p = sc.prims[i];
        WaterKind wk;
        if (!water_kind(g, i < kinds.size() ? kinds[i] : "", wk, err)) { err = p.material + ": " + err; return false; }
        p.material = wk.material;
        count[wk.material] += p.idx.size() / 3;
        if (wk.trmtr != base_mtr) wt.foreign[wk.material] = {wk.trmtr, wk.material};
        if (pla) {
            Bytes tb;
            std::string e2;
            if (read_orig(g, wk.trmtr, tb, e2))
                for (const std::string &t : names_with(tb, ".bntx")) texfiles.insert(t);
        }
        const size_t nv = p.verts();
        const float uvs = o.uv_scale > 0 ? o.uv_scale : wk.uv_scale, ua = o.uv_angle * 3.14159265f / 180.f;
        if (!o.keep_uv || p.uv0.size() != nv * 2) {  // (planar over the surface, at the rate the game's own water of that kind
            // has - its UVScaleOffset, flow and foam scales are made for it; turned by uv_angle: a river's flow runs along v)
            p.uv0.resize(nv * 2);
            const float c = std::cos(ua), sn = std::sin(ua);
            for (size_t v = 0; v < nv; v++) {
                float x = p.pos[v * 3], z = p.pos[v * 3 + 2];
                p.uv0[v * 2] = (x * c + z * sn) * uvs, p.uv0[v * 2 + 1] = (-x * sn + z * c) * uvs;
            }
        }
        if (p.col.size() != nv * 4) {  // (red: the foam mask, alpha: opacity - a plain pond as t1_b_water's: 0.08, 1)
            p.col.resize(nv * 4);
            for (size_t v = 0; v < nv; v++) p.col[v * 4] = p.col[v * 4 + 1] = p.col[v * 4 + 2] = o.foam, p.col[v * 4 + 3] = o.opacity;
        }
        p.uv1.clear();
    }
    sc.rig.material_image.clear(), sc.rig.material_light.clear();
    if (!za_interior_model(g, base, &sc, tag, out, err, nullptr, nullptr, 64, wt)) return false;
    std::string head = "water " + out.trmdl + ":";
    for (auto &[mn, n] : count) head += " " + mn + " (" + std::to_string(n) + " triangles)";
    for (const std::string &t : texfiles) {  // (bin/field/model/pack/<texture>: the same folder as the model)
        Bytes tb;
        std::string path = path_dir(base) + t, e2;
        if (!read_orig(g, path, tb, e2)) continue;
        out.files.emplace_back(path, std::move(tb));
    }
    if (!texfiles.empty()) head += ", " + std::to_string(texfiles.size()) + " textures copied";
    out.log = head + "\n" + out.log;
    return true;
}

// ---- moving parts: a model of their own on a skinned base (a Lumiose boat, t1_ar038b: nodes model / parts1 / shadow_mesh / root /
// "joint", the joint at the model's origin, unturned) - every vertex on "joint" - and a motion set of their own that loops one
// motion turning "joint": the boat's own set (t1_ar038b_move.tracn / .tracr / .tracs, its state machine plays the motion from
// its entry) copied beside the model and pointed at our .tranm. The scene object gets the game's AnimationComponent.
static const char *kMoverBase = "field/model/t1/t1_ar/t1_ar038b/t1_ar038b.trmdl";
static const char *kMoverSet = "field/model/t1/t1_ar/t1_ar038b/t1_ar038b_move";
static const char *kMoverMotion = "t1_ar038b_move";  // (the motion's name in the set, kept: the state machine names it)
namespace { bool atmo_colour(const Json &j, std::vector<float> &out, float alpha); }
static std::string mt_dir_of(const std::string &map) { return "field/lzmdl/t1/t1_ar/" + map + "/"; }
// Arceus: Jubilife's water wheel (objects_area00_riverside04: bones -> "jointroot", every vertex on it; its set's .tracn / .tracp /
// .tracr / .tracs / .tracl in animation.gfpak loop objects_area00_riverside04.tranm)
const MoverBase kPlaMoverBase = {"bin/field/model/pack/objects_area00_riverside04", "objects_area00_riverside04", "jointroot",
                                 {".tracn", ".tracp", ".tracr", ".tracs", ".tracl"}};  // (the .tracl has no name in the lists)
size_t pla_beam_prepare(ImportScene &sc, InteriorTextures &tx, const PlaBeam &b) {
    std::set<std::string> beams;
    for (const ImportPrim &pr : sc.prims)
        if (pr.material.rfind("lz_beam", 0) == 0) beams.insert(pr.material);
    for (const std::string &m : beams) {
        tx.foreign[m] = {"bin/field/model/pack/room_area00_s09.trmtr", "room_area00_s09_03"};
        bool has = false;
        for (auto &[n, im] : sc.rig.material_image) if (n == m && im >= 0) has = true;
        if (has) continue;
        std::vector<uint8_t> px(16 * 16 * 4);  // (a plain picture: the colour, alpha = opacity)
        for (size_t k = 0; k < px.size(); k += 4) {
            for (int c = 0; c < 3; c++) px[k + c] = (uint8_t)std::lround(std::clamp(std::pow(b.color[c], 1 / 2.2f), 0.f, 1.f) * 255);
            px[k + 3] = (uint8_t)std::lround(std::clamp(b.opacity, 0.f, 1.f) * 255);
        }
        GltfImage gi;
        gi.name = m + "_beam", gi.mime = "image/png", gi.data = png_encode(px.data(), 16, 16);
        sc.rig.images.push_back(std::move(gi));
        bool set = false;
        for (auto &[n, im] : sc.rig.material_image) if (n == m) im = (int)sc.rig.images.size() - 1, set = true;
        if (!set) sc.rig.material_image.emplace_back(m, (int)sc.rig.images.size() - 1);
    }
    return beams.size();
}

int pla_beam_finish(std::vector<std::pair<std::string, Bytes>> &files, const PlaBeam &b) {
    int n = 0;
    for (auto &[path, data] : files) {
        if (path.size() < 7 || path.compare(path.size() - 6, 6, ".trmtr")) continue;
        fb::Table r = fb::Table::root({data.data(), data.size()});
        fb::Vec mats = r.vec(1);
        for (uint32_t k = 0; k < mats.count && mats.fits(4); k++) {
            if (std::string(mats.table(k).string(0)).rfind("lz_beam", 0) != 0) continue;
            float col[4] = {b.color[0], b.color[1], b.color[2], 1};
            set_float_param(data, k, "EmissionIntensity", b.glow);  // (the template's 0 isn't stored: appended)
            set_param(data, k, "EmissionColor", col, 4);
            set_int_param(data, k, "CastShadow", 0);
            n++;
            r = fb::Table::root({data.data(), data.size()}), mats = r.vec(1);
        }
    }
    return n;
}

bool za_mover_files(Game &g, const std::string &dir, const std::string &stem, const MoverMotion &mm,
                    std::vector<std::pair<std::string, Bytes>> &files, std::string &err, const MoverBase *base) {
    static const MoverBase za = {kMoverSet, kMoverMotion, "joint", {".tracn", ".tracr", ".tracs", ".tracl"}};
    if (!base) base = &za;
    float ax[3] = {mm.axis[0], mm.axis[1], mm.axis[2]}, al = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    if (al < 1e-6f) { err = "a mover's axis is zero"; return false; }
    for (float &c : ax) c /= al;
    const uint32_t fps = mm.fps > 0 ? (uint32_t)mm.fps : 30;
    Animation an;
    an.loops = true, an.fps = fps;
    BoneTrack bt;
    bt.bone = base->bone;
    bt.has_r = bt.has_t = true;
    bt.t.v = {0, 0, 0};
    auto key = [&](uint32_t f, float deg) {
        float h = deg * 3.14159265f / 360.f, sn = std::sin(h);
        bt.r.frames.push_back((uint16_t)f);
        bt.r.q.insert(bt.r.q.end(), {ax[0] * sn, ax[1] * sn, ax[2] * sn, std::cos(h)});
    };
    if (mm.kind == "spin") {
        if (std::fabs(mm.speed) < 0.35f) { err = "a mover's spin speed is under 0.35 degrees a second (one turn must fit 65535 frames)"; return false; }
        float period = 360.f / std::fabs(mm.speed);
        an.frames = (uint32_t)std::lround(period * fps) + 1;
        // (a key every 15 degrees at most - the game blends the quaternions between them - and every 15 frames at most: keys 90
        // frames apart left the motion stuck at its first stretch (checked in game: a boat at 5 degrees a second, 2161 frames))
        int nk = mm.keys > 0 ? mm.keys : std::max(24, (int)std::ceil((an.frames - 1) / 15.0));
        for (int k = 0; k <= nk; k++) {
            uint32_t f = (uint32_t)std::lround((double)k * (an.frames - 1) / nk);
            key(f, (mm.speed < 0 ? -360.f : 360.f) * (float)f / (float)(an.frames - 1));
        }
    } else if (mm.kind == "swing") {  // (back and forth: angle * sin(2 pi t / period + phase))
        if (mm.period <= 0.05f || mm.period * fps > 65000) { err = "a mover's swing period must be 0.05 - 2000 s"; return false; }
        an.frames = (uint32_t)std::lround(mm.period * fps) + 1;
        int nk = std::max(32, (int)std::ceil((an.frames - 1) / 15.0));
        for (int k = 0; k <= nk; k++) {
            uint32_t f = (uint32_t)std::lround((double)k * (an.frames - 1) / nk);
            key(f, mm.angle * std::sin(6.2831853f * (float)f / (float)(an.frames - 1) + mm.phase * 3.14159265f / 180.f));
        }
    } else { err = "a mover's motion is \"spin\" or \"swing\""; return false; }
    an.tracks.push_back(bt);
    files.emplace_back(dir + stem + ".tranm", write_animation(an));
    // the set: .tracn {0 [{0 "resource", 1 <set>.tracr}, {"layer", .tracl}, {"state", .tracs}]}, .tracr {0 {0 [{0 motion, 3 {0 {0 .tranm}}}]}},
    // .tracs (the state machine) and .tracl (the layers) kept as they are. Every file the .tracn names must be there: without the
    // .tracl (a file with no name in the game's lists) the map's loading waited forever (checked in game)
    std::string set_stem = base->set_stem, set_name = set_stem.substr(set_stem.rfind('/') + 1);
    for (const std::string &ext : base->exts) {
        Bytes b;
        if (!read_orig(g, set_stem + ext, b, err)) return false;
        std::map<std::string, std::string> ren = {{base->motion + ".tranm", stem + ".tranm"}};
        for (const std::string &e2 : base->exts) ren[set_name + e2] = stem + e2;
        fb_rename(b, ren);
        files.emplace_back(dir + stem + ext, std::move(b));
    }
    return true;
}

// Item balls' table rows (za_room_build, za_add_items): per ball a spawner row (a copy of the template's, always there) naming
// its scene object, a row in the item balls' transform table (where it lies), and the item's own one-item table (found, or a
// copy of the Poke Ball's)
static bool item_ball_rows(Game &g, const std::vector<InteriorItem> &items, const std::function<std::string(size_t)> &name, std::string &log,
                           std::string &err) {
    DbTable sps, tabs, tfs;
    tfs.key = "Name";
    if (!sps.load(g, kItemSpawners, err) || !tabs.load(g, kItemTables, err) || !tfs.load(g, kItemPlaces, err)) return false;
    for (size_t i = 0; i < items.size(); i++) {
        std::string obj = name(i), tid;
        char want[16];
        std::snprintf(want, sizeof want, "%d", items[i].item);
        for (size_t v = 0; tid.empty() && tabs.doc.at("values/" + std::to_string(v)); v++)  // (a table that gives just that item)
            for (size_t r = 0; tid.empty() && tabs.doc.at("values/" + std::to_string(v) + "/root/" + std::to_string(r)); r++) {
                std::string p = "values/" + std::to_string(v) + "/root/" + std::to_string(r);
                const fb::DVal *l = tabs.doc.at(p + "/itemLotteryDataList");
                if (l && l->items.size() == 1 && tabs.doc.get_string(p + "/itemLotteryDataList/0/itemId") == want) tid = tabs.doc.get_string(p + "/id");
            }
        if (tid.empty()) {  // (none: one of its own, a copy of the Poke Ball's)
            std::string p = tabs.copy_row("field_item_ball_0004", "field_item_ball_lz" + std::string(want));
            if (p.empty() || !tabs.doc.set_string(p + "/itemLotteryDataList/0/itemId", want)) { err = "the item's table can't be made"; return false; }
            tid = "field_item_ball_lz" + std::string(want);
            if (!tabs.save(g, err)) return false;
        }
        std::string p = sps.copy_row("id_" + std::string(kItemObject), "id_" + obj);
        if (p.empty()) { err = "the item ball's spawner row can't be copied"; return false; }
        sps.doc.set_string(p + "/tableInfoList/0/tableId", tid);
        sps.doc.set_string(p + "/appearanceSpawnerObjectInfoList/0/objectName", obj);
        // (its place in the item balls' transform table too, as the game's own interiors have it)
        std::string tp = tfs.copy_row(kItemObject, obj);
        if (tp.empty()) { err = "the item ball's transform row"; return false; }
        const char *ax[3] = {"X", "Y", "Z"};
        for (int k = 0; k < 3; k++) {
            tfs.doc.set_scalar(tp + "/Position/" + ax[k], std::to_string(items[i].pos[k]));
            tfs.doc.set_scalar(tp + "/Rotation/" + ax[k], k == 1 ? std::to_string(items[i].yaw) : "0");
        }
        log += "  item ball " + obj + ": item " + want + " (" + tid + ")\n";
    }
    return sps.save(g, err) && tfs.save(g, err);
}

// Item balls' scene objects: copies of one of Lumiose Jaune's interiors' spawner points, named name(i), lying at their spots
static bool item_ball_objects(Game &g, const std::vector<InteriorItem> &items, const std::function<std::string(size_t)> &name,
                              std::vector<SceneNode> &out, std::string &err) {
    SceneTree is;
    if (!read_scene(g, kItemScene, is, err)) return false;
    SceneNode *isrc = find_named(is.entries, "trinity_ObjectTemplate", kItemObject);
    if (!isrc) { err = std::string("no ") + kItemObject; return false; }
    for (size_t i = 0; i < items.size(); i++) {
        SceneNode n = *isrc;
        std::string nm = name(i);
        Bytes so = get_vec(n.data, {5});
        float rot[3] = {0, items[i].yaw * 3.14159265f / 180.f, 0};
        if (!nested_set_string(n.data, 0, nm) || so.empty() || !nested_set_string(so, 0, nm) || !set_floats(so, {1, 1}, rot, 3) ||
            !set_floats(so, {1, 2}, items[i].pos, 3) || !set_vec(n.data, {5}, so)) {
            err = "the item ball can't be placed";
            return false;
        }
        n.id = fnv1a64("lz_item_" + nm);
        out.push_back(std::move(n));
    }
    return true;
}

const char *kZaOpenItemScene = "world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn";
bool za_add_items(Game &g, const std::string &scene_path, const std::string &tag, const std::vector<InteriorItem> &items, Bytes &out,
                  std::string &log, std::string &err) {
    SceneTree t;
    if (!read_scene(g, scene_path, t, err)) return false;
    auto name = [&](size_t i) { return "itb_lz_" + tag + "_" + std::to_string(i + 1); };
    std::set<uint64_t> ours;  // (made again: this tag's older balls out)
    for (size_t i = 0; i < 4096; i++) ours.insert(fnv1a64("lz_item_" + name(i)));
    for (size_t i = 0; i < t.entries.size(); i++)
        if (ours.count(t.entries[i].id)) t.entries.erase(t.entries.begin() + (long)i--);
    std::vector<SceneNode> objs;
    if (!item_ball_objects(g, items, name, objs, err)) return false;
    for (SceneNode &n : objs) t.entries.push_back(std::move(n));
    if (!item_ball_rows(g, items, name, log, err)) return false;
    out = t.write();
    return true;
}

bool pla_bake_room(ImportScene &sc, const BakeSettings &s, InteriorTextures &tx, std::string &log, std::string &err, float ao_floor, bool into_colour) {
    BakeOutput bo;
    if (!light_bake(sc, [](const std::string &) { return true; }, {}, s, bo, err)) return false;
    log += bo.log;
    const uint32_t W = bo.w, H = bo.h;
    if (!W || !H) { err = "the bake made no light map"; return false; }
    // the room's pictures (material -> RGBA), plain colours for materials without one
    struct Pic { std::vector<uint8_t> px; uint32_t w = 0, h = 0; };
    std::map<std::string, Pic> pics;
    std::map<std::string, std::array<float, 4>> factor;
    for (auto &ml : sc.rig.material_light) factor[ml.name] = {ml.base[0], ml.base[1], ml.base[2], ml.base[3]};
    for (auto &[mn, ii] : sc.rig.material_image) {
        if (ii < 0 || ii >= (int)sc.rig.images.size() || pics.count(mn)) continue;
        Pic p;
        std::string e2;
        if (png_read(sc.rig.images[(size_t)ii].data, p.px, p.w, p.h, e2)) pics[mn] = std::move(p);
    }
    for (const ImportPrim &pr : sc.prims)
        if (!pics.count(pr.material)) {
            Pic p;
            auto f = factor.count(pr.material) ? factor[pr.material] : std::array<float, 4>{0.8f, 0.8f, 0.8f, 1};
            p.w = p.h = 1;
            for (int c = 0; c < 4; c++) p.px.push_back((uint8_t)std::lround(std::clamp(c < 3 ? std::pow(f[c], 1 / 2.2f) : f[c], 0.f, 1.f) * 255));
            pics[pr.material] = std::move(p);
        }
    // colours resampled into the atlas: each triangle drawn in light map space, its uv0 interpolated, the picture read there (repeating)
    std::vector<uint8_t> alb((size_t)W * H * 4, 0), got((size_t)W * H, 0);
    for (const ImportPrim &pr : sc.prims) {
        if (pr.uv1.size() < pr.verts() * 2) continue;
        const Pic &pc = pics[pr.material];
        for (size_t t = 0; t + 2 < pr.idx.size(); t += 3) {
            float ax[3], ay[3], u0[3], v0[3];
            for (int j = 0; j < 3; j++) {
                uint32_t v = pr.idx[t + j];
                ax[j] = pr.uv1[2 * v] * W, ay[j] = pr.uv1[2 * v + 1] * H;
                u0[j] = pr.uv0.size() >= pr.verts() * 2 ? pr.uv0[2 * v] : 0, v0[j] = pr.uv0.size() >= pr.verts() * 2 ? pr.uv0[2 * v + 1] : 0;
            }
            float den = (ay[1] - ay[2]) * (ax[0] - ax[2]) + (ax[2] - ax[1]) * (ay[0] - ay[2]);
            if (std::fabs(den) < 1e-12f) continue;
            int x0 = std::max(0, (int)std::floor(std::min({ax[0], ax[1], ax[2]})) - 1), x1 = std::min((int)W - 1, (int)std::ceil(std::max({ax[0], ax[1], ax[2]})) + 1);
            int y0 = std::max(0, (int)std::floor(std::min({ay[0], ay[1], ay[2]})) - 1), y1 = std::min((int)H - 1, (int)std::ceil(std::max({ay[0], ay[1], ay[2]})) + 1);
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    float px = x + 0.5f, py = y + 0.5f;
                    float b0 = ((ay[1] - ay[2]) * (px - ax[2]) + (ax[2] - ax[1]) * (py - ay[2])) / den;
                    float b1 = ((ay[2] - ay[0]) * (px - ax[2]) + (ax[0] - ax[2]) * (py - ay[2])) / den, b2 = 1 - b0 - b1;
                    const float e = -0.02f;
                    if (b0 < e || b1 < e || b2 < e) continue;
                    float u = b0 * u0[0] + b1 * u0[1] + b2 * u0[2], v = b0 * v0[0] + b1 * v0[1] + b2 * v0[2];
                    u -= std::floor(u), v -= std::floor(v);
                    uint32_t sx = std::min(pc.w - 1, (uint32_t)(u * pc.w)), sy = std::min(pc.h - 1, (uint32_t)(v * pc.h));
                    size_t o = ((size_t)y * W + x);
                    std::memcpy(&alb[o * 4], &pc.px[((size_t)sy * pc.w + sx) * 4], 4);
                    alb[o * 4 + 3] = 255, got[o] = 1;
                }
        }
    }
    for (int pass = 0; pass < 8; pass++) {  // (past the charts' edges: mipmaps and filtering read there)
        std::vector<uint8_t> g2 = got;
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++) {
                size_t o = (size_t)y * W + x;
                if (got[o]) continue;
                for (int d = 0; d < 4; d++) {
                    int nx = (int)x + (d == 0) - (d == 1), ny = (int)y + (d == 2) - (d == 3);
                    if (nx < 0 || ny < 0 || nx >= (int)W || ny >= (int)H || !got[(size_t)ny * W + nx]) continue;
                    std::memcpy(&alb[o * 4], &alb[((size_t)ny * W + nx) * 4], 4);
                    g2[o] = 1;
                    break;
                }
            }
        got.swap(g2);
    }
    // the light as the AO picture: luminance over the 95th percentile of the room's texels (the brightest are 1), at least ao_floor
    std::vector<float> lum;
    for (size_t o = 0; o < (size_t)W * H; o++)
        if (!bo.valid.empty() && bo.valid[o]) lum.push_back(0.2126f * bo.l0[o * 3] + 0.7152f * bo.l0[o * 3 + 1] + 0.0722f * bo.l0[o * 3 + 2]);
    if (lum.empty()) { err = "the bake lit nothing"; return false; }
    std::sort(lum.begin(), lum.end());
    float ref = std::max(1e-4f, lum[(size_t)(lum.size() * 0.95)]);
    std::vector<uint8_t> ao((size_t)W * H * 4, 255);
    for (size_t o = 0; o < (size_t)W * H; o++) {
        float l = 0.2126f * bo.l0[o * 3] + 0.7152f * bo.l0[o * 3 + 1] + 0.0722f * bo.l0[o * 3 + 2];
        uint8_t a = (uint8_t)std::lround(std::clamp(l / ref, ao_floor, 1.f) * 255);
        ao[o * 4] = ao[o * 4 + 1] = ao[o * 4 + 2] = a;
    }
    if (into_colour)  // (the light multiplied into the colour picture too - the AO map shades only the ambient part of the game's light)
        for (size_t o = 0; o < (size_t)W * H; o++)
            for (int c = 0; c < 3; c++) {
                float lin = std::pow(alb[o * 4 + c] / 255.f, 2.2f) * (ao[o * 4] / 255.f);
                alb[o * 4 + c] = (uint8_t)std::lround(std::pow(std::clamp(lin, 0.f, 1.f), 1 / 2.2f) * 255);
            }
    // one material on the atlas
    const std::string mat = "lz_baked";
    int ai = (int)sc.rig.images.size();
    sc.rig.images.push_back({mat + "_alb", "image/png", png_encode(alb.data(), W, H)});
    sc.rig.images.push_back({mat + "_ao", "image/png", png_encode(ao.data(), W, H)});
    sc.rig.material_image.push_back({mat, ai});
    tx.ao_pic[mat] = ai + 1;
    tx.exact_images.insert(ai), tx.exact_images.insert(ai + 1);
    for (ImportPrim &pr : sc.prims)
        if (pr.uv1.size() >= pr.verts() * 2) pr.uv0 = pr.uv1, pr.material = mat;
    char ln[200];
    std::snprintf(ln, sizeof ln, "  baked: one material on a %ux%u atlas (colour resampled, the light in its AO map: 1 = %.3f)\n", W, H, ref);
    log += ln;
    return true;
}

// A map's own sky (room "skybox", formats/skybox.h; docs/interiors.md "A sky of its own"): the faces / panorama made into one atlas
// picture on a sphere round the map (its model's middle, x z; y the way out's, eye height). Its material: Z-A "unlit" - a copy of the game's Unlit shader
// (ik_chara ob0005's tower_crystal_in_mat: colour x BaseColor x EmissionIntensity, no light, no shadow; the game's fog does reach it);
// Arceus "emission" - a black Standard material (Jubilife's house03_04) with the picture as its emission (its Unlit is only on
// Pokemon, and a field model with it crashed the area's loading - SIGSEGV in f_7002a31604, testout/maps2/sky/game/p1). (Z-A's Effect
// shader - the light shaft glow - came out white; "render": "Blend" changed nothing: research only.) "brightness" (1 = the picture as
// it is on screen, calibrated), "saturation" (1 = its colours: the tone curve's paling made up for), "exposure" (HDR pictures, before
// they're clamped), "size" (a face's pixels, 1024), "distance" (the radius), "yaw", "center".
// (a picture's own value - a "day" / "night" object may set its own - else the skybox's)
static double sky_num(const Json &pj, const Json &skj, const char *k, double d) { return pj.has(k) ? pj[k].number(d) : skj[k].number(d); }

// One sky sphere: pj its picture (faces / image, yaw, exposure, saturation, brightness), kind its material - "unlit" (Z-A), "emission"
// (Arceus), "lit" (both: the picture the colour of a lit material, nj's picture - a night sky - its glow), "standard"; grow: its radius x
static bool sky_sphere(Game &g, const Json &skj, const Json &pj, const Json &nj, const std::string &kind, const std::string &dir,
                       const std::string &base, const std::string &name, const std::string &mat, const std::string &out_dir, const float lo[3],
                       const float hi[3], float eye_y, float grow, InteriorModel &im, std::string &log, std::string &err) {
    const bool pla = g.kind() == GameKind::Arceus, lit = kind == "lit";
    SkyCube cube;
    if (!sky_cube_load(pj, dir, cube, log, err)) return false;
    const uint32_t face = std::clamp((uint32_t)skj["size"].number(1024) / 4 * 4, 16u, 4096u), border = 8;
    std::vector<uint8_t> px;
    uint32_t w = 0, h = 0;
    // (saturation 1 = the picture's colours on screen: Z-A's tone curve pales bright skies - gm_construct's zenith 136 193 255 came out
    // 157 204 239; at 1.4 128 205 244 - so the Unlit sky gets 1.35x first)
    const float zsat = !pla && (kind == "unlit" || lit) ? 1.35f : 1.f;
    const float sat = (float)sky_num(pj, skj, "saturation", 1) * zsat, yaw = (float)sky_num(pj, skj, "yaw", 0);
    const float b = (float)sky_num(pj, skj, "brightness", 1);
    // (lit: the picture is a colour - at most 1, no headroom; its brightness goes into it. The game's light at midday on an open floor
    // is past 1 (white 1 = brighter than the picture), so the colour is stored darker: kLitGain, calibrated in game by day)
    const float kLitGain = pla ? 0.5f : 0.5f;
    const float headroom = sky_atlas(cube, face, border, (float)sky_num(pj, skj, "exposure", 1) * (lit ? b * kLitGain : 1.f), px, w, h, yaw, sat,
                                     lit ? 1.f : 4.f);
    float centre[3] = {0, 0, 0}, far = 0;
    if (lo[0] <= hi[0]) {
        centre[0] = (lo[0] + hi[0]) / 2, centre[2] = (lo[2] + hi[2]) / 2;
        // (y: where the player stands - the way out's height: a sphere centred 300 m above gm_flatgrass's floor (y 0, the floor at
        // -312) put the picture's horizon 11 degrees up and curved, checked in game)
        centre[1] = eye_y + 1.5f;
        for (int k = 0; k < 3; k++) far = std::max(far, std::max(std::fabs(lo[k] - centre[k]), std::fabs(hi[k] - centre[k])));
    }
    if (skj["center"].size() >= 3) vec3(skj["center"], centre);
    // (the radius: past the model's farthest point, at least 1500 m, at most 4400 - the game's sky1 is a 4505 m sphere, its far plane
    // between 5.1 and 6.1 km: a 3D skybox reaching farther - gm_construct's city, 6.8 km - is cut there)
    const float half = (float)skj["distance"].number(std::min(4400.f, std::max(1500.f, far * 1.25f))) * grow;
    ImportScene sc;
    sky_box_scene(half, centre, face, border, px, w, h, mat, sc, 16, lit);
    if (!skj["preview"].string().empty() && grow == 1) png_write(rel_to(dir, skj["preview"].string()), px.data(), w, h);
    InteriorTextures st;
    st.max_side = 0, st.budget_mb = 0, st.exact_images = {0};
    if (skj.has("bc7")) st.bc7 = skj["bc7"].b;
    st.out_dir = out_dir;
    float night_ei = 0;
    if (lit && nj.type == Json::Obj) {  // (the night picture: the lit material's glow - its EmissionColorMap; by day the lit picture is on top)
        SkyCube nc;
        if (!sky_cube_load(nj, dir, nc, log, err)) { err = "night: " + err; return false; }
        std::vector<uint8_t> npx;
        uint32_t nw = 0, nh = 0;
        const float nhead = sky_atlas(nc, face, border, (float)nj["exposure"].number(1), npx, nw, nh, (float)sky_num(nj, pj, "yaw", yaw),
                                      (float)nj["saturation"].number(1) * zsat, 4);
        GltfImage ni;
        ni.name = mat + "_night.png", ni.mime = "image/png";
        Bytes png = png_encode(npx.data(), nw, nh);
        ni.data.assign(png.begin(), png.end());
        sc.rig.images.push_back(std::move(ni));
        st.emission_image[mat] = (int)sc.rig.images.size() - 1;
        st.exact_images.insert((int)sc.rig.images.size() - 1);
        // (its light: as the Unlit / emission skies' - brightness 1 = the picture as it is on screen)
        night_ei = (float)nj["brightness"].number(1) * nhead * (pla ? 0.8f : 0.72f);
        if (!nj["preview"].string().empty()) png_write(rel_to(dir, nj["preview"].string()), npx.data(), nw, nh);
    }
    if (kind == "unlit" && pla) { err = "Arceus: material emission or lit (its Unlit, a Pokemon material, crashed the area's loading)"; return false; }
    if (kind == "unlit") st.foreign[mat] = {"ik_chara/model_ob/ob0005_00_mf/ob0005_00.trmtr", "tower_crystal_in_mat"};
    else if (kind == "emission") {  // (a lit Standard material, black, its picture as its light: Jubilife's house03_04)
        if (pla) st.foreign[mat] = {"bin/field/model/pack/objects_area00_house03.trmtr", "objects_area00_house03_04"};
        else { err = "material emission: Arceus only (Z-A: unlit)"; return false; }
        st.emissive_pic.insert(mat);
    } else if (lit)  // (a lit Standard material with a colour and a glow picture: Arceus house03_04, Z-A the hotel windows' scenery backdrop)
        st.foreign[mat] = pla ? std::pair<std::string, std::string>{"bin/field/model/pack/objects_area00_house03.trmtr", "objects_area00_house03_04"}
                              : std::pair<std::string, std::string>{"field/model/t1/t1_i/t1_i003/t1_i003.trmtr", "t1_i001_scenery01_"};
    else if (kind != "standard") { err = "material: unlit (Z-A), emission (Arceus), lit or standard"; return false; }
    // (brightness 1 = the picture as it is on screen: the Unlit colour x 0.72 - measured in game on gm_construct by day (clock), a grey
    // ramp panorama: at x1 mid greys came out 1.33x brighter (sRGB 144 -> 170, 208 -> 241) and blues paled past 1.0, at x0.5 darker
    // (144 -> 119); the game's tone curve keeps a toe, so the darkest greys stay a little darker)
    // (Arceus, emission by day in the photo studio's set, gm_flatgrass's sky (zenith 65 209 255 alone): x1 clipped it to 84 255 255,
    // x0.65 gave 53 175 215 - so 0.8)
    const float ei = lit ? night_ei : b * headroom * (kind == "unlit" && !pla ? 0.72f : pla && kind == "emission" ? 0.8f : 1.f);
    if (!za_interior_model(g, base, &sc, name, im, err, nullptr, nullptr, 64, st)) return false;
    log += im.log;
    for (auto &[path, data] : im.files) {  // (its light: EmissionIntensity - put, as a template's 0 isn't stored)
        if (path.size() < 6 || path.compare(path.size() - 6, 6, ".trmtr")) continue;
        fb::Table r = fb::Table::root({data.data(), data.size()});
        fb::Vec mats = r.vec(1);
        for (uint32_t k = 0; k < mats.count && mats.fits(4); k++)
            if (std::string(mats.table(k).string(0)) == mat) { set_float_param(data, k, "EmissionIntensity", ei); break; }
    }
    if (skj["render"].type == Json::Str)  // (research: the material's render type - "Blend" draws it with the transparent pass)
        for (auto &[path, data] : im.files)
            if (path.size() > 6 && !path.compare(path.size() - 6, 6, ".trmtr") && !trmtr_set_render(data, mat, skj["render"].string(), err)) return false;
    if ((pla && kind == "emission") || lit)
        for (auto &[path, data] : im.files) {
            if (path.size() < 6 || path.compare(path.size() - 6, 6, ".trmtr")) continue;
            fb::Table r = fb::Table::root({data.data(), data.size()});
            fb::Vec mats = r.vec(1);
            for (uint32_t k = 0; k < mats.count && mats.fits(4); k++) {
                if (std::string(mats.table(k).string(0)) != mat) continue;
                set_int_param(data, k, "CastShadow", 0);
                set_int_param(data, k, "ReceiveShadow", 0);
                set_float_param(data, k, "Roughness", 1);
                if (lit) set_float_param(data, k, "Metallic", 0);
                if (lit && skj.has("category")) set_int_param(data, k, "CategoryLabel", (int)skj["category"].number());  // (research)
                break;
            }
        }
    char ln[240];
    std::snprintf(ln, sizeof ln, "  sky box: %s, %ux%u atlas (faces %u px), radius %.0f m round %.0f %.0f %.0f, %s material, brightness %.2f"
                  " (stored / %.2f)%s\n", im.trmdl.c_str(), w, h, face, half, centre[0], centre[1], centre[2], kind.c_str(), b, headroom,
                  lit ? (night_ei > 0 ? ", lit by the game's light, the night picture glowing" : ", lit by the game's light") : "");
    log += ln;
    return true;
}

bool za_sky_models(Game &g, const Json &skj, const std::string &dir, const std::string &base, const std::string &tag, const std::string &out_dir,
                   const float lo[3], const float hi[3], float eye_y, std::vector<InteriorModel> &ims, std::string &change, std::string &log,
                   std::string &err) {
    const bool pla = g.kind() == GameKind::Arceus;
    const Json &dj = skj["day"].type == Json::Obj ? skj["day"] : skj, &nj = skj["night"];
    if (nj.type != Json::Null && nj.type != Json::Obj) { err = "\"night\": a picture of its own - {\"image\": ...} or {\"faces\": ...}"; return false; }
    const bool night = nj.type == Json::Obj;
    // (Arceus: a new area's light doesn't follow the clock - the photo studio's row and env set, or an outdoor area's set, checked in
    // game: noon = 3:00 - and its scripts can't read the clock, so a night picture there has nothing to follow: said, not guessed)
    if (pla && night && skj["change"].type != Json::Str) {
        err = "Arceus: a new area's light doesn't follow the game's clock and its scripts can't read it - a night picture can't be "
              "switched to there (\"change\": \"light\" tries the lit sky anyway, research)";
        return false;
    }
    change = skj["change"].type == Json::Str ? skj["change"].string() : night ? "script" : "none";
    ims.clear();
    if (change == "none") {  // (one picture, as it is all day and night)
        const std::string kind = skj["material"].type == Json::Str ? skj["material"].string() : pla ? "emission" : "unlit";
        ims.emplace_back();
        return sky_sphere(g, skj, dj, Json(), kind, dir, base, tag + "_sky", "lz_sky", out_dir, lo, hi, eye_y, 1, ims.back(), log, err);
    }
    if (change == "light") {  // (one sphere lit by the game's light: dimmer as the light goes, the night picture glowing through)
        ims.emplace_back();
        return sky_sphere(g, skj, dj, nj, "lit", dir, base, tag + "_sky", "lz_sky", out_dir, lo, hi, eye_y, 1, ims.back(), log, err);
    }
    if (change == "script") {  // (Z-A: two skies as they are - the day's in the map, the night's just inside it made at night by the room's script)
        if (pla) { err = "change \"script\": Z-A only (Arceus scripts can't read the clock) - \"light\" there"; return false; }
        const std::string kind = skj["material"].type == Json::Str ? skj["material"].string() : "unlit";
        // (no night picture: the day's, dimmed - "night_dim", 0.3 - so one picture doesn't glare at night)
        Json dim;
        if (!night) {
            dim.type = Json::Obj;
            for (auto &[k, v] : dj.obj) if (k != "night" && k != "brightness") dim.obj.emplace_back(k, v);
            Json bj;
            bj.type = Json::Num, bj.num = sky_num(dj, skj, "brightness", 1) * skj["night_dim"].number(0.3);
            dim.obj.emplace_back("brightness", bj);
        }
        ims.resize(2);
        if (!sky_sphere(g, skj, dj, Json(), kind, dir, base, tag + "_sky", "lz_sky", out_dir, lo, hi, eye_y, 1, ims[0], log, err)) return false;
        log += night ? "  (night)\n" : "  (night: the day picture dimmed)\n";
        return sky_sphere(g, skj, night ? nj : dim, Json(), kind, dir, base, tag + "_skyn", "lz_skyn", out_dir, lo, hi, eye_y, 0.99f, ims[1], log, err);
    }
    err = "change: \"none\" (one picture all day), \"light\" (lit by the game's light, the night picture glowing) or \"script\" (Z-A: "
          "day and night pictures swapped by the clock)";
    return false;
}

bool za_room_build(Game &g, const Json &room, const std::string &dir, std::string &log, std::string &err) {
    InteriorSpec sp;
    sp.map = room["map"].string();
    if (sp.map.empty()) { err = "the room has no \"map\" (its name: a mod-unique prefix, e.g. t1_lzroom)"; return false; }
    // ---- the model
    const std::string base = room.has("base") ? room["base"].string() : "field/model/t1/t1_i/t1_i003/t1_i003.trmdl";
    std::string tag = room.has("tag") ? room["tag"].string() : sp.map.substr(sp.map.find('_') + 1);
    if (!room.has("model") || room["model"].string().empty()) { err = "the room has no \"model\" (a .glb / .gltf, or a .trmdl)"; return false; }
    // ---- water: glTF materials named "water" / "water_<kind>" (or listed in "water": {"materials": {name: kind}}) are the game's
    // own water - a model of their own with its Water materials, and the surface on the water collision layer (za_water_kind)
    const Json &wj = room["water"];
    auto water_kind_of = [&](const std::string &mat, std::string &kind) {
        if (wj["materials"].has(mat)) { kind = wj["materials"][mat].string(); return true; }
        if (!water_material(mat, kind)) return false;
        if (kind.empty() && wj["kind"].type == Json::Str) kind = wj["kind"].string();
        return true;
    };
    std::vector<ColTri> wtris;            // (the water's collision: the surfaces' triangles)
    std::vector<std::string> wsurf;       // (their surfaces)
    auto add_water_tris = [&](const ImportPrim &p, const std::string &surface) {
        uint16_t mi = (uint16_t)(std::find(wsurf.begin(), wsurf.end(), surface) - wsurf.begin());
        if (mi == wsurf.size()) wsurf.push_back(surface);
        for (size_t i = 0; i + 2 < p.idx.size(); i += 3) {
            ColTri t;
            for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) t.p[j][k] = p.pos[3 * p.idx[i + j] + k];
            t.mat = mi;
            wtris.push_back(t);
        }
    };
    ImportScene model_sc, water_sc;
    const std::string model_file = room["model"].string();
    const bool model_glb = !(model_file.size() > 6 && model_file.compare(model_file.size() - 6, 6, ".trmdl") == 0);
    std::vector<std::string> water_kinds;  // (per water prim)
    if (model_glb) {
        if (!load_fbx_or_import(rel_to(dir, model_file), model_sc, err)) { err = "the model: " + err; return false; }
        std::vector<ImportPrim> rest;
        for (ImportPrim &p : model_sc.prims) {
            std::string kind;
            if (water_kind_of(p.material, kind)) water_kinds.push_back(kind), water_sc.prims.push_back(std::move(p));
            else rest.push_back(std::move(p));
        }
        model_sc.prims = std::move(rest);
    }
    float model_lo[3] = {1e30f, 1e30f, 1e30f}, model_hi[3] = {-1e30f, -1e30f, -1e30f};  // (the model's bounds: where a sky box goes)
    for (const ImportScene *s2 : {&model_sc, &water_sc})
        for (const ImportPrim &p : s2->prims)
            for (size_t v = 0; v + 2 < p.pos.size(); v += 3)
                for (int k = 0; k < 3; k++) model_lo[k] = std::min(model_lo[k], p.pos[v + k]), model_hi[k] = std::max(model_hi[k], p.pos[v + k]);
    // ---- a big map: its triangles in tiles ("tiles": 64 or {"size": 64, "meshes": true}), each tile a model of its own (the game leaves
    // out what's off screen by each model's bounds); "cull": {"<mesh name prefix>": metres} - models of those meshes aren't drawn past it
    const Json &tlj = room["tiles"];
    const float tile_size = (float)(tlj.type == Json::Obj ? tlj["size"].number(0) : tlj.number(0));
    bool grouped = false;
    std::vector<std::pair<std::string, float>> cull_prefix;
    for (auto &[k, v] : room["cull"].obj) cull_prefix.emplace_back(k, (float)v.number(0));
    if (model_glb && tile_size > 0) {
        size_t n = split_tiles(model_sc, tile_size, tlj.type == Json::Obj && tlj["meshes"].b);
        char ln[128];
        std::snprintf(ln, sizeof ln, "tiles: %.0f m, %zu tiles, %zu pieces\n", tile_size, n, model_sc.prims.size());
        log += ln;
        grouped = true;
    }
    // ---- the game's limits a big map has to fit (Z-A, measured in game: testout/interiors2/19-gmallbudget)
    // - GPU buffer handles: every loaded model's materials and parts (a mesh's run of one material) take slots of a fixed pool of
    //   32,768 (f_7001811e80: when its free list is empty the game aborts - nndiagAbort right after nvnBufferMap). Fitted to three builds
    //   (Harvest Hollow before / after atlases, gm_gmall_2: 8,500 / 7,000 / 24,200 slots): ~5.6 a model material, ~4.65 a mesh part
    //   (every level of detail's mesh counts), ~3.3 an instancer - rounded up below.
    //   The game holds ~900 before a map loads; its characters, effects and UI take more (Hotel Z's lobby: 2,650 in all). gm_gmall_2
    //   with an instancer per prop model (3,058) and 64 m tiles had ~7,000 model materials = ~80,000 slots: the abort while loading.
    //   Harvest Hollow (397 models, 735 model materials): 9,400 slots.
    // - the game heap (4.25 GB on the recomp at 1080p, ~2.3 GB free when a map loads): the models' vertices and textures.
    // A map is fitted to "budget": {"slots": 24000} (its own share; the rest is the game's): models with fewer than "min_copies"
    // copies are baked into the map's tiles (instances below), and every model's materials are merged into atlases ("atlas").
    const Json &bj = room["budget"];
    const double kMatSlots = 6, kPartSlots = 5, kInstSlots = 3.5, slot_budget = bj["slots"].number(24000);
    const bool atlas_on = room.has("atlas") ? (room["atlas"].type == Json::Obj || room["atlas"].b) : room["bake"].type != Json::Obj;
    std::map<std::string, int> alpha_of_mat;  // (material -> its alpha mode: opaque and cut-out materials merge apart)
    auto parts_of = [&](const std::set<std::string> &mats) {  // (a model's parts: its materials, or its atlases' kinds)
        if (!atlas_on) return mats.size();
        bool k[2] = {false, false};
        for (const std::string &m : mats) k[alpha_of_mat.count(m) && alpha_of_mat[m] ? 1 : 0] = true;
        return (size_t)k[0] + (size_t)k[1];
    };
    // ---- repeated models ("instances": {"models": <glb: a mesh per model, in its own space>, "placements": <json>, "tile": 128,
    // "fade_scale": 1, "min_copies": 0, "bake_tile": 32}): placements {"instances": [{"model": <mesh name>, "m": [16 floats,
    // column-major, the map's frame], "fade": metres}]} - each model (per drawing distance) a model of its own, placed by the game's
    // instancing ("ins" objects with .trins files, a tile's copies each), and a culling setting per distance: farther copies aren't
    // drawn. Models with few copies are baked into the map instead (below).
    struct InstSet { std::vector<std::array<float, 16>> m; float radius = 0; };
    std::map<std::string, InstSet> inst;          // (key "<band>_<model>" -> its copies)
    std::map<std::string, float> band_dist;       // (band -> metres)
    size_t lod_models = 0;                        // (lower levels of detail given)
    const Json &ij = room["instances"];
    // (each model's copies in one instancer by default - the game culls every copy by itself; "tile" > 0 groups them per tile of that
    // size instead; at most kInsMaxCopies each)
    const float ins_tile = (float)ij["tile"].number(0);
    auto ins_objects = [&](const InstSet &st) {  // (the instancers a set of copies becomes: per tile, halved to kInsMaxCopies)
        std::map<std::pair<int, int>, size_t> by;
        for (const auto &m : st.m)
            by[ins_tile > 0 ? std::make_pair((int)std::floor(m[12] / ins_tile), (int)std::floor(m[14] / ins_tile)) : std::make_pair(0, 0)]++;
        std::function<size_t(size_t)> leaves = [&](size_t n) { return n <= kInsMaxCopies ? (size_t)1 : leaves(n / 2) + leaves(n - n / 2); };
        size_t r = 0;
        for (auto &[k, n] : by) r += leaves(n);
        return r;
    };
    if (model_glb) {  // (the map's own model parts, as tiled: per mesh, its materials)
        std::map<std::string, std::set<std::string>> mm;
        for (const ImportPrim &p : model_sc.prims) mm[lod_key(p.mesh)].insert(p.material);
        for (auto &ml : model_sc.rig.material_light) alpha_of_mat[ml.name] = ml.alpha;
        size_t parts = 0;
        for (auto &[k, s] : mm) parts += parts_of(s);
        char ln[160];
        std::snprintf(ln, sizeof ln, "budget: the map's own model: %zu models, %zu parts%s (~%.0f GPU buffer slots of %.0f)\n", mm.size(), parts,
                      atlas_on ? " after atlases" : "", parts * (kMatSlots + kPartSlots), slot_budget);
        log += ln;
    }
    if (ij.type == Json::Obj && model_glb) {
        ImportScene ps;
        if (!load_import(rel_to(dir, ij["models"].string()), ps, err)) { err = "instances: " + err; return false; }
        Json pj;
        Bytes jb;
        if (!read_file(rel_to(dir, ij["placements"].string()), jb) || !Json::parse(std::string(jb.begin(), jb.end()), pj, err)) {
            err = "instances: the placements file: " + err;
            return false;
        }
        std::map<std::string, std::vector<size_t>> prims_of;
        std::map<std::string, float> radius_of;
        for (size_t i = 0; i < ps.prims.size(); i++) {
            prims_of[ps.prims[i].mesh].push_back(i);
            if (ps.prims[i].mesh.find("#lod") != std::string::npos) continue;  // (the radius: the most detailed mesh's)
            float &r = radius_of[ps.prims[i].mesh];
            for (size_t v = 0; v + 2 < ps.prims[i].pos.size(); v += 3)
                r = std::max(r, std::sqrt(ps.prims[i].pos[v] * ps.prims[i].pos[v] + ps.prims[i].pos[v + 1] * ps.prims[i].pos[v + 1] + ps.prims[i].pos[v + 2] * ps.prims[i].pos[v + 2]));
        }
        const float fscale = (float)ij["fade_scale"].number(1);
        const Json &list = pj["instances"];
        size_t missing = 0;
        std::map<std::string, float> fade_of;  // (key -> its copies' drawing distance, metres; 0 = always)
        for (size_t i = 0; i < list.size(); i++) {
            const Json &e = list[i];
            const std::string mdl = e["model"].string();
            if (!prims_of.count(mdl) || e["m"].size() != 16) { missing++; continue; }
            float fade = (float)e["fade"].number(0) * fscale;
            std::string band = fade > 0 ? "f" + std::to_string((int)std::lround(fade)) : "fall";
            std::string key = band + "_" + mdl;
            fade_of[key] = fade > 0 ? (float)std::lround(fade) : 0;
            InstSet &st = inst[key];
            std::array<float, 16> m;
            for (int k = 0; k < 16; k++) m[(size_t)k] = (float)e["m"][(size_t)k].number();
            float sc = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
            st.radius = std::max(st.radius, radius_of[mdl] * sc);
            st.m.push_back(m);
        }
        model_sc.rig.images.insert(model_sc.rig.images.end(), ps.rig.images.begin(), ps.rig.images.end());  // (their pictures: indices moved)
        {
            const int off = (int)(model_sc.rig.images.size() - ps.rig.images.size());
            for (auto &[mn, im] : ps.rig.material_image)
                if (!std::any_of(model_sc.rig.material_image.begin(), model_sc.rig.material_image.end(), [&](auto &x) { return x.first == mn; }))
                    model_sc.rig.material_image.emplace_back(mn, im < 0 ? im : im + off);
            for (auto &ml : ps.rig.material_light)
                if (!std::any_of(model_sc.rig.material_light.begin(), model_sc.rig.material_light.end(), [&](auto &x) { return x.name == ml.name; }))
                    model_sc.rig.material_light.push_back(ml), alpha_of_mat[ml.name] = ml.alpha;
        }
        // ---- which models are baked: those with fewer copies than min_copies (all drawing distances together). "min_copies" 0
        // (the default) = 2, raised until the map's parts fit the budget. A baked copy is the model's most detailed mesh, moved into
        // place, in a model per drawing distance band and bake_tile square ("<band>_bk_x<i>z<j>": each culled at its band's
        // distance + the square's half diagonal + the copy's radius, rounded up to 25 / 50 / 75 / 100 / 150 / 200 / 300 m, farther =
        // always drawn) - few models where there were thousands of instancers, one draw per material per square.
        const float bake_tile = (float)ij["bake_tile"].number(32);
        std::map<std::string, size_t> copies_of;  // (model -> copies, all bands)
        std::map<std::string, std::set<std::string>> mats_of;  // (model -> its materials, LODs too)
        for (auto &[key, st] : inst) copies_of[key.substr(key.find('_') + 1)] += st.m.size();
        for (auto &[mesh, ids] : prims_of)
            for (size_t pi : ids) mats_of[lod_key(mesh)].insert(ps.prims[pi].material);
        std::map<std::string, size_t> mesh_parts_of;  // (model -> its parts over all its levels of detail)
        {
            std::map<std::string, std::set<std::string>> per_mesh;
            for (auto &[mesh, ids] : prims_of)
                for (size_t pi : ids) per_mesh[mesh].insert(ps.prims[pi].material);
            for (auto &[mesh, st] : per_mesh) mesh_parts_of[lod_key(mesh)] += parts_of(st);
        }
        auto bake_band = [&](float fade, float radius) -> int {  // (metres; 0 = always drawn)
            if (fade <= 0) return 0;
            float x = fade + 0.7072f * bake_tile + radius;
            for (int b : {25, 50, 75, 100, 150, 200, 300})
                if (x <= (float)b) return b;
            return 0;
        };
        auto bake_square = [&](const std::array<float, 16> &m) { return std::make_pair((int)std::floor(m[12] / bake_tile), (int)std::floor(m[14] / bake_tile)); };
        size_t world_parts = 0;
        {
            std::map<std::string, std::set<std::string>> mm;
            for (const ImportPrim &p : model_sc.prims) mm[lod_key(p.mesh)].insert(p.material);
            for (auto &[k, s] : mm) world_parts += parts_of(s);
        }
        struct Est { size_t parts = 0, mparts = 0, objects = 0, baked_models = 0, baked_copies = 0, inst_models = 0; double slots = 0; };
        auto estimate = [&](size_t T) {
            Est e;
            std::map<std::tuple<int, int, int>, std::set<std::string>> bk;  // ((band, square) -> materials)
            for (auto &[key, st] : inst) {
                const std::string mdl = key.substr(key.find('_') + 1);
                if (copies_of[mdl] >= T) {
                    size_t o = ins_objects(st);
                    e.objects += o, e.parts += o * parts_of(mats_of[mdl]), e.mparts += o * mesh_parts_of[mdl], e.inst_models++;
                    continue;
                }
                for (const auto &m : st.m) {
                    float sc = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
                    auto sq = bake_square(m);
                    auto &s = bk[{bake_band(fade_of[key], radius_of[mdl] * sc), sq.first, sq.second}];
                    for (size_t pi : prims_of[mdl]) s.insert(ps.prims[pi].material);
                }
                e.baked_copies += st.m.size();
            }
            for (auto &[k, s] : bk) e.parts += parts_of(s), e.mparts += parts_of(s);
            e.baked_models = bk.size();
            e.parts += world_parts, e.mparts += world_parts;
            e.slots = kMatSlots * (double)e.parts + kPartSlots * (double)e.mparts + kInstSlots * (double)e.objects;
            return e;
        };
        const size_t min_given = (size_t)ij["min_copies"].number(0);
        size_t T = min_given ? min_given : 2, most = 1;
        for (auto &[m, n] : copies_of) most = std::max(most, n);
        Est est = estimate(T);
        if (!min_given)
            while (est.slots > slot_budget) {  // (the next fewest copies a model still instanced has: those baked too)
                size_t n = 0;
                for (auto &[m, c] : copies_of) if (c >= T && (!n || c < n)) n = c;
                if (!n) break;
                T = n + 1, est = estimate(T);
            }
        // the baking
        size_t baked_models = 0;
        {
            std::map<std::pair<std::string, std::string>, size_t> prim_at;  // ((mesh, material) -> its prim in model_sc)
            auto num = [](int v) { return v < 0 ? "m" + std::to_string(-v) : std::to_string(v); };
            std::set<std::string> gone;
            for (auto &[key, st] : inst) {
                const std::string mdl = key.substr(key.find('_') + 1);
                if (copies_of[mdl] >= T) continue;
                gone.insert(key);
                for (const auto &m : st.m) {
                    float sc = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
                    const int b = bake_band(fade_of[key], radius_of[mdl] * sc);
                    const auto sq = bake_square(m);
                    const std::string band = b ? "f" + std::to_string(b) : "fall";
                    if (b) band_dist[band] = (float)b;
                    const std::string mesh = band + "_bk_x" + num(sq.first) + "z" + num(sq.second);
                    // (normals by the cofactor matrix: right for any scale; a mirrored copy's triangles turned back)
                    const float a = m[0], bb = m[4], c = m[8], d = m[1], e = m[5], f = m[9], gg = m[2], h = m[6], i = m[10];
                    const float cof[9] = {e * i - f * h, -(d * i - f * gg), d * h - e * gg, -(bb * i - c * h), a * i - c * gg, -(a * h - bb * gg),
                                          bb * f - c * e, -(a * f - c * d), a * e - bb * d};
                    const bool mirror = a * cof[0] + bb * cof[1] + c * cof[2] < 0;
                    for (size_t pi : prims_of[mdl]) {
                        const ImportPrim &p = ps.prims[pi];
                        auto it = prim_at.find({mesh, p.material});
                        if (it == prim_at.end()) {
                            ImportPrim q;
                            q.mesh = mesh, q.material = p.material;
                            model_sc.prims.push_back(std::move(q));
                            it = prim_at.emplace(std::make_pair(mesh, p.material), model_sc.prims.size() - 1).first;
                        }
                        ImportPrim &q = model_sc.prims[it->second];
                        const size_t nv = p.verts(), base_v = q.verts();
                        // (the attributes: what one copy has the merged prim needs for all - filled for those without)
                        auto pad = [&](std::vector<float> &dst, const std::vector<float> &src, int n, size_t before, std::initializer_list<float> dflt) {
                            if (src.empty() && dst.empty()) return;
                            if (dst.size() < before * (size_t)n)
                                for (size_t k = dst.size() / (size_t)n; k < before; k++) dst.insert(dst.end(), dflt);
                        };
                        pad(q.nrm, p.nrm, 3, base_v, {0, 1, 0}), pad(q.uv0, p.uv0, 2, base_v, {0, 0}), pad(q.uv1, p.uv1, 2, base_v, {0, 0});
                        pad(q.col, p.col, 4, base_v, {1, 1, 1, 1});
                        for (size_t v = 0; v < nv; v++) {
                            const float x = p.pos[3 * v], y = p.pos[3 * v + 1], z = p.pos[3 * v + 2];
                            q.pos.insert(q.pos.end(), {m[0] * x + m[4] * y + m[8] * z + m[12], m[1] * x + m[5] * y + m[9] * z + m[13],
                                                       m[2] * x + m[6] * y + m[10] * z + m[14]});
                            if (p.nrm.size() >= 3 * nv) {
                                const float nx = p.nrm[3 * v], ny = p.nrm[3 * v + 1], nz = p.nrm[3 * v + 2];
                                float o[3] = {cof[0] * nx + cof[1] * ny + cof[2] * nz, cof[3] * nx + cof[4] * ny + cof[5] * nz, cof[6] * nx + cof[7] * ny + cof[8] * nz};
                                float l = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
                                if (l < 1e-20f) l = 1;
                                q.nrm.insert(q.nrm.end(), {o[0] / l, o[1] / l, o[2] / l});
                            } else if (!q.nrm.empty()) q.nrm.insert(q.nrm.end(), {0, 1, 0});
                            if (p.uv0.size() >= 2 * nv) q.uv0.insert(q.uv0.end(), {p.uv0[2 * v], p.uv0[2 * v + 1]});
                            else if (!q.uv0.empty()) q.uv0.insert(q.uv0.end(), {0, 0});
                            if (p.uv1.size() >= 2 * nv) q.uv1.insert(q.uv1.end(), {p.uv1[2 * v], p.uv1[2 * v + 1]});
                            else if (!q.uv1.empty()) q.uv1.insert(q.uv1.end(), {0, 0});
                            if (p.col.size() >= 4 * nv) q.col.insert(q.col.end(), p.col.begin() + (long)(4 * v), p.col.begin() + (long)(4 * v + 4));
                            else if (!q.col.empty()) q.col.insert(q.col.end(), {1, 1, 1, 1});
                        }
                        for (size_t t = 0; t + 2 < p.idx.size(); t += 3) {
                            const uint32_t i0 = (uint32_t)base_v + p.idx[t], i1 = (uint32_t)base_v + p.idx[t + 1], i2 = (uint32_t)base_v + p.idx[t + 2];
                            if (mirror) q.idx.insert(q.idx.end(), {i0, i2, i1});
                            else q.idx.insert(q.idx.end(), {i0, i1, i2});
                        }
                    }
                }
            }
            for (const std::string &k : gone) inst.erase(k);
            std::set<std::string> meshes;
            for (auto &[k, at] : prim_at) meshes.insert(k.first);
            baked_models = meshes.size();
        }
        for (auto &[key, st] : inst)  // (the instanced models' bands)
            if (fade_of[key] > 0) band_dist[key.substr(0, key.find('_'))] = fade_of[key];
        for (auto &[key, st] : inst) {  // (the models: copies of their meshes' prims, named by key - and their levels of detail, "<mesh>#lod<k>")
            const std::string mdl = key.substr(key.find('_') + 1);
            for (int k = 0; k < 8; k++) {
                auto it = prims_of.find(k ? mdl + "#lod" + std::to_string(k) : mdl);
                if (it == prims_of.end()) { if (k) break; continue; }
                for (size_t pi : it->second) {
                    ImportPrim q = ps.prims[pi];
                    q.mesh = k ? key + "#lod" + std::to_string(k) : key;
                    model_sc.prims.push_back(std::move(q));
                }
                if (k) lod_models++;
            }
        }
        size_t copies = 0;
        for (auto &[k, st] : inst) copies += st.m.size();
        char ln[400];
        std::snprintf(ln, sizeof ln, "instances: %zu models (%zu with their drawing distance), %zu copies, %zu distances%s\n", copies_of.size(), inst.size(),
                      copies, band_dist.size(), missing ? (" (" + std::to_string(missing) + " placements of unknown models left out)").c_str() : "");
        log += ln;
        std::snprintf(ln, sizeof ln, "  baked into the map: models with fewer than %zu copies%s - %zu copies of %zu models, in %zu models (%.0f m squares)\n", T,
                      min_given ? "" : " (as many as the budget needs)", est.baked_copies, (size_t)std::count_if(copies_of.begin(), copies_of.end(), [&](auto &x) { return x.second < T; }), baked_models, bake_tile);
        log += ln;
        std::snprintf(ln, sizeof ln, "budget: ~%zu model materials, %zu mesh parts, %zu instancers = ~%.0f GPU buffer slots (budget %.0f of the game's 32768)\n",
                      est.parts, est.mparts, est.objects, est.slots, slot_budget);
        log += ln;
        grouped = true;
    }
    // ---- atlases (mapatlas.h): every model's materials merged into one per kind (opaque / cut-out) over atlas pictures - "atlas":
    // false keeps them (the default for a baked room); {"cell": 256 (0: the largest that fits the texture budget), "max": 2048,
    // "growth": 8}. Their pictures keep their size in the model (InteriorTextures::exact_images) and take their share of the budget.
    std::set<int> atlas_images;
    int atlas_mb = 0;
    if (grouped && atlas_on && model_glb) {
        const Json &aj = room["atlas"];
        AtlasOptions ao;
        ao.max_side = (uint32_t)aj["max"].number(2048), ao.max_growth = (float)aj["growth"].number(8);
        auto group_of = [](const std::string &mesh) { return lod_key(mesh); };
        // (the texture budget: a big map's 768 MB unless the room says - gm_gmall_2's 256 px atlas cells: ~420 MB, the game heap
        // still had ~1.2 GB free; its pictures left as they are counted at 256 px)
        const double budget = room["textures"]["budget_mb"].number(768);
        uint32_t cell = (uint32_t)aj["cell"].number(0);
        AtlasPlan pl;
        auto mb = [&](uint32_t c) { return (double)pl.cells * c * c * 4 / 3 / (1024.0 * 1024.0); };  // (BC7: a byte a pixel, + mips)
        if (cell) ao.cell = cell, pl = atlas_plan(model_sc, group_of, ao);
        else
            for (cell = 256;; cell /= 2) {
                ao.cell = cell, pl = atlas_plan(model_sc, group_of, ao);
                if (cell <= 32 || mb(cell) <= budget - (double)pl.kept * 256 * 256 * 4 / 3 / (1024.0 * 1024.0)) break;
            }
        AtlasStats ast;
        if (!atlas_scene(model_sc, group_of, ao, ast, err)) return false;
        for (size_t i = 0; i < model_sc.rig.images.size(); i++)
            if (model_sc.rig.images[i].name.rfind("lzat", 0) == 0) atlas_images.insert((int)i);
        atlas_mb = (int)std::lround(mb(cell));
        char ln[300];
        std::snprintf(ln, sizeof ln, "atlases: %zu model materials merged into %zu (%u px cells, ~%d MB), %zu left as they are; triangles %zu -> %zu (cut at whole UVs)\n",
                      ast.merged, ast.atlases, cell, atlas_mb, ast.kept, ast.tris_in, ast.tris_out);
        log += ln;
    }
    if (grouped && model_glb) {  // ---- what the map will take of the game's pools (the parts as the models will have them)
        std::map<std::string, std::set<std::string>> mm;
        size_t verts = 0, tris = 0;
        std::map<std::string, std::set<std::pair<std::string, std::string>>> mp;  // (per model: its meshes' parts, every level of detail's)
        for (const ImportPrim &p : model_sc.prims)
            mm[lod_key(p.mesh)].insert(p.material), mp[lod_key(p.mesh)].insert({p.mesh, p.material}), verts += p.verts(), tris += p.idx.size() / 3;
        size_t parts = 0, mparts = 0, objects = 0;
        for (auto &[k, s] : mm) {
            auto it = inst.find(k);
            size_t o = it == inst.end() ? 1 : ins_objects(it->second);
            parts += s.size() * o, mparts += mp[k].size() * o;
            if (it != inst.end()) objects += o;
        }
        const double slots = kMatSlots * (double)parts + kPartSlots * (double)mparts + kInstSlots * (double)objects;
        char ln[400];
        std::snprintf(ln, sizeof ln, "pools: %zu models, %zu model materials, %zu mesh parts, %zu instancers = ~%.0f GPU buffer slots (budget %.0f; "
                      "the game's pool: 32768); %zu vertices, %zu triangles\n", mm.size(), parts, mparts, objects, slots, slot_budget, verts, tris);
        log += ln;
        if (slots > slot_budget)
            log += "WARNING: the map needs more GPU buffer slots than its budget - the game aborts loading it when its pool (32768) runs out. "
                   "Merge more (\"atlas\"), bake more (\"instances\": {\"min_copies\": ...}), use bigger tiles, or leave props out.\n";
    }
    // (a tiled / instanced map's models in a folder of their own: field/lzmdl/<the base's folders>/<map>/ - the game's "Field" LOD
    // setting (^field/model/, 50 / 100 / 150 m) would otherwise win over the map's own LOD distances; "model_dir" sets another)
    std::string model_dir;
    if (room["model_dir"].type == Json::Str) model_dir = room["model_dir"].string();
    else if (grouped && base.rfind("field/model/", 0) == 0) {
        std::string d = path_dir(base);
        d = d.substr(0, d.size() - 1);
        model_dir = "field/lzmdl/" + d.substr(12, d.rfind('/') + 1 - 12) + sp.map + "/";
    }
    if (!model_dir.empty() && model_dir.back() != '/') model_dir += '/';
    // ---- collision boxes ([{min, max}] here or in a file)
    Json cj;
    const Json *col = &room["collision"];
    if (room["collision"].type == Json::Str) {
        Bytes jb;
        if (!read_file(rel_to(dir, room["collision"].string()), jb) || !Json::parse(std::string(jb.begin(), jb.end()), cj, err)) {
            err = "the collision file: " + err;
            return false;
        }
        col = &cj;
    }
    for (size_t i = 0; i < col->size(); i++) {
        float lo[3], hi[3];
        if (!vec3((*col)[i]["min"], lo) || !vec3((*col)[i]["max"], hi)) { err = "a collision box needs min and max"; return false; }
        sp.boxes.push_back({lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]});
    }
    // ---- a mesh collision of its own ("collision_mesh": a .glb / .gltf / .obj, its triangles made into a Havok .trcol beside
    // the model, formats/havokcol.h) - on top of any boxes. glTF materials named as surfaces (attr_shiba...) give theirs.
    if (room["collision_mesh"].type == Json::Str) {
        ImportScene cs;
        if (!load_import(rel_to(dir, room["collision_mesh"].string()), cs, err)) { err = "collision_mesh: " + err; return false; }
        std::vector<std::string> mats = {room["collision_surface"].type == Json::Str ? room["collision_surface"].string() : "attr_dairiseki"};
        std::vector<ColTri> tris;
        size_t nw = wtris.size();
        for (const ImportPrim &p : cs.prims) {
            std::string kind;
            if (p.material.rfind("attr_mizu", 0) == 0) { add_water_tris(p, p.material); continue; }  // (water surfaces: the water layer)
            if (water_kind_of(p.material, kind)) {
                WaterKind wk;
                if (!za_water_kind(g, kind, wk, err)) { err = "collision_mesh: " + err; return false; }
                add_water_tris(p, wj["surface"].type == Json::Str ? wj["surface"].string() : wk.surface);
                continue;
            }
            uint16_t mi = 0;
            if (p.material.rfind("attr", 0) == 0) {
                auto it = std::find(mats.begin(), mats.end(), p.material);
                mi = (uint16_t)(it - mats.begin());
                if (it == mats.end()) mats.push_back(p.material);
            }
            for (size_t i = 0; i + 2 < p.idx.size(); i += 3) {
                ColTri t;
                for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) t.p[j][k] = p.pos[3 * p.idx[i + j] + k];
                t.mat = mi;
                tris.push_back(t);
            }
        }
        HkCol hc;
        Bytes tpl, file;
        if (!hkcol_build(tris, mats, true, hc, err) || !hkcol_template(g, tpl, err) || !hkcol_write(hc, tpl, file, err)) {
            err = "collision_mesh: " + err;
            return false;
        }
        const std::string cpath = "field/model/t1/t1_i/t1_i003/t1_i003_" + tag + "_col.trcol";
        g.names().add(cpath), g.refresh_names();
        if (!g.put_mod_file(cpath, cpath, file, err)) return false;
        sp.mesh_col = cpath;
        log += "  mesh collision " + cpath + ": " + std::to_string(tris.size()) + " triangles" +
               (wtris.size() > nw ? " (+ " + std::to_string(wtris.size() - nw) + " water surface triangles)" : std::string()) + "\n";
    }
    // ---- doors: the way out (where the player arrives), more doors, props, sky
    if (!door_of(room["exit"], sp.exit, err)) { err = "exit: " + err; return false; }
    for (size_t i = 0; i < room["doors"].size(); i++) {
        InteriorDoor d;
        if (!door_of(room["doors"][i], d, err)) return false;
        d.entrance = room["doors"][i].has("entrance") ? room["doors"][i]["entrance"].b : false;
        sp.doors.push_back(d);
    }
    for (size_t i = 0; i < room["props"].size(); i++) {
        const Json &pj = room["props"][i];
        InteriorProp p;
        p.model = pj["model"].string();
        if (p.model.empty() || !vec3(pj["pos"], p.pos)) { err = "a prop needs model and pos"; return false; }
        p.yaw = (float)pj["yaw"].number(), p.scale = (float)pj["scale"].number(1), p.solid = pj["solid"].b;
        Model md;  // (pos = where its bottom's middle stands: the games' props are often modelled where they stood in their map)
        if (!load_model(g, p.model, md, err)) { err = p.model + ": " + err; return false; }
        float c = std::cos(p.yaw * 3.14159265f / 180.f), s = std::sin(p.yaw * 3.14159265f / 180.f);
        if (!pj["origin"].b) {
            float mx = (md.lo[0] + md.hi[0]) / 2 * p.scale, my = md.lo[1] * p.scale, mz = (md.lo[2] + md.hi[2]) / 2 * p.scale;
            float want[3] = {p.pos[0], p.pos[1], p.pos[2]};
            p.pos[0] = want[0] - (mx * c + mz * s), p.pos[1] = want[1] - my, p.pos[2] = want[2] - (-mx * s + mz * c);
        }
        if (p.solid) {  // (its bounds turned by yaw, as an axis box: the four corners' extent)
            float lo[3] = {1e9f, md.lo[1] * p.scale + p.pos[1], 1e9f}, hi[3] = {-1e9f, md.hi[1] * p.scale + p.pos[1], -1e9f};
            for (float x : {md.lo[0], md.hi[0]})
                for (float z : {md.lo[2], md.hi[2]}) {
                    float wx = p.pos[0] + p.scale * (x * c + z * s), wz = p.pos[2] + p.scale * (-x * s + z * c);
                    lo[0] = std::min(lo[0], wx), hi[0] = std::max(hi[0], wx), lo[2] = std::min(lo[2], wz), hi[2] = std::max(hi[2], wz);
                }
            sp.boxes.push_back({lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]});
        }
        sp.props.push_back(p);
    }
    // ---- the model (after the props: a bake's shadows include them)
    Bytes room_probe;
    std::vector<std::string> more_models;  // (the model's other parts: a file with more materials than one model takes)
    {
        std::string m = model_file;
        if (!model_glb) sp.model = m;
        else {
            BakeSettings bs;
            std::vector<BakeOccluder> occ;
            bool bk = room["bake"].type == Json::Obj;
            if (bk) {
                if (!bake_settings_from_json(room["bake"], bs, err)) { err = "bake: " + err; return false; }
                for (const InteriorProp &p : sp.props) {  // (the props in the room, placed)
                    Model md;
                    std::string e2;
                    if (!load_model(g, p.model, md, e2)) continue;
                    BakeOccluder o;
                    float c = std::cos(p.yaw * 3.14159265f / 180.f), sn = std::sin(p.yaw * 3.14159265f / 180.f);
                    for (size_t v = 0; v + 2 < md.pos.size(); v += 3) {
                        float x = md.pos[v] * p.scale, y = md.pos[v + 1] * p.scale, z = md.pos[v + 2] * p.scale;
                        o.pos.insert(o.pos.end(), {p.pos[0] + x * c + z * sn, p.pos[1] + y, p.pos[2] - x * sn + z * c});
                    }
                    o.idx = md.idx;
                    occ.push_back(std::move(o));
                }
            }
            InteriorModel im;
            InteriorTextures tx;  // ("textures": {"max": 1024, "budget_mb": 512, "bc7": true})
            const Json &tj = room["textures"];
            tx.max_side = (uint32_t)tj["max"].number(tx.max_side), tx.budget_mb = (int)tj["budget_mb"].number(tx.budget_mb);
            if (tj.has("bc7")) tx.bc7 = tj["bc7"].b;
            tx.group_by_mesh = grouped;
            tx.out_dir = model_dir;
            tx.exact_images = atlas_images;
            if (atlas_images.size()) tx.budget_mb = std::max(32, (int)tj["budget_mb"].number(768) - atlas_mb);
            if (room.has("distance_dither")) tx.distance_dither = room["distance_dither"].b ? 1 : 0;
            if (!za_interior_model(g, base, &model_sc, tag, im, err, bk ? &bs : nullptr, bk ? &occ : nullptr,
                                   (int)room["model_materials"].number(64), tx)) { err = "the model: " + err; return false; }
            for (auto &[path, data] : im.files)
                if (!g.put_mod_file(base, path, data, err)) { err = path + ": " + err; return false; }
            if (im.groups.empty()) {
                sp.model = im.trmdl;
                more_models = im.more_trmdl;
                sp.extra_models.insert(sp.extra_models.end(), im.more_trmdl.begin(), im.more_trmdl.end());
            } else {  // (a model per tile / repeated model: tiles placed at the origin, repeated ones by instancing)
                const std::string mdir = path_dir(base);
                std::map<std::string, std::vector<std::string>> inst_models;
                for (auto &[key, trmdl] : im.groups) {
                    if (inst.count(key)) { inst_models[key].push_back(trmdl); continue; }
                    if (sp.model.empty()) sp.model = trmdl;
                    else sp.extra_models.push_back(trmdl), more_models.push_back(trmdl);
                }
                if (sp.model.empty()) sp.model = im.trmdl;
                // instancers: each model's copies in tiles of ins_tile metres (a .trins each)
                size_t nfile = 0, ins_split = 0;
                for (auto &[key, st] : inst) {
                    std::map<std::pair<int, int>, std::vector<size_t>> by;
                    for (size_t i = 0; i < st.m.size(); i++)
                        by[ins_tile > 0 ? std::make_pair((int)std::floor(st.m[i][12] / ins_tile), (int)std::floor(st.m[i][14] / ins_tile))
                                        : std::make_pair(0, 0)].push_back(i);
                    // At most 1024 copies an instancer: the game's instanced vertex shaders read the copies' 64-byte matrices from a
                    // constant buffer (cb9), and a constant buffer is 64 KB - copy 1024 and up read past it (the recomp: its last row
                    // again; the Switch: zeros). Harvest Hollow's 2,430 corn plants in one instancer: huge stretched dark-brown sheets
                    // over the cornfield and the sky. A bigger set is cut in halves across its longer side until each part fits.
                    std::vector<std::vector<size_t>> parts;
                    for (auto &[tk, ids] : by) {
                        std::vector<std::vector<size_t>> todo = {ids};
                        while (!todo.empty()) {
                            std::vector<size_t> v = std::move(todo.back());
                            todo.pop_back();
                            if (v.size() <= kInsMaxCopies) { parts.push_back(std::move(v)); continue; }
                            float lo2[2] = {1e30f, 1e30f}, hi2[2] = {-1e30f, -1e30f};
                            for (size_t i : v)
                                for (int c = 0; c < 2; c++) lo2[c] = std::min(lo2[c], st.m[i][(size_t)(12 + 2 * c)]), hi2[c] = std::max(hi2[c], st.m[i][(size_t)(12 + 2 * c)]);
                            const size_t ax = hi2[1] - lo2[1] > hi2[0] - lo2[0] ? 14 : 12;
                            std::sort(v.begin(), v.end(), [&](size_t a, size_t b) { return st.m[a][ax] < st.m[b][ax]; });
                            std::vector<size_t> h(v.begin() + (long)(v.size() / 2), v.end());
                            v.resize(v.size() / 2);
                            todo.push_back(std::move(v)), todo.push_back(std::move(h));
                        }
                    }
                    if (parts.size() > by.size()) ins_split += parts.size() - by.size();
                    for (const std::vector<size_t> &ids : parts) {
                        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
                        Bytes mats(ids.size() * 64);
                        for (size_t j = 0; j < ids.size(); j++) {
                            const auto &m = st.m[ids[j]];
                            std::memcpy(mats.data() + j * 64, m.data(), 64);
                            for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], m[(size_t)(12 + c)]), hi[c] = std::max(hi[c], m[(size_t)(12 + c)]);
                        }
                        InteriorInstancer in;
                        float r2 = 0;
                        for (int c = 0; c < 3; c++) in.center[c] = (lo[c] + hi[c]) / 2, r2 += (hi[c] - lo[c]) * (hi[c] - lo[c]) / 4;
                        in.radius = std::sqrt(r2) + st.radius;
                        fb::NodeP r = fb::node(), mt = fb::node();
                        mt->bytes(0, mats.data(), mats.size(), 4);
                        r->string(0, "SrtInstanceBuffer").u32(1, 1).u32(2, (uint32_t)ids.size()).table(4, mt);
                        Bytes file = fb::build(*r);
                        for (const std::string &trmdl : inst_models[key]) {  // (a model split by its materials: each placed the same)
                            char nm[48];
                            std::snprintf(nm, sizeof nm, "ins_%zu", nfile++);
                            in.name = sp.map + "_" + nm;
                            in.model = trmdl;
                            in.trins = "world/ik_scene/field/area/" + sp.map + "_/" + in.name + ".trins";
                            for (size_t f = 0; f < 3 && f < ij["component_distances"].size(); f++)
                                in.lod[f] = (float)ij["component_distances"][f].number(0);
                            g.names().add(in.trins);
                            if (!g.put_mod_file(in.trins, in.trins, file, err)) return false;
                            sp.instancers.push_back(in);
                        }
                    }
                }
                // drawing distances: per band of the repeated models, and the file's own mesh prefixes ("cull")
                std::string stem = base.substr(mdir.size());
                stem = stem.substr(0, stem.rfind('.'));
                std::string odir = model_dir.empty() ? mdir : model_dir;
                const std::string pre = "^" + odir + stem + "_" + tag + "_";
                for (auto &[band, d] : band_dist) sp.culls.emplace_back(pre + band + "_.*", d);
                if (lod_models) {  // (levels of detail: switched at fractions of each band's distance - "lod": [0.25, 0.5, 0.75])
                    std::array<float, 3> fr = {0.25f, 0.5f, 0.75f};
                    for (size_t k = 0; k < 3 && k < ij["lod"].size(); k++) fr[k] = (float)ij["lod"][k].number(fr[k]);
                    for (auto &[band, d] : band_dist) sp.lods.emplace_back(pre + band + "_.*", std::array<float, 3>{d * fr[0], d * fr[1], d * fr[2]});
                }
                for (auto &[p, d] : cull_prefix) if (d > 0) sp.culls.emplace_back(pre + p + ".*", d);
                char ln[160];
                std::snprintf(ln, sizeof ln, "  %zu models: %zu placed whole, %zu instancers\n", im.groups.size(), more_models.size() + 1, sp.instancers.size());
                log += ln;
                if (ins_split) {
                    std::snprintf(ln, sizeof ln, "  (%zu more instancers: no instancer holds over %zu copies)\n", ins_split, kInsMaxCopies);
                    log += ln;
                }
            }
            room_probe = im.probe;
            log += "model " + im.trmdl + " (" + std::to_string(im.files.size()) + " files)\n" + im.log;
            if (!im.pictures.empty()) {  // (the bake's pictures beside the room file: <map>_bake/)
                std::string pd = rel_to(dir, sp.map + "_bake");
                std::error_code ec;
                std::filesystem::create_directories(pd, ec);
                for (auto &[n, f] : im.pictures) write_file(pd + "/" + n, f.data(), f.size());
                log += "  bake pictures: " + pd + "/\n";
            }
        }
    }
    if (!water_sc.prims.empty()) {  // ---- the water's model (water_model: over t1_blue_water - Water materials, vertex colours)
        WaterOptions wo = water_options(wj);
        // (the surface's collision from the model's water - unless the collision mesh has its water surface already)
        const bool collide = (!wj.has("collision") || wj["collision"].b) && wtris.empty();
        if (collide)
            for (size_t i = 0; i < water_sc.prims.size(); i++) {
                WaterKind wk;
                if (!za_water_kind(g, water_kinds[i], wk, err)) { err = "water (" + water_sc.prims[i].material + "): " + err; return false; }
                add_water_tris(water_sc.prims[i], wo.surface.empty() ? wk.surface : wo.surface);
            }
        InteriorModel wm;
        if (!water_model(g, water_sc, water_kinds, wo, tag + "w", wm, err)) { err = "the water: " + err; return false; }
        for (auto &[path, data] : wm.files)
            if (!g.put_mod_file(wm.trmdl, path, data, err)) { err = path + ": " + err; return false; }
        sp.water_model = wm.trmdl;
        log += wm.log;
    }
    if (!wtris.empty() && (!wj.has("wall") || wj["wall"].b)) {  // ---- a wall along the water's edge (its outline: edges of one
        // triangle), from wall_depth under the surface to wall_height over it, both faces - as the game's own ponds stop the player
        // at the water line (a player put in the water walks on its bottom: Z-A has no swimming)
        const float down = (float)wj["wall_depth"].number(1.0), up = (float)wj["wall_height"].number(3.0);
        std::map<std::array<int64_t, 6>, int> edges;
        std::map<std::array<int64_t, 6>, std::pair<std::array<float, 3>, std::array<float, 3>>> pts;
        auto q = [](const float *v) { return std::array<int64_t, 3>{std::llround(v[0] * 512), std::llround(v[1] * 512), std::llround(v[2] * 512)}; };
        for (const ColTri &t : wtris)
            for (int e = 0; e < 3; e++) {
                auto a = q(t.p[e]), b = q(t.p[(e + 1) % 3]);
                if (b < a) std::swap(a, b);
                std::array<int64_t, 6> k = {a[0], a[1], a[2], b[0], b[1], b[2]};
                if (!edges[k]++) pts[k] = {{t.p[e][0], t.p[e][1], t.p[e][2]}, {t.p[(e + 1) % 3][0], t.p[(e + 1) % 3][1], t.p[(e + 1) % 3][2]}};
            }
        std::vector<ColTri> wall;
        for (auto &[k, n] : edges) {
            if (n != 1) continue;
            auto &[a, b] = pts[k];
            float c[4][3] = {{a[0], a[1] - down, a[2]}, {b[0], b[1] - down, b[2]}, {b[0], b[1] + up, b[2]}, {a[0], a[1] + up, a[2]}};
            for (int side = 0; side < 2; side++)
                for (int tr = 0; tr < 2; tr++) {
                    ColTri t;
                    int ids[2][3] = {{0, 1, 2}, {0, 2, 3}};
                    for (int j = 0; j < 3; j++) std::memcpy(t.p[side ? 2 - j : j], c[ids[tr][j]], 12);
                    t.mat = 0;
                    wall.push_back(t);
                }
        }
        HkCol hc;
        Bytes tpl, file;
        if (!wall.empty()) {
            if (!hkcol_build(wall, {"attr_dairiseki"}, true, hc, err) || !hkcol_template(g, tpl, err) || !hkcol_write(hc, tpl, file, err)) {
                err = "water wall: " + err;
                return false;
            }
            const std::string cpath = "field/model/t1/t1_i/t1_i003/t1_i003_" + tag + "_water_wall_col.trcol";
            g.names().add(cpath), g.refresh_names();
            if (!g.put_mod_file(cpath, cpath, file, err)) return false;
            sp.water_wall_col = cpath;
            log += "  water's edge wall " + cpath + ": " + std::to_string(wall.size() / 4) + " edges\n";
        }
    }
    if (!wtris.empty()) {  // ---- the water's collision: the surfaces on layer 2 (attr_mizu_*)
        HkCol hc;
        Bytes tpl, file;
        if (!hkcol_build(wtris, wsurf, true, hc, err) || !hkcol_template(g, tpl, err) || !hkcol_write(hc, tpl, file, err)) {
            err = "water collision: " + err;
            return false;
        }
        const std::string cpath = "field/model/t1/t1_i/t1_i003/t1_i003_" + tag + "_water_col.trcol";
        g.names().add(cpath), g.refresh_names();
        if (!g.put_mod_file(cpath, cpath, file, err)) return false;
        sp.water_col = cpath;
        log += "  water collision " + cpath + ": " + std::to_string(wtris.size()) + " triangles (";
        for (size_t i = 0; i < wsurf.size(); i++) log += (i ? ", " : "") + wsurf[i];
        log += ")\n";
    }
    // ---- a sky of its own ("skybox": formats/skybox.h - six faces or a panorama on a box round the map, an unlit material): the
    // game's sky model left out then (it would only be behind the box)
    const Json &skj = room["skybox"];
    std::string sky_change, sky_template;
    if (skj.type == Json::Obj) {
        std::vector<InteriorModel> ims;
        std::string slog;
        const float eye_y = room["exit"]["pos"].size() >= 3 ? (float)room["exit"]["pos"][1].number() : 0.f;
        if (!za_sky_models(g, skj, dir, base, tag, mt_dir_of(sp.map), model_lo, model_hi, eye_y, ims, sky_change, slog, err)) { err = "skybox: " + err; return false; }
        log += slog;
        for (size_t i = 0; i < ims.size(); i++) {
            for (auto &[path, data] : ims[i].files)
                if (!g.put_mod_file(base, path, data, err)) { err = path + ": " + err; return false; }
            if (i == 0) { sp.extra_models.push_back(ims[i].trmdl); continue; }
            // (the night sky of a "script" sky: not in the map - an object template of its own (a copy of a Lumiose fountain's,
            // its model only) the room's script makes as a prop at night (Legends Lua world.prop: CreateObjectTemplate), inside the
            // day's sphere. A scene object of the map can't be hidden from a script: the framework's FObj_* don't find it)
            SceneTree t;
            if (!read_scene(g, kSkyTemplate, t, err)) return false;
            if (t.entries.empty()) { err = std::string(kSkyTemplate) + ": no object"; return false; }
            SceneNode &o = t.entries[0];
            const std::string tn = sp.map + "_skyn";
            nested_set_string(o.data, 0, tn);
            o.id = fnv1a64("lz_skyn_" + sp.map);
            o.kids.erase(std::remove_if(o.kids.begin(), o.kids.end(), [](const SceneNode &k) { return k.type != "trinity_ModelComponent"; }), o.kids.end());
            if (o.kids.size() != 1 || !nested_set_string(o.kids[0].data, 0, ims[i].trmdl) || !nested_set_string(o.kids[0].data, 1, tn + "_ModelComponentT")) {
                err = std::string(kSkyTemplate) + ": its model can't be set";
                return false;
            }
            o.kids[0].id = fnv1a64("lz_skyn_model_" + sp.map);
            t.name = tn;
            sky_template = "world/ik_obj_template/lz/" + tn;
            const std::string tp = sky_template + "_/" + tn + "_0.trsot";
            g.names().add(tp), g.refresh_names();
            if (!g.put_mod_file(kSkyTemplate, tp, t.write(), err)) { err = tp + ": " + err; return false; }
            log += "  night sky: object template " + tp + " (made at night by lua/lz_sky_" + sp.map + ".lua)\n";
        }
        if (skj["game_sky"].b) sp.extra_models.push_back("field/model/env/sky/sky1/sky1.trmdl");
    } else if (room["sky"].b) sp.extra_models.push_back("field/model/env/sky/sky1/sky1.trmdl");
    const Json &nvj = room["navmesh"];
    bool nav_auto = (nvj.type == Json::Str && nvj.string() == "auto") || (nvj.type == Json::Obj && nvj["auto"].b);
    if (nav_auto) {  // ("auto": generated from the collision - boxes, solid props, a mesh - cut around walls and obstacles, formats/navgen.h)
        NavGenInput ni;
        NavAgent ag;
        ag.radius = (float)nvj["radius"].number(ag.radius), ag.height = (float)nvj["height"].number(ag.height);
        ag.climb = (float)nvj["climb"].number(ag.climb), ag.slope = (float)nvj["slope"].number(ag.slope), ag.cell = (float)nvj["cell"].number(0);
        ag.max_edge = (float)nvj["edge"].number(ag.max_edge);
        for (const auto &bx : sp.boxes) navgen_box(bx, ni.tris);
        if (nvj["mesh"].type == Json::Str && !navgen_load(rel_to(dir, nvj["mesh"].string()), 1.f, ni.tris, err)) { err = "navmesh mesh: " + err; return false; }
        // seeds: where people come in and stand - only the floor reached from them is kept (not box tops, the sky's roof...)
        auto seed = [&](const float p[3]) { ni.seeds.push_back({p[0], p[1], p[2]}); };
        for (size_t i = 0; i < nvj["seeds"].size(); i++) { float p[3]; if (vec3(nvj["seeds"][i], p)) seed(p); }
        if (ni.seeds.empty()) {
            float yaw = sp.exit.yaw * 3.14159265f / 180.f, p[3] = {sp.exit.pos[0] + 2 * std::sin(yaw), sp.exit.pos[1], sp.exit.pos[2] + 2 * std::cos(yaw)};
            seed(p);  // (the player arrives 2 m in front of the way out)
            for (size_t i = 0; i < room["npcs"].size(); i++) if (vec3(room["npcs"][i]["pos"], p)) seed(p);
            for (size_t i = 0; i < room["pokemon"].size(); i++) if (vec3(room["pokemon"][i]["pos"], p)) seed(p);
        }
        if (nvj["clip"].type == Json::Obj && vec3(nvj["clip"]["min"], ni.lo) && vec3(nvj["clip"]["max"], ni.hi)) ni.clip = true;
        HkNavMesh nm;
        std::string nlog, e2;
        if (!navgen_build(ni, ag, true, nm, nlog, err)) {  // (the seeds may sit inside a radius of a wall: then everything)
            ni.seeds.clear(), nlog.clear();
            if (!navgen_build(ni, ag, true, nm, nlog, e2)) { err = "navmesh: " + err; return false; }
            nlog += "  (no seed on the walkable area: every part kept)\n";
        }
        if (!navgen_file(g, std::move(nm), sp.navmesh_file, err)) { err = "navmesh: " + err; return false; }
        sp.navmesh = true;
        log += "  " + nlog;
        if (nvj["obj"].type == Json::Str) {  // (an OBJ of it to look at)
            HkNavFile back;
            if (hknav_read(sp.navmesh_file, back, e2)) navgen_obj(back.meshes[0], rel_to(dir, nvj["obj"].string()));
        }
    } else if (nvj.type == Json::Obj) {  // ({"min": [x, z], "max": [x, z], "y": floor})
        const Json &nj = room["navmesh"];
        sp.navmesh = nj["min"].size() >= 2 && nj["max"].size() >= 2;
        for (int k = 0; k < 2 && sp.navmesh; k++) sp.navmesh_lo[k] = (float)nj["min"][(size_t)k].number(), sp.navmesh_hi[k] = (float)nj["max"][(size_t)k].number();
        sp.navmesh_y = (float)nj["y"].number();
    } else if (room["navmesh"].b && !sp.boxes.empty()) {  // (true: the floor - the widest box with its top lowest - 0.8 m in from its walls)
        size_t best = 0;
        float area = -1;
        for (size_t i = 0; i < sp.boxes.size(); i++) {
            const auto &bx = sp.boxes[i];
            float a = (bx[3] - bx[0]) * (bx[5] - bx[2]);
            if (bx[4] <= sp.boxes[best][4] + 0.01f && a > area) area = a, best = i;
        }
        const auto &f = sp.boxes[best];
        float lo[2] = {f[0], f[2]}, hi[2] = {f[3], f[5]};
        for (const auto &bx : sp.boxes) {  // (walls: boxes standing on the floor along its edges pull the edge in)
            if (&bx == &f || bx[1] > f[4] + 0.05f || bx[4] < f[4] + 1.5f) continue;
            float w = bx[3] - bx[0], d = bx[5] - bx[2];
            if (d > (hi[1] - lo[1]) * 0.6f && w < 1.5f) { if (bx[3] < (lo[0] + hi[0]) / 2) lo[0] = std::max(lo[0], bx[3]); else hi[0] = std::min(hi[0], bx[0]); }
            if (w > (hi[0] - lo[0]) * 0.6f && d < 1.5f) { if (bx[5] < (lo[1] + hi[1]) / 2) lo[1] = std::max(lo[1], bx[5]); else hi[1] = std::min(hi[1], bx[2]); }
        }
        sp.navmesh = true;
        sp.navmesh_lo[0] = lo[0] + 0.8f, sp.navmesh_lo[1] = lo[1] + 0.8f, sp.navmesh_hi[0] = hi[0] - 0.8f, sp.navmesh_hi[1] = hi[1] - 0.8f;
        sp.navmesh_y = f[4];
    }
    sp.imap = room.has("imap") ? room["imap"].string() : (room["npcs"].size() ? "t1_i003" : "");  // (people: Quasartico's by default)
    for (size_t i = 0; i < room["pokemon"].size(); i++) {
        const Json &pj = room["pokemon"][i];
        InteriorPokemon p;
        if (!vec3(pj["pos"], p.pos)) { err = "a Pokemon spawner needs pos"; return false; }
        p.yaw = (float)pj["yaw"].number(), p.species = pj["species"].integer(25), p.form = pj["form"].integer(0);
        p.min_level = pj["level"].integer(5), p.max_level = pj["max_level"].integer(p.min_level), p.count = pj["count"].integer(1);
        sp.pokemon.push_back(p);
    }
    for (size_t i = 0; i < room["items"].size(); i++) {
        const Json &ij = room["items"][i];
        InteriorItem it;
        if (!vec3(ij["pos"], it.pos)) { err = "an item needs pos"; return false; }
        it.yaw = (float)ij["yaw"].number(), it.item = ij["item"].integer(1);
        sp.items.push_back(it);
    }
    for (size_t i = 0; i < room["npcs"].size(); i++) {
        const Json &nj = room["npcs"][i];
        InteriorNpc n;
        if (!vec3(nj["pos"], n.pos)) { err = "a person needs pos"; return false; }
        n.yaw = (float)nj["yaw"].number();
        if (nj.has("look")) n.look = nj["look"].string();
        for (size_t k = 0; k < nj["lines"].size(); k++) n.lines.push_back(nj["lines"][k].string());
        if (nj["say"].type == Json::Str) n.lines.push_back(nj["say"].string());
        sp.npcs.push_back(n);
    }
    // ---- settings (the row: a copy of t1_i003's - a room - unless it says otherwise)
    std::vector<std::pair<std::string, std::string>> kv = {{"fastTravelFlagId", ""}};
    std::string copy = "t1_i003";
    const Json &st = room["settings"];
    for (const auto &[k, v] : st.obj) {
        std::string val = v.type == Json::Str ? v.str : v.type == Json::Bool ? (v.b ? "1" : "0") : v.type == Json::Num ? std::to_string(v.num) : "";
        if (v.type == Json::Num && v.num == (double)(long long)v.num) val = std::to_string((long long)v.num);
        if (k == "copy") copy = val;
        else kv.push_back({k, val});
    }
    // (an outdoor map - on the clock, at night or "outdoor" - lights by the sky alone, as Lumiose (t1) does: lightFile_p2 "" unless it
    // says otherwise - a copied room row's own (env_t1_i003) left on put an interior's light over it: on the clock its water reflected
    // that room, near black and white; at night (Blighthouse) the room's grey probe, its people's lights and its fog intensity 0 made
    // the night "full-bright" with no fog)
    const std::string time_of_day = st["time"].type == Json::Str ? st["time"].string() : "";
    const Json &od = st["outdoor"];
    const bool outdoor_map = time_of_day == "clock" || time_of_day == "night" || (od.type == Json::Num && od.num != 0) || (od.type == Json::Bool && od.b) ||
                             (od.type == Json::Str && (od.str == "1" || od.str == "true" || od.str == "yes"));
    if (outdoor_map && !st.has("light") && !room["light"].has("p2")) kv.push_back({"light", "none"});
    if (!st.has("start")) {  // (its default start: where the way out puts the player)
        char b[96];
        float h = sp.exit.yaw * 3.14159265f / 180.f;
        std::snprintf(b, sizeof b, "%.3f,%.3f,%.3f,%.1f", sp.exit.pos[0] + sp.exit.exit_point[2] * std::sin(h), sp.exit.pos[1],
                      sp.exit.pos[2] + sp.exit.exit_point[2] * std::cos(h), sp.exit.yaw);
        kv.push_back({"start", b});
    }
    // ---- its own light (the copied row's light files, edited: brightness, tint, any value) - light/env/<name>/<name>.trlgt
    const Json &lj = room["light"];
    // (the room's atmosphere - fog, the sky's look, any light value: "atmosphere" - goes into its second light file, which the
    // game lays over the time of day's light (lightFile_p2): the light files' own Fog / Sky values, as Lumiose's light has them)
    std::vector<LightPut> atmo;
    bool atmo_done = false;
    if (!za_atmosphere_puts(room, atmo, err)) return false;
    {  // (a picture sky: the box stands in the game's fog like the map - the master light's, Lumiose's haze (FogIntensity 0.8 past
        // ~700-900 m), left it mostly fog colour (Harvest Hollow, checked in game). "fog": "auto" (default) turns the game's fog off when
        // the room has none of its own - as a GMod map without env_fog_controller has none -, "keep" keeps it, "off" always off)
        const Json &skj0 = room["skybox"];
        const std::string sf = skj0["fog"].type == Json::Str ? skj0["fog"].string() : "auto";
        const bool own_fog = room["atmosphere"].has("fog") || room["fog"].type == Json::Obj;
        if (skj0.type == Json::Obj && (sf == "off" || (sf == "auto" && !own_fog))) {
            atmo.push_back({"Fog", "Fog", "FogIntensity", {0}}), atmo.push_back({"Fog", "Fog", "HeightFogIntensity", {0}});
            log += "  sky: the game's fog off (the room has none of its own; skybox \"fog\": \"keep\" keeps it)\n";
        }
    }
    // (which file: 1, the time of day's set (lightFile_p1 - "" = the game's clock, master.trlgt), which the game lays over its
    // master light, or 2, the room's own on top of that)
    // A weather kept for good ("atmosphere": {"weather": "mist" | "cloudy" | "rain" | "storm" | "clear_sunny" | "rainbow"}): the game's
    // offset for it baked into a copy of the time of day's light (the master light on the clock) - lightFile_p1 - every hour keeps it
    const std::string atmo_weather = room["atmosphere"]["weather"].string();
    const bool atmo_night = room["atmosphere"]["night"].type == Json::Obj || (room["atmosphere"]["night"].type == Json::Bool && room["atmosphere"]["night"].b);
    const int atmo_slot = (int)room["atmosphere"]["slot"].number(atmo_weather.empty() && !atmo_night && !room["atmosphere"].has("lights") ? 2 : 1);
    if (!atmo_weather.empty() && atmo_slot != 1) { err = "atmosphere: a weather goes into the time of day's light (slot 1)"; return false; }
    // (an outdoor map on the game's clock - "time": "clock" - keeps its empty lightFile_p1: light files of its own made from
    // env_interior_24h for the bake's probe turned its sky black (gm_construct, checked in game); its people take the clock's light)
    bool clock = st["time"].type == Json::Str && st["time"].string() == "clock";
    if (clock && lj.type != Json::Obj && !room_probe.empty()) log += "  (an outdoor map on the clock: the bake's probe left out, the sky kept)\n";
    // (the time of day's light set: "night" = env_t1_tower_bousou2 (Lumiose by night), "interior" / none = env_interior_24h - its
    // SkyVisible / SkyEnable 0 is what turned an outdoor map's sky black under it -, any other a set's name)
    auto time_set = [](const std::string &t) -> std::string {
        return t == "night" ? "env_t1_tower_bousou2" : t.empty() || t == "interior" || t == "clock" ? "env_interior_24h" : t;
    };
    auto light_path = [](const std::string &base) {
        return base == "master" ? std::string("light/master/master/master.trlgt") : "light/env/" + base + "/" + base + ".trlgt";
    };
    const Json &fogj = room["atmosphere"].has("fog") ? room["atmosphere"]["fog"] : room["fog"];
    // the atmosphere into a light file made from `base`: the weather's offset added (slot 1), its values put, an overcast sky tinted
    auto atmo_into = [&](Bytes &lb, const std::string &base, std::string &e) -> bool {
        if (!atmo_weather.empty()) {
            Bytes ob;
            std::string op = "light/offset/offset_" + atmo_weather + "/offset_" + atmo_weather + ".trlgt";
            if (!read_orig(g, op, ob, e)) { e = "atmosphere weather " + atmo_weather + " (mist, cloudy, rain, storm, clear_sunny, rainbow): " + e; return false; }
            if (!za_light_offset(lb, ob, e)) { e = "atmosphere weather: " + e; return false; }
            log += "  weather " + atmo_weather + " kept: " + op + " added into " + light_path(base) + "'s copy\n";
        }
        if (!za_light_put(lb, atmo, e)) { e = "atmosphere: " + e; return false; }
        std::vector<LightPoint> pts;  // ("lights": real-time point lights of the light file - people near a lamp lit by it)
        const Json &lsj = room["atmosphere"]["lights"];
        for (size_t i = 0; i < lsj.size(); i++) {
            const Json &l = lsj[i];
            LightPoint lp;
            lp.name = l["name"].type == Json::Str ? l["name"].string() : "lz_point_" + std::to_string(i + 1);
            if (!vec3(l["pos"], lp.pos)) { e = "atmosphere lights: each needs pos"; return false; }
            vec3(l["color"], lp.color);
            lp.intensity = (float)l["intensity"].number(lp.intensity), lp.range = (float)l["range"].number(lp.range);
            lp.source_radius = (float)l["source_radius"].number(lp.source_radius), lp.specular = (float)l["specular"].number(lp.specular);
            if (l["flicker"].size() >= 3)
                lp.flicker_min = (float)l["flicker"][0].number(), lp.flicker_max = (float)l["flicker"][1].number(), lp.flicker_hz = (float)l["flicker"][2].number();
            pts.push_back(lp);
        }
        if (!za_light_points(lb, pts, e)) { e = "atmosphere lights: " + e; return false; }
        if (!pts.empty()) log += "  " + std::to_string(pts.size()) + " real-time point lights\n";
        if (fogj["overcast"].b && !base.empty()) {  // (an overcast sky: the time of day's sky colours turned toward the fog's, each hour
            // keeping its brightness - the haze, horizon, zenith and clouds of a misty coast, dark at night)
            std::vector<float> fc;
            if (!atmo_colour(fogj["color"], fc, 1)) fc = {0.5f, 0.5f, 0.5f, 1};
            if (!za_light_tint(lb, "Sky", {"SkyZenithColor", "SkyHorizonColor", "SkyCloudColor", "SkyCloudColorRim", "SkyFogColor", "SkySunTintColor"},
                               fc.data(), (float)fogj["sky_tint"].number(1), e, (float)fogj["sky_brightness"].number(0.45))) { e = "overcast: " + e; return false; }
            log += "  overcast: the sky's colours tinted toward the fog's\n";
        }
        return true;
    };
    if (lj.type == Json::Obj || (!room_probe.empty() && !clock)) {  // (a bake's probe needs light files of the room's own)
        for (int slot = 1; slot <= 2; slot++) {
            // (p1: the time of day's set; p2: the copied room's interior light - none on an outdoor map)
            std::string key = "p" + std::to_string(slot),
                        base = lj.has(key) ? lj[key].string() : slot == 1 ? time_set(time_of_day) : outdoor_map ? "" : "env_t1_i003";
            if (base.empty()) continue;
            Bytes lb;
            if (!read_orig(g, light_path(base), lb, err)) { err = "light " + base + ": " + err; return false; }
            float br = (float)lj["brightness"].number(1), tint[3] = {1, 1, 1};
            for (int k = 0; k < 3 && lj["tint"].size() >= 3; k++) tint[k] = (float)lj["tint"][(size_t)k].number(1);
            float bk[3] = {br, br, br}, tk[3] = {tint[0] * br, tint[1] * br, tint[2] * br};
            int n = 0;
            for (const char *p : {"Intensity", "Intensity1", "LightMapIntensity", "LightMapIntensity1", "DiffuseProbeIntensity"}) n += za_light_scale(lb, p, bk);
            for (const char *p : {"Color", "Color1", "LightMapColor", "DiffuseProbeColor"}) n += za_light_scale(lb, p, tint);
            (void)tk;
            for (const auto &[k, v] : lj["set"].obj) {  // ("group/param": value or [r, g, b(, a)]; "p1:" / "p2:" in front: that file only)
                std::string kk = k;
                if (kk.size() > 3 && kk[0] == 'p' && kk[2] == ':') { if (kk[1] - '0' != slot) continue; kk = kk.substr(3); }
                size_t sl = kk.find('/');
                std::vector<float> vals;
                if (v.type == Json::Num) vals.push_back((float)v.num);
                else for (size_t i = 0; i < v.size(); i++) vals.push_back((float)v[i].number());
                std::string e2;
                n += za_light_set(lb, sl == std::string::npos ? "*" : kk.substr(0, sl), sl == std::string::npos ? kk : kk.substr(sl + 1), vals, e2);
            }
            if (slot == atmo_slot && (!atmo.empty() || !atmo_weather.empty() || room["atmosphere"].has("lights"))) {  // (the room's weather, fog, sky, night on top)
                if (!atmo_into(lb, slot == 1 ? base : "", err)) return false;
                atmo_done = true;
            }
            std::string own = "env_" + sp.map + "_" + key;
            std::string path = "light/env/" + own + "/" + own + ".trlgt";
            if (!g.put_mod_file(path, path, lb, err)) return false;
            for (const std::string &tex : names_with(lb, ".bntx")) {  // (its probe pictures are named beside it: copied along)
                Bytes tb;
                std::string e2, from = path_dir(light_path(base)) + tex, to = "light/env/" + own + "/" + tex;
                if (tex == "probemain_diffuse.bntx" && !room_probe.empty()) tb = room_probe, e2.clear();  // (the bake's)
                else if (!read_orig(g, from, tb, e2)) continue;
                if (!g.put_mod_file(to, to, tb, err)) return false;
            }
            kv.push_back({slot == 1 ? "lightFile_p1" : "lightFile_p2", own});
            log += "  light " + path + " (from " + base + ", " + std::to_string(n) + " values changed)\n";
        }
    }
    // ---- the game's particle effects ("effects": [{"effect": "fire" | "smoke" | "steam" | "fountain" | "rain" | "mist" | "<.ptcl>", pos, yaw,
    // distance (m: drawn within), scale}])
    for (size_t i = 0; i < room["effects"].size(); i++) {
        const Json &ej = room["effects"][i];
        InteriorEffect fx;
        std::string e = ej["effect"].string();
        fx.ptcl = za_effect_preset(e).empty() ? e : za_effect_preset(e);
        if (fx.ptcl.empty() || !vec3(ej["pos"], fx.pos)) { err = "an effect needs \"effect\" (fire, smoke, steam, fountain, rain, mist or a .ptcl) and pos"; return false; }
        fx.yaw = (float)ej["yaw"].number(), fx.distance = (float)ej["distance"].number(60), fx.scale = (float)ej["scale"].number(1);
        sp.effects.push_back(fx);
    }
    if (!sp.effects.empty()) log += "  " + std::to_string(sp.effects.size()) + " particle effects\n";
    // ---- moving parts ("movers"): their own models turning round their pivot by the game's own animation (za_mover_files)
    for (size_t i = 0; i < room["movers"].size(); i++) {
        const Json &mj = room["movers"][i];
        InteriorProp p;
        if (!vec3(mj["pos"], p.pos)) { err = "a mover needs pos (its pivot)"; return false; }
        p.yaw = (float)mj["yaw"].number();
        MoverMotion mm;
        const Json &spin = mj["spin"], &swing = mj["swing"];
        const Json &mo = spin.type == Json::Obj ? spin : swing;
        if (mo.type != Json::Obj) { err = "a mover needs \"spin\": {axis, speed} or \"swing\": {axis, angle, period}"; return false; }
        mm.kind = spin.type == Json::Obj ? "spin" : "swing";
        if (mo["axis"].size() >= 3) for (int k = 0; k < 3; k++) mm.axis[k] = (float)mo["axis"][(size_t)k].number();
        mm.speed = (float)mo["speed"].number(10), mm.angle = (float)mo["angle"].number(30), mm.period = (float)mo["period"].number(4);
        mm.phase = (float)mo["phase"].number(0), mm.fps = (float)mo["fps"].number(0), mm.keys = mo["keys"].integer(0);
        std::string mfile = rel_to(dir, mj["model"].string());
        bool animate = !mj.has("animate") || mj["animate"].b;
        if (mj["model"].string().size() > 6 && mj["model"].string().rfind(".trmdl") == mj["model"].string().size() - 6) {
            // (a game model as it is - one skinned on a bone "joint" at its origin, as the boat t1_ar038b: research / tests)
            p.model = mj["model"].string();
            std::string mdir = mt_dir_of(sp.map), stem = sp.map + "_mv" + std::to_string(i + 1);
            std::vector<std::pair<std::string, Bytes>> af;
            if (!za_mover_files(g, mdir, stem, mm, af, err)) return false;
            for (auto &[path, data] : af)
                if (!g.put_mod_file(kMoverBase, path, data, err)) { err = path + ": " + err; return false; }
            if (animate) p.anim = mdir + stem + ".tracn", p.anim_name = stem, p.anim_rate = (float)mj["update_distance"].number(10);
            sp.props.push_back(p);
            log += "  mover " + std::to_string(i + 1) + ": the game's " + p.model + "\n";
            continue;
        }
        ImportScene msc;
        if (!load_fbx_or_import(mfile, msc, err)) { err = "mover " + std::to_string(i + 1) + ": " + err; return false; }
        InteriorTextures mt;
        const Json &tj = room["textures"];
        mt.max_side = (uint32_t)tj["max"].number(mt.max_side), mt.budget_mb = (int)tj["budget_mb"].number(mt.budget_mb);
        if (tj.has("bc7")) mt.bc7 = tj["bc7"].b;
        // (its own folder, outside field/model/ - as a big map's: field/lzmdl/<the base's folders>/<map>/)
        mt.out_dir = mt_dir_of(sp.map);
        for (ImportPrim &pr : msc.prims) {  // (every vertex on the base's "joint")
            size_t n = pr.verts();
            pr.joints.assign(n * 4, 0), pr.weights.assign(n * 4, 0.f);
            for (size_t v = 0; v < n; v++) pr.weights[v * 4] = 1;
            pr.skin_joints = {"joint"};
            std::string kind;
            if (pr.material.rfind("lz_beam", 0) == 0 || mj["glow"].has(pr.material))  // (a light beam: the game's light shaft material - the
                // sewers' glow, an Effect shader, or their light_blur01, a Transparent one: "beam": {"material": "effect" | "transparent"};
                // "glow": {"<material>": {color, glow, opacity}} - a lamp's glass made to shine the same way)
                mt.foreign[pr.material] = {"field/model/t3/t3_road_line/t3_road_line_g/t3_road_line_g.trmtr",
                                           mj["beam"]["material"].string() == "transparent" ? "light_blur01" : "lightshaft_glow01"};
        }
        std::string mtag = tag + "_mv" + std::to_string(i + 1);
        InteriorModel im;
        if (!za_interior_model(g, kMoverBase, &msc, mtag, im, err, nullptr, nullptr, 64, mt)) { err = "mover " + std::to_string(i + 1) + ": " + err; return false; }
        for (auto &[path, data] : im.files) {
            if (path.size() > 6 && path.compare(path.size() - 6, 6, ".trmtr") == 0) {  // (a beam's material: its colour, glow, no vertex colours)
                fb::Table r = fb::Table::root({data.data(), data.size()});
                fb::Vec mats = r.vec(1);
                for (uint32_t k = 0; k < mats.count && mats.fits(4); k++) {
                    std::string mname(mats.table(k).string(0));
                    const Json &bj = mj["glow"].has(mname) ? mj["glow"][mname] : mj["beam"];
                    if (mname.rfind("lz_beam", 0) != 0 && !mj["glow"].has(mname)) continue;
                    if (!bj.has("vertex_color") || !bj["vertex_color"].b) set_option(data, k, "EnableVertexColor", "False");
                    float em = (float)bj["glow"].number(3), col[4] = {1, 1, 1, 1};
                    for (int c = 0; c < 3 && bj["color"].size() >= 3; c++) col[c] = (float)bj["color"][(size_t)c].number(1);
                    set_param(data, k, "EmissionIntensity", &em, 1);
                    set_param(data, k, "EmissionColor", col, 4);
                    float bc[4] = {col[0], col[1], col[2], (float)bj["opacity"].number(0.6)};  // (the templates' BaseColor alpha is 0: unseen)
                    set_param(data, k, "BaseColor", bc, 4);
                    set_param(data, k, "BaseColorLayer1", bc, 4);
                    if (bj.has("depth_fade")) set_option(data, k, "EnableDepthFade", bj["depth_fade"].b ? "True" : "False");
                }
            }
            if (!g.put_mod_file(kMoverBase, path, data, err)) { err = path + ": " + err; return false; }
        }
        std::string mdir = mt.out_dir;
        {  // (the base's skeleton beside the model: the .trmdl names it)
            Bytes sk;
            std::string skp = path_dir(kMoverBase) + "t1_ar038b.trskl";
            if (!read_orig(g, skp, sk, err) || !g.put_mod_file(kMoverBase, mdir + "t1_ar038b.trskl", sk, err)) return false;
        }
        std::string stem = sp.map + "_mv" + std::to_string(i + 1);
        std::vector<std::pair<std::string, Bytes>> af;
        if (!za_mover_files(g, mdir, stem, mm, af, err)) { err = "mover " + std::to_string(i + 1) + ": " + err; return false; }
        for (auto &[path, data] : af)
            if (!g.put_mod_file(kMoverBase, path, data, err)) { err = path + ": " + err; return false; }
        if (animate) p.anim = mdir + stem + ".tracn", p.anim_name = stem, p.anim_rate = (float)mj["update_distance"].number(10);
        std::vector<std::string> models = {im.trmdl};
        models.insert(models.end(), im.more_trmdl.begin(), im.more_trmdl.end());
        for (const std::string &m : models) p.model = m, sp.props.push_back(p);
        char b[200];
        std::snprintf(b, sizeof b, "  mover %zu: %s, %s %s (%zu model%s)\n", i + 1, mj["name"].string().c_str(), mm.kind.c_str(),
                      mm.kind == "spin" ? (std::to_string(mm.speed) + " deg/s").c_str() : (std::to_string(mm.angle) + " deg / " + std::to_string(mm.period) + " s").c_str(),
                      models.size(), models.size() == 1 ? "" : "s");
        log += b;
    }
    if ((!atmo.empty() || !atmo_weather.empty() || room["atmosphere"].has("lights")) && !atmo_done) {  // (no light files of its own otherwise: one with only the atmosphere's
        // values (slot 2, laid over the time of day's light), or (slot 1) a copy of the time of day's own light with them: the clock's
        // master light, "night" env_t1_tower_bousou2, "interior" env_interior_24h, any other set (a sky turned black under a p1 made
        // from env_interior_24h: its SkyVisible / SkyEnable 0 - the night set, a small file too, keeps its sky)
        Bytes lb;
        std::string tm = time_of_day.empty() ? "clock" : time_of_day;
        std::string base = atmo_slot != 1 ? "" : tm == "clock" ? "master" : time_set(tm);
        std::string base_path = light_path(base);
        if (!base.empty() && !read_orig(g, base_path, lb, err)) { err = "atmosphere over " + base + ": " + err; return false; }
        if (!atmo_into(lb, base, err)) return false;
        std::string own = "env_" + sp.map + "_p" + std::to_string(atmo_slot), path = "light/env/" + own + "/" + own + ".trlgt";
        if (!g.put_mod_file(path, path, lb, err)) return false;
        if (!base.empty())  // (its pictures beside it)
            for (const std::string &tex : names_with(lb, ".bntx")) {
                Bytes tb;
                std::string e2;
                if (!read_orig(g, path_dir(base_path) + tex, tb, e2)) { log += "  (" + tex + ": " + e2 + ")\n"; continue; }
                if (!g.put_mod_file(path, "light/env/" + own + "/" + tex, tb, err)) return false;
                log += "  " + tex + " copied beside it\n";
            }
        kv.push_back({atmo_slot == 1 ? "lightFile_p1" : "lightFile_p2", own});
        log += "  atmosphere " + path + " (" + std::to_string(atmo.size()) + " values)\n";
    }
    if (!za_area_settings(g, sp.map, copy, kv, log, err)) { err = "settings: " + err; return false; }
    // ---- scenes
    std::vector<std::pair<std::string, Bytes>> files;
    if (!za_interior_scenes(g, sp, files, log, err)) return false;
    for (auto &[path, data] : files)
        if (!g.put_mod_file(path, path, data, err)) { err = path + ": " + err; return false; }
    // ---- its people: spawner rows (copies of the visitor's, always there) and their lines
    if (!sp.npcs.empty()) {
        NpcData &nd = npc_data();
        DbTable ntf;
        ntf.key = "Name";
        if (!nd.load(g, err) || !ntf.load(g, kNpcPlaces, err)) return false;
        NpcInfo *src = nd.by_object(kNpcObject);
        if (!src) { err = std::string(kNpcObject) + " has no spawner row"; return false; }
        NpcInfo proto = *src;
        NpcTable &t = *nd.tables[(size_t)proto.table];
        size_t slash = proto.path.rfind('/');
        std::string vec = proto.path.substr(0, slash);
        size_t idx = (size_t)std::atoi(proto.path.c_str() + slash + 1);
        for (size_t i = 0; i < sp.npcs.size(); i++) {
            std::string id = "npc_lz_" + sp.map + "_" + std::to_string(i + 1), obj = za_npc_object(sp.map, i);
            int at = -1;  // (made again: its row from an earlier build found by id)
            const fb::DVal *rows = t.doc.at(vec);
            for (size_t r = 0; rows && r < rows->items.size(); r++)
                if (t.doc.get_string(vec + "/" + std::to_string(r) + "/id") == id) at = (int)r;
            if (at < 0) {
                if (!t.doc.duplicate(vec, idx)) { err = "the person's spawner row can't be copied"; return false; }
                rows = t.doc.at(vec);
                at = (int)idx + 1;
            }
            std::string np = vec + "/" + std::to_string(at);
            t.doc.set_string(np + "/id", id);
            t.doc.set_string(np + "/assetId", sp.npcs[i].look);
            for (int c = 0; t.doc.at(np + "/appearingConditionList/" + std::to_string(c)); c++) {
                std::string cp = np + "/appearingConditionList/" + std::to_string(c);
                for (int o = 0; t.doc.at(cp + "/spawnerObjectInfoList/" + std::to_string(o)); o++)
                    t.doc.set_string(cp + "/spawnerObjectInfoList/" + std::to_string(o) + "/objectName", obj);
                for (int e = 0; t.doc.at(cp + "/element/" + std::to_string(e)); e++)  // (always: the story's first phase on)
                    for (int q = 0; t.doc.at(cp + "/element/" + std::to_string(e) + "/param/" + std::to_string(q)); q++) {
                        std::string qp = cp + "/element/" + std::to_string(e) + "/param/" + std::to_string(q);
                        if (t.doc.get_string(qp + "/condition") != "force_condition") {  // (always: as the game's own always-there people)
                            t.doc.set_string(qp + "/condition", "force_condition"), t.doc.set_scalar(qp + "/op", "0");
                            while (t.doc.at(qp + "/param/0")) t.doc.remove(qp + "/param", 0);
                        }
                    }
            }
            t.dirty = true;
            NpcInfo n = proto;
            n.id = id;
            int ei = nd.talk_entry(id, false);
            if (ei >= 0) nd.talk()->doc.remove("entries", (size_t)ei);  // (its lines made again)
            for (size_t k = 0; k < sp.npcs[i].lines.size(); k++)
                if (!nd.add_line(g, n, k ? 0 : -1, sp.npcs[i].lines[k], "ik_message/dat/English/script/npc_event.dat", err)) return false;
            // (its place in the people's transform table too, as the game's own spawners have it)
            std::string tp = ntf.copy_row(kNpcObject, obj);
            if (tp.empty()) { err = "the person's transform row"; return false; }
            const char *ax[3] = {"X", "Y", "Z"};
            for (int k = 0; k < 3; k++) {
                ntf.doc.set_scalar(tp + "/Position/" + ax[k], std::to_string(sp.npcs[i].pos[k]));
                ntf.doc.set_scalar(tp + "/Rotation/" + ax[k], k == 1 ? std::to_string(sp.npcs[i].yaw) : "0");
            }
            log += "  person " + id + " (" + sp.npcs[i].look + ", " + std::to_string(sp.npcs[i].lines.size()) + " lines)\n";
        }
        if (!nd.save(g, err) || !messages().save(g, err) || !ntf.save(g, err)) return false;
    }
    // ---- its item balls: a spawner row each (a copy of the template's, always there), its table: the item's own one-item table
    if (!sp.items.empty() && !item_ball_rows(g, sp.items, [&](size_t i) { return za_item_object(sp.map, i); }, log, err)) return false;
    // ---- wild Pokemon: a spawner row each (a copy of the sewers', its Pokemon made here: createScenePath "./"), an encounter row each
    if (!sp.pokemon.empty()) {
        DbTable sps, ect;
        if (!sps.load(g, kPokeSpawners, err) || !ect.load(g, kEncounts, err)) return false;
        for (size_t i = 0; i < sp.pokemon.size(); i++) {
            const InteriorPokemon &pk = sp.pokemon[i];
            std::string obj = za_pokemon_object(sp.map, i), eid = "ect_lz_" + sp.map + "_" + std::to_string(i + 1);
            std::string ep = ect.copy_row("ect_d01_01_z023", eid);
            if (ep.empty()) { err = "the encounter row can't be made"; return false; }
            bool ok = ect.doc.set_scalar(ep + "/devNo", std::to_string(pk.species)) && ect.doc.set_scalar(ep + "/formNo", std::to_string(pk.form)) &&
                      ect.doc.set_scalar(ep + "/minLevel", std::to_string(pk.min_level)) && ect.doc.set_scalar(ep + "/maxLevel", std::to_string(pk.max_level)) &&
                      ect.doc.set_scalar(ep + "/oyabunProbability", "0");
            std::string p = sps.copy_row("id_" + std::string(kPokeObject), "id_" + obj);
            if (!ok || p.empty()) { err = "the Pokemon spawner row can't be made"; return false; }
            std::string a = p + "/appearanceSpawnerObjectInfoList/0/";
            ok = sps.doc.set_string(a + "objectName", obj) && sps.doc.set_string(a + "createScenePath", "./") &&
                 sps.doc.set_string(a + "dungeonName", "") && sps.doc.set_scalar(a + "appearanceInfo/minCount", std::to_string(pk.count)) &&
                 sps.doc.set_scalar(a + "appearanceInfo/maxCount", std::to_string(pk.count)) &&
                 sps.doc.set_string(p + "/encountDataInfoList/0/encountDataId", eid) &&
                 sps.doc.set_scalar(p + "/encountDataInfoList/0/maxCount", std::to_string(pk.count));
            if (!ok) { err = "the Pokemon spawner row's fields"; return false; }
            log += "  wild " + obj + ": species " + std::to_string(pk.species) + " lv " + std::to_string(pk.min_level) + "-" + std::to_string(pk.max_level) + "\n";
        }
        if (!ect.save(g, err) || !sps.save(g, err)) return false;
    }
    // ---- the doors into it, in other maps' door scenes (maps.ini: where to stand outside it)
    std::string mi = g.mod().empty() ? "" : g.mod() + "/../maps.ini";
    for (size_t i = 0; i < room["entrances"].size(); i++) {
        const Json &ej = room["entrances"][i];
        InteriorDoor d;
        d.name = ej["name"].string(), d.to_map = sp.map, d.to_door = ej.has("to_door") ? ej["to_door"].string() : sp.exit.name;
        if (!vec3(ej["pos"], d.pos) || d.name.empty() || ej["scene"].string().empty()) { err = "an entrance needs scene, name, pos"; return false; }
        d.yaw = (float)ej["yaw"].number();
        d.model = ej["model"].string(), d.model_back = (float)ej["model_back"].number();
        if (ej.has("exit_point")) vec3(ej["exit_point"], d.exit_point);
        if (ej.has("open")) d.open_cmd = ej["open"].string();
        if (ej.has("close")) d.close_cmd = ej["close"].string();
        std::string scene = ej["scene"].string(), like = ej.has("copy_of") ? ej["copy_of"].string() : "";
        g.names().add(scene), g.refresh_names();
        if (like.empty()) {  // (the first door of that scene)
            SceneTree t;
            if (!read_scene(g, scene, t, err)) return false;
            for (const SceneNode &n : t.entries)
                if (n.type == "trinity_ObjectTemplate" && like.empty()) {
                    fb::Table r = fb::Table::root(fb::Buf{n.data.data(), n.data.size()});
                    std::string nm(r.string(0));
                    if (nm.rfind("mj_", 0) == 0) like = nm;
                }
            if (like.empty()) { err = scene + " has no door to copy"; return false; }
        }
        Bytes out;
        if (!za_add_door(g, scene, like, d, out, log, err) || !g.put_mod_file(scene, scene, out, err)) return false;
        std::string at = za_door_map(scene);
        if (!mi.empty() && !at.empty() && !maps_ini_set(mi, d, at, err)) return false;
    }
    // ---- item balls out in the game's own maps ("open_items": [{"item": 17, "pos": [x, y, z], "yaw": 0, "scene": <.trscn>}] - za_add_items,
    // as the CLI's itemadd: by default into Lumiose's map change gimmick scene, always loaded with the city; a scene of the item's
    // own for another map). Tagged by this map, so a build again makes the set again.
    if (room["open_items"].size()) {
        std::map<std::string, std::vector<InteriorItem>> by_scene;
        for (size_t i = 0; i < room["open_items"].size(); i++) {
            const Json &ij = room["open_items"][i];
            InteriorItem it;
            if (!vec3(ij["pos"], it.pos)) { err = "an open-world item needs pos"; return false; }
            it.yaw = (float)ij["yaw"].number(), it.item = ij["item"].integer(1);
            by_scene[ij.has("scene") ? ij["scene"].string() : std::string(kZaOpenItemScene)].push_back(it);
        }
        int k = 0;
        for (auto &[scene, items] : by_scene) {
            Bytes out;
            g.names().add(scene), g.refresh_names();
            std::string tag = sp.map + "_ow" + (k++ ? std::to_string(k) : std::string());  // (itb_lz_<map>_ow_<n>: not the room's own itb_lz_<map>_<n>)
            if (!za_add_items(g, scene, tag, items, out, log, err) || !g.put_mod_file(scene, scene, out, err)) { err = "open-world items: " + err; return false; }
            log += "  " + std::to_string(items.size()) + " open-world item ball" + (items.size() == 1 ? "" : "s") + " in " + scene + "\n";
        }
    }
    if (!mi.empty() && !sp.doors.empty()) {  // (a door here into another new map - room A <-> room B: that map's line, standing here)
        Bytes base_rows;
        std::string e2;
        read_orig(g, kAreaTable, base_rows, e2);
        std::string rows(base_rows.begin(), base_rows.end());
        for (const InteriorDoor &d : sp.doors) {
            std::string z = d.to_map;
            z.push_back('\0');
            bool game_map = rows.find(std::string(1, '\0') + z) != std::string::npos || rows.find(z) != std::string::npos;
            if (!game_map && !maps_ini_set(mi, d, sp.map, err)) return false;
        }
    }
    if (!mi.empty()) log += "maps.ini: " + mi + "\n";
    // ---- teleports ("teleports": [{"min": [x, y, z], "max": [x, y, z], "to": [x, y, z]}] - a Source map's trigger_teleport): a box the
    // player walking into is moved to "to", by the mod's script lua/lz_tp_<map>.lua (Legends Lua; checked 10 times a second)
    if (!g.mod().empty()) {
        const std::string lp = g.mod() + "/../lua/lz_tp_" + sp.map + ".lua";
        std::error_code ec;
        if (room["teleports"].size()) {
            std::string tab;
            for (size_t i = 0; i < room["teleports"].size(); i++) {
                const Json &t = room["teleports"][i];
                float lo[3], hi[3], to[3];
                if (!vec3(t["min"], lo) || !vec3(t["max"], hi) || !vec3(t["to"], to)) { err = "a teleport needs min, max and to"; return false; }
                char e[300];
                std::snprintf(e, sizeof e, "  {lo = {%.3f, %.3f, %.3f}, hi = {%.3f, %.3f, %.3f}, to = {%.3f, %.3f, %.3f}},\n", lo[0], lo[1], lo[2],
                              hi[0], hi[1], hi[2], to[0], to[1], to[2]);
                tab += e;
            }
            std::filesystem::create_directories(g.mod() + "/../lua", ec);
            std::ofstream lf(lp, std::ios::trunc);
            lf << "-- Legends Studio (room builder): " << sp.map << "'s teleports - walking into a box moves the player (a Source map's\n"
               << "-- trigger_teleport). Made again on every room build from its room file.\n"
               << "local MAP = \"" << sp.map << "\"\nlocal BOXES = {\n" << tab << "}\n"
               << "local wait = 0\n"
               << "timer.every(0.1, function()\n"
               << "  if not game.level or game.level() ~= MAP then return end\n"
               << "  if wait > 0 then wait = wait - 1 return end\n"
               << "  local p = player.pos()\n"
               << "  if not p then return end\n"
               << "  for _, b in ipairs(BOXES) do\n"
               << "    if p.x >= b.lo[1] and p.x <= b.hi[1] and p.y >= b.lo[2] - 0.5 and p.y <= b.hi[2] and p.z >= b.lo[3] and p.z <= b.hi[3] then\n"
               << "      player.teleport(b.to[1], b.to[2], b.to[3])\n"
               << "      wait = 10  -- (a second before the next: the player lands clear of the box)\n"
               << "      return\n"
               << "    end\n"
               << "  end\n"
               << "end)\n";
            log += "  " + std::to_string(room["teleports"].size()) + " teleports: " + lp + "\n";
        } else std::filesystem::remove(lp, ec);
    }
    // ---- a sky by the time of day, "change": "script" ("skybox" with a "night" picture): lua/lz_sky_<map>.lua makes the night sky (its
    // object template) as a prop while the game's IsDayTime() says night, and hides it by day - the day sky (the map's) behind it
    if (!g.mod().empty()) {
        const std::string lp = g.mod() + "/../lua/lz_sky_" + sp.map + ".lua";
        std::error_code ec;
        if (sky_change == "script" && !sky_template.empty()) {
            std::filesystem::create_directories(g.mod() + "/../lua", ec);
            std::ofstream lf(lp, std::ios::trunc);
            lf << "-- Legends Studio (room builder): " << sp.map << "'s sky by the time of day - its night picture (the object template\n"
               << "-- " << sky_template << ") made as a prop at night, inside the day sky, and hidden by day. The game's clock is\n"
               << "-- asked every 3 seconds (Commands.IsDayTime); the time changing remakes the map, and the prop with it. Made again on\n"
               << "-- every room build from its room file.\n"
               << "local MAP, TPL, NAME = \"" << sp.map << "\", \"" << sky_template << "\", \"luasky_" << sp.map << "\"\n"
               << "local OBJ = NAME .. \"_CreateObjectTemplate\"\n"
               << "local sky, shown, busy, made_at = nil, false, nil, -100\n"
               << "timer.every(3, function()\n"
               << "  if (busy and game.time() - busy < 10) or not game.level or game.level() ~= MAP then return end  -- (an answer lost: asked again)\n"
               << "  busy = game.time()\n"
               << "  game.script(\"return tostring(Commands.IsDayTime()) .. ' ' .. tostring((pcall(Commands.FObj_Get_Pos, '\" .. OBJ .. \"')))\",\n"
               << "    function(r)\n"
               << "      busy = nil\n"
               << "      if type(r) ~= \"string\" or game.level() ~= MAP then return end\n"
               << "      local day, there = r:match(\"^(%a+) (%a+)\")\n"
               << "      if day == \"false\" then\n"
               << "        if there ~= \"true\" then\n"
               << "          if game.time() - made_at > 20 then  -- (not again while one is still loading)\n"
               << "            sky = world.prop{model = TPL, name = NAME, pos = vec(0, 0, 0), yaw = 0}\n"
               << "            shown, made_at = true, game.time()\n"
               << "          end\n"
               << "        elseif not shown and sky then sky:show(true) shown = true end\n"
               << "      elseif day == \"true\" and there == \"true\" and (shown or not sky) then\n"
               << "        game.script(\"Commands.FObj_Set_Visibility('\" .. OBJ .. \"', false)\")\n"
               << "        shown = false\n"
               << "      end\n"
               << "    end)\n"
               << "end)\n";
            log += "  sky by the clock: " + lp + "\n";
        } else std::filesystem::remove(lp, ec);
    }
    // ---- its minimap: a picture from above (mods/<mod>/minimap/<map>.png) drawn over the game's minimap there by the mod's script
    if (!g.mod().empty() && !(room.has("minimap") && room["minimap"].type == Json::Bool && !room["minimap"].b)) {
        std::vector<MinimapDoor> md;
        md.push_back({sp.exit.pos[0], sp.exit.pos[2]});
        for (const InteriorDoor &d : sp.doors) md.push_back({d.pos[0], d.pos[2]});
        std::vector<uint8_t> px;
        float lo[2], hi[2];
        float cut = 2.2f;
        g.set_mod(g.mod());  // (the files just written known by path: the model is read back)
        if (!za_minimap(g, sp.model, sp.boxes, md, 512, cut, px, lo, hi, err, &more_models)) { err = "minimap: " + err; return false; }
        std::string root = g.mod() + "/..";
        std::filesystem::create_directories(root + "/minimap");
        std::filesystem::create_directories(root + "/lua");
        if (!png_write(root + "/minimap/" + sp.map + ".png", px.data(), 512, 512)) { err = "minimap: can't write the picture"; return false; }
        // (the mod's list of maps with a minimap: minimap/maps.txt "<map> lo.x lo.z hi.x hi.z", then the script made from it)
        std::vector<std::string> lines;
        {
            std::ifstream in(root + "/minimap/maps.txt");
            for (std::string ln; std::getline(in, ln);)
                if (!ln.empty() && ln.substr(0, ln.find(' ')) != sp.map) lines.push_back(ln);
        }
        char ln[200];
        std::snprintf(ln, sizeof ln, "%s %.3f %.3f %.3f %.3f", sp.map.c_str(), lo[0], lo[1], hi[0], hi[1]);
        lines.push_back(ln);
        std::ofstream mt(root + "/minimap/maps.txt", std::ios::trunc);
        for (const std::string &l : lines) mt << l << "\n";
        mt.close();
        std::string tab;
        for (const std::string &l : lines) {
            char nm[64];
            float a, b, c2, d;
            if (std::sscanf(l.c_str(), "%63s %f %f %f %f", nm, &a, &b, &c2, &d) == 5) {
                char e[200];
                std::snprintf(e, sizeof e, "  {map = \"%s\", lo = {%.3f, %.3f}, hi = {%.3f, %.3f}},\n", nm, a, b, c2, d);
                tab += e;
            }
        }
        std::ofstream lf(root + "/lua/lz_minimap.lua", std::ios::trunc);
        lf << za_minimap_lua_head << tab << za_minimap_lua_tail;
        log += "  minimap " + root + "/minimap/" + sp.map + ".png (+ lua/lz_minimap.lua)\n";
    }
    return true;
}

namespace {
// Z-A's navmesh container: [u32 n][n x {u32 name length, name, u32 size, a tagfile}] - the named tagfile's sections
struct TagSec { size_t at = 0, end = 0; };
uint32_t be32p(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
void tag_sections(const Bytes &b, size_t at, size_t end, std::map<std::string, TagSec> &out, int depth = 0) {
    while (at + 8 <= end && depth < 8) {
        uint32_t h = be32p(b.data() + at), size = h & 0x3fffffff;
        if (size < 8 || at + size > end) break;
        std::string tag((const char *)b.data() + at + 4, 4);
        if (!out.count(tag)) out[tag] = TagSec{at + 8, at + size};
        if (!(h >> 30)) tag_sections(b, at + 8, at + size, out, depth + 1);
        at += size;
    }
}
}  // namespace

bool za_navmesh_rect(Game &g, const float lo[2], const float hi[2], float y, Bytes &b, std::string &err) {
    static const char *kNav = "field/navmesh/navmesh/t1_battle1_navmesh.trnm";
    if (!read_orig(g, kNav, b, err)) return false;
    uint32_t n;
    std::memcpy(&n, b.data(), 4);
    size_t o = 4, rlc = 0, rlc_end = 0;
    for (uint32_t i = 0; i < n && o + 8 < b.size(); i++) {
        uint32_t l, sz;
        std::memcpy(&l, b.data() + o, 4);
        std::string nm((const char *)b.data() + o + 4, l);
        std::memcpy(&sz, b.data() + o + 4 + l, 4);
        if (nm == "RootLevelContainer") rlc = o + 8 + l, rlc_end = rlc + sz;
        o += 8 + l + sz;
    }
    std::map<std::string, TagSec> s;
    if (rlc) tag_sections(b, rlc, rlc_end, s);
    if (!s.count("DATA") || !s.count("ITEM")) { err = "the template navmesh has no DATA / ITEM"; return false; }
    size_t da = s["DATA"].at;
    // its items, in the order the template has them (checked against the file: a navmesh, 1 face, 29 edges, 29 vertices,
    // the cluster graph's one position, the static tree's Impl)
    std::vector<std::array<uint32_t, 3>> it;
    for (size_t p = s["ITEM"].at; p + 12 <= s["ITEM"].end; p += 12) {
        std::array<uint32_t, 3> e;
        std::memcpy(e.data(), b.data() + p, 12);
        it.push_back(e);
    }
    if (it.size() < 23 || it[12][2] != 1 || it[13][2] != 29 || it[14][2] != 29 || it[18][2] != 1) { err = "the template navmesh isn't the one expected"; return false; }
    size_t nav = da + it[3][1], verts = da + it[14][1], cpos = da + it[18][1], impl = da + it[22][1];
    auto put = [&](size_t at, float x, float yy, float z) { float f[3] = {x, yy, z}; std::memcpy(b.data() + at, f, 12); };
    float cx = (lo[0] + hi[0]) / 2, cz = (lo[1] + hi[1]) / 2, ax = (hi[0] - lo[0]) / 2, az = (hi[1] - lo[1]) / 2;
    float mn[2] = {1e9f, 1e9f}, mx[2] = {-1e9f, -1e9f};
    for (int k = 0; k < 29; k++) {  // (each vertex keeps its direction from the centre: on a superellipse |x|^6 + |z|^6 = 1, convex)
        float v[3];
        std::memcpy(v, b.data() + verts + 16 * k, 12);
        float t = std::atan2(v[2], v[0]), c = std::cos(t), sn = std::sin(t);
        float x = cx + ax * (c < 0 ? -1.f : 1.f) * std::pow(std::fabs(c), 1.f / 3.f);
        float z = cz + az * (sn < 0 ? -1.f : 1.f) * std::pow(std::fabs(sn), 1.f / 3.f);
        put(verts + 16 * k, x, y, z);
        mn[0] = std::min(mn[0], x), mn[1] = std::min(mn[1], z), mx[0] = std::max(mx[0], x), mx[1] = std::max(mx[1], z);
    }
    put(nav + 48, mn[0], y - 0.1f, mn[1]), put(nav + 64, mx[0], y + 0.1f, mx[1]);  // (the navmesh's bounds)
    put(impl + 16, mn[0], y, mn[1]), put(impl + 32, mx[0], y, mx[1]);            // (the tree's domain: its one leaf spans it)
    put(cpos, cx, y, cz);                                                          // (the cluster graph's node)
    return true;
}

bool za_minimap(Game &g, const std::string &model, const std::vector<std::array<float, 6>> &boxes, const std::vector<MinimapDoor> &doors, int size,
                float cut_y, std::vector<uint8_t> &px, float lo[2], float hi[2], std::string &err, const std::vector<std::string> *more) {
    Model md;
    if (!load_model(g, model, md, err)) return false;
    for (size_t k = 0; more && k < more->size(); k++) {  // (the model's other parts, merged)
        Model m2;
        if (!load_model(g, (*more)[k], m2, err)) return false;
        uint32_t base = (uint32_t)(md.pos.size() / 3);
        md.pos.insert(md.pos.end(), m2.pos.begin(), m2.pos.end());
        for (uint32_t i : m2.idx) md.idx.push_back(base + i);
        for (int c = 0; c < 3; c++) md.lo[c] = std::min(md.lo[c], m2.lo[c]), md.hi[c] = std::max(md.hi[c], m2.hi[c]);
    }
    return za_minimap_of(md, boxes, doors, size, cut_y, px, lo, hi);
}

bool za_minimap_of(const Model &md, const std::vector<std::array<float, 6>> &boxes, const std::vector<MinimapDoor> &doors, int size, float cut_y,
                   std::vector<uint8_t> &px, float lo[2], float hi[2]) {
    float mn[2] = {md.lo[0], md.lo[2]}, mx[2] = {md.hi[0], md.hi[2]};
    for (const auto &b : boxes)  // (the walls' outsides too, but not the floor slab's overhang beyond them)
        if (b[4] - b[1] > 1.5f) mn[0] = std::min(mn[0], b[0]), mn[1] = std::min(mn[1], b[2]), mx[0] = std::max(mx[0], b[3]), mx[1] = std::max(mx[1], b[5]);
    float c[2] = {(mn[0] + mx[0]) / 2, (mn[1] + mx[1]) / 2}, half = std::max(mx[0] - mn[0], mx[1] - mn[1]) / 2 + 1.0f;
    lo[0] = c[0] - half, lo[1] = c[1] - half, hi[0] = c[0] + half, hi[1] = c[1] + half;
    float k = size / (2 * half);
    px.assign((size_t)size * size * 4, 0);
    std::vector<float> top((size_t)size * size, -1e9f);
    auto at = [&](float x, float z, float &u, float &v) { u = (x - lo[0]) * k, v = (z - lo[1]) * k; };
    // the floor: triangles below the cut, the highest one wins (a rug over the floor), shaded by height
    for (size_t t = 0; t + 2 < md.idx.size(); t += 3) {
        float P[3][3];
        for (int i = 0; i < 3; i++)
            for (int a = 0; a < 3; a++) P[i][a] = md.pos[md.idx[t + i] * 3 + a];
        float e1[3] = {P[1][0] - P[0][0], P[1][1] - P[0][1], P[1][2] - P[0][2]}, e2[3] = {P[2][0] - P[0][0], P[2][1] - P[0][1], P[2][2] - P[0][2]};
        float ny = e1[2] * e2[0] - e1[0] * e2[2], nl = std::sqrt(std::pow(e1[1] * e2[2] - e1[2] * e2[1], 2.f) + ny * ny + std::pow(e1[0] * e2[1] - e1[1] * e2[0], 2.f));
        if (nl <= 0 || ny / nl < 0.7f || P[0][1] > cut_y || P[1][1] > cut_y || P[2][1] > cut_y) continue;
        float U[3], V[3];
        for (int i = 0; i < 3; i++) at(P[i][0], P[i][2], U[i], V[i]);
        int x0 = std::max(0, (int)std::floor(std::min({U[0], U[1], U[2]}))), x1 = std::min(size - 1, (int)std::ceil(std::max({U[0], U[1], U[2]})));
        int y0 = std::max(0, (int)std::floor(std::min({V[0], V[1], V[2]}))), y1 = std::min(size - 1, (int)std::ceil(std::max({V[0], V[1], V[2]})));
        float d = (U[1] - U[0]) * (V[2] - V[0]) - (U[2] - U[0]) * (V[1] - V[0]);
        if (std::fabs(d) < 1e-9f) continue;
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                float px_ = x + 0.5f, py = y + 0.5f;
                float w1 = ((px_ - U[0]) * (V[2] - V[0]) - (U[2] - U[0]) * (py - V[0])) / d, w2 = ((U[1] - U[0]) * (py - V[0]) - (px_ - U[0]) * (V[1] - V[0])) / d;
                if (w1 < 0 || w2 < 0 || w1 + w2 > 1) continue;
                float h = P[0][1] + w1 * (P[1][1] - P[0][1]) + w2 * (P[2][1] - P[0][1]);
                size_t i = (size_t)y * size + x;
                if (h < top[i]) continue;
                top[i] = h;
                float l = std::min(1.f, std::max(0.f, h / 1.2f));  // (floor light, raised things a little darker)
                uint8_t r = (uint8_t)(238 - 60 * l), gg = (uint8_t)(232 - 62 * l), b = (uint8_t)(214 - 60 * l);
                px[i * 4] = r, px[i * 4 + 1] = gg, px[i * 4 + 2] = b, px[i * 4 + 3] = 255;
            }
    }
    auto fill = [&](float x0, float z0, float x1, float z1, uint8_t r, uint8_t gg, uint8_t b) {
        float u0, v0, u1, v1;
        at(x0, z0, u0, v0), at(x1, z1, u1, v1);
        for (int y = std::max(0, (int)v0); y < std::min(size, (int)std::ceil(v1)); y++)
            for (int x = std::max(0, (int)u0); x < std::min(size, (int)std::ceil(u1)); x++) {
                size_t i = ((size_t)y * size + x) * 4;
                px[i] = r, px[i + 1] = gg, px[i + 2] = b, px[i + 3] = 255;
            }
    };
    for (const auto &b : boxes) {  // (furniture first, walls over it)
        if (b[4] - b[1] > 1.5f || b[4] <= 0.1f || b[1] > cut_y) continue;  // (floor slabs: their tops are the floor itself; ceilings)
        fill(b[0], b[2], b[3], b[5], 150, 140, 125);
    }
    for (const auto &b : boxes)
        if (b[4] - b[1] > 1.5f && b[1] <= cut_y) fill(b[0], b[2], b[3], b[5], 70, 78, 96);
    for (const MinimapDoor &d : doors) fill(d.x - 0.6f, d.z - 0.6f, d.x + 0.6f, d.z + 0.6f, 60, 170, 230);
    return true;
}

namespace {
uint32_t lrd32(const Bytes &b, size_t o) { uint32_t v = 0; if (o + 4 <= b.size()) std::memcpy(&v, b.data() + o, 4); return v; }
size_t lfield(const Bytes &b, size_t t, int i) {  // (field i's position in table t; 0 absent)
    if (t + 4 > b.size()) return 0;
    int32_t so;
    std::memcpy(&so, b.data() + t, 4);
    size_t vt = (size_t)((int64_t)t - so);
    uint16_t vs = 0, fo = 0;
    if (vt + 4 > b.size()) return 0;
    std::memcpy(&vs, b.data() + vt, 2);
    if (4 + 2 * (size_t)i + 2 > vs) return 0;
    std::memcpy(&fo, b.data() + vt + 4 + 2 * i, 2);
    return fo ? t + fo : 0;
}
size_t lderef(const Bytes &b, size_t at) { return at ? at + lrd32(b, at) : 0; }
std::string lstr(const Bytes &b, size_t at) {
    size_t s = lderef(b, at);
    uint32_t n = lrd32(b, s);
    return s && s + 4 + n <= b.size() ? std::string((const char *)b.data() + s + 4, n) : "";
}
// every param entry of a light file: (group name, list field 3 floats / 4 colours, its vector slot, its table)
struct LParam { std::string group, name; int kind; size_t slot, table; };
std::vector<LParam> light_params(const Bytes &b) {
    std::vector<LParam> out;
    size_t root = lrd32(b, 0), gv = lderef(b, lfield(b, root, 1));
    uint32_t ng = lrd32(b, gv);
    for (uint32_t i = 0; gv && i < ng && i < 4096; i++) {
        size_t gt = lderef(b, gv + 4 + 4 * (size_t)i);
        std::string gn = lstr(b, lfield(b, gt, 0));
        for (int kind : {3, 4}) {
            size_t pv = lderef(b, lfield(b, gt, kind));
            uint32_t np = lrd32(b, pv);
            for (uint32_t k = 0; pv && k < np && k < 4096; k++) {
                size_t slot = pv + 4 + 4 * (size_t)k, pt = lderef(b, slot);
                out.push_back({gn, lstr(b, lfield(b, pt, 0)), kind, slot, pt});
            }
        }
    }
    return out;
}
// a param table of its own at the end: [vtable 3 fields][table: soffset, name offset, value][name string]
void light_new_param(Bytes &b, const LParam &p, const std::vector<float> &v) {
    while (b.size() % 4) b.push_back(0);
    size_t vt = b.size(), vlen = p.kind == 4 ? 16 : 4;
    uint16_t vtab[4] = {8, (uint16_t)(8 + vlen), 4, 8};  // (fields 0 name at +4, 1 value at +8)
    b.insert(b.end(), (uint8_t *)vtab, (uint8_t *)vtab + 8);
    size_t t = b.size();
    int32_t so = (int32_t)(t - vt);
    b.insert(b.end(), (uint8_t *)&so, (uint8_t *)&so + 4);
    size_t name_slot = b.size();
    b.resize(b.size() + 4 + vlen, 0);
    for (size_t k = 0; k < vlen / 4; k++) {
        float f = k < v.size() ? v[k] : (k == 3 ? 1.f : 0.f);
        std::memcpy(b.data() + name_slot + 4 + 4 * k, &f, 4);
    }
    while (b.size() % 4) b.push_back(0);
    size_t s = b.size();
    uint32_t n = (uint32_t)p.name.size(), rel = (uint32_t)(s - name_slot);
    std::memcpy(b.data() + name_slot, &rel, 4);
    b.insert(b.end(), (uint8_t *)&n, (uint8_t *)&n + 4);
    b.insert(b.end(), p.name.begin(), p.name.end());
    b.push_back(0);
    uint32_t to = (uint32_t)(t - p.slot);  // (the list's entry: forward to the new table)
    std::memcpy(b.data() + p.slot, &to, 4);
}
}  // namespace

int za_light_set(Bytes &b, const std::string &group, const std::string &param, const std::vector<float> &v, std::string &err) {
    int n = 0;
    for (const LParam &p : light_params(b)) {
        if (p.name != param || (group != "*" && p.group != group)) continue;
        size_t at = lfield(b, p.table, 1);
        size_t want = p.kind == 4 ? 4 : 1;
        if (at && at + 4 * want <= b.size()) {
            for (size_t k = 0; k < want && k < v.size(); k++) std::memcpy(b.data() + at + 4 * k, &v[k], 4);
        } else light_new_param(b, p, v);
        n++;
    }
    if (!n) err = group + "/" + param + ": no such value in the light file";
    return n;
}

int za_light_scale(Bytes &b, const std::string &param, const float k[3]) {
    int n = 0;
    for (const LParam &p : light_params(b)) {
        if (p.name != param) continue;
        size_t at = lfield(b, p.table, 1);
        if (!at) continue;
        for (int c = 0; c < (p.kind == 4 ? 3 : 1); c++) {
            float f;
            std::memcpy(&f, b.data() + at + 4 * c, 4);
            f *= p.kind == 4 ? k[c] : k[0];
            std::memcpy(b.data() + at + 4 * c, &f, 4);
        }
        n++;
    }
    return n;
}


// ---- light files: values put (set, or added with their group), and a room's atmosphere as such values
namespace {
// a light file: root {1 [group {0 name, 1 type, 2 {inline}, 3 [float param], 4 [colour param], 5 [picture], 6 {1 turn keys}}]}; a float param {0 name,
// 1 value, 2 {0 [key]}} - its time of day keys (key {0 hour, 1 value, 2 / 3 tangents, 4 interpolation}, all inline); a colour param
// {0 name, 1 x y z w, 2 {0 {0 [key]}, 1 {...}, 2, 3}} - a key list per channel (as in the game's master light, master.trlgt)
const fb::RawShape &trlgt_shape() {
    static const fb::RawShape s = [] {
        fb::RawShape key, keys, ckeys, fparam, cparam, tex, rot, group, root;
        keys.tabs(0, key);
        ckeys.tab(0, keys).tab(1, keys).tab(2, keys).tab(3, keys);
        fparam.str(0).tab(2, keys);
        cparam.str(0).tab(2, ckeys);
        tex.str(0).str(1);  // (a picture: {0 slot "DiffuseProbe", 1 its file "probemain_diffuse.bntx"} - beside the light file)
        rot.tab(1, ckeys);  // (a directional light's turn over the day: its keys per channel)
        group.str(0).str(1).tab(2).tabs(3, fparam).tabs(4, cparam).tabs(5, tex).tab(6, rot);
        root.tabs(1, group);
        return root;
    }();
    return s;
}
const fb::Field *field_of(const fb::WNode &n, int id) {
    for (const fb::Field &f : n.fields)
        if (f.id == id) return &f;
    return nullptr;
}
std::string node_str(const fb::WNode &n, int id) {
    const fb::Field *f = field_of(n, id);
    return f && f->kind == fb::Field::String ? f->str : std::string();
}
}  // namespace

bool za_light_put(Bytes &b, const std::vector<LightPut> &puts, std::string &err) {
    if (puts.empty()) return true;
    fb::NodeP root;
    if (b.empty()) root = fb::node();
    else {
        fb::Table t = fb::Table::root({b.data(), b.size()});
        if (!t.ok) { err = "not a light file"; return false; }
        // (time-of-day keys are kept as tables of their own: a file with them - the game's master light - is only read
        // when nothing in it changes; a room's light files have none)
        root = fb::raw_read(t, trlgt_shape());
    }
    if (!fb::raw_field(*root, 1)) root->tables(1, {});
    std::vector<fb::NodeP> &groups = fb::raw_field(*root, 1)->tables;
    // (a new group's field 6 - Z-A's turn over the day - only where the file's groups have one: Arceus's light files have no
    // field 6, and a group with an empty one there crashed the area's loading)
    bool has6 = b.empty();
    for (const fb::NodeP &x : groups) has6 |= fb::raw_field(*x, 6) != nullptr;
    for (const LightPut &p : puts) {
        if (p.v.empty()) continue;
        fb::NodeP g;
        for (const fb::NodeP &x : groups)
            if (node_str(*x, 0) == p.group) { g = x; break; }
        if (!g) {
            g = fb::node();
            g->string(0, p.group).string(1, p.type.empty() ? p.group : p.type).tables(3, {}).tables(4, {}).tables(5, {});
            if (has6) g->table(6, fb::node());
            groups.push_back(g);
        }
        int kind = p.v.size() >= 3 ? 4 : 3;
        if (!fb::raw_field(*g, kind)) g->tables(kind, {});
        std::vector<fb::NodeP> &list = fb::raw_field(*g, kind)->tables;
        fb::NodeP pn;
        for (const fb::NodeP &x : list)
            if (node_str(*x, 0) == p.param) { pn = x; break; }
        if (!pn) {
            pn = fb::node();
            pn->string(0, p.param);
            list.push_back(pn);
        }
        float v[4] = {p.v[0], 0, 0, 1};
        for (size_t k = 1; k < 4 && k < p.v.size(); k++) v[k] = p.v[k];
        fb::raw_erase(*pn, 2);  // (no keys: the value holds all day)
        fb::raw_erase(*pn, 1);
        pn->scalar(1, v, kind == 4 ? 16 : 4, 4);
    }
    b = fb::build(*root);
    return true;
}

bool za_light_points(Bytes &b, const std::vector<LightPoint> &points, std::string &err) {
    if (points.empty()) return true;
    fb::Table t = fb::Table::root({b.data(), b.size()});
    if (!t.ok) { err = "not a light file"; return false; }
    fb::NodeP root = fb::raw_read(t, trlgt_shape());
    if (!fb::raw_field(*root, 1)) root->tables(1, {});
    std::vector<fb::NodeP> &groups = fb::raw_field(*root, 1)->tables;
    for (const LightPoint &lp : points) {
        groups.erase(std::remove_if(groups.begin(), groups.end(), [&](const fb::NodeP &x) { return node_str(*x, 0) == lp.name; }), groups.end());
        fb::NodeP xf = fb::node();
        float sc[3] = {lp.range, lp.range, lp.range}, rot[3] = {0, 0, 0};
        xf->scalar(0, sc, 12, 4).scalar(1, rot, 12, 4).scalar(2, lp.pos, 12, 4);
        std::vector<fb::NodeP> fl;
        for (auto [n, v] : std::initializer_list<std::pair<const char *, float>>{
                 {"SourceRadius", lp.source_radius}, {"SpecularIntensity", lp.specular}, {"PointEnableDirectionalLightRate", 0},
                 {"PointDirectionalLightRate", 0}, {"FlickerMinIntensity", lp.flicker_min}, {"FlickerMaxIntensity", lp.flicker_max},
                 {"FlickerFrequency", lp.flicker_hz}}) {
            fb::NodeP pn = fb::node();
            pn->string(0, n).scalar(1, &v, 4, 4);
            fl.push_back(pn);
        }
        fb::NodeP cn = fb::node();
        float col[4] = {lp.color[0], lp.color[1], lp.color[2], lp.intensity};
        cn->string(0, "Color").scalar(1, col, 16, 4);
        fb::NodeP g = fb::node();
        g->string(0, lp.name).string(1, "Point").table(2, xf).tables(3, fl).tables(4, {cn}).tables(5, {}).table(6, fb::node());
        groups.push_back(g);
    }
    b = fb::build(*root);
    return true;
}

bool za_light_offset(Bytes &b, const Bytes &offset, std::string &err) {
    fb::Table t = fb::Table::root({b.data(), b.size()}), to = fb::Table::root({offset.data(), offset.size()});
    if (!t.ok || !to.ok) { err = "not a light file"; return false; }
    fb::NodeP root = fb::raw_read(t, trlgt_shape()), off = fb::raw_read(to, trlgt_shape());
    fb::Field *gs = fb::raw_field(*root, 1), *ogs = fb::raw_field(*off, 1);
    if (!gs || !ogs) { err = "a light file without groups"; return false; }
    // (a value that was 0 or more stays so: the offsets are made for the master light's values - added to another set's, e.g. the
    // night's dimmer directional light, they went negative)
    auto add_to = [](fb::WNode &n, int id, float d) {  // (an inline float field: + d; absent - a default 0 - added)
        fb::Field *f = fb::raw_field(n, id);
        float v = 0;
        if (f && f->raw.size() >= 4) std::memcpy(&v, f->raw.data(), 4);
        v = v >= 0 ? std::max(0.f, v + d) : v + d;
        fb::raw_erase(n, id);
        n.scalar(id, &v, 4, 4);
    };
    for (const fb::NodeP &og : ogs->tables) {
        fb::NodeP g;
        for (const fb::NodeP &x : gs->tables)
            if (node_str(*x, 0) == node_str(*og, 0)) { g = x; break; }
        if (!g) continue;
        for (int kind : {3, 4}) {
            fb::Field *ol = fb::raw_field(*og, kind), *gl = fb::raw_field(*g, kind);
            if (!ol || !gl) continue;
            for (const fb::NodeP &op : ol->tables) {
                fb::NodeP pn;
                for (const fb::NodeP &x : gl->tables)
                    if (node_str(*x, 0) == node_str(*op, 0)) { pn = x; break; }
                if (!pn) continue;
                float d[4] = {0, 0, 0, 0};
                if (const fb::Field *of = fb::raw_field(*op, 1)) std::memcpy(d, of->raw.data(), std::min<size_t>(of->raw.size(), kind == 4 ? 16 : 4));
                if (d[0] == 0 && d[1] == 0 && d[2] == 0 && d[3] == 0) continue;
                // the value itself
                float v[4] = {0, 0, 0, 0};
                fb::Field *vf = fb::raw_field(*pn, 1);
                if (vf) std::memcpy(v, vf->raw.data(), std::min<size_t>(vf->raw.size(), kind == 4 ? 16 : 4));
                for (int c = 0; c < 4; c++) v[c] = v[c] >= 0 ? std::max(0.f, v[c] + d[c]) : v[c] + d[c];
                fb::raw_erase(*pn, 1);
                pn->scalar(1, v, kind == 4 ? 16 : 4, 4);
                // and every time of day key (a colour's per channel)
                fb::Field *kf = fb::raw_field(*pn, 2);
                if (!kf || !kf->table) continue;
                if (kind == 3) {
                    if (fb::Field *kl = fb::raw_field(*kf->table, 0))
                        for (const fb::NodeP &k : kl->tables) add_to(*k, 1, d[0]);
                } else
                    for (int c = 0; c < 4; c++)
                        if (fb::Field *ch = fb::raw_field(*kf->table, c); ch && ch->table)
                            if (fb::Field *kl = fb::raw_field(*ch->table, 0))
                                for (const fb::NodeP &k : kl->tables) add_to(*k, 1, d[c]);
            }
        }
    }
    b = fb::build(*root);
    return true;
}

bool za_light_tint(Bytes &b, const std::string &group, const std::vector<std::string> &params, const float tint[3], float amount, std::string &err,
                   float scale) {
    fb::Table t = fb::Table::root({b.data(), b.size()});
    if (!t.ok) { err = "not a light file"; return false; }
    fb::NodeP root = fb::raw_read(t, trlgt_shape());
    fb::Field *gs = fb::raw_field(*root, 1);
    if (!gs) { err = "a light file without groups"; return false; }
    float tl = 0.2126f * tint[0] + 0.7152f * tint[1] + 0.0722f * tint[2];
    if (tl <= 0) tl = 1;
    auto mix = [&](float rgb[3]) {  // (toward the tint at the colour's own brightness)
        float L = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
        for (int c = 0; c < 3; c++) rgb[c] = std::max(0.f, (rgb[c] * (1 - amount) + L * tint[c] / tl * amount) * scale);
    };
    auto fval = [](fb::WNode &n, int id) {
        float v = 0;
        if (fb::Field *f = fb::raw_field(n, id); f && f->raw.size() >= 4) std::memcpy(&v, f->raw.data(), 4);
        return v;
    };
    auto setf = [](fb::WNode &n, int id, float v) { fb::raw_erase(n, id); n.scalar(id, &v, 4, 4); };
    int done = 0;
    for (const fb::NodeP &g : gs->tables) {
        if (node_str(*g, 0) != group) continue;
        fb::Field *cl = fb::raw_field(*g, 4);
        for (size_t i = 0; cl && i < cl->tables.size(); i++) {
            fb::WNode &pn = *cl->tables[i];
            if (std::find(params.begin(), params.end(), node_str(pn, 0)) == params.end()) continue;
            float v[4] = {0, 0, 0, 0};
            if (fb::Field *vf = fb::raw_field(pn, 1)) std::memcpy(v, vf->raw.data(), std::min<size_t>(vf->raw.size(), 16));
            mix(v);
            fb::raw_erase(pn, 1);
            pn.scalar(1, v, 16, 4);
            done++;
            // the time of day keys: r, g, b lists; tinted key by key where the three lists have the same hours, else left
            fb::Field *kf = fb::raw_field(pn, 2);
            if (!kf || !kf->table) continue;
            std::vector<fb::NodeP> *ch[3] = {nullptr, nullptr, nullptr};
            for (int c = 0; c < 3; c++)
                if (fb::Field *cf = fb::raw_field(*kf->table, c); cf && cf->table)
                    if (fb::Field *kl = fb::raw_field(*cf->table, 0)) ch[c] = &kl->tables;
            if (!ch[0] || !ch[1] || !ch[2] || ch[0]->size() != ch[1]->size() || ch[0]->size() != ch[2]->size()) continue;
            for (size_t k = 0; k < ch[0]->size(); k++) {
                float h0 = fval(*(*ch[0])[k], 0);
                if (fval(*(*ch[1])[k], 0) != h0 || fval(*(*ch[2])[k], 0) != h0) continue;
                float rgb[3] = {fval(*(*ch[0])[k], 1), fval(*(*ch[1])[k], 1), fval(*(*ch[2])[k], 1)};
                mix(rgb);
                for (int c = 0; c < 3; c++) setf(*(*ch[c])[k], 1, rgb[c]);
            }
        }
    }
    if (!done) { err = "no " + group + " colours to tint"; return false; }
    b = fb::build(*root);
    return true;
}

namespace {
// a colour from a room file: [r, g, b(, a)] linear 0-1, or 0-255 (sRGB, as Source and most editors write them) when any part
// is above 1 - alpha stays as given
bool atmo_colour(const Json &j, std::vector<float> &out, float alpha) {
    if (j.type != Json::Arr || j.size() < 3) return false;
    bool b255 = false;
    for (size_t i = 0; i < 3; i++) b255 |= j[i].number() > 1.0;
    out.clear();
    for (size_t i = 0; i < 3; i++) {
        float c = (float)j[i].number();
        out.push_back(b255 ? std::pow(std::max(c, 0.f) / 255.f, 2.2f) : c);
    }
    out.push_back(j.size() > 3 ? (float)j[3].number() : alpha);
    return true;
}
}  // namespace

bool za_atmosphere_puts(const Json &room, std::vector<LightPut> &puts, std::string &err) {
    auto put = [&](const char *g, const char *param, std::vector<float> v) { puts.push_back({g, g, param, std::move(v)}); };
    const Json &atmo = room["atmosphere"];
    const Json &f = atmo.has("fog") ? atmo["fog"] : room["fog"];
    std::vector<float> col, far;
    if (f.type == Json::Obj) {
        if (!atmo_colour(f["color"], col, 1)) col = {0.5f, 0.5f, 0.5f, 1};
        float dens = (float)f["density"].number(1), start = (float)f["start"].number(20), end = (float)f["end"].number(150);
        if (end <= start) { err = "fog: end must be past start"; return false; }
        if (!atmo_colour(f["far_color"], far, col[3])) far = col;
        float bright = (float)f["brightness"].number(1.0);  // (the game lights its fog colour: a Source colour reads brighter - 0.6 put
        // Blighthouse's grey 146 fog at the sky's brightness on screen, checked in game)
        for (int c = 0; c < 3; c++) col[(size_t)c] *= bright, far[(size_t)c] *= bright;
        float near_a = (float)f["near_alpha"].number(col[3]);
        put("Fog", "FogIntensity", {dens});
        put("Fog", "DistanceFogNear", {start}), put("Fog", "DistanceFogNearMin", {start});
        put("Fog", "DistanceFogFar", {end}), put("Fog", "DistanceFogFarMin", {end});
        put("Fog", "DistanceFogColorFadeNear", {start}), put("Fog", "DistanceFogColorFadeFar", {end});
        put("Fog", "DistanceFogColorNear", {col[0], col[1], col[2], near_a});
        put("Fog", "DistanceFogColorFar", {far[0], far[1], far[2], far[3]});
        put("Fog", "ScatteringFogIntensity", {(float)f["scattering"].number(0)});  // (the sun's glow through the fog: off by default)
        put("Fog", "HorizonFogColor", {far[0], far[1], far[2], 1});
        const Json &h = f["height"];
        if (h.type == Json::Obj) {
            std::vector<float> hb, ht;
            if (!atmo_colour(h["color"], hb, 1)) hb = col;
            if (!atmo_colour(h["top_color"], ht, 0)) ht = {hb[0], hb[1], hb[2], 0};
            float top = (float)h["top"].number(20), bottom = (float)h["bottom"].number(0);
            put("Fog", "HeightFogIntensity", {(float)h["intensity"].number(1)});
            put("Fog", "HeightFogTop", {top}), put("Fog", "HeightFogBottom", {bottom});
            put("Fog", "HeightFogColorFadeTop", {top}), put("Fog", "HeightFogColorFadeBottom", {bottom});
            put("Fog", "HeightFogColorBottom", hb), put("Fog", "HeightFogColorTop", ht);
        } else put("Fog", "HeightFogIntensity", {0});
        if ((f["sky"].type != Json::Bool || f["sky"].b) && !f["overcast"].b) put("Sky", "SkyFogColor", {far[0], far[1], far[2], 0});  // (the sky's haze the fog's colour)
        if (f["overcast"].b) put("Sky", "SkyTopCloudCoverage", {1});  // (clouds all over; the sky's colours tinted - za_room_build, za_light_tint)
    } else if (f.type != Json::Null) { err = "fog: an object {color, start, end, density, height}"; return false; }
    const Json &sk = atmo["sky"];
    if (sk.type == Json::Obj) {
        std::vector<float> c;
        for (auto [key, param] : {std::pair<const char *, const char *>{"zenith", "SkyZenithColor"}, {"horizon", "SkyHorizonColor"},
                                  {"clouds", "SkyCloudColor"}, {"cloud_rim", "SkyCloudColorRim"}, {"fog", "SkyFogColor"}, {"sun_tint", "SkySunTintColor"}})
            if (atmo_colour(sk[key], c, 0)) put("Sky", param, c);
        if (sk.has("coverage")) put("Sky", "SkyTopCloudCoverage", {(float)sk["coverage"].number()});
        if (sk.has("sun")) put("Sky", "SkySunBrightness", {(float)sk["sun"].number()});
        if (sk.has("stars")) put("Sky", "SkyStarsIntensity", {(float)sk["stars"].number()});
        if (sk.has("moon")) put("Sky", "SkyMoonBrightness", {(float)sk["moon"].number()});
    } else if (sk.type != Json::Null) { err = "atmosphere sky: an object {zenith, horizon, clouds, coverage, sun...}"; return false; }
    // a night lit by its own lamps ("night": true or {moon, ambient, specular, exposure, grade}): the time of day set's
    // own night brightening taken out - every category's directional (moon) light at `moon`, the probe (the bake's, at the floors'
    // light) at `ambient` x 1 for every category (the master light's night keys raise those 3-5x to keep Lumiose readable), the
    // reflections dimmed, the night's blue colour offsets off (a neutral grade: Source's grey fog stays grey) - see docs "Night"
    const Json &nj = atmo["night"];
    if ((nj.type == Json::Bool && nj.b) || nj.type == Json::Obj) {
        auto num = [&](const char *k, double d) { return nj.type == Json::Obj ? (float)nj[k].number(d) : (float)d; };
        float moon = num("moon", 0.08), amb = num("ambient", 1), spec = num("specular", 0.1);
        for (int c = 0; c < 8; c++) {
            std::string gname = "dir_" + std::to_string(c);
            puts.push_back({gname, "Selectable", "CategoryLabel", {(float)c}});
            puts.push_back({gname, "Selectable", "Intensity", {moon}});
            put("GILightCommon", ("Intensity" + std::to_string(c)).c_str(), {1});
        }
        put("ProbeMain", "DiffuseProbeIntensity", {amb});
        put("ProbeMain", "SpecularProbeIntensity", {spec}), put("ProbeMain", "SpecularProbe1Intensity", {spec});
        if (nj["grade"].string() != "blue") put("Global", "CbOffset", {0}), put("Global", "CrOffset", {0});
        // (the picture's exposure: Global/TMScale multiplies it - x2 lifted a night scene's grey 28 -> 44 in game; the eye adaptation's
        // TMMinBrightness / TMMaxBrightness (0.1 / 0.8; 0.02 / 0.02 and 0.8 / 0.8 tried) and PfxEyeAdaptationEnable 0 changed nothing
        // here: the game doesn't brighten a dark scene back up)
        if (nj.type == Json::Obj && nj.has("exposure")) put("Global", "TMScale", {(float)nj["exposure"].number(1)});
    } else if (nj.type != Json::Null && nj.type != Json::Bool) { err = "atmosphere night: true or {moon, ambient, specular, exposure, grade}"; return false; }
    const Json &st = atmo["set"];  // ("Group/Param": value or [r, g, b, a] - any value of the game's light files)
    for (const auto &[k, v] : st.obj) {
        size_t sl = k.find('/');
        if (sl == std::string::npos) { err = "atmosphere set: \"Group/Param\" keys (" + k + ")"; return false; }
        std::vector<float> vals;
        if (v.type == Json::Num) vals.push_back((float)v.num);
        else for (size_t i = 0; i < v.size(); i++) vals.push_back((float)v[i].number());
        std::string grp = k.substr(0, sl);
        std::string type = grp.rfind("dir_", 0) == 0 ? "Selectable" : grp;
        puts.push_back({grp, type, k.substr(sl + 1), vals});
    }
    return true;
}

}  // namespace ls
