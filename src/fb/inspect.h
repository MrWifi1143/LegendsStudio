// A schema-less look into a FlatBuffer: each table field's bytes guessed as a scalar, a string, a vector or a child
// table from the layout alone (field sizes from the gaps between field offsets, offsets that land on valid objects).
// For browsing unknown files; the format editors use real field meanings.
#pragma once
#include <string>
#include <vector>

#include "flatbuf.h"

namespace ls::fb {

struct Node {
    std::string label, value;  // "field 3", "string \"pm0025\"" ...
    std::vector<Node> kids;
};

Node inspect(const uint8_t *p, size_t n, int max_depth = 6, size_t max_items = 64);

}  // namespace ls::fb
