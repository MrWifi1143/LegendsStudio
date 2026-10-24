// The NPCs panel: the open level's NPCs (filter, click to go to one), and the selected one's details: who it is,
// its look (Z-A: any of the game's NPC looks), when it appears, and what it says - each line editable, in any of
// the game's languages, saved into the mod (Ctrl+S).
#pragma once
#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

void npc_window(Game &g, LevelView &lv);
// every line of a message file (.dat), editable (the Inspector's Text tab)
void message_editor(Game &g, const std::string &dat_path);

}  // namespace ls
