#include "installs.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>

#include "../core/bytes.h"

namespace ls {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string home() {
#ifdef _WIN32
    const char *h = std::getenv("USERPROFILE");
#else
    const char *h = std::getenv("HOME");
#endif
    return h ? h : "";
}

// the game a name speaks of: "ZARecomp", "LZA-Recomp-ZA", "zarecomp" -> 0; "PLARecomp", "-PLA", "plarecomp" -> 1
int game_by_name(const std::string &name) {
    std::string n = lower(name);
    if (n.find("plarecomp") != std::string::npos || n.find("-pla") != std::string::npos || n.find("_pla") != std::string::npos ||
        n.find("arceus") != std::string::npos)
        return 1;
    if (n.find("zarecomp") != std::string::npos || n.find("-za") != std::string::npos || n.find("_za") != std::string::npos ||
        n.find("legendsza") != std::string::npos)
        return 0;
    return -1;
}

bool is_dir(const fs::path &p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}
bool is_file(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

}  // namespace

int romfs_game(const std::string &romfs) {
    if (romfs.empty()) return -1;
    if (is_file(romfs)) {
        std::string err;
        if (!romfs_image_mount(romfs, err)) return -1;
        if (file_size(romfs + "/arc/data.trpfd") != ~0ull) return 0;
        return romfs_image_has_dir(romfs, "bin") ? 1 : -1;
    }
    if (is_file(fs::path(romfs) / "arc" / "data.trpfd")) return 0;
    if (is_dir(fs::path(romfs) / "bin")) return 1;
    return -1;
}

std::string recomp_program(const std::string &root) {
    for (const char *rel : {"/build/lasrecomp", "/lasrecomp", "/ZARecomp.exe", "/PLARecomp.exe", "/build/lasrecomp.exe", "/lasrecomp.exe"})
        if (is_file(root + rel)) return root + rel;
    return "";
}

std::string appimage_data_dir(int game) {
    const char *x = std::getenv("XDG_DATA_HOME");
    std::string base = x && *x ? std::string(x) : home() + "/.local/share";
    return base + (game == 0 ? "/zarecomp" : "/plarecomp");
}

RecompInstall inspect_recomp(const std::string &root_in, const std::string &exe) {
    RecompInstall r;
    std::string root = root_in;
    while (root.size() > 1 && (root.back() == '/' || root.back() == '\\')) root.pop_back();
    if (root.empty() || !is_dir(root)) return r;
    fs::path p(root);
    std::string prog = recomp_program(root);
    bool extracted = is_dir(p / "extracted" / "exefs") || is_dir(p / "extracted" / "romfs") || is_file(p / "extracted" / "romfs.bin");
    std::string data_za = appimage_data_dir(0), data_pla = appimage_data_dir(1);
    bool appdata = root == data_za || root == data_pla;
    if (prog.empty() && !extracted && !appdata && exe.empty()) return r;  // (not a recomp)
    r.root = root;
    r.exe = !exe.empty() ? exe : prog;
    for (const char *rel : {"/extracted/romfs", "/extracted/romfs.bin"}) {  // (a folder first: a checkout has both)
        int g = romfs_game(root + rel);
        if (g >= 0) { r.romfs = root + rel, r.game = g; break; }
    }
    if (r.game < 0) {
        if (is_file(p / "ZARecomp.exe") || is_file(p / "ZARecomp")) r.game = 0;
        else if (is_file(p / "PLARecomp.exe") || is_file(p / "PLARecomp")) r.game = 1;
        else if (root == data_za) r.game = 0;
        else if (root == data_pla) r.game = 1;
        else r.game = game_by_name(p.filename().string());
        if (r.game < 0 && !exe.empty()) r.game = game_by_name(fs::path(exe).filename().string());
    }
    if (!exe.empty() && lower(exe).find(".appimage") != std::string::npos) r.how = "Linux AppImage";
    else if (is_file(p / "Makefile") && is_dir(p / "runtime")) r.how = "source checkout";
    else if (prog.size() > 4 && lower(prog).compare(prog.size() - 4, 4, ".exe") == 0) r.how = "Windows release";
    else if (!prog.empty()) r.how = "Linux release";
    else if (appdata) r.how = "Linux AppImage data (the AppImage itself not found)";
    else r.how = "game files only (no program found)";
    return r;
}

// The editor's own folder (with a trailing /): the Linux release's launcher runs the binary through its bundled
// lib/ld-linux-x86-64.so.2 (SDL_GetBasePath would answer lib/) and says where it is in LEGENDS_STUDIO_DIR
static const char *own_dir() {
    static std::string d;
    if (const char *e = std::getenv("LEGENDS_STUDIO_DIR"); e && *e) return (d = std::string(e) + (e[std::strlen(e) - 1] == '/' ? "" : "/")).c_str();
    return SDL_GetBasePath();
}

std::vector<std::pair<std::string, int>> find_recomp_appimages() {
    std::vector<std::pair<std::string, int>> out;
    std::string h = home();
    std::vector<std::string> dirs{h, h + "/Applications", h + "/Downloads", h + "/Desktop", h + "/Games", h + "/AppImages", h + "/.local/bin", h + "/bin"};
    if (const char *b = own_dir()) dirs.push_back(fs::path(b).parent_path().parent_path().string());
    std::set<std::string> seen;
    for (const std::string &d : dirs) {
        std::error_code ec;
        if (d.empty() || !is_dir(d)) continue;
        for (auto &e : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
            std::string n = e.path().filename().string(), ln = lower(n);
            if (ln.size() < 9 || ln.compare(ln.size() - 9, 9, ".appimage") != 0 || ln.find("recomp") == std::string::npos) continue;
            int g = game_by_name(n);
            std::string full = e.path().string();
            if (g >= 0 && seen.insert(full).second) out.push_back({full, g});
        }
    }
    std::sort(out.begin(), out.end(), [](auto &a, auto &b) { return a.first > b.first; });  // (a newer version's name first)
    return out;
}

std::vector<RecompInstall> find_recomp_installs(const std::vector<std::string> &extra) {
    std::vector<RecompInstall> out;
    std::set<std::string> seen;
    auto add = [&](const RecompInstall &r) {
        if (r.root.empty()) return;
        std::error_code ec;
        std::string key = fs::weakly_canonical(r.root, ec).string();
        if (key.empty()) key = r.root;
        if (seen.insert(key).second) out.push_back(r);
    };
    for (const std::string &x : extra)
        if (!x.empty()) add(inspect_recomp(x));
    // the AppImages and their data folders
    auto imgs = find_recomp_appimages();
    for (int g = 0; g < 2; g++) {
        std::string d = appimage_data_dir(g), exe;
        for (auto &[path, ig] : imgs)
            if (ig == g) { exe = path; break; }
        if (is_dir(d)) add(inspect_recomp(d, exe));
    }
    // folders: two levels under the usual places
    std::string h = home();
    std::vector<std::string> bases{h, h + "/Downloads", h + "/Desktop", h + "/Documents", h + "/Games", h + "/Applications", h + "/Programs"};
#ifdef _WIN32
    for (const char *d : {"C:/Games", "D:/Games", "C:/Program Files", "D:/"}) bases.push_back(d);
#endif
    if (const char *b = own_dir()) {  // (the editor's own folder: releases unzipped side by side)
        fs::path me = fs::path(b).parent_path();
        bases.push_back(me.string());
        bases.push_back(me.parent_path().string());
    }
    std::set<std::string> looked;
    for (const std::string &b : bases) {
        if (b.empty() || !is_dir(b) || !looked.insert(b).second) continue;
        add(inspect_recomp(b));
        std::error_code ec;
        for (auto &e : fs::directory_iterator(b, fs::directory_options::skip_permission_denied, ec)) {
            std::string n = e.path().filename().string();
            if (n.empty() || n[0] == '.' || !e.is_directory(ec)) continue;
            RecompInstall r = inspect_recomp(e.path().string());
            if (!r.root.empty()) { add(r); continue; }
            std::error_code e2;
            int k = 0;
            for (auto &e3 : fs::directory_iterator(e.path(), fs::directory_options::skip_permission_denied, e2)) {
                if (++k > 400) break;  // (a big folder of something else)
                std::string n3 = e3.path().filename().string();
                if (n3.empty() || n3[0] == '.' || !e3.is_directory(e2)) continue;
                add(inspect_recomp(e3.path().string()));
            }
        }
    }
    return out;
}

}  // namespace ls
