// Legends: Z-A's events as data (docs/za-events-research.md): FlatBuffers without schemas but with plain names.
//   ik_event/bin/trigger/**/trigger_*.bin  {0 [Trigger {0 Body {0 kind u32, 1 [targets], 2 [Rule {0 [group {0 [cond
//     {0 name, 1 op, 2 [params]}]}], 1 [list {0 [command {0 id u32, 1 [params]}]}]}]}}]}: when a kind of thing happens
//     to a target (talk to an NPC, enter a pos_ zone...), the first rule whose groups all hold (a group: any of its
//     conditions) runs its commands (22: an event script, 8: a flag, 9: a work, 58: the phase, 65: a quest done...)
//   ik_event/bin/phase/phase.bin, dlc_phase.bin  {0 [Phase {0 number, 1 [group], 2 [command]}]}: the story's phases,
//     in number order (the work SYS_WORK_PHASE / SYS_WORK_DLC_PHASE), each moving on once its groups hold
//   ik_event/bin/quest/{main,sub,dlc,momiji}_quest.bin  {0 [Quest {0 id, 1 number, 5 work, 6 title label, 7 category,
//     9 message file, 10 [reward {0 kind, 1 [params]}], 11 [group] (opens when), 12 [stage {0 progress, 1 outline
//     label, 2 [group] (done when), 3 {0 purpose label}}]}]}
// The kinds and commands have no names in the game: the ones here are worked out from what they're used with.
#pragma once
#include <cstdint>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "../vfs/game.h"
#include "npc.h"

namespace ls {

// (at_*: where a value sits in its file - a string's offset slot, a number's bytes - for editing in place; 0 none)
struct ZaCond { std::string name; uint32_t op = 0; std::vector<std::string> params; size_t at_name = 0, at_op = 0; std::vector<size_t> at_params; };
using ZaGroup = std::vector<ZaCond>;  // (any of them)
struct ZaCmd { uint32_t id = 0; std::vector<std::string> params; size_t at_id = 0; std::vector<size_t> at_params; };
struct ZaRule { std::vector<ZaGroup> groups; std::vector<ZaCmd> cmds; };  // (every group: then the commands)

struct ZaTrigger {
    std::string path, file;  // (its file; "trigger_main_01")
    uint32_t entry = 0;      // (its place in the file's list)
    uint32_t kind = 0;
    std::vector<std::string> targets;
    std::vector<ZaRule> rules;
    size_t at_kind = 0;
    std::vector<size_t> at_targets;
};

struct ZaPhase {
    std::string path;
    uint32_t entry = 0, number = 0;
    size_t at_number = 0;
    bool dlc = false;
    std::vector<ZaGroup> groups;
    std::vector<ZaCmd> cmds;
};

struct ZaQuestStage { uint32_t progress = 0; std::string outline, purpose; std::vector<ZaGroup> done; };
struct ZaQuest {
    std::string path, id, work, title, msg_file;
    uint32_t entry = 0, number = 0, category = 0;
    std::vector<ZaCmd> rewards;  // (kind as id: 1 money, 2 item [no, count], 6 momiji)
    std::vector<ZaGroup> opens;
    std::vector<ZaQuestStage> stages;
};

// a trigger zone (pos_* / mj_*): world/ik_scene/system/field_system/placement_data_/placement_data_0.trscn's
// placement registries - its shape template, the map it's in and when it's there (each variant a condition and a place
// "<name>_pos"), and the places {0 name, 1 position, 2 rotation, 3 [params]}
struct ZaZone {
    std::string name, map, shape;  // ("t1" / "t1_i001_2"; "objtmp_pos_box", "_shpere"...)
    std::vector<ZaCond> when;      // (each variant's condition)
    std::vector<std::array<float, 3>> pos, rot;  // (each variant's place, when found)
    std::vector<size_t> at_pos;                  // (where each place's position sits in the file; 0 none)
    std::vector<std::string> places;             // (each variant's place's name)
    float size = 2.5f;             // (its half size, from the place's parameters when one reads as a number)
};

class ZaEvents {
public:
    bool load(Game &g, std::string &err);  // (once per game)
    bool loaded() const { return loaded_; }
    const std::vector<ZaTrigger> &triggers() const { return triggers_; }
    const std::vector<ZaPhase> &phases() const { return phases_; }  // (story then DLC, each in number order)
    const std::vector<ZaQuest> &quests() const { return quests_; }
    const std::vector<ZaZone> &zones(Game &g);  // (read on first use)
    static const char *zones_path() { return "world/ik_scene/system/field_system/placement_data_/placement_data_0.trscn"; }
    bool set_zone_pos(Game &g, size_t zone, size_t variant, const float p[3]);  // (in place, into the mod on save)
    // a copy of zones(g)[zone] under a new name, its first place at p (the others as far from it as before): its rows
    // in the three registries copied (the places renamed "<name>_pos"...); its index in zones(g), -1 on failure
    int add_zone(Game &g, size_t zone, const std::string &name, const float p[3], std::string &err);
    std::vector<std::string> events() const;  // the event scripts the triggers and phases run (command 22), sorted
    std::vector<const ZaTrigger *> triggers_running(const std::string &event) const;
    std::vector<const ZaTrigger *> triggers_at(const std::string &target) const;  // (an NPC's, a zone's)
    std::string describe(const ZaTrigger &t) const;  // "When you talk to X (phase >= 10000): runs Ev_m01_0015; ..."
    std::string describe(const std::vector<ZaGroup> &groups) const;
    std::string describe(const ZaCmd &c) const;

    // editing (the game's file kept byte for byte but for the edit; saved into the mod):
    bool set_string(const std::string &path, size_t slot, std::string &field, const std::string &v);  // (in place, or appended)
    bool set_u32(const std::string &path, size_t at, uint32_t &field, uint32_t v);
    int duplicate_trigger(const ZaTrigger &t, std::string &err);  // (a copy at the end of its file: its index in triggers())
    bool remove_trigger(const ZaTrigger &t, std::string &err);
    int duplicate_phase(size_t k, std::string &err);             // (phases()[k]'s copy; renumbered just after it)
    bool remove_phase(size_t k, std::string &err);
    int duplicate_quest(size_t k, const std::string &id, std::string &err);  // (quests()[k]'s copy, under a new id)
    bool remove_quest(size_t k, std::string &err);
    const Bytes *file_bytes(const std::string &path) const { auto it = bytes_.find(path); return it == bytes_.end() ? nullptr : &it->second; }
    void restore_file(const std::string &path, const Bytes &b);  // (undo: a file's bytes back, read again)
    bool dirty() const { return !dirty_.empty(); }
    bool save(Game &g, std::string &err);

private:
    void learn_trigger_names(Game &g);  // (trigger files named from the quests and the game's path patterns)
    void parse_triggers(const std::string &path);
    void parse_phases(const std::string &path, bool dlc);
    void parse_quests(const std::string &path);
    void index_runs();
    std::map<std::string, Bytes> bytes_;
    std::set<std::string> dirty_;
    bool loaded_ = false;
    std::vector<ZaTrigger> triggers_;
    std::vector<ZaPhase> phases_;
    std::vector<ZaQuest> quests_;
    std::map<std::string, std::vector<uint32_t>> runs_;  // (event -> triggers running it)
    std::vector<ZaZone> zones_;
    bool zones_read_ = false;
};

ZaEvents &za_events();  // (the open game's)
// at a story point (NPCs' StoryState: its phase, the flags and works it has set): whether conditions hold - every group,
// a group when any of its conditions does; a trigger can start then when one of its rules' groups hold (and the rule
// it would take: -1 none)
bool za_holds(const std::vector<ZaGroup> &groups, const StoryState &s);
int za_trigger_rule(const ZaTrigger &t, const StoryState &s);
// a Z-A walk route: talking to npc (its scene object name, "npc_A03_z02_02_0006") runs a new event, name, walking it
// through pts in turn (the game's FObj_Move_To_PosXYZ, each waited for; run: faster). The trigger: a copy of a plain
// talk trigger (one rule, no conditions, one event run) pointed at the NPC and the new event; the event: a copy of
// that trigger's event, its OnCreate (the objects it controls) and mainBody written. Both into the mod on save
// (za_events() / za_lua() save). The body's Lua returned in body.
bool za_walk_route(Game &g, const std::string &npc, const std::string &name, const std::vector<std::array<float, 3>> &pts,
                   bool run, std::string &body, std::string &err);
const char *za_kind_name(uint32_t kind);  // (nullptr: not worked out)
const char *za_cmd_name(uint32_t id);

}  // namespace ls
