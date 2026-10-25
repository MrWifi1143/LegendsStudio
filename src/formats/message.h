// Game Freak message files (both Legends games): <name>.dat holds the lines, <name>.tbl ("AHTB") their labels.
//   .dat: u16 sections (1), u16 lines, u32 section size, u32 key (0), u32 section offset; section: u32 size, per line
//   {u32 offset (from the section), u16 length (UTF-16 units, with the terminator), u16 flags}, then the lines, each
//   aligned to 4 and encrypted: unit k of line i XORed with a key starting at 0x7C89 + 0x2983 * i, rotated left by 3
//   after each unit. 0x10 starts a control code: [0x10, n, n words].
//   .tbl: "AHTB", u32 count, per label {u64 FNV-1a 64 of the label, u16 length with its NUL, the label}; a last
//   "..._max" label follows the lines.
// Lines are edited as text: control codes written [VAR 0114 01DA], line breaks as real ones.
// A spoken line's name box: its [VAR 0114 n] (Arceus: line n of common/namelist.dat, "Laventon" 5); a line without
// one shows none (or the last name shown, in a window kept open).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <map>

#include "../vfs/game.h"

namespace ls {

struct MsgLine {
    std::string label;  // ("" when the .tbl has none for it)
    uint64_t hash = 0;
    uint16_t flags = 0;
    uint16_t length = 0;  // (as stored: some lines keep zeros past their end, kept as long as the text fits)
    std::string text;
};

struct MsgFile {
    std::vector<MsgLine> lines;
    std::vector<std::pair<uint64_t, std::string>> extra_labels;  // (labels past the last line: "..._max")
    bool parse(const Bytes &dat, const Bytes *tbl, std::string &err);
    Bytes write_dat() const;
    Bytes write_tbl() const;
    int find(const std::string &label) const;
    int find(uint64_t hash) const;
};

// The message files being looked at or edited (the NPC panel, the Inspector), saved into the mod together
class MsgStore {
public:
    MsgFile *get(Game &g, const std::string &dat_path);  // (read once: the mod's copy when it has one)
    bool set(const std::string &dat_path, size_t line, const std::string &text);
    std::string text(const std::string &dat_path, size_t line) const;
    bool add_line(Game &g, const std::string &dat_path, const std::string &label, const std::string &text, uint16_t flags = 0);  // (a new label too)
    bool remove_line(const std::string &dat_path, const std::string &label);  // (undoing an added line)
    bool dirty() const;
    bool save(Game &g, std::string &err);
    void clear() { files_.clear(); }

private:
    struct Entry { MsgFile f; bool ok = false, dirty = false, labels = false; };
    std::map<std::string, Entry> files_;
};
MsgStore &messages();

// Arceus: the name box a line said by someone with that name label (a common/namelist.dat label hash) gets: its
// [VAR 0114 n] ("" when namelist has no such label)
std::string speaker_tag(Game &g, uint64_t name_label);

std::u16string msg_encode(const std::string &text);  // the editable text -> UTF-16 units (control codes included)
std::string msg_decode(const std::u16string &units);

}  // namespace ls
