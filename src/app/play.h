// "Play" / "Play here": the game started from its recomp's folder (its data root: the player's own save) with a mod
// (LARECOMP_MOD, the recomp's settings left as they are), and for "here" a spot to put the player once the level has
// loaded (LARECOMP_WARP: the recomp's runtime/hle/warp.c moves the player's character there).
#pragma once
#include <string>

namespace ls {

// root: the recomp's folder; mod: a folder name under root/mods ("" none); at: a spot in the level or nullptr
bool play_recomp(const std::string &root, const std::string &mod, const float *at, std::string &err);
bool recomp_running(const std::string &root);  // (Linux: a game of that recomp running - not its Oodle decoder)

}  // namespace ls
