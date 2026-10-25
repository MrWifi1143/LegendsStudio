// The Events panel for Legends: Z-A (formats/za_events): the story's phases, the events the triggers run - main story,
// requests, DLC, the rest - and the quests, each with what starts it and what it does, as the game's data says.
// Read-only for now (docs/za-events-research.md: the plan).
#include "zaeventpanel.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "../formats/za_events.h"
#include "../formats/za_lua.h"
#include "eventpanel.h"
#include "imgui.h"
#include "undo.h"

namespace ls {

namespace {

Game *g_game = nullptr;  // (the open game: the script view reads with it)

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

std::string g_status;  // (the last edit's note)

// an edit of a file: one undo step (its bytes before and after); the lists were read again
void file_step(const std::string &label, const std::string &path, const Bytes &before) {
    ZaEvents &ze = za_events();
    const Bytes *now = ze.file_bytes(path);
    if (!now) return;
    Bytes after = *now;
    auto put = [path](const Bytes &b) { za_events().restore_file(path, b); };
    undo_stack().push({label, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
}

// a text field written back on Enter (a string of the file, changed in place or appended)
bool str_field(const char *id, const std::string &path, size_t at, std::string &field, float w = 220) {
    char b[256];
    std::snprintf(b, sizeof b, "%s", field.c_str());
    ImGui::SetNextItemWidth(w);
    if (!at) { ImGui::BeginDisabled(); ImGui::InputText(id, b, sizeof b); ImGui::EndDisabled(); return false; }
    if (!ImGui::InputText(id, b, sizeof b, ImGuiInputTextFlags_EnterReturnsTrue) || field == b) return false;
    ZaEvents &ze = za_events();
    Bytes before = *ze.file_bytes(path);
    if (!ze.set_string(path, at, field, b)) return false;
    file_step(field + " (edit)", path, before);
    return true;
}

bool num_field(const char *id, const std::string &path, size_t at, uint32_t &field, float w = 90) {
    int v = (int)field;
    ImGui::SetNextItemWidth(w);
    if (!at) { ImGui::BeginDisabled(); ImGui::InputInt(id, &v, 0); ImGui::EndDisabled(); return false; }
    if (!ImGui::InputInt(id, &v, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue) || v < 0 || (uint32_t)v == field) return false;
    ZaEvents &ze = za_events();
    Bytes before = *ze.file_bytes(path);
    if (!ze.set_u32(path, at, field, (uint32_t)v)) return false;
    file_step("a number (edit)", path, before);
    return true;
}

void groups_editor(const std::string &path, std::vector<ZaGroup> &gs) {
    static const char *ops = "always\0==\0!=\0<\0<=\0>\0>=\0in (open)\0in\0";
    for (size_t gi = 0; gi < gs.size(); gi++)
        for (size_t ci = 0; ci < gs[gi].size(); ci++) {
            ZaCond &c = gs[gi][ci];
            ImGui::PushID((int)(gi * 64 + ci));
            ImGui::TextDisabled(ci ? "  or" : gi ? "and" : "if");
            ImGui::SameLine();
            str_field("##cn", path, c.at_name, c.name, 170);
            ImGui::SameLine();
            int op = (int)c.op;
            ImGui::SetNextItemWidth(80);
            if (c.at_op && ImGui::Combo("##op", &op, ops) && (uint32_t)op != c.op) {
                ZaEvents &ze = za_events();
                Bytes before = *ze.file_bytes(path);
                if (ze.set_u32(path, c.at_op, c.op, (uint32_t)op)) file_step("a comparison", path, before);
            }
            for (size_t pi = 0; pi < c.params.size(); pi++) {
                ImGui::SameLine();
                ImGui::PushID((int)pi);
                str_field("##cp", path, c.at_params[pi], c.params[pi], 170);
                ImGui::PopID();
            }
            ImGui::PopID();
        }
}

void cmds_editor(const std::string &path, std::vector<ZaCmd> &cs) {
    for (size_t k = 0; k < cs.size(); k++) {
        ZaCmd &c = cs[k];
        ImGui::PushID((int)k + 4000);
        num_field("##id", path, c.at_id, c.id, 60);
        ImGui::SameLine();
        const char *n = za_cmd_name(c.id);
        ImGui::TextDisabled("%-14s", n ? n : "?");
        for (size_t pi = 0; pi < c.params.size(); pi++) {
            ImGui::SameLine();
            ImGui::PushID((int)pi);
            str_field("##p", path, c.at_params[pi], c.params[pi], 170);
            ImGui::PopID();
        }
        ImGui::PopID();
    }
}

// a trigger's fields: what starts it (kind, targets), each rule's conditions and commands; Duplicate / Delete. true:
// the triggers were read again (the caller's pointers are stale)
bool trigger_editor(ZaTrigger &t) {
    ZaEvents &ze = za_events();
    ImGui::TextDisabled("kind");
    ImGui::SameLine();
    num_field("##kind", t.path, t.at_kind, t.kind, 60);
    ImGui::SameLine();
    const char *kn = za_kind_name(t.kind);
    ImGui::TextDisabled("%s", kn ? kn : "?");
    for (size_t i = 0; i < t.targets.size(); i++) {
        ImGui::SameLine();
        ImGui::PushID((int)i);
        str_field("##tg", t.path, t.at_targets[i], t.targets[i]);
        ImGui::PopID();
    }
    for (size_t r = 0; r < t.rules.size(); r++) {
        ImGui::PushID((int)r + 100);
        ImGui::SeparatorText(r ? "else" : "rule");
        groups_editor(t.path, t.rules[r].groups);
        ImGui::TextDisabled("then");
        cmds_editor(t.path, t.rules[r].cmds);
        ImGui::PopID();
    }
    std::string err;
    if (ImGui::SmallButton("Duplicate this trigger")) {
        Bytes before = *ze.file_bytes(t.path);
        std::string path = t.path;
        int k = ze.duplicate_trigger(t, err);
        if (k < 0) g_status = err;
        else file_step("a new trigger", path, before), g_status = "A copy added at the end of " + path + ": change what starts it and what it does";
        return true;
    }
    ImGui::SetItemTooltip("A copy of this trigger in the same file, its strings its own: then change its target, conditions and commands");
    ImGui::SameLine();
    if (delete_button("za trigger " + t.path + "#" + std::to_string(t.entry), "Delete this trigger", "The trigger out of its file")) {
        Bytes before = *ze.file_bytes(t.path);
        std::string path = t.path;
        if (!ze.remove_trigger(t, err)) g_status = err;
        else file_step("delete a trigger", path, before), g_status = "A trigger of " + path + " deleted";
        return true;
    }
    return false;
}

void trigger_rows(ZaEvents &ze, const std::vector<const ZaTrigger *> &ts) {
    if (ts.empty()) ImGui::TextDisabled("(none)");
    for (const ZaTrigger *t : ts) {
        ImGui::PushID(t);
        ImGui::Bullet();
        ImGui::TextWrapped("%s", ze.describe(*t).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, entry %u", t->path.c_str(), t->entry);
        bool stale = false;
        if (ImGui::TreeNode("Edit this trigger")) {
            stale = trigger_editor(const_cast<ZaTrigger &>(*t));
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (stale) break;  // (the triggers were read again)
    }
}

void event_details(ZaEvents &ze, const std::string &ev) {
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
    static std::string shown_of, text;
    if (std::getenv("LS_TEST_ZASCRIPT")) ImGui::SetNextItemOpen(true, ImGuiCond_Once);  // (tests: shown open)
    if (ImGui::CollapsingHeader("Its script (decompiled)")) {  // (event_ik.blua, Lua 5.4: read once - the first takes a moment)
        if (shown_of != ev) text = za_event_script(*g_game, ev), shown_of = ev;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped("Lua 5.4 from the game's bytecode; names recovered from their hashes where possible (C... / S... / F...: not yet).");
        ImGui::PopStyleColor();
        ImGui::InputTextMultiline("##zascript", text.data(), text.size() + 1, ImVec2(-1, std::max(300.0f, ImGui::GetContentRegionAvail().y)), ImGuiInputTextFlags_ReadOnly);
    }
}

void phase_details(ZaEvents &ze, size_t i) {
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
    if (ImGui::TreeNode("Edit this phase")) {
        ZaPhase &e = const_cast<ZaPhase &>(p);
        ImGui::TextDisabled("number");
        ImGui::SameLine();
        if (num_field("##pn", e.path, e.at_number, e.number)) g_status = "Phase renumbered: the story goes through them in number order";
        ImGui::SeparatorText("moves on when");
        groups_editor(e.path, e.groups);
        ImGui::SeparatorText("then");
        cmds_editor(e.path, e.cmds);
        std::string err, path = e.path;
        if (ImGui::SmallButton("Duplicate this phase")) {
            Bytes before = *ze.file_bytes(path);
            int k = ze.duplicate_phase(i, err);
            if (k < 0) g_status = err;
            else file_step("a new phase", path, before), g_za.sel = "#" + std::to_string(k), g_status = "Phase " + std::to_string(ze.phases()[(size_t)k].number) + " added: a copy, numbered just after it";
            ImGui::TreePop();
            return;
        }
        ImGui::SameLine();
        if (delete_button("za phase " + path + "#" + std::to_string(e.entry), "Delete this phase", "The phase out of the story: it goes from the one before straight to the one after")) {
            Bytes before = *ze.file_bytes(path);
            if (!ze.remove_phase(i, err)) g_status = err;
            else file_step("delete a phase", path, before), g_za.sel.clear(), g_status = "Phase deleted";
            ImGui::TreePop();
            return;
        }
        ImGui::TreePop();
    }
}

void quest_details(ZaEvents &ze, const ZaQuest &q, size_t qi) {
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
    std::string id = q.id, path = q.path, err;
    static char nid[32];
    if (ImGui::Button("New quest from this one")) {
        for (int n = 901; n < 1000; n++) {  // (a free id: sub_0901, sub_0902...)
            std::snprintf(nid, sizeof nid, "sub_%04d", n);
            if (std::none_of(ze.quests().begin(), ze.quests().end(), [](const ZaQuest &x) { return x.id == nid; })) break;
        }
        ImGui::OpenPopup("##zaq");
    }
    ImGui::SetItemTooltip("A copy of this quest under an id of its own (its trigger file is trigger_<id>: make one from this quest's)");
    if (ImGui::BeginPopup("##zaq")) {
        ImGui::InputText("id", nid, sizeof nid);
        if (ImGui::Button("Make it")) {
            Bytes before = *ze.file_bytes(path);
            int k = ze.duplicate_quest(qi, nid, err);
            if (k < 0) g_status = err;
            else file_step("a new quest", path, before), g_za.sel = nid, g_status = std::string("Quest ") + nid + " added (a copy of " + id + ")";
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (delete_button("za quest " + path + "#" + std::to_string(q.entry), "Delete this quest", "Out of its quest list (its triggers stay)")) {
        Bytes before = *ze.file_bytes(path);
        if (!ze.remove_quest(qi, err)) g_status = err;
        else file_step("delete a quest", path, before), g_za.sel.clear(), g_status = "Quest " + id + " deleted";
        return;
    }
    ImGui::TextDisabled("Its triggers (trigger_%s):", id.c_str());
    std::vector<const ZaTrigger *> ts;
    for (const ZaTrigger &t : ze.triggers()) if (t.file == "trigger_" + id) ts.push_back(&t);
    trigger_rows(ze, ts);
}

// a new zone: zone z copied as nn at p, its triggers too (pointed at it) when trig; selected in the level view
void copy_zone(Game &g, LevelView &lv, const std::string &z, const std::string &nn, const float p[3], bool trig) {
    ZaEvents &ze = za_events();
    std::string err;
    for (size_t zi = 0; zi < ze.zones(g).size(); zi++) {
        if (ze.zones(g)[zi].name != z) continue;
        Bytes before = *ze.file_bytes(ZaEvents::zones_path());
        if (ze.add_zone(g, zi, nn, p, err) < 0) { g_status = err; return; }
        file_step("a new zone", ZaEvents::zones_path(), before);
        int nt = 0;
        if (trig) {
            std::vector<std::pair<std::string, uint32_t>> ts;  // (pointers to triggers don't outlive a copy)
            for (const ZaTrigger *t : ze.triggers_at(z)) ts.push_back({t->path, t->entry});
            for (auto &[path, entry] : ts) {
                const ZaTrigger *t = nullptr;
                for (const ZaTrigger &x : ze.triggers()) if (x.path == path && x.entry == entry) t = &x;
                if (!t) continue;
                Bytes tb = *ze.file_bytes(path);
                int k = ze.duplicate_trigger(*t, err);
                if (k < 0) { g_status = err; continue; }
                ZaTrigger &c = const_cast<ZaTrigger &>(ze.triggers()[(size_t)k]);
                for (size_t i = 0; i < c.targets.size(); i++)
                    if (c.targets[i] == z) ze.set_string(c.path, c.at_targets[i], c.targets[i], nn);
                file_step("a trigger for " + nn, path, tb), nt++;
            }
        }
        lv.select_zone(nn), lv.show_events(true);
        g_status = "Zone " + nn + " added" + (nt ? " with " + std::to_string(nt) + " trigger(s)" : std::string()) + " (Ctrl+S saves)";
        return;
    }
    g_status = "no zone " + z;
}

}  // namespace

void za_events_window(Game &g, LevelView &lv) {
    g_game = &g;
    ZaEvents &ze = za_events();
    std::string err;
    if (!ze.load(g, err)) { ImGui::TextDisabled("%s", err.c_str()); return; }
    if (const char *tc = std::getenv("LS_TEST_ZACOPY")) {  // (tests: "zone new-name x y z", once)
        static bool done = false;
        char zn[96], nn[96];
        float p[3];
        if (!done && std::sscanf(tc, "%95s %95s %f %f %f", zn, nn, &p[0], &p[1], &p[2]) == 5) {
            copy_zone(g, lv, zn, nn, p, true);
            std::printf("zone copy: %s\n", g_status.c_str());
            if (std::getenv("LS_TEST_ZACOPY_SAVE")) std::printf("saved: %d %s\n", (int)ze.save(g, err), err.c_str());
        }
        done = true;
    }
    if (!lv.selected_zone().empty()) {  // (a zone clicked in the level: what starts there)
        std::string z = lv.selected_zone();
        ImGui::SeparatorText(("Zone " + z).c_str());
        for (size_t zi = 0; zi < ze.zones(g).size(); zi++) {
            const ZaZone &zz = ze.zones(g)[zi];
            if (zz.name != z) continue;
            for (size_t k = 0; k < zz.when.size(); k++) {
                ImGui::PushID((int)k);
                ImGui::TextDisabled("%s, there when %s", zz.shape.c_str(), ze.describe(std::vector<ZaGroup>{{zz.when[k]}}).c_str());
                if (k < zz.at_pos.size() && zz.at_pos[k]) {  // (its place: moved here, Enter applies)
                    float p[3] = {zz.pos[k][0], zz.pos[k][1], zz.pos[k][2]};
                    ImGui::SetNextItemWidth(280);
                    if (ImGui::InputFloat3("position", p, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue)) {
                        Bytes before = *ze.file_bytes(ZaEvents::zones_path());
                        if (ze.set_zone_pos(g, zi, k, p)) file_step("move zone " + z, ZaEvents::zones_path(), before), lv.show_events(true), g_status = "Zone " + z + " moved (Ctrl+S saves)";
                    }
                }
                ImGui::PopID();
            }
        }
        trigger_rows(ze, ze.triggers_at(z));
        if (ImGui::SmallButton("Clear the zone")) lv.select_zone("");
        // a new zone: a copy of this one under a new name, where the camera looks (its triggers copied, pointed at it)
        static char cname[96];
        static float cpos[3];
        static bool ctrig = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy this zone...")) {
            std::snprintf(cname, sizeof cname, "%s_copy", z.c_str());
            for (int c = 0; c < 3; c++) cpos[c] = lv.camera_target()[c];
            ImGui::OpenPopup("##zacopy");
        }
        ImGui::SetItemTooltip("A new zone like this one (its shape, map and when it's there) somewhere else - with a copy of its triggers, it starts the same events there");
        if (ImGui::BeginPopup("##zacopy")) {
            ImGui::SetNextItemWidth(280);
            ImGui::InputText("name", cname, sizeof cname);
            ImGui::SetNextItemWidth(280);
            ImGui::InputFloat3("position", cpos, "%.2f");
            ImGui::SameLine();
            if (ImGui::SmallButton("camera")) for (int c = 0; c < 3; c++) cpos[c] = lv.camera_target()[c];
            ImGui::SetItemTooltip("Where the level view's camera looks");
            ImGui::Checkbox("its triggers too (pointed at the new zone)", &ctrig);
            if (ImGui::Button("Make it")) {
                copy_zone(g, lv, z, cname, cpos, ctrig);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::Separator();
    }
    static const char *groups[] = {"Story phases", "Main story", "Requests", "DLC", "Other events", "Quests", "Triggers at..."};
    ImGui::SetNextItemWidth(160);
    ImGui::Combo("##zag", &g_za.group, groups, 7);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##zaf", g_za.group == 6 ? "an NPC / zone name (npc_main_..., pos_t1_...)" : "filter", g_za.filter, sizeof g_za.filter);
    ImGui::TextDisabled("%zu triggers, %zu events, %zu phases, %zu quests - edit one under its Edit tree (Enter applies; Ctrl+S saves)",
                        ze.triggers().size(), ze.events().size(), ze.phases().size(), ze.quests().size());
    if (!g_status.empty()) ImGui::TextColored(ImVec4(0.5f, 0.85f, 0.55f, 1), "%s", g_status.c_str());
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
        for (size_t qi = 0; qi < ze.quests().size(); qi++) if (ze.quests()[qi].id == g_za.sel) { quest_details(ze, ze.quests()[qi], qi); break; }
    } else if (g_za.group == 6 && g_za.filter[0]) {
        ImGui::SeparatorText(g_za.filter);
        trigger_rows(ze, ze.triggers_at(g_za.filter));
    } else ImGui::TextDisabled("Pick a phase, an event or a quest.");
    ImGui::EndChild();
}

void za_events_select(const std::string &event) { g_za.group = group_of(event), g_za.sel = event; }

}  // namespace ls
