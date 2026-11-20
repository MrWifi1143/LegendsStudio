// The Quest Builder (both games): a quest made from a form - a giver placed in the level, its lines, a list of steps
// from templates (talk to someone, go somewhere, find things, catch / show a species, bring items, a battle, night or
// day, a wait), rewards and what it needs first - saved into the open mod as a Lua quest the recomps' Legends Lua quest
// library runs (formats/questdef: lua/quests/<id>.lua + its .json source + the loader lua/quests.lua). The game keeps
// its progress per save, shows a tracker with the objective and a marker, and a journal (J).
//   Arceus: it can also be listed in the game's own request list (a quest_list entry made like the Quests panel's, its
// progress set by the quest as it goes).
#pragma once
#include <functional>
#include <string>

#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

// play: Play here at a spot (nullptr: Play)
void quest_builder_window(Game &g, LevelView &lv, const std::string &lua_dir, const std::function<void(const float *)> &play);
void quest_builder_open();  // (the window shown and brought forward)
// tests: LS_TEST_QUESTS="new <id>" (a quest from the example around the camera, saved), "load <id>", "step <kind>"
// (a step added at the camera), "save" - each logged, with the Lua written
void quest_builder_test(Game &g, LevelView &lv, const std::string &lua_dir);

}  // namespace ls
