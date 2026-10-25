// The Events panel (Arceus, formats/events): the game's events in story order - the prologue on Prelude Beach,
// then each chapter - with where and when each starts, what it leads to (the next events, warps into other areas,
// doors), and its script, readable, with what everyone says. A zone clicked in the level view (its "Events" overlay)
// shows the events starting there.
#pragma once
#include <string>

#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

struct EventsAsk {             // (what the panel wants main to do this frame)
    std::string open_area;     // an area to open in the level editor
    bool look = false;         // then the camera on this point
    float at[3] = {0, 0, 0};
    std::string play;          // an event to play in the level (its area opened first when it isn't)
    std::string open_file;     // a file to select (the Inspector shows it: a cutscene's sequence)
};

void events_window(Game &g, LevelView &lv, EventsAsk &ask);
void events_select(const std::string &script);      // (another panel's link: show that event)
struct EvTrigger;
void events_trigger_editor(Game &g, EvTrigger &t);  // (a trigger's fields, editable: the NPC and Quests panels use it)
void events_show_phases(int i);                     // (the Story phases list, its i-th shown)
void events_test_edit(Game &g);                     // (tests: LS_TEST_EVEDIT)
void events_test_add(Game &g);                      // (tests: LS_TEST_EVADD)
void events_test_scriptedit(Game &g);
// a Delete button: true on its second click within a few seconds (key: what it deletes); the panels' deletes use it
bool delete_button(const std::string &key, const char *label, const char *tip);
bool events_delete_trigger(const EvTrigger &t, std::string &status);  // (out of its file, undoable; false: status says why)               // (tests: LS_TEST_SCRIPTEDIT="<script>|<method>|<lua file>": applied as Apply does)

}  // namespace ls
