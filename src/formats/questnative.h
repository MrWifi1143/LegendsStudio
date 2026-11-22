// Arceus: a Quest Builder quest as one of the game's own requests (Missions & Requests, the field HUD's tracker, the
// map and field guidance markers, the rewards box - not its banners, see below), written into the mod:
//  - a request entry (a copy of sub_001 under a free sub_9NN name; the same name again when the quest is saved anew)
//    with one stage per step: progress 1 (offered), 10, 20 ... 10 * steps, 10 * (steps + 1) when it is handed back
//    (turn_in), 255 done - each stage its own objective line and its own marker;
//  - its rewards box: the items as the game's item_add rewards (the game's quest_end gives them); the Pokemon and the
//    money (the library gives those) said after the description ("Also: Eevee (Lv. 5), 500 money.") - the box's text
//    rows crashed the game with a label of ours;
//  - its markers: a trigger zone without a trigger (pos_<area>_new_N) at each stage's place - the giver, the step's
//    character, the place to go, the first spot to search - which the game's guidance points at.
// The game's "Request N" / COMPLETE banners (AppCommand.CallMssnStart / CallMssnEnd, EventMssnNotify) are NOT used:
// called from field code they never closed and piled up; run inside an event of the mod's own (a copy of ev_sub001_0010
// whose Body only calls them, through the call_event action) they showed, but closing one with A crashed the game
// (guest 0x70015a6e68 reading 0, twice in three tries) and left the menus locked - 2026-11-22, testout/quests/
// pla-native2/banner-research. The library says "accepted" / "complete" in its own notices instead.
// The library (lib/quest.lua) moves it with the game's own trigger actions (quest_start TRUE: progress 10 and the game's
// guidance - its field tracker - on it; quest_progress_set; quest_end: 255 and the entry's item rewards given by the
// game) through AppCommand.ExecuteEventCommand.
#pragma once
#include <string>
#include <vector>

#include "../vfs/game.h"
#include "questdef.h"

namespace ls {

// q.native set to the entry's name ("sub_901"). Saves the request list, the messages and the zones into the game's mod
// folder.
bool quest_make_native(Game &g, QuestDef &q, std::string &err, std::string *report = nullptr);

// the stage values a quest's steps get (the library's progress: 10 * step) - [1, 10, 20, ..., (10 * (n + 1)), 255]
std::vector<unsigned> quest_native_values(const QuestDef &q);

// a step's objective as the library words it when the step has no text of its own
std::string quest_step_objective(const QuestDef &q, const QuestStep &s);

// text broken into lines of at most width characters (UTF-8 counted as characters) at spaces
std::string quest_wrap(const std::string &text, size_t width);

}  // namespace ls
