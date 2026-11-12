// "Play" / "Play here": the game started from its recomp's folder (its data root: the player's own save) with a mod
// (LARECOMP_MOD, the recomp's settings left as they are), for "here" a spot to put the player once the level has
// loaded (LARECOMP_WARP: the recomp's runtime/hle/warp.c moves the player's character there), and for "here at a story
// point" the story to play at (LARECOMP_STORY: Arceus sets it at the map change into LARECOMP_WARP_AREA).
#pragma once
#include <string>

namespace ls {

// root: the recomp's folder; mod: a folder name under root/mods ("" none); at: a spot in the level or nullptr
// what a Play starts with: the mod, a spot (nullptr: where the save is), the area to go to first (Arceus: "ha_area01";
// "": the save's), the save folder to use (a copy of the player's: the game can't write over theirs; "": theirs), and
// the story point (Arceus's WPHA_STORY value / Z-A's story phase, the story slider's number; -1: the save's)
struct PlayOpts {
    std::string mod;
    const float *at = nullptr;
    std::string area, save_dir;
    int story = -1;
    std::string flags_file;  // (Arceus, with a story: the flags the story has set by then, a file of name=value lines)
    std::string exe;         // the recomp's program when it isn't in its folder (a Linux AppImage; the folder: its data)
};
// (LS_PLAY_DRY set: the command and its LARECOMP_* environment logged, nothing started, true - for tests)
bool play_recomp(const std::string &root, const PlayOpts &o, std::string &err);
// a fresh copy of the recomp's save in dir (made again each Play): false when there's no save to copy
bool play_save_copy(const std::string &root, const std::string &dir, std::string &err);
bool recomp_running(const std::string &root, const std::string &exe = "");  // (Linux: a game of that recomp running - not its Oodle decoder)

}  // namespace ls
