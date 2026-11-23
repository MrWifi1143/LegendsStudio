// Interiors (Z-A): a new map's own model, made from an existing static field model and a glTF / GLB.
//   za_interior_model: the base's .trmdl / .trmsh / .trmbf / .trmtr copied beside it as "<name>_<tag>.<ext>" (a model folder of
//   its own is avoided: outfits found one hangs the load), the file's geometry imported over the copy (formats/importer.h:
//   a glTF material named as one of the base's materials goes to that material's part), and every material that got a
//   picture re-textured with files of its own: the PNG as its colour map, a flat normal map, plain roughness / metal /
//   emission / occlusion, and its baked light map turned off (EnableLightMap False: the light maps are texture arrays, and
//   the scene's own light then lights it) - the base's own textures are never written.
//   See docs/interiors.md for the rest of a new interior (the area scene, its doors, collision).
#pragma once
#include <string>
#include <array>
#include <utility>
#include <vector>

#include "../core/bytes.h"

namespace ls {
class Game;

struct InteriorModel {
    std::vector<std::pair<std::string, Bytes>> files;  // game path -> contents (all new files)
    std::string trmdl;                                  // the new model's path
    std::string log;
};
// (lightmap_level: unused - kept for a later white / baked light map of the model's own)
bool za_interior_model(Game &g, const std::string &base_trmdl, const std::string &glb, const std::string &tag,
                       InteriorModel &out, std::string &err, int lightmap_level = 255);

// A new interior's scenes (Z-A): world/ik_scene/field/area/<map>_/<map>_0.trscn - one object with the model, one per collision
// box, a sub scene with the way out (a map change door, as the game's own interiors have) - copied from the game's own
// (the template interior t1_i003's layout, a Lumiose door, a solid box of a Lumiose cafe table) with names, places and
// destinations set. The map itself is registered by sceneareaadd (field_scene_area_array).
struct InteriorDoor {
    std::string name;              // the door object ("mj_..."), unique in its map
    float pos[3] = {0, 0, 0}, yaw = 0;  // where it stands (the player comes out at its ExitPoint) and faces (degrees)
    std::string to_map, to_door;   // where it leads
    std::string open_cmd = "MJ_T1_1A_OPEN", close_cmd = "MJ_T1_1A_CLOSE";  // (world/exl/audio/bgm_command names)
    bool entrance = true;          // its tag InteractDoor#IsEntrance=1 (into a building) / 0 (the way out)
    float exit_point[3] = {0, 0, 2.0f};  // where the player is put coming through it (its own frame: +z in front)
};
struct InteriorProp {
    std::string model;               // any static .trmdl (field/model/...: the game's props, or one of the mod's own)
    float pos[3] = {0, 0, 0}, yaw = 0, scale = 1;  // (its own origin there; yaw in degrees)
    bool solid = false;              // a solid box around it (its bounds, turned by yaw)
};
struct InteriorSpec {
    std::string map;               // new area name ("t1_lzfg")
    std::string model;             // its .trmdl (za_interior_model)
    std::vector<std::array<float, 6>> boxes;  // solid boxes: min xyz, max xyz (metres, the map's frame)
    InteriorDoor exit;             // the way out
    bool half_extents = false;     // (the box component's size: false = full size, as the game reads it - checked in game)
    std::vector<std::string> extra_models;  // more models placed at the origin (the outdoor sky: field/model/env/sky/sky1/sky1.trmdl)
    std::vector<InteriorDoor> doors;         // more doors in the map (to other maps: room A <-> room B)
    std::vector<InteriorProp> props;         // models placed in the map
};
bool za_interior_scenes(Game &g, const InteriorSpec &s, std::vector<std::pair<std::string, Bytes>> &files, std::string &log, std::string &err);
// a door added to a map's door scene (a copy of one of its doors, `copy_of`): the scene's new bytes
bool za_add_door(Game &g, const std::string &scene_path, const std::string &copy_of, const InteriorDoor &d, Bytes &out, std::string &log,
                 std::string &err);

// A map's row (world/ik_data/field/area/field_scene_area/field_scene_area_array.bin), made or changed: a copy of `copy_of`'s row
// when the map has none yet (renamed, its scene path set), then each setting (key, value) - in words:
//   name=<text>         its place name (PLACENAME_<map> in every language's place_name.dat; shown on its doors and on arrival)
//   music=<bgm>         the row's bgm (A_T1_I001 ...; "none" = silence) - `interiorarea - list music` lists the game's
//   ambience=<sound>    soundEffect (A_T1_I003 ...)
//   weather=main|room|snowy|desert  the weather table: main = Lumiose's changing weather, room = none (indoors), snowy / desert
//   time=clock|interior|night|<env light>  the light: clock = the sun by the time of day (lightFile_p1 ""), interior = a
//                       building's constant light (env_interior_24h), night = Lumiose by night (env_t1_tower_bousou2, the last battle's), or any
//                       light/env/<name> set
//   light=<env light>   lightFile_p2: the room's own light on top of p1 ("" none)
//   outdoor=1|0         Town (areaType 2, field shadows, not a room) / Room (areaType 4, room shadows)
//   ride=1|0, balls=1|0, partner=1|0, safe=1|0   can ride / can throw balls / can send out the partner / a safe area
//   start=x,y,z,yaw     its default start (a map change without a door)
//   <areaInfo field>=<value>  any other field of the row as it is
// Writes the table (and the place names) into the mod.
bool za_area_settings(Game &g, const std::string &map, const std::string &copy_of, const std::vector<std::pair<std::string, std::string>> &kv,
                      std::string &log, std::string &err);
// the values the game's own rows use for a setting (music, ambience, time, light, weather): "value (rows...)" lines
std::vector<std::string> za_area_values(Game &g, const std::string &what, std::string &err);

// A whole room from one description (the Room Builder's file, docs/interiors.md "Room files"): its model (a glTF / GLB
// imported as interiormodel does, or a .trmdl the game or the mod has), its settings (za_area_settings), its scenes with
// collision boxes, props and doors (za_interior_scenes), the doors into it in other maps (za_add_door) and maps.ini - all
// into the mod. `dir`: where the file's relative paths start. log: what was made.
struct Json;
bool za_room_build(Game &g, const Json &room, const std::string &dir, std::string &log, std::string &err);

// The map a door scene belongs to ("world/ik_scene/field/area/<map>/sub_scene/..." -> "<map>"; "" when not such a path)
std::string za_door_map(const std::string &scene_path);
// A mod's maps.ini (mods/<mod>/maps.ini): "<map> = <outside map> x y z yaw" - where to stand outside the door into each of its
// maps (in front of door d, which stands in map `at`, facing away from it). The runtime keeps these, and puts a save made inside
// a map whose mod is gone there (ZARecomp runtime/savefix.c). The line for d.to_map replaced, others kept.
bool maps_ini_set(const std::string &path, const InteriorDoor &d, const std::string &at, std::string &err);

}  // namespace ls
