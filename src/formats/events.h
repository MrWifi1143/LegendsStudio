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
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "../vfs/game.h"
#include "luadec.h"
#include "npc.h"

namespace ls {

struct EvCond {
    uint64_t kind = 0;
    std::string work, from, to;      // (a story range: WPHA_STORY 14900 - 14930)
    std::vector<std::string> args;   // (the other kind: flag names...)
    uint64_t value = 0;              // (field 1 as a u64: a name's FNV hash, see EventData::name)
    size_t at_work = 0, at_from = 0, at_to = 0;  // (where those strings' offsets are in the file: 0 absent)
    size_t at_kind = 0, at_value = 0;            // (its kind's slot, its comparison's: 0 absent / a list)
    std::string text() const;
};

struct EvAction {
    uint64_t kind = 0;
    size_t at_kind = 0;  // (its slot: what it does, editable in place)
    std::vector<std::string> args;
    std::vector<size_t> at_args;
    std::string script() const;  // (the event script it runs, "" if none)
};

struct EvTrigger {
    std::string file;               // "trigger_map_area01"
    std::string path;               // (its file)
    uint32_t entry = 0;             // (its place in its file's list)
    size_t at_where = 0, at_where_kind = 0;
    uint64_t where_kind = 0;
    std::string where, where2, where3;
    std::vector<EvCond> conds;
    std::vector<EvAction> actions;
};

// a story phase (bin/event/event_progress/phase/phase_progress_table_story.bin): while WPHA_STORY is at it, once its
// conditions hold (the phase's event over: flag FEVE_EV012810_END) its actions run (flags, items, requests, the time)
// and the story moves on to the next phase
struct EvPhase {
    int phase = 0;
    uint32_t entry = 0;   // (its place in the phase table's list)
    size_t at_phase = 0;  // (the number's slot: 0 absent, i.e. phase 0)
    std::vector<EvCond> conds;
    std::vector<EvAction> actions;
};

struct EvZone {
    std::string name;
    uint32_t entry = 0;  // (its place in pos.bin's list)
    struct Variant { EvCond when; float pos[3] = {0, 0, 0}, rot[3] = {0, 0, 0}; size_t at_pos[3] = {0, 0, 0}; };
    std::string path;  // (its pos.bin)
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

// an event script being edited: its bytecode (as read, then changed), and its class's statements with the values in them
struct EvScriptEdit {
    std::string name, path;
    LuaProto code;
    LuaListing listing;
    std::vector<LuaMethod> methods;  // (the event class's own)
    bool dirty = false;
    std::map<std::string, std::string> sources;  // (method name -> the Lua source the user wrote for it, when any)
};

// a command a script's chunk defines (r20.MessageCommand.ChrMsgAuto = function(a0, a1, a2...)): what its code can call
struct EvCommandInfo {
    std::string cls, name;  // "MessageCommand", "ChrMsgAuto"
    int nparams = 0;
    bool varargs = false;
};

// a trigger to write: what starts it, its conditions (kind, comparison, work / from / to), its actions (kind, arguments)
// a walk route's options: lines said on the way (per point: said as the NPC sets off for it, an auto-advancing bubble
// while walking on; "" none), and the lines the NPC calls the player back with when they stray (real-time only):
// warn 0 none, 1 the intro's (Laventon's), 2 warn_text (4: going off, keep following, running ahead, stick close)
struct EvWalkOptions {
    bool run = false, realtime = true;
    std::vector<std::string> lines;
    int warn = 1;
    std::array<std::string, 4> warn_text;
    int style = 1;  // (the lines' window: 0 a dark box, 1 a speech bubble, 2 a shout)
    uint64_t speaker = 0;  // (Arceus: the NPC's name, a namelist label hash - its lines' name box; 0 none)
};

struct EvTriggerDef {
    uint64_t where_kind = 0;
    std::string where;
    struct Cond { uint64_t kind = 0xcbf29ce484222645ull, op = 0xcbf29ce484222645ull; std::string work, from, to; };
    struct Act { uint64_t kind = 0; std::vector<std::string> args; };
    std::vector<Cond> conds;
    std::vector<Act> actions;
};

class EventData {
public:
    bool load(Game &g, std::string &err);  // scripts and triggers (once per game)
    const std::vector<EvScript> &scripts() const { return scripts_; }
    const std::vector<EvTrigger> &triggers() const { return triggers_; }
    std::vector<const EvTrigger *> triggers_of(const std::string &script) const;  // (the triggers that run it)
    std::vector<const EvTrigger *> triggers_at(const std::string &where) const;   // (a zone's / an NPC's)
    const std::vector<EvZone> &zones(Game &g, const std::string &area);
    std::vector<EvPhase> &phases(Game &g);  // (the story's, in order)
    int phase_index(Game &g, const std::string &script);  // (the phase an event belongs to: its END flag's, else by number; -1)
    std::string describe(const EvPhase &p) const;          // ("moves on when flag FEVE_EV012810_END is set: sets flag ...")
    static const char *phase_path() { return "bin/event/event_progress/phase/phase_progress_table_story.bin"; }
    const std::vector<EvPath> &paths(Game &g, const std::string &area);
    // the event's own code (its class's methods), readable: the command library left out, name hashes shown as their
    // names, the frame waits as Wait(n)
    const std::string &script_text(Game &g, const std::string &name);
    std::string area_of(const std::string &script) const;  // (from its triggers' files: "ha_area01", "" unknown)
    // what a kind hash does, as worked out from the triggers using it ("" unknown): where "you enter the zone",
    // condition "story phase", action "runs the script"...
    static const char *kind_id(uint64_t k);     // (the game's own name for a kind: "pos_enter"; "" not known)
    static const char *compare_op(uint64_t v);  // (a condition's comparison: "=", "!=", ">=", "<=", "between")
    static const char *where_kind(uint64_t k);
    static const char *cond_kind(uint64_t k);
    static const char *action_kind(uint64_t k);
    std::string name(uint64_t fnv) const;  // (a hashed name, from every string of the triggers and scripts; "#hex" unknown)
    std::string describe(const EvTrigger &t) const;  // ("When you enter pos_area00_050 (story 10000): runs Ev_main_010000; ...")
    std::string line_text(Game &g, const std::string &label);
    // a trigger's string changed (where it applies, a condition's range, an action's argument): the string at that
    // offset slot of its file, the new one appended and pointed at (the rest of the file as it was); s updated too
    bool set_trigger_string(EvTrigger &t, size_t slot, std::string &s, const std::string &v) { return set_string(t.path, slot, s, v); }
    bool set_string(const std::string &file, size_t slot, std::string &s, const std::string &v);  // (any event file read here: a zone's too)
    bool set_float(const std::string &file, size_t at, float v);  // (a value the file has, in place: a zone's position)
    bool set_u64(const std::string &file, size_t at, uint64_t v);  // (a kind: what starts a trigger, in place)
    bool set_phase_number(EvPhase &p, int v);  // (a story phase's number: what WPHA_STORY becomes when the story reaches it)
    EvZone *zone_mut(Game &g, const std::string &area, const std::string &name);
    // a script's values, editable: the copy kept for it (nullptr: no such script)
    EvScriptEdit *script_edit(Game &g, const std::string &name);
    EvScriptEdit *script_edit_existing(const std::string &name) { auto it = edits_.find(name); return it == edits_.end() ? nullptr : &it->second; }
    // a value of it changed (in place, or a constant of its own when others share it); the listing and text follow
    bool set_value(EvScriptEdit &e, const LuaKRef &r, const LuaConst &v, std::string &err);
    const LuaConst *value(const EvScriptEdit &e, const LuaKRef &r) const;
    // ---- the script editor: a method of the script written as Lua and compiled into its bytecode
    // the commands its own chunk defines (each script carries only the commands it uses), by class then name
    std::vector<EvCommandInfo> script_commands(Game &g, const std::string &script);
    // the method's code compiled from source and put in its place (the wrapper: a0 / self the event, H("name") a name
    // hash, r20.<Class>.<Command>(...) the commands, _ENV for _G and coroutine; Body ends with return 0). The source is
    // kept in e.sources and saved beside the mod. err: Lua's message, its line the source's own
    bool set_method_source(Game &g, const std::string &script, const std::string &method, const std::string &source, std::string &err);
    // the user's source for it (own = true), else a starter: its decompiled statements as comments, then return 0
    std::string method_source(Game &g, const std::string &script, const std::string &method, bool &own);
    const LuaProto *method_code(const EvScriptEdit &e, const std::string &method) const;  // (its function; nullptr no such method)
    // a method's code and source put back (undo / redo): own false - no source of the user's
    void restore_method(EvScriptEdit &e, const std::string &method, const LuaProto &code, const std::string &source, bool own);
    std::string sources_dir(const Game &g) const;  // (<mods>/<name>/legends-studio/scripts, beside the mod's romfs; "" no mod)
    bool line_ref(Game &g, const std::string &label, std::string &file, size_t &line);  // (a message label's file and line)
    bool dirty() const {
        if (!dirty_.empty()) return true;
        for (const auto &[k, e] : edits_) if (e.dirty) return true;
        return false;
    }
    bool save(Game &g, std::string &err);  // (the changed trigger files into the mod)
    EvTrigger *trigger_mut(const EvTrigger *t) { return const_cast<EvTrigger *>(t); }
    std::vector<std::string> users(const std::string &name) const;  // (the events whose scripts name it: an NPC, a zone...)
    std::string next_of(const std::string &script) const;         // (what follows it: an event run after it, else the story's next)  // (a message label's English text: msg_ev000040_talk_01; "" unknown)

    // ---- new things: copies grown into the game's files (fb::grow: theirs kept as they were), then edited
    // a trigger like t, in t's file: the copy's index in triggers() (-1: not added). Pointers into triggers() go stale
    int add_trigger(const EvTrigger &t, std::string &err);
    int add_phase(Game &g, int like, std::string &err);  // (a phase like phases()[like], numbered just after it)
    // removals (the entry taken out of its file's list; undone by restore_file with the bytes from before):
    // the flags the story has set and cleared by the time it reaches story: every phase before it, in number order (the
    // order the game goes through them), its flag_set / flag_reset actions - name -> 1 / 0, the last one winning
    std::map<std::string, int> story_flags(Game &g, int story);
    bool remove_trigger(const EvTrigger &t, std::string &err);
    bool remove_phase(Game &g, int k, std::string &err);                                     // (phases()[k])
    bool remove_zone(Game &g, const std::string &area, const std::string &name, std::string &err);  // (its triggers stay: see triggers_at)
    // a trigger written as said - any conditions and actions - added to trigger_global.bin (built, then grown in after
    // the file's own). Its index in triggers() (-1 none)
    int add_own_trigger(Game &g, const EvTriggerDef &d, std::string &err);
    static const char *own_trigger_path() { return "bin/event/event_progress/trigger/trigger_global.bin"; }
    // a new trigger zone in area at pos (a copy of one of the area's, always there): its name ("" not added)
    // (base: the new name's start, a number added - "" the editor's own pos_<area>_new_)
    std::string add_zone(Game &g, const std::string &area, const float pos[3], std::string &err, const std::string &base = "");
    // a new trigger in area's trigger file: when you enter the zone / talk to the NPC where, someone (npc, "" none)
    // says a new line (label new in the area's message file, text) - no condition. Its index in triggers() (-1 none)
    // (speaker: the NPC's name, a namelist label hash - the line's name box; 0 none)
    int add_message_trigger(Game &g, const std::string &area, bool talk, const std::string &where, const std::string &npc,
                            const std::string &text, std::string &label, std::string &err, uint64_t speaker = 0);
    // a new event script: a copy of from's under name ("ev_mod_0001": its class Ev_mod_0001), registered with the
    // game's script list (bin/event/script_id_record_release.bin) - then edited like any
    bool new_script(Game &g, const std::string &from, const std::string &name, std::string &err);
    // a new event script making npc walk through the points (x y z each; run: running), one after another - the game's
    // navigator finds the way between them over the navmesh (FObjMove, then FObjMoveWait). Its Body is compiled from
    // Lua source by the editor's Lua 5.3 into a copy of EmptyEvent, using the command package that one's Body uses
    // realtime: as a real-time event (the intro's Laventon walk, Ev_main_001225): the player keeps control and follows;
    // the NPC waits for them to catch up and calls them back if they stray (its lines: Laventon's). Its trigger has to
    // start it with call_real_time_event (then finish_real_time_event), not call_event
    bool new_walk_event(Game &g, const std::string &name, const std::string &npc, const std::vector<std::array<float, 3>> &pts,
                        bool run, std::string &err, bool realtime = false);
    bool new_walk_event(Game &g, const std::string &name, const std::string &npc, const std::vector<std::array<float, 3>> &pts,
                        const EvWalkOptions &o, std::string &err);
    // a whole event file's bytes put back (undoing an addition): its triggers / phases read again
    void restore_file(const std::string &file, const Bytes &b);
    void note_line(const std::string &label, const std::string &file, size_t line) { lines_[fnv1a64(label)] = {file, line}; }  // (a line added)
    void note_name(const std::string &n) { names_.emplace(fnv1a64(n), n); }  // (a new name, known by its hash)
    const Bytes *file_bytes(const std::string &file) const { auto it = trig_bytes_.find(file); return it == trig_bytes_.end() ? nullptr : &it->second; }

private:
    void parse_triggers(const std::string &file);
    void parse_phases();
    void after_load(Game &g, std::string &err);
    void relist(EvScriptEdit &e);                   // (its code changed: listing, methods, the readable view again; dirty)
    void load_sources(const Game &g, EvScriptEdit &e);  // (the user's saved sources for its methods, from sources_dir)
    bool loaded_ = false;
    std::vector<EvScript> scripts_;
    std::vector<EvTrigger> triggers_;
    // (triggers_of's index: each action argument, lowercased, and its prefixes ending before a '_' -> the triggers
    // naming it, in order; rebuilt after the triggers or a string of theirs changed)
    mutable std::unordered_map<std::string, std::vector<uint32_t>> by_arg_;
    mutable bool by_arg_ok_ = false;
    std::string area_of(const std::string &script, int depth) const;
    std::map<std::string, std::vector<EvZone>> zones_;
    std::map<std::string, std::vector<EvPath>> paths_;
    std::vector<EvPhase> phases_;
    bool phases_read_ = false;
    std::map<std::string, std::string> text_;
    std::map<uint64_t, std::string> names_;
    std::map<std::string, Bytes> trig_bytes_;  // (the trigger files as read, then as edited)
    std::map<std::string, EvScriptEdit> edits_;
    std::set<std::string> dirty_;
    std::map<std::string, std::vector<int>> users_;  // (a string -> the scripts holding it, those it's particular to)
    std::map<std::string, std::vector<std::string>> users_names_;
    std::map<uint64_t, std::pair<std::string, size_t>> lines_;  // (label hash -> message file, line)
    bool lines_read_ = false;
};

EventData &event_data();
std::string haxe_pretty(const std::string &decompiled, const std::string &cls);  // (class cls's methods out of a whole decompiled script)
bool lua_compile(const std::string &src, LuaProto &out, std::string &err);  // (Lua source to bytecode, read back: the editor's Lua 5.3)
// a method's source (lua_editable's, or the user's) in the chunk the editor compiles it in: r20 the command package,
// self an alias of a0, H("x") a name hash - the compiled function is chunk.protos[0], its upvalues r20 / _ENV
std::string lua_method_chunk(const std::string &src);
std::string script_class(const std::string &name);
// at a story point (StoryState: WPHA_STORY, the flags it has set): whether an Arceus condition holds - the story value
// by its comparison, a flag, a side request (not taken yet); the rest (Pokedex, the party, items...) count as met
bool ev_cond_holds(const EvCond &c, const StoryState &s);        // "ev_main_014200" -> "Ev_main_014200"
std::string haxe_pretty_line(const std::string &line);    // (one decompiled line, readable: names for hashes, no module prefixes)
std::vector<std::pair<uint64_t, std::string>> where_kinds();
std::vector<std::pair<uint64_t, std::string>> action_kinds();  // (what a trigger or a phase can do, for a choice)
uint64_t kind_by_id(const std::string &id);  // ("flag_set" -> its hash; 0 unknown)  // (the kinds of trigger start the editor knows, for a choice)

}  // namespace ls
