#include "pokemon.h"

#include "../fb/grow.h"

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
    if (!catalog_read_) read_catalog(g);  // (set_encounter checks species against it)
    if (g.kind() != GameKind::ZA) return true;
    Table enc, spn;
    enc_.path = "world/ik_data/field/pokemon/encount_data/encount_data/encount_data_array.bin";
    spn_.path = "world/ik_data/field/pokemon_spawner/pokemon_spawner_data/pokemon_spawner_data_array.bin";
    if (load_table(g, enc_.path, enc, err)) {
        enc_.schema = std::move(enc.schema), enc_.doc = std::move(enc.doc);
        enc_.doc.schema = &enc_.schema;
        const fb::Doc &d = enc_.doc;
        const fb::DVal *vals = fld(d, d.root, "values");
        for (size_t i = 0; vals && i < vals->items.size(); i++)
            if (const fb::DVal *rows = fld(d, vals->items[i], "root"))
                for (size_t k = 0; k < rows->items.size(); k++) {
                    const fb::DVal &e = rows->items[k];
                    Encounter x;
                    x.species = num(d, e, "devNo"), x.form = num(d, e, "formNo");
                    x.min_level = num(d, e, "minLevel"), x.max_level = num(d, e, "maxLevel");
                    x.ref = str(d, e, "id");
                    encount_[x.ref] = x;
                    encount_row_[x.ref] = "values/" + std::to_string(i) + "/root/" + std::to_string(k);
                }
    }
    if (!load_table(g, spn_.path, spn, err)) return false;
    spn_.schema = std::move(spn.schema), spn_.doc = std::move(spn.doc);
    spn_.doc.schema = &spn_.schema;
    const fb::Doc &d = spn_.doc;
    const fb::DVal *vals = fld(d, d.root, "values");
    for (size_t i = 0; vals && i < vals->items.size(); i++) {
        const fb::DVal *rows = fld(d, vals->items[i], "root");
        for (size_t k = 0; rows && k < rows->items.size(); k++) {
            const fb::DVal &e = rows->items[k];
            PokemonSpawn s;
            s.id = str(d, e, "id");
            if (const fb::DVal *el = fld(d, e, "encountDataInfoList"))
                for (size_t j = 0; j < el->items.size(); j++) {
                    const fb::DVal &x = el->items[j];
                    auto it = encount_.find(str(d, x, "encountDataId"));
                    if (it == encount_.end()) continue;
                    Encounter en = it->second;
                    en.weight = num(d, x, "weight", 1);
                    en.weight_path = "values/" + std::to_string(i) + "/root/" + std::to_string(k) + "/encountDataInfoList/" + std::to_string(j) + "/weight";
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

std::vector<PokemonSpawn> &PokemonData::arceus_area(Game &g, const std::string &area) {
    auto found = areas_.find(area);
    if (found != areas_.end()) return found->second.spawns;
    ArceusArea &A = areas_[area];
    std::string base = area;
    if (size_t s = base.find("_s"); s != std::string::npos) base.resize(s);  // (ha_area00_s01: ha_area00's table)
    A.enc_path = "bin/encount/" + base + "/encount_data.bin";
    A.spn_path = "bin/field/param/placement/" + area + "/spawner/spawner_data.bin";
    if (!read_path(g, A.enc_path, A.enc) || !read_path(g, A.spn_path, A.spn)) return A.spawns;
    parse_arceus(A, area);
    return A.spawns;
}

int PokemonData::add_arceus_spawner(Game &g, const std::string &area, int like, const float pos[3], std::string &err) {
    arceus_area(g, area);
    ArceusArea &A = areas_[area];
    if (A.spn.empty()) { err = "this area has no spawners to make one from"; return -1; }
    fb::GrowShape var, sh;  // (its places its own; its encounter lists and the rest shared with the one copied)
    var.list = true, var.strs = {2, 3, 4, 5, 6};
    for (int t = 7; t <= 9; t++) var.deep[t] = fb::GrowShape{};
    sh.deep[2] = var, sh.share = {20, 21, 22};
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(A.spn, 0, {(uint32_t)like}, sh, out, made, err)) return -1;
    fb::Vec v = fb::Table::root(fb::Buf{out.data(), out.size()}).vec(0);
    fb::Table c = v.table(v.count - 1);
    uint64_t id = 0xcbf29ce484222645ull;  // (an id of its own: field 0, a hash)
    for (char ch : area + "_spawner_new_" + std::to_string(v.count)) id = (id ^ (uint8_t)ch) * 0x100000001b3ull;
    if (uint16_t fo = c.field_off(0)) std::memcpy(out.data() + c.pos + fo, &id, 8);
    fb::Vec pl = c.vec(2);
    for (uint32_t k = 0; k < pl.count; k++) {  // (every variant at pos)
        fb::Table pt = pl.table(k).table(7);
        for (int a = 0; a < 3 && pt.ok; a++) if (uint16_t fo = pt.field_off(a)) std::memcpy(out.data() + pt.pos + fo, &pos[a], 4);
    }
    A.spn = std::move(out), A.spn_dirty = true;
    A.spawns.clear();
    parse_arceus(A, area);
    for (size_t i = 0; i < A.spawns.size(); i++) if (A.spawns[i].id == std::to_string(v.count - 1)) return (int)i;
    err = "added, but it has nothing to spawn";
    return -1;
}

void PokemonData::parse_arceus(ArceusArea &A, const std::string &area) {
    std::vector<PokemonSpawn> &out = A.spawns;
    const Bytes &eb = A.enc, &sb = A.spn;
    struct Slot { int species; int64_t at; };
    std::map<uint64_t, std::vector<Slot>> tables;
    {
        fb::Table r = fb::Table::root(fb::Buf{eb.data(), eb.size()});
        fb::Vec v = r.vec(0);
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            fb::Table t = v.table(i);
            fb::Vec sl = t.vec(3);
            std::vector<Slot> sp;
            for (uint32_t k = 0; k < sl.count && sl.fits(4); k++) {
                fb::Table st = sl.table(k);
                uint16_t fo = st.field_off(0);
                sp.push_back({(int)st.scalar<uint32_t>(0), fo ? (int64_t)(st.pos + fo) : -1});
            }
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
        s.id = std::to_string(i);
        s.area = area;
        int lo = (int)t.scalar<uint32_t>(7, 0), hi = (int)t.scalar<uint32_t>(8, 0);  // (the spawner's level range)
        if (uint16_t fo = t.field_off(7)) s.at_min = (int64_t)(t.pos + fo);
        if (uint16_t fo = t.field_off(8)) s.at_max = (int64_t)(t.pos + fo);
        fb::Vec el = t.vec(20);
        for (uint32_t k = 0; k < el.count && el.fits(4); k++) {
            auto it = tables.find(el.table(k).scalar<uint64_t>(0));
            if (it == tables.end()) continue;
            for (const Slot &sl : it->second) {
                Encounter e;
                e.species = sl.species, e.weight = 1, e.at_species = sl.at;
                e.min_level = lo, e.max_level = hi;
                s.encounters.push_back(e);
            }
        }
        if (!s.encounters.empty()) out.push_back(std::move(s));
    }
}

PokemonSpawn *PokemonData::spawn_of(const std::string &name, const std::string &area, int index) {
    if (!area.empty()) {
        auto it = areas_.find(area);
        if (it == areas_.end() || index < 0 || index >= (int)it->second.spawns.size()) return nullptr;
        return &it->second.spawns[index];
    }
    auto it = spawns_.find(name);
    return it == spawns_.end() ? nullptr : &it->second;
}

int PokemonData::users(const Encounter &e) const {
    if (e.ref.empty()) return 1;
    int n = 0;
    for (const auto &[k, s] : spawns_)
        for (const Encounter &x : s.encounters) n += x.ref == e.ref;
    return n;
}

static void put_u32(Bytes &b, int64_t at, uint32_t v) {
    if (at >= 0 && (size_t)at + 4 <= b.size()) std::memcpy(b.data() + at, &v, 4);
}

bool PokemonData::set_encounter(PokemonSpawn &s, size_t i, const Encounter &e) {
    if (i >= s.encounters.size()) return false;
    if (!catalog_.empty() && e.species != s.encounters[i].species) {  // (one the game has no model / data for hangs its loading)
        auto c = catalog_.lower_bound((uint32_t)e.species << 16);
        if (c == catalog_.end() || c->first >> 16 != (uint32_t)e.species) return false;
    }
    Encounter &cur = s.encounters[i];
    if (!s.area.empty()) {  // Arceus: the slot's species (in place), the spawner's levels
        ArceusArea &A = areas_[s.area];
        if (cur.at_species >= 0 && e.species != cur.species) put_u32(A.enc, cur.at_species, (uint32_t)e.species), A.enc_dirty = true;
        if (s.at_min >= 0 && e.min_level != cur.min_level) put_u32(A.spn, s.at_min, (uint32_t)e.min_level), A.spn_dirty = true;
        if (s.at_max >= 0 && e.max_level != cur.max_level) put_u32(A.spn, s.at_max, (uint32_t)e.max_level), A.spn_dirty = true;
        int64_t at = cur.at_species;
        for (PokemonSpawn &o : A.spawns)  // (the same slot in other spawners' lists, the levels in this one's)
            for (Encounter &x : o.encounters) {
                if (x.at_species == at) x.species = e.species;
                if (&o == &s) x.min_level = s.at_min >= 0 ? e.min_level : x.min_level, x.max_level = s.at_max >= 0 ? e.max_level : x.max_level;
            }
        return true;
    }
    // Z-A: the encount entry (shared), the spawner's weight
    auto row = encount_row_.find(cur.ref);
    if (row == encount_row_.end()) return false;
    fb::Doc &d = enc_.doc;
    auto put = [&](const char *f, int was, int v) { return v == was || d.set_scalar(row->second + "/" + f, std::to_string(v)); };  // (only what changed: a field left at its default stays absent, the file written in place)
    if (!put("devNo", cur.species, e.species) || !put("formNo", cur.form, e.form) || !put("minLevel", cur.min_level, e.min_level) || !put("maxLevel", cur.max_level, e.max_level)) return false;
    enc_.dirty = true;
    if (!cur.weight_path.empty() && e.weight != cur.weight) {
        if (!spn_.doc.set_scalar(cur.weight_path, std::to_string(e.weight))) return false;
        spn_.dirty = true;
        cur.weight = e.weight;
    }
    std::string ref = cur.ref;
    Encounter &m = encount_[ref];
    m.species = e.species, m.form = e.form, m.min_level = e.min_level, m.max_level = e.max_level;
    for (auto &[k, o] : spawns_)  // (every spawner listing it)
        for (Encounter &x : o.encounters)
            if (x.ref == ref) x.species = e.species, x.form = e.form, x.min_level = e.min_level, x.max_level = e.max_level;
    return true;
}

bool PokemonData::dirty() const {
    if (enc_.dirty || spn_.dirty) return true;
    for (const auto &[k, a] : areas_) if (a.enc_dirty || a.spn_dirty) return true;
    return false;
}

bool PokemonData::save(Game &g, std::string &err) {
    auto put = [&](const std::string &path, const Bytes &b) {
        int fi = g.find(fnv1a64(path));
        if (fi < 0) { err = "no file " + path; return false; }
        g.names().add(path);
        g.refresh_names();
        return g.write_mod(g.files()[fi], b, err);
    };
    if (enc_.dirty) { if (!put(enc_.path, enc_.doc.write())) return false; enc_.dirty = false; }
    if (spn_.dirty) { if (!put(spn_.path, spn_.doc.write())) return false; spn_.dirty = false; }
    for (auto &[k, a] : areas_) {
        if (a.enc_dirty) { if (!put(a.enc_path, a.enc)) return false; a.enc_dirty = false; }
        if (a.spn_dirty) { if (!put(a.spn_path, a.spn)) return false; a.spn_dirty = false; }
    }
    return true;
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
    if (g.kind() == GameKind::ZA && !out.idle.empty()) tracm_hidden(g, out.idle, out.hide);  // (its other ears and the like)
    return true;
}

std::vector<int> PokemonData::species(Game &g) {
    if (!catalog_read_) read_catalog(g);
    std::vector<int> out;
    for (const auto &[k, m] : catalog_)
        if (out.empty() || out.back() != (int)(k >> 16)) out.push_back((int)(k >> 16));
    out.erase(std::remove(out.begin(), out.end(), 0), out.end());
    return out;
}

std::string PokemonData::name(Game &g, int species) {
    std::string f = g.kind() == GameKind::ZA ? "ik_message/dat/English/common/monsname.dat" : "bin/message/English/common/monsname.dat";
    messages().get(g, f);
    std::string n = messages().text(f, (size_t)species);
    return n.empty() ? "#" + std::to_string(species) : n;
}

std::string PokemonSpawn::summary(Game &g) const {
    int total = 0;
    std::vector<Encounter> merged;  // (Arceus lists a slot each: the same species added up)
    for (const Encounter &e : encounters) {
        total += std::max(e.weight, 0);
        auto it = std::find_if(merged.begin(), merged.end(), [&](const Encounter &m) { return m.species == e.species && m.form == e.form && m.min_level == e.min_level && m.max_level == e.max_level; });
        if (it != merged.end()) it->weight += e.weight;
        else merged.push_back(e);
    }
    std::sort(merged.begin(), merged.end(), [](const Encounter &a, const Encounter &b) { return a.weight > b.weight; });
    std::string s;
    for (const Encounter &e : merged) {
        if (!s.empty()) s += ", ";
        s += pokemon_data().name(g, e.species);
        if (e.min_level) s += " Lv " + std::to_string(e.min_level) + (e.max_level > e.min_level ? "-" + std::to_string(e.max_level) : "");
        if (merged.size() > 1 && total) s += " (" + std::to_string(e.weight * 100 / total) + "%)";
    }
    return s;
}

}  // namespace ls
