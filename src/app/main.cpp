// Legends Studio: an editor for the Pokemon Legends recomps (Arceus, Z-A). The window: a menu, then docked panels -
// Files (every file of the open game, searchable, the active mod's copies marked), Inspector (the selected file: hex,
// FlatBuffer tree, text), Log. Game files are only read; everything made goes into a mod folder (mods/<name>/romfs).
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../fb/inspect.h"
#include "../vfs/game.h"
#include "imgui.h"
#include "imgui_internal.h"  // (DockBuilder: the first start's layout)
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "settings.h"

namespace fs = std::filesystem;
using namespace ls;

namespace {

struct App {
    Settings set;
    std::unique_ptr<Game> game;
    std::vector<std::string> log;
    char filter[256] = "";
    std::vector<int> shown;  // files() indices passing the filter
    bool shown_dirty = true;
    int selected = -1;
    Bytes sel_data;
    std::string sel_err;
    fb::Node sel_tree;
    bool sel_is_fb = false;
    std::vector<std::string> mods;
    std::string pending_folder;  // (folder dialog results, from SDL's callback thread)
    int pending_kind = 0;        // 1 Z-A romfs, 2 Arceus romfs, 3 mods folder, 4 the Z-A recomp's folder
    SDL_Mutex *pending_lock = nullptr;
    bool show_settings = false, show_new_mod = false;
    char new_mod[128] = "";
    std::atomic<bool> busy{false};  // (a background job owns the game: the panels wait)
};

App g;

std::mutex g_log_lock;
void logf(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lk(g_log_lock);
    g.log.emplace_back(b);
    SDL_Log("%s", b);
}

std::string names_file(GameKind k) { return Settings::dir() + (k == GameKind::ZA ? "/names_za.txt" : "/names_pla.txt"); }

void scan_mods() {
    g.mods.clear();
    std::error_code ec;
    if (g.set.mods_dir.empty() || !fs::is_directory(g.set.mods_dir, ec)) return;
    for (auto &e : fs::directory_iterator(g.set.mods_dir, ec))
        if (e.is_directory(ec) && fs::is_directory(e.path() / "romfs", ec)) g.mods.push_back(e.path().filename().string());
    std::sort(g.mods.begin(), g.mods.end());
}

void open_game(GameKind k) {
    const std::string &root = k == GameKind::ZA ? g.set.romfs_za : g.set.romfs_pla;
    if (root.empty()) { logf("Set the %s RomFS folder first (File > Settings)", game_title(k)); g.show_settings = true; return; }
    auto ng = std::make_unique<Game>();
    std::string err;
    if (!ng->open(root, err)) { logf("Could not open %s: %s", root.c_str(), err.c_str()); return; }
    size_t learnt = ng->names().load_list(names_file(ng->kind()));
    ng->refresh_names();
    size_t named = 0;
    for (const FileRef &f : ng->files()) named += !f.path.empty();
    logf("Opened %s: %zu files, %zu named (%zu names remembered)", game_title(ng->kind()), ng->files().size(), named, learnt);
    g.game = std::move(ng);
    g.set.last_game = k == GameKind::ZA ? "za" : "pla";
    g.set.save();
    g.selected = -1;
    g.shown_dirty = true;
}

void select_file(int i) {
    g.selected = i;
    g.sel_data.clear();
    g.sel_err.clear();
    g.sel_tree = fb::Node{};
    g.sel_is_fb = false;
    if (!g.game || i < 0) return;
    const FileRef &f = g.game->files()[i];
    if (!g.game->read(f, g.sel_data, g.sel_err)) return;
    g.sel_tree = fb::inspect(g.sel_data.data(), g.sel_data.size());
    g.sel_is_fb = g.sel_tree.label == "root" && g.sel_tree.value.rfind("table", 0) == 0;
    // the file may name others: learn them
    size_t n = g.game->names().discover(g.sel_data.data(), g.sel_data.size(), [&](uint64_t h) { return g.game->has_hash(h); });
    if (n) {
        g.game->refresh_names();
        g.game->names().save(names_file(g.game->kind()));
        g.shown_dirty = true;
        logf("Learnt %zu file names from this file", n);
    }
}

// Every file read once for the paths it names (Tools > Discover names); runs on a thread, results applied after
void discover_all() {
    if (!g.game) return;
    Game *gm = g.game.get();
    size_t found = 0, read = 0, failed = 0;
    for (const FileRef &f : gm->files()) {
        Bytes b;
        std::string err;
        if (!gm->read(f, b, err)) { failed++; continue; }
        read++;
        found += gm->names().discover(b.data(), b.size(), [&](uint64_t h) { return gm->has_hash(h); });
    }
    gm->refresh_names();
    gm->names().save(names_file(gm->kind()));
    g.shown_dirty = true;
    logf("Name discovery: %zu files read, %zu unreadable, %zu new names", read, failed, found);
    g.busy = false;
}

void folder_cb(void *kind, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = (int)(intptr_t)kind;
    SDL_UnlockMutex(g.pending_lock);
}

void apply_pending_folder() {
    SDL_LockMutex(g.pending_lock);
    std::string f = g.pending_folder;
    int k = g.pending_kind;
    g.pending_folder.clear();
    g.pending_kind = 0;
    SDL_UnlockMutex(g.pending_lock);
    if (!k) return;
    if (k == 1) g.set.romfs_za = f;
    else if (k == 2) g.set.romfs_pla = f;
    else if (k == 3) g.set.mods_dir = f, scan_mods();
    else if (k == 4) {
        g.set.recomp_za = f;
        std::string err;
        if (oodle_server_start(f, err)) logf("Z-A recomp's Oodle decoder running (%s)", f.c_str());
        else logf("%s", err.c_str());
    }
    g.set.save();
}

void menu_bar(SDL_Window *win) {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open Legends: Z-A", nullptr, false, !g.busy)) open_game(GameKind::ZA);
        if (ImGui::MenuItem("Open Legends: Arceus", nullptr, false, !g.busy)) open_game(GameKind::Arceus);
        ImGui::Separator();
        if (ImGui::MenuItem("New mod...", nullptr, false, g.game != nullptr)) g.show_new_mod = true;
        if (ImGui::BeginMenu("Open mod", g.game != nullptr && !g.mods.empty())) {
            for (const std::string &m : g.mods)
                if (ImGui::MenuItem(m.c_str())) {
                    g.game->set_mod(g.set.mods_dir + "/" + m + "/romfs");
                    g.shown_dirty = true;
                    logf("Mod %s open", m.c_str());
                }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Settings...")) g.show_settings = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Tools", g.game != nullptr && !g.busy)) {
        if (ImGui::MenuItem("Discover file names", nullptr, false, !g.busy)) {
            g.busy = true;
            logf("Reading every file for the names they mention...");
            std::thread(discover_all).detach();
        }
        ImGui::EndMenu();
    }
    if (g.game) ImGui::TextDisabled("   %s%s%s", game_title(g.game->kind()), g.game->mod().empty() ? "" : "  -  mod: ", g.game->mod().c_str());
    ImGui::EndMainMenuBar();
    (void)win;
}

void settings_window(SDL_Window *win) {
    if (!g.show_settings) return;
    ImGui::SetNextWindowSize(ImVec2(640, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Settings", &g.show_settings)) {
        ImGui::TextWrapped("Point these at your own extracted game files (the romfs folder). The editor only reads them; "
                           "mods are written to the mods folder, which the recomps load (mods/<name>/romfs).");
        auto row = [&](const char *label, std::string &v, int kind) {
            ImGui::Text("%s", label);
            ImGui::SameLine(170);
            ImGui::TextDisabled("%s", v.empty() ? "(not set)" : v.c_str());
            ImGui::SameLine();
            ImGui::PushID(kind);
            if (ImGui::Button("Choose...")) SDL_ShowOpenFolderDialog(folder_cb, (void *)(intptr_t)kind, win, v.empty() ? nullptr : v.c_str(), false);
            ImGui::PopID();
        };
        row("Z-A romfs", g.set.romfs_za, 1);
        row("Arceus romfs", g.set.romfs_pla, 2);
        row("Mods folder", g.set.mods_dir, 3);
        ImGui::Separator();
        ImGui::TextWrapped("Oodle: most Z-A files are Oodle-compressed, and Oodle can't be shipped with the editor. Point it at "
                           "your Z-A recomp's folder (the one with extracted/ and build/): the recomp decodes them with your "
                           "own copy of the game. Or give it an Oodle library of your own.");
        row("Z-A recomp folder", g.set.recomp_za, 4);
        static char lib[512];
        if (!lib[0] && !g.set.oodle_lib.empty()) std::snprintf(lib, sizeof lib, "%s", g.set.oodle_lib.c_str());
        ImGui::InputText("Oodle library", lib, sizeof lib);
        ImGui::SameLine();
        if (ImGui::Button("Load")) {
            std::string err;
            if (oodle_load(lib, err)) { g.set.oodle_lib = lib; g.set.save(); logf("Oodle loaded from %s", lib); }
            else logf("%s", err.c_str());
        }
        ImGui::TextDisabled("Oodle: %s", oodle_available() ? "available" : "not loaded");
    }
    ImGui::End();
}

void new_mod_window() {
    if (!g.show_new_mod) return;
    if (ImGui::Begin("New mod", &g.show_new_mod, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (g.set.mods_dir.empty()) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "Set the mods folder first (File > Settings).");
        ImGui::InputText("Name", g.new_mod, sizeof g.new_mod);
        if (ImGui::Button("Create") && g.new_mod[0] && !g.set.mods_dir.empty()) {
            std::string d = g.set.mods_dir + "/" + g.new_mod + "/romfs";
            std::error_code ec;
            fs::create_directories(d, ec);
            if (ec) logf("Could not make %s", d.c_str());
            else {
                g.game->set_mod(d);
                scan_mods();
                g.shown_dirty = true;
                logf("Mod %s made: %s", g.new_mod, d.c_str());
                g.show_new_mod = false;
            }
        }
    }
    ImGui::End();
}

bool contains_ci(const std::string &h, const char *n) {
    if (!*n) return true;
    auto it = std::search(h.begin(), h.end(), n, n + std::strlen(n),
                          [](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); });
    return it != h.end();
}

void files_panel() {
    ImGui::Begin("Files");
    if (g.busy) { ImGui::TextDisabled("Working... (see Log)"); ImGui::End(); return; }
    if (!g.game) {
        ImGui::TextWrapped("File > Open a game. Set the folders of your extracted game files in File > Settings first.");
        ImGui::End();
        return;
    }
    if (ImGui::InputTextWithHint("##filter", "search paths or #hash", g.filter, sizeof g.filter)) g.shown_dirty = true;
    if (g.shown_dirty) {
        g.shown.clear();
        const auto &files = g.game->files();
        for (int i = 0; i < (int)files.size(); i++)
            if (contains_ci(g.game->display_name(files[i]), g.filter)) g.shown.push_back(i);
        g.shown_dirty = false;
    }
    ImGui::TextDisabled("%zu files", g.shown.size());
    ImGui::BeginChild("list");
    ImGuiListClipper clip;
    clip.Begin((int)g.shown.size());
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
            int i = g.shown[r];
            const FileRef &f = g.game->files()[i];
            std::string n = g.game->display_name(f);
            if (f.modded) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.5f, .9f, .5f, 1));
            if (ImGui::Selectable((n + "##" + std::to_string(i)).c_str(), g.selected == i)) select_file(i);
            if (f.modded) ImGui::PopStyleColor();
        }
    ImGui::EndChild();
    ImGui::End();
}

void tree(const fb::Node &n) {
    std::string label = n.label + (n.value.empty() ? "" : ":  " + n.value);
    if (n.kids.empty()) { ImGui::BulletText("%s", label.c_str()); return; }
    if (ImGui::TreeNode((void *)&n, "%s", label.c_str())) {
        for (const fb::Node &k : n.kids) tree(k);
        ImGui::TreePop();
    }
}

void inspector_panel() {
    ImGui::Begin("Inspector");
    if (g.busy) { ImGui::End(); return; }
    if (!g.game || g.selected < 0) { ImGui::TextDisabled("Select a file."); ImGui::End(); return; }
    const FileRef &f = g.game->files()[g.selected];
    ImGui::Text("%s", g.game->display_name(f).c_str());
    ImGui::TextDisabled("hash %s%s", hex64(f.hash).c_str(), f.modded ? "   (the mod's copy)" : "");
    if (!g.sel_err.empty()) { ImGui::TextColored(ImVec4(1, .5f, .4f, 1), "%s", g.sel_err.c_str()); ImGui::End(); return; }
    ImGui::TextDisabled("%zu bytes", g.sel_data.size());
    if (ImGui::BeginTabBar("views")) {
        if (g.sel_is_fb && ImGui::BeginTabItem("FlatBuffer")) {
            ImGui::BeginChild("fb");
            tree(g.sel_tree);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Hex")) {
            ImGui::BeginChild("hex");
            ImGuiListClipper clip;
            clip.Begin((int)((g.sel_data.size() + 15) / 16));
            while (clip.Step())
                for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
                    char line[128];
                    int o = std::snprintf(line, sizeof line, "%08x  ", r * 16);
                    for (int k = 0; k < 16; k++) {
                        size_t i = (size_t)r * 16 + k;
                        o += i < g.sel_data.size() ? std::snprintf(line + o, sizeof line - o, "%02x ", g.sel_data[i])
                                                   : std::snprintf(line + o, sizeof line - o, "   ");
                    }
                    o += std::snprintf(line + o, sizeof line - o, " ");
                    for (int k = 0; k < 16 && (size_t)r * 16 + k < g.sel_data.size(); k++) {
                        uint8_t c = g.sel_data[(size_t)r * 16 + k];
                        line[o++] = c >= 0x20 && c < 0x7f ? (char)c : '.';
                    }
                    line[o] = 0;
                    ImGui::TextUnformatted(line);
                }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void log_panel() {
    ImGui::Begin("Log");
    {
        std::lock_guard<std::mutex> lk(g_log_lock);
        for (const std::string &l : g.log) ImGui::TextWrapped("%s", l.c_str());
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    ImGui::End();
}

}  // namespace

int main(int, char **) {
    if (!SDL_Init(SDL_INIT_VIDEO)) { SDL_Log("SDL_Init: %s", SDL_GetError()); return 1; }
    g.pending_lock = SDL_CreateMutex();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_Window *win = SDL_CreateWindow("Legends Studio", 1600, 900, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!win) { SDL_Log("SDL_CreateWindow: %s", SDL_GetError()); return 1; }
    SDL_GLContext gl = SDL_GL_CreateContext(win);
    SDL_GL_MakeCurrent(win, gl);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    static std::string ini = Settings::dir() + "/layout.ini";
    io.IniFilename = ini.c_str();
    bool first_layout = !fs::exists(ini);
    ImGui::StyleColorsDark();
    ImGui_ImplSDL3_InitForOpenGL(win, gl);
    ImGui_ImplOpenGL3_Init("#version 330");

    g.set.load();
    if (!g.set.recomp_za.empty()) {
        std::string err;
        if (oodle_server_start(g.set.recomp_za, err)) logf("Z-A recomp's Oodle decoder running (%s)", g.set.recomp_za.c_str());
        else logf("%s", err.c_str());
    }
    if (!g.set.oodle_lib.empty()) {
        std::string err;
        if (oodle_load(g.set.oodle_lib, err)) logf("Oodle loaded from %s", g.set.oodle_lib.c_str());
    }
    scan_mods();
    logf("Legends Studio. Settings: %s", Settings::dir().c_str());
    if (g.set.last_game == "za" && !g.set.romfs_za.empty()) open_game(GameKind::ZA);
    else if (g.set.last_game == "pla" && !g.set.romfs_pla.empty()) open_game(GameKind::Arceus);

    for (bool run = true; run;) {
        for (SDL_Event e; SDL_PollEvent(&e);) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(win))) run = false;
        }
        apply_pending_folder();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGuiID dock = ImHashStr("LegendsStudioDock");
        if (first_layout) {  // (before the dockspace is submitted) Files left, Inspector right, Log along the bottom
            first_layout = false;
            ImGui::DockBuilderRemoveNode(dock);
            ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dock, ImGui::GetMainViewport()->WorkSize);
            ImGuiID bottom, right;
            ImGuiID top = ImGui::DockBuilderSplitNode(dock, ImGuiDir_Up, 0.78f, nullptr, &bottom);
            ImGuiID left = ImGui::DockBuilderSplitNode(top, ImGuiDir_Left, 0.38f, nullptr, &right);
            ImGui::DockBuilderDockWindow("Files", left);
            ImGui::DockBuilderDockWindow("Inspector", right);
            ImGui::DockBuilderDockWindow("Log", bottom);
            ImGui::DockBuilderFinish(dock);
        }
        ImGui::DockSpaceOverViewport(dock, ImGui::GetMainViewport());
        menu_bar(win);
        files_panel();
        inspector_panel();
        log_panel();
        settings_window(win);
        new_mod_window();
        ImGui::Render();
        int w, h;
        SDL_GetWindowSizeInPixels(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.08f, 0.08f, 0.09f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(win);
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
