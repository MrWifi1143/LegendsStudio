// The Quests panel (Arceus, formats/quests): the game's requests - their title, client, description and stages (each
// one's objective, outline, rewards, map marker) - and the triggers that start, move and complete them; a new
// request made from one, and wired to an NPC of the level (talk to start it, again for the next step, to complete it).
#pragma once
#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

void quests_window(Game &g, LevelView &lv);
void quests_test(Game &g, LevelView &lv);  // (tests: LS_TEST_QUEST)

}  // namespace ls
