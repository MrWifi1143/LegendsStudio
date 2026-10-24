#include "eventpanel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "../formats/events.h"
#include "../formats/message.h"
#include "../formats/places.h"
#include "imgui.h"
#include "undo.h"
#include "ui.h"

namespace ls {

namespace {

void trigger_editor(Game &g, EvTrigger &t);
void value_editor(Game &g, const std::string &script);

struct State {
    std::string sel;          // the event shown
    char filter[96] = "";
    int group = 0;            // 0 story, 1 requests, 2 other, 3 this level's
    std::string script_buf;   // (the script text, for the read-only text box)
    std::string buf_of;
    bool buf_stale = false;   // (an edit: the Read view made again)
    std::string status;       // (the last edit's note)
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

// a text field committed when it's left (Enter / clicking away): true with the new text
bool text_field(const char *id, const std::string &cur, std::string &out, float w = -1) {
    char b[256];
    std::snprintf(b, sizeof b, "%s", cur.c_str());
    ImGui::SetNextItemWidth(w);
    ImGui::InputText(id, b, sizeof b);
    if (ImGui::IsItemDeactivatedAfterEdit() && cur != b) { out = b; return true; }
    return false;
}

// one of a trigger's strings changed, undoably (its file: in place when it fits, else appended - the game reads both)
void set_trigger_field(EvTrigger &t, size_t slot, std::string EvTrigger::*field, size_t ci, size_t ai, size_t ak, const std::string &v) {
    EventData &ed = event_data();
    auto ref = [&t, field, ci, ai, ak]() -> std::string & {
        if (field) return t.*field;
        if (ai != (size_t)-1) return t.actions[ai].args[ak];
        return ci == 0 ? t.conds[ak].work : ci == 1 ? t.conds[ak].from : t.conds[ak].to;
    };
    std::string before = ref();
    EvTrigger *tp = &t;
    auto apply = [tp, slot, ref](const std::string &x) { std::string &r = ref(); event_data().set_trigger_string(*tp, slot, r, x); };
    (void)tp;
    apply(v);
    undo_stack().push({"trigger " + before + " -> " + v, UndoOwner::Table, [apply, before] { apply(before); }, [apply, v] { apply(v); }});
    (void)ed;
}

void trigger_editor(Game &g, EvTrigger &t) {
    (void)g;
    EventData &ed = event_data();
    // what starts it
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("When");
    ImGui::SameLine();
    const char *cur = EventData::where_kind(t.where_kind);
    ImGui::SetNextItemWidth(190);
    if (ImGui::BeginCombo("##wk", *cur ? cur : "(another kind)")) {
        for (auto &[k, nm] : where_kinds())
            if (ImGui::Selectable(nm.c_str(), k == t.where_kind)) {
                uint64_t before = t.where_kind;
                EvTrigger *tp = &t;
                auto apply = [tp](uint64_t x) { if (event_data().set_u64(tp->path, tp->at_where_kind, x)) tp->where_kind = x; };
                apply(k);
                undo_stack().push({"trigger kind", UndoOwner::Table, [apply, before] { apply(before); }, [apply, k] { apply(k); }});
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    std::string v;
    if (text_field("##where", t.where, v, 220)) set_trigger_field(t, t.at_where, &EvTrigger::where, 0, (size_t)-1, 0, v);
    ImGui::SetItemTooltip("The zone (pos_...), NPC, door or script it applies to");
    // its conditions: a work (WPHA_STORY: the story phase; flags; requests) and a range
    for (size_t i = 0; i < t.conds.size(); i++) {
        EvCond &c = t.conds[i];
        if ((!c.at_work && !c.at_from) || (c.work.empty() && c.from.empty() && c.to.empty())) continue;  // (unused slots)
        ImGui::PushID((int)i);
        ImGui::TextDisabled("if");
        ImGui::SameLine();
        if (text_field("##w", c.work, v, 170)) set_trigger_field(t, c.at_work, nullptr, 0, (size_t)-1, i, v);
        ImGui::SameLine();
        if (c.at_from && text_field("##f", c.from, v, 70)) set_trigger_field(t, c.at_from, nullptr, 1, (size_t)-1, i, v);
        ImGui::SameLine(), ImGui::TextDisabled("to"), ImGui::SameLine();
        if (c.at_to && text_field("##t", c.to, v, 70)) set_trigger_field(t, c.at_to, nullptr, 2, (size_t)-1, i, v);
        ImGui::SetItemTooltip("WPHA_STORY values are the story's phases (the game's phase table): use ones it has");
        ImGui::PopID();
    }
    // what it does
    for (size_t i = 0; i < t.actions.size(); i++) {
        EvAction &a = t.actions[i];
        if (std::all_of(a.args.begin(), a.args.end(), [](const std::string &x) { return x.empty(); })) continue;
        ImGui::PushID(100 + (int)i);
        const char *k = EventData::action_kind(a.kind);
        ImGui::TextDisabled("%s", *k ? k : "does");
        for (size_t j = 0; j < a.args.size() && j < a.at_args.size(); j++) {
            ImGui::SameLine();
            ImGui::PushID((int)j);
            if (text_field("##a", a.args[j], v, std::max(80.0f, ImGui::CalcTextSize(a.args[j].c_str()).x + 24)))
                set_trigger_field(t, a.at_args[j], nullptr, 0, i, j, v);
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    (void)ed;
}

// a script's value changed, undoably
void change_value(const std::string &script, const LuaKRef &r, const LuaConst &before, const LuaConst &nv) {
    auto apply = [script, r](const LuaConst &x) {
        EvScriptEdit *e = event_data().script_edit_existing(script);
        std::string err;
        if (e) event_data().set_value(*e, r, x, err), g_ev.status = err, g_ev.buf_stale = true;
    };
    apply(nv);
    undo_stack().push({"value in " + script, UndoOwner::Table, [apply, before] { apply(before); }, [apply, nv] { apply(nv); }});
}

// the event class's statements, each with its values as fields: numbers, names, message labels (their text editable)
void value_editor(Game &g, const std::string &script) {
    EventData &ed = event_data();
    EvScriptEdit *se = ed.script_edit(g, script);
    if (!se) { ImGui::TextDisabled("This script can't be read."); return; }
    ImGui::TextDisabled("Change positions, waits, who appears, which line is said... Saved with the mod (Ctrl+S).");
    if (!g_ev.status.empty()) ImGui::TextColored(ImVec4(1, 0.75f, 0.4f, 1), "%s", g_ev.status.c_str());
    struct Row { const LuaStmt *st; int depth; std::string head; };
    std::vector<Row> rows;
    for (const LuaMethod &m : se->methods) {
        rows.push_back(Row{nullptr, 0, "function " + m.name});
        for (auto &[path, sts] : se->listing.stmts) {
            if (path.size() < m.path.size() || !std::equal(m.path.begin(), m.path.end(), path.begin())) continue;
            int extra = (int)(path.size() - m.path.size());
            if (extra) rows.push_back(Row{nullptr, extra, "(a function inside it)"});
            for (const LuaStmt &st : sts) rows.push_back(Row{&st, st.depth + extra, ""});
        }
    }
    // a value's field placed where the value is in the statement ("FObjSetPosAng(npc, [418.5], ...)"), the ones
    // not found in its text (names shown for their hashes) after it
    auto in_text = [](const std::string &t, const std::string &tok, size_t from) {
        auto word = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_' || ch == '.'; };
        for (size_t at = t.find(tok, from); at != std::string::npos; at = t.find(tok, at + 1))
            if (tok[0] == '"' || ((at == 0 || (!word(t[at - 1]) && t[at - 1] != '-')) && (at + tok.size() >= t.size() || !word(t[at + tok.size()]))))
                return at;
        return std::string::npos;
    };
    struct Change { LuaKRef r; LuaConst before, now; };
    std::vector<Change> change;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4, 1));
    ImGui::BeginChild("##vals", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGuiListClipper clip;
    clip.Begin((int)rows.size());
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
            const Row &r = rows[(size_t)i];
            ImGui::PushID(i);
            ImGui::AlignTextToFramePadding();
            if (!r.st) {
                ImGui::TextColored(ImVec4(0.55f, 0.75f, 1, 1), "%*s%s", r.depth * 2, "", r.head.c_str());
                ImGui::PopID();
                continue;
            }
            std::string text = haxe_pretty_line(r.st->text.substr(0, r.st->text.find('\n')));
            ImGui::TextDisabled("%*s", r.depth * 2 + 1, "");
            size_t pos = 0;
            std::vector<size_t> after;  // (values not found in the text)
            auto field = [&](size_t k) {
                const LuaKRef &ref = r.st->ks[k];
                const LuaConst *c = ed.value(*se, ref);
                ImGui::SameLine(0, 0);
                ImGui::PushID((int)k);
                LuaConst nv = *c;
                bool changed = false;
                if (c->kind == LuaConst::Str) {
                    std::string v;
                    float w = std::max(40.0f, ImGui::CalcTextSize(c->s.c_str()).x + 12);
                    if (text_field("##s", c->s, v, w)) nv.s = v, changed = true;
                    if (c->s.rfind("msg_", 0) == 0) {  // (a line said: its text, editable)
                        std::string file;
                        size_t line;
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", ed.line_text(g, c->s).c_str());
                        if (ed.line_ref(g, c->s, file, line)) {
                            ImGui::SameLine(0, 2);
                            if (ImGui::SmallButton("text")) ImGui::OpenPopup("##msgtext");
                            ImGui::SetItemTooltip("Change what's said (the English text)");
                            if (ImGui::BeginPopup("##msgtext")) {
                                static char buf[2048];
                                if (ImGui::IsWindowAppearing()) std::snprintf(buf, sizeof buf, "%s", messages().text(file, line).c_str());
                                ImGui::TextDisabled("%s (English): what's said", c->s.c_str());
                                ImGui::InputTextMultiline("##t", buf, sizeof buf, ImVec2(520, 110));
                                if (ImGui::Button("Set")) messages().set(file, line, buf), ImGui::CloseCurrentPopup(), g_ev.buf_stale = true;
                                ImGui::SameLine();
                                if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                                ImGui::EndPopup();
                            }
                        }
                    }
                } else if (c->kind == LuaConst::Num) {
                    double d = c->n;
                    char t[48];
                    std::snprintf(t, sizeof t, "%g", d);
                    ImGui::SetNextItemWidth(std::max(44.0f, ImGui::CalcTextSize(t).x + 14));
                    ImGui::InputDouble("##n", &d, 0, 0, "%g");
                    if (ImGui::IsItemDeactivatedAfterEdit() && d != c->n) nv.n = d, changed = true;
                } else if (c->kind == LuaConst::Int) {
                    long long n = (long long)c->i;
                    std::string t = lua_const_text(*c);
                    ImGui::SetNextItemWidth(std::max(36.0f, ImGui::CalcTextSize(t.c_str()).x + 14));
                    ImGui::InputScalar("##i", ImGuiDataType_S64, &n);
                    if (ImGui::IsItemDeactivatedAfterEdit() && n != c->i) nv.i = n, changed = true;
                } else ImGui::TextDisabled("%s", lua_const_text(*c).c_str());
                if (changed) change.push_back(Change{ref, *c, nv});
                ImGui::PopID();
            };
            for (size_t k = 0; k < r.st->ks.size(); k++) {
                const LuaConst *c = ed.value(*se, r.st->ks[k]);
                if (!c) continue;
                size_t at = in_text(text, lua_const_text(*c), pos);
                if (at == std::string::npos) { after.push_back(k); continue; }
                if (at > pos) ImGui::SameLine(0, 0), ImGui::TextUnformatted(text.c_str() + pos, text.c_str() + at);
                field(k);
                pos = at + lua_const_text(*c).size();
            }
            if (pos < text.size()) ImGui::SameLine(0, 0), ImGui::TextUnformatted(text.c_str() + pos, text.c_str() + text.size());
            for (size_t k : after) ImGui::SameLine(0, 0), ImGui::TextDisabled("   "), field(k);
            ImGui::PopID();
        }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    for (const Change &c : change) change_value(script, c.r, c.before, c.now);  // (after the rows: the listing is made again)
}

}  // namespace

// (tests: the selected event's first message label changed through the editor's path, undone, redone; its first
// trigger's where changed and undone)
void events_test_edit(Game &g) {
    EventData &ed = event_data();
    const std::string name = g_ev.sel;
    std::string err;
    ed.load(g, err);
    EvScriptEdit *se = ed.script_edit(g, name);
    if (!se) { std::fprintf(stderr, "evedit test: no script %s\n", name.c_str()); return; }
    for (auto &[path, sts] : se->listing.stmts)
        for (const LuaStmt &st : sts)
            for (const LuaKRef &r : st.ks) {
                const LuaConst *c = ed.value(*se, r);
                if (!c || c->kind != LuaConst::Str || c->s.rfind("msg_", 0)) continue;
                LuaConst before = *c, nv = *c;
                nv.s = c->s + "_x";
                auto has = [&](const std::string &s) { return ed.script_text(g, name).find(s) != std::string::npos; };
                change_value(name, r, before, nv);
                std::fprintf(stderr, "evedit test: %s -> %s: text has it %d, dirty %d (%s)\n", before.s.c_str(), nv.s.c_str(), has(nv.s), ed.dirty(), g_ev.status.c_str());
                std::string u = undo_stack().undo();
                std::fprintf(stderr, "  undo %s: back %d\n", u.c_str(), !has(nv.s));
                u = undo_stack().redo();
                std::fprintf(stderr, "  redo %s: again %d\n", u.c_str(), has(nv.s));
                auto ts = ed.triggers_of(name);
                if (!ts.empty()) {
                    EvTrigger &t = *ed.trigger_mut(ts[0]);
                    std::string w = t.where;
                    set_trigger_field(t, t.at_where, &EvTrigger::where, 0, (size_t)-1, 0, w + "_moved");
                    std::fprintf(stderr, "  trigger where %s -> %s\n", w.c_str(), t.where.c_str());
                    u = undo_stack().undo();
                    std::fprintf(stderr, "  undo %s: %s\n", u.c_str(), t.where.c_str());
                }
                return;
            }
    std::fprintf(stderr, "evedit test: no message label in %s\n", name.c_str());
}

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
        ImGui::PushID(t);
        ImGui::BulletText("%s", "");
        ImGui::SameLine();
        ImGui::TextWrapped("%s", ed.describe(*t).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t->file.c_str());
        if (std::getenv("LS_TEST_EVEDIT")) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        if (ImGui::TreeNode("Edit this trigger")) {
            trigger_editor(g, *ed.trigger_mut(t));
            ImGui::TreePop();
        }
        ImGui::PopID();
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
    if (ImGui::BeginTabBar("##evtabs")) {
        if (ImGui::BeginTabItem("Read")) {
            if (g_ev.buf_of != name || g_ev.buf_stale) g_ev.script_buf = ed.script_text(g, name), g_ev.buf_of = name, g_ev.buf_stale = false;
            ImGui::TextDisabled("Each line is one of the game's commands; -- \"...\" is what's said.");
            ImGui::InputTextMultiline("##evscript", g_ev.script_buf.data(), g_ev.script_buf.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
            ImGui::EndTabItem();
        }
        static bool test_tab = std::getenv("LS_TEST_EVEDIT") != nullptr;
        if (ImGui::BeginTabItem("Edit values", nullptr, test_tab ? ImGuiTabItemFlags_SetSelected : 0)) {
            test_tab = false;
            value_editor(g, name);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace ls
