// A FlatBuffer table copied into builder nodes (fb/builder.h) by a shape that names its offset fields (strings,
// tables, lists); every other field is kept as its raw inline bytes, their sizes taken from the table's layout (the
// gap to the next field). A file can then be written again with entries added or changed, and whatever the editor
// doesn't understand of it stays as it was. Used for the Trinity skeletons (.trskl) and meshes (.trmsh) when a model
// gets new bones.
#pragma once
#include <map>

#include "builder.h"
#include "flatbuf.h"

namespace ls::fb {

struct RawShape {
    // field -> 's' string, 't' table, 'T' list of tables, 'S' list of strings, 'e' list of inline elements (structs or
    // scalars, elem bytes each); fields not named are inline values
    std::map<int, char> kind;
    std::map<int, int> elem;
    std::map<int, RawShape> sub;  // ('t' / 'T': the shape of those tables)
    RawShape &str(int f) { kind[f] = 's'; return *this; }
    RawShape &tab(int f, const RawShape &s = {}) { kind[f] = 't', sub[f] = s; return *this; }
    RawShape &tabs(int f, const RawShape &s = {}) { kind[f] = 'T', sub[f] = s; return *this; }
    RawShape &strs(int f) { kind[f] = 'S'; return *this; }
    RawShape &elems(int f, int size) { kind[f] = 'e', elem[f] = size; return *this; }
};

NodeP raw_read(const Table &t, const RawShape &shape);

// (a node's field by id: nullptr when absent; set replaces it or adds it)
Field *raw_field(WNode &n, int id);
void raw_set(WNode &n, Field f);
void raw_erase(WNode &n, int id);

}  // namespace ls::fb
