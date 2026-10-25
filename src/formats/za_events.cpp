#include "za_events.h"

#include <algorithm>
#include <set>

#include "../fb/flatbuf.h"

namespace ls {

namespace {

std::string sv(std::string_view s) { return std::string(s); }

std::vector<std::string> strs(const fb::Table &t, int f) {
    std::vector<std::string> out;
    fb::Vec v = t.vec(f);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) out.push_back(sv(v.string(i)));
    return out;
}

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
            if (c.ok) grp.push_back({sv(c.string(0)), c.scalar<uint32_t>(1), strs(c, 2)});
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
        if (c.ok) out.push_back({c.scalar<uint32_t>(0), strs(c, 1)});
    }
    return out;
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
    std::vector<std::string> files;
    for (const FileRef &f : g.files())
        if (f.path.rfind(tp, 0) == 0 && f.path.size() > 4 && f.path.compare(f.path.size() - 4, 4, ".bin") == 0) files.push_back(f.path);
    std::sort(files.begin(), files.end());
    if (files.empty()) { err = "no trigger files (are Z-A's file names loaded?)"; return false; }
    for (const std::string &p : files) {
        Bytes b;
        if (!read_path(g, p, b)) continue;
        fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
        std::string file = p.substr(p.rfind('/') + 1);
        file = file.substr(0, file.size() - 4);
        for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
            fb::Table body = v.table(i).table(0);
            if (!body.ok) continue;
            ZaTrigger t;
            t.path = p, t.file = file, t.entry = i, t.kind = body.scalar<uint32_t>(0), t.targets = strs(body, 1);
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
            for (const ZaRule &rule : t.rules)
                for (const ZaCmd &c : rule.cmds)
                    if (c.id == 22 && !c.params.empty()) {
                        auto &v2 = runs_[c.params[0]];
                        if (v2.empty() || v2.back() != triggers_.size()) v2.push_back((uint32_t)triggers_.size());
                    }
            triggers_.push_back(std::move(t));
        }
    }
    for (int d = 0; d < 2; d++) {
        std::string p = d ? "ik_event/bin/phase/dlc_phase.bin" : "ik_event/bin/phase/phase.bin";
        Bytes b;
        if (!read_path(g, p, b)) continue;
        fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
        size_t first = phases_.size();
        for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
            fb::Table t = v.table(i);
            if (!t.ok) continue;
            ZaPhase ph;
            ph.path = p, ph.entry = i, ph.dlc = d, ph.number = t.scalar<uint32_t>(0), ph.groups = groups(t, 1), ph.cmds = cmds(t, 2);
            phases_.push_back(std::move(ph));
        }
        std::stable_sort(phases_.begin() + (long)first, phases_.end(), [](const ZaPhase &a, const ZaPhase &b) { return a.number < b.number; });
    }
    for (const char *q : {"main", "sub", "dlc", "momiji"}) {
        std::string p = std::string("ik_event/bin/quest/") + q + "_quest.bin";
        Bytes b;
        if (!read_path(g, p, b)) continue;
        fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
        for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
            fb::Table t = v.table(i);
            if (!t.ok) continue;
            ZaQuest qu;
            qu.path = p, qu.entry = i, qu.id = sv(t.string(0)), qu.number = t.scalar<uint32_t>(1), qu.work = sv(t.string(5));
            qu.title = sv(t.string(6)), qu.category = t.scalar<uint32_t>(7), qu.msg_file = sv(t.string(9));
            qu.rewards = cmds(t, 10), qu.opens = groups(t, 11);
            fb::Vec st = t.vec(12);
            for (uint32_t k = 0; st && st.fits(4) && k < st.count; k++) {
                fb::Table s = st.table(k);
                if (!s.ok) continue;
                ZaQuestStage stage;
                stage.progress = s.scalar<uint32_t>(0), stage.outline = sv(s.string(1)), stage.done = groups(s, 2), stage.purpose = sv(s.table(3).string(0));
                qu.stages.push_back(std::move(stage));
            }
            quests_.push_back(std::move(qu));
        }
    }
    for (const ZaPhase &ph : phases_)  // (phases run events too)
        for (const ZaCmd &c : ph.cmds) if (c.id == 22 && !c.params.empty()) runs_[c.params[0]];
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
            if (c.name == "force_condition") continue;  // (always)
            std::string n = c.name;
            if (n.size() > 10 && n.compare(n.size() - 10, 10, "_condition") == 0) n.resize(n.size() - 10);
            std::string ps, op = c.op < 9 ? ops[c.op] : " ? ", one;
            for (const std::string &p : c.params) ps += (ps.empty() ? "" : ", ") + p;
            if ((n == "work" || n == "flag") && c.params.size() >= 2 && c.op >= 1 && c.op <= 6)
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
