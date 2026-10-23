// The editor's settings (key = value lines in the user's config folder): game RomFS folders, mods folder, Oodle library.
#pragma once
#include <string>

namespace ls {

struct Settings {
    std::string romfs_za, romfs_pla;   // the user's extracted game files (romfs/)
    std::string mods_dir;              // where mods are made: <mods_dir>/<name>/romfs/... (the recomps' mods/ folder)
    std::string oodle_lib;             // optional: the user's own Oodle library
    std::string recomp_za;             // the Z-A recomp's folder: its game code decodes Oodle (runtime/oodle_server.c)
    std::string last_game;             // "za" / "pla"
    static std::string dir();          // config folder
    bool load();
    bool save() const;
};

}  // namespace ls
