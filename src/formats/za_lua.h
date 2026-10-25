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
    std::vector<Lua54Member> members_of(const std::string &cls) const;  // (event_ik's, in the order they're set)
    ZaLuaStats stats() const;
    const Lua54Proto &events_chunk() const { return ev_; }
    const Lua54Proto &main_chunk() const { return main_; }

private:
    void build_names();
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
};

ZaLua &za_lua();  // (the open game's)
// the event's script as readable text (ZaLua::script, loaded on first use); an error line when it can't
std::string za_event_script(Game &g, const std::string &event);

}  // namespace ls
