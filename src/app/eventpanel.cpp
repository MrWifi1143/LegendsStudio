#include "eventpanel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../formats/events.h"
#include "../formats/places.h"
#include "imgui.h"
#include "ui.h"

namespace ls {

namespace {

struct State {
    std::string sel;          // the event shown
    char filter[96] = "";
    int group = 0;            // 0 story, 1 requests, 2 other, 3 this level's
    std::string script_buf;   // (the script text, for the read-only text box)
    std::string buf_of;
} g_ev;

std::string chapter_name(int phase) {
    int c = phase / 10000;
    return c == 0 ? "Prologue (Prelude Beach)" : "Chapter " + std::to_string(c);
}

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// an area named for people: "Jubilife Village (ha_area00)"
std::string area_label(Game &g, const std::string &area) {
    if (area.empty()) return "";
    std::string n = place_name(g, area);
    return n.empty() ? area : n + " (" + area + ")";
}

// a warp's / an area change's arguments: area and a point ("ha_area01 344.88 48.75 134.6 42.8 180")
bool warp_of(const EvAction &a, std::string &area, float at[3]) {
    const char *k = EventData::action_kind(a.kind);
    if (!*k || (std::strcmp(k, "warps to") && std::strcmp(k, "changes area to"))) return false;
    std::string s;
    for (const std::string &x : a.args) s += x + " ";
    char ar[64] = "";
    float x = 0, y = 0, z = 0;
    int n = std::sscanf(s.c_str(), "%63s %f %f %f", ar, &x, &y, &z);
    if (n < 1) return false;
    area = ar, at[0] = x, at[1] = y, at[2] = z;
    return n >= 4 || n == 1;
}

void open_area_at(EventsAsk &ask, const std::string &area, const float *p) {
    ask.open_area = area;
    if (p) ask.look = true, std::memcpy(ask.at, p, 12);
}

}  // namespace

void events_select(const std::string &script) { g_ev.sel = script; }

void events_window(Game &g, LevelView &lv, EventsAsk &ask) {
    ImGui::Begin("Events");
    if (g.kind() != GameKind::Arceus) {
        ImGui::TextWrapped("Legends: Arceus's events (its story, requests and the scripts they run) are shown here. "
                           "Z-A's run in the game's own code: not readable this way yet.");
        ImGui::End();
        return;
    }
    EventData &ed = event_data();
    std::string err;
    if (!ed.load(g, err)) { ImGui::TextDisabled("%s", err.c_str()); ImGui::End(); return; }
    const std::string level = lv.is_open() && lv.level() ? lv.level()->scene_path : "";

    // a zone clicked in the level: the events starting there
    if (!lv.selected_zone().empty()) {
        const std::string &z = lv.selected_zone();
        ImGui::SeparatorText(("Zone " + z).c_str());
        auto ts = ed.triggers_at(z);
        if (ts.empty()) ImGui::TextDisabled("No trigger starts anything here (a zone scripts use themselves).");
        for (const EvTrigger *t : ts) {
            ImGui::PushID(t);
            for (const EvAction &a : t->actions) {
                std::string sc = a.script();
                if (sc.empty()) continue;
                if (ImGui::SmallButton(sc.c_str())) g_ev.sel = lower(sc);
                ImGui::SameLine();
            }
            ImGui::NewLine();
            ImGui::TextWrapped("%s", ed.describe(*t).c_str());
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Clear the zone")) lv.select_zone("");
        ImGui::Separator();
    }

    ImGui::SetNextItemWidth(200);
    ImGui::InputTextWithHint("##evf", "filter (name, place, a line)", g_ev.filter, sizeof g_ev.filter);
    ImGui::SameLine();
    const char *groups[] = {"Story", "Requests", "Other", "This level's"};
    ImGui::SetNextItemWidth(120);
    ImGui::Combo("##evg", &g_ev.group, groups, 4);
    ImGui::SetItemTooltip("Story: the main events in order (numbered by the story phase they belong to).\n"
                          "This level's: the events that start in the open level.");

    float list_w = std::max(260.0f, ImGui::GetContentRegionAvail().x * 0.34f);
    ImGui::BeginChild("##evlist", ImVec2(list_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    std::string want = lower(g_ev.filter), chapter;
    int shown = 0;
    for (const EvScript &s : ed.scripts()) {
        bool mine = g_ev.group == 3 ? (!level.empty() && ed.area_of(s.name) == level) : s.group == groups[g_ev.group];
        if (!mine) continue;
        std::string area = ed.area_of(s.name), label = s.name + (area.empty() ? "" : "   " + area_label(g, area));
        if (!want.empty() && lower(label).find(want) == std::string::npos) continue;
        if (s.group == "Story" && g_ev.group != 3) {
            std::string ch = chapter_name(s.phase);
            if (ch != chapter) { chapter = ch; ImGui::SeparatorText(ch.c_str()); }
        }
        if (++shown > 1500) { ImGui::TextDisabled("(more: filter them)"); break; }
        if (ImGui::Selectable(label.c_str(), g_ev.sel == s.name)) g_ev.sel = s.name;
    }
    if (!shown) ImGui::TextDisabled(g_ev.group == 3 && level.empty() ? "Open an area first." : "Nothing matches.");
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("##evinfo", ImVec2(0, 0));
    if (g_ev.sel.empty()) {
        ImGui::TextWrapped("Pick an event. The story starts with ev_main_000040: waking up on Prelude Beach (Jubilife Village's "
                           "area, ha_area00). Turn on the level view's \"Events\" to see where each event starts.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    const std::string &name = g_ev.sel;
    std::string area = ed.area_of(name);
    ImGui::Text("%s", name.c_str());
    if (!area.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("in %s", area_label(g, area).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(level == area ? "Show where it starts" : "Open the area")) {
            float p[3];
            bool have = false;
            for (const EvTrigger *t : ed.triggers_of(name))
                if (!have && lv.is_open() && level == area && lv.zone_center(g, t->where, p)) have = true, lv.select_zone(t->where), lv.show_events(true);
            if (level != area) open_area_at(ask, area, nullptr);
            else if (have) lv.focus_on(p, 25);
        }
    }
    if (ImGui::Button(lv.playing() ? "Play it again" : "Play in the level")) {
        if (!area.empty() && level != area) ask.open_area = area;
        ask.play = name;
    }
    ImGui::SetItemTooltip("Runs the event's script in the level view: characters placed, walking and talking, the event camera.\n"
                          "Commands the editor can't show are listed in its bar. Nothing is saved.");
    // when it starts
    auto ts = ed.triggers_of(name);
    ImGui::SeparatorText("Starts");
    if (ts.empty()) ImGui::TextDisabled("Not from a trigger: another script or the game itself runs it.");
    for (const EvTrigger *t : ts) {
        ImGui::BulletText("%s", "");
        ImGui::SameLine();
        ImGui::TextWrapped("%s", ed.describe(*t).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t->file.c_str());
    }
    // what follows: events started once this one has run, and the warps / area changes / doors its triggers do
    ImGui::SeparatorText("Leads to");
    int leads = 0;
    std::string cls = script_class(name);
    for (const EvTrigger &t : ed.triggers()) {
        if (lower(t.where) != name) continue;
        for (const EvAction &a : t.actions) {
            std::string sc = a.script();
            if (sc.empty() || lower(sc) == name) continue;
            ImGui::PushID(&a);
            if (ImGui::SmallButton(sc.c_str())) g_ev.sel = lower(sc);
            ImGui::PopID();
            ImGui::SameLine(), ImGui::TextDisabled("runs once this one has"), leads++;
        }
    }
    for (const EvTrigger *t : ts)
        for (const EvAction &a : t->actions) {
            std::string ar;
            float p[3];
            const char *k = EventData::action_kind(a.kind);
            if (warp_of(a, ar, p)) {
                ImGui::PushID(&a);
                std::string lbl = std::string(k) + " " + area_label(g, ar);
                if (ImGui::SmallButton("Open")) open_area_at(ask, ar, p);
                ImGui::PopID();
                ImGui::SameLine(), ImGui::Text("%s  at %.1f %.1f %.1f", lbl.c_str(), p[0], p[1], p[2]), leads++;
            } else if (*k && !std::strcmp(k, "uses the door") && !a.args.empty())
                ImGui::BulletText("goes through the door %s", a.args[0].c_str()), leads++;
        }
    for (const EvScript &s : ed.scripts())  // (the story's next phase)
        if (s.group == "Story" && s.phase > 0) {
            int me = -1;
            for (const EvScript &x : ed.scripts()) if (x.name == name) me = x.phase;
            if (me >= 0 && s.phase > me) {
                ImGui::PushID("next");
                if (ImGui::SmallButton(s.name.c_str())) g_ev.sel = s.name;
                ImGui::PopID();
                ImGui::SameLine(), ImGui::TextDisabled("the story's next event"), leads++;
                break;
            }
        }
    if (!leads) ImGui::TextDisabled("Nothing found that follows it.");
    // the script
    ImGui::SeparatorText("Script");
    if (g_ev.buf_of != name) g_ev.script_buf = ed.script_text(g, name), g_ev.buf_of = name;
    ImGui::TextDisabled("Each line is one of the game's commands; -- \"...\" is what's said. Read-only for now.");
    ImGui::InputTextMultiline("##evscript", g_ev.script_buf.data(), g_ev.script_buf.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace ls
