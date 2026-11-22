#include "questbuilder.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

#include "../formats/message.h"
#include "../formats/pokemon.h"
#include "../formats/questdef.h"
#include "../formats/quests.h"
#include "../formats/za_questbin.h"
#include "scriptpanel.h"
#include "ui.h"

namespace ls {

namespace {

struct Builder {
    std::string dir;              // (the lua/ folder shown)
    std::vector<std::string> ids;
    std::string id;               // (the quest open; "" none)
    QuestDef q;
    std::string saved;            // (its JSON as last saved / read: dirty when it differs)
    std::string status;
    bool want_native = false;     // (Arceus: list it in the game's request list when saved)
    char new_id[64] = "my_quest";
    bool open = true, bring = false;
    std::function<void(const float *)> play;  // (the window's: kept for the tests)
};
Builder &B() { static Builder b; return b; }

std::string join_lines(const std::vector<std::string> &v) {
    std::string o;
    for (size_t i = 0; i < v.size(); i++) o += (i ? "\n" : "") + v[i];
    return o;
}
std::vector<std::string> split_lines(const std::string &t) {
    std::vector<std::string> v;
    std::istringstream in(t);
    for (std::string l; std::getline(in, l);) {
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!l.empty()) v.push_back(l);
    }
    return v;
}
int text_cb(ImGuiInputTextCallbackData *d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        std::string *s = (std::string *)d->UserData;
        s->resize((size_t)d->BufTextLen);
        d->Buf = s->data();
    }
    return 0;
}
bool edit_str(const char *label, std::string &s, float w = -1) {
    ImGui::SetNextItemWidth(w);
    return ImGui::InputText(label, s.data(), s.capacity() + 1, ImGuiInputTextFlags_CallbackResize, text_cb, &s);
}
// lines: one per row of a small multi-line box (each a page of the character's talk)
bool edit_lines(const char *label, std::vector<std::string> &v, const char *tip) {
    ImGui::PushID(label);
    std::string t = join_lines(v);
    ImGui::TextDisabled("%s", label);
    if (tip) ImGui::SetItemTooltip("%s", tip);
    float h = ImGui::GetTextLineHeight() * (float)std::clamp((int)v.size() + 1, 2, 6) + 8;
    bool ch = ImGui::InputTextMultiline("##l", t.data(), t.capacity() + 1, ImVec2(-1, h), ImGuiInputTextFlags_CallbackResize, text_cb, &t);
    if (ch) v = split_lines(t);
    ImGui::PopID();
    return ch;
}
bool pos_row(const char *label, std::array<float, 3> &p, LevelView &lv) {
    ImGui::PushID(label);
    bool ch = false;
    ImGui::SetNextItemWidth(260);
    ch |= ImGui::DragFloat3(label, p.data(), 0.1f, 0, 0, "%.2f");
    ImGui::SameLine();
    if (ImGui::SmallButton("At the camera")) { std::memcpy(p.data(), lv.camera_target(), 12), ch = true; }
    ImGui::SetItemTooltip("Where the level view's camera looks (the spot in the middle of the view)");
    ImGui::SameLine();
    if (ImGui::SmallButton("Look")) lv.focus_on(p.data(), 10);
    ImGui::PopID();
    return ch;
}
std::string level_area(LevelView &lv) {
    if (!lv.level()) return "";
    const std::string &s = lv.level()->scene_path;
    return s.rfind("ha_area", 0) == 0 ? s : "";
}
bool npc_row(QuestNpc &n, LevelView &lv, bool za, std::string &area, bool giver) {
    bool ch = false;
    ch |= edit_str("Name", n.name, 220);
    if (giver) {
        ImGui::SameLine();
        ch |= ImGui::Checkbox("Made by another script", &n.existing);
        ImGui::SetItemTooltip("A character one of the mod's scripts makes already (a Studio NPC, say): found by its name");
    }
    if (n.existing) return ch;
    ch |= edit_str("Model", n.model, 260);
    ImGui::SetItemTooltip(za ? "A station NPC's id (npc_A04_z02_02_0002) - empty: the nearest townsperson's look"
                             : "A character id (tr0036_00_senpai_m) or a placement of the area - empty: a villager's look");
    if (!za) {
        ImGui::SameLine();
        ch |= ImGui::Checkbox("Dressed", &n.dressed);
        ImGui::SetItemTooltip("In the player's outfit (walks like the player)");
    }
    std::array<float, 3> was = n.pos;
    ch |= pos_row("Position", n.pos, lv);
    if (n.pos != was && !za && !level_area(lv).empty()) area = level_area(lv);
    ImGui::SetNextItemWidth(160);
    ch |= ImGui::DragFloat("Facing", &n.yaw, 1, -360, 360, "%.0f deg");
    return ch;
}
std::string species_label(Game &g, int sp) { return sp > 0 ? pokemon_data().name(g, sp) : "-"; }

// the marks over the level for the quest open: its characters, places and spots
void mark(Builder &b, LevelView &lv) {
    std::vector<LevelView::Mark> m;
    auto add = [&](const std::array<float, 3> &p, const std::string &t, float ring = 0) {
        LevelView::Mark k;
        std::memcpy(k.p, p.data(), 12);
        k.text = t, k.col = 0xff54c2eeu, k.ring = ring;  // (gold, ABGR)
        m.push_back(std::move(k));
    };
    if (!b.id.empty()) {
        if (!b.q.giver.existing) add(b.q.giver.pos, b.q.giver.name + " (" + b.q.title + ": gives it)");
        for (const QuestNpc &n : b.q.npcs) if (!n.existing) add(n.pos, n.name + " (" + b.q.title + ")");
        for (size_t i = 0; i < b.q.steps.size(); i++) {
            const QuestStep &s = b.q.steps[i];
            std::string n = std::to_string(i + 1) + ". ";
            if (s.kind == "go") add(s.pos, n + (s.place.empty() ? "go here" : s.place), s.radius);
            if (s.kind == "collect")
                for (size_t k = 0; k < s.spots.size(); k++) add(s.spots[k], n + (s.one.empty() ? "find" : s.one) + " " + std::to_string(k + 1), s.radius);
        }
    }
    lv.set_quest_marks(std::move(m));
}

void open_quest(Builder &b, const std::string &id, LevelView &lv) {
    std::string err;
    QuestDef q;
    if (!quest_load(b.dir, id, q, err)) { b.status = err; return; }
    b.q = q, b.id = id, b.saved = quest_to_json(q), b.want_native = !q.native.empty();
    mark(b, lv);
}

// Arceus: the game's request list entry (a copy of sub_001 under a free sub_9NN name: the Quests panel's New request),
// its title, description and objective the quest's; the quest sets its progress (10 on, 255 done)
bool make_native(Game &g, QuestDef &q, std::string &err) {
    QuestData &qd = quest_data();
    if (!qd.load(g, err)) return false;
    auto &qs = qd.quests();
    int like = -1;
    for (size_t i = 0; i < qs.size(); i++) if (qs[i].name == "sub_001") like = (int)i;
    if (like < 0) { err = "no sub_001 to copy"; return false; }
    std::string name;
    for (unsigned n = 901; n < 1000 && name.empty(); n++) {
        char nn[16];
        std::snprintf(nn, sizeof nn, "sub_%03u", n);
        if (std::none_of(qs.begin(), qs.end(), [&](const Quest &x) { return x.name == nn; })) name = nn;
    }
    uint32_t num = 0;
    for (const Quest &x : qs) if (!x.main() && x.number >= num) num = x.number + 1;
    int k = qd.add(g, like, name, num, q.title, err);
    if (k < 0) return false;
    Quest &nq = qd.quests()[(size_t)k];
    std::string obj = q.steps.empty() ? q.description : (q.steps[0].text.empty() ? q.description : q.steps[0].text);
    for (size_t s = 0; s < nq.stages.size(); s++) {
        if (nq.stages[s].value > 1 && nq.stages[s].value < 255 && nq.stages[s].objective) qd.set_text(g, nq, nq.stages[s].objective, obj);
        if (nq.stages[s].outline && nq.stages[s].outline != 0xcbf29ce484222645ull) qd.set_text(g, nq, nq.stages[s].outline, q.description.empty() ? q.title : q.description);
        qd.set_marker(nq, s, "", "");
        for (size_t i = 0; i < nq.stages[s].rewards.size(); i++)  // (the copied request's own reward: none - the quest gives its own)
            if (nq.stages[s].rewards[i].args.size() >= 2) qd.set_reward_arg(nq, s, i, 1, "0");
    }
    if (!q.giver.name.empty()) qd.set_client(g, nq, q.giver.name);
    MsgFile *m = messages().get(g, "bin/message/English/script/quest_borad.dat");
    int li = m ? m->find("quest_desc_" + name) : -1;
    if (li >= 0) messages().set("bin/message/English/script/quest_borad.dat", (size_t)li, q.description.empty() ? q.title : q.description);
    if (!qd.save(g, err) || !messages().save(g, err)) return false;
    q.native = name;
    return true;
}

bool save(Builder &b, Game &g, LevelView &lv) {
    bool za = g.kind() == GameKind::ZA;
    std::string err;
    if (b.q.id != b.id && !b.id.empty() && !b.q.id.empty()) quest_remove(b.dir, b.id, err);  // (renamed)
    if (!za && b.want_native && b.q.native.empty()) {
        if (!make_native(g, b.q, err)) b.status = "Not listed in the request list: " + err + " - ";
        else b.status = "Listed in the game's request list as " + b.q.native + " - ";
    } else b.status.clear();
    if (!za && !b.want_native) b.q.native.clear();
    if (za && b.want_native) {  // (Z-A: its side mission entry, written anew with every save: steps and texts follow)
        if (b.q.native.empty()) b.q.native = "auto";
        if (!za_native_save(g, b.q, err)) b.status = "Not in the side missions: " + err + " - ", b.q.native.clear();
        else b.status = "Side mission " + b.q.native + " (SYS_WORK_QUEST_" + std::to_string(b.q.native_work) + ") - ";
    }
    if (za && !b.want_native && !b.q.native.empty()) {  // (taken off the list)
        if (za_native_remove(g, b.q.native, err)) b.q.native.clear(), b.q.native_work = 0;
    }
    if (!quest_save(b.dir, b.q, za, err)) { b.status += err; return false; }
    b.id = b.q.id, b.saved = quest_to_json(b.q);
    b.ids = quest_ids(b.dir);
    b.status += "Saved lua/quests/" + b.id + ".lua (a running game runs it at once)";
    mark(b, lv);
    return true;
}

const char *kind_label(const std::string &k) {
    if (k == "talk") return "Talk to someone";
    if (k == "go") return "Go to a place";
    if (k == "collect") return "Find things (spots)";
    if (k == "catch") return "Catch a species";
    if (k == "show") return "Show a species";
    if (k == "item") return "Bring items";
    if (k == "battle") return "Win a battle";
    if (k == "time") return "Wait for night / day";
    if (k == "wait") return "Wait a while";
    if (k == "custom") return "Custom (script)";
    return k.c_str();
}
bool kind_ok(const std::string &k, bool za) { return !(za && k == "battle") && !(!za && k == "time"); }

QuestStep new_step(const std::string &kind, LevelView &lv, const QuestDef &q) {
    QuestStep s;
    s.kind = kind;
    const float *c = lv.camera_target();
    std::array<float, 3> at{c[0], c[1], c[2]};
    if (kind == "go") s.pos = at, s.radius = 5;
    if (kind == "collect") s.spots = {at}, s.radius = 1.6f, s.one = "one";
    if (kind == "catch" || kind == "show") s.species = 25, s.what = "a Pikachu";
    if (kind == "item") s.item = 1, s.count = 1;
    if (kind == "battle") s.encounter = "aipom01", s.what = "the Aipom";
    if (kind == "talk" && !q.npcs.empty()) s.npc = q.npcs.back().name;
    return s;
}

bool step_editor(Game &g, QuestDef &q, QuestStep &s, LevelView &lv, bool za) {
    bool ch = false;
    ch |= edit_str("Objective", s.text);
    ImGui::SetItemTooltip("What the tracker says (empty: the library's own words, e.g. \"Talk to Rene\")");
    auto who = [&]() {
        std::vector<std::string> names = {"giver"};
        for (const QuestNpc &n : q.npcs) names.push_back(n.name);
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("Who", s.npc == "giver" ? ("the giver (" + q.giver.name + ")").c_str() : s.npc.c_str())) {
            for (const std::string &n : names)
                if (ImGui::Selectable(n == "giver" ? ("the giver (" + q.giver.name + ")").c_str() : n.c_str(), s.npc == n)) s.npc = n, ch = true;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Characters: the giver, or the quest's own (Characters, below)");
    };
    if (s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle") who();
    if (s.kind == "go") {
        ch |= pos_row("Place", s.pos, lv);
        ImGui::SetNextItemWidth(120);
        ch |= ImGui::DragFloat("Radius (m)", &s.radius, 0.1f, 1, 100, "%.1f");
        ImGui::SameLine();
        ch |= edit_str("Its name", s.place, 200);
    }
    if (s.kind == "collect") {
        int del = -1;
        for (size_t k = 0; k < s.spots.size(); k++) {
            ImGui::PushID((int)k);
            ch |= pos_row(("Spot " + std::to_string(k + 1)).c_str(), s.spots[k], lv);
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) del = (int)k;
            ImGui::PopID();
        }
        if (del >= 0) s.spots.erase(s.spots.begin() + del), ch = true;
        if (ImGui::SmallButton("+ a spot at the camera")) { const float *c = lv.camera_target(); s.spots.push_back({c[0], c[1], c[2]}); ch = true; }
        ImGui::SetNextItemWidth(120);
        ch |= ImGui::DragFloat("Pick-up distance (m)", &s.radius, 0.1f, 0.5f, 10, "%.1f");
        ch |= edit_str("One of them is", s.one, 200);
        ImGui::SetItemTooltip("For the notice: \"Found a charm piece (2/3)\"");
    }
    if (s.kind == "catch" || s.kind == "show") {
        ImGui::SetNextItemWidth(120);
        ch |= ImGui::InputInt("Species (dex)", &s.species);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", species_label(g, s.species).c_str());
        if (s.kind == "catch") { ImGui::SetNextItemWidth(120); ch |= ImGui::InputInt("How many", &s.count); }
    }
    if (s.kind == "item") {
        ImGui::SetNextItemWidth(120);
        ch |= ImGui::InputInt("Item id", &s.item);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        ch |= ImGui::InputInt("How many", &s.count);
        ch |= ImGui::Checkbox("Taken from the bag", &s.take);
    }
    if (s.kind == "battle") {
        ch |= edit_str("Encounter", s.encounter, 200);
        ImGui::SetItemTooltip("An event encounter of bin/pokemon/data/poke_event_encount.bin: aipom01 (Aipom Lv 30), yukimenoko01 ...");
    }
    if (s.kind == "time") {
        int w = s.when == "day" ? 1 : 0;
        ImGui::SetNextItemWidth(160);
        if (ImGui::Combo("Until", &w, "night\0day\0")) s.when = w ? "day" : "night", ch = true;
    }
    if (s.kind == "wait") { ImGui::SetNextItemWidth(120); ch |= ImGui::DragFloat("Seconds", &s.seconds, 1, 1, 36000, "%.0f"); }
    if (s.kind == "collect" || s.kind == "catch" || s.kind == "show" || s.kind == "item" || s.kind == "battle") ch |= edit_str("What (in words)", s.what, 260);
    if (za && B().want_native) {
        ch |= edit_str("Map marker", s.marker, 260);
        ImGui::SetItemTooltip("Side missions: a game object the map's guidance points at while this step is on - a station\n"
                              "NPC (npc_sub03_0003), a place (pos_...), a door (mj_...). Empty: none (the quest's own diamond).");
    }
    bool npc_kind = s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle";
    ch |= edit_lines(npc_kind ? "What they say when it's done" : "Shown when it's done", s.lines, nullptr);
    if (s.kind == "show" || s.kind == "item") ch |= edit_lines("What they say when it's missing", s.missing, nullptr);
    return ch;
}

}  // namespace

void quest_builder_open() { B().open = true, B().bring = true; }

void quest_builder_window(Game &g, LevelView &lv, const std::string &lua_dir, const std::function<void(const float *)> &play) {
    Builder &b = B();
    bool za = g.kind() == GameKind::ZA;
    b.play = play;
    if (b.dir != lua_dir) {
        b.dir = lua_dir, b.id.clear(), b.ids = quest_ids(lua_dir);
        mark(b, lv);
    }
    if (!b.open) return;
    if (b.bring) ImGui::SetNextWindowFocus(), b.bring = false;
    if (!ImGui::Begin("Quest Builder", &b.open)) { ImGui::End(); return; }
    if (lua_dir.empty()) {
        ImGui::TextWrapped("Open a mod (the toolbar's Mod) to make quests in it. A quest is a giver, what they say, steps (talk to "
                           "someone, go somewhere, find things, catch or show a Pokemon, bring items...) and rewards - the game "
                           "keeps its progress per save and shows a tracker and a journal (J).");
        ImGui::End();
        return;
    }
    // the mod's quests
    ImGui::BeginChild("##qs", ImVec2(200, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    for (const std::string &id : b.ids)
        if (ImGui::Selectable(id.c_str(), b.id == id)) {
            if (quest_to_json(b.q) != b.saved && !b.id.empty()) b.status = "Unsaved changes in " + b.id + " dropped";
            open_quest(b, id, lv);
        }
    if (b.ids.empty()) ImGui::TextDisabled("(no quests yet)");
    ImGui::Separator();
    ImGui::TextDisabled("A new one's id");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##nid", b.new_id, sizeof b.new_id);
    if (ImGui::Button("New quest")) {
        std::string id = b.new_id;
        if (std::find(b.ids.begin(), b.ids.end(), id) != b.ids.end()) b.status = id + " exists already";
        else {
            b.q = quest_example(za, lv.camera_target(), level_area(lv));
            b.q.id = id;
            b.id = id, b.saved.clear(), b.want_native = false;
            b.status = "New quest " + id + ": its giver is where the camera looks - Save writes it into the mod";
            mark(b, lv);
        }
    }
    ImGui::SetItemTooltip("A new quest, its giver where the level view's camera looks, one step to start from");
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##q");
    if (b.id.empty()) {
        ImGui::TextWrapped("Pick a quest, or make one (left): a giver placed in the level, their lines, steps from templates, "
                           "rewards. Saved as Lua the recomp's Legends Lua runs (lua/quests/<id>.lua, its source beside it as "
                           ".json): the player is offered it by talking to the giver, the game shows the objective and a "
                           "marker, keeps the progress per save, and lists it in the journal (J, or R + d-pad down).");
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    QuestDef &q = b.q;
    bool dirty = quest_to_json(q) != b.saved;
    // the bar: save, play, delete
    if (ImGui::Button(dirty ? "Save *" : "Save")) save(b, g, lv);
    ImGui::SameLine();
    if (ImGui::Button("Play here")) {
        if (dirty) save(b, g, lv);
        std::array<float, 3> at = q.giver.pos;
        float yr = q.giver.yaw * 3.14159265f / 180.0f;
        at[0] += std::sin(yr) * 2.0f, at[2] += std::cos(yr) * 2.0f;  // (in front of the giver)
        play(at.data());
    }
    ImGui::SetItemTooltip("Saves, then starts the game with the mod, the player put in front of the giver");
    ImGui::SameLine();
    if (ImGui::Button("Play")) { if (dirty) save(b, g, lv); play(nullptr); }
    ImGui::SameLine();
    if (ImGui::Button("Delete")) ImGui::OpenPopup("##qdel");
    if (ImGui::BeginPopup("##qdel")) {
        ImGui::Text("Delete the quest %s from the mod?", b.id.c_str());
        if (ImGui::Button("Delete it")) {
            std::string err;
            if (za && !b.q.native.empty()) za_native_remove(g, b.q.native, err);  // (its side mission entry too)
            quest_remove(b.dir, b.id, err);
            b.status = "Deleted " + b.id;
            b.id.clear(), b.ids = quest_ids(b.dir);
            mark(b, lv);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (b.id.empty()) { ImGui::EndChild(); ImGui::End(); return; }
    std::string problems = quest_check(q, za);
    if (!problems.empty()) ImGui::TextColored(ImVec4(1, 0.7f, 0.35f, 1), "%s", problems.c_str());
    bool ch = false;
    if (ImGui::CollapsingHeader("The quest", ImGuiTreeNodeFlags_DefaultOpen)) {
        ch |= edit_str("Id", q.id, 220);
        ImGui::SetItemTooltip("Its file's name and how scripts know it (letters, digits, _)");
        ch |= edit_str("Title", q.title);
        std::vector<std::string> d = split_lines(q.description);
        if (edit_lines("Description (the offer window shows it)", d, nullptr)) q.description = join_lines(d), ch = true;
        if (!za) {
            ch |= edit_str("Area", q.area, 160);
            ImGui::SetItemTooltip("The Arceus area its places are in (ha_area01...): set when a place is put at the camera in an open area");
        }
    }
    if (ImGui::CollapsingHeader("The giver", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("giver");
        ch |= npc_row(q.giver, lv, za, q.area, true);
        ImGui::PopID();
    }
    if (ImGui::CollapsingHeader("What the giver says", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("One line per row: each is a page of their talk (A for the next).");
        ch |= edit_lines("Offering it", q.offer, "Said when the player talks to them first; then the quest's window: Accept / Not now");
        ch |= edit_lines("Accepted", q.accept, nullptr);
        ch |= edit_lines("Not now", q.decline, nullptr);
        ch |= edit_lines("While it's on", q.progress, "Talked to while the quest is on (and they aren't what the step is about)");
        ch |= edit_lines("Handing it in", q.done, "When every step is done and the player comes back: then the rewards");
        ch |= edit_lines("Afterwards", q.after, nullptr);
        ch |= edit_lines("Not yet (what it needs isn't done)", q.locked, nullptr);
    }
    if (ImGui::CollapsingHeader("Steps", ImGuiTreeNodeFlags_DefaultOpen)) {
        int del = -1, up = -1;
        for (size_t i = 0; i < q.steps.size(); i++) {
            QuestStep &st = q.steps[i];
            ImGui::PushID((int)i);
            std::string head = std::to_string(i + 1) + ". " + kind_label(st.kind) + (st.text.empty() ? "" : ":  " + st.text);
            bool open = ImGui::TreeNodeEx("##st", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap, "%s", head.c_str());
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 70);
            if (ImGui::SmallButton("^") && i > 0) up = (int)i;
            ImGui::SameLine();
            if (ImGui::SmallButton("v") && i + 1 < q.steps.size()) up = (int)i + 1;
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) del = (int)i;
            if (open) {
                ImGui::SetNextItemWidth(220);
                if (ImGui::BeginCombo("Kind", kind_label(st.kind))) {
                    for (const std::string &k : quest_step_kinds()) {
                        if (!kind_ok(k, za)) continue;
                        if (ImGui::Selectable(kind_label(k), st.kind == k)) { QuestStep n = new_step(k, lv, q); n.text = st.text, n.lines = st.lines; st = n, ch = true; }
                        ImGui::SetItemTooltip("%s", quest_step_help(k));
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("(?)");
                ImGui::SetItemTooltip("%s", quest_step_help(st.kind));
                ch |= step_editor(g, q, st, lv, za);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (del >= 0) q.steps.erase(q.steps.begin() + del), ch = true;
        if (up > 0) std::swap(q.steps[(size_t)up], q.steps[(size_t)up - 1]), ch = true;
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("##addstep", "+ Add a step")) {
            for (const std::string &k : quest_step_kinds()) {
                if (!kind_ok(k, za)) continue;
                if (ImGui::Selectable(kind_label(k))) q.steps.push_back(new_step(k, lv, q)), ch = true;
                ImGui::SetItemTooltip("%s", quest_step_help(k));
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Places and spots start where the level view's camera looks.");
        ch |= ImGui::Checkbox("Hand it in to the giver at the end", &q.turn_in);
        ImGui::SetItemTooltip("Off: the rewards come as the last step is done");
    }
    if (ImGui::CollapsingHeader("Characters", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("The quest's own characters (besides the giver), for its steps' \"Who\". Made while it's on.");
        int del = -1;
        for (size_t i = 0; i < q.npcs.size(); i++) {
            ImGui::PushID((int)i + 500);
            ImGui::Separator();
            std::string was = q.npcs[i].name;
            ch |= npc_row(q.npcs[i], lv, za, q.area, true);
            if (q.npcs[i].name != was)
                for (QuestStep &st : q.steps) if (st.npc == was) st.npc = q.npcs[i].name;  // (renamed: the steps follow)
            if (ImGui::SmallButton("Remove this character")) del = (int)i;
            ImGui::PopID();
        }
        if (del >= 0) q.npcs.erase(q.npcs.begin() + del), ch = true;
        if (ImGui::Button("+ A character at the camera")) {
            QuestNpc n;
            n.name = "Character " + std::to_string(q.npcs.size() + 1);
            const float *c = lv.camera_target();
            n.pos = {c[0], c[1], c[2]};
            if (!za && !level_area(lv).empty()) q.area = level_area(lv);
            q.npcs.push_back(n), ch = true;
        }
    }
    if (ImGui::CollapsingHeader("Rewards", ImGuiTreeNodeFlags_DefaultOpen)) {
        int del = -1;
        for (size_t i = 0; i < q.items.size(); i++) {
            ImGui::PushID((int)i + 700);
            ImGui::SetNextItemWidth(100);
            ch |= ImGui::InputInt("Item id", &q.items[i].id);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90);
            ch |= ImGui::InputInt("x", &q.items[i].n);
            ImGui::SameLine();
            ch |= edit_str("Its name", q.items[i].name, 160);
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) del = (int)i;
            ImGui::PopID();
        }
        if (del >= 0) q.items.erase(q.items.begin() + del), ch = true;
        if (ImGui::SmallButton("+ Item")) q.items.push_back({za ? 4 : 1710, 1, "Poke Ball"}), ch = true;
        ImGui::SameLine();
        ImGui::TextDisabled(za ? "(Poke Ball 4)" : "(Hisui's Poke Ball 1710)");
        del = -1;
        for (size_t i = 0; i < q.pokemon.size(); i++) {
            ImGui::PushID((int)i + 800);
            ImGui::SetNextItemWidth(100);
            ch |= ImGui::InputInt("Species", &q.pokemon[i].species);
            ImGui::SameLine();
            ImGui::TextDisabled("%s", species_label(g, q.pokemon[i].species).c_str());
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90);
            ch |= ImGui::InputInt("Lv", &q.pokemon[i].level);
            ImGui::SameLine();
            ch |= ImGui::Checkbox("Shiny", &q.pokemon[i].shiny);
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) del = (int)i;
            ImGui::PopID();
        }
        if (del >= 0) q.pokemon.erase(q.pokemon.begin() + del), ch = true;
        if (ImGui::SmallButton("+ Pokemon")) q.pokemon.push_back({25, 10, false, "Pikachu"}), ch = true;
        ImGui::SetItemTooltip("Into the first empty box slot");
        ImGui::SetNextItemWidth(140);
        ch |= ImGui::InputInt("Money", &q.money);
    }
    if (ImGui::CollapsingHeader("What it needs first")) {
        ImGui::SetNextItemWidth(140);
        ch |= ImGui::InputInt(za ? "Story phase at least" : "Story (WPHA_STORY) at least", &q.story);
        ImGui::SetItemTooltip("0: none. The game's own story progress value");
        std::string after = join_lines(q.after_quests);
        std::vector<std::string> v = q.after_quests;
        if (edit_lines("Quests done first (their ids)", v, nullptr)) q.after_quests = v, ch = true;
        (void)after;
        ch |= ImGui::Checkbox("Taken without asking (no Accept window)", &q.auto_accept);
    }
    if (za && ImGui::CollapsingHeader("The game's side missions")) {
        ch |= ImGui::Checkbox("Also list it in the game's side missions (Map > X > Side)", &b.want_native);
        ImGui::SetItemTooltip("An entry of its own in the game's side mission list (ik_event/bin/quest/sub_quest.bin), written\n"
                              "when saved: its title, description, client, rewards and one goal per step, in every language.\n"
                              "The quest keeps its progress in a spare work of the save (10 per step, 255 done) and shows\n"
                              "the game's own accepted / complete banners. Listed once taken.");
        if (!q.native.empty() && q.native != "auto") ImGui::TextDisabled("Listed as %s, progress in SYS_WORK_QUEST_%d", q.native.c_str(), q.native_work);
    }
    if (!za && ImGui::CollapsingHeader("The game's request list")) {
        ch |= ImGui::Checkbox("Also list it in the game's own requests (the Arc Phone)", &b.want_native);
        ImGui::SetItemTooltip("A request list entry of its own (a copy of sub_001, its title, description and objective the quest's),\n"
                              "made when saved; the quest sets its progress as it goes (on: 10, done: 255).\n"
                              "The game's requests open after the story's first chapters (phase 12000).");
        if (!q.native.empty()) ImGui::TextDisabled("Listed as %s", q.native.c_str());
    }
    if (ch) mark(b, lv);
    if (!b.status.empty()) ImGui::TextDisabled("%s", b.status.c_str());
    ImGui::EndChild();
    ImGui::End();
}

// LS_TEST_QUESTS="new <id>; step go; npc; step talk; native; save; load <id>" - each one logged ([quests-test])
void quest_builder_test(Game &g, LevelView &lv, const std::string &lua_dir) {
    const char *t = std::getenv("LS_TEST_QUESTS");
    if (!t) return;
    Builder &b = B();
    b.dir = lua_dir, b.ids = quest_ids(lua_dir);
    bool za = g.kind() == GameKind::ZA;
    std::stringstream in(t);
    for (std::string cmd; std::getline(in, cmd, ';');) {
        while (!cmd.empty() && cmd[0] == ' ') cmd.erase(0, 1);
        std::string w, arg;
        std::stringstream c(cmd);
        c >> w >> arg;
        if (w == "new") {
            b.q = quest_example(za, lv.camera_target(), level_area(lv));
            b.q.id = arg.empty() ? "test_quest" : arg, b.id = b.q.id, b.saved.clear();
        } else if (w == "load") open_quest(b, arg, lv);
        else if (w == "step") b.q.steps.push_back(new_step(arg, lv, b.q));
        else if (w == "npc") {
            QuestNpc n;
            n.name = "Character " + std::to_string(b.q.npcs.size() + 1);
            const float *p = lv.camera_target();
            n.pos = {p[0] + 4, p[1], p[2] + 4};
            b.q.npcs.push_back(n);
        } else if (w == "native") b.want_native = true;
    else if (w == "marker" && !b.q.steps.empty()) b.q.steps.back().marker = arg;
        else if (w == "play" && b.play) {  // (Play here, in front of the giver: LS_PLAY_DRY logs what would start)
            std::array<float, 3> at = b.q.giver.pos;
            float yr = b.q.giver.yaw * 3.14159265f / 180.0f;
            at[0] += std::sin(yr) * 2.0f, at[2] += std::cos(yr) * 2.0f;
            b.play(at.data());
        }
        else if (w == "save") save(b, g, lv);
        std::printf("[quests-test] %s: %s | quest %s, %zu steps, %zu characters%s | %s\n", w.c_str(), arg.c_str(), b.q.id.c_str(), b.q.steps.size(), b.q.npcs.size(),
                    b.q.native.empty() ? "" : (" native " + b.q.native).c_str(), b.status.c_str());
    }
    std::string chk = quest_check(b.q, za);
    std::printf("[quests-test] check: %s\n", chk.empty() ? "fine" : chk.c_str());
    std::printf("[quests-test] lua:\n%s", quest_to_lua(b.q, za).c_str());
    mark(b, lv);
}

}  // namespace ls
