// A minimal FlatBuffers writer: a table tree described in memory, serialised front to back (each table's vtable
// just before it, children after their parent so every offset points forward, as the format wants). Used where a
// file is rebuilt with new sizes (a model's vertex and index buffers).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls::fb {

struct WNode;
using NodeP = std::shared_ptr<WNode>;

struct Field {
    enum Kind { Scalar, Table, Tables, Bytes, String, Elems, Strings } kind = Scalar;
    int id = 0;
    std::vector<uint8_t> raw;  // Scalar: the value's bytes (an inline struct too); Bytes: the vector's contents
    size_t align = 1;          // Scalar: its alignment; Bytes: the data's (16 for vertex data)
    NodeP table;
    std::vector<NodeP> tables;
    std::string str;
    std::vector<std::string> strs;  // Strings
    size_t elem = 1;                // Elems: each element's size (raw holds count * elem bytes, aligned to align)
};

struct WNode {  // (a table being written)
    std::vector<Field> fields;
    WNode &u8(int id, uint8_t v) { return scalar(id, &v, 1); }
    WNode &u32(int id, uint32_t v) { return scalar(id, &v, 4); }
    WNode &f32(int id, float v) { return scalar(id, &v, 4); }
    WNode &u64(int id, uint64_t v) { return scalar(id, &v, 8); }
    WNode &scalar(int id, const void *p, size_t n, size_t align = 0);
    WNode &table(int id, NodeP t);
    WNode &tables(int id, std::vector<NodeP> ts);
    WNode &bytes(int id, const uint8_t *p, size_t n, size_t align = 16);
    WNode &string(int id, const std::string &s);
    WNode &elems(int id, const uint8_t *p, size_t count, size_t elem, size_t align);  // a vector of scalars / structs
    WNode &strings(int id, std::vector<std::string> ss);
};

inline NodeP node() { return std::make_shared<WNode>(); }

// the whole buffer: root offset, then the tables
ls::Bytes build(const WNode &root);

}  // namespace ls::fb
