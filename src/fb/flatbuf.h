// A minimal FlatBuffers reader (no generated code, no schema): tables, vectors, strings and scalars by field index,
// every access bounds-checked. The games' data is almost all FlatBuffers without file identifiers.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

#include "../core/bytes.h"

namespace ls::fb {

struct Buf {
    const uint8_t *p = nullptr;
    size_t n = 0;
    template <class T> T at(size_t off) const { return rd<T>(p, n, off); }
};

struct Vec {
    Buf b;
    size_t pos = 0;  // first element
    uint32_t count = 0;
    explicit operator bool() const { return b.p != nullptr; }
    template <class T> T scalar(uint32_t i) const { return b.at<T>(pos + (size_t)i * sizeof(T)); }
    struct Table table(uint32_t i) const;   // (a vector of tables: offsets)
    std::string_view string(uint32_t i) const;
    const uint8_t *bytes() const { return pos <= b.n ? b.p + pos : nullptr; }  // (a [ubyte] vector)
    bool bytes_ok() const { return pos <= b.n && count <= b.n - pos; }
    bool fits(size_t elem) const { return pos <= b.n && count <= (b.n - pos) / elem; }  // (count elements in the buffer)
};

struct Table {
    Buf b;
    size_t pos = 0, vt = 0;
    uint16_t vt_len = 0;
    bool ok = false;
    static Table at(Buf b, size_t pos);
    static Table root(Buf b) { return at(b, b.at<uint32_t>(0)); }
    int nfields() const { return vt_len >= 4 ? (vt_len - 4) / 2 : 0; }
    uint16_t field_off(int i) const { return ok && 4 + 2 * i < vt_len ? b.at<uint16_t>(vt + 4 + 2 * i) : 0; }
    bool has(int i) const { return field_off(i) != 0; }
    template <class T> T scalar(int i, T def = T()) const {
        uint16_t o = field_off(i);
        return o ? b.at<T>(pos + o) : def;
    }
    Table table(int i) const;
    Vec vec(int i) const;
    std::string_view string(int i) const;
    // a [ubyte] field holding a nested FlatBuffer (Trinity scenes): its root table
    Table nested(int i) const;
};

}  // namespace ls::fb
