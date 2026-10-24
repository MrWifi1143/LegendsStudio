// The levels of a game with readable names, from the game's own text (place_name.dat), grouped - so a scene / area
// can be found by what it is, its path shown beside the name.
// Z-A: each area's root scene world/ik_scene/field/area/<area>_/<area>_0.trscn (Lumiose: its field_ scene, which brings
//   the NPC and Pokemon layers), the wild zones (<area>/sub_scene/<area>_zone/<zone>/<zone>_field_/..._0.trscn) and the
//   boss arenas (area/boss/ba_area_<species>_NN_/..._0.trscn). Names: the PLACENAME_ label that ends with the area's id
//   with its "t1_" prefix and trailing parts dropped in turn (t1_i012_1 -> base_i012 "Hotel Richissime"); t4_* / t5
//   are Hyperspace Lumiose; boss arenas by their Pokemon.
// Arceus: the areas with placement data (bin/field/param/placement/<area>/); ha_areaNN by PLACENAME_AREANN, a sub-area
//   by the parent's name and the most specific place its location triggers name (location/location.bin's
//   PLACENAME_AREANN_RNN labels).
#pragma once
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct Place {
    std::string open;   // what the level editor opens: Z-A a scene path, Arceus an area id
    std::string id;     // its short id ("t1_i004a", "ha_area01_s01")
    std::string name;   // "Restaurant Le Nah", "Obsidian Fieldlands - Oreburrow Tunnel"
    std::string group;  // "Lumiose City", "Interiors", "Wild Zones", "Hyperspace Lumiose", "Boss arenas", "Fieldlands"...
    int order = 9;      // (the groups' order: Z-A Lumiose first; Arceus by area number)
};

const std::vector<Place> &game_places(Game &g);  // (cached per game)
std::string place_name(Game &g, const std::string &scene_or_area);  // "" when not a listed level
void places_reset();  // (another game opened)

}  // namespace ls
