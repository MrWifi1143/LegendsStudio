// The Events panel's Z-A side: the story's phases, events and quests from the game's data (formats/za_events)
#pragma once
#include <string>

#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

void za_events_window(Game &g, LevelView &lv);  // (inside the Events window: its contents)
void za_events_select(const std::string &event);

}  // namespace ls
