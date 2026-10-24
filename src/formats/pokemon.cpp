#include "pokemon.h"

#include <algorithm>
#include <cstring>

#include "../fb/doc.h"
#include "../fb/flatbuf.h"
#include "message.h"
#include "model.h"

namespace ls {

PokemonData &pokemon_data() {
    static PokemonData d;
    return d;
}

namespace {

bool read_path(Game &g, const std::string &p, Bytes &out) {
    int i = g.find(fnv1a64(p));
    std::string err;
    return i >= 0 && g.read(g.files()[i], out, err);
}

struct Table { fb::Schema schema; fb::Doc doc; };

bool load_table(Game &g, const std::string &bin, Table &t, std::string &err) {
    Bytes b, sb;
    if (!read_path(g, bin, b) || !read_path(g, bin.substr(0, bin.size() - 4) + ".bfbs", sb)) { err = "no " + bin; return false; }
    return t.schema.parse(sb.data(), sb.size(), err) && t.doc.read(t.schema, b.data(), b.size(), err);
}

const fb::DVal *fld(const fb::Doc &d, const fb::DVal &t, const char *name) {
    const fb::RField *f = d.field_of(t, name);
    return f ? t.field(f->id) : nullptr;
}
std::string str(const fb::Doc &d, const fb::DVal &t, const char *name) {
    const fb::DVal *v = fld(d, t, name);
    return v && v->kind == fb::DVal::String ? v->str : "";
}
int num(const fb::Doc &d, const fb::DVal &t, const char *name, int def = 0) {
    const fb::DVal *v = fld(d, t, name);
    int32_t x = def;
    if (v && v->kind == fb::DVal::Scalar && v->raw.size() == 4) std::memcpy(&x, v->raw.data(), 4);
    return x;
}

}  // namespace

bool PokemonData::load(Game &g, std::string &err) {
    if (loaded_) return true;
    loaded_ = true;
    if (g.kind() != GameKind::ZA) return true;
    Table enc, spn;
    if (load_table(g, "world/ik_data/field/pokemon/encount_data/encount_data/encount_data_array.bin", enc, err)) {
        const fb::Doc &d = enc.doc;
        const fb::DVal *vals = fld(d, d.root, "values");
        for (size_t i = 0; vals && i < vals->items.size(); i++)
            if (const fb::DVal *rows = fld(d, vals->items[i], "root"))
                for (const fb::DVal &e : rows->items) {
                    Encounter x;
                    x.species = num(d, e, "devNo"), x.form = num(d, e, "formNo");
                    x.min_level = num(d, e, "minLevel"), x.max_level = num(d, e, "maxLevel");
                    encount_[str(d, e, "id")] = x;
                }
    }
    if (!load_table(g, "world/ik_data/field/pokemon_spawner/pokemon_spawner_data/pokemon_spawner_data_array.bin", spn, err)) return false;
    const fb::Doc &d = spn.doc;
    const fb::DVal *vals = fld(d, d.root, "values");
    for (size_t i = 0; vals && i < vals->items.size(); i++) {
        const fb::DVal *rows = fld(d, vals->items[i], "root");
        for (size_t k = 0; rows && k < rows->items.size(); k++) {
            const fb::DVal &e = rows->items[k];
            PokemonSpawn s;
            s.id = str(d, e, "id");
            if (const fb::DVal *el = fld(d, e, "encountDataInfoList"))
                for (const fb::DVal &x : el->items) {
                    auto it = encount_.find(str(d, x, "encountDataId"));
                    if (it == encount_.end()) continue;
                    Encounter en = it->second;
                    en.weight = num(d, x, "weight", 1);
                    s.encounters.push_back(en);
                }
            if (const fb::DVal *ac = fld(d, e, "activationCondition"))  // (as the NPC spawners': for the story filter)
                for (const fb::DVal &c : ac->items)
                    if (const fb::DVal *el = fld(d, c, "element"))
                        for (const fb::DVal &x : el->items) {
                            std::vector<NpcCond> any;
                            if (const fb::DVal *ps = fld(d, x, "param"))
                                for (const fb::DVal &p : ps->items) {
                                    NpcCond nc;
                                    nc.name = str(d, p, "condition");
                                    nc.op = num(d, p, "op");
                                    if (const fb::DVal *pa = fld(d, p, "param"))
                                        for (const fb::DVal &v : pa->items) nc.params.push_back(v.kind == fb::DVal::String ? v.str : fb::scalar_text(v.base, v.raw.data()));
                                    std::string t = nc.name;
                                    if (t.size() > 10 && t.compare(t.size() - 10, 10, "_condition") == 0) t.resize(t.size() - 10);
                                    for (const std::string &v : nc.params) t += " " + v;
                                    if (t != "force") s.when_text += (s.when_text.empty() ? "" : ", ") + t;
                                    any.push_back(std::move(nc));
                                }
                            if (!any.empty()) s.when.elements.push_back(std::move(any));
                        }
            if (const fb::DVal *ol = fld(d, e, "appearanceSpawnerObjectInfoList"))
                for (const fb::DVal &o : ol->items) {
                    PokemonSpawn so = s;
                    if (const fb::DVal *ai = fld(d, o, "appearanceInfo")) so.min_count = num(d, *ai, "minCount", 1), so.max_count = num(d, *ai, "maxCount", 1);
                    std::string on = str(d, o, "objectName");
                    if (!on.empty()) spawns_[on] = std::move(so);
                }
        }
    }
    return true;
}

const PokemonSpawn *PokemonData::by_object(const std::string &name) const {
    auto it = spawns_.find(name);
    return it == spawns_.end() ? nullptr : &it->second;
}

std::vector<PokemonSpawn> PokemonData::arceus_area(Game &g, const std::string &area) {
    std::vector<PokemonSpawn> out;
    Bytes eb, sb;
    std::string base = area;
    if (size_t s = base.find("_s"); s != std::string::npos) base.resize(s);  // (ha_area00_s01: ha_area00's table)
    if (!read_path(g, "bin/encount/" + base + "/encount_data.bin", eb) ||
        !read_path(g, "bin/field/param/placement/" + area + "/spawner/spawner_data.bin", sb))
        return out;
    std::map<uint64_t, std::vector<int>> tables;
    {
        fb::Table r = fb::Table::root(fb::Buf{eb.data(), eb.size()});
        fb::Vec v = r.vec(0);
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            fb::Table t = v.table(i);
            fb::Vec sl = t.vec(3);
            std::vector<int> sp;
            for (uint32_t k = 0; k < sl.count && sl.fits(4); k++) sp.push_back((int)sl.table(k).scalar<uint32_t>(0));
            tables[t.scalar<uint64_t>(0)] = sp;
        }
    }
    fb::Table r = fb::Table::root(fb::Buf{sb.data(), sb.size()});
    fb::Vec v = r.vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
        fb::Table t = v.table(i);
        fb::Vec pl = t.vec(2);
        if (!pl.count || !pl.fits(4)) continue;
        fb::Table pt = pl.table(0).table(7);
        PokemonSpawn s;
        for (int c = 0; c < 3; c++) s.pos[c] = pt.scalar<float>(c, 0);
        s.radius = t.scalar<float>(4, 0);
        s.id = std::to_string(t.scalar<uint64_t>(0));
        fb::Vec el = t.vec(20);
        std::map<int, int> count;  // (species -> slots: a table lists one per slot)
        for (uint32_t k = 0; k < el.count && el.fits(4); k++) {
            auto it = tables.find(el.table(k).scalar<uint64_t>(0));
            if (it != tables.end()) for (int sp : it->second) count[sp]++;
        }
        for (auto &[sp, n] : count) {
            Encounter e;
            e.species = sp, e.weight = n;
            s.encounters.push_back(e);
        }
        std::sort(s.encounters.begin(), s.encounters.end(), [](const Encounter &a, const Encounter &b) { return a.weight > b.weight; });
        if (!s.encounters.empty()) out.push_back(std::move(s));
    }
    return out;
}

void PokemonData::read_catalog(Game &g) {
    catalog_read_ = true;
    Bytes b;
    bool za = g.kind() == GameKind::ZA;
    if (!read_path(g, za ? "ik_pokemon/catalog/catalog/poke_resource_table.trpmcatalog" : "bin/pokemon/table/poke_resource_table.trpmcatalog", b)) return;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec v = r.vec(1);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
        fb::Table e = v.table(i), k = e.table(0);
        std::string m(e.string(1));
        if (m.empty()) continue;
        if (za) m = "ik_pokemon/data/" + m;
        uint32_t key = (uint32_t)k.scalar<uint16_t>(0) << 16 | k.scalar<uint16_t>(1);
        if (!catalog_.count(key) || !k.scalar<uint8_t>(2)) catalog_[key] = m;  // (gender / variant 0 first)
    }
}

bool PokemonData::part(Game &g, int species, int form, NpcPart &out) {
    if (!catalog_read_) read_catalog(g);
    char id[32];
    std::snprintf(id, sizeof id, "pm%04d_%02d_00", species, form);
    std::string dir, model, idle;
    auto c = catalog_.find((uint32_t)species << 16 | (uint32_t)form);
    if (c == catalog_.end()) {  // (the form not catalogued - Arceus lists only the Hisuian form of some: its first form)
        c = catalog_.lower_bound((uint32_t)species << 16);
        if (c != catalog_.end() && c->first >> 16 != (uint32_t)species) c = catalog_.end();
    }
    if (c != catalog_.end()) {
        model = c->second;
        std::string stem = model.substr(model.rfind('/') + 1);
        stem.resize(stem.size() > 6 ? stem.size() - 6 : 0);
        dir = path_dir(model);
        if (g.kind() == GameKind::Arceus && dir.size() > 4 && dir.compare(dir.size() - 4, 4, "mdl/") == 0) idle = dir.substr(0, dir.size() - 4) + "anm/";
        else idle = dir;
        idle += stem + "_00000_defaultwait01_loop.tranm";
    } else if (g.kind() == GameKind::ZA) {
        dir = std::string("ik_pokemon/data/pm") + std::string(id + 2, 4) + "/" + id + "/";
        model = dir + id + ".trmdl", idle = dir + id + "_00000_defaultwait01_loop.tranm";
    } else {
        dir = std::string("bin/pokemon/pm") + std::string(id + 2, 4) + "/" + id + "/";
        model = dir + "mdl/" + id + ".trmdl", idle = dir + "anm/" + id + "_00000_defaultwait01_loop.tranm";
    }
    auto has = [&](const std::string &p) {
        uint64_t h = fnv1a64(p);
        auto it = have_.find(h);
        if (it != have_.end()) return it->second;
        return have_[h] = g.find(h) >= 0;
    };
    if (!has(idle)) {  // (not the usual name: the one the motion's resource list (<model>_base.tracr) names)
        std::string anm = path_dir(idle), stem = model.substr(model.rfind('/') + 1);
        stem.resize(stem.size() > 6 ? stem.size() - 6 : 0);
        Bytes rb;
        if (read_path(g, anm + stem + "_base.tracr", rb)) {
            std::string cur, pick;
            for (size_t i = 0; i <= rb.size(); i++) {  // (its strings)
                char ch = i < rb.size() ? (char)rb[i] : 0;
                if (ch >= 0x20 && ch < 0x7f) { cur += ch; continue; }
                if (cur.size() > 24 && cur.compare(cur.size() - 24, 24, "defaultwait01_loop.tranm") == 0 && (pick.empty() || cur.find("_00000_") != std::string::npos))
                    pick = cur;
                cur.clear();
            }
            if (!pick.empty() && has(anm + pick)) idle = anm + pick;
        }
    }
    if (!has(model)) {
        if (form) return part(g, species, 0, out);  // (a form without its own model: the base one)
        return false;
    }
    out = NpcPart();
    out.model = model;
    if (has(idle)) out.idle = idle;
    return true;
}

std::string PokemonData::name(Game &g, int species) {
    std::string f = g.kind() == GameKind::ZA ? "ik_message/dat/English/common/monsname.dat" : "bin/message/English/common/monsname.dat";
    messages().get(g, f);
    std::string n = messages().text(f, (size_t)species);
    return n.empty() ? "#" + std::to_string(species) : n;
}

std::string PokemonSpawn::summary(Game &g) const {
    int total = 0;
    for (const Encounter &e : encounters) total += std::max(e.weight, 0);
    std::string s;
    for (const Encounter &e : encounters) {
        if (!s.empty()) s += ", ";
        s += pokemon_data().name(g, e.species);
        if (e.min_level) s += " Lv " + std::to_string(e.min_level) + (e.max_level > e.min_level ? "-" + std::to_string(e.max_level) : "");
        if (encounters.size() > 1 && total) s += " (" + std::to_string(e.weight * 100 / total) + "%)";
    }
    return s;
}

}  // namespace ls
