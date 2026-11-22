#include "za_questbin.h"
#include "za_events.h"

#include <array>
#include <cstdio>

#include "../fb/builder.h"
#include "../fb/flatbuf.h"

namespace ls {

namespace {

std::optional<std::string> ostr(const fb::Table &t, int i) {
    if (!t.has(i)) return std::nullopt;
    return std::string(t.string(i));
}
std::optional<uint32_t> ou32(const fb::Table &t, int i) {
    if (!t.has(i)) return std::nullopt;
    return t.scalar<uint32_t>(i);
}
std::optional<std::vector<std::string>> ostrs(const fb::Table &t, int i) {
    if (!t.has(i)) return std::nullopt;
    std::vector<std::string> v;
    fb::Vec x = t.vec(i);
    for (uint32_t k = 0; x && x.fits(4) && k < x.count; k++) v.emplace_back(x.string(k));
    return v;
}
template <class F> auto otabs(const fb::Table &t, int i, F fn) -> std::optional<std::vector<decltype(fn(t))>> {
    if (!t.has(i)) return std::nullopt;
    std::vector<decltype(fn(t))> v;
    fb::Vec x = t.vec(i);
    for (uint32_t k = 0; x && x.fits(4) && k < x.count; k++) v.push_back(fn(x.table(k)));
    return v;
}
ZqCond cond(const fb::Table &c) { return {ostr(c, 0), ou32(c, 1), ou32(c, 3), ou32(c, 4), ostrs(c, 2)}; }
ZqGroups groups(const fb::Table &t, int i) {
    return otabs(t, i, [](const fb::Table &g) { return ZqGroup{otabs(g, 0, cond)}; });
}

void put_str(fb::WNode &n, int id, const std::optional<std::string> &s) { if (s) n.string(id, *s); }
void put_u32(fb::WNode &n, int id, const std::optional<uint32_t> &v) { if (v) n.u32(id, *v); }
void put_strs(fb::WNode &n, int id, const std::optional<std::vector<std::string>> &v) { if (v) n.strings(id, *v); }
fb::NodeP wcond(const ZqCond &c) {
    fb::NodeP n = fb::node();
    put_str(*n, 0, c.name), put_u32(*n, 1, c.op), put_strs(*n, 2, c.params), put_u32(*n, 3, c.f3), put_u32(*n, 4, c.f4);
    return n;
}
void put_groups(fb::WNode &n, int id, const ZqGroups &gs) {
    if (!gs) return;
    std::vector<fb::NodeP> v;
    for (const ZqGroup &g : *gs) {
        fb::NodeP gn = fb::node();
        if (g.conds) {
            std::vector<fb::NodeP> cs;
            for (const ZqCond &c : *g.conds) cs.push_back(wcond(c));
            gn->tables(0, cs);
        }
        v.push_back(gn);
    }
    n.tables(id, v);
}

}  // namespace

bool zq_decode(const Bytes &b, std::vector<ZqQuest> &out, std::string &err) {
    out.clear();
    fb::Buf buf{b.data(), b.size()};
    fb::Table root = fb::Table::root(buf);
    fb::Vec v = root.vec(0);
    if (!root.ok || !v || !v.fits(4)) { err = "not a quest list"; return false; }
    for (uint32_t i = 0; i < v.count; i++) {
        fb::Table q = v.table(i);
        if (!q.ok) { err = "a quest entry can't be read"; return false; }
        ZqQuest z;
        z.id = ostr(q, 0), z.number = ou32(q, 1), z.work = ostr(q, 5), z.title = ostr(q, 6), z.category = ou32(q, 7), z.msg = ostr(q, 9);
        if (q.has(4)) z.f4 = q.scalar<uint8_t>(4);
        for (int k : {2, 3, 8})
            if (q.has(k)) { err = "a quest entry has a field this reader doesn't know (" + std::to_string(k) + ")"; return false; }
        z.rewards = otabs(q, 10, [](const fb::Table &r) { return ZqReward{ou32(r, 0), ostrs(r, 1)}; });
        z.opens = groups(q, 11);
        z.stages = otabs(q, 12, [](const fb::Table &s) {
            ZqStage st;
            st.progress = ou32(s, 0), st.outline = ostr(s, 1), st.done = groups(s, 2);
            if (s.has(3)) {
                fb::Table p = s.table(3);
                ZqPurpose pu;
                pu.label = ostr(p, 0);
                pu.markers = otabs(p, 1, [](const fb::Table &m) { return ZqMarker{ostr(m, 0), ostr(m, 1), groups(m, 2)}; });
                st.purpose = pu;
            }
            return st;
        });
        out.push_back(std::move(z));
    }
    return true;
}

Bytes zq_encode(const std::vector<ZqQuest> &qs) {
    std::vector<fb::NodeP> v;
    for (const ZqQuest &z : qs) {
        fb::NodeP n = fb::node();
        put_str(*n, 0, z.id), put_u32(*n, 1, z.number);
        if (z.f4) n->u8(4, *z.f4);
        put_str(*n, 5, z.work), put_str(*n, 6, z.title), put_u32(*n, 7, z.category), put_str(*n, 9, z.msg);
        if (z.rewards) {
            std::vector<fb::NodeP> rs;
            for (const ZqReward &r : *z.rewards) {
                fb::NodeP rn = fb::node();
                put_u32(*rn, 0, r.kind), put_strs(*rn, 1, r.params);
                rs.push_back(rn);
            }
            n->tables(10, rs);
        }
        put_groups(*n, 11, z.opens);
        if (z.stages) {
            std::vector<fb::NodeP> ss;
            for (const ZqStage &s : *z.stages) {
                fb::NodeP sn = fb::node();
                put_u32(*sn, 0, s.progress), put_str(*sn, 1, s.outline);
                put_groups(*sn, 2, s.done);
                if (s.purpose) {
                    fb::NodeP pn = fb::node();
                    put_str(*pn, 0, s.purpose->label);
                    if (s.purpose->markers) {
                        std::vector<fb::NodeP> ms;
                        for (const ZqMarker &m : *s.purpose->markers) {
                            fb::NodeP mn = fb::node();
                            put_str(*mn, 0, m.map), put_str(*mn, 1, m.target), put_groups(*mn, 2, m.when);
                            ms.push_back(mn);
                        }
                        pn->tables(1, ms);
                    }
                    sn->table(3, pn);
                }
                ss.push_back(sn);
            }
            n->tables(12, ss);
        }
        v.push_back(n);
    }
    fb::WNode root;
    root.tables(0, v);
    return fb::build(root);
}

}  // namespace ls

// ---------------------------------------------------------------- the Quest Builder's Z-A native side missions
#include <algorithm>
#include <cstdio>
#include <filesystem>

#include "../vfs/game.h"
#include "message.h"
#include "questdef.h"

namespace ls {

namespace {

const char *kSubQuest = "ik_event/bin/quest/sub_quest.bin";
const char *kLangs[] = {"English", "JPN", "JPN_KANJI", "French", "German", "Italian", "Spanish", "Korean", "Simp_Chinese", "Trad_Chinese"};

// the save's spare quest works: SYS_WORK_QUEST_204..256 (250 is a dev trigger's: trigger_sub_0301) and 301..307
std::vector<int> work_pool() {
    std::vector<int> v;
    for (int n = 204; n <= 256; n++) if (n != 250) v.push_back(n);
    for (int n = 301; n <= 307; n++) v.push_back(n);
    return v;
}
int work_number(const std::optional<std::string> &w) {
    const std::string p = "SYS_WORK_QUEST_";
    if (!w || w->rfind(p, 0) != 0) return -1;
    return std::atoi(w->c_str() + p.size());
}
std::string mod_name(const Game &g) {  // (mods/<name>/romfs -> <name>: where in the pool a quest starts looking)
    std::filesystem::path p(g.mod());
    if (p.filename() == "romfs" || p.filename().empty()) p = p.parent_path();
    return p.filename().string();
}
ZqCond cond(const std::string &name, uint32_t op, std::vector<std::string> params) {
    ZqCond c;
    c.name = name, c.op = op, c.params = std::move(params);
    return c;
}
ZqGroups one(ZqCond c) { return std::vector<ZqGroup>{ZqGroup{std::vector<ZqCond>{std::move(c)}}}; }
bool read_list(Game &g, std::vector<ZqQuest> &qs, std::string &err) {
    g.names().add(kSubQuest);
    g.refresh_names();
    int fi = g.find(fnv1a64(kSubQuest));
    Bytes b;
    if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err)) { if (err.empty()) err = "no sub_quest.bin"; return false; }
    return zq_decode(b, qs, err);
}
bool write_list(Game &g, const std::vector<ZqQuest> &qs, std::string &err) {
    int fi = g.find(fnv1a64(kSubQuest));
    if (fi < 0) { err = "no sub_quest.bin"; return false; }
    return g.write_mod(g.files()[(size_t)fi], zq_encode(qs), err);
}
// a line by its label in every language's copy of common/<file>.dat: changed, or added
bool put_line(Game &g, const std::string &file, const std::string &label, const std::string &text) {
    bool any = false;
    for (const char *l : kLangs) {
        std::string p = std::string("ik_message/dat/") + l + "/common/" + file + ".dat";
        MsgFile *m = messages().get(g, p);
        if (!m) continue;
        int i = m->find(label);
        if (i >= 0) { if (m->lines[(size_t)i].text != text) messages().set(p, (size_t)i, text); }
        else messages().add_line(g, p, label, text, 0);
        any = true;
    }
    return any;
}
std::string wrap(const std::string &t, size_t width) {  // (the list's description box: lines of about `width`)
    std::string out, line;
    size_t i = 0;
    while (i <= t.size()) {
        size_t e = t.find_first_of(" \n", i);
        if (e == std::string::npos) e = t.size();
        std::string w = t.substr(i, e - i);
        if (!w.empty()) {
            if (line.empty()) line = w;
            else if (line.size() + 1 + w.size() <= width) line += " " + w;
            else out += (out.empty() ? "" : "\n") + line, line = w;
        }
        if (e < t.size() && t[e] == '\n' && !line.empty()) out += (out.empty() ? "" : "\n") + line, line.clear();
        i = e + 1;
    }
    if (!line.empty()) out += (out.empty() ? "" : "\n") + line;
    return out;
}

}  // namespace

namespace {
// where a step's game marker goes (a place of the quest's own: a go step's spot, a collect step's first, a character the
// quest makes) - false: none (a catch, a wait, a character of the game's or another script's)
bool za_step_place(const QuestDef &q, const QuestStep &s, std::array<float, 3> &p) {
    if (s.kind == "go") { p = s.pos; return true; }
    if (s.kind == "collect") { if (s.spots.empty()) return false; p = s.spots[0]; return true; }
    if (s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle") {
        if (s.npc.empty() || s.npc == "giver") { if (q.giver_existing) return false; p = q.giver.pos; return true; }
        for (const QuestNpc &n : q.npcs) if (n.name == s.npc) { if (n.existing) return false; p = n.pos; return true; }
    }
    return false;
}
// a trigger-less zone of the quest's own at p (the game's guidance points at placed objects only: npc_ / pos_ / mj_),
// made from a city zone that is always there - moved there when it exists already. Its name, "" when none could be made
std::string za_marker_zone(Game &g, const std::string &name, const std::array<float, 3> &p, std::string &why) {
    ZaEvents &ze = za_events();
    std::string err;
    if (g.find(fnv1a64(ZaEvents::zones_path())) >= 0 && g.files()[(size_t)g.find(fnv1a64(ZaEvents::zones_path()))].path.empty()) {
        g.names().add(ZaEvents::zones_path());  // (its path known: a mod file is written by its path)
        g.refresh_names();
    }
    if (!ze.loaded() && !ze.load(g, err)) { why = err; return ""; }
    const std::vector<ZaZone> &zs = ze.zones(g);
    for (size_t i = 0; i < zs.size(); i++)
        if (zs[i].name == name) {
            if (!ze.set_zone_pos(g, i, 0, p.data())) { why = "can't move " + name; return ""; }
            return name;
        }
    // (a city zone with one place, there whatever the story - a variant with no condition - of a shape the game's own
    // side mission markers use: a sphere, else a box. The game marks it on the map and the minimap; its field marker
    // never showed for these zones, 2026-11-22 - the library keeps its diamond there)
    int like = -1;
    for (const char *want : {"objtmp_pos_shpere", "objtmp_pos_sphere", "objtmp_pos_box"})
        for (size_t i = 0; i < zs.size() && like < 0; i++) {
            const ZaZone &z = zs[i];
            if (z.map != "t1" || z.places.size() != 1 || z.at_pos.empty() || !z.at_pos[0] || z.name.rfind("pos_", 0) != 0 || z.shape != want) continue;
            if (z.when.empty() || z.when[0].name.empty() || z.when[0].op == 0) like = (int)i;
        }
    if (like >= 0) std::fprintf(stderr, "[questbin] marker zone %s made from %s (%s)\n", name.c_str(), zs[(size_t)like].name.c_str(), zs[(size_t)like].shape.c_str());
    if (like < 0) { why = "no city zone to copy"; return ""; }
    if (ze.add_zone(g, (size_t)like, name, p.data(), err) < 0) { why = err; return ""; }
    return name;
}
}  // namespace

bool za_native_save(Game &g, QuestDef &q, std::string &err) {
    if (g.mod().empty()) { err = "open a mod first"; return false; }
    std::vector<ZqQuest> qs;
    if (!read_list(g, qs, err)) return false;
    // the work: the quest's own if it still has it, else a free one of the pool
    std::vector<int> pool = work_pool();
    auto used_by_other = [&](int n) {
        for (const ZqQuest &z : qs) if (work_number(z.work) == n && z.id != q.native) return true;
        return false;
    };
    int work = q.native_work;
    if (q.native.rfind("sub_", 0) != 0 || work <= 0 || used_by_other(work) || std::find(pool.begin(), pool.end(), work) == pool.end()) {
        work = 0;
        uint64_t h = fnv1a64(mod_name(g) + "/" + q.id);
        for (size_t k = 0; k < pool.size() && !work; k++) {
            int n = pool[(size_t)((h + k) % pool.size())];
            char id[16];
            std::snprintf(id, sizeof id, "sub_%04d", n);
            bool taken = used_by_other(n);
            for (const ZqQuest &z : qs) taken = taken || (z.id && *z.id == id);
            if (!taken) work = n;
        }
        if (!work) { err = "no spare work left in the save (" + std::to_string(pool.size()) + " in all)"; return false; }
        if (q.native.rfind("sub_", 0) == 0) {  // (it had another: that entry goes)
            qs.erase(std::remove_if(qs.begin(), qs.end(), [&](const ZqQuest &z) { return z.id && *z.id == q.native; }), qs.end());
        }
    }
    char id[16], num[8];
    std::snprintf(id, sizeof id, "sub_%04d", work);
    std::snprintf(num, sizeof num, "%03d", work);
    const std::string wname = "SYS_WORK_QUEST_" + std::to_string(work), n3 = num;
    const std::string title = "msg_subquest_title_" + n3, outline = "msg_subquest_outline_" + n3, client = "sub_" + n3;
    ZqQuest z;
    z.id = id, z.number = (uint32_t)work, z.f4 = 1, z.work = wname, z.title = title, z.category = 2, z.msg = client;
    std::vector<ZqReward> rw;
    if (q.money > 0) rw.push_back({1u, std::vector<std::string>{std::to_string(q.money)}});
    for (const QuestReward &r : q.items) rw.push_back({2u, std::vector<std::string>{std::to_string(r.id), std::to_string(std::max(1, r.n))}});
    if (!rw.empty()) z.rewards = rw;
    // open from the story's side missions on (sub_0001's phase 30600), or the quest's own story value
    z.opens = one(cond("phase_condition", 5, {std::to_string(q.story > 0 ? q.story - 1 : 30600)}));
    // stages: 1 (not taken: not listed), 10 x step (its goal and, when the step names a game object, the map's marker),
    // the hand-in, 255 done. A stage's "done" is a work value the library never sets: the game doesn't move it on.
    auto never = [&]() { return one(cond("work_condition", 1, {wname, "9999"})); };
    // each stage's game marker: the step's own Map marker (a game object named in the builder), else a zone of the
    // quest's own at the step's place (pos_lzq_<NNN>_<progress>) - the game's guidance then leads there (field and
    // map) and the library leaves its diamond out for that stage (native.guide)
    q.native_guide.clear();
    bool zones_made = false;
    auto marker_of = [&](uint32_t v, const QuestStep *st, std::string &map) -> std::string {
        map = "t1";
        if (st && !st->marker.empty()) { map = st->marker_map.empty() ? "t1" : st->marker_map; return st->marker; }
        std::array<float, 3> at{};
        bool has = st ? za_step_place(q, *st, at) : !q.giver_existing;
        if (!st && has) at = q.giver.pos;
        if (!has) return "";
        std::string why, zn = za_marker_zone(g, "pos_lzq_" + n3 + "_" + std::to_string(v), at, why);
        if (zn.empty()) std::fprintf(stderr, "[questbin] no marker zone for stage %u: %s\n", v, why.c_str());
        else zones_made = true;
        return zn;
    };
    auto stage = [&](uint32_t v, const std::string &label, const QuestStep *st) {
        ZqStage s;
        s.progress = v, s.outline = outline, s.done = never();
        ZqPurpose p;
        p.label = label;
        std::string mmap, mk = v > 1 ? marker_of(v, st, mmap) : "";
        if (!mk.empty()) {
            q.native_guide.push_back((int)v);
            ZqMarker m;
            m.map = mmap, m.target = mk;
            ZqCond f;
            f.name = "force_condition";
            m.when = one(f);
            p.markers = std::vector<ZqMarker>{m};
        }
        s.purpose = p;
        return s;
    };
    std::vector<ZqStage> ss;
    std::vector<std::pair<std::string, std::string>> goals;  // (label, text)
    size_t nst = q.steps.size();
    for (size_t k = 0; k <= nst; k++) {
        if (k == 0 && nst == 0) break;
        const QuestStep *st = k ? &q.steps[k - 1] : &q.steps[0];
        uint32_t v = k ? (uint32_t)(10 * k) : 1u;
        std::string label = "msg_subquest_purpose_" + n3 + "_" + std::to_string(k ? 10 * k : 10);
        ss.push_back(stage(v, label, st));
        if (k) goals.push_back({label, quest_step_objective(q, *st)});
    }
    if (q.turn_in || nst == 0) {  // (back to the client)
        uint32_t v = (uint32_t)(10 * (nst + 1));
        std::string label = "msg_subquest_purpose_" + n3 + "_" + std::to_string(v);
        ss.push_back(stage(v, label, nullptr));
        goals.push_back({label, "Return to " + (q.giver.name.empty() ? std::string("the client") : q.giver.name)});
    }
    {
        ZqStage done;
        done.progress = 255u, done.outline = outline;
        ss.push_back(done);
    }
    z.stages = ss;
    if (zones_made && !za_events().save(g, err)) return false;  // (the zones: placement_data_0.trscn into the mod)
    bool put = false;
    for (ZqQuest &x : qs) if (x.id && *x.id == id) x = z, put = true;
    if (!put) qs.push_back(z);
    if (!write_list(g, qs, err)) return false;
    // its texts, every language (the game's own in English for the others: better than nothing shown)
    put_line(g, "questlist_sub", title, q.title);
    put_line(g, "questlist_sub", outline, wrap(q.description.empty() ? q.title : q.description, 54));
    for (auto &[l, t] : goals) put_line(g, "questlist_sub", l, wrap(t, 54));
    put_line(g, "namelist", client, q.giver.name.empty() ? "Client" : q.giver.name);
    if (!messages().save(g, err)) return false;
    q.native = id, q.native_work = work;
    return true;
}

bool za_native_remove(Game &g, const std::string &id, std::string &err) {
    if (id.rfind("sub_", 0) != 0) return true;
    std::vector<ZqQuest> qs;
    if (!read_list(g, qs, err)) return false;
    size_t before = qs.size();
    qs.erase(std::remove_if(qs.begin(), qs.end(), [&](const ZqQuest &z) { return z.id && *z.id == id; }), qs.end());
    return qs.size() == before || write_list(g, qs, err);
}

}  // namespace ls
