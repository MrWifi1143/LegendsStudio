// Quests made in the Quest Builder: a quest as data (its JSON source, <mod>/lua/quests/<id>.json) and the Lua the game
// runs for it (<mod>/lua/quests/<id>.lua: quest.define{...} - the recomps' Legends Lua quest library, lib/quest.lua,
// docs/lua-api.md "Quests"), plus the loader <mod>/lua/quests.lua that includes every one. The same in both games.
#pragma once
#include <array>
#include <string>
#include <vector>

namespace ls {

struct QuestNpc {            // (a character the quest makes - or, existing, one another script made: by its name)
    std::string name, model; // (model: Z-A a station NPC's id, Arceus a character id / placement name; "" the default look)
    std::array<float, 3> pos{0, 0, 0};
    float yaw = 0;
    bool existing = false;
    bool dressed = false;    // (Arceus: outfit "player" - walks best)
};

struct QuestStep {
    std::string kind = "talk";   // talk go collect catch show item battle time wait custom
    std::string text;            // (the objective shown; "" the library's own wording)
    std::string npc = "giver";   // (talk / show / item / battle: who - "giver" or a name in QuestDef::npcs)
    std::array<float, 3> pos{0, 0, 0};
    float radius = 5;            // (go: metres; collect: the pick-up distance)
    std::string place, what, one;// (go: the place's name; collect / catch / show / item / battle: what it is; collect: one of them)
    std::vector<std::array<float, 3>> spots;  // (collect)
    int species = 0, count = 1, item = 0;     // (catch / show; catch / item / collect)
    bool take = true;            // (item: taken from the bag)
    std::string encounter;       // (battle, Arceus: poke_event_encount id, "aipom01")
    std::string when = "night";  // (time, Z-A: "night" / "day")
    float seconds = 60;          // (wait)
    std::vector<std::string> lines, missing;  // (said when it is done / when the player lacks what's asked)
};

struct QuestReward { int id = 0, n = 1; std::string name; };
struct QuestPoke { int species = 0, level = 5; bool shiny = false; std::string name; };

struct QuestDef {
    std::string id, title, description;
    std::string area;            // (Arceus: the area the places are in - "ha_area01")
    QuestNpc giver;
    bool giver_existing = false;
    std::vector<QuestNpc> npcs;  // (the steps' own characters)
    std::vector<std::string> offer, accept, decline, progress, done, after, locked;
    std::vector<QuestStep> steps;
    std::vector<QuestReward> items;
    std::vector<QuestPoke> pokemon;
    int money = 0;
    int story = 0;               // (needs the story this far: Z-A SYS_WORK_PHASE, Arceus WPHA_STORY; 0 none)
    std::vector<std::string> after_quests;  // (needs these quests done)
    bool turn_in = true, auto_accept = false;
    std::string native;          // (Arceus: the game's request list entry it shows as, "sub_901"; "" none)
    bool native_events = false;  // (Arceus: its banner events ev_lzq_<native>_start / _end made - questnative.h)
    bool native_rewards = false; // (Arceus: every reward is the request's own - the game gives them at quest_end)
};

const std::vector<std::string> &quest_step_kinds();
const char *quest_step_help(const std::string &kind);
bool quest_from_json(const std::string &text, QuestDef &q, std::string &err);
std::string quest_to_json(const QuestDef &q);
std::string quest_to_lua(const QuestDef &q, bool za);   // (lua/quests/<id>.lua)
std::string quests_loader(const std::vector<std::string> &ids);  // (lua/quests.lua)
std::string quest_check(const QuestDef &q, bool za);    // ("" fine, else what's wrong: one line each)
// a mod's quests folder (<lua dir>/quests): read every .json / write one (its .lua and the loader too) / remove one
std::vector<std::string> quest_ids(const std::string &lua_dir);
bool quest_load(const std::string &lua_dir, const std::string &id, QuestDef &q, std::string &err);
bool quest_save(const std::string &lua_dir, const QuestDef &q, bool za, std::string &err);
bool quest_remove(const std::string &lua_dir, const std::string &id, std::string &err);
QuestDef quest_example(bool za, const float at[3], const std::string &area);  // (a small sample around a spot)

}  // namespace ls
