// The Events panel for Legends: Z-A (formats/za_events): the story's phases, the events the triggers run - main story,
// requests, DLC, the rest - and the quests, each with what starts it and what it does, as the game's data says.
// Read-only for now (docs/za-events-research.md: the plan).
#include "zaeventpanel.h"

#include <algorithm>
#include <cstring>

#include "../formats/za_events.h"
#include "imgui.h"

namespace ls {

namespace {

struct {
    int group = 0;            // 0 phases, 1 main story, 2 requests, 3 DLC, 4 other events, 5 quests, 6 triggers at a target
    std::string sel;          // (the event / quest shown; a phase: "#<index>")
    char filter[96] = "";
} g_za;

bool has_ci(const std::string &h, const char *n) {
    if (!*n) return true;
    return std::search(h.begin(), h.end(), n, n + std::strlen(n), [](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); }) != h.end();
}

int group_of(const std::string &ev) {
    if (ev.rfind("Ev_m", 0) == 0) return 1;
    if (ev.rfind("Ev_sub", 0) == 0) return 2;
    if (ev.rfind("Ev_d", 0) == 0) return 3;
    return 4;
}

void wrapped(const std::string &s) { ImGui::TextWrapped("%s", s.c_str()); }

void trigger_rows(const ZaEvents &ze, const std::vector<const ZaTrigger *> &ts) {
    if (ts.empty()) ImGui::TextDisabled("(none)");
    for (const ZaTrigger *t : ts) {
        ImGui::Bullet();
        ImGui::TextWrapped("%s", ze.describe(*t).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, entry %u", t->path.c_str(), t->entry);
    }
}

void event_details(const ZaEvents &ze, const std::string &ev) {
    ImGui::SeparatorText(ev.c_str());
    ImGui::TextDisabled("Started by:");
    trigger_rows(ze, ze.triggers_running(ev));
    std::string flag = "flag_" + ev;  // (an event's own flag: what phases and quests wait for)
    for (size_t i = 0; i < ze.phases().size(); i++) {
        const ZaPhase &p = ze.phases()[i];
        bool waits = false, runs = false;
        for (const ZaGroup &grp : p.groups) for (const ZaCond &c : grp) for (const std::string &x : c.params) waits |= x == flag;
        for (const ZaCmd &c : p.cmds) runs |= c.id == 22 && !c.params.empty() && c.params[0] == ev;
        if (!waits && !runs) continue;
        ImGui::PushID((int)i);
        if (ImGui::SmallButton(((p.dlc ? "DLC phase " : "Phase ") + std::to_string(p.number)).c_str())) g_za.group = 0, g_za.sel = "#" + std::to_string(i);
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::TextDisabled(waits ? "moves on once it's over (%s)" : "runs it", flag.c_str());
    }
    for (const ZaQuest &q : ze.quests())
        for (const ZaQuestStage &s : q.stages) {
            bool hit = false;
            for (const ZaGroup &grp : s.done) for (const ZaCond &c : grp) for (const std::string &x : c.params) hit |= x == flag;
            if (!hit) continue;
            if (ImGui::SmallButton((q.id + "##" + std::to_string(s.progress)).c_str())) g_za.group = 5, g_za.sel = q.id;
            ImGui::SameLine();
            ImGui::TextDisabled("its step %u is done once it's over", s.progress);
        }
    ImGui::Spacing();
    ImGui::TextDisabled("Its script is in script/lua/bin/release/event_ik/event_ik.blua (Lua 5.4, names hashed): not readable here yet.");
}

void phase_details(const ZaEvents &ze, size_t i) {
    const ZaPhase &p = ze.phases()[i];
    ImGui::SeparatorText(((p.dlc ? "DLC phase " : "Phase ") + std::to_string(p.number)).c_str());
    std::string w = ze.describe(p.groups);
    wrapped("Moves on when " + (w.empty() ? std::string("(always)") : w));
    for (const ZaGroup &grp : p.groups)  // (the events whose end it waits for: their flag)
        for (const ZaCond &c : grp)
            for (const std::string &x : c.params)
                if (x.rfind("flag_Ev_", 0) == 0) {
                    std::string ev = x.substr(5);
                    if (ImGui::SmallButton(ev.c_str())) g_za.group = group_of(ev), g_za.sel = ev;
                    ImGui::SameLine();
                    ImGui::TextDisabled("(that event's end)");
                }
    ImGui::TextDisabled("Then:");
    if (p.cmds.empty()) ImGui::TextDisabled("(nothing)");
    for (const ZaCmd &c : p.cmds) ImGui::Bullet(), ImGui::TextWrapped("%s", ze.describe(c).c_str());
}

void quest_details(const ZaEvents &ze, const ZaQuest &q) {
    ImGui::SeparatorText(q.id.c_str());
    ImGui::Text("#%u  %s", q.number, q.title.c_str());
    ImGui::TextDisabled("progress in %s, its lines in %s", q.work.c_str(), q.msg_file.c_str());
    std::string o = ze.describe(q.opens);
    wrapped("Opens when " + (o.empty() ? std::string("(always)") : o));
    ImGui::TextDisabled("Stages:");
    for (const ZaQuestStage &s : q.stages) {
        std::string d = ze.describe(s.done);
        ImGui::Bullet();
        ImGui::TextWrapped("%u: %s%s", s.progress, s.purpose.empty() ? s.outline.c_str() : s.purpose.c_str(), d.empty() ? "" : ("  - done when " + d).c_str());
    }
    ImGui::TextDisabled("Rewards:");
    for (const ZaCmd &r : q.rewards) {
        std::string ps;
        for (const std::string &x : r.params) ps += " " + x;
        ImGui::Bullet(), ImGui::Text("%s%s", r.id == 1 ? "money" : r.id == 2 ? "item (no, count)" : r.id == 6 ? "momiji" : ("kind " + std::to_string(r.id)).c_str(), ps.c_str());
    }
    ImGui::TextDisabled("Its triggers (trigger_%s):", q.id.c_str());
    std::vector<const ZaTrigger *> ts;
    for (const ZaTrigger &t : ze.triggers()) if (t.file == "trigger_" + q.id) ts.push_back(&t);
    trigger_rows(ze, ts);
}

}  // namespace

void za_events_window(Game &g, LevelView &lv) {
    (void)lv;
    ZaEvents &ze = za_events();
    std::string err;
    if (!ze.load(g, err)) { ImGui::TextDisabled("%s", err.c_str()); return; }
    static const char *groups[] = {"Story phases", "Main story", "Requests", "DLC", "Other events", "Quests", "Triggers at..."};
    ImGui::SetNextItemWidth(160);
    ImGui::Combo("##zag", &g_za.group, groups, 7);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##zaf", g_za.group == 6 ? "an NPC / zone name (npc_main_..., pos_t1_...)" : "filter", g_za.filter, sizeof g_za.filter);
    ImGui::TextDisabled("%zu triggers, %zu events, %zu phases, %zu quests - the game's data, read-only for now", ze.triggers().size(), ze.events().size(),
                        ze.phases().size(), ze.quests().size());
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("##zal", ImVec2(std::max(220.0f, w * 0.34f), 0), ImGuiChildFlags_Borders);
    if (g_za.group == 0) {
        for (size_t i = 0; i < ze.phases().size(); i++) {
            const ZaPhase &p = ze.phases()[i];
            std::string label = (p.dlc ? "DLC " : "") + std::to_string(p.number), key = "#" + std::to_string(i);
            if (!has_ci(label + " " + ze.describe(p.groups), g_za.filter)) continue;
            if (ImGui::Selectable((label + "##" + key).c_str(), g_za.sel == key)) g_za.sel = key;
        }
    } else if (g_za.group <= 4) {
        ImGuiListClipper clip;
        std::vector<std::string> evs;
        for (const std::string &e : ze.events()) if (group_of(e) == g_za.group && has_ci(e, g_za.filter)) evs.push_back(e);
        clip.Begin((int)evs.size());
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++)
                if (ImGui::Selectable(evs[(size_t)r].c_str(), g_za.sel == evs[(size_t)r])) g_za.sel = evs[(size_t)r];
    } else if (g_za.group == 5) {
        for (const ZaQuest &q : ze.quests())
            if (has_ci(q.id + " " + q.title, g_za.filter) && ImGui::Selectable((q.id + "##q").c_str(), g_za.sel == q.id)) g_za.sel = q.id;
    } else ImGui::TextDisabled(g_za.filter[0] ? "(the triggers: right)" : "Type a name above.");
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##zar", ImVec2(0, 0));
    if (g_za.group == 0 && g_za.sel.rfind("#", 0) == 0) {
        size_t i = (size_t)std::atoi(g_za.sel.c_str() + 1);
        if (i < ze.phases().size()) phase_details(ze, i);
    } else if (g_za.group >= 1 && g_za.group <= 4 && !g_za.sel.empty()) event_details(ze, g_za.sel);
    else if (g_za.group == 5) {
        for (const ZaQuest &q : ze.quests()) if (q.id == g_za.sel) { quest_details(ze, q); break; }
    } else if (g_za.group == 6 && g_za.filter[0]) {
        ImGui::SeparatorText(g_za.filter);
        trigger_rows(ze, ze.triggers_at(g_za.filter));
    } else ImGui::TextDisabled("Pick a phase, an event or a quest.");
    ImGui::EndChild();
}

void za_events_select(const std::string &event) { g_za.group = group_of(event), g_za.sel = event; }

}  // namespace ls
