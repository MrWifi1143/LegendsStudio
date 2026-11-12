// Finding the recomps on this computer (the setup guide, app/setupguide; CLI `setup`): their folders - a source
// checkout, a Windows or Linux release folder, the data folder of a Linux AppImage (~/.local/share/zarecomp ...) - the
// program that runs each, which game it is and where its game files are (extracted/romfs, or the romfs.bin image the
// recomps' own setup writes from the user's dump).
#pragma once
#include <string>
#include <vector>

namespace ls {

struct RecompInstall {
    std::string root;   // the folder with extracted/ (the game's files), save/ and mods/
    std::string exe;    // the program: build/lasrecomp, lasrecomp, ZARecomp.exe, an AppImage; "" none found
    std::string how;    // "source checkout", "Windows release", "Linux release", "Linux AppImage" ...
    int game = -1;      // 0 Z-A, 1 Arceus, -1 not known
    std::string romfs;  // the game files the editor reads (a folder or a romfs.bin image); "" not set up yet
};

// -1 not a Legends RomFS, else 0 Z-A / 1 Arceus (a folder, or a RomFS image file)
int romfs_game(const std::string &romfs);
// the program in a recomp folder ("" none)
std::string recomp_program(const std::string &root);
// a folder looked at as a recomp ("" root in the result when it isn't one); exe: an AppImage that runs it
RecompInstall inspect_recomp(const std::string &root, const std::string &exe = "");
// every recomp found: the usual places (home, Downloads, Desktop, Documents, Games, Applications, the editor's own
// folder and the one beside it, two levels down), the AppImages' data folders, and the extra folders given (settings)
std::vector<RecompInstall> find_recomp_installs(const std::vector<std::string> &extra);
// AppImages of the recomps in the usual places (name LZA-Recomp-ZA... / -PLA...): {path, game}
std::vector<std::pair<std::string, int>> find_recomp_appimages();
// the AppImage data folders (XDG_DATA_HOME or ~/.local/share)/zarecomp, plarecomp
std::string appimage_data_dir(int game);

}  // namespace ls
