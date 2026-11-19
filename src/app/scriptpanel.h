// The Scripts panel: a mod's Lua scripts (mods/<name>/lua/*.lua - Legends Lua; the recomps' docs/lua-api.md): the list,
// an editor, a new script from a template, the API at hand. The game runs them when Play starts it with the mod (the
// recomp loads Legends Lua for a mod that carries scripts) and runs a script again the moment it is saved here while
// the game runs (hot reload).
//   Z-A's Add > NPC is a script too: a NEW townsperson the game makes (Legends Lua's npc.spawn - a copy of a station NPC
// the game keeps, under a name of its own) listed in lua/studio_npcs.lua, which this panel reads back and rewrites. (A
// scene edit can't add one: a renamed spawner object never spawns, docs/za-events-research.md section 8.)
#pragma once
#include <array>
#include <string>
#include <vector>

#include "../vfs/game.h"
#include "levelview.h"

namespace ls {

struct StudioNpc {
    std::string name, model;  // (model: the NPC data it looks like - a station NPC's id, "" the nearest townsperson's)
    float pos[3] = {0, 0, 0};
    float yaw = 0;            // (degrees, 0 = facing +z)
    std::vector<std::array<float, 3>> route;  // (walked in a loop, a pause at each point; empty: it stands)
};

// lua_dir: the open mod's lua/ folder ("" none open)
void scripts_window(Game &g, LevelView &lv, const std::string &lua_dir);
// the Studio's townspeople (lua/studio_npcs.lua): read / written whole
bool studio_npcs_load(const std::string &lua_dir, std::vector<StudioNpc> &out);
bool studio_npcs_save(const std::string &lua_dir, const std::vector<StudioNpc> &v, std::string &err);
// Add > NPC (Z-A): one more, at `at`; its name (empty: not added - err says why)
std::string studio_npc_add(const std::string &lua_dir, const float at[3], float yaw, const std::string &model, std::string &err);
// the level view's markers for them (after a change: the panel calls it itself)
void studio_npcs_mark(LevelView &lv, const std::string &lua_dir);
const char *lua_api_reference();
void scripts_test(Game &g, LevelView &lv, const std::string &lua_dir);  // (tests: LS_TEST_SCRIPTS)

}  // namespace ls
