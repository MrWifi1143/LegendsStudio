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
// Arceus: bin/field/param/placement/<area>/npc/npc.bin {0 [{0 name, 4 [variant {2 work, 3 from, 4 to (strings),
//   7 position, 8 rotation, 9 scale}]}]} (loaded with the level); what they say: bin/event/event_progress/
//   npc_talk_table/*.bin {0 [{0 name, 1 [{2 label hash}], 2 [conditions], 3 message file ("script/chap_01.dat")}]}.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../fb/doc.h"
#include "../vfs/game.h"

namespace ls {

struct TalkLine {
    std::string when;      // its conditions, as text
    std::string file;      // the message file's game path (English; other languages beside it)
    std::string label;     // the line's label (Z-A), or
    uint64_t hash = 0;     // its label's hash (Arceus)
    int variant = -1;      // (Z-A: which of the NPC's talk variants)
};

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
    std::vector<TalkLine> talk_arceus(const std::string &npc_name) const;  // Arceus: an NPC's lines, by name
    std::vector<std::string> parts(Game &g, const std::string &asset);    // the models that make it up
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
    std::map<std::string, std::vector<int>> asset_templates_;
    std::map<int, std::string> templates_;
    std::vector<std::string> asset_ids_;
    std::map<std::string, std::vector<std::string>> parts_cache_;
    std::multimap<std::string, TalkLine> arceus_talk_;  // (by the NPC's name without its area / story prefix)
    std::unique_ptr<Table> talk_;
};

NpcData &npc_data();  // (the open game's)

// a message file of the game in a language ("English" -> the same file in "French"...); "" when it has none
std::string message_in(Game &g, const std::string &english_path, const std::string &language);
const std::vector<std::string> &languages(GameKind k);

}  // namespace ls
