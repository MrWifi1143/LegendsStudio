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
};
bool pla_area_add(Game &g, const PlaAreaSpec &a, Bytes &out, std::string &log, std::string &err);

struct PlaRow { std::string name, area, exit; float pos[3] = {0, 0, 0}; bool has_pos = false; };
// the rows (areas: name / region; doors: id / area / exit / first placement)
bool pla_list(Game &g, bool doors, std::vector<PlaRow> &out, std::string &err);

}  // namespace ls
