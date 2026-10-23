#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace ls {

std::string Settings::dir() {
#ifdef _WIN32
    const char *b = std::getenv("APPDATA");
    std::string d = std::string(b ? b : ".") + "/LegendsStudio";
#else
    const char *x = std::getenv("XDG_CONFIG_HOME"), *h = std::getenv("HOME");
    std::string d = x && *x ? std::string(x) + "/LegendsStudio" : std::string(h ? h : ".") + "/.config/LegendsStudio";
#endif
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return d;
}

bool Settings::load() {
    std::ifstream in(dir() + "/settings.ini");
    if (!in) return false;
    for (std::string line; std::getline(in, line);) {
        size_t eq = line.find(" = ");
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 3);
        if (k == "romfs_za") romfs_za = v;
        else if (k == "romfs_pla") romfs_pla = v;
        else if (k == "mods_za" || k == "mods_dir") mods_za = v;
        else if (k == "mods_pla") mods_pla = v;
        else if (k == "oodle_lib") oodle_lib = v;
        else if (k == "recomp_za") recomp_za = v;
        else if (k == "recomp_pla") recomp_pla = v;
        else if (k == "last_game") last_game = v;
    }
    return true;
}

bool Settings::save() const {
    std::ofstream out(dir() + "/settings.ini");
    out << "romfs_za = " << romfs_za << "\nromfs_pla = " << romfs_pla << "\nmods_za = " << mods_za << "\nmods_pla = " << mods_pla << "\noodle_lib = " << oodle_lib << "\nrecomp_za = " << recomp_za << "\nrecomp_pla = " << recomp_pla
        << "\nlast_game = " << last_game << "\n";
    return (bool)out;
}

}  // namespace ls
