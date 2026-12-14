// Interiors (Z-A): a new map's own model, made from an existing static field model and a glTF / GLB.
//   za_interior_model: the base's .trmdl / .trmsh / .trmbf / .trmtr copied beside it as "<name>_<tag>.<ext>" (a model folder of
//   its own is avoided: outfits found one hangs the load), the file's geometry imported over the copy (formats/importer.h:
//   a glTF material named as one of the base's materials goes to that material's part, any other gets a copy of a base
//   material and a part of its own - docs/interiors.md "Materials"; more than per_model of them: several models), and every
//   material that got a picture re-textured with files of its own (each texture named apart inside its BNTX: the game keeps
//   textures by that name): the PNG as its colour map, a flat normal map, plain roughness / metal / emission / occlusion,
//   and its baked light map turned off (EnableLightMap False: the light maps are texture arrays, and the scene's own light
//   then lights it) unless the light is baked - the base's own textures are never written.
//   See docs/interiors.md for the rest of a new interior (the area scene, its doors, collision).
#pragma once
#include "lightbake.h"
#include <set>
#include <string>
#include <array>
#include <map>
#include <utility>
#include <vector>

#include "../core/bytes.h"

namespace ls {
class Game;

struct InteriorModel {
    std::vector<std::pair<std::string, Bytes>> files;  // game path -> contents (all new files)
    std::string trmdl;                                  // the new model's path
    std::string log;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> pictures;
    std::vector<std::string> more_trmdl;                // (more models, when the file has more materials than one takes: placed with it)
    std::vector<std::pair<std::string, std::string>> groups;  // (InteriorTextures::group_by_mesh: each model made - its glTF mesh name, .trmdl)
    Bytes probe;  // (a bake's diffuse probe: probemain_diffuse.bntx for the room's light files)  // (a bake's: name -> PNG file bytes - the light map, previews)
};
struct ImportScene;
// a model file for a room: .glb / .gltf / .obj, or .fbx / .dae / .3ds / .blend through Blender (when installed)
bool load_fbx_or_import(const std::string &file, ImportScene &sc, std::string &err);
// bake: the room's light baked into a light map of its own (formats/lightbake.h) - the materials keep EnableLightMap with
// it (otherwise light maps are turned off); occluders: the props standing in the room (they cast shadows)
struct BakeSettings;
struct BakeOccluder;
// the room's pictures in the game: at most max_side pixels a side, halved further while all of them would pass budget_mb, BC7
// (our encoder) or RGBA8
struct InteriorTextures {
    uint32_t max_side = 1024;
    int budget_mb = 512;
    bool bc7 = true;
    // materials of the file that are copies of another model's material, as it is (its shader, values and textures - a game
    // water material): file material -> {that .trmtr, its material}
    std::map<std::string, std::pair<std::string, std::string>> foreign;
    std::map<std::string, std::vector<float>> params;  // (material values set on every material: float, int or vector of 4)
    // a model of its own per glTF mesh name (ImportPrim::mesh: a map's tiles, its props), named "<base>_<tag>_<mesh>" - each split
    // further when it has more than per_model materials. The pictures stay shared (one texture file per material).
    bool group_by_mesh = false;
    // (the models' folder: "" = beside the base. A folder outside field/model/ escapes the game's "Field" LOD setting
    // (^field/model/, 50 / 100 / 150 m - matched before a map's own), so the map's own LOD distances count; same depth as the base's)
    std::string out_dir;
    int distance_dither = -1;  // (EnableDistanceDither set on every material: 1 fades a model out by dithering near its culling distance)
    std::set<int> exact_images;  // (pictures kept at their size and left out of budget_mb: atlases, mapatlas.h - sized by their own share)
    std::map<std::string, int> ao_pic;  // (material -> picture for its AOMap - Arceus's baked light: pla_bake_room; else plain white)
    std::set<std::string> emissive_pic;  // (materials whose picture is their light, not their colour: EmissionColorMap; base colour black)
    std::map<std::string, int> emission_image;  // (material -> a second picture for its EmissionColorMap, its own picture staying its colour: a sky's night)
};
// Arceus light baking: the game's rooms have no light maps - their light and shadow is painted into each material's AO map, on the
// same UVs as its colour (room_area00_s09_01_ao.bntx). The room is baked (light_bake: the light map atlas as uv1), then becomes
// ONE material on that atlas: its colour picture the room's own pictures resampled into the atlas, its AO picture the baked light
// (the brightest 5% of lit texels = 1; ao_floor the darkest), every prim's uv0 the atlas's. tx gets the AO picture
// (InteriorTextures::ao_pic); the pictures go into sc.rig.images.
// (into_colour: the light multiplied into the colour picture as well - in game the AO map shades only the ambient part of the light,
// a wall facing away from the baked sun came out ~7% darker; real-time lights stay on top)
bool pla_bake_room(ImportScene &sc, const BakeSettings &s, InteriorTextures &tx, std::string &log, std::string &err, float ao_floor = 0.08f,
                   bool into_colour = false);
// A big map's triangles cut into square tiles (x, z) of `size` metres, each triangle by its centre: every prim split into one per tile,
// its mesh name "<mesh>_x<i>z<j>" (keep_mesh) or "t_x<i>z<j>" - za_interior_model's group_by_mesh then makes each tile a model of its own
// with tight bounds, which the game leaves out when it's off screen. Returns the number of tiles.
size_t split_tiles(ImportScene &sc, float size, bool keep_mesh);
bool za_interior_model(Game &g, const std::string &base_trmdl, const std::string &glb, const std::string &tag,
                       InteriorModel &out, std::string &err, const BakeSettings *bake = nullptr,
                       const std::vector<BakeOccluder> *occluders = nullptr, int per_model = 64,
                       const InteriorTextures &tex = InteriorTextures());
// (the same from a file already read: sc = nullptr - the base's own geometry, a renamed copy of the model)
bool za_interior_model(Game &g, const std::string &base_trmdl, ImportScene *sc, const std::string &tag, InteriorModel &out,
                       std::string &err, const BakeSettings *bake = nullptr, const std::vector<BakeOccluder> *occluders = nullptr,
                       int per_model = 64, const InteriorTextures &tex = InteriorTextures());

// Water (Z-A): a room's water surfaces as the game's own water - its Water shader materials (waves, reflections, refraction,
// depth fade, foam) on a model imported over a game water model (t1_blue_water: its vertex colours - foam in red, opacity in
// alpha), and the surface as a mesh collision on layer 2 with a water surface (attr_mizu_ike / attr_mizu_kawa), as the
// game's ponds and rivers have.
struct WaterKind {
    std::string trmtr, material;   // the game material copied
    std::string surface;           // its collision surface
    float uv_scale = 0.2f;         // (its planar UVs: per metre)
};
// a kind by name - Z-A: pond, lake, fountain, river, stream, sea, waterfall, shore, or any game Water material's name;
// Arceus: pond, lake, river, marsh, sea
bool water_kind(Game &g, const std::string &name, WaterKind &out, std::string &err);
bool za_water_kind(Game &g, const std::string &name, WaterKind &out, std::string &err);
struct Json;
struct WaterOptions {
    float uv_scale = 0;            // planar UVs per metre (0: the kind's own)
    float uv_angle = 0;            // their direction (degrees about y: a river's flow runs along v)
    float foam = 0.08f, opacity = 1;  // vertex colours where the file has none (red the foam mask, alpha opacity)
    bool keep_uv = false;          // the file's own UVs
    std::string surface;           // the collision surface for every kind
    std::map<std::string, std::vector<float>> params;  // material values set ("NormalHeight": 1.5, "BaseColor": [r, g, b, a]...)
};
WaterOptions water_options(const Json &water);  // (a room's "water": {"uv_scale", "uv_angle", "foam", "opacity", "keep_uv", "surface"})
// the water model: the prims (their kinds by kinds[i]) imported over a game water model as its Water materials, planar UVs and
// vertex colours; Arceus: the materials' textures copied beside it (they're in other areas' packs). out.files: the files
struct ImportScene;
bool water_model(Game &g, ImportScene &water, const std::vector<std::string> &kinds, const WaterOptions &o, const std::string &tag,
                 InteriorModel &out, std::string &err);
// is this glTF material water? ("water", "water_<kind>", "water.001"...: the kind after "water_", else "")
bool water_material(const std::string &name, std::string &kind);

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
    std::string model;             // a door to see there (a map change door is only a trigger): a .trmdl placed at its feet,
                                   // turned by its yaw - the game's door props (za_door_models)
    float model_back = 0;          // (metres the model sits behind the door's spot, into the wall)
};
// the game's door models worth placing with a door (path, what it is)
const std::vector<std::pair<std::string, std::string>> &za_door_models();
struct InteriorProp {
    std::string model;               // any static .trmdl (field/model/...: the game's props, or one of the mod's own)
    float pos[3] = {0, 0, 0}, yaw = 0, scale = 1;  // (its own origin there; yaw in degrees)
    bool solid = false;              // a solid box around it (its bounds, turned by yaw)
    // the game's own animation on it: an AnimationComponent naming this .tracn (its motion set, which plays a looping motion
    // from its state machine's entry - a moving part, za_mover_files); anim_rate scales the distances where it updates less often
    std::string anim, anim_name;
    float anim_rate = 1;
};
// a particle effect of the game's standing in the map (a scene object with a ManagedParticle {0 .ptcl, 1 distance, 3 name, 4 "Field"},
// as Lumiose's fountains have theirs)
struct InteriorEffect {
    std::string ptcl;
    float pos[3] = {0, 0, 0}, yaw = 0, distance = 60, scale = 1;
};
// effect presets for room files: fire, smoke, steam, fountain, rain, mist (-> the game's .ptcl); "" when not one
std::string za_effect_preset(const std::string &name);
// a moving part's motion: "spin" round axis at speed degrees a second (signed, right-handed), or "swing" angle * sin(2 pi t / period + phase)
struct MoverMotion {
    std::string kind = "spin";
    float axis[3] = {0, 1, 0}, speed = 10, angle = 30, period = 4, phase = 0;
    float fps = 0;  // (the motion's frame rate: 0 = 30)
    int keys = 0;   // (keys a turn: 0 = 24)
};
// a moving part's motion set (dir/<stem>.tracn .tracr .tracs .tranm): the files to write
// (base: the skinned model's motion set copied - its path without extension, the motion's file stem, the bone turned and the
// set's files; null = Z-A's Lumiose boat t1_ar038b. Arceus: kPlaMoverBase, Jubilife's water wheel)
struct MoverBase { std::string set_stem, motion, bone; std::vector<std::string> exts; };
extern const MoverBase kPlaMoverBase;
// Arceus light beams: Arceus has no Effect shader in its field models (Z-A's beams are t3_road_line_g's lightshaft_glow01), so
// glTF materials named lz_beam... in an Arceus room or mover become copies of the photo studio's glass (room_area00_s09_03:
// Standard, render state "Blend", alpha from its colour picture, AlphaTest with DiscardValue 0) glowing in their colour
// (EmissionIntensity / EmissionColor). Their picture: the glTF's own (alpha = how see-through, e.g. a fade along the beam), else a
// plain one of the colour at `opacity`. pla_beam_prepare before the import (the materials and pictures), pla_beam_finish on the
// made files (the glow).
struct PlaBeam { float color[3] = {1.f, 0.93f, 0.75f}, glow = 3.f, opacity = 0.3f; };
size_t pla_beam_prepare(ImportScene &sc, InteriorTextures &tx, const PlaBeam &b);
int pla_beam_finish(std::vector<std::pair<std::string, Bytes>> &files, const PlaBeam &b);
bool za_mover_files(Game &g, const std::string &dir, const std::string &stem, const MoverMotion &mm,
                    std::vector<std::pair<std::string, Bytes>> &files, std::string &err, const MoverBase *base = nullptr);
struct InteriorNpc {                 // a person standing in the map (a copy of a Quasartico visitor's spawner, always there)
    float pos[3] = {0, 0, 0}, yaw = 0;
    std::string look = "npc_main_t1_i003_001";  // an npc_asset_data id (NpcData::assets(): npc_schoolkids_f_02 ...)
    std::vector<std::string> lines;  // what they say when talked to (one window each)
};
struct InteriorItem {                // an item ball lying in the map (the game's own: picked up once, kept in the save)
    float pos[3] = {0, 0, 0}, yaw = 0;
    int item = 1;                    // the item's number (1 Master Ball, 4 Poke Ball, 17 Potion ...)
};
struct InteriorPokemon {             // wild Pokemon appearing at a spot (the game's own spawner: a copy of one of the sewers')
    float pos[3] = {0, 0, 0}, yaw = 0;
    int species = 25, form = 0, min_level = 5, max_level = 5, count = 1;
};
// Many copies of one model (the game's own way to place repeated props: a SceneObject with a trinity_ModelInstancerComponent
// naming a .trins - {0 "SrtInstanceBuffer", 1 1, 2 count, 4 {0 [ubyte] a column-major 4 x 4 world matrix each}} - beside its
// trinity_ModelComponent; the object stands at the copies' middle, field 9 {1 radius} around them all)
struct InteriorInstancer {
    std::string name;            // the object's name
    std::string model, trins;    // its .trmdl and its instance file's path (the file itself: za_room_build writes it)
    float center[3] = {0, 0, 0}, radius = 1;
    float lod[3] = {0, 0, 0};    // (> 0: its ModelComponent's own distances, fields 5 / 6 / 7 with field 4 set - a Lumiose prop's instancer copied)
};
struct InteriorSpec {
    std::string map;               // new area name ("t1_lzfg")
    std::string model;             // its .trmdl (za_interior_model)
    std::vector<std::array<float, 6>> boxes;  // solid boxes: min xyz, max xyz (metres, the map's frame)
    InteriorDoor exit;             // the way out
    bool half_extents = false;     // (the box component's size: false = full size, as the game reads it - checked in game)
    std::vector<std::string> extra_models;  // more models placed at the origin (the outdoor sky: field/model/env/sky/sky1/sky1.trmdl)
    // a mesh collision of its own (a .trcol path, formats/havokcol.h - colbuild): on the model object, as the game's
    // interiors have theirs (layer 1, what the player stands on, and layer 18 "allchrcol", every character); boxes may be empty
    std::string mesh_col;
    // water (za_water_kind): its model (placed at the origin) and its surface's collision (.trcol, layer 2 - the game's water layer)
    std::string water_model, water_col;
    std::string water_wall_col;  // (a wall along the water's edge on layer 18 - every character: the game's ponds and rivers stop
                                 // the player at the water line, while Z-A has no swimming - the player walks on the bottom)
    std::vector<InteriorDoor> doors;         // more doors in the map (to other maps: room A <-> room B)
    std::vector<InteriorProp> props;         // models placed in the map
    std::string imap;                        // an AI influence map to use: a game interior's ("t1_i003": its imap scene by reference)
    std::vector<InteriorNpc> npcs;           // people (their spawner objects here; za_room_build writes their table rows and lines)
    std::vector<InteriorItem> items;         // item balls (their spawner objects here; za_room_build writes their rows)
    std::vector<InteriorPokemon> pokemon;    // wild Pokemon spawners (objects here; za_room_build writes their rows)
    std::vector<InteriorEffect> effects;     // the game's particle effects placed in the map
    bool navmesh = false;                    // a navigation mesh over navmesh_lo..hi (x, z) at navmesh_y: people and Pokemon walk
    float navmesh_lo[2] = {0, 0}, navmesh_hi[2] = {0, 0}, navmesh_y = 0;
    Bytes navmesh_file;                      // (when made already - generated from the collision, formats/navgen.h: used as it is)
    std::vector<InteriorInstancer> instancers;   // repeated models (a big map's props)
    // drawing distances for the map's own models, by a regex over their paths (as the game's common_resident scene has them):
    // trinity_ModelCullingSetting {0 name, 1 regex, 2 metres} - a model farther than that isn't drawn;
    // trinity_ModelLodSetting {0 name, 1 regex, 2 [3 metres]} - where a model's lower levels of detail take over
    std::vector<std::pair<std::string, float>> culls;
    std::vector<std::pair<std::string, std::array<float, 3>>> lods;
};
// (the spawner object names a map's npcs get: "spawner_lz_<map>_<i>", their NPC ids "npc_lz_<map>_<i>")
std::string za_npc_object(const std::string &map, size_t i);
std::string za_item_object(const std::string &map, size_t i);
std::string za_pokemon_object(const std::string &map, size_t i);  // ("spn_lz_<map>_<i>")  // ("itb_lz_<map>_<i>")
bool za_interior_scenes(Game &g, const InteriorSpec &s, std::vector<std::pair<std::string, Bytes>> &files, std::string &log, std::string &err);
// a door added to a map's door scene (a copy of one of its doors, `copy_of`): the scene's new bytes
// Item balls in any map (the open world too): copies of the game's item ball spawner point put into scene_path (e.g. Lumiose's
// t1_map_change_gimmick scene, always loaded with the city) - named itb_lz_<tag>_<n>, made again with the same tag -, and their
// rows: a spawner, its spot in the item balls' transform table, the item's one-item table. out: the scene written again.
extern const char *kZaOpenItemScene;  // (Lumiose's t1_map_change_gimmick scene: itemadd's and the room file's open_items' default)
bool za_add_items(Game &g, const std::string &scene_path, const std::string &tag, const std::vector<InteriorItem> &items, Bytes &out,
                  std::string &log, std::string &err);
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
// A room's own sky (its "skybox": formats/skybox.h): the sky model(s) round the map's bounds lo..hi (x z) at eye height above eye_y
// (where the player stands), their files in ims (out_dir). With a "night" picture its time of day: change "light" - one sphere lit by
// the game's light, the night picture its glow (both games); "script" - Z-A: two spheres, ims[0] the day's, ims[1] the night's, one
// hidden by the room's script by the game's clock (za_sky_script). change: which it is ("none": one picture all day).
bool za_sky_models(Game &g, const Json &skybox, const std::string &dir, const std::string &base, const std::string &tag, const std::string &out_dir,
                   const float lo[3], const float hi[3], float eye_y, std::vector<InteriorModel> &ims, std::string &change, std::string &log,
                   std::string &err);

// A walkable floor's navigation mesh (Z-A .trnm: Havok hkaiNavMesh in a tagfile container): the game's one-face arena navmesh
// (t1_battle1's: a convex 29-gon) with its vertices moved onto a rounded rectangle lo..hi (x, z) at height y - and every
// position the file keeps with them (its bounds, the search tree's domain, the cluster graph's centre) - so the single face
// and its tree stay valid. Obstacles inside aren't cut out.
bool za_navmesh_rect(Game &g, const float lo[2], const float hi[2], float y, Bytes &out, std::string &err);

// A minimap picture of a map, seen from above (orthographic, north = -z up): its model's floor (triangles facing up, below
// cut_y) shaded by height, solid boxes taller than 1.5 m as walls, lower ones as furniture, doors as marks. size x size RGBA;
// lo/hi: the x, z the picture spans (square, a margin around the model).
struct MinimapDoor { float x, z; };
bool za_minimap(Game &g, const std::string &model, const std::vector<std::array<float, 6>> &boxes, const std::vector<MinimapDoor> &doors, int size,
                float cut_y, std::vector<uint8_t> &rgba, float lo[2], float hi[2], std::string &err, const std::vector<std::string> *more = nullptr);

// A light file (.trlgt: groups {0 name, 1 kind, 3 [float {0 name, 1 value}], 4 [vec4 {0 name, 1 x y z w}], 5 [text]} - a
// directional light "dir_0", "DirectionalMain", "GILightCommon", "ProbeMain", "Fog", "Global", "Sky"...) - one value set:
// group/param = values (1 for a float, 3-4 for a colour). A value the file leaves at its default (no field) gets a table of
// its own at the file's end (FlatBuffers offsets point forward: the list's entry pointed there). A group "*" sets the
// param in every group that has it. Returns how many were set.
int za_light_set(Bytes &b, const std::string &group, const std::string &param, const std::vector<float> &v, std::string &err);
// scaled: every float param named `param` (every group) multiplied by k; colours (vec4) named so multiplied by rgb
int za_light_scale(Bytes &b, const std::string &param, const float k[3]);
// One value of a light file put in place: set when the file has it, else added (its param, and its group of `type` when the
// file has no such group - the file is written again). v: 1 float, or 3-4 (a colour). A value put loses any time-of-day
// keys it had (it holds all day). An empty b becomes a light file of its own with only the values put.
struct LightPut { std::string group, type, param; std::vector<float> v; };
bool za_light_put(Bytes &b, const std::vector<LightPut> &puts, std::string &err);
// Real-time point lights added to a light file: groups of type "Point" as Lumiose's street lamps have them (env_t1_bk09 t1_ar001_N:
// group field 2 = its transform {0 scale x y z = the light's reach in metres, 1 rotation, 2 position}, SourceRadius, SpecularIntensity,
// flicker, Color {r, g, b, intensity}). The game draws them within PointLightCullingDistance (35 m) of the camera.
struct LightPoint { std::string name; float pos[3] = {0, 0, 0}, color[3] = {1, 1, 1}; float intensity = 8, range = 7, source_radius = 0.5f,
                    specular = 1, flicker_min = 0, flicker_max = 0, flicker_hz = 0; };
bool za_light_points(Bytes &b, const std::vector<LightPoint> &points, std::string &err);
// A weather offset (light/offset/offset_<weather>/...: values the game adds while that weather lasts) added into a light file - its
// values and every time of day key (a colour's channels each): the weather's look kept for good (the master light + offset_mist =
// a misty day at every hour)
bool za_light_offset(Bytes &b, const Bytes &offset, std::string &err);
// A group's colours (and their time of day keys) turned toward tint - each value keeping its own brightness; amount 0..1
bool za_light_tint(Bytes &b, const std::string &group, const std::vector<std::string> &params, const float tint[3], float amount, std::string &err,
                   float scale = 1);  // (scale: their brightness too - an overcast sky is darker)
// A room's atmosphere as light file values (Fog / Sky groups) - the room file's "atmosphere": {"fog": {color [r, g, b] (linear
// 0-1; any part >1: 0-255 sRGB), start, end (metres), density (0-1), far_color, near_alpha, height {top, bottom, intensity,
// color, top_color}, scattering, sky (false: the sky's haze left alone)}, "sky": {zenith, horizon, clouds, cloud_rim, fog,
// sun_tint, coverage, sun, stars, moon}, "set": {"Group/Param": v}} ("fog" also at the room's top level)
bool za_atmosphere_puts(const Json &room, std::vector<LightPut> &puts, std::string &err);

struct Model;
bool za_minimap_of(const Model &md, const std::vector<std::array<float, 6>> &boxes, const std::vector<MinimapDoor> &doors, int size, float cut_y,
                   std::vector<uint8_t> &rgba, float lo[2], float hi[2]);  // (the same from a model in memory: the Room Builder's preview)

// The map a door scene belongs to ("world/ik_scene/field/area/<map>/sub_scene/..." -> "<map>"; "" when not such a path)
std::string za_door_map(const std::string &scene_path);
// A mod's maps.ini (mods/<mod>/maps.ini): "<map> = <outside map> x y z yaw" - where to stand outside the door into each of its
// maps (in front of door d, which stands in map `at`, facing away from it). The runtime keeps these, and puts a save made inside
// a map whose mod is gone there (ZARecomp runtime/savefix.c). The line for d.to_map replaced, others kept.
bool maps_ini_set(const std::string &path, const InteriorDoor &d, const std::string &at, std::string &err);

}  // namespace ls
