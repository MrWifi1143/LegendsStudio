// A FlatBuffer table file as an editable tree, by its reflection schema (Z-A's .bfbs): read whole, changed (strings,
// values the file left at their defaults, rows added to or removed from vectors), and written again with the
// builder. Whatever the schema describes is kept; fields it doesn't name are lost (the games' schemas name them all).
// Changed values that were in the file are written back in place instead, the rest of its bytes as they were (the
// games' loaders may expect their own layout: Z-A's took a rebuilt encount table only sometimes).
#pragma once
#include <string>
#include <vector>

#include "builder.h"
#include "reflection.h"

namespace ls::fb {

struct DVal {
    enum Kind { None, Scalar, String, Struct, Table, Vector } kind = None;
    BaseType base = BaseType::None;  // Scalar: its type; Vector: the element type
    int obj = -1;                    // Struct / Table (and a vector's tables / structs): objects index
    Bytes raw;                       // Scalar / Struct bytes
    int64_t src = -1;                // (their offset in the file read: written back there when nothing else changed)
    std::string str;
    std::vector<std::pair<uint16_t, DVal>> fields;  // Table: (field id, value), only what's present
    std::vector<DVal> items;                         // Vector
    DVal *field(uint16_t id);
    const DVal *field(uint16_t id) const;
};

struct Doc {
    const Schema *schema = nullptr;
    DVal root;
    Bytes src;              // the file read
    bool reshaped = false;
    int unknown = 0;        // (fields the file has that the schema doesn't name: lost by a rewrite - don't, then)  // (a string, a vector or an absent field changed: written with the builder, else in place)
    bool read(const Schema &s, const uint8_t *p, size_t n, std::string &err);
    Bytes write() const;
    // a value by a path of field names and indices ("values/3/root/12/assetId"); create: absent table fields made
    DVal *at(const std::string &path, bool create = false);
    // the field of a table (by name), and its schema entry
    const RField *field_of(const DVal &table, const std::string &name) const;
    bool set_string(const std::string &path, const std::string &v);
    bool set_scalar(const std::string &path, const std::string &text);  // (made when the file left it at its default)
    bool duplicate(const std::string &vector_path, size_t index);  // a copy of item index right after it
    bool remove(const std::string &vector_path, size_t index);
    int append(const std::string &vector_path);  // a new, empty item (a table, a "" string, a 0) at the end; its index
    std::string get_string(const std::string &path) const;
};

}  // namespace ls::fb
