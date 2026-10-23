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

struct Node;
using NodeP = std::shared_ptr<Node>;

struct Field {
    enum Kind { Scalar, Table, Tables, Bytes, String } kind = Scalar;
    int id = 0;
    std::vector<uint8_t> raw;  // Scalar: the value's bytes (an inline struct too); Bytes: the vector's contents
    size_t align = 1;          // Scalar: its alignment; Bytes: the data's (16 for vertex data)
    NodeP table;
    std::vector<NodeP> tables;
    std::string str;
};

struct Node {
    std::vector<Field> fields;
    Node &u8(int id, uint8_t v) { return scalar(id, &v, 1); }
    Node &u32(int id, uint32_t v) { return scalar(id, &v, 4); }
    Node &f32(int id, float v) { return scalar(id, &v, 4); }
    Node &u64(int id, uint64_t v) { return scalar(id, &v, 8); }
    Node &scalar(int id, const void *p, size_t n, size_t align = 0);
    Node &table(int id, NodeP t);
    Node &tables(int id, std::vector<NodeP> ts);
    Node &bytes(int id, const uint8_t *p, size_t n, size_t align = 16);
    Node &string(int id, const std::string &s);
};

inline NodeP node() { return std::make_shared<Node>(); }

// the whole buffer: root offset, then the tables
ls::Bytes build(const Node &root);

}  // namespace ls::fb
