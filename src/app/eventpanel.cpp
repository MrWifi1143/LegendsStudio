#include "eventpanel.h"
#include "zaeventpanel.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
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
void phase_editor(Game &g, EvPhase &p);
void value_editor(Game &g, const std::string &script);
void code_editor(Game &g, const std::string &script);

struct State {
    std::string sel;          // the event shown
    char filter[96] = "";
    int group = 0;            // 0 story, 1 requests, 2 other, 3 this level's, 4 the story's phases
    int phase_sel = -1;       // (Story phases: the one shown)
    std::string script_buf;   // (the script text, for the read-only text box)
    std::string buf_of;
    bool buf_stale = false;   // (an edit: the Read view made again)
    std::string status;       // (the last edit's note)
    std::string code_buf;     // (Edit code: the method's source being written)
    std::string code_of;      // (which: "<script>|<method>"; "" - loaded again from method_source)
    bool code_own = false;    // (the user's own source, not the starter)
    int code_method = 0;      // (the method chosen: Body first)
    std::string code_err;     // (the last Apply's compile error, "" none)
    std::vector<EvCommandInfo> cmds;  // (the commands the script's chunk has)
    std::string cmds_of;
    bool cmd_helpers = false;
    char cmd_filter[64] = "";
    std::string copied;       // (the command just copied to the clipboard, and when)
    double copied_at = 0;
    int scroll_down = 0;      // (tests: frames left scrolling the event's pane to its Script section)
} g_ev;

// InputText over a std::string, grown as typed (imgui's misc/cpp way)
int grow_string(ImGuiInputTextCallbackData *d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        std::string *s = (std::string *)d->UserData;
        s->resize((size_t)d->BufTextLen);
        d->Buf = s->data();
    }
    return 0;
}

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

// a string of an event file changed, undoably (in place when it fits, else appended - the game reads both)
void set_str(const std::string &file, size_t slot, std::string *s, const std::string &v) {
    std::string before = *s;
    auto apply = [file, slot, s](const std::string &x) { event_data().set_string(file, slot, *s, x); };
    apply(v);
    undo_stack().push({before + " -> " + v, UndoOwner::Events, [apply, before] { apply(before); }, [apply, v] { apply(v); }});
}

// a kind (what a trigger / phase action does), undoably
void set_kind(const std::string &file, size_t at, uint64_t *k, uint64_t v) {
    uint64_t before = *k;
    auto apply = [file, at, k](uint64_t x) { if (event_data().set_u64(file, at, x)) *k = x; };
    apply(v);
    undo_stack().push({"what it does", UndoOwner::Events, [apply, before] { apply(before); }, [apply, v] { apply(v); }});
}

// something added to an event file (a trigger, a phase): undone by putting its bytes back. The edits before it point
// into what was read from the file, read again now: dropped
void structural(const std::string &label, const std::string &file, const Bytes &before) {
    const Bytes *now = event_data().file_bytes(file);
    if (!now) return;
    Bytes after = *now;
    auto put = [file](const Bytes &b) { event_data().restore_file(file, b); undo_stack().drop(UndoOwner::Events); };
    undo_stack().drop(UndoOwner::Events);
    undo_stack().push({label, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
}

// the same for several files changed together (a zone and its triggers): one undo step
void structural_files(const std::string &label, const std::vector<std::pair<std::string, Bytes>> &before) {
    std::vector<std::pair<std::string, Bytes>> after;
    for (auto &[f, b] : before) if (const Bytes *now = event_data().file_bytes(f)) after.push_back({f, *now});
    auto put = [](const std::vector<std::pair<std::string, Bytes>> &v) {
        for (auto &[f, b] : v) event_data().restore_file(f, b);
        undo_stack().drop(UndoOwner::Events);
    };
    undo_stack().drop(UndoOwner::Events);
    undo_stack().push({label, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
}

// a Delete button: true on its second click within 4 seconds (the first turns it into "Click again to delete"); key: what
// it deletes, so another's first click doesn't count
bool confirm_delete(const std::string &key, const char *label, const char *tip) {
    static std::string armed;
    static double at = 0;
    bool hot = armed == key && ImGui::GetTime() - at < 4;
    if (hot) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.2f, 0.2f, 1));
    bool click = ImGui::SmallButton(hot ? "Click again to delete" : label);
    if (hot) ImGui::PopStyleColor();
    ImGui::SetItemTooltip("%s\n(Undo puts it back)", tip);
    if (!click) return false;
    if (hot || std::getenv("LS_TEST_DELETE")) { armed.clear(); return true; }  // (tests: at once)
    armed = key, at = ImGui::GetTime();
    return false;
}

// a choice of kinds: true with the one picked
bool kind_combo(const char *id, uint64_t cur, const std::vector<std::pair<uint64_t, std::string>> &kinds, uint64_t &out, float w) {
    const char *now = EventData::action_kind(cur);
    std::string shown = *now ? std::string(now) : "#" + hex64(cur).substr(0, 4);
    ImGui::SetNextItemWidth(w);
    bool picked = false;
    if (ImGui::BeginCombo(id, shown.c_str())) {
        for (auto &[k, nm] : kinds)
            if (ImGui::Selectable(nm.c_str(), k == cur)) out = k, picked = k != cur;
        ImGui::EndCombo();
    }
    const char *gid = EventData::kind_id(cur);
    if (*gid) ImGui::SetItemTooltip("The game's name: %s", gid);
    return picked;
}

// an action's kind and arguments, editable (a trigger's or a story phase's)
void action_row(const std::string &file, EvAction &a) {
    static const std::vector<std::pair<uint64_t, std::string>> kinds = action_kinds();
    uint64_t k;
    if (a.at_kind && kind_combo("##ak", a.kind, kinds, k, 170)) set_kind(file, a.at_kind, &a.kind, k);
    std::string v;
    for (size_t j = 0; j < a.args.size() && j < a.at_args.size(); j++) {
        ImGui::SameLine();
        ImGui::PushID((int)j);
        if (text_field("##a", a.args[j], v, std::max(60.0f, ImGui::CalcTextSize(a.args[j].c_str()).x + 24))) set_str(file, a.at_args[j], &a.args[j], v);
        ImGui::PopID();
    }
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
                undo_stack().push({"trigger kind", UndoOwner::Events, [apply, before] { apply(before); }, [apply, k] { apply(k); }});
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    std::string v;
    if (text_field("##where", t.where, v, 220)) set_str(t.path, t.at_where, &t.where, v);
    ImGui::SetItemTooltip("The zone (pos_...), NPC, door or script it applies to");
    // its conditions: a work (WPHA_STORY: the story phase; flags; requests) and a range
    for (size_t i = 0; i < t.conds.size(); i++) {
        EvCond &c = t.conds[i];
        if ((!c.at_work && !c.at_from) || (c.work.empty() && c.from.empty() && c.to.empty())) continue;  // (unused slots)
        ImGui::PushID((int)i);
        ImGui::TextDisabled("if");
        ImGui::SameLine();
        if (text_field("##w", c.work, v, 170)) set_str(t.path, c.at_work, &c.work, v);
        ImGui::SameLine();
        const char *op = EventData::compare_op(c.value);
        if (*op && std::strcmp(op, "=")) ImGui::TextDisabled("%s", op), ImGui::SameLine();
        if (c.at_from && text_field("##f", c.from, v, 70)) set_str(t.path, c.at_from, &c.from, v);
        ImGui::SameLine(), ImGui::TextDisabled("to"), ImGui::SameLine();
        if (c.at_to && text_field("##t", c.to, v, 70)) set_str(t.path, c.at_to, &c.to, v);
        ImGui::SetItemTooltip("WPHA_STORY values are the story's phases (the game's phase table): use ones it has");
        ImGui::PopID();
    }
    // what it does
    for (size_t i = 0; i < t.actions.size(); i++) {
        EvAction &a = t.actions[i];
        if (std::all_of(a.args.begin(), a.args.end(), [](const std::string &x) { return x.empty(); })) continue;
        ImGui::PushID(100 + (int)i);
        ImGui::TextDisabled("then");
        ImGui::SameLine();
        action_row(t.path, a);
        ImGui::PopID();
    }
    (void)ed;
}

// a story phase: its number (the story goes through the phases in number order), when it moves on, what it does then
void phase_editor(Game &g, EvPhase &p) {
    const std::string file = EventData::phase_path();
    {
        std::vector<EvPhase> &ps = event_data().phases(g);
        int idx = (int)(&p - ps.data());
        if (ImGui::SmallButton("Duplicate this phase")) {
            Bytes before = *event_data().file_bytes(file);
            std::string err;
            int k = event_data().add_phase(g, idx, err);
            if (k < 0) g_ev.status = err;
            else {
                structural("a new phase", file, before);
                g_ev.status = "Phase " + std::to_string(event_data().phases(g)[(size_t)k].phase) + " added: a copy, numbered just after it";
                g_ev.group = 4, g_ev.phase_sel = k;
            }
            return;  // (the phases were read again)
        }
        ImGui::SetItemTooltip("A new phase, a copy of this one numbered just after it: then change when it moves on and what it does");
        ImGui::SameLine();
        if (delete_button("phase " + std::to_string(p.entry), "Delete this phase",
                          "The phase out of the story: the story goes from the one before it straight to the one after\n"
                          "(what this one did - its flags, requests, items - isn't done any more; the game's own phases may be needed by later events)")) {
            Bytes before = *event_data().file_bytes(file);
            std::string err;
            int num = p.phase;
            if (!event_data().remove_phase(g, idx, err)) g_ev.status = err;
            else structural("delete phase " + std::to_string(num), file, before), g_ev.status = "Phase " + std::to_string(num) + " deleted", g_ev.phase_sel = -1;
            return;  // (the phases were read again)
        }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Phase");
    ImGui::SameLine();
    int n = p.phase;
    ImGui::SetNextItemWidth(110);
    ImGui::BeginDisabled(!p.at_phase);
    ImGui::InputInt("##pn", &n, 0, 0);
    if (ImGui::IsItemDeactivatedAfterEdit() && n != p.phase) {
        int before = p.phase;
        EvPhase *pp = &p;
        auto apply = [pp](int x) { event_data().set_phase_number(*pp, x); };
        apply(n);
        undo_stack().push({"phase " + std::to_string(before) + " -> " + std::to_string(n), UndoOwner::Events, [apply, before] { apply(before); }, [apply, n] { apply(n); }});
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("WPHA_STORY becomes this when the story reaches it. The game takes the phases in number order:\n"
                          "renumber one to move it (past another phase: the story jumps over those in between).");
    std::string v;
    for (size_t i = 0; i < p.conds.size(); i++) {
        EvCond &c = p.conds[i];
        if (!c.at_work) continue;
        ImGui::PushID((int)i);
        const char *k = EventData::cond_kind(c.kind);
        ImGui::TextDisabled(i ? "and when %s" : "moves on when %s", *k ? k : "#");
        ImGui::SameLine();
        if (text_field("##w", c.work, v, 240)) set_str(file, c.at_work, &c.work, v);
        ImGui::SetItemTooltip("Usually an event's END flag (FEVE_EV012810_END: set as that event starts). The game checks\n"
                              "whenever a flag is set, one phase each time.");
        ImGui::PopID();
    }
    for (size_t i = 0; i < p.actions.size(); i++) {
        ImGui::PushID(100 + (int)i);
        ImGui::TextDisabled("then");
        ImGui::SameLine();
        action_row(file, p.actions[i]);
        ImGui::PopID();
    }
}

// a script's value changed, undoably
void change_value(const std::string &script, const LuaKRef &r, const LuaConst &before, const LuaConst &nv) {
    auto apply = [script, r](const LuaConst &x) {
        EvScriptEdit *e = event_data().script_edit_existing(script);
        std::string err;
        if (e) event_data().set_value(*e, r, x, err), g_ev.status = err, g_ev.buf_stale = true;
    };
    apply(nv);
    undo_stack().push({"value in " + script, UndoOwner::Events, [apply, before] { apply(before); }, [apply, nv] { apply(nv); }});
}

// the event class's statements, each with its values as fields: numbers, names, message labels (their text editable)
void value_editor(Game &g, const std::string &script) {
    EventData &ed = event_data();
    EvScriptEdit *se = ed.script_edit(g, script);
    if (!se) { ImGui::TextDisabled("This script can't be read."); return; }
    ImGui::TextDisabled("Change positions, waits, who appears, which line is said... Saved with the mod (Ctrl+S).");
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
                            if (ImGui::SmallButton("new")) {  // (a line of its own: a new label in the same file, this value pointed at it)
                                MsgFile *mf = messages().get(g, file);
                                std::string base = "msg_" + script + "_line_", label;
                                for (int n = 1; mf && label.empty(); n++) {
                                    char b[96];
                                    std::snprintf(b, sizeof b, "%s%02d", base.c_str(), n);
                                    if (std::none_of(mf->lines.begin(), mf->lines.end(), [&](const MsgLine &l) { return l.label == b; })) label = b;
                                }
                                if (mf && line < mf->lines.size() && messages().add_line(g, file, label, messages().text(file, line), mf->lines[line].flags)) {
                                    ed.note_line(label, file, mf->lines.size() - 1);
                                    nv.s = label, changed = true;
                                    g_ev.status = label + " added to " + file + " (a copy of the line): change its text with \"text\"";
                                }
                            }
                            ImGui::SetItemTooltip("A new line of its own for this, to change without changing the game's");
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

// a method's source compiled into the script (the Apply button's path), undoably: the method's code and source as
// they were put back. False with the compile error
bool apply_code(Game &g, const std::string &script, const std::string &method, const std::string &source, std::string &err) {
    EventData &ed = event_data();
    EvScriptEdit *e = ed.script_edit(g, script);
    const LuaProto *was = e ? ed.method_code(*e, method) : nullptr;
    if (!was) { err = "no method " + method + " in " + script; return false; }
    LuaProto before = *was;
    auto it = e->sources.find(method);
    bool had = it != e->sources.end();
    std::string before_src = had ? it->second : "";
    if (!ed.set_method_source(g, script, method, source, err)) return false;
    LuaProto after = *ed.method_code(*e, method);
    auto put = [script, method](const LuaProto &code, const std::string &s, bool own) {
        EvScriptEdit *x = event_data().script_edit_existing(script);
        if (x) event_data().restore_method(*x, method, code, s, own), g_ev.buf_stale = true, g_ev.code_of.clear();
    };
    undo_stack().push({"code of " + script + "." + method, UndoOwner::Events, [put, before, before_src, had] { put(before, before_src, had); },
                       [put, after, source] { put(after, source, true); }});
    g_ev.buf_stale = true;  // (the Read tab: the new code)
    return true;
}

// a method of the script written as Lua (its own chunk's commands, H("name") for a hash) and compiled into its bytecode
void code_editor(Game &g, const std::string &script) {
    EventData &ed = event_data();
    EvScriptEdit *se = ed.script_edit(g, script);
    if (!se) { ImGui::TextDisabled("This script can't be read."); return; }
    std::vector<std::string> methods;  // (Body first)
    for (const LuaMethod &m : se->methods) if (m.name == "Body") methods.push_back(m.name);
    for (const LuaMethod &m : se->methods) if (m.name != "Body") methods.push_back(m.name);
    if (methods.empty()) { ImGui::TextDisabled("This script's class has no methods of its own."); return; }
    if (g_ev.code_method >= (int)methods.size()) g_ev.code_method = 0;
    if (g_ev.cmds_of != script) g_ev.cmds = ed.script_commands(g, script), g_ev.cmds_of = script;
    const std::string &method = methods[(size_t)g_ev.code_method];
    std::string key = script + "|" + method;
    if (g_ev.code_of != key) g_ev.code_buf = ed.method_source(g, script, method, g_ev.code_own), g_ev.code_of = key, g_ev.code_err.clear();
    // the code on the left, the commands on the right - below when the panel is narrow
    ImVec2 avail = ImGui::GetContentRegionAvail();
    bool wide = avail.x >= 720;
    float line_h = ImGui::GetTextLineHeight(), frame_h = ImGui::GetFrameHeightWithSpacing();
    float reserve = frame_h * 2 + line_h * 3 + 12;  // (the method row, the buttons, the error, two lines of help)
    float box_h = std::max(16 * line_h + 8, (wide ? avail.y : avail.y * 0.6f) - reserve);
    ImGui::BeginChild("##codeL", ImVec2(wide ? avail.x * 0.6f : 0, wide ? 0 : box_h + reserve));
    ImGui::SetNextItemWidth(140);
    if (ImGui::BeginCombo("##method", method.c_str())) {
        for (size_t i = 0; i < methods.size(); i++)
            if (ImGui::Selectable(methods[i].c_str(), (int)i == g_ev.code_method)) g_ev.code_method = (int)i;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", g_ev.code_own ? "your code" : "the game's code, as source (Apply to make it yours)");
    ImGui::InputTextMultiline("##code", g_ev.code_buf.data(), g_ev.code_buf.capacity() + 1, ImVec2(-1, box_h),
                              ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput, grow_string, &g_ev.code_buf);
    if (ImGui::Button("Apply")) {
        std::string err;
        if (apply_code(g, script, method, g_ev.code_buf, err)) g_ev.code_err.clear(), g_ev.code_own = true, g_ev.status = method + " of " + script + " compiled: saved with the mod (Ctrl+S)";
        else g_ev.code_err = err;
    }
    ImGui::SetItemTooltip("Compile it into the script's bytecode (undoable)");
    ImGui::SameLine();
    if (ImGui::Button("Revert")) g_ev.code_of.clear();  // (loaded again: the source applied last, else the starter)
    ImGui::SetItemTooltip("Back to the code applied last");
    if (!g_ev.code_err.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", g_ev.code_err.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("H(\"name\") hashes a name, self is the event, end Body with return 0; Apply compiles it into the game's bytecode; Play in the level runs it.");
    ImGui::PopStyleColor();
    ImGui::EndChild();
    if (wide) ImGui::SameLine();
    ImGui::BeginChild("##codeR", ImVec2(0, 0));
    ImGui::TextUnformatted("Commands in this script");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##cmdf", "filter", g_ev.cmd_filter, sizeof g_ev.cmd_filter);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("Click one to copy its call. A script can only use the commands its own chunk has: make the event from a script that uses what you need.");
    ImGui::PopStyleColor();
    ImGui::Checkbox("helpers too", &g_ev.cmd_helpers);
    ImGui::SetItemTooltip("Also the package's own helpers (constructors, __ functions, the classes that aren't commands)");
    std::string want = lower(g_ev.cmd_filter);
    ImGui::BeginChild("##cmdl", ImVec2(0, 0), ImGuiChildFlags_Borders);
    int shown = 0;
    for (const EvCommandInfo &c : g_ev.cmds) {
        std::string full = c.cls + "." + c.name;
        bool command = c.cls.size() > 7 && c.cls.compare(c.cls.size() - 7, 7, "Command") == 0 && c.name.rfind("__", 0) != 0 && c.name != "new" &&
                       c.name != "super" && c.name != "Initialize";
        if (!command && !g_ev.cmd_helpers) continue;  // (the commands an event calls: <...>Command's own functions)
        if (!want.empty() && lower(full).find(want) == std::string::npos) continue;
        std::string label = full + "  (" + std::to_string(c.nparams) + (c.varargs ? " + ..." : "") + ")";
        if (ImGui::Selectable(label.c_str(), g_ev.copied == full)) ImGui::SetClipboardText(("r20." + full + "(").c_str()), g_ev.copied = full, g_ev.copied_at = ImGui::GetTime();
        if (g_ev.copied == full && ImGui::GetTime() - g_ev.copied_at < 1.5) ImGui::SameLine(), ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "copied");
        shown++;
    }
    if (!shown) ImGui::TextDisabled(g_ev.cmds.empty() ? "None found." : "Nothing matches.");
    ImGui::EndChild();
    ImGui::EndChild();
}

}  // namespace

// (tests: LS_TEST_SCRIPTEDIT="<script>|<method>|<lua file>" - that source applied through the Apply button's path, undone, redone)
void events_test_scriptedit(Game &g) {
    const char *spec = std::getenv("LS_TEST_SCRIPTEDIT");
    std::string s = spec ? spec : "";
    size_t p1 = s.find('|'), p2 = p1 == std::string::npos ? p1 : s.find('|', p1 + 1);
    if (p2 == std::string::npos) { std::fprintf(stderr, "scriptedit test: LS_TEST_SCRIPTEDIT=<script>|<method>|<lua file>\n"); return; }
    std::string script = s.substr(0, p1), method = s.substr(p1 + 1, p2 - p1 - 1), file = s.substr(p2 + 1), err;
    EventData &ed = event_data();
    ed.load(g, err);
    Bytes b;
    if (!read_file(file, b)) { std::fprintf(stderr, "scriptedit test: can't read %s\n", file.c_str()); return; }
    std::string src(b.begin(), b.end());
    g_ev.sel = script, g_ev.scroll_down = 60;  // (the screenshot: its Edit code tab)
    bool own = false;
    ed.method_source(g, script, method, own);
    std::fprintf(stderr, "scriptedit test: a source of the user's already there (saved with the mod before): %d\n", own);
    bool ok = apply_code(g, script, method, src, err);
    std::string back = ed.method_source(g, script, method, own);
    const std::string &text = ed.script_text(g, script);
    std::fprintf(stderr, "scriptedit test: %s.%s from %s: %s%s\n", script.c_str(), method.c_str(), file.c_str(), ok ? "applied" : "failed: ", ok ? "" : err.c_str());
    std::fprintf(stderr, "  source kept %d, dirty %d, %zu commands in its chunk, text has ChrMsgAuto %d\n", own && back == src, ed.dirty(), ed.script_commands(g, script).size(),
                 text.find("ChrMsgAuto") != std::string::npos);
    if (!ok) return;
    std::string u = undo_stack().undo();
    std::fprintf(stderr, "  undo %s: own source %d\n", u.c_str(), (ed.method_source(g, script, method, own), own));
    u = undo_stack().redo();
    std::fprintf(stderr, "  redo %s: own source %d, back the same %d\n", u.c_str(), (ed.method_source(g, script, method, own), own), ed.method_source(g, script, method, own) == src);
}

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
                (void)0;
                u = undo_stack().redo();
                std::fprintf(stderr, "  redo %s: again %d\n", u.c_str(), has(nv.s));
                auto ts = ed.triggers_of(name);
                if (!ts.empty()) {
                    EvTrigger &t = *ed.trigger_mut(ts[0]);
                    std::string w = t.where;
                    set_str(t.path, t.at_where, &t.where, w + "_moved");
                    std::fprintf(stderr, "  trigger where %s -> %s\n", w.c_str(), t.where.c_str());
                    u = undo_stack().undo();
                    std::fprintf(stderr, "  undo %s: %s\n", u.c_str(), t.where.c_str());
                    for (EvAction &ac : t.actions) {
                        if (!ac.at_kind) continue;
                        uint64_t was = ac.kind;
                        set_kind(t.path, ac.at_kind, &ac.kind, kind_by_id("flag_set"));
                        std::fprintf(stderr, "  action kind -> %s (%s)\n", EventData::kind_id(ac.kind), EventData::action_kind(ac.kind));
                        u = undo_stack().undo();
                        std::fprintf(stderr, "  undo: back %d\n", ac.kind == was);
                        break;
                    }
                }
                int pi = ed.phase_index(g, name);
                if (pi >= 0) {
                    EvPhase &p = ed.phases(g)[(size_t)pi];
                    int was = p.phase;
                    EvPhase *pp = &p;
                    auto apply = [pp](int x) { event_data().set_phase_number(*pp, x); };
                    apply(was + 1);
                    undo_stack().push({"phase", UndoOwner::Events, [apply, was] { apply(was); }, [apply, was] { apply(was + 1); }});
                    std::fprintf(stderr, "  phase %d -> %d\n", was, p.phase);
                    u = undo_stack().undo();
                    std::fprintf(stderr, "  undo: phase %d\n", p.phase);
                    if (!p.conds.empty()) {
                        std::string c0 = p.conds[0].work;
                        set_str(EventData::phase_path(), p.conds[0].at_work, &p.conds[0].work, "FEVE_EV000040_END");
                        std::fprintf(stderr, "  phase condition %s -> %s\n", c0.c_str(), p.conds[0].work.c_str());
                        u = undo_stack().undo();
                        std::fprintf(stderr, "  undo: %s\n", p.conds[0].work.c_str());
                    }
                }
                return;
            }
    std::fprintf(stderr, "evedit test: no message label in %s\n", name.c_str());
}

// (tests: the selected event's first trigger duplicated, undone, redone; its phase duplicated; a new script from it)
void events_test_add(Game &g) {
    EventData &ed = event_data();
    std::string err;
    ed.load(g, err);
    const std::string name = g_ev.sel;
    auto ts = ed.triggers_of(name);
    if (ts.empty()) { std::fprintf(stderr, "evadd test: no trigger runs %s\n", name.c_str()); return; }
    std::string file = ts[0]->path;
    size_t n0 = ed.triggers().size();
    Bytes before = *ed.file_bytes(file);
    int k = ed.add_trigger(*ts[0], err);
    if (k < 0) { std::fprintf(stderr, "evadd test: %s\n", err.c_str()); return; }
    structural("a new trigger", file, before);
    std::fprintf(stderr, "evadd test: trigger added: %zu -> %zu, %zu run %s\n", n0, ed.triggers().size(), ed.triggers_of(name).size(), name.c_str());
    std::string u = undo_stack().undo();
    std::fprintf(stderr, "  undo %s: %zu triggers\n", u.c_str(), ed.triggers().size());
    u = undo_stack().redo();
    std::fprintf(stderr, "  redo %s: %zu triggers\n", u.c_str(), ed.triggers().size());
    int pi = ed.phase_index(g, name);
    if (pi >= 0) {
        size_t p0 = ed.phases(g).size();
        Bytes pb = *ed.file_bytes(EventData::phase_path());
        int pk = ed.add_phase(g, pi, err);
        if (pk >= 0) structural("a new phase", EventData::phase_path(), pb);
        std::fprintf(stderr, "  phase added: %zu -> %zu (%d) %s\n", p0, ed.phases(g).size(), pk >= 0 ? ed.phases(g)[(size_t)pk].phase : -1, err.c_str());
    }
    bool ok = ed.new_script(g, name, "ev_mod_test", err);
    EvScriptEdit *e = ed.script_edit(g, "ev_mod_test");
    std::fprintf(stderr, "  new script: %d %s, its methods %zu, dirty %d\n", ok, err.c_str(), e ? e->methods.size() : 0, ed.dirty());
}

void events_trigger_editor(Game &g, EvTrigger &t) { trigger_editor(g, t); }
bool delete_button(const std::string &key, const char *label, const char *tip) { return confirm_delete(key, label, tip); }
bool events_delete_trigger(const EvTrigger &t, std::string &status) {
    EventData &ed = event_data();
    std::string file = t.path, short_name = t.file, err;
    Bytes before = *ed.file_bytes(file);
    if (!ed.remove_trigger(t, err)) { status = err; return false; }
    structural("delete a trigger", file, before);
    status = "A trigger of " + short_name + " deleted";
    return true;
}
void events_select(const std::string &script) { g_ev.sel = script; }
void events_show_phases(int i) { g_ev.group = 4, g_ev.phase_sel = i; }

void events_window(Game &g, LevelView &lv, EventsAsk &ask) {
    ImGui::Begin("Events", nullptr, ImGuiWindowFlags_HorizontalScrollbar);  // (scrolls sideways when narrower than its widgets)
    if (g.kind() != GameKind::Arceus) {  // (Z-A: its own panel - the story's data, read-only for now)
        za_events_window(g, lv);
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
            for (const EvAction &a : t->actions)  // (a line it shows: its text)
                if (a.args.size() >= 2 && a.args[0].rfind("msg_", 0) == 0) ImGui::TextDisabled("\"%s\"", ed.line_text(g, a.args[0]).c_str());
            bool gone = false;
            if (ImGui::TreeNode("Edit this trigger")) {
                trigger_editor(g, *ed.trigger_mut(t));
                if (delete_button("trigger " + t->path + "#" + std::to_string(t->entry), "Delete this trigger",
                                  "The trigger out of its file: entering the zone doesn't start this any more")) {
                    std::string file = t->path, err;
                    Bytes before = *ed.file_bytes(file);
                    if (!ed.remove_trigger(*t, err)) g_ev.status = err;
                    else structural("delete a trigger", file, before), g_ev.status = "A trigger of zone " + z + " deleted", gone = true;
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
            if (gone) break;  // (the triggers were read again)
        }
        if (ImGui::SmallButton("Clear the zone")) lv.select_zone("");
        if (lv.level()) {
            ImGui::SameLine();
            std::string area = lv.level()->scene_path, zone = z;
            if (delete_button("zone " + area + "/" + zone, ts.empty() ? "Delete this zone" : "Delete this zone and its triggers",
                              "The zone out of the area's pos.bin, and the triggers that start things in it")) {
                std::string zp = "bin/field/param/placement/" + area + "/pos/pos.bin", err;
                std::vector<std::pair<std::string, Bytes>> before;
                if (const Bytes *b = ed.file_bytes(zp)) before.push_back({zp, *b});
                std::vector<const EvTrigger *> cur = ed.triggers_at(zone);
                for (const EvTrigger *t : cur)
                    if (std::none_of(before.begin(), before.end(), [&](auto &x) { return x.first == t->path; })) before.push_back({t->path, *ed.file_bytes(t->path)});
                bool ok = ed.remove_zone(g, area, zone, err);
                for (int n = 0; ok && n < 64; n++) {  // (its triggers, one by one: each removal reads its file again)
                    std::vector<const EvTrigger *> left = ed.triggers_at(zone);
                    if (left.empty()) break;
                    ok = ed.remove_trigger(*left[0], err);
                }
                if (!ok) g_ev.status = err;
                else structural_files("delete zone " + zone, before), g_ev.status = "Zone " + zone + " deleted (" + std::to_string(cur.size()) + " triggers)";
                lv.select_zone(""), lv.show_events(true);  // (the overlay made again without it)
            }
        }
        ImGui::Separator();
    }

    ImGui::SetNextItemWidth(200);
    ImGui::InputTextWithHint("##evf", "filter (name, place, a line)", g_ev.filter, sizeof g_ev.filter);
    ImGui::SameLine();
    const char *groups[] = {"Story", "Requests", "Other", "This level's", "Story phases"};
    ImGui::SetNextItemWidth(120);
    ImGui::Combo("##evg", &g_ev.group, groups, 5);
    ImGui::SetItemTooltip("Story: the main events in order (numbered by the story phase they belong to).\n"
                          "This level's: the events that start in the open level.\n"
                          "Story phases: the story's progress (WPHA_STORY), phase by phase - when each moves on and what it does.");

    static bool at_story = false;
    const StoryState *sp = lv.story_point(g);
    ImGui::SameLine();
    ImGui::BeginDisabled(!sp);
    ImGui::Checkbox("at the story point", &at_story);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(sp ? "Only the events that can start at the level view's story point (a trigger whose conditions hold then runs them)"
                             : "Turn on Story point in the level view's toolbar first");
    if (!sp) at_story = false;
    std::set<std::string> live;  // (at the story point: the scripts a trigger whose conditions hold runs)
    if (at_story && sp)
        for (const EvTrigger &t : ed.triggers())
            if (std::all_of(t.conds.begin(), t.conds.end(), [&](const EvCond &c) { return ev_cond_holds(c, *sp); }))
                for (const EvAction &a : t.actions) if (!a.script().empty()) live.insert(lower(a.script()));
    float list_w = std::max(260.0f, ImGui::GetContentRegionAvail().x * 0.34f);
    ImGui::BeginChild("##evlist", ImVec2(list_w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    std::string want = lower(g_ev.filter), chapter;
    int shown = 0;
    if (g_ev.group == 4) {  // (the story's phases)
        std::vector<EvPhase> &ps = ed.phases(g);
        std::vector<size_t> order(ps.size());  // (in number order: the game's)
        for (size_t i = 0; i < ps.size(); i++) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) { return ps[x].phase < ps[y].phase; });
        for (size_t i : order) {
            std::string what = ps[i].conds.empty() ? "" : ps[i].conds[0].work;
            std::string label = std::to_string(ps[i].phase) + "   " + what;
            if (!want.empty() && lower(label).find(want) == std::string::npos) continue;
            std::string ch = chapter_name(ps[i].phase);
            if (ch != chapter) { chapter = ch; ImGui::SeparatorText(ch.c_str()); }
            ImGui::PushID((int)i);
            if (ImGui::Selectable(label.c_str(), g_ev.phase_sel == (int)i)) g_ev.phase_sel = (int)i;
            ImGui::PopID();
            shown++;
        }
    }
    for (const EvScript &s : ed.scripts()) {
        if (g_ev.group == 4) break;
        bool mine = g_ev.group == 3 ? (!level.empty() && ed.area_of(s.name) == level) : s.group == groups[g_ev.group];
        if (!mine || (at_story && !live.count(lower(s.name)))) continue;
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
    if (g_ev.group == 4) {  // (a story phase)
        std::vector<EvPhase> &ps = ed.phases(g);
        ImGui::TextWrapped("The story's progress is the work WPHA_STORY. The game takes these phases in number order: while "
                           "the story is at one, once its condition holds (usually the END flag of the phase's event, set as "
                           "that event starts) its actions run and the story moves to the next number. It checks whenever a "
                           "flag is set, one phase each time. The triggers then start what belongs to the new phase.");
        if (g_ev.phase_sel >= 0 && g_ev.phase_sel < (int)ps.size()) {
            EvPhase &p = ps[(size_t)g_ev.phase_sel];
            ImGui::SeparatorText(("Phase " + std::to_string(p.phase)).c_str());
            phase_editor(g, p);
            ImGui::SeparatorText("Its events");
            int next = INT32_MAX;
            for (const EvPhase &q : ps) if (q.phase > p.phase && q.phase < next) next = q.phase;
            int k = 0;
            for (const EvScript &sc : ed.scripts())
                if (sc.group == "Story" && sc.phase >= p.phase && sc.phase < next) {
                    ImGui::PushID(sc.name.c_str());
                    if (ImGui::SmallButton(sc.name.c_str())) g_ev.sel = sc.name, g_ev.group = 0;
                    ImGui::PopID();
                    if (++k % 4) ImGui::SameLine();
                }
            if (!k) ImGui::TextDisabled("(none numbered for it)");
        } else ImGui::TextDisabled("Pick a phase.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }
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
    ImGui::SameLine();
    static char new_name[64];
    if (ImGui::Button("New event from this one")) {
        int n = 1;
        do std::snprintf(new_name, sizeof new_name, "ev_mod_%04d", n++);
        while (std::any_of(ed.scripts().begin(), ed.scripts().end(), [](const EvScript &x) { return x.name == new_name; }));
        ImGui::OpenPopup("##newev");
    }
    ImGui::SetItemTooltip("A new event script: a copy of this one under a name of its own (registered with the game's list\n"
                          "of scripts). Change its values and lines, then run it from a trigger (Duplicate one in Starts).");
    if (ImGui::BeginPopup("##newev")) {
        ImGui::TextDisabled("Its name (letters, digits, _):");
        ImGui::SetNextItemWidth(220);
        ImGui::InputText("##nn", new_name, sizeof new_name);
        if (ImGui::Button("Make it")) {
            std::string err, from = name;
            if (ed.new_script(g, from, new_name, err)) g_ev.sel = lower(new_name), g_ev.status = "New event " + lower(new_name) + " (a copy of " + from + "): saved with the mod";
            else g_ev.status = err;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!g_ev.status.empty()) ImGui::TextColored(ImVec4(1, 0.75f, 0.4f, 1), "%s", g_ev.status.c_str());
    // the cutscenes it plays (demo_play in its triggers' actions, or a trigger after it): each opens in the Inspector
    {
        std::set<std::string> demos;
        for (const EvTrigger &t : ed.triggers())
            if (t.where == name || std::any_of(t.actions.begin(), t.actions.end(), [&](const EvAction &a) { return lower(a.script()) == lower(name); }))
                for (const EvAction &a : t.actions)
                    if (a.kind == 0xc68c92a921029b81ull && !a.args.empty() && !a.args[0].empty()) demos.insert(a.args[0]);
        for (const std::string &dm : demos) {
            if (ImGui::SmallButton(("Cutscene " + dm).c_str())) ask.open_file = "bin/demo/sequence/" + dm + ".bseq";
            ImGui::SetItemTooltip("Its sequence (bin/demo/sequence/%s.bseq) in the Inspector's Cutscene tab: its commands' frames and values", dm.c_str());
            ImGui::SameLine();
        }
        if (!demos.empty()) ImGui::NewLine();
    }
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
        bool added = false;
        if (ImGui::TreeNode("Edit this trigger")) {
            trigger_editor(g, *ed.trigger_mut(t));
            if (ImGui::SmallButton("Duplicate this trigger")) {
                std::string file = t->path, short_name = t->file, err;
                Bytes before = *ed.file_bytes(file);
                if (ed.add_trigger(*t, err) < 0) g_ev.status = err;
                else structural("a new trigger", file, before), g_ev.status = "A copy added to " + short_name + ": change where it applies, when, and what it does", added = true;
            }
            ImGui::SetItemTooltip("A new trigger, a copy of this one in the same file: then change what starts it\n"
                                  "(an NPC of your own, a zone), its conditions and what it runs");
            ImGui::SameLine();
            if (!added && delete_button("trigger " + t->path + "#" + std::to_string(t->entry), "Delete this trigger",
                                        "The trigger out of its file: what starts this event here doesn't any more")) {
                std::string file = t->path, short_name = t->file, err;
                Bytes before = *ed.file_bytes(file);
                if (!ed.remove_trigger(*t, err)) g_ev.status = err;
                else structural("delete a trigger", file, before), g_ev.status = "A trigger of " + short_name + " deleted", added = true;
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (added) break;  // (the triggers were read again)
    }
    // the story phase it belongs to
    if (name.rfind("ev_main_", 0) == 0) {
        int pi = ed.phase_index(g, name);
        if (pi >= 0) {
            EvPhase &p = ed.phases(g)[(size_t)pi];
            ImGui::SeparatorText("Story phase");
            ImGui::TextWrapped("Phase %d %s", p.phase, ed.describe(p).c_str());
            if (std::getenv("LS_TEST_EVEDIT")) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
            if (ImGui::TreeNode("Edit this phase")) {
                phase_editor(g, p);
                if (ImGui::SmallButton("All the phases")) g_ev.group = 4, g_ev.phase_sel = pi;
                ImGui::TreePop();
            }
        }
    }
    ts = ed.triggers_of(name);  // (again: one may have been added)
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
    float script_y = ImGui::GetCursorPosY();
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
        static bool code_tab = std::getenv("LS_TEST_SCRIPTEDIT") != nullptr;
        if (ImGui::BeginTabItem("Edit code", nullptr, code_tab ? ImGuiTabItemFlags_SetSelected : 0)) {
            code_tab = false;
            code_editor(g, name);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (g_ev.scroll_down > 0) g_ev.scroll_down--, ImGui::SetScrollY(script_y);
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace ls
