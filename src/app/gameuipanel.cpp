// The Game UI panel (gameuipanel.h).
#include "gameuipanel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "imgui.h"
#include "../formats/bflyt.h"

namespace ls {

namespace {
struct Found {
    std::string arc;   // the archive's RomFS path
    UiLayout layout;
};
struct State {
    const Game *game = nullptr;  // (read for this game)
    std::vector<Found> all;
    bool read = false;
    int sel = -1;
    char filter[96] = "";
    std::string status;
} g_u;

void read_all(Game &g) {
    g_u.all.clear(), g_u.sel = -1, g_u.game = &g, g_u.read = true;
    int arcs = 0;
    std::vector<std::string> seen;
    for (const FileRef &f : g.files()) {
        const std::string p = ui_arc_path(g, f);
        if (p.empty()) continue;
        Bytes b;
        std::string e;
        std::vector<UiLayout> ls_;
        if (!g.read(f, b, e) || !arc_layouts(b, ls_, e)) continue;
        arcs++;
        for (UiLayout &l : ls_) g_u.all.push_back({p, std::move(l)});
    }
    std::sort(g_u.all.begin(), g_u.all.end(), [](const Found &a, const Found &b) { return a.layout.name < b.layout.name; });
    char t[128];
    std::snprintf(t, sizeof t, "%zu layouts in %d archives", g_u.all.size(), arcs);
    g_u.status = t;
}
std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
}  // namespace

void gameui_window(Game &g) {
    static int test_focus = 0;
    if (const char *t = std::getenv("LS_TEST_GAMEUI"); t && test_focus == 0) {  // (tests: "<layout>" read and picked)
        read_all(g);
        for (size_t i = 0; i < g_u.all.size(); i++)
            if (g_u.all[i].layout.name == t) { g_u.sel = (int)i; break; }
        test_focus = 5;
    }
    if (test_focus > 0) ImGui::SetNextWindowFocus(), test_focus--;
    ImGui::Begin("Game UI", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (g_u.game != &g) g_u.read = false, g_u.all.clear(), g_u.sel = -1;
    if (!g_u.read) {
        ImGui::TextWrapped("The game's interface layouts (nn::ui2d, in its .arc archives) and their panes: the names a mod's "
                           "ui/<layout>.ini or a script's gameui.set(layout, pane, {...}) use. In the game, the console "
                           "command \"ui\" lists the layouts on screen.");
        if (ImGui::Button("Read the layouts")) read_all(g);
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(240);
    ImGui::InputTextWithHint("##uf", "filter (layout or pane name)", g_u.filter, sizeof g_u.filter);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", g_u.status.c_str());
    float list_w = std::max(260.0f, ImGui::GetContentRegionAvail().x * 0.3f);
    ImGui::BeginChild("##ul", ImVec2(list_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    std::string want = lower(g_u.filter);
    for (size_t i = 0; i < g_u.all.size(); i++) {
        const Found &f = g_u.all[i];
        bool hit = want.empty() || lower(f.layout.name).find(want) != std::string::npos;
        for (size_t k = 0; !hit && k < f.layout.panes.size(); k++) hit = lower(f.layout.panes[k].name).find(want) != std::string::npos;
        if (!hit) continue;
        ImGui::PushID((int)i);
        if (ImGui::Selectable(f.layout.name.c_str(), g_u.sel == (int)i)) g_u.sel = (int)i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.arc.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##up", ImVec2(0, 0));
    if (g_u.sel < 0 || g_u.sel >= (int)g_u.all.size()) {
        ImGui::TextWrapped("Pick a layout. Its panes are listed as the game nests them; a pane's place (x, y) is in its "
                           "parent's space, a 1920 x 1080 layout with y up and 0 in the middle.");
    } else {
        const Found &f = g_u.all[g_u.sel];
        ImGui::Text("%s  (%gx%g)  %s", f.layout.name.c_str(), f.layout.w, f.layout.h, f.arc.c_str());
        if (ImGui::BeginTable("##pt", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("pane");
            ImGui::TableSetupColumn("type", ImGuiTableColumnFlags_WidthFixed, 80);
            ImGui::TableSetupColumn("x, y", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 60);
            ImGui::TableHeadersRow();
            for (const UiPane &q : f.layout.panes) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Indent(q.depth * 14.0f);
                bool hit = !want.empty() && lower(q.name).find(want) != std::string::npos;
                if (hit) ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "%s", q.name.c_str());
                else ImGui::TextUnformatted(q.name.c_str());
                if (ImGui::IsItemClicked()) ImGui::SetClipboardText(q.name.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("click: copy the name");
                ImGui::Unindent(q.depth * 14.0f);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(ui_pane_type(q.kind));
                ImGui::TableNextColumn();
                ImGui::Text("%.1f, %.1f", q.t[0], q.t[1]);
                ImGui::TableNextColumn();
                ImGui::Text("%.0f x %.0f", q.size[0] * q.s[0], q.size[1] * q.s[1]);
                ImGui::TableNextColumn();
                if (!q.visible) ImGui::TextDisabled("hidden");
                else if (q.alpha < 255) ImGui::TextDisabled("a %d", q.alpha);
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace ls
