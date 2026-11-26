// Arceus areas and doors: new rows in the game's two unnamed tables in bin/archive/field/resident_release.gfpak.
//   Areas (#9b7ceefecc80ee88): [{0 area "ha_area00_s09", 1 region "ha_area00", 2 default start {x y z}, 9-17 24-31 34-48 the
//     paths of its placement tables (bin/field/param/placement/<area>/...), 18 encounters, 19 navmesh, 20 terrain table
//     (outdoor areas), 21 light / env set, 33 music, 49 sound bank, 51 model pack bin/archive/field/model/pack/<area>.gfpak}]
//   Doors (#ffd9498dd73cfd55): [{0 door id, 1 unique id (u64), 2 the area it stands in, 3 its exit door (the door you come out
//     of), 6 / 7 open / close sound, 8 look-at offset, 9 yaw, 23 [placement {0 / 1 condition hashes, 7 position, 8 rotation
//     (degrees), 9 scale}]...}]. Going through a door (the game's generic DoorEvent) takes you to its exit door's area, in front
//     of it.
// A new row is a copy of an existing one (fb::grow: the game's buffer kept, the list grown), renamed and moved.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {
class Game;

constexpr uint64_t kPlaAreaTable = 0x9b7ceefecc80ee88ull, kPlaDoorTable = 0xffd9498dd73cfd55ull;
// the bg_parts model table (resident_release.gfpak #b3de5d7e8a81c756): [{0 Arceus hash of the model's name (bg_parts.bin's
// field 2 finds its row by it), 1 / 2 the source .trmdl / _col.trcol, 3, 4 "S", 5 / 9 a state .tracn (source / pack),
// 7 (rooms: 1), 8 the .trmdl in the area's model pack, 10 its collision (.trcol in collision.gfpak)}]. A bg_parts entry whose
// model has no row: the map change aborts (an unordered_map::at).
constexpr uint64_t kPlaModelTable = 0xb3de5d7e8a81c756ull;
// Arceus's own FNV-1a 64 variant for ids (the offset basis 0xcbf29ce484222645: "" hashes to it)
uint64_t pla_hash(const std::string &s);

struct PlaDoorSpec {
    std::string id, copy_of;      // the new door, the door it's a copy of
    std::string area, exit;       // where it stands, the door it leads to (that door's area is where you go)
    bool place = false;           // (set where it stands: all its placements moved)
    float pos[3] = {0, 0, 0}, yaw = 0;  // (degrees)
};
// the door table with the door added (a door of that id made again replaces nothing: refused)
bool pla_door_add(Game &g, const std::vector<PlaDoorSpec> &doors, Bytes &out, std::string &log, std::string &err);

struct PlaAreaSpec {
    std::string name, copy_of;
    bool own_paths = false;                 // placement / navmesh / model pack paths renamed from copy_of's to name's
    std::map<int, std::string> strings;     // other string fields set (field -> value)
    bool start = false; float start_pos[3] = {0, 0, 0};  // (field 2: the default start)
    // (fields 52 / 53: the area's bounds, min and max corners - the photo studio's 10 1 3 / 25 9 17. The player can't leave them
    // (Lua can't put them outside either), and a map change whose arrival is outside them fails - checked in game)
    bool box = false; float box_pos[3] = {0, 0, 0}, box_size[3] = {0, 0, 0};  // (box_pos = min, box_size = max)
};
// a placement file of one bg_parts entry (a copy of entry `keep` of `copy_of`, the file's others left out): the model `model`
// (its name: bin/field/model/pack/<model>.trmdl, found by Arceus's hash of the name) standing at pos, turned yaw degrees
bool pla_bg_parts_one(Game &g, const std::string &copy_of, int keep, const std::string &model, const std::string &name,
                      const float pos[3], float yaw, Bytes &out, std::string &err);
// several entries kept that way (entry keep of copy_of each: model, name - "-" its own -, place)
struct PlaBgPart { int keep = 0; std::string model = "-", name = "-"; float pos[3] = {0, 0, 0}, yaw = 0; bool water = false; };  // (water: field 6 = 1)
bool pla_bg_parts(Game &g, const std::string &copy_of, const std::vector<PlaBgPart> &parts, Bytes &out, std::string &err);
bool pla_area_add(Game &g, const PlaAreaSpec &a, Bytes &out, std::string &log, std::string &err);

// a model's row added: a copy of copy_of's (by model name), its paths renamed (copy_of -> name)
bool pla_model_add(Game &g, const std::string &name, const std::string &copy_of, Bytes &out, std::string &log, std::string &err);

// a location file (bin/field/param/placement/<area>/location/location.bin: named boxes, the place name shown when you enter
// one - {0 name, 2 [placement {7 position}], 4 / 5 / 6 box size, 8 place name label}) of one entry: entry `keep` of copy_of,
// renamed to label, its box centred at pos
bool pla_location_one(Game &g, const std::string &copy_of, int keep, const std::string &label, const float pos[3],
                      const float size[3], Bytes &out, std::string &err);

// a placement file emptied (copy_of with its list - root field 0 - left empty): a new area's own npc / pos / event /
// area wall files, so the copied interior's people, photo spots, events and limit walls stay out of it
bool pla_placement_empty(Game &g, const std::string &copy_of, Bytes &out, std::string &err);
// the area row's placement fields emptied that way (npc, npc_pokemon, emitter, item, search_item, pos, bg_event,
// sound_event, area_camera, area_wall, popup_event): field -> the file name under bin/field/param/placement/<area>/
extern const std::vector<std::pair<int, std::string>> kPlaEmptied;

// Arceus's other placement kinds (bin/field/param/placement/<area>/<kind>/<kind>.bin): entries {0 name, 1 unique id (u64), ...,
// L [placement {0 / 1 condition hashes, 2-6 strings (flags), 7 position, 8 rotation (degrees), 9 scale}]...}. A new entry is a
// copy of one of the file's own (or, for an empty file, of another area's file's entry), renamed (its id = Arceus hash of
// "<area>/<kind>/<name>") and moved. Kinds known: item (field 2 = the item object: kPlaItemObjects), search_item, landmark_item
// (shakeable trees and ore: field 2 kind, 8 drop table), mkrg (Spiritomb's wisps), unnn (Unown), balloon, ai_target, emitter
// (field 2 an effect), bg_parts, wormhole.
struct PlaPlaceSpec {
    std::string kind;            // "item", "landmark_item"...
    std::string copy_of;         // the entry copied (its name; "#<n>" the n-th - many share the name "none"; "" = the first)
    std::string from;            // (the file the entry is taken from when the area's own has none: another area's file)
    std::string name;            // the new entry's name
    float pos[3] = {0, 0, 0}, yaw = 0;
    bool has_yaw = false;
    uint64_t item_object = 0;    // (item: field 2 set to this; 0 kept)
};
// the kinds' list fields and offset fields (pla_place_add); false: a kind it doesn't know
bool pla_place_kind(const std::string &kind, int &list_field, std::vector<int> &offsets);
// the area's file with the entries added (file: bin/field/param/placement/<area>/<kind>/<kind>.bin)
bool pla_place_add(Game &g, const std::string &area, const std::vector<PlaPlaceSpec> &specs, Bytes &out, std::string &log, std::string &err);
// The item objects of item spots (resident_release.gfpak #50314b165714ec47): [{0 key (Arceus hash of its name: "item_001"...),
// 1 / 2 model .trmdl / _col.trcol, 3 (10), 4 the item it gives}]. An item spot's field 2 names one. The key of a row giving `item`
// (found; allow_new: else a copy of the first row made, "item_lz_<item>"); table: the table written when a row was made (empty:
// unchanged). The game also keeps every item object's key in a registry made from a second table (kPlaItemRegistry,
// resident_release #a09597854bcf8f1f: [{0 key, 1 model, 2 its col, 3-5 0.2, 6 the item, 7 name}], 185 rows - item_001's key is in
// both) and looks each spot's object up there with unordered_map::at: a key missing there aborted the game when the area loaded
// (f_7001be6d0c, the at() at 0x7001be7270 - checked in game 2026-11-26 with a Lua hook on the abort). So a new object gets a row
// there too (registry: that table written; a copy of the row with the copied object's key).
// Checked in game: a copy of the Fieldlands' item spot 001 giving the game's item 1613 lay where put, picked up: "Iron Chunk x1".
constexpr uint64_t kPlaItemObjects = 0x50314b165714ec47ull;
constexpr uint64_t kPlaItemRegistry = 0xa09597854bcf8f1full;
bool pla_item_object(Game &g, int item, uint64_t &key, Bytes &table, std::string &log, std::string &err, bool allow_new = false,
                     Bytes *registry = nullptr);
// the items the game's item objects give (sorted, each once): what item spots can give without objects of their own
std::vector<int> pla_item_object_items(Game &g);

// An env set's weather table (bin/field/env/<set>/light_weather_table.bin: [{0 group, 1 param, 2 kind, 3..38 the 9 weathers' values,
// 4 a weather (a colour's channels / a float's first)}] - what each weather multiplies the light file's value by): every weather's
// multiplier of group/param set to m (1 value: all channels). Returns how many values were set (only those the file holds).
int pla_weather_mul(Bytes &b, const std::string &group, const std::string &param, const std::vector<float> &m);

struct PlaRow { std::string name, area, exit; float pos[3] = {0, 0, 0}; bool has_pos = false; };
// the rows (areas: name / region; doors: id / area / exit / first placement)
bool pla_list(Game &g, bool doors, std::vector<PlaRow> &out, std::string &err);

}  // namespace ls
