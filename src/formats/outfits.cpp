#include "outfits.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "../fb/builder.h"
#include "../fb/flatbuf.h"
#include "../fb/raw.h"
#include "message.h"
#include "npc.h"

namespace ls {

// ---- the set's file (mods/<mod>/outfits.ini): [item <key>] sections, key = value lines
static std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static bool yes(const std::string &v) { return v == "1" || v == "yes" || v == "true" || v == "on"; }

bool OutfitSet::load(const std::string &ini, std::string &err) {
    std::ifstream in(ini);
    if (!in) { err = "can't read " + ini; return false; }
    items.clear();
    OutfitItem *it = nullptr;
    for (std::string line; std::getline(in, line);) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') {
            std::string h = trim(line.substr(1, line.find(']') - 1));
            if (h.rfind("item ", 0) == 0) items.push_back({}), it = &items.back(), it->key = trim(h.substr(5));
            else it = nullptr;
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (!it) {
            if (k == "mod") mod = v;
            continue;
        }
        if (k == "slot") it->slot = v;
        else if (k == "base") it->base = v;
        else if (k == "name") it->name = v;
        else if (k == "color_name") it->color_name = v;
        else if (k == "price") it->price = std::atoi(v.c_str());
        else if (k == "shop") it->shop = yes(v);
        else if (k == "lineup") it->lineup = v;
        else if (k == "start") it->start = yes(v);
        else if (k == "model") it->model = v;
        else if (k == "texture") it->texture = v;
        else if (k.size() == 6 && k.rfind("color", 0) == 0 && k[5] >= '1' && k[5] <= '4') {
            int c = k[5] - '1', r = -1, g = -1, b = -1;
            if (std::sscanf(v.c_str(), "%d %d %d", &r, &g, &b) == 3) it->rgb[c][0] = r, it->rgb[c][1] = g, it->rgb[c][2] = b;
        }
    }
    return true;
}

bool OutfitSet::save(const std::string &ini, std::string &err) const {
    std::ostringstream o;
    o << "# Legends Studio Outfit Builder: the mod's new clothes (Tools > Outfit Builder, or legends-studio-cli outfits)\n";
    o << "mod = " << mod << "\n";
    for (const OutfitItem &it : items) {
        o << "\n[item " << it.key << "]\nslot = " << it.slot << "\nbase = " << it.base << "\n";
        if (!it.name.empty()) o << "name = " << it.name << "\n";
        if (!it.color_name.empty()) o << "color_name = " << it.color_name << "\n";
        if (it.price >= 0) o << "price = " << it.price << "\n";
        for (int c = 0; c < 4; c++)
            if (it.rgb[c][0] >= 0) o << "color" << c + 1 << " = " << it.rgb[c][0] << " " << it.rgb[c][1] << " " << it.rgb[c][2] << "\n";
        o << "shop = " << (it.shop ? "yes" : "no") << "\n";
        if (!it.lineup.empty()) o << "lineup = " << it.lineup << "\n";
        o << "start = " << (it.start ? "yes" : "no") << "\n";
        if (!it.model.empty()) o << "model = " << it.model << "\n";
        if (!it.texture.empty()) o << "texture = " << it.texture << "\n";
    }
    std::string s = o.str();
    if (!write_file(ini, (const uint8_t *)s.data(), s.size())) { err = "can't write " + ini; return false; }
    return true;
}

std::vector<OutfitBase> za_outfit_bases(Game &g, const std::string &slot);  // (outfits_za.cpp)
bool za_outfit_build(Game &g, const OutfitSet &set, OutfitResult &r, std::string &err);

// ---- Arceus
namespace {

const char *const kPlaTables[2] = {"bin/chara/table/dressup_table_p1.bin", "bin/chara/table/dressup_table_p2.bin"};
const char *const kPlaNames = "bin/message/English/common/dressup_item_name.dat";

struct PlaKind {
    const char *slot, *code;  // (the name's kind code: p1_<code>0003_...)
    int model_field;          // (the table field naming its model)
    uint32_t block;           // (the save's unlock block: one u8 per index)
    uint32_t cap;             // (its size)
};
const PlaKind kPlaKinds[] = {
    {"hat", "hdw", 31, 0x3ADB8A98, 200},     {"top", "tps", 32, 0x82D57F17, 200},   {"bottom", "btm", 33, 0x11B37EC9, 200},
    {"overall", "drs", 34, 0x45851092, 100}, {"shoes", "ftw", 35, 0x636A5ABD, 200}, {"glasses", "eye", 30, 0x58AB6233, 100},
};
const PlaKind *pla_kind_code(const std::string &variant) {  // ("p1_tps0003_00_kimono_purple" / "tps0003_...")
    std::string v = variant.size() > 3 && variant[0] == 'p' && variant[2] == '_' ? variant.substr(3) : variant;
    for (const PlaKind &k : kPlaKinds)
        if (v.compare(0, 3, k.code) == 0) return &k;
    return nullptr;
}
const PlaKind *pla_kind_slot(const std::string &slot) {
    for (const PlaKind &k : kPlaKinds)
        if (slot == k.slot) return &k;
    return nullptr;
}

// the entry's offset fields (strings); everything else is inline (u64 hashes 3 5 9 25 26, u32 numbers, u8 50)
fb::RawShape pla_entry_shape() {
    fb::RawShape s;
    for (int f : {0, 1, 2, 4, 6, 10, 15, 20, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
                  49, 52, 53})
        s.str(f);
    return s;
}
fb::RawShape pla_table_shape() { return fb::RawShape().tabs(0, pla_entry_shape()); }

std::string node_str(const fb::WNode &n, int id) {
    for (const fb::Field &f : n.fields)
        if (f.id == id && f.kind == fb::Field::String) return f.str;
    return "";
}
uint64_t node_num(const fb::WNode &n, int id) {
    for (const fb::Field &f : n.fields)
        if (f.id == id && f.kind == fb::Field::Scalar) {
            uint64_t v = 0;
            std::memcpy(&v, f.raw.data(), std::min<size_t>(8, f.raw.size()));
            if (f.raw.size() < 8) v &= (1ull << (8 * f.raw.size())) - 1;
            return v;
        }
    return 0;
}
void set_num(fb::WNode &n, int id, uint64_t v, size_t size) {
    fb::Field f;
    f.kind = fb::Field::Scalar, f.id = id, f.align = size;
    f.raw.resize(size);
    std::memcpy(f.raw.data(), &v, size);
    fb::raw_set(n, std::move(f));
}
void set_str(fb::WNode &n, int id, const std::string &s) {
    fb::Field f;
    f.kind = fb::Field::String, f.id = id, f.str = s;
    fb::raw_set(n, std::move(f));
}

struct PlaTable {
    fb::NodeP root;
    std::vector<fb::NodeP> *entries = nullptr;
    std::map<std::string, size_t> by_name;
};
bool pla_read(Game &g, int body, PlaTable &t, std::string &err) {
    int fi = g.find(fnv1a64(kPlaTables[body]));
    Bytes b;
    if (fi < 0 || !g.read_original(g.files()[(size_t)fi], b, err)) { err = std::string("can't read ") + kPlaTables[body]; return false; }
    fb::Table r = fb::Table::root({b.data(), b.size()});
    if (!r.ok) { err = std::string(kPlaTables[body]) + ": not a table"; return false; }
    t.root = fb::raw_read(r, pla_table_shape());
    for (fb::Field &f : t.root->fields)
        if (f.id == 0 && f.kind == fb::Field::Tables) t.entries = &f.tables;
    if (!t.entries) { err = std::string(kPlaTables[body]) + ": no item list"; return false; }
    for (size_t i = 0; i < t.entries->size(); i++) t.by_name[node_str(*(*t.entries)[i], 0)] = i;
    return true;
}

std::string hex8(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

// a line in dressup_item_name.dat in every language (its label new, or its text replaced when the label is there)
void pla_name_line(Game &g, const std::string &label, const std::string &text) {
    for (const std::string &lang : languages(g.kind())) {
        std::string p = lang == "English" ? kPlaNames : message_in(g, kPlaNames, lang);
        if (p.empty()) continue;
        MsgFile *m = messages().get(g, p);
        if (!m) continue;
        int i = m->find(label);
        if (i >= 0) messages().set(p, (size_t)i, text);
        else messages().add_line(g, p, label, text);
    }
}
std::string pla_text(Game &g, uint64_t label) {
    MsgFile *m = messages().get(g, kPlaNames);
    int i = m ? m->find(label) : -1;
    return i >= 0 ? m->lines[(size_t)i].text : "";
}

bool pla_build(Game &g, const OutfitSet &set, OutfitResult &r, std::string &err) {
    for (const char *t : kPlaTables) g.names().add(t);
    for (const std::string &lang : languages(g.kind())) g.names().add("bin/message/" + lang + "/common/dressup_item_name.dat");
    g.refresh_names();
    PlaTable t[2];
    if (!pla_read(g, 0, t[0], err) || !pla_read(g, 1, t[1], err)) return false;
    // the indices in use per kind (both bodies)
    std::map<std::string, std::set<uint32_t>> used;
    for (int b = 0; b < 2; b++)
        for (const fb::NodeP &e : *t[b].entries)
            if (const PlaKind *k = pla_kind_code(node_str(*e, 0))) used[k->code].insert((uint32_t)node_num(*e, 8));
    std::set<std::string> keys;
    struct Grant { uint32_t block, index; };
    std::vector<Grant> grants;
    for (const OutfitItem &it : set.items) {
        if (it.key.empty() || !keys.insert(it.key).second) { err = "item \"" + it.key + "\": a key (unique) is needed"; return false; }
        std::string base = it.base.size() > 3 && it.base[0] == 'p' && it.base[2] == '_' ? it.base.substr(3) : it.base;
        const PlaKind *k = pla_kind_code(base);
        if (!k) { err = it.key + ": base \"" + it.base + "\" isn't a hat, top, bottom, overall, shoes or glasses item"; return false; }
        if (!it.slot.empty() && pla_kind_slot(it.slot) != k) { err = it.key + ": base " + it.base + " isn't a " + it.slot + " item"; return false; }
        size_t bi[2];
        for (int b = 0; b < 2; b++) {
            auto f = t[b].by_name.find(std::string(b ? "p2_" : "p1_") + base);
            if (f == t[b].by_name.end()) { err = it.key + ": no " + (b ? "p2_" : "p1_") + base + " in " + kPlaTables[b]; return false; }
            bi[b] = f->second;
        }
        uint64_t h = fnv1a64(set.mod + "/" + it.key);
        // a free index of its kind: from the item's hash (the same every build, whatever other items the mod has)
        std::set<uint32_t> &u = used[k->code];
        uint32_t lo = u.empty() ? 0 : *u.rbegin() + 1;
        if (lo >= k->cap) { err = it.key + ": no free " + it.slot + " index (the save has " + std::to_string(k->cap) + ")"; return false; }
        uint32_t idx = lo + (uint32_t)(h % (k->cap - lo));
        for (uint32_t n = 0; u.count(idx) && n < k->cap; n++) idx = idx + 1 < k->cap ? idx + 1 : lo;
        if (u.count(idx)) { err = it.key + ": every " + std::string(k->slot) + " index is taken"; return false; }
        u.insert(idx);
        std::string tag = "ls" + hex8((uint32_t)h);
        std::string name_label = "ls_" + hex8((uint32_t)h) + "_name", color_label = "ls_" + hex8((uint32_t)h) + "_color";
        OutfitBuilt ob;
        ob.key = it.key, ob.index = idx, ob.save_block = k->block;
        for (int b = 0; b < 2; b++) {
            const fb::WNode &src = *(*t[b].entries)[bi[b]];
            fb::NodeP e = std::make_shared<fb::WNode>(src);
            // the name: the base's model part ("p1_tps0003_00_kimono") + its own colour part
            std::string bn = node_str(src, 0);
            size_t cut = 0;
            for (int us = 0; us < 4 && cut != std::string::npos; us++) cut = bn.find('_', cut + 1);
            std::string nm = (cut == std::string::npos ? bn : bn.substr(0, cut)) + "_" + tag;
            set_str(*e, 0, nm);
            ob.names[b] = nm, ob.hash[b] = fnv1a64(nm);
            set_num(*e, 8, idx, 4);
            if (it.price >= 0) set_num(*e, 7, (uint32_t)it.price, 4);
            static const int col_f[3] = {11, 16, 21};
            for (int c = 0; c < 3; c++)
                if (it.rgb[c][0] >= 0)
                    for (int j = 0; j < 3; j++) set_num(*e, col_f[c] + j, (uint32_t)std::clamp(it.rgb[c][j], 0, 255), 4);
            if (!it.name.empty()) set_num(*e, 3, fnv1a64(name_label), 8);
            if (!it.color_name.empty()) set_num(*e, 5, fnv1a64(color_label), 8);
            if (!it.lineup.empty()) set_num(*e, 9, fnv1a64(it.lineup), 8);
            if (!it.shop) set_num(*e, 9, fnv1a64("FSYS_LS_OUTFIT_NOT_SOLD"), 8);  // (a flag never set: not in the shop)
            t[b].entries->push_back(e);
        }
        if (!it.name.empty()) pla_name_line(g, name_label, it.name);
        if (!it.color_name.empty()) pla_name_line(g, color_label, it.color_name);
        if (it.start) grants.push_back({k->block, idx});
        if (!it.model.empty()) r.log += it.key + ": custom models - see outfit_custom_model (not in this build step)\n";
        char line[256];
        std::snprintf(line, sizeof line, "%s: %s / %s, %s index %u\n", it.key.c_str(), ob.names[0].c_str(), ob.names[1].c_str(), k->slot, idx);
        r.log += line;
        r.built.push_back(ob);
    }
    for (int b = 0; b < 2; b++) {
        Bytes out = fb::build(*t[b].root);
        if (!g.put_mod_file(kPlaTables[b], kPlaTables[b], out, err)) return false;
        r.files.push_back(kPlaTables[b]);
    }
    if (!messages().save(g, err)) return false;
    (void)grants;
    return true;
}

}  // namespace

const std::vector<std::string> &outfit_slots(GameKind k) {
    static const std::vector<std::string> pla = {"hat", "top", "bottom", "overall", "shoes", "glasses"};
    static const std::vector<std::string> za = {"top", "bottom", "overall", "hat", "glasses", "gloves", "legwear", "shoes", "bag", "accessory"};
    return k == GameKind::Arceus ? pla : za;
}

std::vector<OutfitBase> outfit_bases(Game &g, const std::string &slot) {
    std::vector<OutfitBase> out;
    if (g.kind() == GameKind::ZA) return za_outfit_bases(g, slot);
    if (g.kind() == GameKind::Arceus) {
        PlaTable t[2];
        std::string err;
        if (!pla_read(g, 0, t[0], err) || !pla_read(g, 1, t[1], err)) return out;
        for (const fb::NodeP &e : *t[0].entries) {
            std::string n = node_str(*e, 0);
            const PlaKind *k = pla_kind_code(n);
            if (!k || (!slot.empty() && slot != k->slot) || !t[1].by_name.count("p2_" + n.substr(3))) continue;
            OutfitBase b;
            b.variant = n.substr(3), b.slot = k->slot;
            b.name = pla_text(g, node_num(*e, 3)), b.color = pla_text(g, node_num(*e, 5));
            b.price = (int)node_num(*e, 7);
            static const int col_f[3] = {11, 16, 21};
            for (int c = 0; c < 3; c++)
                for (int j = 0; j < 3; j++) b.rgb[c][j] = (int)node_num(*e, col_f[c] + j);
            out.push_back(b);
        }
    }
    return out;
}

bool outfit_build(Game &g, const OutfitSet &set, OutfitResult &r, std::string &err) {
    if (set.mod.empty()) { err = "the set needs the mod's name"; return false; }
    if (g.mod().empty()) { err = "no mod to write into"; return false; }
    if (g.kind() == GameKind::Arceus) return pla_build(g, set, r, err);
    return za_outfit_build(g, set, r, err);
}

}  // namespace ls
