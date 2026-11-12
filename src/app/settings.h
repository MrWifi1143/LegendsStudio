// The editor's settings (key = value lines in the user's config folder): game RomFS folders, mods folder, Oodle library.
#pragma once
#include <string>

namespace ls {

struct Settings {
    std::string romfs_za, romfs_pla;   // the user's extracted game files (romfs/)
    std::string mods_za, mods_pla;     // where mods are made: <mods>/<name>/romfs/... (each recomp's mods/ folder)
    std::string oodle_lib;             // optional: the user's own Oodle library
    std::string recomp_za, recomp_pla; // the recomps' folders: their game code decodes Oodle (runtime/oodle_server.c)
    std::string recomp_exe_za, recomp_exe_pla;  // the program, when it isn't in that folder (a Linux AppImage: the folder is its data)
    bool setup_done = false;           // the setup guide finished once (else it opens at start while nothing is set)
    bool loaded = false;               // (load() found a settings file)
    std::string last_game;             // "za" / "pla"
    float ui_scale = 1.0f;             // the interface's size (fonts and spacing)
    std::string theme = "dark";        // "dark" / "light" / "classic"
    bool show_home = true;             // the Home page at start
    static std::string dir();          // config folder
    bool load();
    bool save() const;
};

}  // namespace ls
