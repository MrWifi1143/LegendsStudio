// Z-A's cutscene timelines (ik_demo/**.trtml; docs/za-events-research.md, section 4): FlatBuffers without a schema -
// root {0 [track {0 name ("d035.Camera", "フェード"), 2 [lane {2 [clip {0 target, 1 command ("Fade/SetFadeIn",
// "Model/SetVisibility", "Animation/SetInt"...), 2 start frame, 3 end frame, 9 [param {0 name, 1 type}]}]}], 5 kind}],
// 1 length in frames, 6 [the demo scene], 7 [effect templates]}. A clip's frames edited in place.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct TlClip {
    std::string target, command;
    uint32_t start = 0, end = 0;
    size_t at_start = 0, at_end = 0;  // (where the frames sit in the file; 0 absent)
    std::vector<std::string> params;
};
struct TlTrack { std::string name; uint32_t kind = 0; std::vector<TlClip> clips; };
struct Timeline {
    uint32_t length = 0;
    std::vector<std::string> scenes, effects;
    std::vector<TlTrack> tracks;
    bool parse(const Bytes &b);
};

}  // namespace ls
