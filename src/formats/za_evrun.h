// Playing a Z-A event in the editor: the game's own Lua 5.4 chunks (main.blua: the framework and its commands,
// event_ik.blua: every event's class) run by the editor's Lua 5.4 (third_party/lua54), the game's natives answered by
// stand-ins, the commands the editor can show (characters placed, walked, turned, shown and hidden; the event camera;
// the lines said; fades; waits) replaced with the host's (formats/evrun.h EvHost, the same one Arceus's events use).
//   The event is made as the game makes it (the factory CC02AF3675D71B096.Create(name) -> <class>.new()); OnCreate
//   then mainBody run in a coroutine, one game frame (1/30 s) per yield - the framework's own frame wait
//   (CC6FE82819C6E1D55.S12F63EE47FFCB183, Commands.S12F63EE47FFCB183). A command the editor doesn't do runs the game's
//   own code against the stand-ins; one still waiting after 3 seconds (on something the editor never answers) is cut
//   short, noted, and the event goes on.
#pragma once
#include <map>
#include <string>

#include "../core/bytes.h"
#include "evrun.h"

namespace lua54 {
struct lua_State;
}

namespace ls {

// (research) main.blua and event_ik.blua run with stand-ins: what each returns, its top-level names
std::string za_ev_probe(const Bytes &main_chunk, const Bytes &events_chunk);

class ZaEventRun : public EvRunner {
public:
    ~ZaEventRun() override;
    // event: its name ("Ev_m02_0050"); cls: its class id ("C5C524A999F01E7D5", when the factory doesn't know it)
    // names: id -> name (ZaLua::names), for the notes of what the editor didn't do
    bool start(const Bytes &main_chunk, const Bytes &events_chunk, const std::string &event, const std::string &cls, EvHost *host,
               std::string &err, const std::map<std::string, std::string> *names = nullptr);
    bool frame() override;
    const std::string &error() const override { return err_; }
    long frames() const override { return frames_; }

private:
    lua54::lua_State *L_ = nullptr, *co_ = nullptr;
    bool done_ = false;
    long frames_ = 0;
    std::string err_;
};

}  // namespace ls
