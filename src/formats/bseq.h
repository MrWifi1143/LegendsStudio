// Arceus's cutscene sequences: bin/demo/sequence/<demo>.bseq ("plays the cutscene d110"). Not FlatBuffers: "SESD",
// u32 4, u32 0, u32 its length in frames, u32 4, u32 the number of command types; then the types, {u64 id (a hash),
// u32 the size of its data}; then commands to the end (less a last u32), in frame order: u32 start frame, u32 end frame
// (= start: an instant), u32 track (what it acts on: 0 the cutscene, a model, an effect...), four {u64, u32} (all but
// one always 0), u64 its type, then that type's data (fixed sizes: strings in their own buffers - "data:/bin/...",
// "PLAY_D110_SE" - floats, ints). A track's first command with a span says what it is (a model's path, an effect's,
// the camera's); the ones after set its position, rotation, scale, animation... Every size is fixed: edits in place.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct BseqCmd {
    uint32_t start = 0, end = 0, track = 0;
    size_t at = 0;               // (its start frame's place in the file; end +4, track +8)
    uint64_t type = 0;
    size_t at_data = 0;          // (its data's)
    uint32_t size = 0;
    uint32_t fields[4] = {0, 0, 0, 0};
};

// a command's data as the editor shows it: runs of text (a NUL-ended string and its buffer) and 4-byte numbers
struct BseqPart {
    enum Kind { Text, Float, Int } kind = Int;
    size_t at = 0;    // (from the data's start)
    size_t len = 4;   // (a text: its whole buffer)
};

struct Bseq {
    uint32_t frames = 0;
    std::map<uint64_t, uint32_t> types;
    std::vector<BseqCmd> cmds;
    bool parse(const Bytes &file, std::string &err);
};

const char *bseq_type_name(uint64_t type);  // ("camera", "model", "effect", "sound"...: worked out from what they hold; "" not)
std::vector<BseqPart> bseq_parts(const uint8_t *data, uint32_t size);
std::string bseq_text(const uint8_t *data, const BseqPart &p);  // (a text part's string)
std::string bseq_summary(const uint8_t *data, uint32_t size);   // (its data in a line: its text, else its numbers)
// a part of a command's data set from text (a string: within its buffer, the rest zeros; a number), in place
bool bseq_set(Bytes &file, const BseqCmd &c, const BseqPart &p, const std::string &value, std::string &err);
void bseq_set_frames(Bytes &file, const BseqCmd &c, uint32_t start, uint32_t end);
// commands added and taken out (the header counts neither them nor their bytes): a copy of command i put just after it
// (track: the copy's, -1 the same) - its index; command i out; track t's every command copied as a new track (the
// first number no track has from 1000 on, or as given) - that track, -1 when it has none
int bseq_duplicate(Bytes &file, int i, int track = -1);
bool bseq_remove(Bytes &file, int i);
int bseq_duplicate_track(Bytes &file, uint32_t track, int new_track = -1);

}  // namespace ls
