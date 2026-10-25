#include "questpanel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../formats/events.h"
#include "../formats/message.h"
#include "../formats/quests.h"
#include "eventpanel.h"
#include "imgui.h"
#include "undo.h"

namespace ls {

namespace {

struct State {
    int sel = -1;
    char filter[64] = "";
    std::string status;
} g_q;

// a text box committed when left: true with the new text
bool text_box(const char *id, const std::string &cur, std::string &out, float h = 0) {
    static char buf[2048];
    static ImGuiID editing = 0;
    ImGuiID me = ImGui::GetID(id);
    if (editing != me) std::snprintf(buf, sizeof buf, "%s", cur.c_str());
    bool multi = h > 0;
    if (multi) ImGui::InputTextMultiline(id, buf, sizeof buf, ImVec2(-1, h));
    else ImGui::SetNextItemWidth(-1), ImGui::InputText(id, buf, sizeof buf);
    if (ImGui::IsItemActivated()) editing = me;
    if (ImGui::IsItemDeactivated() && editing == me) {
        editing = 0;
        if (cur != buf) { out = buf; return true; }
    }
    return false;
}

// a trigger built for the request: talking to npc (when its progress is `when` - compared by op) says a new line, then
// does `act` (quest_start / quest_progress_set / quest_end) - one undo step
bool wire(Game &g, const Quest &q, const std::string &area, const std::string &npc, uint64_t op, const std::string &when,
          uint64_t act, const std::vector<std::string> &act_args, const std::string &text, std::string &err) {
    EventData &ed = event_data();
    std::string dat = "script/z_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + ".dat";
    MsgFile *mf = messages().get(g, "bin/message/English/" + dat);
    if (!mf) { err = "no message file " + dat; return false; }
    std::string label;
    for (int n = 1; label.empty() || mf->find(label) >= 0; n++) label = "msg_" + q.name + "_talk_" + std::to_string(n);
    if (!messages().add_line(g, "bin/message/English/" + dat, label, "[VAR BD06 0000]" + text)) { err = "the line can't be added"; return false; }
    ed.note_line(label, "bin/message/English/" + dat, mf->lines.size() - 1);
    EvTriggerDef d;
    d.where_kind = 0xab00e1a6f5d27687ull, d.where = npc;  // (npc_talk)
    d.conds.push_back({0x2041c674206fe0a7ull, op, q.name, when, ""});  // (quest_progress_condition)
    d.actions.push_back({0xea08f03627ca535full, {label, dat, npc}});  // (simple_message_chara)
    d.actions.push_back({act, act_args});
    const std::string file = EventData::own_trigger_path();
    const Bytes *b = ed.file_bytes(file);
    if (!b) { err = "no " + file; return false; }
    Bytes before = *b;
    if (ed.add_own_trigger(g, d, err) < 0) return false;
    Bytes after = *ed.file_bytes(file);
    auto put = [file](const Bytes &x) { event_data().restore_file(file, x); undo_stack().drop(UndoOwner::Events); };
    undo_stack().drop(UndoOwner::Events);
    undo_stack().push({"wire " + q.name, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
    return true;
}

}  // namespace

void quests_window(Game &g, LevelView &lv) {
    ImGui::Begin("Quests", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (g.kind() != GameKind::Arceus) {
        ImGui::TextWrapped("Legends: Arceus's requests are shown here. Z-A's missions: not readable yet.");
        ImGui::End();
        return;
    }
    QuestData &qd = quest_data();
    std::string err;
    if (!qd.load(g, err)) { ImGui::TextDisabled("No requests read %s", err.c_str()); ImGui::End(); return; }
    std::vector<Quest> &qs = qd.quests();
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint("##qf", "filter (name, title, client)", g_q.filter, sizeof g_q.filter);
    if (!g_q.status.empty()) ImGui::SameLine(), ImGui::TextColored(ImVec4(1, 0.75f, 0.4f, 1), "%s", g_q.status.c_str());
    float list_w = std::max(260.0f, ImGui::GetContentRegionAvail().x * 0.32f);
    ImGui::BeginChild("##ql", ImVec2(list_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    std::string want = g_q.filter;
    for (char &c : want) c = (char)std::tolower((unsigned char)c);
    bool main_shown = false, sub_shown = false;
    for (size_t i = 0; i < qs.size(); i++) {
        const Quest &q = qs[i];
        std::string title = qd.text(g, q, q.title), client = qd.text(g, q, q.client, true);
        std::string label = (q.main() ? q.name : "#" + std::to_string(q.number) + " " + q.name) + "  " + title + (client.empty() ? "" : "  (" + client + ")");
        std::string low = label;
        for (char &c : low) c = (char)std::tolower((unsigned char)c);
        if (!want.empty() && low.find(want) == std::string::npos) continue;
        if (q.main() && !main_shown) ImGui::SeparatorText("Main missions"), main_shown = true;
        if (!q.main() && !sub_shown) ImGui::SeparatorText("Requests"), sub_shown = true;
        ImGui::PushID((int)i);
        if (ImGui::Selectable(label.c_str(), g_q.sel == (int)i)) g_q.sel = (int)i;
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##qi", ImVec2(0, 0));
    if (g_q.sel < 0 || g_q.sel >= (int)qs.size()) {
        ImGui::TextWrapped("Pick a request. Each has a title, a client, and stages: a progress value each (1 open, then its "
                           "steps, 255 done) with an objective shown in the request list, rewards, and a map marker. "
                           "Triggers move it: quest_start (to its first step), quest_progress_set, quest_end.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    Quest &q = qs[(size_t)g_q.sel];
    std::string v;
    ImGui::Text("%s  #%u", q.name.c_str(), q.number);
    ImGui::SameLine();
    static char nn[48], nt[128];
    if (ImGui::Button("New request from this one")) {
        uint32_t num = 0;
        for (const Quest &x : qs) if (!x.main() && x.number >= num) num = x.number + 1;
        for (unsigned n = 901; n < 1000; n++) {  // (a free name: sub_901, sub_902...)
            std::snprintf(nn, sizeof nn, "sub_%03u", n);
            if (std::none_of(qs.begin(), qs.end(), [](const Quest &x) { return x.name == nn; })) break;
        }
        std::snprintf(nt, sizeof nt, "A New Request");
        ImGui::OpenPopup("##newq");
    }
    ImGui::SetItemTooltip("A copy of this request under a name and number of its own, every text its own line; it opens at once.\n"
                          "Then give it triggers: select an NPC in the level, and Start it / Next step / Complete it below.");
    ImGui::SameLine();
    if (delete_button("quest " + q.file + "#" + std::to_string(q.entry), q.main() ? "Delete this mission" : "Delete this request",
                      "Out of the request list: the board doesn't offer it and no stage of it shows (the triggers naming it stay - delete them below)")) {
        int fi = qd.file_index(q);
        Bytes before = qd.bytes(fi);
        std::string name = q.name;
        if (!qd.remove(g, q, err)) g_q.status = err;
        else {
            Bytes after = qd.bytes(fi);
            Game *gp = &g;
            auto put = [gp, fi](const Bytes &b) { quest_data().restore(*gp, fi, b); };
            undo_stack().push({"delete request " + name, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
            g_q.sel = -1, g_q.status = "Request " + name + " deleted";
        }
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    if (ImGui::BeginPopup("##newq")) {
        ImGui::InputText("name", nn, sizeof nn);
        ImGui::InputText("title", nt, sizeof nt);
        if (ImGui::Button("Make it")) {
            uint32_t num = 0;
            for (const Quest &x : qs) if (!x.main() && x.number >= num) num = x.number + 1;
            Bytes before = qd.bytes(qd.file_index(q));
            int fi = qd.file_index(q);
            int k = qd.add(g, g_q.sel, nn, num, nt, err);
            if (k < 0) g_q.status = err;
            else {
                Bytes after = qd.bytes(fi);
                Game *gp = &g;
                auto put = [gp, fi](const Bytes &b) { quest_data().restore(*gp, fi, b); };
                undo_stack().push({"new request", UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
                g_q.sel = k, g_q.status = std::string("New request ") + nn + ": give it triggers (an NPC selected: Start it...)";
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    // what it says
    ImGui::SeparatorText("Title, client, description");
    if (text_box("##title", qd.text(g, q, q.title), v)) qd.set_text(g, q, q.title, v);
    ImGui::TextDisabled("client: %s", qd.text(g, q, q.client, true).c_str());
    {
        std::string d = qd.description(g, q);
        MsgFile *m = messages().get(g, "bin/message/English/script/quest_borad.dat");
        int li = m ? m->find("quest_desc_" + q.name) : -1;
        if (li >= 0 && text_box("##desc", d, v, 48)) messages().set("bin/message/English/script/quest_borad.dat", (size_t)li, v);
    }
    // its stages
    ImGui::SeparatorText("Stages");
    for (size_t k = 0; k < q.stages.size(); k++) {
        QuestStage &st = q.stages[k];
        ImGui::PushID((int)k);
        int val = (int)st.value;
        ImGui::SetNextItemWidth(60);
        ImGui::InputInt("##v", &val, 0, 0);
        if (ImGui::IsItemDeactivatedAfterEdit() && val != (int)st.value) qd.set_value(q, k, (uint32_t)val);
        ImGui::SetItemTooltip("Its progress value: 1 open, then its steps (10, 20...), 255 done");
        ImGui::SameLine();
        std::string ob = qd.text(g, q, st.objective);
        if (st.objective && st.objective != 0xcbf29ce484222645ull) {
            ImGui::SetNextItemWidth(-1);
            if (text_box("##ob", ob, v)) qd.set_text(g, q, st.objective, v);
        } else ImGui::TextDisabled("(no objective shown)");
        ImGui::Indent(68);
        std::string mk = event_data().name(st.marker), ma = event_data().name(st.marker_area);
        if (mk[0] == '#') mk = st.marker == 0xcbf29ce484222645ull ? "" : mk;
        if (ma[0] == '#') ma = st.marker_area == 0xcbf29ce484222645ull ? "" : ma;
        ImGui::TextDisabled("marker");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200);
        static char mb[96];
        std::snprintf(mb, sizeof mb, "%s", mk.c_str());
        if (ImGui::InputText("##mk", mb, sizeof mb, ImGuiInputTextFlags_EnterReturnsTrue)) qd.set_marker(q, k, mb, ma.empty() && lv.level() ? lv.level()->scene_path : ma);
        ImGui::SetItemTooltip("Who / what the map points at for it (an NPC's or an object's name; Enter sets it)");
        ImGui::SameLine();
        ImGui::TextDisabled("in %s", ma.empty() ? "-" : ma.c_str());
        if (lv.level() && lv.selected() >= 0) {
            ImGui::SameLine();
            if (ImGui::SmallButton("the selected")) qd.set_marker(q, k, lv.level()->objects[lv.selected()].name, lv.level()->scene_path);
        }
        for (size_t i = 0; i < st.rewards.size(); i++) {
            const EvAction &a = st.rewards[i];
            const char *kn = EventData::action_kind(a.kind);
            ImGui::TextDisabled("then %s", *kn ? kn : "#");
            for (size_t j = 0; j < a.args.size(); j++) {
                ImGui::SameLine();
                ImGui::PushID((int)(i * 16 + j));
                static char ab[96];
                std::snprintf(ab, sizeof ab, "%s", a.args[j].c_str());
                ImGui::SetNextItemWidth(std::max(50.0f, ImGui::CalcTextSize(ab).x + 20));
                if (ImGui::InputText("##ra", ab, sizeof ab, ImGuiInputTextFlags_EnterReturnsTrue)) qd.set_reward_arg(q, k, i, j, ab);
                ImGui::PopID();
            }
        }
        ImGui::Unindent(68);
        ImGui::PopID();
    }
    // what moves it
    ImGui::SeparatorText("Triggers");
    auto ts = qd.triggers(g, q);
    if (ts.empty()) ImGui::TextDisabled("No trigger starts, moves or completes it yet.");
    for (size_t i = 0; i < ts.size() && i < 30; i++) {
        ImGui::PushID((int)i + 1000);
        ImGui::TextWrapped("%s", event_data().describe(*ts[i]).c_str());
        if (ImGui::TreeNode("Edit this trigger")) {
            events_trigger_editor(g, *event_data().trigger_mut(ts[i]));
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    bool npc = lv.level() && lv.selected() >= 0 && lv.level()->objects[lv.selected()].type == "npc";
    std::string who = npc ? lv.level()->objects[lv.selected()].name : "";
    std::string area = lv.level() ? lv.level()->scene_path : "";
    if (!npc) ImGui::TextDisabled("Select an NPC in the level to wire it: talking to them starts, moves or completes it.");
    ImGui::BeginDisabled(!npc);
    // its steps: the stage values between open (1) and done (255)
    std::vector<uint32_t> steps;
    for (const QuestStage &st : q.stages) if (st.value > 1 && st.value < 255) steps.push_back(st.value);
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    uint32_t first = steps.empty() ? 10 : steps.front();
    if (ImGui::Button("Start it")) {
        if (wire(g, q, area, who, 0x488b1f9fbc949365ull, "1", 0xacdcfb9b749a3d26ull, {q.name, "TRUE"}, "Could you help me with something?", err))
            g_q.status = "Talking to " + who + " starts it (its line: in their NPC panel)";
        else g_q.status = err;
    }
    ImGui::SetItemTooltip("Talking to the NPC (the request not started yet) says a new line and starts it (its first step)");
    for (size_t i = 0; i + 1 < steps.size(); i++) {
        ImGui::SameLine();
        std::string lbl = "Step " + std::to_string(steps[i]) + " -> " + std::to_string(steps[i + 1]);
        if (ImGui::Button(lbl.c_str())) {
            if (wire(g, q, area, who, 0xb763cbe88b6f844full, std::to_string(steps[i]), 0x8f4ecba903be3cd2ull,
                     {q.name, std::to_string(steps[i + 1]), "True"}, "Good work! Now for the next part.", err))
                g_q.status = "Talking to " + who + " at step " + std::to_string(steps[i]) + " moves it on";
            else g_q.status = err;
        }
        ImGui::SetItemTooltip("Talking to the NPC at that step says a new line and moves the request to the next one");
    }
    ImGui::SameLine();
    uint32_t last = steps.empty() ? first : steps.back();
    if (ImGui::Button(("Complete it (at " + std::to_string(last) + ")").c_str())) {
        if (wire(g, q, area, who, 0xb763cbe88b6f844full, std::to_string(last), 0x7f22b0cafa5dfd63ull, {q.name, "TRUE"}, "Thank you so much!", err))
            g_q.status = "Talking to " + who + " at its last step completes it";
        else g_q.status = err;
    }
    ImGui::SetItemTooltip("Talking to the NPC at its last step says a new line and completes the request");
    ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::End();
}

void quests_test(Game &g, LevelView &lv) {
    QuestData &qd = quest_data();
    std::string err;
    qd.load(g, err);
    auto &qs = qd.quests();
    int like = -1;
    for (size_t i = 0; i < qs.size(); i++) if (qs[i].name == "sub_001") like = (int)i;
    std::fprintf(stderr, "quest test: %zu requests, sub_001 at %d: \"%s\"\n", qs.size(), like, like >= 0 ? qd.text(g, qs[(size_t)like], qs[(size_t)like].title).c_str() : "");
    int k = qd.add(g, like, "sub_950", 950, "Test Request", err);
    std::fprintf(stderr, "  added %d: %s \"%s\" %s\n", k, k >= 0 ? qs[(size_t)k].name.c_str() : "", k >= 0 ? qd.text(g, qs[(size_t)k], qs[(size_t)k].title).c_str() : "", err.c_str());
    g_q.sel = k;
    if (k >= 0 && lv.level()) {
        std::string npc;
        for (const LevelObject &o : lv.level()->objects) if (o.type == "npc") { npc = o.name; break; }
        bool ok = wire(g, qs[(size_t)k], lv.level()->scene_path, npc, 0x488b1f9fbc949365ull, "1", 0xacdcfb9b749a3d26ull, {"sub_950", "TRUE"}, "Test line", err);
        std::fprintf(stderr, "  wired to %s: %d %s, %zu triggers move it\n", npc.c_str(), ok, err.c_str(), qd.triggers(g, qs[(size_t)k]).size());
    }
}

}  // namespace ls
