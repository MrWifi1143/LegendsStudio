#include "npcpanel.h"

#include "../formats/events.h"
#include "eventpanel.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "../formats/message.h"
#include "../formats/npc.h"
#include "../formats/pokemon.h"
#include "imgui.h"
#include "undo.h"
#include <functional>

namespace ls {

static bool has_ci(const std::string &h, const char *n) {
    if (!*n) return true;
    return std::search(h.begin(), h.end(), n, n + std::strlen(n), [](char a, char b) {
               return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
           }) != h.end();
}

// one line of dialogue: its text box, in the chosen language, undoable
static void line_editor(Game &g, const std::string &english, const std::string &label, uint64_t hash, const std::string &lang, int id) {
    std::string path = lang == "English" || english.find("/English/") == std::string::npos ? english : message_in(g, english, lang);
    if (path.empty()) { ImGui::TextDisabled("(no %s text)", lang.c_str()); return; }
    MsgFile *mf = messages().get(g, path);
    int li = !mf ? -1 : !label.empty() ? mf->find(label) : mf->find(hash);
    if (li < 0) { ImGui::TextDisabled("(line not found in %s)", path.c_str()); return; }
    const std::string &text = mf->lines[li].text;
    ImGui::PushID(id);
    char tmp[4096];
    std::snprintf(tmp, sizeof tmp, "%s", text.c_str());
    int lines = 1 + (int)std::count(text.begin(), text.end(), '\n');
    if (ImGui::InputTextMultiline("##t", tmp, sizeof tmp, ImVec2(-1, ImGui::GetTextLineHeight() * (lines + 1.2f))) && text != tmp) {
        std::string p = path, before = text;
        size_t l = (size_t)li;
        undo_stack().change(UndoOwner::Messages, "text " + p + "#" + std::to_string(l), "edit a line of " + p.substr(p.rfind('/') + 1),
            [p, l, before] { messages().set(p, l, before); },
            [p, l] {
                std::string now = messages().text(p, l);
                return std::function<void()>([p, l, now] { messages().set(p, l, now); });
            });
        messages().set(path, l, tmp);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s line %d\n[VAR ...] are the game's codes (names, waits, new boxes): keep them", label.empty() ? "" : label.c_str(), path.c_str(), li);
    ImGui::PopID();
}

// ---- Z-A's talk rules: what an NPC says, and when ----

static const char *kConds[] = {"force_condition", "flag_condition", "phase_condition", "work_condition", "time_noon_condition",
                               "time_night_condition", "player_sex_condition", "set_tag_condition", "za_battlezone_activated"};

// a change to the talk data, undoable: the whole document before and after (it's one file)
static void talk_edit(Game &g, NpcInfo &n, const std::string &what, const std::function<void()> &change) {
    NpcData::Table *t = npc_data().talk();
    if (!t) return;
    Bytes before = t->doc.write();
    change();
    t->dirty = true;
    npc_data().refresh_talk(g, n);
    Bytes after = t->doc.write();
    std::string id = n.id;
    auto put = [&g, id](const Bytes &b) {
        NpcData::Table *t = npc_data().talk();
        std::string err;
        if (!t || !t->doc.read(t->schema, b.data(), b.size(), err)) return;
        t->dirty = true;
        if (NpcInfo *n = npc_data().by_id(id)) npc_data().refresh_talk(g, *n);
    };
    undo_stack().push({what + " (" + id + ")", UndoOwner::Talk, [put, before] { put(before); }, [put, after] { put(after); }});
    undo_stack().trim(UndoOwner::Talk, 40);
}

static std::string cond_text(const std::string &name, uint32_t op, const std::vector<std::string> &ps) {
    std::string n = name;
    if (n.size() > 10 && n.compare(n.size() - 10, 10, "_condition") == 0) n.resize(n.size() - 10);
    if (n == "force") return "always";
    if (n == "flag" && !ps.empty()) return ps[0] + (op == 2 ? " is not set" : " is set");
    if (n == "phase" && ps.size() == 2) return "story phase " + ps[0] + " - " + ps[1];
    if (n == "phase" && ps.size() == 1) return std::string("story phase ") + (op == 1 ? "= " : op == 5 ? "> " : op == 6 ? "< " : "op " + std::to_string(op) + " ") + ps[0];
    if (n == "time_noon") return "daytime";
    if (n == "time_night") return "night";
    std::string o = n + " op " + std::to_string(op);
    for (const std::string &p : ps) o += " " + p;
    return o;
}

void talk_rules(Game &g, NpcInfo &n, const std::string &lang) {
    NpcData &nd = npc_data();
    ImGui::SeparatorText("Dialogue (when -> says)");
    ImGui::TextDisabled("Rules are checked in order; a rule's lines are said when any of its condition groups holds.");
    if (!nd.talk()) { ImGui::TextDisabled("(the talk data couldn't be read)"); return; }
    int ei = nd.talk_entry(n.id, false);
    fb::Doc &d = nd.talk()->doc;
    std::string vp = "entries/" + std::to_string(ei) + "/variants";
    const fb::DVal *vars = ei >= 0 ? d.at(vp) : nullptr;
    int nvars = vars ? (int)vars->items.size() : 0;
    for (int k = 0; k < nvars; k++) {
        ImGui::PushID(k);
        std::string kp = vp + "/" + std::to_string(k);
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.95f, 0.8f, 0.45f, 1), "Rule %d", k + 1);
        ImGui::SameLine();
        if (ImGui::SmallButton("remove rule")) { talk_edit(g, n, "remove a rule", [&] { d.remove(vp, (size_t)k); }); ImGui::PopID(); return; }
        if (k > 0) {
            ImGui::SameLine();
            if (ImGui::SmallButton("up")) {
                talk_edit(g, n, "move a rule up", [&] { fb::DVal *v = d.at(vp); std::swap(v->items[k], v->items[k - 1]); });
                ImGui::PopID();
                return;
            }
        }
        // when: groups of conditions
        const fb::DVal *gs = d.at(kp + "/groups");
        int ng = gs ? (int)gs->items.size() : 0;
        for (int gi = 0; gi < ng; gi++) {
            ImGui::PushID(gi);
            std::string gp = kp + "/groups/" + std::to_string(gi) + "/conds";
            const fb::DVal *cs = d.at(gp);
            int nc = cs ? (int)cs->items.size() : 0;
            ImGui::TextDisabled(gi ? "or when" : "when");
            for (int ci = 0; ci < nc; ci++) {
                ImGui::PushID(ci);
                std::string cp = gp + "/" + std::to_string(ci);
                std::string name = d.get_string(cp + "/name");
                uint32_t op = 0;
                if (const fb::DVal *o = d.at(cp + "/op"); o && o->raw.size() == 4) std::memcpy(&op, o->raw.data(), 4);
                std::vector<std::string> ps;
                if (const fb::DVal *pv = d.at(cp + "/params")) for (const fb::DVal &x : pv->items) ps.push_back(x.str);
                ImGui::Bullet();
                ImGui::SameLine();
                std::string label = cond_text(name, op, ps);
                if (ImGui::SmallButton((label + "##c").c_str())) ImGui::OpenPopup("cond");
                if (ImGui::BeginPopup("cond")) {  // the condition as the game stores it: name, operator, values
                    static char pbuf[256];
                    static int cop = 0;
                    if (ImGui::IsWindowAppearing()) {
                        std::string j;
                        for (const std::string &p : ps) j += (j.empty() ? "" : " ") + p;
                        std::snprintf(pbuf, sizeof pbuf, "%s", j.c_str());
                        cop = (int)op;
                    }
                    if (ImGui::BeginCombo("condition", name.c_str())) {
                        for (const char *c : kConds)
                            if (ImGui::Selectable(c, name == c)) { std::string nn = c; talk_edit(g, n, "change a condition", [&] { d.set_string(cp + "/name", nn); }); }
                        ImGui::EndCombo();
                    }
                    ImGui::InputInt("operator", &cop);
                    ImGui::SetItemTooltip("As the game's data uses them: flags 1 = set, 2 = not set; story phase 8 = between two values,\n1 = equal; work values 1 = equal, 2 = not equal; 0 for \"always\".");
                    ImGui::InputText("values", pbuf, sizeof pbuf);
                    ImGui::SetItemTooltip("Space separated: a flag's name, two phase numbers, a work name and a number...");
                    if (ImGui::Button("Apply")) {
                        std::string vals = pbuf;
                        int newop = cop;
                        talk_edit(g, n, "change a condition", [&] {
                            d.set_scalar(cp + "/op", std::to_string(newop));
                            fb::DVal *pv = d.at(cp + "/params", true);
                            if (pv) pv->items.clear();
                            size_t s0 = 0;
                            while (s0 < vals.size()) {
                                size_t e = vals.find(' ', s0);
                                if (e == std::string::npos) e = vals.size();
                                if (e > s0) {
                                    int ix = d.append(cp + "/params");
                                    d.set_string(cp + "/params/" + std::to_string(ix), vals.substr(s0, e - s0));
                                }
                                s0 = e + 1;
                            }
                        });
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Remove")) { talk_edit(g, n, "remove a condition", [&] { d.remove(gp, (size_t)ci); }); ImGui::CloseCurrentPopup(); }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("+ and")) ImGui::OpenPopup("add");
            if (ImGui::BeginPopup("add")) {  // presets
                auto add = [&](const char *cname, int op, std::vector<std::string> vals) {
                    talk_edit(g, n, "add a condition", [&] {
                        int ci = d.append(gp);
                        std::string cp = gp + "/" + std::to_string(ci);
                        d.set_string(cp + "/name", cname);
                        d.set_scalar(cp + "/op", std::to_string(op));
                        for (const std::string &v : vals) d.set_string(cp + "/params/" + std::to_string(d.append(cp + "/params")), v);
                    });
                };
                if (ImGui::MenuItem("Always")) add("force_condition", 0, {});
                if (ImGui::MenuItem("A flag is set")) add("flag_condition", 1, {"flag_name"});
                if (ImGui::MenuItem("A flag is not set")) add("flag_condition", 2, {"flag_name"});
                if (ImGui::MenuItem("Story phase between")) add("phase_condition", 8, {"10000", "200000"});
                if (ImGui::MenuItem("Daytime")) add("time_noon_condition", 1, {});
                if (ImGui::MenuItem("Night")) add("time_night_condition", 1, {});
                if (ImGui::MenuItem("A work value equals")) add("work_condition", 1, {"SYS_WORK_NAME", "1"});
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        if (ImGui::SmallButton("+ or when...")) {
            talk_edit(g, n, "add a condition group", [&] {
                std::string gp = kp + "/groups";
                int gi = d.append(gp);
                int ci = d.append(gp + "/" + std::to_string(gi) + "/conds");
                d.set_string(gp + "/" + std::to_string(gi) + "/conds/" + std::to_string(ci) + "/name", "force_condition");
            });
        }
        // says
        ImGui::TextDisabled("says");
        const fb::DVal *ls = d.at(kp + "/lines");
        int nl = ls ? (int)ls->items.size() : 0;
        for (int li = 0; li < nl; li++) {
            ImGui::PushID(1000 + li);
            std::string label = d.get_string(kp + "/lines/" + std::to_string(li) + "/label");
            std::string file;
            for (const TalkLine &t : n.talk) if (t.label == label) file = t.file;
            if (ImGui::SmallButton("x")) { talk_edit(g, n, "remove a line", [&] { d.remove(kp + "/lines", (size_t)li); }); ImGui::PopID(); break; }
            ImGui::SetItemTooltip("Remove this line from the rule (its text stays in the message file)");
            ImGui::SameLine();
            ImGui::BeginGroup();
            line_editor(g, file, label, 0, lang, li);
            ImGui::EndGroup();
            ImGui::PopID();
        }
        if (ImGui::SmallButton("+ line")) {
            std::string err;
            NpcInfo *np = &n;
            talk_edit(g, n, "add a line", [&] {
                if (!nd.add_line(g, *np, k, "...", "ik_message/dat/English/script/npc_event.dat", err)) ImGui::SetTooltip("%s", err.c_str());
            });
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (ImGui::Button("+ Add a rule")) {
        std::string err;
        NpcInfo *np = &n;
        talk_edit(g, n, "add a rule", [&] { nd.add_line(g, *np, -1, "Hello! (a line added with Legends Studio)", "ik_message/dat/English/script/npc_event.dat", err); });
    }
    ImGui::SetItemTooltip("A rule said always, with one new line: change its conditions and text after");
}

void message_editor(Game &g, const std::string &path) {
    MsgFile *mf = messages().get(g, path);
    if (!mf) { ImGui::TextDisabled("not a message file"); return; }
    static char filter[128] = "";
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("##mf", "filter lines (text or label)", filter, sizeof filter);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu lines - edits go into the mod with Ctrl+S", mf->lines.size());
    ImGui::BeginChild("lines");
    int shown = 0;
    for (size_t i = 0; i < mf->lines.size() && shown < 400; i++) {
        const MsgLine &l = mf->lines[i];
        if (!has_ci(l.text, filter) && !has_ci(l.label, filter)) continue;
        shown++;
        ImGui::TextDisabled("%zu  %s", i, l.label.c_str());
        line_editor(g, path, l.label, l.hash, "English", (int)i);
    }
    if (shown >= 400) ImGui::TextDisabled("(the first 400: filter for the rest)");
    ImGui::EndChild();
}

// a species picker: the game's species with a model, searchable by name or number; true when one was picked
static bool species_combo(Game &g, const char *id, int &species) {
    std::string cur = pokemon_data().name(g, species) + " (#" + std::to_string(species) + ")";
    bool picked = false;
    ImGui::SetNextItemWidth(190);
    if (ImGui::BeginCombo(id, cur.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char f[48] = "";
        if (ImGui::IsWindowAppearing()) f[0] = 0, ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##sf", "name or number", f, sizeof f);
        static std::vector<int> all;
        if (all.empty()) all = pokemon_data().species(g);
        for (int sp : all) {
            std::string n = pokemon_data().name(g, sp);
            if (f[0] && !has_ci(n, f) && std::to_string(sp).find(f) == std::string::npos) continue;
            if (ImGui::Selectable((n + "  #" + std::to_string(sp)).c_str(), sp == species)) species = sp, picked = true;
        }
        ImGui::EndCombo();
    }
    return picked;
}

// the selected Pokemon spawner: what it spawns, each row editable (species, form, levels, weight), undoable; Ctrl+S
// saves the tables into the mod
static void spawner_editor(Game &g, LevelView &lv, int sel) {
    Level *lvl = lv.level();
    const LevelObject &po = lvl->objects[sel];
    bool pla = g.kind() == GameKind::Arceus;
    std::string name = po.name, area = pla ? lvl->scene_path : "";
    int idx = po.spawn;
    PokemonSpawn *s = pokemon_data().spawn_of(name, area, idx);
    ImGui::SeparatorText(name.c_str());
    ImGui::TextDisabled("Pokemon spawner at %.1f %.1f %.1f", po.world[12], po.world[13], po.world[14]);
    if (!s) { ImGui::TextDisabled("(its spawn data isn't loaded)"); return; }
    ImGui::TextWrapped("Spawns: %s", s->summary(g).c_str());
    if (!s->when_text.empty()) ImGui::TextWrapped("Active: %s", s->when_text.c_str());
    if (s->max_count > 1) ImGui::TextDisabled("%d - %d at once", s->min_count, s->max_count);
    // an edit: the row's values before and after, put back / again through the same call (the spawn found again by
    // its key: the pointer may not live as long as the undo step)
    auto apply_row = [&g, &lv, name, area, idx](size_t row, const Encounter &e) {
        if (PokemonSpawn *t = pokemon_data().spawn_of(name, area, idx)) pokemon_data().set_encounter(*t, row, e);
        lv.refresh_spawners(g);
    };
    auto edit_row = [&](size_t row, const Encounter &after, const char *what) {
        Encounter before = s->encounters[row];
        apply_row(row, after);
        undo_stack().push({std::string(what) + " (" + name + ")", UndoOwner::Level, [apply_row, row, before] { apply_row(row, before); },
                           [apply_row, row, after] { apply_row(row, after); }});
    };
    if (pla && !s->encounters.empty()) {  // (Arceus: one level range, the spawner's)
        Encounter e = s->encounters[0];
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Levels");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130);
        int lv2[2] = {e.min_level, e.max_level};
        ImGui::BeginDisabled(s->at_min < 0 || s->at_max < 0);
        if (ImGui::InputInt2("##lv", lv2, ImGuiInputTextFlags_EnterReturnsTrue)) {
            e.min_level = std::clamp(lv2[0], 1, 100), e.max_level = std::clamp(std::max(lv2[1], lv2[0]), 1, 100);
            edit_row(0, e, "spawner levels");
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Arceus keeps the level range on the spawner (Enter applies)");
    }
    float enc_h = (float)(s->encounters.size() + 1) * (ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.y * 2) + ImGui::GetStyle().ScrollbarSize + 6;
    if (ImGui::BeginTable("enc", pla ? 2 : 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX, ImVec2(0, enc_h))) {  // (scrolls sideways in a narrow panel)
        ImGui::TableSetupColumn(pla ? "Slot" : "Pokemon");
        if (!pla) {
            ImGui::TableSetupColumn("Form");
            ImGui::TableSetupColumn("Lv min");
            ImGui::TableSetupColumn("Lv max");
            ImGui::TableSetupColumn("Weight");
            ImGui::TableSetupColumn("");
        } else ImGui::TableSetupColumn("Pokemon");
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < s->encounters.size(); i++) {
            Encounter e = s->encounters[i];
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (pla) {
                ImGui::TextDisabled("%zu", i + 1);
                ImGui::TableSetColumnIndex(1);
                if (species_combo(g, "##sp", e.species)) edit_row(i, e, "slot species");
                ImGui::SetItemTooltip("An encounter table's slot: every spawner using this table changes with it");
            } else {
                if (species_combo(g, "##sp", e.species)) e.form = 0, edit_row(i, e, "spawn species");
                ImGui::TableSetColumnIndex(1);
                ImGui::SetNextItemWidth(60);
                if (ImGui::InputInt("##fo", &e.form, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) e.form = std::max(e.form, 0), edit_row(i, e, "spawn form");
                ImGui::TableSetColumnIndex(2);
                ImGui::SetNextItemWidth(60);
                if (ImGui::InputInt("##lo", &e.min_level, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) e.min_level = std::clamp(e.min_level, 1, 100), e.max_level = std::max(e.max_level, e.min_level), edit_row(i, e, "spawn level");
                ImGui::TableSetColumnIndex(3);
                ImGui::SetNextItemWidth(60);
                if (ImGui::InputInt("##hi", &e.max_level, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) e.max_level = std::clamp(std::max(e.max_level, e.min_level), 1, 100), edit_row(i, e, "spawn level");
                ImGui::TableSetColumnIndex(4);
                ImGui::SetNextItemWidth(60);
                if (ImGui::InputInt("##w", &e.weight, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) e.weight = std::max(e.weight, 0), edit_row(i, e, "spawn weight");
                ImGui::TableSetColumnIndex(5);
                int u = pokemon_data().users(e);
                if (u > 1) ImGui::TextDisabled("shared by %d spawners", u), ImGui::SetItemTooltip("The game's encounter entry %s: every spawner listing it changes with it (the weight is this spawner's own)", e.ref.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Ctrl+S saves into the mod.%s", pokemon_data().dirty() ? " (unsaved changes)" : "");
}

void npc_window(Game &g, LevelView &lv) {
    ImGui::Begin("NPCs", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    Level *lvl = lv.level();
    if (!lvl) {
        ImGui::TextWrapped(g.kind() == GameKind::ZA ? "Open Lumiose's field_ scene (Level > Open scene > field_0) or an area: its NPCs show here, with "
                                                      "the NPC layers of every story chapter (Objects > layers)."
                                                    : "Open an area (Level > Open area): its NPCs show here.");
        ImGui::End();
        return;
    }
    static char filter[128] = "";
    static std::string lang = "English";
    static int kind = 0;  // (the list: 0 NPCs, 1 Pokemon - their spawners)
    ImGui::RadioButton("NPCs", &kind, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Pokemon", &kind, 1);
    ImGui::SameLine();
    const char *want = kind ? "pokemon" : "npc";
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint("##nf", "filter NPCs", filter, sizeof filter);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    if (ImGui::BeginCombo("Language", lang.c_str())) {
        for (const std::string &l : languages(g.kind()))
            if (ImGui::Selectable(l.c_str(), l == lang)) lang = l;
        ImGui::EndCombo();
    }
    static std::vector<int> list;  // (rebuilt when the filter, the list's kind or what's shown changed)
    static uint64_t list_key = 0;
    uint64_t key = lv.shown_key() ^ lv.hidden_key() * 31 ^ (uint64_t)kind * 0x9e3779b97f4a7c15ull;
    for (const char *c = filter; *c; c++) key = (key ^ (unsigned char)*c) * 0x100000001b3ull;
    if (key != list_key) {
        list_key = key;
        list.clear();
        for (size_t i = 0; i < lvl->objects.size(); i++) {
            const LevelObject &o = lvl->objects[i];
            if (o.type != want || !lvl->layers[o.layer].visible || lv.hidden((int)i)) continue;
            if (!has_ci(o.name, filter) && !has_ci(o.note, filter)) continue;
            list.push_back((int)i);
        }
    }
    ImGui::TextDisabled(kind ? "%zu Pokemon spawners in the shown layers" : "%zu NPCs in the shown layers", list.size());
    float list_h = ImGui::GetContentRegionAvail().y;
    if (ImGui::BeginTable("npcs", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable, ImVec2(0, list_h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(kind ? "Spawner" : "NPC");
        ImGui::TableSetupColumn(kind ? "Spawns" : g.kind() == GameKind::ZA ? "Look" : "When");
        ImGui::TableSetupColumn("Where");
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin((int)list.size());
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
                int i = list[r];
                const LevelObject &o = lvl->objects[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(i);
                if (ImGui::Selectable(o.name.c_str(), lv.selected() == i, ImGuiSelectableFlags_SpanAllColumns)) lv.select(i), lv.frame_selection();
                ImGui::PopID();
                ImGui::TableSetColumnIndex(1);
                if (kind) ImGui::TextDisabled("%s", o.note.c_str());
                else if (g.kind() == GameKind::ZA) {
                    NpcInfo *ni = npc_data().by_object(o.name);
                    ImGui::TextDisabled("%s", ni ? ni->asset.c_str() : "");
                } else ImGui::TextDisabled("%s", o.note.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextDisabled("%.0f %.0f %.0f", o.world[12], o.world[13], o.world[14]);
            }
        ImGui::EndTable();
    }
    ImGui::End();
    // the selected NPC: its own panel
    ImGui::Begin("NPC", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    int sel = lv.selected();
    if (sel >= 0 && sel < (int)lvl->objects.size() && lvl->objects[sel].type == "pokemon") {  // (a Pokemon spawner)
        spawner_editor(g, lv, sel);
        ImGui::End();
        return;
    }
    if (sel < 0 || sel >= (int)lvl->objects.size() || lvl->objects[sel].type != "npc") {
        ImGui::TextDisabled("Select an NPC (in the NPCs list, or click one in the level).");
        ImGui::End();
        return;
    }
    LevelObject &o = lvl->objects[sel];
    ImGui::SeparatorText(o.name.c_str());
    if (g.kind() == GameKind::ZA) {
        NpcInfo *ni = npc_data().by_object(o.name);
        if (!ni) { ImGui::End(); return; }
        ImGui::TextDisabled("NPC %s", ni->id.c_str());
        ImGui::TextWrapped("Appears: %s", ni->when.c_str());
        // its look: any of the game's NPC looks
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Look");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##look", ni->asset.c_str(), ImGuiComboFlags_HeightLarge)) {
            static char lf[64] = "";
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::InputTextWithHint("##lf", "search looks", lf, sizeof lf);
            for (const std::string &a : npc_data().assets()) {
                if (!has_ci(a, lf)) continue;
                if (ImGui::Selectable(a.c_str(), a == ni->asset)) {
                    std::string before = ni->asset, obj = o.name;
                    auto apply = [&g, &lv, obj](const std::string &look) {
                        Level *L = lv.level();
                        NpcInfo *n = npc_data().by_object(obj);
                        if (!L || !n) return;
                        npc_data().set_asset(*n, look);
                        for (size_t k = 0; k < L->objects.size(); k++) {  // (every spawner of this NPC gets the new parts)
                            if (L->objects[k].type != "npc" || npc_data().by_object(L->objects[k].name) != n) continue;
                            L->clear_parts((int)k);
                            std::vector<NpcPart> parts = npc_data().look(g, look);
                            if (parts.empty()) L->add_part((int)k, L->models[L->marker_model()]);
                            for (const NpcPart &p : parts) L->add_part((int)k, p.key());
                        }
                        lv.sync_models();
                    };
                    apply(a);
                    undo_stack().push({"look of " + obj, UndoOwner::Level, [apply, before] { apply(before); }, [apply, a] { apply(a); }});
                }
            }
            ImGui::EndCombo();
        }
        talk_rules(g, *ni, lang);
        if (ImGui::SmallButton("Walk route...")) lv.start_route(lv.selected());
        ImGui::SetItemTooltip("Click points in the level, then Done: talking to it has it walk through them\n"
                              "(a new event, its code in the Events panel)");
        if (!lv.add_status.empty()) ImGui::TextDisabled("%s", lv.add_status.c_str());
    } else {
        ImGui::TextDisabled("stands here: %s", o.note.c_str());
        // its look: another character (the characters this area's NPCs have, by who has them)
        {
            std::map<uint64_t, std::string> chars;
            for (const LevelObject &x : lv.level()->objects)
                if (x.type == "npc" && x.chara && !chars.count(x.chara)) chars[x.chara] = x.name;
            auto it = chars.find(o.chara);
            std::string cur = it != chars.end() ? "like " + it->second : "#" + hex64(o.chara);
            ImGui::SetNextItemWidth(260);
            if (ImGui::BeginCombo("Character", cur.c_str())) {
                std::vector<std::pair<std::string, uint64_t>> byname;
                for (auto &[c, n] : chars) byname.push_back({n, c});
                std::sort(byname.begin(), byname.end());
                for (auto &[n, c] : byname)
                    if (ImGui::Selectable(("like " + n).c_str(), c == o.chara)) { lv.set_npc_character(g, lv.selected(), c); ImGui::EndCombo(); ImGui::End(); return; }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Its look (model, clothes, colours): the character of another of this area's NPCs");
        }
        {   // its name: the name box over its lines (a namelist name; none of its own: its character's)
            const std::string nl = "bin/message/English/common/namelist.dat";
            MsgFile *names = messages().get(g, nl);
            uint64_t who = npc_data().arceus_speaker(o.name_label, o.chara);
            int wi = names && who ? names->find(who) : -1;
            std::string cur = wi >= 0 ? names->lines[(size_t)wi].text : "(none)";
            if (!o.name_label && wi >= 0) cur += "  (its character's)";
            static char filter[64], fresh[64];
            ImGui::SetNextItemWidth(260);
            if (names && ImGui::BeginCombo("Name", cur.c_str(), ImGuiComboFlags_HeightLarge)) {
                ImGui::SetNextItemWidth(-1);
                ImGui::InputTextWithHint("##find", "find a name", filter, sizeof filter);
                if (o.name_label && ImGui::Selectable("(its character's)")) { lv.set_npc_name(g, lv.selected(), 0); ImGui::EndCombo(); ImGui::End(); return; }
                for (size_t i = 0; i < names->lines.size(); i++) {
                    const MsgLine &l = names->lines[i];
                    if (l.text.empty() || l.text.find("[VAR") != std::string::npos) continue;  // (the player's: set by the game)
                    if (!has_ci(l.text, filter) && !has_ci(l.label, filter)) continue;
                    ImGui::PushID((int)i);
                    if (ImGui::Selectable((l.text + "##n").c_str(), (int)i == wi)) { ImGui::PopID(); lv.set_npc_name(g, lv.selected(), l.hash); ImGui::EndCombo(); ImGui::End(); return; }
                    ImGui::SameLine(200), ImGui::TextDisabled("%s", l.label.c_str());
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Who it is: the name over its lines (its talk events' and walk events' lines follow it)");
            ImGui::SetNextItemWidth(std::max(80.0f, std::min(180.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Name it").x - 30)));
            ImGui::InputTextWithHint("##newname", "a new name", fresh, sizeof fresh);
            ImGui::SameLine();
            ImGui::BeginDisabled(!names || !fresh[0]);
            if (ImGui::Button("Name it")) {  // (a new namelist line: npc_name_new_N)
                std::string label;
                for (int n = 1; label.empty() || names->find(label) >= 0; n++) label = "npc_name_new_" + std::to_string(n);
                if (messages().add_line(g, nl, label, fresh)) {
                    fresh[0] = 0;
                    lv.set_npc_name(g, lv.selected(), names->lines.back().hash);
                    ImGui::EndDisabled();
                    ImGui::End();
                    return;
                }
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("A name of its own: a new line in common/namelist");
        }
        {   // what talking to it does: the triggers naming it
            std::string e0;
            EventData &ed0 = event_data();
            ed0.load(g, e0);
            auto ts = ed0.triggers_at(o.name);
            ImGui::SeparatorText(("Talk events (" + std::to_string(ts.size()) + ")").c_str());
            for (size_t k = 0; k < ts.size() && k < 20; k++) {
                ImGui::PushID((int)k + 5000);
                EvTrigger &t = *ed0.trigger_mut(ts[k]);
                ImGui::TextWrapped("%s", ed0.describe(t).c_str());
                for (const EvAction &a : t.actions)  // (a line it says: its text, editable)
                    if (a.args.size() >= 2 && a.args[0].rfind("msg_", 0) == 0) line_editor(g, "bin/message/English/" + a.args[1], a.args[0], 0, lang, (int)k);
                bool gone = false;
                if (ImGui::TreeNode("Edit this trigger")) {
                    events_trigger_editor(g, t);
                    if (delete_button("trigger " + t.path + "#" + std::to_string(t.entry), "Delete this trigger",
                                      "The trigger out of its file: talking to it doesn't start this any more"))
                        gone = events_delete_trigger(t, lv.add_status) || true;
                    ImGui::TreePop();
                }
                ImGui::PopID();
                if (gone) break;  // (the triggers were read again)
            }
            if (ImGui::SmallButton("Add a talk event")) { lv.add_talk(g, lv.selected()); ImGui::End(); return; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Walk route...")) lv.start_route(lv.selected());
            ImGui::SetItemTooltip("Click points in the level (onto the navmesh when it's shown), then Done: talking to it\n"
                                  "has it walk through them - the game finds the way between them over the navmesh");
            ImGui::SetItemTooltip("Talking to it says a new line (then change the line here, or run an event instead)");
            if (!lv.add_status.empty()) ImGui::TextDisabled("%s", lv.add_status.c_str());
            if (lv.level()->can_restructure(lv.selected())) {
                size_t uses = event_data().users(o.name).size();
                std::string tip = "The NPC out of the area's npc.bin: every story stage's placement of it.";
                if (uses) tip += "\n" + std::to_string(uses) + " of the game's event scripts name it: they'd look for it in vain.";
                if (!ts.empty()) tip += "\nIts talk triggers stay (delete them above first if you want them gone).";
                if (delete_button("npc " + o.name, "Delete this NPC", tip.c_str())) {
                    std::string who = o.name;
                    lv.delete_selected(g);
                    lv.add_status = lv.status.find(" objects)") != std::string::npos ? who + " deleted" : lv.status;
                    ImGui::End();
                    return;
                }
            }
        }
        // the events it is in: played here, step by step, until the next one
        std::string err;
        EventData &ed = event_data();
        ed.load(g, err);
        std::vector<std::string> evs = ed.users(o.name);
        ImGui::SeparatorText(("Events (" + std::to_string(evs.size()) + ")").c_str());
        if (evs.empty()) ImGui::TextDisabled("(no event script names it)");
        for (size_t k = 0; k < evs.size() && k < 40; k++) {
            ImGui::PushID((int)k);
            if (ImGui::SmallButton("Play")) {
                std::string e2;
                if (!lv.play_event(g, evs[k], e2)) ImGui::SetTooltip("%s", e2.c_str());
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Script")) { events_select(evs[k]); ImGui::SetWindowFocus("Events"); }
            ImGui::SameLine();
            std::string area = ed.area_of(evs[k]);
            ImGui::Text("%s", evs[k].c_str());
            if (!area.empty() && lv.level() && area != lv.level()->scene_path) ImGui::SameLine(), ImGui::TextDisabled("(in %s)", area.c_str());
            ImGui::PopID();
        }
        std::vector<TalkLine> talk = npc_data().talk_arceus(o.name);
        ImGui::SeparatorText("Says");
        if (talk.empty()) ImGui::TextDisabled("(no talk table names it)");
        for (size_t k = 0; k < talk.size() && k < 60; k++) {
            ImGui::TextColored(ImVec4(0.6f, 0.75f, 0.95f, 1), "%s", talk[k].when.c_str());
            line_editor(g, talk[k].file, "", talk[k].hash, lang, (int)k);
        }
    }
    ImGui::End();
}

}  // namespace ls
