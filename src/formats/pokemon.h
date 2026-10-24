// Pokemon in the levels, as the editor shows them: where they spawn, which species, and their models.
// Z-A: wild zones' (and gimmicks') spawner scenes (world/ik_scene/field/area/<area>/sub_scene/<area>_zone/<zone>/
//   <zone>_pokemon_spawner_/..._0.trscn, <area>_gimmick/<area>_pokemon_spawner*) place spawner objects; an object's name
//   is an objectName in world/ik_data/field/pokemon_spawner/pokemon_spawner_data (PokemonSpawnerData {id,
//   appearanceSpawnerObjectInfoList [{objectName, appearanceInfo {minCount, maxCount}}], activationCondition,
//   encountDataInfoList [{encountDataId, weight}]}) -> world/ik_data/field/pokemon/encount_data (EncountData {id,
//   devNo, formNo, sex, minLevel, maxLevel}).
// Arceus: bin/field/param/placement/<area>/spawner/spawner_data.bin {0 [{0 hash, 2 [{7 position}], 4 radius,
//   20 [{0 FNV-1a of an encounter table's name}]}]} -> bin/encount/<area, without "_sNN">/encount_data.bin
//   {0 [{0 hash, 3 [slot {0 species}]}]} (the placed npc_pokemon.bin ones get their species from the event scripts).
// Models: the games' resource catalogs (Z-A ik_pokemon/catalog/catalog/poke_resource_table.trpmcatalog, Arceus
//   bin/pokemon/table/poke_resource_table.trpmcatalog): {1 [{0 key {0 u16 species, 1 u16 form, 2 u8 gender / variant},
//   1 model path (Z-A: under ik_pokemon/data/)}]}. Z-A files Kalos species under other numbers (Fletchling 661:
//   pm0753, Chespin 650: pm0720), so the catalog is the only way there. Idles beside the model: Z-A
//   <dir>/<model>_00000_defaultwait01_loop.tranm, Arceus <dir>/../anm/<model>_00000_defaultwait01_loop.tranm (in its
//   .gfpak: Z-A's names fit).
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "npc.h"

namespace ls {

struct Encounter {
    int species = 0, form = 0, min_level = 0, max_level = 0, weight = 0;
    // where it is stored (editing): Z-A its encount_data id (shared: every spawner listing it) and the weight's place
    // in the spawner's row; Arceus the byte offset of its slot's species in the area's encount_data.bin (-1: absent)
    std::string ref, weight_path;
    int64_t at_species = -1;
};

struct PokemonSpawn {
    std::string id;                   // the spawner's id (Z-A) / its hash (Arceus)
    std::vector<Encounter> encounters;
    SpawnWhen when;                   // (Z-A: its activation conditions, for the story filter)
    std::string when_text;
    int min_count = 1, max_count = 1;
    float pos[3] = {0, 0, 0}, radius = 0;  // (Arceus: placed by the spawner itself)
    std::string area;                      // (Arceus: its area; the level range is the spawner's, at these offsets)
    int64_t at_min = -1, at_max = -1;
    std::string summary(Game &g) const;  // "Bidoof Lv 3-5 (60%), Starly Lv 4 (40%)"
};

class PokemonData {
public:
    bool load(Game &g, std::string &err);  // Z-A's tables (once per game)
    const PokemonSpawn *by_object(const std::string &object_name) const;  // Z-A: a spawner object's spawn
    std::vector<PokemonSpawn> &arceus_area(Game &g, const std::string &area);
    // Arceus: a new spawner at pos, a copy of the area's spawner like (its PokemonSpawn id: the index in its file) - the
    // same Pokemon (its encounter tables shared) with an id of its own; the area's spawns read again. Its spawns index
    int add_arceus_spawner(Game &g, const std::string &area, int like, const float pos[3], std::string &err);
    Bytes *arceus_spawner_file(const std::string &area) { auto it = areas_.find(area); return it == areas_.end() ? nullptr : &it->second.spn; }
    void arceus_reread(const std::string &area) { auto it = areas_.find(area); if (it != areas_.end()) it->second.spawns.clear(), parse_arceus(it->second, area), it->second.spn_dirty = true; }  // Arceus: an area's spawners (kept)
    PokemonSpawn *spawn_of(const std::string &object_name, const std::string &area, int index);  // (Z-A by name, Arceus by index)
    // an encounter of a spawn changed to e (species, form, levels, weight): Z-A changes the encount entry every spawner
    // listing it shares (users() of them); Arceus the slot's species and the spawner's levels. false for a species the
    // game has no model for (not in it: Z-A has no Snorlax - its loading would wait for it forever)
    bool set_encounter(PokemonSpawn &s, size_t i, const Encounter &e);
    int users(const Encounter &e) const;
    bool dirty() const;
    bool save(Game &g, std::string &err);  // the changed tables into the mod
    // a species' model and idle, as a level part ("npc:" key); false when the game has no model for it
    bool part(Game &g, int species, int form, NpcPart &out);
    std::string name(Game &g, int species);  // its name in the game's English text ("#399" when unknown)
    std::vector<int> species(Game &g);       // every species the game has a model for (its catalog)

private:
    bool loaded_ = false;
    std::map<std::string, PokemonSpawn> spawns_;  // by object name
    std::map<std::string, Encounter> encount_;    // by id
    std::map<std::string, std::string> encount_row_;  // (Z-A: id -> its row in enc_.doc, "values/i/root/k")
    NpcTable enc_, spn_;                          // (Z-A: the encount and spawner tables, editable)
    struct ArceusArea { std::string enc_path, spn_path; Bytes enc, spn; bool enc_dirty = false, spn_dirty = false; std::vector<PokemonSpawn> spawns; };
    std::map<std::string, ArceusArea> areas_;
    void parse_arceus(ArceusArea &A, const std::string &area);  // (its spawns, from its bytes)
    std::map<uint64_t, bool> have_;               // (model paths checked)
    std::map<uint32_t, std::string> catalog_;     // (species << 16 | form) -> model path
    bool catalog_read_ = false;
    void read_catalog(Game &g);
};

PokemonData &pokemon_data();  // (the open game's)

}  // namespace ls
