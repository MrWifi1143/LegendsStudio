// The Events panel's Z-A side: the story's phases, events and quests from the game's data (formats/za_events)
#pragma once
#include <string>

#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

void za_events_window(Game &g, LevelView &lv);  // (inside the Events window: its contents)
void za_events_select(const std::string &event);
// tests: LS_TEST_ZAVALUE="<event>|<statement #>|<value #>|<value>" - a value of its script changed as the Edit values
// tab does (zalua <event> ks numbers them); LS_TEST_ZAVALUE_UNDO: then undone
void za_events_test_value(Game &g);
void za_events_test_code(Game &g);
void za_events_test_new(Game &g);   // (LS_TEST_ZANEW="<event>|<new name>": a new event made as the button does)  // (LS_TEST_ZACODE="<event>|<method>|<lua file>": that code applied as Apply does)

}  // namespace ls
