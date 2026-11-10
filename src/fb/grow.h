// A FlatBuffer's list of tables grown by copies of some of its entries, without knowing its whole schema: the game's
// buffer is kept byte for byte, and in front of it go a new root (a copy of the old one), the longer list (the old
// entries pointed at where they are, then the copies) and the copies themselves. Offsets only point forward, so
// everything new comes first; the old data shifts as a block, which its own (relative) offsets don't mind.
// What a copy gets of its own is said by a shape: its offset fields are kept pointing at the old data (shared) unless
// the shape copies them too (a table, a list of tables, a list of strings), so a copy can be edited apart from what
// it was copied from - its strings by EventData::set_string's append, its numbers in place.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls::fb {

struct GrowShape {
    std::set<int> strs;               // string fields: copied (an edit in place mustn't change the original's too)
    std::set<int> share;              // offset fields kept pointing at the old data (lists, tables left shared)
    std::map<int, GrowShape> deep;    // fields copied too: a table (copied with that shape), or a list
    bool list = false;                // (deep: the field is a list - of tables, each copied with this shape's elem)
    bool strings = false;             // (deep list: of strings - the list and its strings copied)
    bool scalars = false;             // (deep list: of 4-byte numbers - copied as they are)
};                                    // (a deep list of tables: each table copied with this same shape's share / deep)

// a step down from a table: its field (a table), or with index >= 0 that entry of its field (a list of tables)
struct Step { int field; int index = -1; };

// root field vf (a list of tables) with copies of entries idx added at its end; copies gets the copies' table
// positions in out
bool grow(const Bytes &in, int vf, const std::vector<uint32_t> &idx, const GrowShape &shape, Bytes &out,
          std::vector<size_t> &copies, std::string &err, const Bytes *extra = nullptr, const std::vector<int> &path = {});
// (path: the list is in a table below the root - root.path[0].path[1]... - each table on the way copied, its other
// fields kept pointing at the old data)
// (extra: a buffer of new tables - fb::build of a root whose field 0 lists them - appended after the copies, as a
// block: its own offsets are relative, so it can go anywhere after the list pointing at it)

// the same for a list further down, steps going through lists' entries too (a timeline's clips: track i -> lane j ->
// its clips): each table and list on the way copied, the rest of each kept pointing at the old data
bool grow_at(const Bytes &in, const std::vector<Step> &path, int vf, const std::vector<uint32_t> &idx, const GrowShape &shape,
             Bytes &out, std::vector<size_t> &copies, std::string &err, const Bytes *extra = nullptr);

// root field vf (a list of tables) without its entry idx, in place: the later entries' offsets moved one slot down
// (each 4 more: an offset is from its own slot), the count one less. The entry's data stays in the file, unreferenced
bool remove_entry(Bytes &b, int vf, uint32_t idx, std::string &err);
// the same for a list further down (path as grow_at's)
bool remove_at(Bytes &b, const std::vector<Step> &path, int vf, uint32_t idx, std::string &err);

// the string an offset slot points at changed: in its place when no longer (the file otherwise unchanged), else the
// new string appended at the end and the slot pointed at it (a forward offset from anywhere before)
bool set_string(Bytes &b, size_t slot, const std::string &v);

}  // namespace ls::fb
