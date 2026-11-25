#include "scriptpanel.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "ui.h"

namespace ls {

namespace fs = std::filesystem;

static bool read_text(const std::string &p, std::string &out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream s;
    s << f.rdbuf();
    out = s.str();
    return true;
}
static bool write_text(const std::string &p, const std::string &t, std::string &err) {
    std::error_code ec;
    fs::create_directories(fs::path(p).parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) { err = "can't write " + p; return false; }
    f << t;
    if (!f) { err = "can't write " + p; return false; }
    return true;
}

// ---- the Studio's townspeople: lua/studio_npcs.lua. One line per character between the markers, in a shape this reads
// back (name, model, pos, yaw, route); the rest of the file is the Studio's and is written anew each time.
static const char *k_npcs_file = "studio_npcs.lua";
static const char *k_begin = "-- @studio-npcs begin", *k_end = "-- @studio-npcs end";

static std::string lua_str(const std::string &s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (c == '\n') { o += "\\n"; continue; }
        o += c;
    }
    return o + "\"";
}
static bool parse_str(const std::string &l, const char *key, std::string &out) {
    size_t k = l.find(std::string(key) + " = \"");
    if (k == std::string::npos) return false;
    size_t i = k + std::strlen(key) + 4;
    out.clear();
    for (; i < l.size() && l[i] != '"'; i++) {
        if (l[i] == '\\' && i + 1 < l.size()) { i++; out += l[i] == 'n' ? '\n' : l[i]; continue; }
        out += l[i];
    }
    return true;
}
static bool parse_vec(const char *p, float v[3]) { return std::sscanf(p, " {%f , %f , %f }", &v[0], &v[1], &v[2]) == 3 || std::sscanf(p, "{%f, %f, %f}", &v[0], &v[1], &v[2]) == 3; }

bool studio_npcs_load(const std::string &lua_dir, std::vector<StudioNpc> &out) {
    out.clear();
    std::string t;
    if (lua_dir.empty() || !read_text(lua_dir + "/" + k_npcs_file, t)) return false;
    std::istringstream in(t);
    std::string l;
    bool on = false;
    while (std::getline(in, l)) {
        if (l.find(k_begin) != std::string::npos) { on = true; continue; }
        if (l.find(k_end) != std::string::npos) break;
        if (!on || l.find("{name = ") == std::string::npos) continue;
        StudioNpc n;
        parse_str(l, "name", n.name);
        parse_str(l, "model", n.model);
        size_t p = l.find("pos = ");
        if (p == std::string::npos || !parse_vec(l.c_str() + p + 6, n.pos)) continue;
        size_t y = l.find("yaw = ");
        if (y != std::string::npos) n.yaw = std::strtof(l.c_str() + y + 6, nullptr);
        size_t r = l.find("route = {");
        if (r != std::string::npos)
            for (size_t q = l.find('{', r + 9); q != std::string::npos && l[q] == '{'; ) {
                std::array<float, 3> v{};
                if (std::sscanf(l.c_str() + q, "{%f, %f, %f}", &v[0], &v[1], &v[2]) != 3) break;
                n.route.push_back(v);
                size_t e = l.find('}', q);
                if (e == std::string::npos) break;
                q = l.find_first_not_of(", ", e + 1);
                if (q == std::string::npos) break;
            }
        out.push_back(std::move(n));
    }
    return true;
}

bool studio_npcs_save(const std::string &lua_dir, const std::vector<StudioNpc> &v, std::string &err) {
    if (lua_dir.empty()) { err = "open a mod first"; return false; }
    std::string t =
        "-- Townspeople added in Legends Studio (Add > NPC): new characters the game makes, near the player, through Legends\n"
        "-- Lua (docs/lua-api.md in the recomp). The Studio reads the list between the markers back - edit it in its Scripts\n"
        "-- panel, or here keeping one line per character. Everything else in this file is written anew by the Studio.\n"
        "local studio_npcs = {\n" + std::string(k_begin) + "\n";
    char b[256];
    for (const StudioNpc &n : v) {
        std::snprintf(b, sizeof b, "  {name = %s, model = %s, pos = {%.3f, %.3f, %.3f}, yaw = %.1f", lua_str(n.name).c_str(), lua_str(n.model).c_str(),
                      n.pos[0], n.pos[1], n.pos[2], n.yaw);
        t += b;
        if (!n.route.empty()) {
            t += ", route = {";
            for (size_t i = 0; i < n.route.size(); i++) {
                std::snprintf(b, sizeof b, "%s{%.3f, %.3f, %.3f}", i ? ", " : "", n.route[i][0], n.route[i][1], n.route[i][2]);
                t += b;
            }
            t += "}";
        }
        t += "},\n";
    }
    t += std::string(k_end) + "\n}\n\n"
         "for _, t in ipairs(studio_npcs) do\n"
         "  local n = npc.spawn(t)\n"
         "  if t.route and #t.route > 0 then n:walk_route(t.route, {loop = true, wait = 2}) end\n"
         "end\n";
    return write_text(lua_dir + "/" + k_npcs_file, t, err);
}

std::string studio_npc_add(const std::string &lua_dir, const float at[3], float yaw, const std::string &model, std::string &err) {
    if (lua_dir.empty()) { err = "open a mod first (the toolbar's Mod)"; return ""; }
    std::vector<StudioNpc> v;
    studio_npcs_load(lua_dir, v);
    StudioNpc n;
    for (int k = (int)v.size() + 1;; k++) {  // (a name not taken)
        n.name = "Studio NPC " + std::to_string(k);
        if (std::none_of(v.begin(), v.end(), [&](const StudioNpc &o) { return o.name == n.name; })) break;
    }
    std::memcpy(n.pos, at, 12), n.yaw = yaw, n.model = model;
    v.push_back(n);
    if (!studio_npcs_save(lua_dir, v, err)) return "";
    return n.name;
}

void studio_npcs_mark(LevelView &lv, const std::string &lua_dir) {
    std::vector<StudioNpc> v;
    studio_npcs_load(lua_dir, v);
    std::vector<LevelView::Mark> m;
    for (const StudioNpc &n : v) {
        LevelView::Mark k;
        std::memcpy(k.p, n.pos, 12);
        k.text = n.name + " (Lua NPC)";
        k.route = n.route;
        m.push_back(std::move(k));
    }
    lv.set_marks(std::move(m));
}

// ---- the API at hand (the full page: docs/lua-api.md in the recomp's folder)
const char *lua_api_reference() {
    return
        "Scripts: mods/<mod>/lua/*.lua, run in name order as the game starts; saving one runs them all again in the running game.\n"
        "Each mod has its own globals. Errors go to the game's log ([lua] lines) and never stop the game.\n"
        "\n"
        "CHARACTERS\n"
        "  local n = npc.spawn{pos = {x, y, z}, yaw = 90, name = \"Bob\", model = \"...\", outfit = \"player\"}\n"
        "      made by the game when the player is near its spot (and again after a trip away)\n"
        "      model - Z-A: a station NPC's id (npc_A04_z02_02_0002) or nothing (the nearest townsperson's look)\n"
        "              Arceus: a character id (tr0036_00_senpai_m), a placement name of the area, or nothing\n"
        "      outfit - \"player\": dressed like the player. Arceus: also {[slot] = \"p1_hdw0001_00_hunting_green\", ...} over it,\n"
        "               body = \"p1\"/\"p2\"; dressed ones walk like the player (routes loop). Z-A: \"player\" only\n"
        "  n:walk_to(pos [, run])   n:run_to(pos)   n:walk_route({p1, p2, ...}, {loop = true, wait = 2, start = 1})\n"
        "  n:pause() / n:resume() (a route)   n:stop()   n:set_pos(pos [, yaw])   n:face(yaw or pos)   n:face_player()   n:remove()\n"
        "  n:pos()  n:yaw()  n:state() -> waiting / coming / up / walking / removed   n:dist() (to the player)\n"
        "  n:say(text [, sec]): a speech bubble over its head   n.name   n.data (yours)   n.near_radius (metres, for \"near\")\n"
        "  n:anim(name, value)  n:trigger(name): its animation's parameters - Z-A sit_bool + sit_int 1/2 sits it,\n"
        "      false / 0 stands it up; Arceus set_squat_bool crouches\n"
        "  n:play_once(n): its once-action n (once_action_int + once_action_trigger) - a new motion put there with motionadd\n"
        "  Z-A: n:play_anim(n) (the game's animation numbers)   n:object() (its name for game.call's FObj_* commands)\n"
        "  Z-A walks: the game's own navigation (on the ground, around things)\n"
        "  npc.list()  npc.all()  npc.find(name)  npc.models() (what can be made here, as text)\n"
        "\n"
        "POKEMON\n"
        "  local p = pokemon.spawn{species = 25, pos = {x, y, z}, yaw = 0, form = 0, shiny = true}\n"
        "  p:pos()  p:state()  p:valid()  p:remove()   pokemon.all()   (Z-A: p.object, p:anim, p:play_once(n))\n"
        "\n"
        "ITEMS, TIME\n"
        "  item.give(id, n [, show])   Arceus Poke Ball 1710; Z-A show: the game's \"You obtained...\" window\n"
        "  game.set_time(hour)         the clock to that hour (Z-A: the city goes to night / day; Arceus: as a rest at camp, at once)\n"
        "\n"
        "THE GAME'S OWN SCRIPTS (Z-A: its Lua 5.4; Arceus: its Lua 5.3 - plain names, Bag, Global, ...)\n"
        "  game.call(\"Commands.FObj_Get_Pos\", \"Player\", function(r) ... end)   game.script(code, fn)\n"
        "  game.run(code): a coroutine (message windows, waits)   Commands.Name is hashed for you\n"
        "\n"
        "THE PLAYER\n"
        "  player.pos() -> vec   player.yaw() -> degrees   player.forward()   player.ahead(d)\n"
        "  player.teleport(x, y, z)   player.button(\"A\") -> held?\n"
        "\n"
        "EVENTS   on(event, fn) / on(event, filter, fn) -> id; off(id); emit(name, ...)\n"
        "  tick (dt)             every frame\n"
        "  area_loaded (area)    a part of the world finished loading: {id, name}\n"
        "  button (name)         a button pressed: A B X Y L R ZL ZR PLUS MINUS UP DOWN LEFT RIGHT LSTICK RSTICK\n"
        "  button_up (name)\n"
        "  talk (npc)            Arceus: the game's Talk prompt over your character, A on it (npc.spawn{talk = false}: none)\n"
        "                        Z-A: A pressed facing one of your characters, close by\n"
        "  near / far (npc, d)   the player came within / left n.near_radius (4 m)\n"
        "  npc_up / npc_gone (npc)   made in the world / gone with its area\n"
        "  npc_arrived (npc)     a walk_to ended (a route's end)\n"
        "  n:on(\"talk\", fn) ... the same for one character\n"
        "\n"
        "MORE\n"
        "  timer.after(sec, fn)  timer.every(sec, fn)  timer.cancel(id)\n"
        "  ui.notify(text [, sec])   ui.message(text) / ui.say(npc or name, text): Z-A the game's own window (A closes it)\n"
        "  ui.bubble(target, text [, sec [, {height = m}]]) -> id: a speech bubble over a character, a Pokemon, \"player\",\n"
        "    a Z-A object's name or a spot (follows it; 100 characters; the same target's replaced)   ui.bubble_hide(id or target)\n"
        "  cmd.add(name, fn, help): a console command (<game folder>/lua_cmd, a line \"name args\")\n"
        "  vec(x, y, z): + - * :len() :dist(b) :dist2d(b) :yaw_to(b) :ahead(yaw, d) :lerp(b, t)\n"
        "  include(\"lib/x.lua\")  log(...)  game.name (\"za\"/\"pla\")  game.dt  lua.stats()\n"
        "  game.work(name [, value]): a story value - Z-A SYS_WORK_PHASE, Arceus WPHA_STORY, \"flag:<name>\"\n"
        "  The raw layer (research): hook(addr, fn), mem.*, on_frame(fn) - see contrib/legendslua/README.md\n"
        "\n"
        "QUESTS (the Quest Builder writes these; lib/quest.lua is built into the plugin)\n"
        "  local quest = include(\"lib/quest.lua\")\n"
        "  quest.define{id, title, description, giver = {name, pos, yaw, model}, npcs = {...}, area (Arceus),\n"
        "               lines = {offer, accept, decline, progress, done, after, locked},\n"
        "               steps = {{kind = \"talk\" | \"go\" | \"collect\" | \"catch\" | \"show\" | \"item\" | \"battle\" | \"time\" | \"wait\" | \"custom\", ...}},\n"
        "               rewards = {items = {{id, n, name}}, pokemon = {{species, level}}, money}, requires = {story, quests}}\n"
        "  quest.state(id) -> none / active / ready / done   quest.start / advance / complete / reset / track(id)   quest.journal()\n"
        "  events quest_started / quest_step / quest_progress / quest_done   console: quests, quest start|next|done|reset <id>\n"
        "DRAWING (in hud.add(fn) / on(\"draw\", fn), each frame; pixels, y down)\n"
        "  draw.size()  draw.box() -> the game's 16:9 interface box  draw.scale() -> box height / 1080\n"
        "  draw.rect(x, y, w, h, color [, rounding])  rect_outline  line  circle  circle_outline  triangle  gradient\n"
        "  draw.text(text, x, y, {size, color, align, valign, wrap, shadow})  draw.text_size(text, size, wrap)\n"
        "  draw.image(image.load(\"images/x.png\"), x, y, w, h, {tint, uv, rounding})  draw.clip  draw.alpha  draw.to_screen(pos)\n"
        "  colours: 0xRRGGBBAA, {r, g, b, a}, \"white\"...  color(r, g, b, a)  color.hex(\"#ff8800\")\n"
        "MENUS  local w = gui.window{title = \"...\"}  w:button / checkbox / slider / choice / list / input / label / image\n"
        "  w:open() / close() / toggle() - a controller, mouse or keyboard; the game's input held while open\n"
        "INPUT  on(\"key\", \"M\", fn(e))  on(\"mouse\", \"left\", fn(e))  on(\"text\", fn)  input.mouse_pos()\n"
        "  input.text(title, text, max, fn(result)): the text dialog (on-screen keyboard with a controller)\n"
        "SOUND  local s = sound.load(\"sounds/x.ogg\")  s:play{volume, pitch, pos, range, loop} -> voice:stop()\n"
        "STORAGE  storage.get(k, default)  storage.set(k, v) (per save)  storage.global.*  files.read(path)\n";
}

static const struct { const char *name, *text; } k_templates[] = {
    {"Empty", "-- %s\n\nlog(\"%s loaded\")\n"},
    {"Walking townspeople",
     "-- %s: a few townspeople walking a loop near where the game is when it loads\n\n"
     "local made = false\n"
     "local function setup()\n"
     "  if made then return end\n"
     "  local p = player.pos()\n"
     "  if not p then return end  -- (no level yet: tried again in a second)\n"
     "  made = true\n"
     "  local loop = {p + vec(4, 0, 0), p + vec(4, 0, 4), p + vec(-4, 0, 4), p + vec(-4, 0, 0)}\n"
     "  for i = 1, 3 do\n"
     "    local n = npc.spawn{pos = loop[i], name = \"Walker \" .. i}\n"
     "    n:walk_route(loop, {loop = true, wait = 1})\n"
     "    n:on(\"talk\", function(n) n:say(\"Lovely day for a walk!\") end)\n"
     "  end\n"
     "end\n"
     "timer.every(1, setup)\n"},
    {"Talk + bubble", "-- %s\n\non(\"talk\", function(n)\n  n:face_player()\n  n:say(\"Hello, I'm \" .. n.name)\nend)\n"},
    {"Console command",
     "-- %s\n\ncmd.add(\"here\", function()\n  local p = player.pos()\n  ui.notify(p and tostring(p) or \"no player yet\")\nend, \"where the player is\")\n"},
};

// ---- the panel
namespace {
struct Panel {
    std::string dir;                   // (the lua/ folder shown)
    std::vector<std::string> files;
    int sel = -1;
    std::string text, saved;           // (the selected file's text; as last saved / read)
    char new_name[64] = "my_script";
    int new_tpl = 1;
    std::vector<StudioNpc> npcs;
    bool npcs_dirty = false;
    std::string status;
    double scanned = -1;
};
Panel &P() { static Panel p; return p; }

void rescan(Panel &p) {
    p.files.clear();
    std::error_code ec;
    if (!p.dir.empty() && fs::is_directory(p.dir, ec))
        for (const auto &e : fs::directory_iterator(p.dir, ec))
            if (e.is_regular_file(ec) && e.path().extension() == ".lua") p.files.push_back(e.path().filename().string());
    std::sort(p.files.begin(), p.files.end());
    studio_npcs_load(p.dir, p.npcs);
    p.npcs_dirty = false;
}
void open_file(Panel &p, int i) {
    p.sel = i;
    p.text.clear();
    if (i >= 0 && i < (int)p.files.size()) read_text(p.dir + "/" + p.files[i], p.text);
    p.saved = p.text;
}
int text_cb(ImGuiInputTextCallbackData *d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        std::string *s = (std::string *)d->UserData;
        s->resize((size_t)d->BufTextLen);
        d->Buf = s->data();
    }
    return 0;
}
bool save_file(Panel &p) {
    if (p.sel < 0 || p.sel >= (int)p.files.size()) return false;
    std::string err;
    if (!write_text(p.dir + "/" + p.files[p.sel], p.text, err)) { p.status = err; return false; }
    p.saved = p.text;
    p.status = "Saved " + p.files[p.sel] + " (a running game runs the mod's scripts again now)";
    if (p.files[p.sel] == k_npcs_file) studio_npcs_load(p.dir, p.npcs);
    return true;
}
}  // namespace

void scripts_window(Game &g, LevelView &lv, const std::string &lua_dir) {
    (void)g;
    Panel &p = P();
    if (p.dir != lua_dir) {
        p.dir = lua_dir, p.sel = -1, p.text.clear(), p.saved.clear();
        rescan(p);
        studio_npcs_mark(lv, lua_dir);
    }
    if (!ImGui::Begin("Scripts")) { ImGui::End(); return; }
    if (lua_dir.empty()) {
        ImGui::TextWrapped("Open a mod (the toolbar's Mod) to see and write its Lua scripts. They run in the game when Play starts it "
                           "with the mod: new characters, events, commands (docs/lua-api.md in the recomp's folder).");
        ImGui::End();
        return;
    }
    double now = ImGui::GetTime();
    if (now - p.scanned > 2.0) {  // (files made or removed outside: seen within 2 s)
        p.scanned = now;
        std::vector<std::string> was = p.files;
        std::string selname = p.sel >= 0 && p.sel < (int)p.files.size() ? p.files[p.sel] : "";
        rescan(p);
        if (was != p.files) {
            p.sel = -1;
            for (int i = 0; i < (int)p.files.size(); i++) if (p.files[i] == selname) p.sel = i;
            studio_npcs_mark(lv, lua_dir);
        }
    }
    if (ImGui::BeginTabBar("##scripts")) {
        if (ImGui::BeginTabItem("Scripts")) {
            ImGui::BeginChild("##files", ImVec2(200, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
            ImGui::TextDisabled("%s", lua_dir.c_str());
            for (int i = 0; i < (int)p.files.size(); i++)
                if (ImGui::Selectable(p.files[i].c_str(), p.sel == i)) {
                    if (p.text != p.saved) p.status = "Unsaved changes in " + p.files[p.sel] + " dropped";
                    open_file(p, i);
                }
            if (p.files.empty()) ImGui::TextDisabled("(no scripts yet)");
            ImGui::Separator();
            ImGui::TextDisabled("New script");
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##newname", p.new_name, sizeof p.new_name);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##tpl", k_templates[p.new_tpl].name)) {
                for (int i = 0; i < (int)(sizeof k_templates / sizeof *k_templates); i++)
                    if (ImGui::Selectable(k_templates[i].name, i == p.new_tpl)) p.new_tpl = i;
                ImGui::EndCombo();
            }
            if (ImGui::Button("Create")) {
                std::string n = p.new_name;
                if (n.size() < 4 || n.compare(n.size() - 4, 4, ".lua")) n += ".lua";
                std::error_code ec;
                std::string path = lua_dir + "/" + n, err;
                if (n.find_first_of("/\\") != std::string::npos) p.status = "a file name, no folders";
                else if (fs::exists(path, ec)) p.status = n + " exists already";
                else {
                    char b[4096];
                    std::snprintf(b, sizeof b, k_templates[p.new_tpl].text, n.c_str(), n.c_str());
                    if (write_text(path, b, err)) {
                        rescan(p);
                        for (int i = 0; i < (int)p.files.size(); i++) if (p.files[i] == n) open_file(p, i);
                        p.status = "Made " + n;
                    } else p.status = err;
                }
            }
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("##edit");
            if (p.sel >= 0 && p.sel < (int)p.files.size()) {
                bool dirty = p.text != p.saved;
                ImGui::Text("%s%s", p.files[p.sel].c_str(), dirty ? " *" : "");
                ImGui::SameLine();
                ImGui::BeginDisabled(!dirty);
                if (ImGui::Button("Save")) save_file(p);
                ImGui::SameLine();
                if (ImGui::Button("Revert")) p.text = p.saved;
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Delete")) ImGui::OpenPopup("##del");
                if (ImGui::BeginPopup("##del")) {
                    ImGui::Text("Delete %s?", p.files[p.sel].c_str());
                    if (ImGui::Button("Delete it")) {
                        std::error_code ec;
                        fs::remove(lua_dir + "/" + p.files[p.sel], ec);
                        p.status = "Deleted " + p.files[p.sel];
                        rescan(p), open_file(p, -1), studio_npcs_mark(lv, lua_dir);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndPopup();
                }
                if (p.sel >= 0) {
                    ImGui::PushFont(ui_mono_font());
                    ImGui::InputTextMultiline("##code", p.text.data(), p.text.capacity() + 1, ImVec2(-1, -1),
                                              ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackResize, text_cb, &p.text);
                    ImGui::PopFont();
                    if (ImGui::IsItemFocused() && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) save_file(p);
                }
            } else ImGui::TextDisabled("Pick a script, or make one (left).");
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Studio NPCs")) {
            ImGui::TextWrapped("New townspeople of this mod (Add > NPC in a Z-A level), in %s: made by the game near the player, "
                               "walking their route if they have one.", k_npcs_file);
            float *at = (float *)lv.camera_target();
            bool changed = false;
            int del = -1;
            for (size_t i = 0; i < p.npcs.size(); i++) {
                StudioNpc &n = p.npcs[i];
                ImGui::PushID((int)i);
                ImGui::SeparatorText(n.name.c_str());
                char nb[64];
                std::snprintf(nb, sizeof nb, "%s", n.name.c_str());
                if (ImGui::InputText("Name", nb, sizeof nb, ImGuiInputTextFlags_EnterReturnsTrue)) n.name = nb, changed = true;
                char mb[96];
                std::snprintf(mb, sizeof mb, "%s", n.model.c_str());
                if (ImGui::InputText("Model", mb, sizeof mb, ImGuiInputTextFlags_EnterReturnsTrue)) n.model = mb, changed = true;
                ImGui::SetItemTooltip("The station NPC it looks like (its id); empty: the nearest townsperson's look");
                if (ImGui::DragFloat3("Position", n.pos, 0.05f)) changed = true;
                if (ImGui::DragFloat("Facing", &n.yaw, 1.0f, -360, 360, "%.0f deg")) changed = true;
                ImGui::Text("Route: %zu point%s", n.route.size(), n.route.size() == 1 ? "" : "s");
                ImGui::SameLine();
                if (ImGui::SmallButton("+ where the camera looks")) {
                    if (n.route.empty()) n.route.push_back({n.pos[0], n.pos[1], n.pos[2]});
                    n.route.push_back({at[0], at[1], at[2]}), changed = true;
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(n.route.empty());
                if (ImGui::SmallButton("Clear route")) n.route.clear(), changed = true;
                ImGui::EndDisabled();
                if (ImGui::SmallButton("Look at it")) lv.focus_on(n.pos, 8);
                ImGui::SameLine();
                if (ImGui::SmallButton("Move here (camera)")) std::memcpy(n.pos, at, 12), changed = true;
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) del = (int)i;
                ImGui::PopID();
            }
            if (p.npcs.empty()) ImGui::TextDisabled("(none: Add > NPC in the Level window)");
            if (del >= 0) p.npcs.erase(p.npcs.begin() + del), changed = true;
            if (changed) p.npcs_dirty = true;
            if (p.npcs_dirty && !ImGui::IsAnyItemActive()) {  // (written once an edit is over)
                std::string err;
                if (studio_npcs_save(lua_dir, p.npcs, err)) {
                    p.status = std::string("Saved ") + k_npcs_file, p.npcs_dirty = false;
                    rescan(p);
                    for (int i = 0; i < (int)p.files.size(); i++) if (p.files[i] == k_npcs_file && p.sel == i) open_file(p, i);
                    studio_npcs_mark(lv, lua_dir);
                } else p.status = err;
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("API")) {
            ImGui::BeginChild("##api");
            ImGui::PushFont(ui_mono_font());
            ImGui::TextUnformatted(lua_api_reference());
            ImGui::PopFont();
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (!p.status.empty()) ImGui::TextDisabled("%s", p.status.c_str());
    ImGui::End();
}

// tests (LS_TEST_SCRIPTS="add x y z [model]" - one Studio NPC added; "route x y z [x y z...]" - the last one's walk route
// from its spot through those; "yaw d" - the last one's facing): the file read back and logged
void scripts_test(Game &g, LevelView &lv, const std::string &lua_dir) {
    (void)g;
    const char *t = std::getenv("LS_TEST_SCRIPTS");
    if (!t) return;
    float at[3], yaw;
    char model[96] = "";
    std::string err;
    std::vector<StudioNpc> v;
    if (std::sscanf(t, "add %f %f %f %95s", &at[0], &at[1], &at[2], model) >= 3) {
        std::string name = studio_npc_add(lua_dir, at, 0, model, err);
        std::printf("[scripts-test] added %s: %s\n", name.c_str(), err.c_str());
    } else if (!std::strncmp(t, "route", 5) && studio_npcs_load(lua_dir, v) && !v.empty()) {
        StudioNpc &n = v.back();
        n.route = {{n.pos[0], n.pos[1], n.pos[2]}};
        for (const char *q = t + 5; std::sscanf(q, "%f %f %f", &at[0], &at[1], &at[2]) == 3;) {
            n.route.push_back({at[0], at[1], at[2]});
            for (int k = 0; k < 3; k++) { while (*q == ' ') q++; while (*q && *q != ' ') q++; }
        }
        if (!studio_npcs_save(lua_dir, v, err)) std::printf("[scripts-test] %s\n", err.c_str());
    } else if (std::sscanf(t, "yaw %f", &yaw) == 1 && studio_npcs_load(lua_dir, v) && !v.empty()) {
        v.back().yaw = yaw;
        if (!studio_npcs_save(lua_dir, v, err)) std::printf("[scripts-test] %s\n", err.c_str());
    }
    studio_npcs_load(lua_dir, v);
    for (const StudioNpc &n : v) std::printf("[scripts-test] %s model %s at %.2f %.2f %.2f yaw %.0f route %zu\n", n.name.c_str(), n.model.c_str(), n.pos[0], n.pos[1], n.pos[2], n.yaw, n.route.size());
    studio_npcs_mark(lv, lua_dir);
}

}  // namespace ls
