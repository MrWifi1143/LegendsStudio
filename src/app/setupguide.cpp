#include "setupguide.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../vfs/codec.h"
#include "../vfs/game.h"
#include "../vfs/installs.h"
#include "imgui.h"
#include "settings.h"
#include "ui.h"

namespace ls {

namespace fs = std::filesystem;

namespace {

const char *const kGitHub = "https://github.com/MrWifi1143/LZA-Recomp/releases";
const char *const kGitLab = "https://gitlab.com/mr.wifi1143/LZA-Recomp/-/releases";

struct GameSetup {
    RecompInstall inst;     // the recomp chosen (root "" none)
    std::string romfs;      // its game files, as the editor will read them
    int oodle = 0;          // 0 not checked, 1 checking, 2 OK, 3 failed
    std::string oodle_err;
    int gen = 0;            // (a check's answer for an older choice is dropped)
    bool skip = false;      // "I don't have this game"
    std::string nup;        // game files picked that are a .nup dump (the recomp sets those up: no RomFS to read yet)
};

std::mutex g_mu;  // (everything below: the scan and the checks answer from their threads)
bool g_open = false;
GameSetup g_gs[2];
std::vector<RecompInstall> g_found;
std::atomic<bool> g_scanning{false};
std::vector<std::string> g_extra;   // (folders the settings name: scanned too)
int g_pending_kind = 0;             // (dialogs: 1/2 recomp folder, 3/4 AppImage, 5/6 game files; game = (kind-1)%2)
std::string g_pending;

// A .nup (the open single-file container for an unencrypted dump: github.com/a55uka/nup) picked as the game files, or a
// folder holding one: the recomps set the game up from it (no prod.keys needed) - the editor reads what that writes.
std::string find_nup(const std::string &p) {
    auto is_nup = [](const fs::path &f) {
        std::string e = f.extension().string();
        for (char &c : e) c = (char)std::tolower((unsigned char)c);
        return e == ".nup";
    };
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) return is_nup(p) ? p : "";
    if (!fs::is_directory(p, ec)) return "";
    for (const fs::directory_entry &e : fs::directory_iterator(p, ec))
        if (e.is_regular_file(ec) && is_nup(e.path())) return e.path().string();
    return "";
}

bool is_appimage(const std::string &p) {
    return p.size() > 9 && (p.compare(p.size() - 9, 9, ".AppImage") == 0 || p.compare(p.size() - 9, 9, ".appimage") == 0);
}

void check_oodle(int gi) {  // (g_mu held)
    GameSetup &s = g_gs[gi];
    if (s.inst.root.empty() || s.inst.exe.empty() || s.romfs.empty()) { s.oodle = 0; return; }
    s.oodle = 1, s.oodle_err.clear();
    int gen = ++s.gen;
    std::string root = s.inst.root, exe = s.inst.exe;
    std::thread([gi, gen, root, exe] {
        std::string err;
        bool ok = oodle_server_probe(root, exe, err);
        std::lock_guard<std::mutex> l(g_mu);
        if (g_gs[gi].gen != gen) return;
        g_gs[gi].oodle = ok ? 2 : 3, g_gs[gi].oodle_err = err;
    }).detach();
}

void choose(int gi, const RecompInstall &r) {  // (g_mu held)
    g_gs[gi].inst = r;
    g_gs[gi].romfs = r.romfs;
    if (!r.romfs.empty()) g_gs[gi].nup.clear();  // (its game files set up - from that .nup, say)
    check_oodle(gi);
}

void scan() {  // (g_mu held)
    if (g_scanning.exchange(true)) return;
    std::vector<std::string> extra = g_extra;
    std::thread([extra] {
        std::vector<RecompInstall> found = find_recomp_installs(extra);
        std::lock_guard<std::mutex> l(g_mu);
        g_found = found;
        for (int gi = 0; gi < 2; gi++) {  // (nothing chosen yet: the first found with its game files set up, else any)
            if (!g_gs[gi].inst.root.empty()) continue;
            const RecompInstall *best = nullptr;
            for (const RecompInstall &r : g_found)
                if (r.game == gi && (!best || (best->romfs.empty() && !r.romfs.empty()) || (best->exe.empty() && !r.exe.empty() && !r.romfs.empty()))) best = &r;
            if (best) choose(gi, *best);
        }
        g_scanning = false;
    }).detach();
}

void SDLCALL dialog_cb(void *kind, const char *const *list, int) {
    if (!list || !list[0]) return;
    std::lock_guard<std::mutex> l(g_mu);
    g_pending_kind = (int)(intptr_t)kind;
    g_pending = list[0];
}

void set_game_files(int gi, const std::string &p) {  // (g_mu held: a RomFS, the recomp's romfs.bin, or a .nup dump)
    std::error_code ec;
    std::string rf = resolve_romfs(p);
    // (a .nup picked itself isn't mounted as a RomFS image; a folder: a RomFS in it first)
    g_gs[gi].nup = fs::is_regular_file(p, ec) || romfs_game(rf) < 0 ? find_nup(p) : "";
    g_gs[gi].romfs = g_gs[gi].nup.empty() ? rf : "";
}

void apply_pending() {  // (g_mu held: a folder or file the user picked)
    if (!g_pending_kind) return;
    int k = g_pending_kind, gi = (k - 1) % 2;
    std::string p = g_pending;
    g_pending_kind = 0;
    GameSetup &s = g_gs[gi];
    if (k <= 2) {  // a recomp folder
        RecompInstall r = inspect_recomp(p);
        if (r.root.empty()) r.root = p, r.how = "not a recomp folder (no extracted/, no program)";
        if (r.game < 0) r.game = gi;
        choose(gi, r);
        g_extra.push_back(p);
    } else if (k <= 4) {  // an AppImage: its data folder (~/.local/share/<game>recomp) is the recomp's folder
        std::string root = s.inst.root.empty() || !s.inst.how.starts_with("Linux AppImage") ? appimage_data_dir(gi) : s.inst.root;
        std::error_code ec;
        fs::create_directories(root, ec);
        RecompInstall r = inspect_recomp(root, p);
        if (r.root.empty()) r.root = root;
        r.exe = p, r.how = "Linux AppImage", r.game = gi;
        choose(gi, r);
    } else {  // game files
        set_game_files(gi, p);
        check_oodle(gi);
    }
}

std::string shown(const std::string &p) {  // (the home folder as ~)
#ifdef _WIN32
    const char *h = std::getenv("USERPROFILE");
#else
    const char *h = std::getenv("HOME");
#endif
    std::string hs = h ? h : "";
    if (hs.size() > 1 && p.size() > hs.size() && p.compare(0, hs.size(), hs) == 0 && (p[hs.size()] == '/' || p[hs.size()] == '\\')) return "~" + p.substr(hs.size());
    return p;
}

void link_button(const char *label, const char *url) {
    if (ImGui::Button(label)) SDL_OpenURL(url);
    ui_tip(url);
}

void detail(const std::string &text) {
    ImGui::Indent(ImGui::GetTextLineHeight() + 8);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::Unindent(ImGui::GetTextLineHeight() + 8);
}

void game_section(int gi, SDL_Window *win) {
    GameSetup &s = g_gs[gi];
    const char *name = gi == 0 ? "Pokemon Legends: Z-A" : "Pokemon Legends: Arceus";
    ImGui::PushID(gi);
    ImGui::SeparatorText(name);
    ImGui::Checkbox("I don't have this game (skip it)", &s.skip);
    if (s.skip) { ImGui::PopID(); return; }
    // the recomp
    bool have = !s.inst.root.empty() && !s.inst.exe.empty();
    std::string line = have ? "Recomp: " + s.inst.how : s.inst.root.empty() ? "Recomp: not found" : "Recomp: " + s.inst.how;
    ui_check(have, line.c_str());
    detail(s.inst.root.empty() ? std::string("Download the ") + (gi == 0 ? "ZA" : "PLA") +
                                     " release (above), unzip it (Windows) or put the AppImage somewhere (Linux), then Scan again - or choose its folder."
                               : "Folder: " + shown(s.inst.root) + (s.inst.exe.empty() ? "\nNo program in it (build/lasrecomp, " + std::string(gi == 0 ? "ZARecomp" : "PLARecomp") + ".exe): choose the right folder, or the AppImage."
                                                                                 : "\nProgram: " + shown(s.inst.exe)));
    ImGui::Indent(ImGui::GetTextLineHeight() + 8);
    std::vector<const RecompInstall *> mine;
    for (const RecompInstall &r : g_found)
        if (r.game == gi || r.game < 0) mine.push_back(&r);
    if (!mine.empty()) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 26);
        std::string prev = s.inst.root.empty() ? "(pick one found)" : shown(s.inst.root);
        if (ImGui::BeginCombo("##found", prev.c_str())) {
            for (const RecompInstall *r : mine) {
                std::string lab = shown(r->root) + "  -  " + r->how + (r->romfs.empty() ? ", game not set up yet" : "");
                if (ImGui::Selectable(lab.c_str(), r->root == s.inst.root)) choose(gi, *r);
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%zu found", mine.size());
    }
    if (ImGui::Button("Choose its folder...")) SDL_ShowOpenFolderDialog(dialog_cb, (void *)(intptr_t)(1 + gi), win, s.inst.root.empty() ? nullptr : s.inst.root.c_str(), false);
    ui_tip("The folder you unzipped (with the .exe), a Linux release folder, or a source checkout (build/lasrecomp)");
#ifndef _WIN32
    ImGui::SameLine();
    if (ImGui::Button("Choose the AppImage...")) {
        static const SDL_DialogFileFilter flt[] = {{"AppImage", "AppImage;appimage"}, {"All files", "*"}};
        SDL_ShowOpenFileDialog(dialog_cb, (void *)(intptr_t)(3 + gi), win, flt, 2, nullptr, false);
    }
    ui_tip("The LZA-Recomp-*.AppImage: its game files and saves are in ~/.local/share/zarecomp or plarecomp");
#endif
    ImGui::Unindent(ImGui::GetTextLineHeight() + 8);
    // its game files
    int rg = romfs_game(s.romfs);
    bool files_ok = rg == gi;
    std::string fl = !s.nup.empty() ? "Game files: a .nup dump - the recomp sets it up"
                     : s.romfs.empty() ? "Game files: not set up yet" : files_ok ? "Game files: found" : rg >= 0 ? "Game files: these are the other game's" : "Game files: not a Legends RomFS";
    ui_check(files_ok, fl.c_str());
    detail(!s.nup.empty() ? shown(s.nup) + "\nA good dump: the recomp reads it (no prod.keys needed). Start the recomp, pick the folder with this .nup "
                            "on its start screen (Game files), and it writes extracted/ in its folder for the editor. Then Scan again."
           : s.romfs.empty() ? "Start the recomp once and set the game up on its start screen from your own dump (it reads your .nsp / .xci "
                               "with your prod.keys, or a .nup without keys, and writes extracted/ in its folder). Then Scan again."
                             : shown(s.romfs) + (s.romfs.ends_with(".bin") ? "  (the recomp's RomFS image: read in place)" : ""));
    ImGui::Indent(ImGui::GetTextLineHeight() + 8);
    if (ImGui::Button("Choose game files...")) SDL_ShowOpenFolderDialog(dialog_cb, (void *)(intptr_t)(5 + gi), win, s.romfs.empty() ? nullptr : s.romfs.c_str(), false);
    ui_tip("A romfs folder you extracted yourself, or a folder with the recomp's romfs.bin (its extracted/); a folder with a .nup is recognised too");
    ImGui::Unindent(ImGui::GetTextLineHeight() + 8);
    // Oodle
    const char *ol = s.oodle == 2 ? "Oodle decoder: OK (the recomp decodes the game's compressed files for the editor)"
                     : s.oodle == 1 ? "Oodle decoder: checking..."
                     : s.oodle == 3 ? "Oodle decoder: failed"
                                    : "Oodle decoder: not checked (needs the recomp and its game files)";
    ui_check(s.oodle == 2, ol);
    if (s.oodle == 3) detail(s.oodle_err);
    if (s.oodle != 1 && !s.inst.root.empty() && !s.inst.exe.empty() && !s.romfs.empty()) {
        ImGui::Indent(ImGui::GetTextLineHeight() + 8);
        if (ImGui::Button("Check again")) check_oodle(gi);
        ImGui::Unindent(ImGui::GetTextLineHeight() + 8);
    }
    // mods
    std::string mods = s.inst.root.empty() ? "" : s.inst.root + "/mods";
    std::error_code ec;
    bool mods_there = !mods.empty() && fs::is_directory(mods, ec);
    ui_check(!mods.empty(), mods.empty() ? "Mods folder: needs the recomp" : ("Mods folder: " + shown(mods)).c_str());
    if (!mods.empty() && !mods_there) detail("(made when you press Finish: the recomp loads the mods in it)");
    ImGui::PopID();
}

}  // namespace

void setup_guide_open(const Settings &st) {
    std::lock_guard<std::mutex> l(g_mu);
    g_open = true;
    g_extra.clear();
    for (const std::string *x : {&st.recomp_za, &st.recomp_pla}) if (!x->empty()) g_extra.push_back(*x);
    const std::string *roots[2] = {&st.recomp_za, &st.recomp_pla}, *exes[2] = {&st.recomp_exe_za, &st.recomp_exe_pla},
                      *romfs[2] = {&st.romfs_za, &st.romfs_pla};
    for (int gi = 0; gi < 2; gi++) {
        g_gs[gi] = GameSetup();
        if (!roots[gi]->empty()) {
            RecompInstall r = inspect_recomp(*roots[gi], *exes[gi]);
            if (r.root.empty()) r.root = *roots[gi], r.how = "not a recomp folder";
            g_gs[gi].inst = r;
            if (romfs[gi]->empty()) g_gs[gi].romfs = r.romfs;
            else set_game_files(gi, *romfs[gi]);
            check_oodle(gi);
        } else if (!romfs[gi]->empty()) set_game_files(gi, *romfs[gi]);
    }
    scan();
}

bool setup_guide_shown() { return g_open; }

bool setup_guide_window(Settings &st, SDL_Window *win) {
    if (!g_open) return false;
    std::lock_guard<std::mutex> l(g_mu);
    apply_pending();
    bool finished = false;
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(vp->WorkSize.x - 40, ImGui::GetFontSize() * 52), std::min(vp->WorkSize.y - 40, ImGui::GetFontSize() * 50)), ImGuiCond_Appearing);
    static bool focus_was = false;  // (to the front when it opens; not every frame: its combo's list would close)
    if (!focus_was) ImGui::SetNextWindowFocus();
    focus_was = true;
    bool open = true;
    if (ImGui::Begin("Setup guide", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2;
        ImGui::BeginChild("##body", ImVec2(0, -footer));
        ImGui::TextColored(ui_accent(), "Welcome to Legends Studio");
        ImGui::TextWrapped("The editor works on the game files of the LZ&A recomps - PC ports of Pokemon Legends: Z-A and Arceus that "
                           "run from your own copy of the game. Here's what it needs; what's already on this computer is found for you.");
        ImGui::SeparatorText("What you need");
        ImGui::TextWrapped("1. The recomp for each game you want to mod (LZA-Recomp-ZA for Z-A, LZA-Recomp-PLA for Arceus): on Windows "
                           "the -windows zip, unzipped anywhere; on Linux the AppImage (or the tar folder).");
        ImGui::Indent();
        link_button("Releases on GitHub", kGitHub);
        ImGui::SameLine();
        link_button("Releases on GitLab", kGitLab);
        ImGui::Unindent();
        ImGui::TextWrapped("2. Your own dumps of the games, from your Switch: Z-A (the base game and the 2.0.2 update) and / or Arceus "
                           "(the base game and the 1.1.1 update), as .nsp or .xci with your console's prod.keys (Lockpick_RCM), or as one .nup "
                           "(base game, update and DLC in one unencrypted file: no keys needed). "
                           "Nothing from the games comes with the recomps or this editor.");
        ImGui::TextWrapped("3. Start each recomp once and set the game up on its start screen from those dumps. Then Scan again here.");
        ImGui::Spacing();
        if (g_scanning) ImGui::TextDisabled("Looking for the recomps on this computer...");
        else {
            if (ImGui::Button("Scan again")) {
                for (int gi = 0; gi < 2; gi++)  // (fresh answers for what's chosen too: its game files may be set up by now)
                    if (!g_gs[gi].inst.root.empty()) {
                        RecompInstall r = inspect_recomp(g_gs[gi].inst.root, g_gs[gi].inst.how.starts_with("Linux AppImage") ? g_gs[gi].inst.exe : "");
                        if (!r.root.empty()) choose(gi, r);
                    }
                scan();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%zu recomp folder%s found", g_found.size(), g_found.size() == 1 ? "" : "s");
        }
        for (int gi = 0; gi < 2; gi++) game_section(gi, win);
        ImGui::EndChild();
        ImGui::Separator();
        bool any = false;
        for (int gi = 0; gi < 2; gi++) any |= !g_gs[gi].skip && romfs_game(g_gs[gi].romfs) == gi;
        ImGui::BeginDisabled(!any);
        static int test_finish = std::getenv("LS_TEST_SETUP_FINISH") ? std::atoi(std::getenv("LS_TEST_SETUP_FINISH")) : -1;  // (tests: Finish after n frames)
        bool test_now = test_finish > 0 && --test_finish == 0;
        if (ImGui::Button("Finish") || (test_now && any)) {
            std::string *roots[2] = {&st.recomp_za, &st.recomp_pla}, *exes[2] = {&st.recomp_exe_za, &st.recomp_exe_pla},
                        *romfs[2] = {&st.romfs_za, &st.romfs_pla}, *mods[2] = {&st.mods_za, &st.mods_pla};
            for (int gi = 0; gi < 2; gi++) {
                const GameSetup &s = g_gs[gi];
                if (s.skip || s.inst.root.empty()) continue;
                *roots[gi] = s.inst.root;
                // (the program only when it isn't the folder's own: an AppImage)
                *exes[gi] = !s.inst.exe.empty() && recomp_program(s.inst.root) != s.inst.exe ? s.inst.exe : "";
                if (romfs_game(s.romfs) == gi) *romfs[gi] = s.romfs;
                std::error_code ec;
                fs::create_directories(s.inst.root + "/mods", ec);
                *mods[gi] = s.inst.root + "/mods";
                if (st.last_game.empty() && !romfs[gi]->empty()) st.last_game = gi == 0 ? "za" : "pla";
            }
            st.setup_done = true;
            st.save();
            finished = true;
            open = false;
        }
        ImGui::EndDisabled();
        if (!any) ui_tip("Needs one game's files at least");
        ImGui::SameLine();
        if (ImGui::Button("Later")) open = false;
        ImGui::SameLine();
        ImGui::TextDisabled("File > Setup guide opens this again.");
    }
    ImGui::End();
    if (!open) g_open = false, focus_was = false;
    return finished;
}

}  // namespace ls
