// FlatBuffers reflection: the games ship binary schemas (.bfbs, "BFBS") beside many of their tables (Z-A:
// <table>_array.bfbs next to <table>_array.bin), with every type and field name. Parsed here into a Schema, which
// decodes a table file into named, typed values; scalars that are present in the file keep their byte position, so
// they can be changed in place (a value the file leaves at its default has no bytes to change).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "flatbuf.h"

namespace ls::fb {

enum class BaseType : uint8_t {
    None, UType, Bool, Byte, UByte, Short, UShort, Int, UInt, Long, ULong, Float, Double, String, Vector, Obj, Union, Array, Vector64
};
int scalar_size(BaseType t);  // 0 for non-scalars
const char *base_type_name(BaseType t);

struct RType {
    BaseType base = BaseType::None, element = BaseType::None;
    int index = -1;  // object / enum index for Obj, Union, enum-typed scalars
    uint16_t fixed_length = 0;
};

struct RField {
    std::string name;
    RType type;
    uint16_t id = 0, offset = 0;  // offset: in the vtable (tables) or in the struct (structs)
    int64_t def_int = 0;
    double def_real = 0;
    bool deprecated = false;
};

struct RObject {
    std::string name;
    std::vector<RField> fields;
    bool is_struct = false;
    uint32_t bytesize = 0, minalign = 1;
};

struct REnum {
    std::string name;
    std::vector<std::pair<int64_t, std::string>> values;
    std::vector<int> union_obj;  // (unions: each value's table, objects index; -1 none)
    bool is_union = false;
};

struct Schema {
    std::vector<RObject> objects;
    std::vector<REnum> enums;
    int root = -1;  // objects index
    bool parse(const uint8_t *p, size_t n, std::string &err);
    // a schema written out here, for tables the game ships none for (Arceus): "Root { 0 parts [Part] } Part { 0 name
    // string; 1 id u64; 4 items [Item] } ..." - tables only (the first is the root); field types bool, u8, i8, u16, i16,
    // u32, i32, u64, i64, f32, f64, string, a table's name, or [any of those]
    bool from_text(const std::string &text, std::string &err);
};

// A decoded value. Scalars carry where their bytes are (pos, -1: not in the file) so an editor can write them.
struct Value {
    std::string name;   // field name, or "[i]"
    std::string type;   // "u16", "string", "EncountData", "[EncountData] x 120" ...
    std::string text;   // the value as text (scalars, strings, enum names)
    BaseType scalar = BaseType::None;
    int64_t pos = -1;
    std::vector<Value> kids;
};

// The whole file under the schema's root table (vectors cut at max_items, for display)
Value decode(const Schema &s, const uint8_t *p, size_t n, size_t max_items = 100000);
std::string scalar_text(BaseType t, const uint8_t *p);
// Writes text as a scalar of type t at p (false: not a number of that type)
bool scalar_parse(BaseType t, const std::string &text, uint8_t *p);

}  // namespace ls::fb
