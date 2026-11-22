// Arceus: a Quest Builder quest as one of the game's own requests (Missions & Requests, the field HUD's tracker, the
// map and field guidance markers, the rewards box, the Request / COMPLETE banners), written into the mod:
//  - a request entry (a copy of sub_001 under a free sub_9NN name; the same name again when the quest is saved anew)
//    with one stage per step: progress 1 (offered), 10, 20 ... 10 * steps, 10 * (steps + 1) when it is handed back
//    (turn_in), 255 done - each stage its own objective line and its own marker;
//  - its rewards box: the items as the game's item_add rewards and the money as a money_add row (the game's quest_end
//    gives them); each Pokemon a preset of the mod's in bin/pokemon/data/poke_add.bin ("lzq_<name>_<i>": the library
//    runs the game's poke_add with it when the request is done); the box draws only items, so the Pokemon and the money
//    are said after the description ("Also: Eevee (Lv. 5), 500 money.") - a text row with a label of ours crashed it;
//  - its markers: a trigger zone without a trigger (pos_<area>_new_N) at each stage's place - the giver, the step's
//    character, the place to go, the first spot to search - which the game's guidance points at;
//  - two events, ev_lzq_<name>_start / _end (copies of ev_sub001_0010 / _0030): the game's "Request N" / COMPLETE banner
//    (CallMssnStart / CallMssnEnd - the event waits while it's up), then 60 frames, then quest_start TRUE / quest_end
//    TRUE. The wait matters: returning the frame the banner closed crashed the game (its text fetch, 0x70015a6e68);
//    called from field code instead of an event the banners never closed.
// The library (lib/quest.lua) runs the events with the call_event action and moves the steps with quest_progress_set
// (AppCommand.ExecuteEventCommand).
#pragma once
#include <string>
#include <vector>

#include "../vfs/game.h"
#include "questdef.h"

namespace ls {

// q.native set to the entry's name ("sub_901"), native_events / native_rewards when the events / every reward's native
// form were made. Saves the request list, the messages, the zones, the events and poke_add.bin into the game's mod folder.
bool quest_make_native(Game &g, QuestDef &q, std::string &err, std::string *report = nullptr);

// the stage values a quest's steps get (the library's progress: 10 * step) - [1, 10, 20, ..., (10 * (n + 1)), 255]
std::vector<unsigned> quest_native_values(const QuestDef &q);

// a step's objective as the library words it when the step has no text of its own
std::string quest_step_objective(const QuestDef &q, const QuestStep &s);

// text broken into lines of at most width characters (UTF-8 counted as characters) at spaces
std::string quest_wrap(const std::string &text, size_t width);

}  // namespace ls
