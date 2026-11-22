#include "questnative.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "events.h"
#include "message.h"
#include "quests.h"

namespace ls {

namespace {
const uint64_t kEmpty = 0xcbf29ce484222645ull;     // (FNV of "": none)
const uint64_t kItemAdd = 0x6d35e2eab45c0f6eull;   // (item_add <id> <count>: the game gives it at quest_end)
const uint64_t kMoneyAdd = 0x5195731ee2bca693ull;  // (money_add <amount>: given at quest_end - not drawn in the box)
const char *const kPokeAddFile = "bin/pokemon/data/poke_add.bin";

// a poke_add preset of its own (bin/pokemon/data/poke_add.bin: root list 0 of {0 name, 1 species, 2 form, 5 level,
// ...}, each scalar 4 bytes; a copy of event_092, the one with a form field) - "" when it can't be made
std::string poke_preset(Game &g, const std::string &name, const QuestPoke &p, std::string &err) {
    int fi = g.find(quest_hash(kPokeAddFile));
    Bytes b;
    if (fi < 0 || !g.read(g.files()[fi], b, err)) { err = "no poke_add.bin"; return ""; }
    auto find = [&](const Bytes &x, const std::string &want) {
        fb::Vec v = fb::Table::root(fb::Buf{x.data(), x.size()}).vec(0);
        for (uint32_t i = 0; v && i < v.count; i++) if (v.table(i).string(0) == want) return (int)i;
        return -1;
    };
    int k = find(b, name);
    if (k < 0) {
        int like = find(b, "event_092");
        if (like < 0) { err = "no event_092 preset to copy"; return ""; }
        fb::GrowShape sh;
        sh.strs = {0};
        Bytes out;
        std::vector<size_t> made;
        if (!fb::grow(b, 0, {(uint32_t)like}, sh, out, made, err)) return "";
        b = std::move(out);
        k = (int)fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).count - 1;
    }
    fb::Table t = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table((uint32_t)k);
    auto put = [&](int f, uint32_t v) { if (uint16_t fo = t.field_off(f)) std::memcpy(b.data() + t.pos + fo, &v, 4); };
    put(1, (uint32_t)p.species), put(2, 0), put(5, (uint32_t)std::clamp(p.level, 1, 100));
    if (uint16_t fo = t.field_off(0); !fo || !fb::set_string(b, t.pos + fo, name)) { err = "its name can't be set"; return ""; }
    if (!g.write_mod(g.files()[fi], b, err)) return "";
    return name;
}
const char *const kSubFile = "bin/message/English/common/questlist_sub.dat";
const char *const kBoard = "bin/message/English/script/quest_borad.dat";

size_t chars(const std::string &s) {  // (UTF-8 characters)
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xc0) != 0x80;
    return n;
}

const QuestNpc *npc_of(const QuestDef &q, const std::string &name) {
    if (name.empty() || name == "giver") return q.giver_existing ? nullptr : &q.giver;
    for (const QuestNpc &n : q.npcs) if (n.name == name) return n.existing ? nullptr : &n;
    return nullptr;
}
std::string who(const QuestDef &q, const std::string &name) {
    if (name.empty() || name == "giver") return q.giver.name.empty() ? "them" : q.giver.name;
    return name;
}

// where a step's marker goes (false: nowhere - a catch, a wait...)
bool step_place(const QuestDef &q, const QuestStep &s, std::array<float, 3> &p) {
    if (s.kind == "go") { p = s.pos; return true; }
    if (s.kind == "collect") { if (s.spots.empty()) return false; p = s.spots[0]; return true; }
    if (s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle") {
        const QuestNpc *n = npc_of(q, s.npc);
        if (!n) return false;
        p = n->pos;
        return true;
    }
    return false;
}
}  // namespace

std::string quest_wrap(const std::string &text, size_t width) {
    std::string out, line;
    std::string para;
    auto flush_para = [&](const std::string &pp) {
        size_t a = 0;
        while (a < pp.size()) {
            while (a < pp.size() && pp[a] == ' ') a++;
            size_t z = pp.find(' ', a);
            if (z == std::string::npos) z = pp.size();
            std::string w = pp.substr(a, z - a);
            a = z;
            if (w.empty()) continue;
            if (line.empty()) line = w;
            else if (chars(line) + 1 + chars(w) <= width) line += " " + w;
            else out += line + "\n", line = w;
        }
        out += line, line.clear();
    };
    size_t a = 0;
    while (true) {
        size_t z = text.find('\n', a);
        flush_para(text.substr(a, z == std::string::npos ? std::string::npos : z - a));
        if (z == std::string::npos) break;
        out += "\n";
        a = z + 1;
    }
    return out;
}

std::string quest_step_objective(const QuestDef &q, const QuestStep &s) {
    if (!s.text.empty()) return s.text;
    char b[256];
    if (s.kind == "talk") return "Talk to " + who(q, s.npc);
    if (s.kind == "go") return s.place.empty() ? "Go to the marked place" : "Go to " + s.place;
    if (s.kind == "collect") return "Find " + (s.what.empty() ? std::string("the items") : s.what);
    if (s.kind == "catch") {
        std::snprintf(b, sizeof b, "Catch %s%s", s.count > 1 ? (std::to_string(s.count) + " x ").c_str() : "",
                      s.what.empty() ? ("#" + std::to_string(s.species)).c_str() : s.what.c_str());
        return b;
    }
    if (s.kind == "show") return "Show " + who(q, s.npc) + " " + (s.what.empty() ? "#" + std::to_string(s.species) : s.what);
    if (s.kind == "item")
        return "Bring " + who(q, s.npc) + " " + std::to_string(std::max(1, s.count)) + " " + (s.what.empty() ? "of item " + std::to_string(s.item) : s.what);
    if (s.kind == "battle") return s.what.empty() ? "Battle with " + who(q, s.npc) : "Defeat " + s.what;
    if (s.kind == "time") return s.when == "day" ? "Wait until it is day" : "Wait until night";
    if (s.kind == "wait") return "Wait a while";
    return "...";
}

std::vector<unsigned> quest_native_values(const QuestDef &q) {
    std::vector<unsigned> v{1};
    for (size_t i = 0; i < q.steps.size(); i++) v.push_back(10 * (unsigned)(i + 1));
    if (q.turn_in) v.push_back(10 * (unsigned)(q.steps.size() + 1));
    v.push_back(255);
    return v;
}

bool quest_make_native(Game &g, QuestDef &q, std::string &err, std::string *report) {
    QuestData &qd = quest_data();
    if (!qd.load(g, err)) return false;
    EventData &ed = event_data();
    std::string e2;
    ed.load(g, e2);
    int like = qd.find("sub_001");
    if (like < 0) { err = "no sub_001 to copy"; return false; }
    auto &qs = qd.quests();
    // its name: the one it had (made anew: out of the list first), else a free sub_9NN
    std::string name = q.native;
    uint32_t num = 0;
    if (int old = name.empty() ? -1 : qd.find(name); old >= 0) {
        num = qs[(size_t)old].number;
        if (!qd.remove(g, qs[(size_t)old], err)) return false;
    }
    if (name.empty())
        for (unsigned n = 901; n < 1000 && name.empty(); n++) {
            char nn[16];
            std::snprintf(nn, sizeof nn, "sub_%03u", n);
            if (qd.find(nn) < 0) name = nn;
        }
    if (name.empty()) { err = "no free sub_9NN name"; return false; }
    if (!num)
        for (const Quest &x : qd.quests()) if (!x.main() && x.number >= num) num = x.number + 1;
    like = qd.find("sub_001");
    if (qd.add(g, like, name, num, q.title, err) < 0) return false;

    // the rows: the stages (padded after the first when the rewards box needs more rows), the rewards
    std::vector<unsigned> stages = quest_native_values(q);
    struct Rw { uint64_t kind; std::vector<std::string> args; };
    std::vector<Rw> rewards;
    for (const QuestReward &it : q.items) rewards.push_back({kItemAdd, {std::to_string(it.id), std::to_string(std::max(1, it.n))}});
    // the money: a money_add row (the game's quest_end gives it); the Pokemon: a poke_add preset of the mod's each
    // ("lzq_<name>_<i>"), which the library adds with the game's poke_add once the request is done. The box draws only
    // items (its text rows take only the game's own reward labels: one of ours crashed the list), so both are also said
    // after the description. A shiny one: no preset field found for it - then the library gives the Pokemon and the money
    std::string also;
    bool all_native = true;
    for (size_t i = 0; i < q.pokemon.size(); i++) {
        const QuestPoke &p = q.pokemon[i];
        also += (also.empty() ? "" : ", ") + (p.shiny ? std::string("shiny ") : "") + (p.name.empty() ? "Pokémon #" + std::to_string(p.species) : p.name) +
                " (Lv. " + std::to_string(p.level) + ")";
        std::string pe, preset = p.shiny ? "" : poke_preset(g, "lzq_" + name + "_" + std::to_string(i), p, pe);
        // (no poke_add row: quest_end run inside the end event left it out - checked 2026-11-22; the library runs the
        // game's poke_add with the preset itself once the request is done, from the field, where it works)
        if (preset.empty()) { all_native = false; if (report && !p.shiny) *report += "Pokémon reward " + std::to_string(i) + ": " + pe + "\n"; }
    }
    if (q.money > 0) {
        also += (also.empty() ? "" : ", ") + std::to_string(q.money) + " money";
        rewards.push_back({kMoneyAdd, {std::to_string(q.money)}});
    }
    if (!all_native)  // (one the game can't give: the library gives the Pokemon and the money, so no rows of theirs)
        rewards.erase(std::remove_if(rewards.begin(), rewards.end(), [](const Rw &w) { return w.kind != kItemAdd; }), rewards.end());
    size_t rows = std::max(stages.size(), rewards.size());
    std::vector<uint32_t> values;
    std::vector<int> stage_of;  // (row -> stage index, -1 a padding row)
    values.push_back(stages[0]), stage_of.push_back(0);
    for (size_t i = stages.size(); i < rows; i++) values.push_back(0), stage_of.push_back(-1);
    for (size_t i = 1; i < stages.size(); i++) values.push_back(stages[i]), stage_of.push_back((int)i);
    if (!qd.set_rows(g, name, values, err)) return false;
    int k = qd.find(name);
    Quest &nq = qd.quests()[(size_t)k];

    // texts: the description (wrapped as the game's are) for every row's outline and the board; each stage's objective
    std::string desc = quest_wrap((q.description.empty() ? q.title : q.description) + (also.empty() ? "" : "\nAlso: " + also + "."), 58);
    std::string ol = "msg_questlist_outline_lzq_" + name;
    QuestData::put_line(g, kSubFile, ol, desc);
    QuestData::put_line(g, kBoard, "quest_desc_" + name, desc);
    std::string area = q.area;
    std::vector<std::pair<std::array<float, 3>, std::string>> made_zones;
    auto zone_at = [&](const std::array<float, 3> &p) -> std::string {  // (a trigger zone there - one already there reused)
        if (area.empty()) return "";
        for (auto &[zp, zn] : made_zones) if (std::fabs(zp[0] - p[0]) < 0.3f && std::fabs(zp[1] - p[1]) < 0.3f && std::fabs(zp[2] - p[2]) < 0.3f) return zn;
        std::string base = "pos_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + "_new_";
        for (const EvZone &z : ed.zones(g, area))
            if (z.name.rfind(base, 0) == 0 && !z.variants.empty()) {
                const float *v = z.variants[0].pos;
                if (std::fabs(v[0] - p[0]) < 0.3f && std::fabs(v[1] - p[1]) < 0.3f && std::fabs(v[2] - p[2]) < 0.3f) { made_zones.push_back({p, z.name}); return z.name; }
            }
        std::string ze;
        std::string zn = ed.add_zone(g, area, p.data(), ze);
        if (!zn.empty()) made_zones.push_back({p, zn});
        else if (report) *report += "no marker zone: " + ze + "\n";
        return zn;
    };
    int markers = 0;
    for (size_t r = 0; r < values.size(); r++) {
        qd.set_row_label(nq, r, true, quest_hash(ol));
        int si = stage_of[r];
        std::string obj;
        std::array<float, 3> place{};
        bool has_place = false;
        if (si > 0 && si <= (int)q.steps.size()) {
            const QuestStep &s = q.steps[(size_t)si - 1];
            obj = quest_step_objective(q, s), has_place = step_place(q, s, place);
        } else if (si > 0 && values[r] != 255) {  // (handed back)
            obj = "Return to " + who(q, "giver"), has_place = npc_of(q, "giver") != nullptr;
            if (has_place) place = q.giver.pos;
        } else if (si == 0) {  // (offered: the giver)
            has_place = npc_of(q, "giver") != nullptr;
            if (has_place) place = q.giver.pos;
        }
        if (!obj.empty()) {
            std::string label = "msg_questlist_purpose_lzq_" + name + "_" + std::to_string(values[r]);
            QuestData::put_line(g, kSubFile, label, quest_wrap(obj, 44));
            qd.set_row_label(nq, r, false, quest_hash(label));
        } else qd.set_row_label(nq, r, false, kEmpty);
        std::string zn = has_place ? zone_at(place) : "";
        qd.set_marker(nq, r, zn, zn.empty() ? "" : area);
        markers += !zn.empty();
        const Rw empty{kEmpty, {""}};
        const Rw &w = r < rewards.size() ? rewards[r] : empty;
        if (!qd.set_reward(nq, r, w.kind, w.args)) { err = "reward row " + std::to_string(r) + " not written"; return false; }
    }
    if (!q.giver.name.empty()) qd.set_client(g, nq, q.giver.name);

    // the banners: two events of the request's own (copies of ev_sub001_0010 / _0030, whose chunks have the commands):
    // the game's "Request N" / COMPLETE banner, then - once it's closed, the event paused meanwhile - 60 frames before
    // quest_start TRUE (progress 10, the game's guidance on) / quest_end TRUE (255, the rewards given). The wait is what
    // keeps it safe: an event returning the frame the banner closed crashed the game (the banner's text fetch,
    // 0x70015a6e68, 2026-11-22). (The editor's event code has no Wait(): raw yields.)
    bool events = true;
    for (int end = 0; end < 2; end++) {
        std::string ev = "ev_lzq_" + name + (end ? "_end" : "_start");
        bool have = std::any_of(ed.scripts().begin(), ed.scripts().end(), [&](const EvScript &s) { return s.name == ev; });
        std::string ee;
        if (!have && !ed.new_script(g, end ? "ev_sub001_0030" : "ev_sub001_0010", ev, ee)) { events = false; if (report) *report += ev + ": " + ee + "\n"; continue; }
        std::string body = std::string("r20.AppCommand.") + (end ? "CallMssnEnd" : "CallMssnStart") + "(H(\"" + name + "\"), 1)\n"
                           "for i = 1, 60 do _G.coroutine.yield() end\n"
                           "_G.AppCommand.ExecuteEventCommand(FnvHash64.new(\"" + (end ? "quest_end" : "quest_start") + "\"), FnvHash64.new(\"\"), \"" + name +
                           "\", \"TRUE\")\nreturn 0\n";
        if (!ed.set_method_source(g, ev, "Body", body, ee)) { events = false; if (report) *report += ev + " Body: " + ee + "\n"; }
    }

    if (!qd.save(g, err) || !messages().save(g, err) || !ed.save(g, err)) return false;
    q.native = name, q.native_events = events, q.native_rewards = all_native;
    if (report) {
        char b[256];
        std::snprintf(b, sizeof b, "%s #%u: %zu rows (%zu stages, %zu rewards%s), %d markers, banner events %s\n", name.c_str(), num, values.size(),
                      stages.size(), rewards.size(), all_native ? ", all given by the game" : "", markers, events ? "made" : "NOT made");
        *report += b;
    }
    return true;
}

}  // namespace ls
