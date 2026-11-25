// The Outfit Builder's Legends: Z-A side (formats/outfits.h). A new item made from a game item:
//   dress_up_data.bin       + an entry (own id, own variant name, price, colour labels) - rebuilt losslessly
//   dress_up_group_data.bin + its own group (its shown name) when it has a name of its own
//   <kind>.ccdatam          + its variant name -> the base's .ccdata, a variant of its own there
//   .ccdata (each body)     + that variant: the base variant's options, the clothing part on a material variation of its own
//   .trmmt                  + that variation: a copy of the base's, on a .trmtr of its own
//   .trmtr (new file)       = the base's, its palette (ColorTableMap) a new file
//   palette .bntx (new)     = the base's palette with the item's layer columns (BaseColorIndex1-4, as the base variant
//                             resolves them) in the new colours - shaded row darkened as the original's is
//   shop_dress_up_lineup    + its id in every lineup selling the base (force_condition)
// A custom model (model / texture): the look gets a .ccdata of its own (sav_pc/<item>_<tag>/) naming its own .trmdl /
// .trmsh / .trmbf / .trmmt, "<name>_<tag>.<ext>" beside the base's (the geometry imported; skeleton and textures
// shared - a model folder of its own never loads), the look named <item>_<tag>_<variant>; the PNG on its .trmtr.
// The game finds a worn look by its NAME (<item>_<.trmmt variation>_r<NN>_c<NN>, or _<NN>) in the body's .ccdatam
// (ik_chara/savm_pc/p1_<kind>/ for the male body - not in the usual file lists - and p2_<kind>/ for the female, the kind's
// own for unisex items), then reads the .ccdata variant and the .trmmt variation it names. Checked in the game: both
// bodies, the boutique (name, colour, price, purchase), the Outfit screen, save + restart, owned from the start.
// Player clothes colour the albedo by palette columns (IkCharacter shader, ColorTableMap 64x4: 32 columns of 2 texels,
// rows 0-1 lit, 2-3 shaded; BaseColorIndexN picks layer N's column, the .trmmt option lists move it per variant).
#include "outfits.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

#include "../fb/builder.h"
#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "../fb/raw.h"
#include "gltf.h"
#include "importer.h"
#include "material.h"
#include "message.h"
#include "model.h"
#include "npc.h"
#include "texture.h"

namespace ls {

namespace {

const char *const kData = "world/exl/dress_up_data/dress_up_data/dress_up_data.bin";
const char *const kGroups = "world/exl/dress_up_data/dress_up_group_data/dress_up_group_data.bin";
const char *const kLineups = "world/exl/shop/shop_dress_up_lineup/shop_dress_up_lineup.bin";
const char *const kNames = "ik_message/dat/English/common/dressup_item_name.dat";

struct ZaKind {
    const char *slot, *code, *ccdatam;  // (slot, the variant's kind code, its .ccdatam folder)
    bool body;                           // (shaped to the body: p1_ / p2_ variants, a .ccdata per body)
    uint32_t block;                      // (the save's owned list: {u32 id, u32 flags})
};
const ZaKind kKinds[10] = {
    {"top", "upb", "p2_upb", true, 0xD4BCE690},     {"bottom", "lwb", "p2_lwb", true, 0x4DCB6EBC},
    {"overall", "drs", "p2_drs", true, 0x324F26DD}, {"hat", "hdw", "hdw", false, 0x293B1722},
    {"glasses", "eyw", "eyw", false, 0xF4439BD4},   {"gloves", "glv", "glv", false, 0x502EA6C8},
    {"legwear", "lgw", "lgw", false, 0x6019F261},   {"shoes", "ftw", "ftw", false, 0x954C8BAB},
    {"bag", "bag", "bag", false, 0x08638763},       {"accessory", "acc", "acc", false, 0xFA089054},
};

fb::RawShape data_shape() {
    fb::RawShape e;
    e.str(1).str(3).str(6).str(7).str(11);
    return fb::RawShape().tabs(0, e);
}
fb::RawShape groups_shape() {
    fb::RawShape e;
    e.str(0).str(2);
    return fb::RawShape().tabs(0, e);
}
fb::RawShape ccdatam_shape() {
    fb::RawShape e;
    e.str(0).str(1).str(2);
    return fb::RawShape().tabs(0, e);
}
fb::RawShape lineup_shape() {
    fb::RawShape cond;
    cond.str(0).strs(2);
    fb::RawShape l2, l1, item, lineup;
    l2.tabs(0, cond);
    l1.tabs(0, l2);
    item.tabs(1, l1);
    lineup.str(0).tabs(1, item);
    return fb::RawShape().tabs(0, lineup);
}

// .trmmt {2 [variation {0 name, 1 [.trmtr], 2 [mesh {0 name, 1 u8}], 3 [set {0 name, 1 [], 3, 5 str, 6 str, 7 {0 str, 1, 2},
// 8, 9 kind, 10 {0 options, 1 [material {0 name, 1 [], 2 [], 3 [vec4 {0 name, 1 [vec4]}], 4 [int {0 name, 1 [int]}]}],
// 2 []}}]}]} - rebuilt whole (a grown copy's shared tables kept the game from ever finishing loading the outfit)
fb::RawShape trmmt_shape() {
    fb::RawShape named4, named16, empty, mat, data, s74, s7, set, mesh, var;
    named4.str(0).elems(1, 4);    // ({0 name, 1 [4-byte values]}: float / int option lists, a mesh's per-option flags)
    named16.str(0).elems(1, 16);  // ({0 name, 1 [vec4]})
    mat.str(0).tabs(1, named4).elems(2, 4).tabs(3, named16).tabs(4, named4);
    data.tabs(1, mat).tabs(2, named4);
    s74.str(0).tabs(1, empty);
    s7.str(0).tab(4, s74);
    set.str(0).elems(1, 4).str(5).str(6).tab(7, s7).tab(10, data);
    mesh.str(0);
    var.str(0).strs(1).tabs(2, mesh).tabs(3, set);
    return fb::RawShape().tabs(2, var);
}
fb::NodeP clone(const fb::NodeP &n) {  // (a deep copy: its tables its own)
    fb::NodeP c = std::make_shared<fb::WNode>(*n);
    for (fb::Field &f : c->fields) {
        if (f.table) f.table = clone(f.table);
        for (fb::NodeP &t : f.tables) t = clone(t);
    }
    return c;
}
bool same(const fb::WNode &a, const fb::WNode &b) {  // (what a rebuild must keep)
    if (a.fields.size() != b.fields.size()) return false;
    for (const fb::Field &x : a.fields) {
        const fb::Field *y = nullptr;
        for (const fb::Field &f : b.fields)
            if (f.id == x.id) y = &f;
        if (!y || y->kind != x.kind || y->str != x.str || y->strs != x.strs || y->tables.size() != x.tables.size()) return false;
        if (x.kind == fb::Field::Scalar || x.kind == fb::Field::Elems || x.kind == fb::Field::Bytes) {
            size_t n = std::min(x.raw.size(), y->raw.size());
            if (x.kind != fb::Field::Scalar && x.raw.size() != y->raw.size()) return false;
            if (std::memcmp(x.raw.data(), y->raw.data(), n)) return false;
        }
        if ((x.table == nullptr) != (y->table == nullptr) || (x.table && !same(*x.table, *y->table))) return false;
        for (size_t i = 0; i < x.tables.size(); i++)
            if (!same(*x.tables[i], *y->tables[i])) return false;
    }
    return true;
}

std::vector<fb::NodeP> *list0(fb::NodeP &root) {
    for (fb::Field &f : root->fields)
        if (f.id == 0 && f.kind == fb::Field::Tables) return &f.tables;
    return nullptr;
}
std::string nstr(const fb::WNode &n, int id) {
    for (const fb::Field &f : n.fields)
        if (f.id == id && f.kind == fb::Field::String) return f.str;
    return "";
}
uint64_t nnum(const fb::WNode &n, int id) {
    for (const fb::Field &f : n.fields)
        if (f.id == id && f.kind == fb::Field::Scalar) {
            uint64_t v = 0;
            std::memcpy(&v, f.raw.data(), std::min<size_t>(8, f.raw.size()));
            if (f.raw.size() < 8) v &= (1ull << (8 * f.raw.size())) - 1;
            return v;
        }
    return 0;
}
void snum(fb::WNode &n, int id, uint64_t v, size_t size) {
    fb::Field f;
    f.kind = fb::Field::Scalar, f.id = id, f.align = size;
    f.raw.resize(size);
    std::memcpy(f.raw.data(), &v, size);
    fb::raw_set(n, std::move(f));
}
void sstr(fb::WNode &n, int id, const std::string &s) {
    fb::Field f;
    f.kind = fb::Field::String, f.id = id, f.str = s;
    fb::raw_set(n, std::move(f));
}

bool read_orig(Game &g, const std::string &path, Bytes &b, std::string &err) {
    int fi = g.find(fnv1a64(path));
    if (fi < 0) { err = "no " + path; return false; }
    return g.read_original(g.files()[(size_t)fi], b, err);
}
bool read_any(Game &g, const std::string &path, Bytes &b, std::string &err) {  // (the mod's copy when it has one)
    int fi = g.find(fnv1a64(path));
    if (fi < 0) { err = "no " + path; return false; }
    return g.read(g.files()[(size_t)fi], b, err);
}
bool read_root(Game &g, const char *path, const fb::RawShape &sh, fb::NodeP &root, std::string &err) {
    Bytes b;
    if (!read_orig(g, path, b, err)) return false;
    fb::Table r = fb::Table::root({b.data(), b.size()});
    if (!r.ok) { err = std::string(path) + ": not a table"; return false; }
    root = fb::raw_read(r, sh);
    if (!list0(root)) { err = std::string(path) + ": no list"; return false; }
    return true;
}

std::string hex8(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

void name_line(Game &g, const std::string &label, const std::string &text) {
    for (const std::string &lang : languages(g.kind())) {
        std::string p = lang == "English" ? kNames : message_in(g, kNames, lang);
        if (p.empty()) continue;
        MsgFile *m = messages().get(g, p);
        if (!m) continue;
        int i = m->find(label);
        if (i >= 0) messages().set(p, (size_t)i, text);
        else messages().add_line(g, p, label, text);
    }
}
std::string text_of(Game &g, const std::string &label) {
    MsgFile *m = messages().get(g, kNames);
    int i = m ? m->find(label) : -1;
    return i >= 0 ? m->lines[(size_t)i].text : "";
}

// ---- one body's files for an item: the .ccdata variant, the .trmmt variation, the .trmtr + palette
struct BodyFiles {
    std::string ccdata, ccvariant;  // (game paths; the base's variant in it)
};

// the .ccdata's variant `from` copied as `to`, its part `part` on material variation `variation`; the part's model,
// .trmmt and the variation it used before come back
bool ccdata_add(Bytes &b, const std::string &path, const std::string &from, const std::string &to, const std::string &part,
                const std::string &variation, std::string &model, std::string &trmmt, std::string &old_var,
                std::map<std::string, int> &options, std::string &err, const std::map<std::string, int> &own_opts = {}) {
    fb::Table r = fb::Table::root({b.data(), b.size()});
    std::string dir = path_dir(path);
    fb::Vec parts = r.vec(0);
    for (uint32_t i = 0; i < parts.count && parts.fits(4); i++) {
        fb::Table p = parts.table(i);
        if (std::string(p.string(0)) != part) continue;
        model = path_normalize(dir + std::string(p.string(2))), trmmt = path_normalize(dir + std::string(p.string(3)));
        old_var = std::string(p.string(5));
    }
    if (model.empty() || trmmt.empty()) { err = path + ": no part \"" + part + "\" with a model and colour sets"; return false; }
    fb::Vec vars = r.vec(3);
    int at = -1;
    for (uint32_t i = 0; i < vars.count && vars.fits(4); i++)
        if (std::string(vars.table(i).string(0)) == from) at = (int)i;
    if (at < 0) { err = path + ": no variant " + from; return false; }
    fb::Table v = vars.table((uint32_t)at);
    fb::NodeP nv = fb::node();
    nv->string(0, to);
    std::vector<fb::NodeP> nps;
    fb::Vec vp = v.vec(1);
    for (uint32_t k = 0; k < vp.count && vp.fits(4); k++) {
        fb::Table pt = vp.table(k);
        fb::NodeP np = fb::node();
        std::string pn(pt.string(0)), pv(pt.string(1));
        np->string(0, pn);
        if (pn == part) {
            if (!pv.empty()) old_var = pv;
            pv = variation;
        }
        np->string(1, pv);
        std::vector<fb::NodeP> os;
        std::set<std::string> seen;
        fb::Vec ov = pt.vec(2);
        for (uint32_t q = 0; q < ov.count && ov.fits(4); q++) {
            fb::Table o = ov.table(q);
            fb::NodeP on = fb::node();
            std::string on_name(o.string(0));
            on->string(0, on_name);
            int val = o.scalar<int32_t>(1);
            if (pn == part && own_opts.count(on_name)) val = own_opts.at(on_name);  // (the item's own option values)
            if (val) on->u32(1, (uint32_t)val);
            if (pn == part) options[on_name] = val, seen.insert(on_name);
            os.push_back(on);
        }
        if (pn == part)
            for (auto &[en, ev] : own_opts)
                if (!seen.count(en)) {
                    fb::NodeP on = fb::node();
                    on->string(0, en);
                    if (ev) on->u32(1, (uint32_t)ev);
                    os.push_back(on);
                }
        np->tables(2, os);
        nps.push_back(np);
    }
    nv->tables(1, nps);
    fb::WNode mini;
    mini.tables(0, {nv});
    Bytes extra = fb::build(mini), o2;
    std::vector<size_t> made;
    if (!fb::grow(b, 3, {}, fb::GrowShape{}, o2, made, err, &extra)) return false;
    b = std::move(o2);
    return true;
}

// the .trmmt's variation `from` copied as `to`, on .trmtr `trmtr` (a name in the model's folder); the base's .trmtr
// and its colour sets (set -> material -> int parameter -> per-option values) come back
bool trmmt_add(Bytes &b, const std::string &path, const std::string &from, const std::string &to, const std::string &trmtr,
               std::string &old_trmtr, std::map<std::string, std::map<std::string, std::map<std::string, std::vector<int>>>> &sets,
               std::string &err) {
    fb::Table r = fb::Table::root({b.data(), b.size()});
    fb::NodeP root = fb::raw_read(r, trmmt_shape());
    {  // (the shape checked: the file rebuilt and read again must be the same)
        Bytes again = fb::build(*root);
        fb::NodeP back = fb::raw_read(fb::Table::root({again.data(), again.size()}), trmmt_shape());
        if (!same(*root, *back)) { err = path + ": a layout the Outfit Builder doesn't know (not rebuilt)"; return false; }
    }
    std::vector<fb::NodeP> *vars = nullptr;
    for (fb::Field &f : root->fields)
        if (f.id == 2 && f.kind == fb::Field::Tables) vars = &f.tables;
    if (!vars) { err = path + ": no variations"; return false; }
    fb::NodeP src;
    for (const fb::NodeP &v : *vars)
        if (nstr(*v, 0) == from) src = v;
    if (!src && vars->size() == 1) src = (*vars)[0];
    if (!src) { err = path + ": no variation " + from; return false; }
    for (const fb::Field &f : src->fields)
        if (f.id == 1 && f.kind == fb::Field::Strings && !f.strs.empty()) old_trmtr = path_normalize(path_dir(path) + f.strs[0]);
    if (old_trmtr.empty()) { err = path + ": variation " + from + " names no .trmtr"; return false; }
    // its colour sets (set -> material -> int parameter -> values per option)
    for (const fb::Field &f : src->fields) {
        if (f.id != 3) continue;
        for (const fb::NodeP &st : f.tables) {
            for (const fb::Field &df : st->fields) {
                if (df.id != 10 || !df.table) continue;
                for (const fb::Field &mf : df.table->fields) {
                    if (mf.id != 1) continue;
                    for (const fb::NodeP &m : mf.tables)
                        for (const fb::Field &lf : m->fields) {
                            if (lf.id != 4) continue;
                            for (const fb::NodeP &it : lf.tables) {
                                std::vector<int> vv;
                                for (const fb::Field &vf : it->fields)
                                    if (vf.id == 1)
                                        for (size_t q = 0; q + 4 <= vf.raw.size(); q += 4) { int32_t x; std::memcpy(&x, vf.raw.data() + q, 4); vv.push_back(x); }
                                sets[nstr(*st, 0)][nstr(*m, 0)][nstr(*it, 0)] = vv;
                            }
                        }
                }
            }
        }
    }
    fb::NodeP c = clone(src);
    sstr(*c, 0, to);
    if (!trmtr.empty())
        for (fb::Field &f : c->fields)
            if (f.id == 1 && f.kind == fb::Field::Strings && !f.strs.empty()) f.strs[0] = trmtr;
    vars->push_back(c);
    b = fb::build(*root);
    return true;
}

// the .trmtr with every ColorTableMap texture that is `pal` (its path as written) pointing at `newpal` instead
bool trmtr_repoint(Bytes &b, const std::string &pal, const std::string &newpal, int &changed, std::string &err) {
    changed = 0;
    for (int pass = 0; pass < 64; pass++) {  // (one at a time: a set_string may move the buffer's end)
        fb::Table r = fb::Table::root({b.data(), b.size()});
        fb::Vec mats = r.vec(1);
        bool done = true;
        for (uint32_t i = 0; i < mats.count && mats.fits(4) && done; i++) {
            fb::Vec tex = mats.table(i).vec(2);
            for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) {
                fb::Table tt = tex.table(t);
                if (std::string(tt.string(0)) != "ColorTableMap" || std::string(tt.string(1)) != pal) continue;
                if (!fb::set_string(b, tt.pos + tt.field_off(1), newpal)) { err = "the palette can't be renamed"; return false; }
                changed++, done = false;
                break;
            }
        }
        if (done) return true;
    }
    return true;
}

// ---- a custom model (Z-A): the base model's folder copied as a new one (model_pc/<item>_<tag>/), its geometry imported
// over the copy; the new look's .trmtr re-textured with the PNG (clothing materials: colour map the picture, the maps
// painted for the base's uvs plain); the .ccdata a new file whose clothing part points at the new folder

// every string of a FlatBuffer equal to a key renamed (no schema: an offset slot is any 4-aligned word pointing at a
// length-prefixed, zero-ended string with that text); the names found come back
std::set<std::string> fb_rename(Bytes &b, const std::map<std::string, std::string> &to) {
    std::set<std::string> done;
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
            done.insert(x->first), hit = true;
        }
        if (!hit) break;
    }
    return done;
}

// names in a file ending in `ext` (file names: no folder)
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
std::string tagged(const std::string &file, const std::string &tag) {  // ("x.trmsh" -> "x_<tag>.trmsh")
    size_t d = file.rfind('.');
    return file.substr(0, d) + "_" + tag + file.substr(d);
}

// the .trmtr's textures: (slot, path as written) -> new path, in every material
bool trmtr_retex(Bytes &b, const std::map<std::pair<std::string, std::string>, std::string> &to, std::string &err) {
    for (int pass = 0; pass < 256; pass++) {  // (one at a time: a set_string may move the buffer's end)
        fb::Table r = fb::Table::root({b.data(), b.size()});
        fb::Vec mats = r.vec(1);
        bool done = true;
        for (uint32_t i = 0; i < mats.count && mats.fits(4) && done; i++) {
            fb::Vec tex = mats.table(i).vec(2);
            for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) {
                fb::Table tt = tex.table(t);
                auto x = to.find({std::string(tt.string(0)), std::string(tt.string(1))});
                if (x == to.end()) continue;
                if (!fb::set_string(b, tt.pos + tt.field_off(1), x->second)) { err = "a texture can't be renamed"; return false; }
                done = false;
                break;
            }
        }
        if (done) return true;
    }
    err = "too many textures to rename";
    return false;
}

// the new look's .trmtr `tr` (in the new folder) on the PNG: its clothing materials (colour map in the model's own
// folder) get new maps - the picture, flat normals, white occlusion, no layers - written beside it
bool za_retexture(Game &g, Bytes &tr, const std::string &odir, const std::string &ndir, const std::string &prefix,
                  const std::string &png_path, std::map<std::string, Bytes> &work, std::string &log, std::string &err) {
    Bytes png;
    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
    if (!read_file(png_path, png) || !png_read(png, rgba, w, h, err)) { err = png_path + ": " + err; return false; }
    static const struct { const char *slot, *suffix; uint8_t c[4]; } plain[] = {
        {"NormalMap", "nrm", {128, 128, 255, 255}}, {"OcclusionMap", "ao", {255, 255, 255, 255}},
        {"SpecularMaskMap", "spm", {64, 64, 64, 255}}, {"LayerMaskMap", "msk", {0, 0, 0, 0}}};
    std::map<std::pair<std::string, std::string>, std::string> to;
    fb::Table r = fb::Table::root({tr.data(), tr.size()});
    fb::Vec mats = r.vec(1);
    for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) {
        fb::Vec tex = mats.table(i).vec(2);
        std::map<std::string, std::string> slots;
        for (uint32_t t = 0; t < tex.count && tex.fits(4); t++) slots[std::string(tex.table(t).string(0))] = std::string(tex.table(t).string(1));
        auto bc = slots.find("BaseColorMap");
        if (bc == slots.end() || bc->second.compare(0, 3, "../") == 0 || bc->second.find('/') != std::string::npos) continue;  // (skin: shared)
        auto make = [&](const std::string &slot, const std::string &old, const std::string &nn, const uint8_t *px, uint32_t pw, uint32_t ph) {
            if (to.count({slot, old})) return true;
            Bytes ob, nb;
            Bntx bx;
            if (!read_orig(g, path_normalize(odir + old), ob, err) || !bx.parse(ob, err) || bx.tex.empty()) return false;
            // (kept at the original's size: the player's maps are built together)
            uint32_t tw = bx.tex[0].width, th = bx.tex[0].height;
            std::vector<uint8_t> sized((size_t)tw * th * 4);
            for (uint32_t y = 0; y < th; y++)
                for (uint32_t x = 0; x < tw; x++) {  // (box filter over the source pixels this one covers)
                    uint32_t x0 = x * pw / tw, x1 = std::max(x0 + 1, (x + 1) * pw / tw), y0 = y * ph / th, y1 = std::max(y0 + 1, (y + 1) * ph / th);
                    uint32_t acc[4] = {0, 0, 0, 0}, n = 0;
                    for (uint32_t sy = y0; sy < y1 && sy < ph; sy++)
                        for (uint32_t sx = x0; sx < x1 && sx < pw; sx++, n++)
                            for (int c = 0; c < 4; c++) acc[c] += px[((size_t)sy * pw + sx) * 4 + c];
                    for (int c = 0; c < 4; c++) sized[((size_t)y * tw + x) * 4 + c] = (uint8_t)(n ? acc[c] / n : 0);
                }
            if (!bx.replaced(0, sized.data(), tw, th, nb, err)) return false;
            work[ndir + nn] = std::move(nb);
            to[{slot, old}] = nn;
            log += "    " + slot + " " + old + " -> " + nn + "\n";
            return true;
        };
        if (!make("BaseColorMap", bc->second, prefix + "_alb.bntx", rgba.data(), w, h)) return false;
        for (const auto &pl : plain) {
            auto x = slots.find(pl.slot);
            if (x == slots.end() || x->second.compare(0, 3, "../") == 0) continue;
            std::vector<uint8_t> px(16 * 16 * 4);
            for (size_t k = 0; k < px.size(); k += 4) std::memcpy(&px[k], pl.c, 4);
            if (!make(pl.slot, x->second, prefix + "_" + pl.suffix + ".bntx", px.data(), 16, 16)) return false;
        }
    }
    if (to.empty()) { log += "    (no clothing colour map of the model's own to put the texture in)\n"; return true; }
    return trmtr_retex(tr, to, err);
}

// the .ccdata part `part`'s model and colour-set files renamed (their folder kept)
bool ccdata_rename(Bytes &b, const std::string &part, const std::string &tag, std::string &err) {
    for (int f : {2, 3}) {
        fb::Table r = fb::Table::root({b.data(), b.size()});
        fb::Vec parts = r.vec(0);
        for (uint32_t i = 0; i < parts.count && parts.fits(4); i++) {
            fb::Table p = parts.table(i);
            if (std::string(p.string(0)) != part) continue;
            std::string v(p.string(f));
            if (v.rfind('.') == std::string::npos) { err = "the part's path " + v + " has no extension"; return false; }
            if (!fb::set_string(b, p.pos + p.field_off(f), tagged(v, tag))) { err = "the part's path can't be changed"; return false; }
            break;
        }
    }
    return true;
}

// the palette with columns `cols[k]` coloured rgb[k] (lit rows as given, shaded rows darkened as that column's were)
bool palette_recolour(const Bytes &in, const std::map<int, std::array<int, 3>> &cols, Bytes &out, std::string &err) {
    Bntx bx;
    if (!bx.parse(in, err)) return false;
    std::vector<uint8_t> px;
    uint32_t w = 0, h = 0;
    if (!bx.rgba(0, 0, px, w, h, err)) return false;
    if (w < 32 || h < 2) { err = "an unexpected palette size"; return false; }
    for (auto &[col, rgb] : cols) {
        uint32_t x0 = (uint32_t)(col - 1) * w / 32, x1 = (uint32_t)col * w / 32;
        if (col < 1 || x1 > w) continue;
        for (int c = 0; c < 3; c++) {
            float lit = px[(x0 + 0 * w) * 4 + c], dark = px[(x0 + (h - 1) * w) * 4 + c];
            float ratio = lit > 4 ? std::clamp(dark / lit, 0.2f, 1.0f) : 0.65f;
            for (uint32_t y = 0; y < h; y++)
                for (uint32_t x = x0; x < x1; x++)
                    px[(y * w + x) * 4 + c] = (uint8_t)(y < h / 2 ? rgb[c] : std::clamp(rgb[c] * ratio, 0.0f, 255.0f));
        }
    }
    return bx.replaced(0, px.data(), w, h, out, err);
}

}  // namespace

std::vector<OutfitBase> za_outfit_bases(Game &g, const std::string &slot) {
    std::vector<OutfitBase> out;
    fb::NodeP root, groups;
    std::string err;
    if (!read_root(g, kData, data_shape(), root, err) || !read_root(g, kGroups, groups_shape(), groups, err)) return out;
    std::map<std::string, std::string> gname;
    for (const fb::NodeP &e : *list0(groups)) gname[nstr(*e, 0)] = nstr(*e, 2);
    for (const fb::NodeP &e : *list0(root)) {
        uint32_t k = (uint32_t)nnum(*e, 2);
        if (k >= 10 || (!slot.empty() && slot != kKinds[k].slot)) continue;
        OutfitBase b;
        b.variant = nstr(*e, 3), b.slot = kKinds[k].slot;
        b.name = text_of(g, gname[nstr(*e, 1)]), b.color = text_of(g, nstr(*e, 6));
        std::string c2 = text_of(g, nstr(*e, 7));
        if (!c2.empty() && c2 != b.color) b.color += " / " + c2;
        b.price = (int)nnum(*e, 9);
        out.push_back(b);
    }
    return out;
}

bool za_outfit_build(Game &g, const OutfitSet &set, OutfitResult &r, std::string &err) {
    for (const std::string &lang : languages(g.kind())) g.names().add(std::string("ik_message/dat/") + lang + "/common/dressup_item_name.dat");
    g.refresh_names();
    fb::NodeP data, groups, lineups;
    if (!read_root(g, kData, data_shape(), data, err) || !read_root(g, kGroups, groups_shape(), groups, err) ||
        !read_root(g, kLineups, lineup_shape(), lineups, err))
        return false;
    std::vector<fb::NodeP> &items = *list0(data), &grps = *list0(groups), &lus = *list0(lineups);
    std::set<uint32_t> ids;
    std::map<std::string, size_t> by_variant;
    for (size_t i = 0; i < items.size(); i++) ids.insert((uint32_t)nnum(*items[i], 0)), by_variant[nstr(*items[i], 3)] = i;
    uint32_t next_group = 0;
    for (const fb::NodeP &e : grps) next_group = std::max(next_group, (uint32_t)nnum(*e, 1) + 1);
    std::map<std::string, fb::NodeP> ccdatams;                       // (.ccdatam path -> its rebuilt root)
    std::map<std::string, Bytes> work;  // (every new / changed file: several items may change one .ccdata / .trmmt)
    auto get = [&](const std::string &p, Bytes *&b) {
        auto w = work.find(p);
        if (w == work.end()) {
            Bytes x;
            if (!read_orig(g, p, x, err)) return false;
            w = work.emplace(p, std::move(x)).first;
        }
        b = &w->second;
        return true;
    };
    std::set<std::string> keys;
    for (const OutfitItem &it : set.items) {
        if (it.key.empty() || !keys.insert(it.key).second) { err = "item \"" + it.key + "\": a key (unique) is needed"; return false; }
        // the base: its table entry (a body-shaped one by its female name, as the table has them)
        std::string base = it.base;
        if (base.size() > 3 && base[0] == 'p' && base[2] == '_') base = base.substr(3);
        auto bi = by_variant.find("p2_" + base);
        if (bi == by_variant.end()) bi = by_variant.find("p0_" + base);
        if (bi == by_variant.end()) { err = it.key + ": no item " + it.base + " in the clothing table"; return false; }
        const fb::WNode &src = *items[bi->second];
        uint32_t kind = (uint32_t)nnum(src, 2);
        if (kind >= 10) { err = it.key + ": an unknown kind"; return false; }
        const ZaKind &K = kKinds[kind];
        if (!it.slot.empty() && it.slot != K.slot) { err = it.key + ": " + it.base + " isn't a " + it.slot + " item"; return false; }
        std::string vname = nstr(src, 3);  // ("p2_upb0000_00_blousonshirt_normal_r00_c00")
        uint64_t h = fnv1a64(set.mod + "/" + it.key);
        std::string tag = "ls" + hex8((uint32_t)h);
        // its id: the base's kind and item digits (kind x 1,000,000 + item x 10,000), a look past the game's (90-99) and a
        // colour from its hash - the table is sorted by id (looked up by it), so the entry goes in its place
        uint32_t id = 0, item = (uint32_t)nnum(src, 0) / 10000;
        for (uint32_t n = 0; n < 900 && (!id || ids.count(id)); n++) {
            uint32_t x = (uint32_t)(h >> 8) + n * 7919u;
            id = item * 10000u + (90 + x % 10) * 100u + 1 + (x / 10) % 99;
        }
        if (ids.count(id)) { err = it.key + ": no free id beside " + std::to_string(item * 10000u); return false; }
        ids.insert(id);
        // its variant name: the base's item part + its own tag ("p2_upb0000_00_blousonshirt" + "_ls1234abcd")
        size_t cut = 0;
        for (int us = 0; us < 4 && cut != std::string::npos; us++) cut = vname.find('_', cut + 1);
        std::string item_part = cut == std::string::npos ? vname : vname.substr(0, cut);
        // the game builds the player from the variant NAME: <item>_<.trmmt variation>_<options> - "normal_r00_c00"
        // (r and c: the colour sets' options), "normal_07" / "tex_00_00" (one colour option); the item's own variation is
        // its tag, the options the base's
        std::string rest = cut == std::string::npos ? "" : vname.substr(cut + 1), suffix;
        {
            size_t l1 = rest.rfind('_');
            size_t l2 = l1 == std::string::npos || l1 == 0 ? std::string::npos : rest.rfind('_', l1 - 1);
            std::string last = l1 == std::string::npos ? rest : rest.substr(l1 + 1);
            std::string prev = l2 == std::string::npos ? "" : rest.substr(l2 + 1, l1 - l2 - 1);
            if (!last.empty() && last[0] == 'c' && !prev.empty() && prev[0] == 'r') suffix = prev + "_" + last;
            else suffix = last;
        }
        std::string new_var = item_part + "_" + tag + (suffix.empty() ? "" : "_" + suffix);
        std::string cc_var = tag + (suffix.empty() ? "" : "_" + suffix);  // (its .ccdata variant)
        // the .ccdatam line of the base: its .ccdata and the variant in it
        std::string cm = std::string("ik_chara/savm_pc/") + K.ccdatam + "/" + K.ccdatam + ".ccdatam";
        if (!ccdatams.count(cm)) {
            fb::NodeP root;
            if (!read_root(g, cm.c_str(), ccdatam_shape(), root, err)) return false;
            ccdatams[cm] = root;
        }
        std::vector<fb::NodeP> &cml = *list0(ccdatams[cm]);
        std::string ccd_rel, ccd_var;
        for (const fb::NodeP &e : cml)
            if (nstr(*e, 0) == vname) ccd_rel = nstr(*e, 1), ccd_var = nstr(*e, 2);
        if (ccd_rel.empty()) { err = it.key + ": " + vname + " isn't in " + cm; return false; }
        // (a custom model: a .ccdata of its own - sav_pc/<item>_<tag>/<item>_<tag>.ccdata - on a model folder of its own)
        bool custom = !it.model.empty() || !it.texture.empty();
        auto own = [&](const std::string &rel) {
            std::string d = path_dir(rel), folder = d.substr(0, d.size() - 1), f = rel.substr(d.size());
            size_t sl = folder.rfind('/');
            std::string parent = sl == std::string::npos ? "" : folder.substr(0, sl + 1), name = folder.substr(sl + 1);
            std::string stem = f.substr(0, f.rfind('.')), ext = f.substr(f.rfind('.'));
            return parent + name + "_" + tag + "/" + stem + "_" + tag + ext;
        };
        ImportScene scene, scene_f;
        if (!it.model.empty() && !load_import(it.model, scene, err)) { err = it.key + ": " + it.model + ": " + err; return false; }
        if (!it.model_female.empty() && !load_import(it.model_female, scene_f, err)) { err = it.key + ": " + it.model_female + ": " + err; return false; }
        std::string line_rel = custom ? own(ccd_rel) : ccd_rel;
        // (the look's name is <its .ccdata's folder>_<the variant there>: a custom model's folder has the tag too)
        if (custom) new_var = item_part + "_" + tag + "_" + cc_var;
        fb::NodeP line = fb::node();
        line->string(0, new_var).string(1, line_rel).string(2, cc_var);
        cml.push_back(line);
        // (the male body's own list - ik_chara/savm_pc/p1_<kind>/p1_<kind>.ccdatam, p1_ names and .ccdata: the game finds a
        // worn look by its name there; without the line a new look never loads)
        if (K.body) {
            auto p1 = [](std::string x) { for (size_t q; (q = x.find("p2_")) != std::string::npos;) x.replace(q, 3, "p1_"); return x; };
            std::string cm1 = p1(cm);
            if (g.find(fnv1a64(cm1)) < 0) { err = it.key + ": no " + cm1; return false; }
            if (!ccdatams.count(cm1)) {
                fb::NodeP root;
                if (!read_root(g, cm1.c_str(), ccdatam_shape(), root, err)) return false;
                ccdatams[cm1] = root;
            }
            fb::NodeP l1 = fb::node();
            l1->string(0, p1(new_var)).string(1, p1(line_rel)).string(2, cc_var);
            list0(ccdatams[cm1])->push_back(l1);
        }
        // each body's .ccdata / .trmmt / .trmtr / palette
        std::map<int, std::array<int, 3>> want;  // (layer 1-4 -> colour)
        for (int c = 0; c < 4; c++)
            if (it.rgb[c][0] >= 0) want[c + 1] = {it.rgb[c][0], it.rgb[c][1], it.rgb[c][2]};
        std::vector<std::string> bodies = {path_normalize(path_dir(cm) + ccd_rel)};
        if (K.body && bodies[0].find("/p2_") != std::string::npos) {
            std::string p1 = bodies[0];
            for (size_t q; (q = p1.find("p2_")) != std::string::npos;) p1.replace(q, 3, "p1_");
            if (g.find(fnv1a64(p1)) >= 0) bodies.push_back(p1);
        }
        for (const std::string &ccd : bodies) {
            std::string model, trmmt, old_var;
            std::map<std::string, int> opts;
            Bytes *cb = nullptr, *mb = nullptr;
            if (custom) {  // (the base's .ccdata copied as the item's own)
                Bytes x;
                if (!read_orig(g, ccd, x, err)) return false;
                cb = &(work[own(ccd)] = std::move(x));
            } else if (!get(ccd, cb)) return false;
            std::map<std::string, int> extra;  // (options = "name=value ...": the look's own option values)
            {
                std::istringstream os_(it.options);
                for (std::string tok; os_ >> tok;)
                    if (size_t eq = tok.find('='); eq != std::string::npos) extra[tok.substr(0, eq)] = std::atoi(tok.c_str() + eq + 1);
            }
            if (!ccdata_add(*cb, ccd, ccd_var, cc_var, K.code, tag, model, trmmt, old_var, opts, err, extra)) return false;
            std::string mdir = path_dir(model), mstem = model.substr(mdir.size(), model.size() - mdir.size() - 6);
            // (a custom model: its own .trmdl / .trmsh / .trmbf / .trmmt beside the base's in its folder - "<name>_<tag>.<ext>" -
            // sharing the skeleton and the textures; a model folder of its own never loads)
            if (custom && !ccdata_rename(*cb, K.code, tag, err)) { err = ccd + ": " + err; return false; }
            std::string trmtr_name = mstem + "_" + tag + ".trmtr", pal_name = mstem + "_" + tag + "_pal.bntx";
            std::string old_trmtr;
            std::map<std::string, std::map<std::string, std::map<std::string, std::vector<int>>>> sets;
            if (custom) {
                Bytes x;
                if (!read_orig(g, trmmt, x, err)) return false;
                mb = &(work[tagged(trmmt, tag)] = std::move(x));
            } else if (!get(trmmt, mb)) return false;
            if (!trmmt_add(*mb, trmmt, old_var, tag, trmtr_name, old_trmtr, sets, err)) return false;
            Bytes tr;
            if (!read_orig(g, old_trmtr, tr, err)) return false;
            std::vector<Material> mats;
            if (!parse_materials(tr, old_trmtr, mats, err)) return false;
            // the palette of the clothing's own materials (not the skin's) and the columns its layers use
            std::string pal_path;
            std::map<int, std::array<int, 3>> cols;
            for (const Material &m : mats) {
                auto t = m.textures.find("ColorTableMap");
                if (t == m.textures.end() || t->second.find("skin") != std::string::npos || m.name.find("skin") != std::string::npos) continue;
                if (pal_path.empty()) pal_path = t->second;
                if (t->second != pal_path) continue;
                for (auto &[layer, rgb] : want) {
                    std::string pn = "BaseColorIndex" + std::to_string(layer);
                    int idx = m.integer(pn, 0);
                    for (auto &[sname, smats] : sets) {  // (the base variant's options move the index)
                        auto o = opts.find(sname);
                        auto sm = smats.find(m.name);
                        if (o == opts.end() || sm == smats.end()) continue;
                        auto pv = sm->second.find(pn);
                        if (pv != sm->second.end() && o->second >= 0 && o->second < (int)pv->second.size()) idx = pv->second[(size_t)o->second];
                    }
                    if (idx > 0) cols[idx] = rgb;
                }
            }
            if (!want.empty() && pal_path.empty()) { err = it.key + ": " + model + " has no palette colours to change"; return false; }
            if (!want.empty()) {
                // the .trmtr's own spelling of the palette path (relative to it)
                std::string pal_rel;
                fb::Table tr_root = fb::Table::root({tr.data(), tr.size()});
                fb::Vec ms = tr_root.vec(1);
                for (uint32_t i = 0; i < ms.count && ms.fits(4) && pal_rel.empty(); i++) {
                    fb::Vec tx = ms.table(i).vec(2);
                    for (uint32_t t = 0; t < tx.count && tx.fits(4); t++)
                        if (std::string(tx.table(t).string(0)) == "ColorTableMap" &&
                            path_normalize(path_dir(old_trmtr) + std::string(tx.table(t).string(1))) == pal_path)
                            pal_rel = std::string(tx.table(t).string(1));
                }
                int changed = 0;
                if (!trmtr_repoint(tr, pal_rel, pal_name, changed, err)) return false;
                Bytes pb, np;
                if (!read_any(g, pal_path, pb, err) || !palette_recolour(pb, cols, np, err)) return false;
                work[mdir + pal_name] = std::move(np);
                char ln[200];
                std::snprintf(ln, sizeof ln, "  %s: %zu palette column(s), %d material(s)\n", ccd.substr(ccd.rfind('/') + 1).c_str(), cols.size(), changed);
                r.log += ln;
            }
            if (custom) {
                // the model's geometry (the body's own fit when given) into renamed copies of the .trmdl, its meshes and buffers
                const ImportScene *sc = !it.model_female.empty() && ccd.find("/p2_") != std::string::npos ? &scene_f
                                        : it.model.empty() ? nullptr : &scene;
                std::map<std::string, Bytes> mine;  // (the base's path -> new contents)
                if (sc) {
                    ImportOptions opt;
                    ImportResult ir;
                    if (!import_model(g, model, *sc, opt, ir, err)) { err = it.key + ": " + err; return false; }
                    for (const std::string &n : ir.notes) r.log += "    " + n + "\n";
                    for (auto &[path, bytes] : ir.files) {
                        std::string ext = path.substr(path.rfind('.'));
                        if (path_dir(path) != mdir || (ext != ".trmsh" && ext != ".trmbf" && ext != ".trmdl")) {
                            r.log += "    (" + path + " left out: only the meshes are the item's own)\n";
                            continue;
                        }
                        mine[path] = std::move(bytes);
                    }
                }
                if (!it.texture.empty() && !za_retexture(g, tr, mdir, mdir, mstem + "_" + tag, it.texture, work, r.log, err)) { err = it.key + ": " + err; return false; }
                auto load = [&](const std::string &p, Bytes &out) {
                    auto m = mine.find(p);
                    if (m != mine.end()) { out = m->second; return true; }
                    return read_orig(g, p, out, err);
                };
                Bytes mdl;
                if (!load(model, mdl)) return false;
                std::map<std::string, std::string> meshes;  // (.trmsh name -> its own)
                for (const std::string &n : names_with(mdl, ".trmsh")) meshes[n] = tagged(n, tag);
                fb_rename(mdl, meshes);
                work[tagged(model, tag)] = std::move(mdl);
                int n_files = 1;
                for (auto &[ms, ms_new] : meshes) {
                    Bytes sh;
                    if (!load(mdir + ms, sh)) return false;
                    std::map<std::string, std::string> bufs;
                    for (const std::string &n : names_with(sh, ".trmbf")) bufs[n] = tagged(n, tag);
                    fb_rename(sh, bufs);
                    work[mdir + ms_new] = std::move(sh);
                    for (auto &[bf, bf_new] : bufs) {
                        Bytes bb;
                        if (!load(mdir + bf, bb)) return false;
                        work[mdir + bf_new] = std::move(bb);
                    }
                    n_files += 1 + (int)bufs.size();
                }
                r.log += "  " + ccd.substr(ccd.rfind('/') + 1) + ": model " + tagged(model, tag) + " (" + std::to_string(n_files) +
                         " files, " + std::to_string(mine.size()) + " imported)\n";
            }
            work[mdir + trmtr_name] = std::move(tr);
        }
        // its table entry
        fb::NodeP e = std::make_shared<fb::WNode>(src);
        snum(*e, 0, id, 4);
        sstr(*e, 3, new_var);
        if (it.price >= 0) snum(*e, 9, (uint32_t)it.price, 4);
        snum(*e, 10, 9000 + (uint32_t)(h % 900), 4);  // (sorted after the game's)
        if (!it.color_name.empty()) {
            std::string cl = "ls_" + hex8((uint32_t)h) + "_color";
            name_line(g, cl, it.color_name);
            sstr(*e, 6, cl), sstr(*e, 7, "dressup_item_color_null");
        }
        if (!it.name.empty()) {  // (a name of its own: a group of its own)
            std::string gn = std::string(K.code) + "_" + tag, gl = "ls_" + hex8((uint32_t)h) + "_name";
            name_line(g, gl, it.name);
            fb::NodeP gr = fb::node();
            gr->string(0, gn).u32(1, next_group++).string(2, gl);
            grps.push_back(gr);
            sstr(*e, 1, gn);
            snum(*e, 8, 1, 1);  // (its group's own representative)
        } else {
            fb::raw_erase(*e, 8);
        }
        items.push_back(e);
        // sold where the base is (or in the named lineup)
        int sold = 0;
        uint32_t base_id = (uint32_t)nnum(src, 0);
        if (it.shop)
            for (const fb::NodeP &lu : lus) {
                std::vector<fb::NodeP> *li = nullptr;
                for (fb::Field &f : lu->fields)
                    if (f.id == 1 && f.kind == fb::Field::Tables) li = &f.tables;
                if (!li) continue;
                bool has = it.lineup.empty() ? false : nstr(*lu, 0) == it.lineup;
                for (const fb::NodeP &x : *li) has |= it.lineup.empty() && (uint32_t)nnum(*x, 0) == base_id;
                if (!has) continue;
                fb::NodeP cond = fb::node(), l2 = fb::node(), l1 = fb::node(), ent = fb::node();
                cond->string(0, "force_condition");
                l2->tables(0, {cond});
                l1->tables(0, {l2});
                ent->u32(0, id).tables(1, {l1});
                li->push_back(ent);
                sold++;
            }
        OutfitBuilt ob;
        ob.key = it.key, ob.slot = K.slot, ob.index = id, ob.save_block = K.block, ob.start = it.start;
        ob.names[0] = K.body ? "p1" + new_var.substr(2) : new_var, ob.names[1] = new_var;
        ob.hash[0] = fnv1a64(ob.names[0]), ob.hash[1] = fnv1a64(ob.names[1]);
        r.built.push_back(ob);
        char ln[300];
        std::snprintf(ln, sizeof ln, "%s: %s, %s id %u, in %d shop lineup(s)\n", it.key.c_str(), new_var.c_str(), K.slot, id, sold);
        r.log += ln;
    }
    // the rebuilt tables and every new / changed file into the mod
    std::stable_sort(items.begin(), items.end(), [](const fb::NodeP &a, const fb::NodeP &b) { return nnum(*a, 0) < nnum(*b, 0); });
    work[kData] = fb::build(*data);
    work[kGroups] = fb::build(*groups);
    work[kLineups] = fb::build(*lineups);
    for (auto &[p, root] : ccdatams) work[p] = fb::build(*root);
    for (auto &[p, b] : work) g.names().add(p);
    for (const std::string &lang : languages(g.kind())) g.names().add(std::string("ik_message/dat/") + lang + "/common/dressup_item_name.dat");
    g.refresh_names();
    for (auto &[p, b] : work) {
        if (!g.put_mod_file(p, p, b, err)) return false;
        r.files.push_back(p);
    }
    if (!messages().save(g, err)) return false;
    return g.update_mod_trpfd(err);
}

bool za_trmmt_roundtrip(const Bytes &in, Bytes &out) {  // (research: the .trmmt rebuilt with the shape, nothing added)
    fb::NodeP root = fb::raw_read(fb::Table::root({in.data(), in.size()}), trmmt_shape());
    out = fb::build(*root);
    return true;
}

std::string za_grant_lua() {  // (the grant script's Z-A part: see tools/outfits/studio_outfits.lua)
    return R"LUA(-- Z-A 2.0.2: the owned-items object (vtables 0x7003d5a228 / 0x7003d5a278): +0x20 points at one array of {u32 id,
-- u32 flags} records (empty: id 0xFFFF), each kind's list a range of it (the save's per-kind blocks, written from it)
local ZA_VT1, ZA_VT2 = 0x7003d5a228, 0x7003d5a278
local ZA_RANGE = {overall = {0, 3000}, legwear = {3000, 700}, shoes = {3700, 400}, gloves = {4100, 200}, bag = {4300, 200},
  hat = {4500, 600}, glasses = {5400, 300}, accessory = {5700, 300}, bottom = {6000, 5300}, top = {11300, 4800}}
local za_obj
local function za_find()
  if za_obj and mem.u64(za_obj) == ZA_VT1 and mem.u64(za_obj + 8) == ZA_VT2 then return za_obj end
  za_obj = nil
  local r = mem.find(HEAP_LO, HEAP_HI, string.pack("<I8I8", ZA_VT1, ZA_VT2), 2) or {}
  if #r == 1 then za_obj = r[1] end
  return za_obj
end
function grant_za(g)
  local o, rg = za_find(), ZA_RANGE[g[1]]
  if not o or not rg then return false end
  local a = mem.u64(o + 0x20)
  if not a then return false end
  local free
  for i = rg[1], rg[1] + rg[2] - 1 do
    local id = mem.u32(a + i * 8)
    if id == g[2] then return false end
    if id == 0xffff and not free then free = i end
  end
  if not free then return false end
  mem.w32(a + free * 8 + 4, 0x11)
  mem.w32(a + free * 8, g[2])
  return true
end)LUA";
}

}  // namespace ls
