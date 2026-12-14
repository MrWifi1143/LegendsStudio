// Arceus new maps (interiors) as one call, and Arceus room files (the Room Builder's, mods/<mod>/rooms/<area>.json): the whole
// plainterior pipeline (a copy of the photo studio ha_area00_s09: model, collision, rows, placements, area, navmesh, doors), its
// options (tiles, fog / sky / env set values, moving parts, light beams, baked light), item spots in it and placements of any
// kind in the game's own areas (the open world).
#pragma once
#include <string>
#include <vector>

#include "../core/json.h"
#include "interior.h"
#include "navgen.h"
#include "pla_areas.h"

namespace ls {

class Game;

struct PlaMoverSpec { std::string file; float pos[3] = {0, 0, 0}; MoverMotion mm; };
struct PlaInteriorSpec {
    std::string area, model, collision = "-";   // (collision "-": the model's triangles)
    float in[4] = {0, 0, 0, 0};                  // the way in: standing in `outside` at x y z facing yaw
    std::string outside = "ha_area00", place, tag;  // (tag: the model's; "" = the area name without "ha_")
    float exit[3] = {0, 0, 0};                   // the way out, in the model's frame (you come out facing +x)
    std::vector<PlaMoverSpec> movers;
    std::vector<LightPut> lputs, wmuls, tsets;   // (area.trlgt values, weather table multipliers, time table values)
    bool own_env = false;
    // the env set its own is copied from: "" = the photo studio's (ha_area00_s09); an outdoor area's (ha_area00 Jubilife, ha_area01...)
    // gives its look (Jubilife's light, colours) - but the new area's light still doesn't follow the clock (checked in game)
    std::string env_from;
    float tiles = 0;
    std::string bake_file;                       // (a bake.json) or:
    Json bake;                                   // (the bake settings themselves: an object)
    bool navrect = false, ramps = true;
    NavAgent agent;
    std::string navobj;
    PlaBeam beam;
    Json skybox;                                 // (a sky of the area's own: the room file's "skybox", formats/skybox.h)
    std::string sky_dir;                         // (where its pictures' relative paths start)
};
// the room is moved so that its exit lands on the studio's way out: offset = (that spot) - exit (T, for placements inside it)
void pla_interior_offset(const PlaInteriorSpec &sp, float T[3]);
bool pla_interior_build(Game &g, const PlaInteriorSpec &sp, std::string &out_log, std::string &err);

// placements of one kind added to an area's file (plaplace / plaitem): item spots' items made item objects first (the game's,
// or with new_items one of its own and its registry row)
bool pla_place_build(Game &g, const std::string &area, std::vector<PlaPlaceSpec> specs, bool new_items, std::string &log, std::string &err);

// An Arceus room file built into the open mod (dir: the room file's folder - relative files are read from there):
// {"area": "ha_lzhall", "name": "Test Hall", "model": "hall.glb", "collision": "hall_col.glb",
//  "door": {"outside": "ha_area00", "pos": [x, y, z], "yaw": 178}, "exit": [x, y, z],
//  "tiles": 64, "fog": {"near": 4, "far": 45, "color": [r, g, b]}, "sky": [r, g, b], "env": true,
//  "time": {"Group/Param": [v...]}, "light": {...}, "weather": {...},
//  "movers": [{"model": "fan.glb", "pos": [x, y, z], "axis": "x", "speed": 45}],
//  "beam": {"color": [r, g, b], "glow": 3, "opacity": 0.3}, "bake": {...the room file's bake settings, "ao_floor", "into"},
//  "navmesh": "auto" | "rect", "ramps": true,
//  "items": [{"item": 1613, "pos": [x, y, z], "yaw": 0}],           (item spots in the room - its frame)
//  "placements": [{"area": "ha_area01", "kind": "landmark_item", "copy_of": "#0", "from": "", "pos": [x, y, z], "yaw": 0,
//                  "item": 0}],                                      (the game's own areas - their frame)
//  "new_items": false}
bool pla_room_build(Game &g, const Json &room, const std::string &dir, std::string &log, std::string &err);

}  // namespace ls
