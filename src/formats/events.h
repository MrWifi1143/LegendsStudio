// Arceus's events, as the editor shows them:
//   scripts  bin/haxe/release/event/<name>.blua - Lua 5.3 bytecode from Haxe (formats/luadec): one class per event
//            (Ev_main_014200: the story's, numbered by the story phase they belong to; ev_subNNN_NNNN: requests; named
//            ones), its methods PreBody / Body / ... calling the game's commands (FieldObjectCommand.FObjMove,
//            CameraCommand.EvCameraMove, PlannerCommandUtility.plc_ChrMsg ...) - each file also carries the whole
//            command library, left out of the view.
//   triggers bin/event/event_progress/trigger/*.bin {0 [{0 where {0 kind, 2 name (a pos zone, an NPC...), 3, 4},
//            1 [condition {0 kind, 1 (u64 | [string]), 2 work ("WPHA_STORY"), 3 from, 4 to}],
//            2 [action {0 kind, 1 [string]: the script to run and where ("Ev_main_014800_talk_result", "pos")}]}]}
//   zones    bin/field/param/placement/<area>/pos/pos.bin {0 [{0 name, 2 [variant {2 work, 3 from, 4 to, 7 position,
//            8 rotation, 9 scale}], 5 6 7 the box's size}]}: where triggers fire
//   paths    bin/field/param/placement/<area>/path/path.bin {0 [{0 name, 2 [point {7 position, 8 rotation}]}]}
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct EvCond {
    uint64_t kind = 0;
    std::string work, from, to;      // (a story range: WPHA_STORY 14900 - 14930)
    std::vector<std::string> args;   // (the other kind: flag names...)
    uint64_t value = 0;              // (field 1 as a u64: a name's FNV hash, see EventData::name)
    std::string text() const;
};

struct EvAction {
    uint64_t kind = 0;
    std::vector<std::string> args;
    std::string script() const;  // (the event script it runs, "" if none)
};

struct EvTrigger {
    std::string file;               // "trigger_map_area01"
    uint64_t where_kind = 0;
    std::string where, where2, where3;
    std::vector<EvCond> conds;
    std::vector<EvAction> actions;
};

struct EvZone {
    std::string name;
    struct Variant { EvCond when; float pos[3] = {0, 0, 0}, rot[3] = {0, 0, 0}; };
    std::vector<Variant> variants;
    float size[3] = {1, 1, 1};
};

struct EvPath {
    std::string name;
    std::vector<std::array<float, 3>> points;
};

struct EvScript {
    std::string name, path;  // "ev_main_014200", its .blua
    int phase = -1;          // (the story's: its number)
    std::string group;       // "Story", "Requests", "Other"
};

class EventData {
public:
    bool load(Game &g, std::string &err);  // scripts and triggers (once per game)
    const std::vector<EvScript> &scripts() const { return scripts_; }
    const std::vector<EvTrigger> &triggers() const { return triggers_; }
    std::vector<const EvTrigger *> triggers_of(const std::string &script) const;  // (the triggers that run it)
    std::vector<const EvTrigger *> triggers_at(const std::string &where) const;   // (a zone's / an NPC's)
    const std::vector<EvZone> &zones(Game &g, const std::string &area);
    const std::vector<EvPath> &paths(Game &g, const std::string &area);
    // the event's own code (its class's methods), readable: the command library left out, name hashes shown as their
    // names, the frame waits as Wait(n)
    const std::string &script_text(Game &g, const std::string &name);
    std::string area_of(const std::string &script) const;  // (from its triggers' files: "ha_area01", "" unknown)
    // what a kind hash does, as worked out from the triggers using it ("" unknown): where "you enter the zone",
    // condition "story phase", action "runs the script"...
    static const char *where_kind(uint64_t k);
    static const char *cond_kind(uint64_t k);
    static const char *action_kind(uint64_t k);
    std::string name(uint64_t fnv) const;  // (a hashed name, from every string of the triggers and scripts; "#hex" unknown)
    std::string describe(const EvTrigger &t) const;  // ("When you enter pos_area00_050 (story 10000): runs Ev_main_010000; ...")
    std::string line_text(Game &g, const std::string &label);
    std::vector<std::string> users(const std::string &name) const;  // (the events whose scripts name it: an NPC, a zone...)
    std::string next_of(const std::string &script) const;         // (what follows it: an event run after it, else the story's next)  // (a message label's English text: msg_ev000040_talk_01; "" unknown)

private:
    bool loaded_ = false;
    std::vector<EvScript> scripts_;
    std::vector<EvTrigger> triggers_;
    std::string area_of(const std::string &script, int depth) const;
    std::map<std::string, std::vector<EvZone>> zones_;
    std::map<std::string, std::vector<EvPath>> paths_;
    std::map<std::string, std::string> text_;
    std::map<uint64_t, std::string> names_;
    std::map<std::string, std::vector<int>> users_;  // (a string -> the scripts holding it, those it's particular to)
    std::map<std::string, std::vector<std::string>> users_names_;
    std::map<uint64_t, std::pair<std::string, size_t>> lines_;  // (label hash -> message file, line)
    bool lines_read_ = false;
};

EventData &event_data();
std::string haxe_pretty(const std::string &decompiled, const std::string &cls);  // (class cls's methods out of a whole decompiled script)
std::string script_class(const std::string &name);        // "ev_main_014200" -> "Ev_main_014200"

}  // namespace ls
