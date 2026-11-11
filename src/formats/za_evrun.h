// Playing a Z-A event in the editor: the game's event_ik chunk (Lua 5.4) run by the editor's Lua 5.4, the game's
// natives answered by stand-ins (formats/za_evrun.cpp)
#pragma once
#include <string>

#include "../core/bytes.h"

namespace ls {

// (research) main.blua and event_ik.blua run with stand-ins: what each returns, its top-level names
std::string za_ev_probe(const Bytes &main_chunk, const Bytes &events_chunk);

}  // namespace ls
