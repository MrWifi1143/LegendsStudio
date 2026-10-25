// Legends: Z-A's event scripts (docs/za-events-research.md section 1): Haxe compiled to Lua 5.4, every identifier an
// FNV-1a 64 hash in upper-case hex - classes "C" + hash("<package>.<Class>") (events: "event_ik.Ev_m01_0015"), members
// "S" (static) / "F" (method) + hash("<name>"), natives "c" / "f" + 8 hex digits (the exe's, not recovered).
//   script/lua/bin/release/event_ik/event_ik.blua  every event's class, one chunk (entry: the method mainBody)
//   script/lua/bin/release/main/main.blua          the framework: commands, natives, and the factory - an if-chain
//                                                  event name -> <class>.new() (CC02AF3675D71B096.Create)
// The names come back by hashing candidates: the factory's event names, every string constant of both chunks (and
// the identifiers inside them), a short built-in list; what no candidate hashes to stays as it is.
#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../vfs/game.h"
#include "luadec54.h"

namespace ls {

struct ZaLuaEvent { std::string name, cls; };  // (the factory's: event name, its class id "C...")

// an event's methods and their statements with the values in them (the Events panel's "Edit values", zalua ks)
struct ZaScriptFn { std::string title; std::vector<int> path; };  // ("function Ev_x:mainBody()"; event_ik's function)
struct ZaScriptListing {
    std::vector<ZaScriptFn> fns;
    std::map<std::vector<int>, std::vector<LuaStmt>> stmts;  // (each method's and the functions inside them, by path)
    struct Row { const LuaStmt *st = nullptr; int depth = 0; std::string head; };  // (st null: a heading)
    std::vector<Row> rows() const;  // (in order: each method's heading, its statements, the functions inside it)
};
std::string za_value_text(const LuaConst &c);  // (a value as zalua ks prints it: a Lua literal)
// a value typed as text, for the place of the value cur (a string stays a string; a number with a '.' / 'e': a float)
bool za_parse_value(const LuaConst &cur, const std::string &text, LuaConst &v, std::string &err);

struct ZaLuaStats {
    size_t classes = 0, classes_named = 0, classes_hashed = 0;  // (ids; named: by the factory or a hash; hashed: verified)
    size_t members = 0, members_named = 0;
    size_t natives = 0, natives_named = 0;                      // (c... / f... ids)
    size_t class_refs = 0, class_refs_named = 0, member_refs = 0, member_refs_named = 0, native_refs = 0, native_refs_named = 0;  // (uses: a function's constants)
    size_t events = 0, events_found = 0;  // (the factory's; with their class in event_ik)
};

class ZaLua {
public:
    bool load(Game &g, std::string &err);  // (once per game)
    bool loaded() const { return loaded_; }
    const std::vector<ZaLuaEvent> &events() const { return events_; }
    const ZaLuaEvent *event(const std::string &name) const;
    // an id's name: classes their short name ("Ev_m01_0015"), members theirs; "" unknown
    std::string name(const std::string &id) const;
    std::string full_name(const std::string &id) const;  // (classes: with the package, "event_ik.Ev_m01_0015")
    const std::map<std::string, std::string> &names() const { return names_; }  // (id -> full name: all found)
    // the event's class (an event name, a class id or name) decompiled, names resolved: mainBody first, then its other
    // methods; all: also the constructor's (new, super)
    std::string script(const std::string &event, bool all = false) const;
    ZaScriptListing listing(const std::string &event, bool all = false) const;  // (the same methods, statement by statement)
    // editing event_ik's values (the whole chunk is one file): a value changed (lua54_set_const), kept until save
    bool set_value(const LuaKRef &r, const LuaConst &v, std::string &err);
    bool value(const LuaKRef &r, LuaConst &v) const { return lua54_value(ev_, r, v); }
    bool dirty() const { return dirty_; }
    bool save(Game &g, std::string &err);  // (event_ik.blua written into the mod)
    // an event_ik function as it is / put back (undo: a method's function before and after an edit)
    // code editing: a method's body as Lua to edit (its registers declared local; ids shown by name only where the
    // name leads back to that one id - the rest stay ids), head its title; "" when the event has no such method
    std::string method_code(const std::string &event, const std::string &method, std::string *head = nullptr) const;
    int method_fn(const std::string &event, const std::string &method) const;  // (its event_ik function; -1 none)
    std::vector<std::string> methods(const std::string &event) const;  // (their names as method_code takes them: mainBody first)
    // the framework's functions the events call (Commands.ShowMessage...), as code writes them, and how many calls each
    std::vector<std::pair<std::string, int>> commands() const;
    // the method's body replaced by source, compiled by Lua 5.4: names turned back into their ids, the chunk's locals
    // it reads (the method's upvalues, any register of the chunk's main function its methods keep) found again, every
    // field it reads or calls checked to be one the game has. False (err: the compiler's message, the line in source)
    bool set_method_code(const std::string &event, const std::string &method, const std::string &source, std::string &err);
    // a new event: a copy of event (its class's every function, the class id inside renamed) under name - its class
    // built at the end of event_ik's main function as Haxe builds one, and name added to main.blua's factory (first),
    // so a trigger running name makes it. Then edited like any other. False (err) when name is taken or not a name
    bool new_event(const std::string &event, const std::string &name, std::string &err);
    // (undo: both chunks as they were / are)
    struct Snapshot { Lua54Proto ev, main; bool main_dirty = false; };
    Snapshot snapshot() const { return Snapshot{ev_, main_, main_dirty_}; }
    void restore(const Snapshot &s);
    const Lua54Proto *function(int fn) const { return fn >= 0 && fn < (int)ev_.protos.size() ? &ev_.protos[(size_t)fn] : nullptr; }
    void restore_function(int fn, const Lua54Proto &p);
    void reset() { *this = ZaLua(); }  // (another mod opened: read again on next use)
    int serial() const { return serial_; }  // (which reading of the chunk: undo steps of an earlier one do nothing)
    std::vector<Lua54Member> members_of(const std::string &cls) const;  // (event_ik's, in the order they're set)
    ZaLuaStats stats() const;
    const Lua54Proto &events_chunk() const { return ev_; }
    const Lua54Proto &main_chunk() const { return main_; }

private:
    void reindex();  // (the events, members, names: read again from the chunks)
    bool main_dirty_ = false;
    void build_names();
    // a member's title, upvalue and parameter names (as script() writes it)
    std::string method_head(const std::string &cn, const Lua54Member &m, std::vector<std::string> &ups, std::vector<std::string> &params) const;
    bool dirty_ = false;
    int serial_ = 0;
    void combine_names(const std::set<std::string> &ids, const std::set<std::string> &wide);  // (S / F ids still unnamed: names made of parts)
    bool loaded_ = false;
    Lua54Proto ev_, main_;
    std::vector<Lua54Proto> more_;  // (the other chunks: main_dynamic, dll_util)
    std::vector<ZaLuaEvent> events_;
    std::map<std::string, size_t> event_at_;           // (event name -> events_)
    std::map<std::string, std::string> names_;         // (id -> full name)
    std::map<std::string, size_t> refs_;               // (id -> functions using it)
    std::vector<Lua54Member> ev_members_, main_members_;
    std::map<std::string, std::vector<size_t>> by_class_;  // (class id -> ev_members_)
    std::map<int, std::string> reg_names_;                 // (event_ik's main function: registers holding Haxe's classes)
    // code editing's names: an id's name where it maps back to that id alone (not a literal key too); and back
    void code_names(std::map<std::string, std::string> &to_name, std::map<std::string, std::string> &to_id, std::set<std::string> &lits) const;
    // the chunk's main function's registers its methods keep, by the name a method's code calls them (rN, or reg_names_)
    std::map<std::string, int> chunk_locals() const;
    mutable std::map<std::string, std::string> code_to_name_, code_to_id_;
    mutable std::set<std::string> code_lits_;
};

ZaLua &za_lua();  // (the open game's)
// the event's script as readable text (ZaLua::script, loaded on first use); an error line when it can't
std::string za_event_script(Game &g, const std::string &event);
std::string za_script_aliases(const std::string &text, bool *used = nullptr);  // (Commands / Sound / Message for their class ids)

}  // namespace ls
