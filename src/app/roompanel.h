// The Room Builder window (Z-A; Legends: Arceus - formats/pla_room.h: a new area through a door, its fog / sky, tiles, moving parts,
// light beams, baked light, item spots, and placements in the game's own areas): a new map built from a model - its file (glTF / GLB / OBJ, FBX through Blender), the
// way out and the doors in (on the game's own door models), collision boxes, its place name / music / weather / light,
// props, people who talk, item balls, wild Pokemon, a navigation mesh and a minimap - kept as a room file
// (mods/<mod>/rooms/<map>.json, formats/interior.h za_room_build's format) and built into the mod. A picture of the room
// from above places things: pick what to move, click where it goes.
#pragma once
#include "../vfs/game.h"

namespace ls {

void rooms_window(Game &g, bool *open);
// (tests: LS_TEST_ROOM="<room.json to copy into the mod's rooms/>[|build][|select <section>]" - the window's own load,
// preview and build, its log on stderr)
void rooms_test(Game &g);

}  // namespace ls
