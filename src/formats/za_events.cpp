#include "za_events.h"
#include "za_lua.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <cstring>
#include <set>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "scene.h"

namespace ls {

namespace {

std::string sv(std::string_view s) { return std::string(s); }

std::vector<std::string> strs(const fb::Table &t, int f, std::vector<size_t> *at = nullptr) {
    std::vector<std::string> out;
    fb::Vec v = t.vec(f);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        out.push_back(sv(v.string(i)));
        if (at) at->push_back(v.pos + 4ull * i);  // (each string's offset slot)
    }
    return out;
}

size_t slot(const fb::Table &t, int f) { uint16_t fo = t.field_off(f); return fo ? t.pos + fo : 0; }

std::vector<ZaGroup> groups(const fb::Table &t, int f) {  // ([group {0 [cond {0 name, 1 op, 2 [params]}]}])
    std::vector<ZaGroup> out;
    fb::Vec gs = t.vec(f);
    for (uint32_t i = 0; gs && gs.fits(4) && i < gs.count; i++) {
        fb::Table gt = gs.table(i);
        if (!gt.ok) continue;
        ZaGroup grp;
        fb::Vec cs = gt.vec(0);
        for (uint32_t k = 0; cs && cs.fits(4) && k < cs.count; k++) {
            fb::Table c = cs.table(k);
            if (!c.ok) continue;
            ZaCond cond;
            cond.name = sv(c.string(0)), cond.op = c.scalar<uint32_t>(1), cond.params = strs(c, 2, &cond.at_params);
            cond.at_name = slot(c, 0), cond.at_op = slot(c, 1);
            grp.push_back(std::move(cond));
        }
        out.push_back(std::move(grp));
    }
    return out;
}

std::vector<ZaCmd> cmds(const fb::Table &t, int f) {  // ([command {0 id, 1 [params]}])
    std::vector<ZaCmd> out;
    fb::Vec v = t.vec(f);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table c = v.table(i);
        if (!c.ok) continue;
        ZaCmd cmd;
        cmd.id = c.scalar<uint32_t>(0), cmd.params = strs(c, 1, &cmd.at_params), cmd.at_id = slot(c, 0);
        out.push_back(std::move(cmd));
    }
    return out;
}

// the copies' shapes (fb::grow): everything of a copy its own - its strings too, so an edit leaves the original
fb::GrowShape strings_shape() { fb::GrowShape s; s.list = true, s.strings = true; return s; }
fb::GrowShape group_shape() {
    fb::GrowShape cond, grp;
    cond.list = true, cond.strs = {0}, cond.deep[2] = strings_shape();
    grp.list = true, grp.deep[0] = cond;
    return grp;
}
fb::GrowShape cmd_shape() { fb::GrowShape c; c.list = true, c.deep[1] = strings_shape(); return c; }
fb::GrowShape trigger_shape() {  // (Trigger {0 Body {1 [targets], 2 [Rule {0 [group], 1 [list {0 [command]}]}]}})
    fb::GrowShape list, rule, body, sh;
    list.list = true, list.deep[0] = cmd_shape();
    rule.list = true, rule.deep[0] = group_shape(), rule.deep[1] = list;
    body.deep[1] = strings_shape(), body.deep[2] = rule;
    sh.deep[0] = body;
    return sh;
}
fb::GrowShape phase_shape() { fb::GrowShape sh; sh.deep[1] = group_shape(), sh.deep[2] = cmd_shape(); return sh; }
fb::GrowShape quest_shape() {
    fb::GrowShape reward, marker, purpose, stage, sh;
    reward.list = true, reward.deep[1] = strings_shape();
    marker.list = true, marker.strs = {0, 1}, marker.deep[2] = group_shape();
    purpose.strs = {0}, purpose.deep[1] = marker;
    stage.list = true, stage.strs = {1}, stage.deep[2] = group_shape(), stage.deep[3] = purpose;
    sh.strs = {0, 5, 6, 9}, sh.deep[10] = reward, sh.deep[11] = group_shape(), sh.deep[12] = stage;
    return sh;
}

bool read_path(Game &g, const std::string &p, Bytes &out) {
    int fi = g.find(fnv1a64(p));
    std::string err;
    return fi >= 0 && g.read(g.files()[fi], out, err);
}

}  // namespace

const char *za_kind_name(uint32_t k) {
    switch (k) {
    case 1: return "talk to";
    case 2: return "arrive in";
    case 3: return "go through the door";
    case 4: return "examine";
    case 5: return "walk into";
    case 10: return "after the event";
    case 12: return "win the trainer battle";
    case 13: return "lose the trainer battle";
    case 20: return "win the boss battle";
    case 21: return "lose the boss battle";
    case 33: return "win the wild battle";
    case 34: return "lose the wild battle";
    case 38: return "leave";
    case 41: return "the dimension box";
    case 47: return "the hologram warp";
    case 48: return "the story stopper";
    case 54: return "faint";
    case 59: return "win the last battle";
    case 60: return "lose the last battle";
    case 64: return "catch in the wild battle";
    case 73: return "white out";
    case 74: return "the battle starts";
    default: return nullptr;
    }
}

const char *za_cmd_name(uint32_t id) {
    switch (id) {
    case 3: return "says";
    case 6: return "warps to";
    case 8: return "sets flag";
    case 9: return "sets work";
    case 10: return "gives / trades the Pokemon";
    case 22: return "runs";
    case 23: return "trainer battle";
    case 25: return "gives item";
    case 26: return "takes item";
    case 27: return "runs the preset";
    case 28: case 30: return "the time";
    case 31: case 32: case 33: return "HUD message";
    case 46: return "sound / system event";
    case 51: return "weather";
    case 53: return "wild battle";
    case 55: return "shop";
    case 58: return "sets the phase";
    case 61: return "sets position";
    case 65: case 123: return "completes the quest";
    case 73: return "door warp";
    case 83: return "the continue point";
    case 91: return "story checkpoint";
    case 92: case 93: return "adds to work";
    default: return nullptr;
    }
}

bool ZaEvents::load(Game &g, std::string &err) {
    if (loaded_) return true;
    *this = ZaEvents();
    loaded_ = true;
    const std::string tp = "ik_event/bin/trigger/";
    for (const char *q : {"main", "sub", "dlc", "momiji"}) {  // (the quests first: their ids name their triggers' files)
        std::string p = std::string("ik_event/bin/quest/") + q + "_quest.bin";
        if (read_path(g, p, bytes_[p])) parse_quests(p);
    }
    learn_trigger_names(g);
    std::vector<std::string> files;
    for (const FileRef &f : g.files())
        if (f.path.rfind(tp, 0) == 0 && f.path.size() > 4 && f.path.compare(f.path.size() - 4, 4, ".bin") == 0) files.push_back(f.path);
    std::sort(files.begin(), files.end());
    if (files.empty()) { err = "no trigger files (are Z-A's file names loaded?)"; return false; }
    for (const std::string &p : files) if (read_path(g, p, bytes_[p])) parse_triggers(p);
    for (int d = 0; d < 2; d++) {
        std::string p = d ? "ik_event/bin/phase/dlc_phase.bin" : "ik_event/bin/phase/phase.bin";
        if (read_path(g, p, bytes_[p])) parse_phases(p, d);
    }
    index_runs();
    return true;
}

// The trigger files no list of names has (the game builds their paths: "ik_event/bin/trigger/sub/trigger_%s" with a
// quest's id, "main/trigger_main_%02d", "dlc/trigger_dlc_%02d", "<kind>/trigger_<kind>_<n>"): each guess whose hash is
// a file of the game's (or of the mod's: a new quest's own) is learnt.
void ZaEvents::learn_trigger_names(Game &g) {
    const std::string tp = "ik_event/bin/trigger/";
    size_t learnt = 0;
    auto try_add = [&](const std::string &p) {
        uint64_t h = fnv1a64(p);
        if (g.has_hash(h) && !g.names().find(h)) g.names().add(p), learnt++;
    };
    for (const ZaQuest &q : quests_) {
        if (q.id.empty()) continue;
        try_add(tp + "sub/trigger_" + q.id + ".bin");
        try_add(tp + "dlc/trigger_" + q.id + ".bin");
        try_add(tp + "main/trigger_" + q.id + ".bin");
    }
    char b[96];
    for (int n = 0; n < 100; n++) {
        std::snprintf(b, sizeof b, "main/trigger_main_%02d.bin", n), try_add(tp + b);
        std::snprintf(b, sizeof b, "dlc/trigger_dlc_%02d.bin", n), try_add(tp + b);
    }
    for (const char *k : {"trainer_battle", "wild_battle", "boss_battle", "last_battle"})
        for (int n = 0; n < 1000; n++)
            for (const char *f : {"%s/trigger_%s_%d.bin", "%s/trigger_%s_%02d.bin", "%s/trigger_%s_%03d.bin", "%s/trigger_%s_%04d.bin"}) {
                std::snprintf(b, sizeof b, f, k, k, n);
                try_add(tp + b);
            }
    for (const char *a : {"t1", "t2", "t3", "t4", "t1_last_battle", "zone", "a01", "a02", "a03", "a04", "a05", "d01", "d02"}) try_add(tp + "map/trigger_map_" + a + ".bin");
    if (learnt) g.refresh_names();
}

void ZaEvents::parse_triggers(const std::string &p) {
    triggers_.erase(std::remove_if(triggers_.begin(), triggers_.end(), [&](const ZaTrigger &t) { return t.path == p; }), triggers_.end());
    const Bytes &b = bytes_[p];
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    std::string file = p.substr(p.rfind('/') + 1);
    file = file.substr(0, file.size() - 4);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table body = v.table(i).table(0);
        if (!body.ok) continue;
        ZaTrigger t;
        t.path = p, t.file = file, t.entry = i, t.kind = body.scalar<uint32_t>(0), t.at_kind = slot(body, 0), t.targets = strs(body, 1, &t.at_targets);
        fb::Vec rs = body.vec(2);
        for (uint32_t r = 0; rs && rs.fits(4) && r < rs.count; r++) {
            fb::Table rt = rs.table(r);
            if (!rt.ok) continue;
            ZaRule rule;
            rule.groups = groups(rt, 0);
            fb::Vec ls = rt.vec(1);  // (its command lists, one after another)
            for (uint32_t k = 0; ls && ls.fits(4) && k < ls.count; k++) {
                std::vector<ZaCmd> c = cmds(ls.table(k), 0);
                rule.cmds.insert(rule.cmds.end(), c.begin(), c.end());
            }
            t.rules.push_back(std::move(rule));
        }
        triggers_.push_back(std::move(t));
    }
}

void ZaEvents::parse_phases(const std::string &p, bool dlc) {
    phases_.erase(std::remove_if(phases_.begin(), phases_.end(), [&](const ZaPhase &x) { return x.path == p; }), phases_.end());
    const Bytes &b = bytes_[p];
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    std::vector<ZaPhase> mine;
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table t = v.table(i);
        if (!t.ok) continue;
        ZaPhase ph;
        ph.path = p, ph.entry = i, ph.dlc = dlc, ph.number = t.scalar<uint32_t>(0), ph.at_number = slot(t, 0), ph.groups = groups(t, 1), ph.cmds = cmds(t, 2);
        mine.push_back(std::move(ph));
    }
    std::stable_sort(mine.begin(), mine.end(), [](const ZaPhase &a, const ZaPhase &b) { return a.number < b.number; });
    auto at = dlc ? phases_.end() : std::find_if(phases_.begin(), phases_.end(), [](const ZaPhase &x) { return x.dlc; });  // (story first, then DLC)
    phases_.insert(at, mine.begin(), mine.end());
}

void ZaEvents::parse_quests(const std::string &p) {
    auto first = std::find_if(quests_.begin(), quests_.end(), [&](const ZaQuest &q) { return q.path == p; });
    size_t pos = (size_t)(first - quests_.begin());
    quests_.erase(std::remove_if(quests_.begin(), quests_.end(), [&](const ZaQuest &q) { return q.path == p; }), quests_.end());
    const Bytes &b = bytes_[p];
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    std::vector<ZaQuest> mine;
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table t = v.table(i);
        if (!t.ok) continue;
        ZaQuest qu;
        qu.path = p, qu.entry = i, qu.id = sv(t.string(0)), qu.number = t.scalar<uint32_t>(1), qu.work = sv(t.string(5));
        qu.title = sv(t.string(6)), qu.category = t.scalar<uint32_t>(7), qu.msg_file = sv(t.string(9));
        qu.rewards = cmds(t, 10), qu.opens = groups(t, 11);
        fb::Vec st = t.vec(12);
        for (uint32_t k = 0; st && st.fits(4) && k < st.count; k++) {
            fb::Table s2 = st.table(k);
            if (!s2.ok) continue;
            ZaQuestStage stage;
            stage.progress = s2.scalar<uint32_t>(0), stage.outline = sv(s2.string(1)), stage.done = groups(s2, 2), stage.purpose = sv(s2.table(3).string(0));
            qu.stages.push_back(std::move(stage));
        }
        mine.push_back(std::move(qu));
    }
    quests_.insert(quests_.begin() + (long)std::min(pos, quests_.size()), mine.begin(), mine.end());
}

void ZaEvents::index_runs() {
    runs_.clear();
    for (size_t i = 0; i < triggers_.size(); i++)
        for (const ZaRule &rule : triggers_[i].rules)
            for (const ZaCmd &c : rule.cmds)
                if (c.id == 22 && !c.params.empty()) {
                    auto &v = runs_[c.params[0]];
                    if (v.empty() || v.back() != i) v.push_back((uint32_t)i);
                }
    for (const ZaPhase &ph : phases_)  // (phases run events too)
        for (const ZaCmd &c : ph.cmds) if (c.id == 22 && !c.params.empty()) runs_[c.params[0]];
}

const std::vector<ZaZone> &ZaEvents::zones(Game &g) {
    if (zones_read_) return zones_;
    zones_read_ = true;
    zones_.clear();
    Bytes &b = bytes_[zones_path()];  // (kept: zones moved are written into it)
    Scene sc;
    std::string err;
    if ((b.empty() && !read_path(g, zones_path(), b)) || !sc.parse(b, err)) return zones_;
    // (the registries: told apart by what their rows hold - a template's name, variants, or a place)
    std::map<std::string, size_t> at;
    std::map<std::string, std::string> shape;
    struct Place { float pos[3], rot[3]; float size; size_t at; };
    std::map<std::string, Place> places;
    std::function<void(const SceneEntry &)> walk = [&](const SceneEntry &e) {
        for (const SceneEntry &k : e.kids) walk(k);
        if (e.type != "trinity_PlacementRegistry" || e.data + e.size > b.size()) return;
        fb::Table r = fb::Table::root(fb::Buf{b.data() + e.data, e.size});
        fb::Vec v = r.table(1).vec(0);
        for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
            fb::Table t = v.table(i);
            if (!t.ok) continue;
            std::string name = sv(t.string(0));
            if (name.empty()) continue;
            if (t.field_off(1) && t.field_off(2) && t.field_off(3) && name.size() > 4 && name.compare(name.size() - 4, 4, "_pos") == 0) {
                Place p;  // ({0 name, 1 position, 2 rotation - structs of 3 floats - 3 [params]})
                p.at = e.data + t.pos + t.field_off(1);
                std::memcpy(p.pos, b.data() + p.at, 12);
                std::memcpy(p.rot, b.data() + e.data + t.pos + t.field_off(2), 12);
                p.size = 2.5f;
                fb::Vec ps = t.vec(3);
                for (uint32_t k = 0; ps && ps.fits(4) && k < ps.count; k++) {  // (a parameter that reads as a size: the last)
                    fb::Table pt = ps.table(k);
                    std::string s1 = pt.ok ? sv(pt.string(0)) : "";
                    if (!s1.empty() && std::isdigit((unsigned char)s1[0])) p.size = std::max(0.5f, (float)std::atof(s1.c_str()));
                }
                places[name] = p;
            } else if (t.field_off(2) && t.vec(2) && t.vec(2).count && t.vec(2).table(0).ok && t.vec(2).table(0).field_off(1) && !t.string(1).empty() &&
                t.vec(2).table(0).table(1).ok) {  // (variants: {0 name, 1 map, 2 [{0 place, 1 {0 u8, 1 condition}}]})
                ZaZone z;
                z.name = name, z.map = sv(t.string(1));
                fb::Vec vs = t.vec(2);
                for (uint32_t k = 0; vs.fits(4) && k < vs.count; k++) {
                    fb::Table vt = vs.table(k), c = vt.table(1).table(1);
                    // (a zone's comparison counts one up from a trigger's: 2 ==, 3 !=, ... 7 >=, 9 between - its own
                    // 0 / 1: always)
                    uint32_t op = c.scalar<uint32_t>(1);
                    z.when.push_back(ZaCond{sv(c.string(0)), op >= 2 && op <= 9 ? op - 1 : 0, strs(c, 2)});
                    z.places.push_back(sv(vt.string(0)));
                    z.rot.push_back({0, 0, 0}), z.pos.push_back({NAN, NAN, NAN}), z.at_pos.push_back(0);
                    at[sv(vt.string(0)) + "#" + std::to_string(zones_.size())] = k;
                }
                zones_.push_back(std::move(z));
            } else if (t.field_off(1) && t.field_off(2) && !t.field_off(3) && !t.string(2).empty() && t.string(2).rfind("objtmp_", 0) == 0) {
                shape[name] = sv(t.string(2));  // ({0 name, 1 ?, 2 template})
            }
        }
    };
    for (const SceneEntry &e : sc.entries) walk(e);
    for (size_t zi = 0; zi < zones_.size(); zi++) {
        ZaZone &z = zones_[zi];
        auto s = shape.find(z.name);
        if (s != shape.end()) z.shape = s->second;
        for (auto &[key, k] : at) {
            size_t hash = key.rfind('#');
            if ((size_t)std::atol(key.c_str() + hash + 1) != zi) continue;
            auto p = places.find(key.substr(0, hash));
            if (p == places.end() || k >= z.pos.size()) continue;
            for (int c = 0; c < 3; c++) z.pos[k][c] = p->second.pos[c], z.rot[k][c] = p->second.rot[c];
            z.at_pos[k] = p->second.at;
            z.size = p->second.size;
        }
    }
    return zones_;
}

bool ZaEvents::set_zone_pos(Game &g, size_t zi, size_t k, const float p[3]) {
    zones(g);
    if (zi >= zones_.size() || k >= zones_[zi].at_pos.size() || !zones_[zi].at_pos[k]) return false;
    Bytes &b = bytes_[zones_path()];
    size_t at = zones_[zi].at_pos[k];
    if (at + 12 > b.size()) return false;
    std::memcpy(b.data() + at, p, 12);
    for (int c = 0; c < 3; c++) zones_[zi].pos[k][c] = p[c];
    for (ZaZone &z : zones_)  // (a place shared by another zone's variant moves with it)
        for (size_t j = 0; j < z.at_pos.size(); j++) if (z.at_pos[j] == at) for (int c = 0; c < 3; c++) z.pos[j][c] = p[c];
    dirty_.insert(zones_path());
    return true;
}

int ZaEvents::add_zone(Game &g, size_t zi, const std::string &name, const float p[3], std::string &err) {
    zones(g);
    if (zi >= zones_.size()) { err = "no such zone"; return -1; }
    if (name.empty()) { err = "no name"; return -1; }
    for (const ZaZone &z : zones_) if (z.name == name) { err = name + " is taken"; return -1; }
    const ZaZone z = zones_[zi];
    if (z.at_pos.empty() || !z.at_pos[0]) { err = z.name + " has no place to copy"; return -1; }
    std::map<std::string, std::string> rename{{z.name, name}};  // (old -> new: the zone, its places)
    for (size_t k = 0; k < z.places.size(); k++)
        if (!rename.count(z.places[k]))
            rename[z.places[k]] = z.places[k].rfind(z.name, 0) == 0 ? name + z.places[k].substr(z.name.size())
                                  : name + (k ? "_" + std::to_string(k) : "") + "_pos";
    Bytes &b = bytes_[zones_path()];
    SceneTree tree;
    if (!tree.read(b, err)) return -1;
    // the rows by kind - a shape {0 name, 1 u32, 2 template}, the variants {0 name, 1 map, 2 [{0 place, 1 when}]}, a
    // place {0 name, 1 position, 2 rotation, 3 [params]}: what each copy gets of its own (its strings: renamed)
    fb::GrowShape shape_sh, var_sh, place_sh;
    shape_sh.strs = {0}, shape_sh.share = {2};
    var_sh.strs = {0}, var_sh.share = {1};
    var_sh.deep[2].list = true, var_sh.deep[2].strs = {0}, var_sh.deep[2].share = {1};
    place_sh.strs = {0}, place_sh.share = {3};
    int copied = 0;
    std::function<bool(std::vector<SceneNode> &)> walk = [&](std::vector<SceneNode> &nodes) {
        for (SceneNode &n : nodes) {
            if (!walk(n.kids)) return false;
            if (n.type != "trinity_PlacementRegistry" || n.data.size() < 8) continue;
            for (int kind = 0; kind < 3; kind++) {
                fb::Table r = fb::Table::root(fb::Buf{n.data.data(), n.data.size()});
                fb::Vec v = r.table(1).vec(0);
                std::vector<uint32_t> idx;
                for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
                    fb::Table t = v.table(i);
                    if (!t.ok || !rename.count(sv(t.string(0)))) continue;
                    // (told apart as zones() does)
                    bool place = t.field_off(1) && t.field_off(2) && t.field_off(3);
                    bool vars = !place && t.field_off(2) && t.vec(2) && t.vec(2).count && t.vec(2).table(0).ok &&
                                t.vec(2).table(0).field_off(1) && !t.string(1).empty() && t.vec(2).table(0).table(1).ok;
                    bool shape = !place && !vars && t.field_off(1) && t.field_off(2) && t.string(2).rfind("objtmp_", 0) == 0;
                    if ((kind == 0 && shape) || (kind == 1 && vars) || (kind == 2 && place)) idx.push_back(i);
                }
                if (idx.empty()) continue;
                Bytes out;
                std::vector<size_t> copies;
                if (!fb::grow(n.data, 0, idx, kind == 0 ? shape_sh : kind == 1 ? var_sh : place_sh, out, copies, err, nullptr, {1}))
                    return false;
                for (size_t c : copies) {
                    fb::Table t = fb::Table::at(fb::Buf{out.data(), out.size()}, c);
                    std::string old = sv(t.string(0));
                    size_t vslot = 0;
                    if (kind == 1) vslot = c + t.field_off(2);
                    if (kind == 2) {  // (the place: moved by as much as the zone's first)
                        float pos[3];
                        std::memcpy(pos, out.data() + c + t.field_off(1), 12);
                        for (int q = 0; q < 3; q++) pos[q] += p[q] - z.pos[0][q];
                        std::memcpy(out.data() + c + t.field_off(1), pos, 12);
                    }
                    if (!fb::set_string(out, c + t.field_off(0), rename[old])) { err = "renaming " + old + " failed"; return false; }
                    if (vslot) {  // (each variant's place renamed too)
                        uint32_t o;
                        std::memcpy(&o, out.data() + vslot, 4);
                        size_t list = vslot + o;
                        uint32_t cnt;
                        std::memcpy(&cnt, out.data() + list, 4);
                        for (uint32_t k = 0; k < cnt; k++) {
                            size_t e = list + 4 + 4 * k;
                            std::memcpy(&o, out.data() + e, 4);
                            fb::Table vt = fb::Table::at(fb::Buf{out.data(), out.size()}, e + o);
                            auto it = rename.find(sv(vt.string(0)));
                            if (it != rename.end() && !fb::set_string(out, e + o + vt.field_off(0), it->second)) { err = "renaming a place failed"; return false; }
                        }
                    }
                    copied++;
                }
                n.data = std::move(out);
            }
        }
        return true;
    };
    if (!walk(tree.entries)) return -1;
    if (!copied) { err = "its rows weren't found"; return -1; }
    b = tree.write();
    dirty_.insert(zones_path());
    zones_read_ = false;
    zones(g);
    for (size_t i = 0; i < zones_.size(); i++) if (zones_[i].name == name) return (int)i;
    err = "the copy didn't read back (" + std::to_string(copied) + " rows copied, " + std::to_string(zones_.size()) + " zones)";
    return -1;
}

bool ZaEvents::set_string(const std::string &path, size_t at, std::string &field, const std::string &v) {
    auto it = bytes_.find(path);
    if (it == bytes_.end() || !fb::set_string(it->second, at, v)) return false;
    field = v, dirty_.insert(path);
    return true;
}

bool ZaEvents::set_u32(const std::string &path, size_t at, uint32_t &field, uint32_t v) {
    auto it = bytes_.find(path);
    if (it == bytes_.end() || !at || at + 4 > it->second.size()) return false;
    std::memcpy(it->second.data() + at, &v, 4);
    field = v, dirty_.insert(path);
    return true;
}

void ZaEvents::restore_file(const std::string &path, const Bytes &b) {
    bytes_[path] = b, dirty_.insert(path);
    if (path.find("/trigger/") != std::string::npos) parse_triggers(path);
    else if (path.find("/phase/") != std::string::npos) parse_phases(path, path.find("dlc_") != std::string::npos);
    else if (path.find("/quest/") != std::string::npos) parse_quests(path);
    else if (path == zones_path()) zones_read_ = false;  // (read again from the bytes put back)
    index_runs();
}

int ZaEvents::duplicate_trigger(const ZaTrigger &t, std::string &err) {
    std::string path = t.path;
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(bytes_[path], 0, {t.entry}, trigger_shape(), out, made, err)) return -1;
    bytes_[path] = std::move(out), dirty_.insert(path);
    parse_triggers(path), index_runs();
    for (size_t i = triggers_.size(); i-- > 0;) if (triggers_[i].path == path) return (int)i;  // (the copy: the file's last)
    return -1;
}

bool ZaEvents::remove_trigger(const ZaTrigger &t, std::string &err) {
    std::string path = t.path;
    if (!fb::remove_entry(bytes_[path], 0, t.entry, err)) return false;
    dirty_.insert(path), parse_triggers(path), index_runs();
    return true;
}

int ZaEvents::duplicate_phase(size_t k, std::string &err) {
    if (k >= phases_.size()) { err = "no such phase"; return -1; }
    ZaPhase like = phases_[k];
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(bytes_[like.path], 0, {like.entry}, phase_shape(), out, made, err)) return -1;
    bytes_[like.path] = std::move(out), dirty_.insert(like.path);
    parse_phases(like.path, like.dlc);
    uint32_t next = like.number + 1;  // (just after it: a free number, so the game takes it next)
    for (bool clash = true; clash;) {
        clash = false;
        for (const ZaPhase &p : phases_) if (p.dlc == like.dlc && p.number == next) clash = true, next++;
    }
    for (size_t i = 0; i < phases_.size(); i++) {  // (the copy: its file's last entry, still numbered like the original)
        ZaPhase &p = phases_[i];
        uint32_t last = 0;
        for (const ZaPhase &x : phases_) if (x.path == like.path) last = std::max(last, x.entry);
        if (p.path == like.path && p.entry == last) {
            if (!set_u32(p.path, p.at_number, p.number, next)) { err = "its number can't be set (the game's file leaves it out)"; return -1; }
            parse_phases(like.path, like.dlc), index_runs();
            for (size_t j = 0; j < phases_.size(); j++) if (phases_[j].path == like.path && phases_[j].number == next) return (int)j;
        }
    }
    return -1;
}

bool ZaEvents::remove_phase(size_t k, std::string &err) {
    if (k >= phases_.size()) { err = "no such phase"; return false; }
    ZaPhase p = phases_[k];
    if (!fb::remove_entry(bytes_[p.path], 0, p.entry, err)) return false;
    dirty_.insert(p.path), parse_phases(p.path, p.dlc), index_runs();
    return true;
}

int ZaEvents::duplicate_quest(size_t k, const std::string &id, std::string &err) {
    if (k >= quests_.size()) { err = "no such quest"; return -1; }
    ZaQuest like = quests_[k];
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(bytes_[like.path], 0, {like.entry}, quest_shape(), out, made, err)) return -1;
    fb::Vec v = fb::Table::root(fb::Buf{out.data(), out.size()}).vec(0);
    fb::Table c = v.table(v.count - 1);
    if (!fb::set_string(out, slot(c, 0), id)) { err = "its id can't be set"; return -1; }
    bytes_[like.path] = std::move(out), dirty_.insert(like.path);
    parse_quests(like.path);
    for (size_t i = 0; i < quests_.size(); i++) if (quests_[i].path == like.path && quests_[i].id == id) return (int)i;
    return -1;
}

bool ZaEvents::remove_quest(size_t k, std::string &err) {
    if (k >= quests_.size()) { err = "no such quest"; return false; }
    ZaQuest q = quests_[k];
    if (!fb::remove_entry(bytes_[q.path], 0, q.entry, err)) return false;
    dirty_.insert(q.path), parse_quests(q.path);
    return true;
}

bool ZaEvents::save(Game &g, std::string &err) {
    for (const std::string &p : dirty_) {
        int fi = g.find(fnv1a64(p));
        if (fi < 0) { err = "no " + p; return false; }
        if (!g.write_mod(g.files()[fi], bytes_[p], err)) return false;
    }
    dirty_.clear();
    return true;
}

std::vector<std::string> ZaEvents::events() const {
    std::vector<std::string> out;
    for (auto &[n, v] : runs_) out.push_back(n);
    return out;
}

std::vector<const ZaTrigger *> ZaEvents::triggers_running(const std::string &event) const {
    std::vector<const ZaTrigger *> out;
    auto it = runs_.find(event);
    if (it != runs_.end()) for (uint32_t i : it->second) out.push_back(&triggers_[i]);
    return out;
}

std::vector<const ZaTrigger *> ZaEvents::triggers_at(const std::string &target) const {
    std::vector<const ZaTrigger *> out;
    for (const ZaTrigger &t : triggers_)
        if (std::find(t.targets.begin(), t.targets.end(), target) != t.targets.end()) out.push_back(&t);
    return out;
}

std::string ZaEvents::describe(const std::vector<ZaGroup> &gs) const {
    static const char *ops[] = {"", " == ", " != ", " < ", " <= ", " > ", " >= ", " in (open) ", " in "};
    std::string out;
    for (const ZaGroup &grp : gs) {
        std::string g1;
        for (const ZaCond &c : grp) {
            if (c.name == "force_condition" || c.op == 0) continue;  // (always)
            std::string n = c.name;
            if (n.size() > 10 && n.compare(n.size() - 10, 10, "_condition") == 0) n.resize(n.size() - 10);
            std::string ps, op = c.op < 9 ? ops[c.op] : c.op == 100 ? " in " : " ? ", one;
            for (const std::string &p : c.params) if (!p.empty()) ps += (ps.empty() ? "" : ", ") + p;
            bool one_flag = n == "flag" && !c.params.empty() && std::all_of(c.params.begin() + 1, c.params.end(), [](const std::string &x) { return x.empty(); });
            if (n == "flag" && one_flag && (c.op == 1 || c.op == 2))  // (a zone's: its other values empty)
                one = c.params[0] + (c.op == 1 ? " set" : " not set");
            else if ((n == "work" || n == "flag") && c.params.size() >= 2 && c.op >= 1 && c.op <= 6)
                one = c.params[0] + op + c.params[1];  // ("SYS_WORK_QUEST_1 == 10")
            else if (n == "flag" && c.params.size() == 1 && (c.op == 1 || c.op == 2))
                one = c.params[0] + (c.op == 1 ? " set" : " not set");
            else one = n + op + ps;
            g1 += (g1.empty() ? "" : " or ") + one;
        }
        if (!g1.empty()) out += (out.empty() ? "" : " and ") + (grp.size() > 1 ? "(" + g1 + ")" : g1);
    }
    return out;
}

std::string ZaEvents::describe(const ZaCmd &c) const {
    const char *n = za_cmd_name(c.id);
    std::string ps;
    for (const std::string &p : c.params) if (!p.empty()) ps += (ps.empty() ? "" : " ") + p;
    return (n ? std::string(n) : "command " + std::to_string(c.id)) + (ps.empty() ? "" : " " + ps);
}

std::string ZaEvents::describe(const ZaTrigger &t) const {
    const char *k = za_kind_name(t.kind);
    std::string tg;
    for (const std::string &x : t.targets) tg += (tg.empty() ? "" : " ") + x;
    std::string out = std::string("When you ") + (k ? k : ("(kind " + std::to_string(t.kind) + ")").c_str()) + (tg.empty() ? "" : " " + tg) + ":";
    for (size_t r = 0; r < t.rules.size(); r++) {
        const ZaRule &rule = t.rules[r];
        std::string cond = describe(rule.groups), cs;
        for (const ZaCmd &c : rule.cmds) cs += (cs.empty() ? "" : "; ") + describe(c);
        out += (r ? " / else" : "") + (cond.empty() ? std::string() : " if " + cond + ",") + " " + (cs.empty() ? "nothing" : cs);
    }
    return out;
}

ZaEvents &za_events() {
    static ZaEvents e;
    return e;
}

}  // namespace ls

namespace ls {

bool za_holds(const std::vector<ZaGroup> &groups, const StoryState &s) {
    for (const ZaGroup &grp : groups) {
        bool any = grp.empty();
        for (const ZaCond &c : grp) any |= cond_holds(NpcCond{c.name, (int)c.op, c.params}, s);
        if (!any) return false;
    }
    return true;
}

int za_trigger_rule(const ZaTrigger &t, const StoryState &s) {
    for (size_t r = 0; r < t.rules.size(); r++) if (za_holds(t.rules[r].groups, s)) return (int)r;
    return -1;
}

bool za_walk_route(Game &g, const std::string &npc, const std::string &name, const std::vector<std::array<float, 3>> &pts,
                   bool run, std::string &body, std::string &err) {
    if (pts.empty()) { err = "no points"; return false; }
    ZaEvents &ze = za_events();
    ZaLua &z = za_lua();
    if (!ze.load(g, err) || !z.load(g, err)) return false;
    if (z.event(name)) { err = "an event named " + name + " already exists"; return false; }
    // the template: a plain talk trigger - one target, one rule with no conditions, one command running an event
    const ZaTrigger *like = nullptr;
    for (const ZaTrigger &t : ze.triggers())
        if (t.kind == 1 && t.targets.size() == 1 && !t.at_targets.empty() && t.rules.size() == 1 &&
            std::all_of(t.rules[0].groups.begin(), t.rules[0].groups.end(), [](const ZaGroup &gr) {  // (force_condition: always)
                return std::all_of(gr.begin(), gr.end(), [](const ZaCond &c) { return c.name == "force_condition"; });
            }) && t.rules[0].cmds.size() == 1 && t.rules[0].cmds[0].id == 22 && t.rules[0].cmds[0].at_params.size() == 1 &&
            z.event(t.rules[0].cmds[0].params[0]) && !z.method_code(t.rules[0].cmds[0].params[0], "OnCreate").empty() &&
            !z.method_code(t.rules[0].cmds[0].params[0], "mainBody").empty()) { like = &t; break; }  // (an event with both methods: written below)
    if (!like) { err = "no plain talk trigger to copy"; return false; }
    std::string from = like->rules[0].cmds[0].params[0];
    if (!z.new_event(from, name, err)) return false;
    auto q = [](const std::string &s) { return "\"" + s + "\""; };
    if (!z.set_method_code(name, "OnCreate", "self[2] = _hx_tab_array({length = 0, [0] = " + q(npc) + "}, 1)\n", err)) return false;
    char b[256];
    body = "Commands.FObj_Set_Turn_To_Obj_LookAt(\"Player\", " + q(npc) + ")\n";
    for (const auto &p : pts) {  // (each move's handle waited for, as the game's own events do)
        std::snprintf(b, sizeof b, "r1 = Commands.FObj_Move_To_PosXYZ(%s, %.2f, %.2f, %.2f, %s)\nCommands.S0958C602F426FF59(r1)\n", q(npc).c_str(), p[0], p[1], p[2],
                      run ? "1.0" : "0.5");
        body += b;
    }
    if (!z.set_method_code(name, "mainBody", body, err)) return false;
    int k = ze.duplicate_trigger(*like, err);
    if (k < 0) return false;
    ZaTrigger &t = const_cast<ZaTrigger &>(ze.triggers()[(size_t)k]);
    if (!ze.set_string(t.path, t.at_targets[0], t.targets[0], npc) ||
        !ze.set_string(t.path, t.rules[0].cmds[0].at_params[0], t.rules[0].cmds[0].params[0], name)) { err = "the trigger copy can't be changed"; return false; }
    return true;
}

}  // namespace ls
