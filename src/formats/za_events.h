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
#include <map>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "../vfs/game.h"

namespace ls {

struct ZaCond { std::string name; uint32_t op = 0; std::vector<std::string> params; };
using ZaGroup = std::vector<ZaCond>;  // (any of them)
struct ZaCmd { uint32_t id = 0; std::vector<std::string> params; };
struct ZaRule { std::vector<ZaGroup> groups; std::vector<ZaCmd> cmds; };  // (every group: then the commands)

struct ZaTrigger {
    std::string path, file;  // (its file; "trigger_main_01")
    uint32_t entry = 0;      // (its place in the file's list)
    uint32_t kind = 0;
    std::vector<std::string> targets;
    std::vector<ZaRule> rules;
};

struct ZaPhase {
    std::string path;
    uint32_t entry = 0, number = 0;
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

class ZaEvents {
public:
    bool load(Game &g, std::string &err);  // (once per game)
    bool loaded() const { return loaded_; }
    const std::vector<ZaTrigger> &triggers() const { return triggers_; }
    const std::vector<ZaPhase> &phases() const { return phases_; }  // (story then DLC, each in number order)
    const std::vector<ZaQuest> &quests() const { return quests_; }
    std::vector<std::string> events() const;  // the event scripts the triggers and phases run (command 22), sorted
    std::vector<const ZaTrigger *> triggers_running(const std::string &event) const;
    std::vector<const ZaTrigger *> triggers_at(const std::string &target) const;  // (an NPC's, a zone's)
    std::string describe(const ZaTrigger &t) const;  // "When you talk to X (phase >= 10000): runs Ev_m01_0015; ..."
    std::string describe(const std::vector<ZaGroup> &groups) const;
    std::string describe(const ZaCmd &c) const;

private:
    bool loaded_ = false;
    std::vector<ZaTrigger> triggers_;
    std::vector<ZaPhase> phases_;
    std::vector<ZaQuest> quests_;
    std::map<std::string, std::vector<uint32_t>> runs_;  // (event -> triggers running it)
};

ZaEvents &za_events();  // (the open game's)
const char *za_kind_name(uint32_t kind);  // (nullptr: not worked out)
const char *za_cmd_name(uint32_t id);

}  // namespace ls
