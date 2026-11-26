#include "pla_areas.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "../fb/raw.h"
#include "../fb/builder.h"
#include "../vfs/game.h"

namespace ls {

uint64_t pla_hash(const std::string &s) {
    uint64_t h = 0xcbf29ce484222645ull;
    for (unsigned char c : s) h ^= c, h *= 0x100000001b3ull;
    return h;
}

namespace {

bool read_table(Game &g, uint64_t hash, Bytes &b, std::string &err) {
    int fi = g.find(hash);
    if (fi < 0) { err = "no table #" + hex64(hash) + " (resident_release.gfpak)"; return false; }
    return g.read(g.files()[(size_t)fi], b, err);  // (the mod's copy when it has one: rows add up)
}

int find_row(const Bytes &b, const std::string &name) {
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec v = r.vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++)
        if (std::string(v.table(i).string(0)) == name) return (int)i;
    return -1;
}

bool set_str(Bytes &b, size_t table, int field, const std::string &v, std::string &err) {
    fb::Table t = fb::Table::at(fb::Buf{b.data(), b.size()}, table);
    uint16_t o = t.field_off(field);
    if (!o) { err = "field " + std::to_string(field) + " missing in the copy"; return false; }
    if (!fb::set_string(b, t.pos + o, v)) { err = "field " + std::to_string(field) + " can't be set"; return false; }
    return true;
}
bool set_floats(Bytes &b, size_t table, int field, const std::vector<std::pair<int, float>> &vals) {
    fb::Table t = fb::Table::at(fb::Buf{b.data(), b.size()}, table);
    fb::Table s = t.table(field);
    if (!s.ok) return false;
    for (auto &[k, v] : vals) {
        uint16_t o = s.field_off(k);
        if (!o) return false;
        std::memcpy(b.data() + s.pos + o, &v, 4);
    }
    return true;
}

}  // namespace

bool pla_door_add(Game &g, const std::vector<PlaDoorSpec> &doors, Bytes &out, std::string &log, std::string &err) {
    Bytes b;
    if (!read_table(g, kPlaDoorTable, b, err)) return false;
    for (const PlaDoorSpec &d : doors) {
        if (find_row(b, d.id) >= 0) { err = "a door " + d.id + " is there already"; return false; }
        int src = find_row(b, d.copy_of);
        if (src < 0) { err = "no door " + d.copy_of; return false; }
        fb::GrowShape sh;
        sh.strs = {0, 2, 3};
        sh.share = {6, 7, 8, 10, 12, 13, 17, 18, 25};  // (the row's other offset fields: strings and tables, kept shared)
        fb::GrowShape pl;  // (its placements: each its own, position / rotation tables copied too)
        pl.list = true;
        pl.deep[7] = fb::GrowShape{}, pl.deep[8] = fb::GrowShape{}, pl.deep[9] = fb::GrowShape{};
        pl.share = {2, 3, 4, 5, 6};  // (its strings)
        sh.deep[23] = pl;
        Bytes nb;
        std::vector<size_t> made;
        if (!fb::grow(b, 0, {(uint32_t)src}, sh, nb, made, err)) return false;
        size_t t = made[0];
        if (!set_str(nb, t, 0, d.id, err) || !set_str(nb, t, 2, d.area, err) || !set_str(nb, t, 3, d.exit, err)) return false;
        {   // (its unique id: the game finds a door's component by it)
            fb::Table tt = fb::Table::at(fb::Buf{nb.data(), nb.size()}, t);
            uint16_t o = tt.field_off(1);
            uint64_t h = pla_hash(d.id);
            if (o) std::memcpy(nb.data() + tt.pos + o, &h, 8);
        }
        if (d.place) {
            fb::Table tt = fb::Table::at(fb::Buf{nb.data(), nb.size()}, t);
            fb::Vec v = tt.vec(23);
            for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
                size_t p = v.table(i).pos;
                if (!set_floats(nb, p, 7, {{0, d.pos[0]}, {1, d.pos[1]}, {2, d.pos[2]}})) { err = "the copy's position can't be set"; return false; }
                if (!set_floats(nb, p, 8, {{1, d.yaw}})) err.clear();  // (a rotation without y keeps 0)
            }
        }
        b = std::move(nb);
        char ln[256];
        std::snprintf(ln, sizeof ln, "  door %s (a copy of %s) in %s -> %s%s\n", d.id.c_str(), d.copy_of.c_str(), d.area.c_str(), d.exit.c_str(),
                      d.place ? (" at " + std::to_string(d.pos[0]) + " " + std::to_string(d.pos[1]) + " " + std::to_string(d.pos[2])).c_str() : "");
        log += ln;
    }
    out = std::move(b);
    return true;
}

bool pla_area_add(Game &g, const PlaAreaSpec &a, Bytes &out, std::string &log, std::string &err) {
    Bytes b;
    if (!read_table(g, kPlaAreaTable, b, err)) return false;
    if (find_row(b, a.name) >= 0) { err = "an area " + a.name + " is there already"; return false; }
    int src = find_row(b, a.copy_of);
    if (src < 0) { err = "no area " + a.copy_of; return false; }
    fb::Table srow = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table((uint32_t)src);
    fb::GrowShape sh;
    std::map<int, std::string> set = a.strings;
    set[0] = a.name;
    static const int kStrings[] = {9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 24, 25, 26, 27, 28, 29, 30, 31, 32, 34, 35, 36,
                                   37, 38, 39, 40, 41, 42, 43, 45, 46, 47, 48, 49, 51};  // (the row's string fields besides 0 / 1)
    for (int f : kStrings) {
        std::string_view v = srow.has(f) ? srow.string(f) : std::string_view();
        if (v.empty()) continue;
        if (a.own_paths && !set.count(f)) {
            std::string s(v);
            size_t at = s.find(a.copy_of);
            if (at != std::string::npos && s.find('/') != std::string::npos) set[f] = s.replace(at, a.copy_of.size(), a.name);
        }
    }
    for (auto &[f, v] : set) sh.strs.insert(f);
    sh.deep[2] = fb::GrowShape{}, sh.deep[52] = fb::GrowShape{}, sh.deep[53] = fb::GrowShape{};
    for (int f : {1, 33, 50}) sh.share.insert(f);  // (the row's other offset fields kept shared: strings and tables)
    for (int f : kStrings) if (!sh.strs.count(f)) sh.share.insert(f);
    for (int f : sh.strs) sh.share.erase(f);
    Bytes nb;
    std::vector<size_t> made;
    if (!fb::grow(b, 0, {(uint32_t)src}, sh, nb, made, err)) return false;
    for (auto &[f, v] : set) {
        if (!set_str(nb, made[0], f, v, err)) return false;
        log += "  " + std::to_string(f) + " = " + v + "\n";
    }
    if (a.start && !set_floats(nb, made[0], 2, {{0, a.start_pos[0]}, {1, a.start_pos[1]}, {2, a.start_pos[2]}})) { err = "the start can't be set"; return false; }
    if (a.box && (!set_floats(nb, made[0], 52, {{0, a.box_pos[0]}, {1, a.box_pos[1]}, {2, a.box_pos[2]}}) ||
                  !set_floats(nb, made[0], 53, {{0, a.box_size[0]}, {1, a.box_size[1]}, {2, a.box_size[2]}}))) { err = "the bounds can't be set (fields 52 / 53)"; return false; }
    log = "  area " + a.name + " (a copy of " + a.copy_of + ")\n" + log;
    out = std::move(nb);
    return true;
}

bool pla_bg_parts_one(Game &g, const std::string &copy_of, int keep, const std::string &model, const std::string &name,
                      const float pos[3], float yaw, Bytes &b, std::string &err) {
    PlaBgPart p;
    p.keep = keep, p.model = model, p.name = name, p.yaw = yaw;
    std::memcpy(p.pos, pos, 12);
    return pla_bg_parts(g, copy_of, {p}, b, err);
}

bool pla_bg_parts(Game &g, const std::string &copy_of, const std::vector<PlaBgPart> &parts_in, Bytes &b, std::string &err) {
    int fi = g.find(fnv1a64(copy_of));
    if (fi < 0) { err = "no " + copy_of; return false; }
    if (!g.read_original(g.files()[(size_t)fi], b, err)) return false;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    uint32_t n = r.vec(0).count;
    std::vector<PlaBgPart> parts = parts_in;
    std::stable_sort(parts.begin(), parts.end(), [](const PlaBgPart &x, const PlaBgPart &y) { return x.keep < y.keep; });
    std::set<int> keep;
    std::vector<PlaBgPart> again;  // (an entry kept twice: the second a copy of it at the list's end - its name / id shared,
                                   // its place list its own)
    for (const PlaBgPart &p : parts) {
        if (p.keep < 0 || (uint32_t)p.keep >= n) { err = copy_of + " has no entry " + std::to_string(p.keep); return false; }
        if (!keep.insert(p.keep).second) again.push_back(p);
    }
    for (int i = (int)n - 1; i >= 0; i--)
        if (!keep.count(i) && !fb::remove_entry(b, 0, (uint32_t)i, err)) return false;
    if (!again.empty()) {
        std::vector<PlaBgPart> first;
        std::set<int> seen;
        for (const PlaBgPart &p : parts) if (seen.insert(p.keep).second) first.push_back(p);
        std::vector<uint32_t> idx;
        for (const PlaBgPart &p : again) idx.push_back((uint32_t)std::distance(keep.begin(), keep.find(p.keep)));
        fb::GrowShape sh;
        sh.strs = {0}, sh.share = {3};
        fb::GrowShape pl;  // (a place list of its own: a mover / water / tile copy can stand elsewhere - shared, the last one set
        pl.list = true;    // moved them all: a room moved up with its mover's pivot)
        pl.deep[7] = fb::GrowShape{}, pl.deep[8] = fb::GrowShape{}, pl.deep[9] = fb::GrowShape{};
        pl.share = {2, 3, 4, 5, 6};
        sh.deep[4] = pl;
        Bytes grown;
        std::vector<size_t> made;
        if (!fb::grow(b, 0, idx, sh, grown, made, err)) return false;
        b = std::move(grown);
        parts = first;
        parts.insert(parts.end(), again.begin(), again.end());
    }
    // (water entries: field 6 = 1, as Jubilife's own water entries have it (ground_area00_water01 / 03) - without it the water's
    // collision is a floor: the player walked on the surface; with it they wade in. The file written again from its tables
    // (fb/raw.h): {0 [entry {0 name, 4 [placement {2..6 (empty tables), 7 position, 8 rotation, 9 scale}]}]})
    bool any_water = false;
    for (const PlaBgPart &p : parts) any_water |= p.water;
    if (any_water) {
        static const fb::RawShape shape = [] {
            fb::RawShape pl, ent, r;
            for (int f = 2; f <= 9; f++) pl.tab(f);
            ent.str(0).tabs(4, pl);
            r.tabs(0, ent);
            return r;
        }();
        fb::NodeP root = fb::raw_read(fb::Table::root(fb::Buf{b.data(), b.size()}), shape);
        fb::Field *ents = root ? fb::raw_field(*root, 0) : nullptr;
        if (!ents || ents->tables.size() != parts.size()) { err = "the bg_parts list can't be read again"; return false; }
        for (size_t k = 0; k < parts.size(); k++)
            if (parts[k].water) {
                fb::NodeP e = ents->tables[k];
                ents->tables[k] = std::make_shared<fb::WNode>(*e);  // (its own node: a grown copy shares the original's)
                ents->tables[k]->u8(6, 1);
            }
        b = fb::build(*root);
    }
    // {0 name, 1 unique id, 2 model (hash of its name), 3, 4 [placement {.. 7 position, 8 rotation (degrees), 9 scale}]}
    for (uint32_t k = 0; k < parts.size(); k++) {
        const PlaBgPart &p = parts[k];
        fb::Table t = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(k);
        uint64_t mh = pla_hash(p.model), id = pla_hash(p.name);
        uint16_t o1 = t.field_off(1), o2 = t.field_off(2);
        if (!o1 || !o2) { err = "the entry has no id / model fields"; return false; }
        if (p.model != "-") std::memcpy(b.data() + t.pos + o2, &mh, 8);  // ("-": the entry's own model, name and id kept)
        if (p.name != "-") {
            std::memcpy(b.data() + t.pos + o1, &id, 8);
            if (!fb::set_string(b, t.pos + t.field_off(0), p.name)) { err = "its name can't be set"; return false; }
        }
        t = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(k);
        fb::Vec pl = t.vec(4);
        for (uint32_t i = 0; i < pl.count && pl.fits(4); i++) {
            size_t q = pl.table(i).pos;
            if (!set_floats(b, q, 7, {{0, p.pos[0]}, {1, p.pos[1]}, {2, p.pos[2]}})) { err = "the position can't be set"; return false; }
            set_floats(b, q, 8, {{1, p.yaw}});
        }
    }
    return true;
}

bool pla_model_add(Game &g, const std::string &name, const std::string &copy_of, Bytes &out, std::string &log, std::string &err) {
    Bytes b;
    if (!read_table(g, kPlaModelTable, b, err)) return false;
    auto find = [&](uint64_t h) {
        fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
        fb::Vec v = r.vec(0);
        for (uint32_t i = 0; i < v.count && v.fits(4); i++)
            if (v.table(i).scalar<uint64_t>(0, 0) == h) return (int)i;
        return -1;
    };
    if (find(pla_hash(name)) >= 0) { err = "the model table has " + name + " already"; return false; }
    int src = find(pla_hash(copy_of));
    if (src < 0) { err = "no model " + copy_of + " in the bg_parts model table"; return false; }
    fb::Table srow = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table((uint32_t)src);
    fb::GrowShape sh;
    std::map<int, std::string> set;
    for (int f : {1, 2, 5, 8, 9, 10}) {
        std::string_view v = srow.has(f) ? srow.string(f) : std::string_view();
        std::string sv(v);
        size_t at = sv.find(copy_of);
        if (v.empty() || at == std::string::npos) continue;
        while (at != std::string::npos) sv.replace(at, copy_of.size(), name), at = sv.find(copy_of, at + name.size());
        set[f] = sv;
    }
    for (auto &[f, v] : set) sh.strs.insert(f);
    for (int f : {1, 2, 3, 4, 5, 8, 9, 10}) if (!sh.strs.count(f)) sh.share.insert(f);
    Bytes nb;
    std::vector<size_t> made;
    if (!fb::grow(b, 0, {(uint32_t)src}, sh, nb, made, err)) return false;
    for (auto &[f, v] : set) {
        if (!set_str(nb, made[0], f, v, err)) return false;
        log += "  " + std::to_string(f) + " = " + v + "\n";
    }
    fb::Table t = fb::Table::at(fb::Buf{nb.data(), nb.size()}, made[0]);
    uint64_t h = pla_hash(name);
    if (uint16_t o = t.field_off(0)) std::memcpy(nb.data() + t.pos + o, &h, 8);
    log = "  model " + name + " (#" + hex64(h) + ", a copy of " + copy_of + "'s row)\n" + log;
    out = std::move(nb);
    return true;
}

bool pla_location_one(Game &g, const std::string &copy_of, int keep, const std::string &label, const float pos[3],
                      const float size[3], Bytes &b, std::string &err) {
    int fi = g.find(fnv1a64(copy_of));
    if (fi < 0) { err = "no " + copy_of; return false; }
    if (!g.read_original(g.files()[(size_t)fi], b, err)) return false;
    uint32_t n = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).count;
    if (keep < 0 || (uint32_t)keep >= n) { err = copy_of + " has no entry " + std::to_string(keep); return false; }
    for (int i = (int)n - 1; i >= 0; i--)
        if (i != keep && !fb::remove_entry(b, 0, (uint32_t)i, err)) return false;
    fb::Table t = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(0);
    for (int k = 0; k < 3; k++)
        if (uint16_t o = t.field_off(4 + k)) std::memcpy(b.data() + t.pos + o, &size[k], 4);
        else { err = "the entry has no box size"; return false; }
    if (!t.field_off(8) || !fb::set_string(b, t.pos + t.field_off(8), label) ||
        !fb::set_string(b, fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(0).pos + t.field_off(0), label)) { err = "its label can't be set"; return false; }
    t = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(0);
    fb::Vec pl = t.vec(2);
    for (uint32_t i = 0; i < pl.count && pl.fits(4); i++)
        if (!set_floats(b, pl.table(i).pos, 7, {{0, pos[0]}, {1, pos[1]}, {2, pos[2]}})) { err = "the box's position can't be set"; return false; }
    return true;
}

bool pla_place_kind(const std::string &kind, int &list_field, std::vector<int> &offsets) {
    static const std::map<std::string, std::pair<int, std::vector<int>>> k = {
        {"item", {3, {0}}},
        {"search_item", {2, {0, 3, 4, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26}}},
        {"landmark_item", {3, {0, 5, 6, 7}}},
        {"mkrg", {2, {0}}},
        {"unnn", {2, {0}}},
        {"balloon", {2, {0, 5, 7, 8}}},
        {"ai_target", {2, {0, 5, 6}}},
        {"emitter", {4, {0}}},
        {"bg_parts", {4, {0}}},
        {"wormhole", {2, {0, 6, 7, 8}}},
    };
    auto it = k.find(kind);
    if (it == k.end()) return false;
    list_field = it->second.first, offsets = it->second.second;
    return true;
}

bool pla_place_add(Game &g, const std::string &area, const std::vector<PlaPlaceSpec> &specs, Bytes &out, std::string &log, std::string &err) {
    if (specs.empty()) { err = "nothing to place"; return false; }
    const std::string kind = specs[0].kind;
    int lf;
    std::vector<int> offs;
    if (!pla_place_kind(kind, lf, offs)) { err = "unknown placement kind " + kind; return false; }
    std::string path = "bin/field/param/placement/" + area + "/" + kind + "/" + kind + ".bin";
    int fi = g.find(fnv1a64(path));
    Bytes b;
    if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err)) { if (err.empty()) err = "no " + path; return false; }
    auto find = [&](const Bytes &x, const std::string &nm) {
        fb::Vec v = fb::Table::root(fb::Buf{x.data(), x.size()}).vec(0);
        if (nm.empty()) return v.count ? 0 : -1;
        if (nm[0] == '#') { int k = std::atoi(nm.c_str() + 1); return k >= 0 && (uint32_t)k < v.count ? k : -1; }  // (#<index>: by place)
        for (uint32_t i = 0; i < v.count && v.fits(4); i++)
            if (std::string(v.table(i).string(0)) == nm) return (int)i;
        return -1;
    };
    bool imported = false;  // (the first entry came from another area's file: the next ones are copies of it)
    for (const PlaPlaceSpec &p : specs) {
        if (p.kind != kind) { err = "one kind at a time"; return false; }
        if (find(b, p.name) >= 0) { err = path + " has an entry " + p.name + " already"; return false; }
        int src = imported ? 0 : find(b, p.copy_of);
        size_t t;
        if (src < 0) {  // (not in this file: the file made from the other area's, that entry alone - only when this one is empty)
            if (fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).count) { err = path + " has no entry " + (p.copy_of.empty() ? "to copy" : p.copy_of); return false; }
            if (p.from.empty()) { err = path + " is empty: name another area's file to copy from (from=<area>)"; return false; }
            std::string fp = "bin/field/param/placement/" + p.from + "/" + kind + "/" + kind + ".bin";
            int ffi = g.find(fnv1a64(fp));
            Bytes fb_;
            if (ffi < 0 || !g.read_original(g.files()[(size_t)ffi], fb_, err)) { if (err.empty()) err = "no " + fp; return false; }
            int s2 = find(fb_, p.copy_of);
            if (s2 < 0) { err = fp + " has no entry " + p.copy_of; return false; }
            uint32_t n = fb::Table::root(fb::Buf{fb_.data(), fb_.size()}).vec(0).count;
            for (int i = (int)n - 1; i >= 0; i--)
                if (i != s2 && !fb::remove_entry(fb_, 0, (uint32_t)i, err)) return false;
            b = std::move(fb_);
            t = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(0).pos;
            imported = true;
        } else {
            fb::GrowShape sh;
            sh.strs = {0};
            for (int f : offs) if (f != 0) sh.share.insert(f);
            fb::GrowShape pl;  // (its placements: each its own, position / rotation / scale copied; strings shared)
            pl.list = true;
            pl.deep[7] = fb::GrowShape{}, pl.deep[8] = fb::GrowShape{}, pl.deep[9] = fb::GrowShape{};
            pl.share = {2, 3, 4, 5, 6};
            sh.deep[lf] = pl;
            Bytes nb;
            std::vector<size_t> made;
            if (!fb::grow(b, 0, {(uint32_t)src}, sh, nb, made, err)) return false;
            b = std::move(nb);
            t = made[0];
        }
        if (!set_str(b, t, 0, p.name, err)) return false;
        fb::Table tt = fb::Table::at(fb::Buf{b.data(), b.size()}, t);
        uint64_t id = pla_hash(area + "/" + kind + "/" + p.name);
        if (uint16_t o = tt.field_off(1)) std::memcpy(b.data() + tt.pos + o, &id, 8);
        if (p.item_object) {
            uint16_t o = tt.field_off(2);
            if (!o) { err = "the entry has no item object field (2)"; return false; }
            std::memcpy(b.data() + tt.pos + o, &p.item_object, 8);
        }
        tt = fb::Table::at(fb::Buf{b.data(), b.size()}, t);
        fb::Vec pl = tt.vec(lf);
        for (uint32_t i = 0; i < pl.count && pl.fits(4); i++) {
            size_t q = pl.table(i).pos;
            if (!set_floats(b, q, 7, {{0, p.pos[0]}, {1, p.pos[1]}, {2, p.pos[2]}})) { err = "the position can't be set"; return false; }
            if (p.has_yaw) set_floats(b, q, 8, {{1, p.yaw}});
        }
        char ln[256];
        std::snprintf(ln, sizeof ln, "  %s %s (a copy of %s) at %.2f %.2f %.2f\n", kind.c_str(), p.name.c_str(),
                      p.copy_of.empty() ? "the first" : p.copy_of.c_str(), p.pos[0], p.pos[1], p.pos[2]);
        log += ln;
    }
    // the file written again from its tables (fb/raw.h): compact - a file made from another area's keeps only what its entries use
    {
        static const std::map<std::string, std::map<int, char>> kinds = {
            {"search_item", {{3, 's'}, {4, 's'}, {8, 't'}, {10, 't'}, {12, 't'}, {14, 't'}, {16, 't'}, {18, 't'}, {20, 't'}, {22, 't'}, {24, 't'}, {26, 't'}}},
            {"landmark_item", {{5, 't'}, {6, 't'}, {7, 't'}}}, {"balloon", {{5, 't'}, {7, 't'}, {8, 't'}}}, {"ai_target", {{5, 't'}, {6, 't'}}},
            {"wormhole", {{6, 'T'}, {7, 'S'}, {8, 'S'}}}};
        fb::RawShape pl, ent, r;
        for (int f = 2; f <= 6; f++) pl.str(f);
        for (int f = 7; f <= 9; f++) pl.tab(f);
        ent.str(0).tabs(lf, pl);
        auto k = kinds.find(kind);
        if (k != kinds.end())
            for (auto &[f, c] : k->second) {
                if (c == 's') ent.str(f); else if (c == 't') ent.tab(f); else if (c == 'T') ent.tabs(f); else ent.strs(f);
            }
        r.tabs(0, ent);
        fb::NodeP root = fb::raw_read(fb::Table::root(fb::Buf{b.data(), b.size()}), r);
        if (!root) { err = "the placement file can't be read again"; return false; }
        b = fb::build(*root);
    }
    out = std::move(b);
    return true;
}

bool pla_item_object(Game &g, int item, uint64_t &key, Bytes &table, std::string &log, std::string &err, bool allow_new, Bytes *registry) {
    Bytes b;
    table.clear();
    if (registry) registry->clear();
    if (!read_table(g, kPlaItemObjects, b, err)) return false;
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++)
        if (v.table(i).scalar<int32_t>(4, 0) == item) { key = v.table(i).scalar<uint64_t>(0, 0); return true; }
    if (!v.count) { err = "the item objects table is empty"; return false; }
    if (!allow_new) {  // (a row of its own aborted the game when the area loaded - checked in game, cause not found: the game's items only)
        std::string have;
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            int it = v.table(i).scalar<int32_t>(4, 0);
            if (have.find(" " + std::to_string(it) + ",") == std::string::npos) have += " " + std::to_string(it) + ",";
        }
        err = "no item spot gives item " + std::to_string(item) + " (the game's item objects give:" + have.substr(0, have.size() - 1) +
              "; new_items=1 makes an item object of its own)";
        return false;
    }
    if (!registry) { err = "a new item object needs its registry row (pla_item_object registry)"; return false; }
    const uint64_t src_key = v.table(0).scalar<uint64_t>(0, 0);
    fb::GrowShape sh;
    sh.share = {1, 2};  // (the first row's model)
    std::vector<size_t> made;
    if (!fb::grow(b, 0, {0}, sh, table, made, err)) return false;
    fb::Table t = fb::Table::at(fb::Buf{table.data(), table.size()}, made[0]);
    key = pla_hash("item_lz_" + std::to_string(item));
    uint16_t o0 = t.field_off(0), o4 = t.field_off(4);
    if (!o0 || !o4) { err = "the item object row has no key / item field"; return false; }
    std::memcpy(table.data() + t.pos + o0, &key, 8);
    int32_t it = item;
    std::memcpy(table.data() + t.pos + o4, &it, 4);
    log += "  item object item_lz_" + std::to_string(item) + " (#" + hex64(key) + "): item " + std::to_string(item) + "\n";
    // its registry row (the game looks every spot's object up there - missing: an abort as the area loads): a copy of the copied
    // object's own row there (else the first), its key and item
    Bytes rb;
    if (!read_table(g, kPlaItemRegistry, rb, err)) return false;
    fb::Vec rv = fb::Table::root(fb::Buf{rb.data(), rb.size()}).vec(0);
    if (!rv.count) { err = "the item object registry is empty"; return false; }
    uint32_t src = 0;
    for (uint32_t i = 0; i < rv.count && rv.fits(4); i++)
        if (rv.table(i).scalar<uint64_t>(0, 0) == src_key) { src = i; break; }
    fb::GrowShape rs;
    rs.share = {1, 2, 7};
    made.clear();
    if (!fb::grow(rb, 0, {src}, rs, *registry, made, err)) return false;
    fb::Table rt = fb::Table::at(fb::Buf{registry->data(), registry->size()}, made[0]);
    uint16_t r0 = rt.field_off(0), r6 = rt.field_off(6);
    if (!r0 || !r6) { err = "the item object registry row has no key / item field"; return false; }
    std::memcpy(registry->data() + rt.pos + r0, &key, 8);
    std::memcpy(registry->data() + rt.pos + r6, &it, 4);
    log += "  its registry row (#" + hex64(kPlaItemRegistry) + "): a copy of row " + std::to_string(src) + "\n";
    return true;
}

std::vector<int> pla_item_object_items(Game &g) {
    Bytes b;
    std::string err;
    std::vector<int> out;
    if (!read_table(g, kPlaItemObjects, b, err)) return out;
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++) out.push_back(v.table(i).scalar<int32_t>(4, 0));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

int pla_weather_mul(Bytes &b, const std::string &group, const std::string &param, const std::vector<float> &m) {
    if (m.empty()) return 0;
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    int n = 0;
    for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
        fb::Table t = v.table(i);
        if (std::string(t.string(0)) != group || std::string(t.string(1)) != param) continue;
        for (int f = 3; f <= 38; f++)
            if (uint16_t o = t.field_off(f)) {
                float x = m[(size_t)((f - 3) % 4) < m.size() ? (size_t)((f - 3) % 4) : 0];
                std::memcpy(b.data() + t.pos + o, &x, 4);
                n++;
            }
    }
    return n;
}

const std::vector<std::pair<int, std::string>> kPlaEmptied = {
    {9, "npc/npc.bin"}, {10, "npc_pokemon/npc_pokemon.bin"}, {12, "emitter/emitter.bin"}, {13, "item/item.bin"},
    {14, "search_item/search_item.bin"}, {16, "pos/pos.bin"}, {17, "bg_event/bg_event.bin"}, {29, "sound_event/sound_event.bin"},
    {30, "area_camera/area_camera.bin"}, {40, "area_wall/area_wall.bin"}, {46, "popup_event/popup_event.bin"}};

bool pla_placement_empty(Game &g, const std::string &copy_of, Bytes &b, std::string &err) {
    int fi = g.find(fnv1a64(copy_of));
    if (fi < 0) { err = "no " + copy_of; return false; }
    if (!g.read_original(g.files()[(size_t)fi], b, err)) return false;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    if (!r.ok || !r.has(0)) return true;  // (already nothing in it)
    for (uint32_t n = r.vec(0).count; n > 0; n--)
        if (!fb::remove_entry(b, 0, n - 1, err)) return false;
    return true;
}

bool pla_list(Game &g, bool doors, std::vector<PlaRow> &out, std::string &err) {
    Bytes b;
    if (!read_table(g, doors ? kPlaDoorTable : kPlaAreaTable, b, err)) return false;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec v = r.vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
        fb::Table t = v.table(i);
        PlaRow row;
        row.name = std::string(t.string(0));
        if (doors) {
            row.area = std::string(t.string(2)), row.exit = std::string(t.string(3));
            fb::Vec pl = t.vec(23);
            if (pl.count && pl.fits(4)) {
                fb::Table p = pl.table(0).table(7);
                if (p.ok) for (int k = 0; k < 3; k++) row.pos[k] = p.scalar<float>(k, 0.f);
                row.has_pos = p.ok;
            }
        } else row.area = std::string(t.string(1));
        out.push_back(row);
    }
    return true;
}

}  // namespace ls
