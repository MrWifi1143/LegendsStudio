// NPCs, as the editor sees them.
// Z-A: scenes place spawner objects (world/ik_scene/field/area/<area>/sub_scene/<area>_gimmick/<area>_placement_npc_
//   spawner*_0.trscn); a spawner's object name is a SpawnerObjectInfo.objectName in the placement spawner tables
//   (world/ik_data/field/npc_spawner/placement_npc_spawner_data/...: PlacementNpcSpawnerData {id, assetId,
//   appearingConditionList [{element [{param [{condition}]}], spawnerObjectInfoList [{objectName}]}]}). Its look:
//   npc_asset_data {assetId, npcInfoList [{objectTemplateId}]} -> npc_object_template_data {id, path (.trsot)} ->
//   the template's CharacterCreationMasterComponent .ccdatam -> .ccdata -> the part models (.trmdl); a template
//   with its own models instead (Pokemon and the like) gives those. What it says: ik_event/bin/npc_talk_data/
//   npc_talk_data.bin {0 [{0 npc id, 1 [variant {0 [{0 [condition {0 name, 1 op, 2 [params]}]}], 2 [{0 message
//   label, 1 message file}]}]}]}, the lines in ik_message/dat/<language>/{script,sk,common}/<file>.dat.
// Arceus: bin/field/param/placement/<area>/npc/npc.bin {0 [{0 name, 2 character hash, 3 its name (a namelist label hash;
//   none: its character's), 4 [variant {2 work, 3 from,
//   4 to (strings), 7 position, 8 rotation, 9 scale}]}]} (loaded with the level); the characters: a table without a
//   name in bin/archive/field/resident_release.gfpak (#a9dd65d3b72d71e3) {0 [{0 FNV-1a of the id
//   ("tr0024_00_guard_lower_f"), 1 number, 2 its name (a namelist label hash), 3 {1 [motion .tracn: the body's first]}, 4 {0 [part], 1 [.trmdl: a
//   body without meshes (model/base/) and its parts]}, 5 {0 [.trskl]}, 12 pack}]}; what they say: bin/event/event_progress/
//   npc_talk_table/*.bin {0 [{0 name, 1 [{2 label hash}], 2 [conditions], 3 message file ("script/chap_01.dat")}]}.
#pragma once
#include <array>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "../fb/doc.h"
#include "../vfs/game.h"
#include "material.h"

namespace ls {

struct TalkLine {
    std::string when;      // its conditions, as text
    std::string file;      // the message file's game path (English; other languages beside it)
    std::string label;     // the line's label (Z-A), or
    uint64_t hash = 0;     // its label's hash (Arceus)
    int variant = -1;      // (Z-A: which of the NPC's talk variants)
};

// a condition as the games store them: a name ("phase_condition"), an operator, values
struct NpcCond {
    std::string name;
    int op = 0;
    std::vector<std::string> params;
};
// when a spawner object appears: every element holds, an element holding when any of its conditions does
struct SpawnWhen {
    std::vector<std::vector<NpcCond>> elements;
};
// the story the editor shows: a phase (Z-A: 10000 per chapter; Arceus: WPHA_STORY), day or night. Conditions it
// can't know (flags, quests) count as met.
struct StoryState {
    int phase = 10000;
    int dlc = 0;  // (Z-A: the DLC's story - SYS_WORK_DLC_PHASE; 0 not begun)
    bool day = true;
    // (what the story has set by then, where its data says: flags 0 / 1, works their value - the flags and works
    // the story's phases move or wait on. One not in these: the editor can't know, so it counts as met)
    const std::map<std::string, int> *flags = nullptr, *works = nullptr;
};
bool cond_holds(const NpcCond &c, const StoryState &s);
bool spawn_visible(const SpawnWhen &w, const StoryState &s);

// one model of an NPC's look: its colour choices and the idle it stands in.
// Z-A: a part's .trmmt has option sets (color_hrs_ra, vis_drs_00...); the character's .ccdata gives each set an option
// number n, and a colour set lists, per material, values for material parameters - one per option: the parameter
// takes value n of its list (int lists: BaseColorIndex1 [1 2 3 4], its palette column; vec4 lists: BaseColorLayer1,
// ShadowingColorLayer1... for skin, eyes, brows). Those are in ints / vecs, keyed "<material>/<parameter>".
struct NpcPart {
    std::string model, idle;
    std::string body;  // (a customisable part: the body skeleton (.trskl) its bones hang from)
    std::map<std::string, std::array<int, 4>> colors;  // (Arceus: "#layers" -> its layer colours 1-3 and the skin,
                                                       // each 0xRRGGBB, -1 unset)
    std::map<std::string, int> ints;                     // (Z-A: "<material>/<parameter>" -> its value)
    std::map<std::string, std::array<float, 4>> vecs;    // (Z-A: "<material>/<parameter>" -> its value)
    std::set<std::string> hide;                          // (Z-A: mesh shapes its variation / options leave out)
    std::vector<std::string> materials;                  // (Z-A: its variation's own .trmtr files, in place of the model's)
    std::string key() const;  // (the level's model name for it: "npc:" model "|" idle "|" body "|" colours)
    static bool parse(const std::string &key, NpcPart &out);
};

// (Z-A) a part's .trmmt (its bytes) with the character's options -> p.ints / p.vecs (npc.cpp)
void apply_trmmt(const Bytes &trmmt, const std::string &variation, const std::map<std::string, int> &options, NpcPart &p, const std::string &dir);
// (Z-A) the meshes a motion's .tracm hides in its first frame (npc.cpp)
void tracm_hidden(Game &g, const std::string &tranm, std::set<std::string> &hide);
// (Z-A) those values on a copy of a part's material
void apply_look(const NpcPart &p, Material &m);

struct NpcInfo {
    std::string id, asset, when;     // the spawner entry's id, its appearance, when it appears
    int table = -1;                  // NpcData::tables index
    std::string path;                // the entry in that table's document ("values/3/root/12")
    std::vector<TalkLine> talk;
};

struct NpcTable { std::string path; fb::Schema schema; fb::Doc doc; bool dirty = false; };

class NpcData {
public:
    using Table = NpcTable;
    bool load(Game &g, std::string &err);  // (once per game; Z-A, and Arceus's talk tables)
    bool loaded() const { return loaded_; }
    NpcInfo *by_object(const std::string &object_name);  // Z-A: a spawner object's NPC
    const SpawnWhen *when_of(const std::string &object_name) const;  // Z-A: when that object appears
    const std::map<std::string, SpawnWhen> &whens() const { return object_when_; }  // (every spawner object's)
    const std::vector<int> &phase_marks() const { return phase_marks_; }  // (every phase the conditions name, sorted)
    std::vector<TalkLine> talk_arceus(const std::string &npc_name) const;  // Arceus: an NPC's lines, by name
    std::vector<NpcPart> look(Game &g, const std::string &asset);   // the models that make it up
    std::vector<NpcPart> arceus_look(uint64_t chara) const;         // Arceus: a character's, by its hash
    const NpcPart *arceus_part(const std::string &model) const;       // Arceus: a character that wears this model (its body, idle)
    std::vector<const NpcPart *> arceus_parts(const std::string &model) const;  // (every character's that wears it)
    std::vector<NpcPart> za_parts(Game &g, const std::string &model);  // Z-A: every look's part that is this model (all looks read once)
    std::vector<std::string> models_on_body(Game &g, const std::string &body);  // (every part model worn on that body skeleton)
    uint64_t arceus_name(uint64_t chara) const;                     // (its name's namelist label hash; 0 unknown)
    // Arceus: who an NPC is, for its lines' name box - its own name label (npc.bin field 3) or its character's
    uint64_t arceus_speaker(uint64_t name_label, uint64_t chara) const { return name_label ? name_label : arceus_name(chara); }
    const std::vector<std::string> &assets() const { return asset_ids_; }
    bool set_asset(NpcInfo &n, const std::string &asset);
    // Z-A's talk rules (npc_talk_data, read with a schema written here: the game ships none for it): an NPC's
    // entry, its variants ("rules": condition groups, any of which lets the variant's lines be said)
    Table *talk() { return talk_.get(); }
    int talk_entry(const std::string &npc_id, bool create);  // its index in talk()->doc ("entries/<i>"); -1 none
    void refresh_talk(Game &g, NpcInfo &n);                   // n.talk again, from the document
    // a new line said under variant v of n's entry: its text added to the message file (every language) under a
    // new label; the file: the one n's other lines use, else fallback
    bool add_line(Game &g, NpcInfo &n, int variant, const std::string &text, const std::string &fallback_file, std::string &err);
    NpcInfo *by_id(const std::string &id) { auto it = npcs_.find(id); return it == npcs_.end() ? nullptr : &it->second; }
    bool dirty() const;
    bool save(Game &g, std::string &err);  // the changed tables into the mod

    std::vector<std::unique_ptr<NpcTable>> tables;

private:
    bool loaded_ = false;
    std::map<std::string, NpcInfo> npcs_;              // by spawner id
    std::map<std::string, std::string> object_npc_;    // spawner object name -> spawner id
    std::map<std::string, SpawnWhen> object_when_;
    std::vector<int> phase_marks_;
    std::map<std::string, std::vector<int>> asset_templates_;
    std::map<int, std::string> templates_;
    std::vector<std::string> asset_ids_;
    std::map<std::string, std::vector<NpcPart>> parts_cache_;
    std::map<std::string, std::vector<std::string>> idles_;  // (motion folders -> their *_defaultwait01_loop.tranm)
    std::map<std::string, std::string> tracn_idle_;          // (a motion set's .tracn -> its idle, "" none)
    std::string idle_in(Game &g, const std::string &dir);
    std::string idle_of(Game &g, const std::string &tracn);
    std::map<uint64_t, std::vector<NpcPart>> arceus_chars_;
    std::multimap<std::string, NpcPart> za_by_model_;
    bool za_by_model_done_ = false;
    std::map<uint64_t, uint64_t> arceus_names_;
    std::multimap<std::string, TalkLine> arceus_talk_;  // (by the NPC's name without its area / story prefix)
    std::unique_ptr<Table> talk_;
};

NpcData &npc_data();  // (the open game's)

// a message file of the game in a language ("English" -> the same file in "French"...); "" when it has none
std::string message_in(Game &g, const std::string &english_path, const std::string &language);
const std::vector<std::string> &languages(GameKind k);

}  // namespace ls
