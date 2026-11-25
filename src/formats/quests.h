// Arceus's requests (quests): bin/event/event_progress/quest_list_sub.bin / quest_list_main.bin, one entry each
//   {0 category (FNV "sub" / "main"), 1 FNV of its name ("sub_001": what the triggers' quest_start / quest_progress_set /
//    quest_end and quest_progress_condition name), 2 its number, 4 its title's label hash (common/questlist_*.dat:
//    msg_questlist_questname_<name>), 5 its client's (common/namelist.dat), and per stage - lists of one length -
//    8 the stage's progress value (1 open, 10 / 20 ... its steps, 255 done), 6 [actions done then: rewards...],
//    7 [the condition it opens on], 9 [{0 its outline's label hash}], 10 [the condition its step is done on],
//    11 [{0 its objective's label hash}: "Show Marli a Starly."], 12 [the map marker {0 FNV target name, 1 FNV area}]}.
// Its description: script/quest_borad.dat quest_desc_<name>. A request's progress is set by triggers (quest_start
// <name> TRUE: 10, quest_progress_set <name> <value> True, quest_end <name> TRUE: 255).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "../vfs/game.h"
#include "events.h"
#include "../fb/flatbuf.h"

namespace ls {

struct QuestStage {
    uint32_t value = 0;
    size_t at_value = 0;
    uint64_t objective = 0, outline = 0;    // (label hashes)
    size_t at_objective = 0, at_outline = 0;
    uint64_t marker = 0, marker_area = 0;   // (FNV of the target's name, of its area)
    size_t at_marker = 0, at_marker_area = 0;
    std::vector<EvAction> rewards;          // (what's done when it's reached)
    EvCond opens, done;                     // (field 7's, field 10's)
};

struct Quest {
    std::string file;      // quest_list_sub.bin / quest_list_main.bin
    std::string name;      // "sub_001" ("#hash" when not known)
    uint64_t name_hash = 0;
    uint32_t entry = 0;    // (its place in its file's list)
    uint32_t number = 0;
    size_t at_number = 0, at_name = 0, at_title = 0, at_client = 0;
    uint64_t title = 0, client = 0;
    std::vector<QuestStage> stages;
    bool main() const { return file.find("_main") != std::string::npos; }
    std::string text_file() const { return main() ? "bin/message/English/common/questlist_main.dat" : "bin/message/English/common/questlist_sub.dat"; }
};

class QuestData {
public:
    bool load(Game &g, std::string &err);
    std::vector<Quest> &quests() { return quests_; }
    std::string text(Game &g, const Quest &q, uint64_t label_hash, bool client = false);  // (its title / an objective...)
    std::string description(Game &g, const Quest &q);  // (quest_borad.dat quest_desc_<name>; "" none)
    // a line changed: the text behind that label hash (in the request's message file, namelist for its client)
    bool set_text(Game &g, const Quest &q, uint64_t label_hash, const std::string &text, bool client = false);
    // a new request, a copy of like: named name, numbered number, its title, and every stage's texts its own lines
    // (copies of like's, then changed) - opening always (its first stage's condition none). Its index in quests()
    int add(Game &g, int like, const std::string &name, uint32_t number, const std::string &title, std::string &err);
    bool set_value(Quest &q, size_t stage, uint32_t v);   // (a stage's progress value, in place)
    bool set_reward_arg(Quest &q, size_t stage, size_t action, size_t arg, const std::string &v);  // (a reward's argument)
    bool set_marker(Quest &q, size_t stage, const std::string &target, const std::string &area);  // (by name: hashed)
    bool set_client(Game &g, Quest &q, const std::string &name);  // (a client name of its own: a new namelist line)
    // the request's rows (its per-stage lists 6, 7, 9, 10, 11, 12 and its values 8) made values.size() long: row 0 as it
    // was, every other row a copy of an empty template row (7, 10: no condition; 11: an objective label; 6: a reward
    // with two strings; 12: a marker), the values those given. A Quest made by add() only (its lists its own)
    bool set_rows(Game &g, const std::string &name, const std::vector<uint32_t> &values, std::string &err);
    bool set_row_label(Quest &q, size_t row, bool outline, uint64_t label_hash);  // (a row's objective / outline label)
    // a row of its reward list (6): kind (item_add, a text row 0xf01ae79b0514be34, or the empty FNV of "") and its strings
    // (at most as many as the row has: a row copied from row 0 has two)
    bool set_reward(Quest &q, size_t row, uint64_t kind, const std::vector<std::string> &args);
    int find(const std::string &name) const;  // (its index in quests(), -1 none)
    // a line of a message file: set when its label is there, else added
    static bool put_line(Game &g, const std::string &dat_path, const std::string &label, const std::string &text);
    std::vector<const EvTrigger *> triggers(Game &g, const Quest &q);  // (the triggers that start / move / end it or test it)
    bool dirty() const { return dirty_[0] || dirty_[1]; }
    bool save(Game &g, std::string &err);
    const Bytes &bytes(int f) const { return bytes_[f]; }
    void restore(Game &g, int f, const Bytes &b);  // (undoing an addition)
    bool remove(Game &g, const Quest &q, std::string &err);  // (out of its file's list; the triggers naming it stay)
    int file_index(const Quest &q) const { return q.main() ? 1 : 0; }

private:
    void parse(Game &g, int f);
    fb::Table entry_table(const Quest &q) const;
    bool loaded_ = false;
    Bytes bytes_[2];
    bool dirty_[2] = {false, false};
    std::vector<Quest> quests_;
};

QuestData &quest_data();
uint64_t quest_hash(const std::string &s);  // (FNV-1a 64)

}  // namespace ls
