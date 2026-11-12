// The Events panel for Legends: Z-A (formats/za_events): the story's phases, the events the triggers run - main story,
// requests, DLC, the rest - and the quests, each with what starts it and what it does, as the game's data says.
// Triggers, phases and quests editable in place; an event's script read decompiled, its values (positions, waits,
// message labels...) editable statement by statement (formats/za_lua: event_ik.blua, saved whole into the mod).
#include "zaeventpanel.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>

#include "../formats/message.h"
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
int g_script_gen = 0;  // (the event scripts changed: views made again)

// a value of an event's script changed, undoably (the method's function before and after, put back whole)
void change_script_value(const std::string &ev, const LuaKRef &r, const LuaConst &nv) {
    ZaLua &z = za_lua();
    const Lua54Proto *was = r.path.empty() ? nullptr : z.function(r.path[0]);
    if (!was) { g_status = "no such function"; return; }
    int fn = r.path[0], serial = z.serial();
    Lua54Proto before = *was;
    std::string err;
    if (!z.set_value(r, nv, err)) { g_status = "Not changed: " + err; return; }
    Lua54Proto after = *z.function(fn);
    g_script_gen++;
    auto put = [fn, serial](const Lua54Proto &p) {
        if (za_lua().serial() != serial) return;  // (the chunk read again since - another mod: not this one's)
        za_lua().restore_function(fn, p), g_script_gen++;
    };
    undo_stack().push({"value in " + ev, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
    g_status = ev + ": " + lua54_const_text(nv) + " set (Ctrl+S saves event_ik.blua into the mod)";
}

// a message label's file and lines: looked up in the message files the event's script names ("main_01_01",
// "script/main_01_01" - ShowMessage's third value, the message loads). A line said to the player can be two, by their
// gender: "<label>_f" and "<label>_m"
bool za_line_ref(Game &g, const ZaScriptListing &L, const std::string &label, std::string &file, std::vector<size_t> &lines) {
    static std::map<std::string, std::pair<std::string, size_t>> found;  // (labels found: their file and line)
    auto look = [&](const std::string &l) -> const std::pair<std::string, size_t> * { auto it = found.find(l); return it == found.end() ? nullptr : &it->second; };
    if (!look(label) && !look(label + "_f")) {
        std::set<std::string> files;
        ZaLua &z = za_lua();
        for (auto &[path, sts] : L.stmts)
            for (const LuaStmt &st : sts)
                for (const LuaKRef &r : st.ks) {
                    LuaConst c;
                    if (r.key || !z.value(r, c) || c.kind != LuaConst::Str || c.s.empty() || c.s.size() > 64 || c.s.rfind("msg_", 0) == 0) continue;
                    for (const char *dir : {"", "script/", "sk/", "common/"}) {
                        std::string p = std::string("ik_message/dat/English/") + dir + c.s + ".dat";
                        if (g.find(fnv1a64(p)) >= 0) { files.insert(p); break; }
                    }
                }
        for (const std::string &f : files)
            if (MsgFile *mf = messages().get(g, f))
                for (size_t i = 0; i < mf->lines.size(); i++) if (!mf->lines[i].label.empty()) found[mf->lines[i].label] = {f, i};
    }
    lines.clear();
    if (auto *e = look(label)) file = e->first, lines.push_back(e->second);
    else
        for (const char *sfx : {"_f", "_m"})
            if (auto *e = look(label + sfx)) file = e->first, lines.push_back(e->second);
    return !lines.empty();
}

// a new line in a message file, a copy of `lines` (one, or the _f and _m pair), labelled "msg_<event>_line_NN" (+ "_f"
// / "_m"): its label ("" failed)
std::string za_new_line(Game &g, const std::string &ev, const std::string &file, const std::vector<size_t> &lines) {
    MsgFile *mf = messages().get(g, file);
    if (!mf || lines.empty()) return "";
    bool pair = lines.size() == 2;
    std::string base = "msg_" + ev + "_line_", label;
    auto taken = [&](const std::string &l) { return std::any_of(mf->lines.begin(), mf->lines.end(), [&](const MsgLine &x) { return x.label == l; }); };
    for (int n = 1; label.empty(); n++) {
        char lb[128];
        std::snprintf(lb, sizeof lb, "%s%02d", base.c_str(), n);
        if (!taken(lb) && !taken(std::string(lb) + "_f")) label = lb;
    }
    for (size_t k = 0; k < lines.size(); k++) {
        if (lines[k] >= mf->lines.size()) return "";
        std::string text = messages().text(file, lines[k]);
        uint16_t flags = mf->lines[lines[k]].flags;
        if (!messages().add_line(g, file, label + (pair ? (k ? "_m" : "_f") : ""), text, flags)) return "";
        mf = messages().get(g, file);
    }
    return label;
}

// the event's statements, each with its values as fields (Enter applies): numbers, strings - message labels, names
// of objects, motions - true / false; field names (the hashed ids) only when asked for
void script_value_editor(Game &g, const std::string &ev) {
    ZaLua &z = za_lua();
    std::string err;
    if (!z.load(g, err)) { ImGui::TextDisabled("%s", err.c_str()); return; }
    static std::string of;
    static int gen = -1;
    static ZaScriptListing L;
    static std::vector<ZaScriptListing::Row> rows;
    static bool keys = false;
    if (of != ev || gen != g_script_gen) L = z.listing(ev, true), rows = L.rows(), of = ev, gen = g_script_gen;
    if (rows.empty()) { ImGui::TextDisabled("No script for this event in event_ik."); return; }
    ImGui::TextDisabled("Change positions, waits, who appears, which line is said... Enter applies; Ctrl+S saves.");
    ImGui::SameLine();
    ImGui::Checkbox("field names too", &keys);
    ImGui::SetItemTooltip("Also the names of the fields and functions used (their hashes): changing one calls another command");
    auto in_text = [](const std::string &t, const std::string &tok, size_t from) {  // (the value's place in the text)
        auto word = [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_' || ch == '.'; };
        for (size_t at = t.find(tok, from); at != std::string::npos; at = t.find(tok, at + 1))
            if (tok[0] == '"' || ((at == 0 || (!word(t[at - 1]) && t[at - 1] != '-')) && (at + tok.size() >= t.size() || !word(t[at + tok.size()]))))
                return at;
        return std::string::npos;
    };
    struct Change { LuaKRef r; LuaConst now; };
    std::vector<Change> change;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4, 1));
    ImGui::BeginChild("##zavals", ImVec2(0, std::max(300.0f, ImGui::GetContentRegionAvail().y)), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGuiListClipper clip;
    clip.Begin((int)rows.size());
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
            const ZaScriptListing::Row &r = rows[(size_t)i];
            ImGui::PushID(i);
            ImGui::AlignTextToFramePadding();
            if (!r.st) {
                ImGui::TextColored(ImVec4(0.55f, 0.75f, 1, 1), "%*s%s", r.depth * 2, "", r.head.c_str());
                ImGui::PopID();
                continue;
            }
            std::string text = r.st->text.substr(0, r.st->text.find('\n'));
            ImGui::TextDisabled("%*s", r.depth * 2 + 1, "");
            size_t pos = 0;
            std::vector<size_t> after;  // (values not found in the text)
            auto field = [&](size_t k, const LuaConst &c) {
                ImGui::SameLine(0, 0);
                ImGui::PushID((int)k);
                LuaConst nv;
                if (c.kind == LuaConst::Bool) {
                    bool b = c.b;
                    if (ImGui::Checkbox("##b", &b)) nv = c, nv.b = b, change.push_back(Change{r.st->ks[k], nv});
                } else {
                    std::string cur = c.kind == LuaConst::Str ? c.s : lua54_const_text(c);
                    char b[256];
                    std::snprintf(b, sizeof b, "%s", cur.c_str());
                    ImGui::SetNextItemWidth(std::max(36.0f, ImGui::CalcTextSize(b).x + 14));
                    if (ImGui::InputText("##v", b, sizeof b, ImGuiInputTextFlags_EnterReturnsTrue) && cur != b) {
                        std::string e2;
                        if (za_parse_value(c, b, nv, e2)) change.push_back(Change{r.st->ks[k], nv});
                        else g_status = e2;
                    }
                    std::string file;
                    std::vector<size_t> lines;
                    if (c.kind == LuaConst::Str && c.s.rfind("msg_", 0) == 0 && za_line_ref(g, L, c.s, file, lines)) {  // (a line said: its text)
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", messages().text(file, lines[0]).c_str());
                        ImGui::SameLine(0, 2);
                        if (ImGui::SmallButton("new")) {  // (a line of its own: a new label in the same file, this value pointed at it)
                            std::string label = za_new_line(g, ev, file, lines);
                            if (!label.empty()) {
                                nv = c, nv.s = label, change.push_back(Change{r.st->ks[k], nv});
                                g_status = label + " added to " + file + " (a copy of the line): change its text with \"text\"";
                            }
                        }
                        ImGui::SetItemTooltip("A new line of its own for this, to change without changing the game's");
                        ImGui::SameLine(0, 2);
                        if (ImGui::SmallButton("text")) ImGui::OpenPopup("##msgtext");
                        ImGui::SetItemTooltip("Change what's said (the English text)");
                        if (ImGui::BeginPopup("##msgtext")) {
                            static char tb[2][2048];
                            if (ImGui::IsWindowAppearing())
                                for (size_t q = 0; q < lines.size() && q < 2; q++) std::snprintf(tb[q], sizeof tb[q], "%s", messages().text(file, lines[q]).c_str());
                            ImGui::TextDisabled("%s (English, %s): what's said", c.s.c_str(), file.c_str());
                            for (size_t q = 0; q < lines.size() && q < 2; q++) {
                                if (lines.size() == 2) ImGui::TextDisabled(q ? "to a male player" : "to a female player");
                                ImGui::PushID((int)q);
                                ImGui::InputTextMultiline("##t", tb[q], sizeof tb[q], ImVec2(520, 80));
                                ImGui::PopID();
                            }
                            if (ImGui::Button("Set")) {
                                for (size_t q = 0; q < lines.size() && q < 2; q++) messages().set(file, lines[q], tb[q]);
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                            ImGui::EndPopup();
                        }
                    }
                }
                ImGui::PopID();
            };
            for (size_t k = 0; k < r.st->ks.size(); k++) {
                LuaConst c;
                if ((r.st->ks[k].key && !keys) || !z.value(r.st->ks[k], c)) continue;
                std::string tok = r.st->ks[k].key ? "" : lua54_const_text(c);
                size_t at = tok.empty() ? std::string::npos : in_text(text, tok, pos);
                if (at == std::string::npos) { after.push_back(k); continue; }
                if (at > pos) ImGui::SameLine(0, 0), ImGui::TextUnformatted(text.c_str() + pos, text.c_str() + at);
                field(k, c);
                pos = at + tok.size();
            }
            if (pos < text.size()) ImGui::SameLine(0, 0), ImGui::TextUnformatted(text.c_str() + pos, text.c_str() + text.size());
            for (size_t k : after) {
                LuaConst c;
                z.value(r.st->ks[k], c);
                ImGui::SameLine(0, 0), ImGui::TextDisabled(r.st->ks[k].key ? "   name" : "   "), field(k, c);
            }
            ImGui::PopID();
        }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    for (const Change &c : change) change_script_value(ev, c.r, c.now);  // (after the rows: the listing is made again)
}

// a method's code applied: compiled in its place, undoably (its function before and after)
bool apply_script_code(const std::string &ev, const std::string &method, const std::string &code, std::string &err) {
    ZaLua &z = za_lua();
    int fn = z.method_fn(ev, method), serial = z.serial();
    if (fn < 0 || !z.function(fn)) { err = "no method " + method; return false; }
    Lua54Proto before = *z.function(fn);
    if (!z.set_method_code(ev, method, code, err)) return false;
    Lua54Proto after = *z.function(fn);
    g_script_gen++;
    auto put = [fn, serial](const Lua54Proto &p) {
        if (za_lua().serial() != serial) return;
        za_lua().restore_function(fn, p), g_script_gen++;
    };
    undo_stack().push({"code of " + ev + ":" + method, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
    return true;
}

// the event's methods as Lua to change: one at a time, Apply compiles it into event_ik (Lua 5.4); beside it the
// framework's functions the events call, to copy
void script_code_editor(Game &g, const std::string &ev) {
    ZaLua &z = za_lua();
    std::string err;
    if (!z.load(g, err)) { ImGui::TextDisabled("%s", err.c_str()); return; }
    static std::string of, buf, msg;
    static int mi = 0, gen = -1;
    static std::vector<std::string> ms;
    static std::vector<std::pair<std::string, int>> cmds;
    static char filter[64];
    static std::string copied;
    static double copied_at = 0;
    if (of != ev) ms = z.methods(ev), mi = 0, gen = -1, msg.clear();
    if (ms.empty()) { ImGui::TextDisabled("No script for this event in event_ik."); return; }
    if (mi >= (int)ms.size()) mi = 0;
    std::string key = ev + "|" + ms[(size_t)mi];
    if (of != key || gen != g_script_gen) buf = z.method_code(ev, ms[(size_t)mi]), of = key, gen = g_script_gen;
    if (cmds.empty()) cmds = z.commands();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    bool wide = avail.x >= 720;
    float line_h = ImGui::GetTextLineHeight(), reserve = ImGui::GetFrameHeightWithSpacing() * 2 + line_h * 3 + 12;
    float box_h = std::max(16 * line_h + 8, std::max(300.0f, avail.y) * (wide ? 1.0f : 0.6f) - reserve);
    ImGui::BeginChild("##zacodeL", ImVec2(wide ? avail.x * 0.62f : 0, wide ? box_h + reserve : box_h + reserve));
    ImGui::SetNextItemWidth(180);
    if (ImGui::BeginCombo("##zam", ms[(size_t)mi].c_str())) {
        for (size_t i = 0; i < ms.size(); i++) if (ImGui::Selectable(ms[i].c_str(), (int)i == mi)) mi = (int)i, msg.clear();
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("its body (self: the event)");
    ImGui::InputTextMultiline("##zacode", buf.data(), buf.capacity() + 1, ImVec2(-1, box_h), ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput,
                              [](ImGuiInputTextCallbackData *d) {
                                  if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
                                      auto *s2 = static_cast<std::string *>(d->UserData);
                                      s2->resize((size_t)d->BufTextLen);
                                      d->Buf = s2->data();
                                  }
                                  return 0;
                              }, &buf);
    if (ImGui::Button("Apply")) {
        std::string e2, code = buf;
        if (apply_script_code(ev, ms[(size_t)mi], code, e2)) msg.clear(), g_status = ms[(size_t)mi] + " of " + ev + " compiled (Ctrl+S saves event_ik.blua into the mod)";
        else msg = e2;
    }
    ImGui::SetItemTooltip("Compile it (Lua 5.4) into the event's bytecode in place of the game's (undoable)");
    ImGui::SameLine();
    if (ImGui::Button("Revert")) of.clear(), msg.clear();
    ImGui::SetItemTooltip("Back to the code as it is now in the script");
    if (!msg.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", msg.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("Names stand for the game's hashed ids (C.../S.../F...: not named yet - keep them as they are); rN are the method's "
                       "locals and the chunk's; Commands / Sound / Message the framework's classes. A misspelt command is refused.");
    ImGui::PopStyleColor();
    ImGui::EndChild();
    if (wide) ImGui::SameLine();
    ImGui::BeginChild("##zacodeR", ImVec2(0, box_h + reserve));
    ImGui::TextUnformatted("What the events call");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##zacf", "filter", filter, sizeof filter);
    ImGui::TextDisabled("Click one to copy it (calls across all events).");
    ImGui::BeginChild("##zacl", ImVec2(0, 0), ImGuiChildFlags_Borders);
    std::string want = filter;
    for (char &c : want) c = (char)std::tolower((unsigned char)c);
    int shown = 0;
    for (auto &[name, n] : cmds) {
        std::string low = name;
        for (char &c : low) c = (char)std::tolower((unsigned char)c);
        if (!want.empty() && low.find(want) == std::string::npos) continue;
        if (++shown > 400) break;
        if (ImGui::Selectable((name + "  (" + std::to_string(n) + ")").c_str(), copied == name)) ImGui::SetClipboardText((name + "(").c_str()), copied = name, copied_at = ImGui::GetTime();
        if (copied == name && ImGui::GetTime() - copied_at < 1.5) ImGui::SameLine(), ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "copied");
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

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

// a new event: a copy of ev under its own name (formats/za_lua new_event), undoable; its triggers copied too when trig,
// pointed at it. Selected
bool new_event_from(Game &g, const std::string &ev, const std::string &name, bool trig, std::string &err) {
    ZaLua &z = za_lua();
    if (!z.load(g, err)) return false;
    int serial = z.serial();
    auto before = std::make_shared<ZaLua::Snapshot>(z.snapshot());
    if (!z.new_event(ev, name, err)) return false;
    auto after = std::make_shared<ZaLua::Snapshot>(z.snapshot());
    g_script_gen++;
    auto put = [serial](const std::shared_ptr<ZaLua::Snapshot> &s) {
        if (za_lua().serial() != serial) return;
        za_lua().restore(*s), g_script_gen++;
    };
    undo_stack().push({"new event " + name, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
    int nt = 0;
    if (trig) {
        ZaEvents &ze = za_events();
        std::vector<std::pair<std::string, uint32_t>> ts;  // (pointers to triggers don't outlive a copy)
        for (const ZaTrigger *t : ze.triggers_running(ev)) ts.push_back({t->path, t->entry});
        for (auto &[path, entry] : ts) {
            const ZaTrigger *t = nullptr;
            for (const ZaTrigger &x : ze.triggers()) if (x.path == path && x.entry == entry) t = &x;
            if (!t) continue;
            Bytes tb = *ze.file_bytes(path);
            int k = ze.duplicate_trigger(*t, err);
            if (k < 0) continue;
            ZaTrigger &c = const_cast<ZaTrigger &>(ze.triggers()[(size_t)k]);
            for (ZaRule &r : c.rules)
                for (ZaCmd &cmd : r.cmds)
                    if (cmd.id == 22 && !cmd.params.empty() && cmd.params[0] == ev && !cmd.at_params.empty()) ze.set_string(c.path, cmd.at_params[0], cmd.params[0], name);
            file_step("a trigger for " + name, path, tb), nt++;
        }
    }
    g_za.group = group_of(name), g_za.sel = name;
    g_status = "Event " + name + " made from " + ev + (nt ? ", with " + std::to_string(nt) + " trigger(s) running it" : std::string()) +
               " - change it under Its script (Ctrl+S saves event_ik.blua and main.blua into the mod)";
    err.clear();
    return true;
}

LevelView *g_za_lv = nullptr;  // (the level view: Play in the level)

void event_details(ZaEvents &ze, const std::string &ev) {
    ImGui::SeparatorText(ev.c_str());
    if (g_za_lv) {
        LevelView &lv = *g_za_lv;
        if (ImGui::SmallButton(lv.playing() ? "Play it again" : "Play in the level")) {
            std::string err;
            if (!lv.is_open()) g_status = "Open the level the event happens in first (Open scene...): it plays there";
            else if (!lv.play_event(*g_game, ev, err)) g_status = "Can't play " + ev + ": " + err;
        }
        ImGui::SetItemTooltip("Runs the event's script (the game's own Lua 5.4) in the open level: characters placed and made, walking and\n"
                              "turning, the event camera, what's said, fades. Commands the editor can't show are counted in its bar. Nothing is saved.");
        ImGui::SameLine();
    }
    {
        static char nname[96];
        static bool ntrig = true;
        if (ImGui::SmallButton("New event from this one...")) std::snprintf(nname, sizeof nname, "%s_new", ev.c_str()), ImGui::OpenPopup("##zanewev");
        ImGui::SetItemTooltip("An event of its own: a copy of this one's script under a new name, which triggers can run - then change its code and values");
        if (ImGui::BeginPopup("##zanewev")) {
            ImGui::SetNextItemWidth(300);
            ImGui::InputText("name", nname, sizeof nname);
            ImGui::Checkbox("its triggers too (running the new event)", &ntrig);
            ImGui::SetItemTooltip("Copies of the triggers that start this event, starting the new one instead (then move them, or change what starts them)");
            if (ImGui::Button("Make it")) {
                std::string err;
                if (!new_event_from(*g_game, ev, nname, ntrig, err)) g_status = "Not made: " + err;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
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
    static int shown_gen = -1;
    if (std::getenv("LS_TEST_ZASCRIPT") || std::getenv("LS_TEST_ZAVALUE") || std::getenv("LS_TEST_ZACODE")) ImGui::SetNextItemOpen(true, ImGuiCond_Once);  // (tests: shown open)
    bool open = ImGui::CollapsingHeader("Its script (decompiled)");  // (event_ik.blua, Lua 5.4: read once - the first takes a moment)
    static int test_scroll = std::getenv("LS_TEST_ZAVALUE") || std::getenv("LS_TEST_ZACODE") ? 30 : 0;  // (tests: scrolled to it)
    if (open && test_scroll && test_scroll--) ImGui::SetScrollHereY(0);
    if (open && ImGui::BeginTabBar("##zast")) {
        if (ImGui::BeginTabItem("Read")) {
            if (shown_of != ev || shown_gen != g_script_gen) text = za_event_script(*g_game, ev), shown_of = ev, shown_gen = g_script_gen;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::TextWrapped("Lua 5.4 from the game's bytecode; names recovered from their hashes where possible (C... / S... / F...: not yet).");
            ImGui::PopStyleColor();
            ImGui::InputTextMultiline("##zascript", text.data(), text.size() + 1, ImVec2(-1, std::max(300.0f, ImGui::GetContentRegionAvail().y)), ImGuiInputTextFlags_ReadOnly);
            ImGui::EndTabItem();
        }
        static bool test_tab = std::getenv("LS_TEST_ZAVALUE") != nullptr, test_code = std::getenv("LS_TEST_ZACODE") != nullptr;
        if (ImGui::BeginTabItem("Edit values", nullptr, test_tab ? ImGuiTabItemFlags_SetSelected : 0)) {
            test_tab = false;
            script_value_editor(*g_game, ev);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Edit code", nullptr, test_code ? ImGuiTabItemFlags_SetSelected : 0)) {
            test_code = false;
            script_code_editor(*g_game, ev);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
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
    g_za_lv = &lv;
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
    static bool at_story = false;
    const StoryState *sp = lv.story_point(g);
    ImGui::BeginDisabled(!sp);
    ImGui::Checkbox("at the story point", &at_story);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(sp ? "Only the events that can start at the level view's story point (a trigger's rule that holds then runs them, or the phase does)"
                             : "Turn on Story point in the level view's toolbar first");
    if (!sp) at_story = false;
    ImGui::SameLine();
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
        std::set<std::string> live;  // (at the story point: the events a trigger's holding rule runs, or the phase does)
        if (at_story && sp) {
            for (const ZaTrigger &t : ze.triggers()) {
                int r = za_trigger_rule(t, *sp);
                if (r >= 0) for (const ZaCmd &c : t.rules[(size_t)r].cmds) if (c.id == 22 && !c.params.empty()) live.insert(c.params[0]);
            }
            for (const ZaPhase &p : ze.phases())
                if (!p.dlc && (int)p.number <= sp->phase) for (const ZaCmd &c : p.cmds) if (c.id == 22 && !c.params.empty() && (int)p.number == sp->phase) live.insert(c.params[0]);
        }
        for (const std::string &e : ze.events())
            if (group_of(e) == g_za.group && has_ci(e, g_za.filter) && (!at_story || live.count(e))) evs.push_back(e);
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

// (tests: LS_TEST_ZANEW="<event>|<new name>" - a new event made as the button does, its triggers too)
void za_events_test_new(Game &g) {
    const char *spec = std::getenv("LS_TEST_ZANEW");
    std::string s = spec ? spec : "", err;
    size_t bar = s.find('|');
    if (bar == std::string::npos) return;
    if (!za_events().load(g, err)) { std::printf("new event test: %s\n", err.c_str()); return; }
    bool ok = new_event_from(g, s.substr(0, bar), s.substr(bar + 1), true, err);
    std::printf("new event test: %s\n", ok ? g_status.c_str() : err.c_str());
}

// (tests: LS_TEST_ZACODE="<event>|<method>|<lua file>" - that code applied through Apply's path)
void za_events_test_code(Game &g) {
    const char *spec = std::getenv("LS_TEST_ZACODE");
    std::string s = spec ? spec : "";
    size_t p1 = s.find('|'), p2 = p1 == std::string::npos ? p1 : s.find('|', p1 + 1);
    if (p2 == std::string::npos) return;
    std::string ev = s.substr(0, p1), method = s.substr(p1 + 1, p2 - p1 - 1), err;
    Bytes b;
    if (!za_lua().load(g, err) || !read_file(s.substr(p2 + 1), b)) { std::printf("code test: %s\n", err.empty() ? "can't read the file" : err.c_str()); return; }
    za_events_select(ev);
    bool ok = apply_script_code(ev, method, std::string(b.begin(), b.end()), err);
    std::printf("code test: %s\n", ok ? "applied" : err.c_str());
}

void za_events_test_value(Game &g) {
    const char *spec = std::getenv("LS_TEST_ZAVALUE");
    static bool done = false;
    if (!spec || done) return;
    done = true;
    std::string s = spec, part[4];
    for (int k = 0, at = 0; k < 4; k++) {
        size_t bar = k < 3 ? s.find('|', (size_t)at) : std::string::npos;
        part[k] = s.substr((size_t)at, bar == std::string::npos ? std::string::npos : bar - (size_t)at);
        at = bar == std::string::npos ? (int)s.size() : (int)bar + 1;
    }
    ZaLua &z = za_lua();
    std::string err;
    if (!z.load(g, err)) { std::printf("test: %s\n", err.c_str()); return; }
    za_events_select(part[0]);
    std::vector<const LuaStmt *> sts;
    ZaScriptListing L = z.listing(part[0], true);
    for (const auto &r : L.rows()) if (r.st) sts.push_back(r.st);
    size_t si = (size_t)std::atol(part[1].c_str()), ki = (size_t)std::atol(part[2].c_str());
    LuaConst cur, nv;
    if (part[3].rfind("newline:", 0) == 0 && si < sts.size() && ki < sts[si]->ks.size() && z.value(sts[si]->ks[ki], cur)) {
        // (tests: "newline:<text>" - the label's "new" then its "text")
        std::string file;
        std::vector<size_t> lines;
        if (!za_line_ref(g, L, cur.s, file, lines)) { std::printf("test: no line %s\n", cur.s.c_str()); return; }
        std::string label = za_new_line(g, part[0], file, lines);
        if (label.empty()) { std::printf("test: no new line (%s)\n", file.c_str()); return; }
        MsgFile *mf = messages().get(g, file);
        for (size_t q = 0; q < lines.size(); q++) {
            size_t at = mf->lines.size() - lines.size() + q;
            messages().set(file, at, part[3].substr(8));
            std::printf("test: %s in %s, line %zu: %s\n", mf->lines[at].label.c_str(), file.c_str(), at, messages().text(file, at).c_str());
        }
        nv = cur, nv.s = label;
    } else if (si >= sts.size() || ki >= sts[si]->ks.size() || !z.value(sts[si]->ks[ki], cur) || !za_parse_value(cur, part[3], nv, err)) { std::printf("test: no such value %s\n", err.c_str()); return; }
    change_script_value(part[0], sts[si]->ks[ki], nv);
    if (std::getenv("LS_TEST_ZAVALUE_UNDO")) undo_stack().undo();  // (tests: undone - the chunk saved as the game's)
}

}  // namespace ls
