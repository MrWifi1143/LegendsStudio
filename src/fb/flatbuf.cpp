#include "flatbuf.h"

namespace ls::fb {

Table Table::at(Buf b, size_t pos) {
    Table t;
    t.b = b;
    if (pos + 4 > b.n) return t;
    int32_t so = b.at<int32_t>(pos);
    long long vt = (long long)pos - so;
    if (vt < 0 || (size_t)vt + 4 > b.n) return t;
    t.pos = pos, t.vt = (size_t)vt, t.vt_len = b.at<uint16_t>(t.vt);
    t.ok = t.vt_len >= 4 && t.vt + t.vt_len <= b.n;
    return t;
}

Table Table::table(int i) const {
    uint16_t o = field_off(i);
    if (!o) return Table{};
    size_t p = pos + o;
    return at(b, p + b.at<uint32_t>(p));
}

Vec Table::vec(int i) const {
    Vec v;
    uint16_t o = field_off(i);
    if (!o) return v;
    size_t p = pos + o;
    p += b.at<uint32_t>(p);
    if (p + 4 > b.n) return v;
    v.b = b, v.count = b.at<uint32_t>(p), v.pos = p + 4;
    return v;
}

std::string_view Table::string(int i) const {
    uint16_t o = field_off(i);
    if (!o) return {};
    size_t p = pos + o;
    p += b.at<uint32_t>(p);
    uint32_t len = b.at<uint32_t>(p);
    if (p + 4 > b.n || len > b.n - p - 4) return {};
    return std::string_view((const char *)b.p + p + 4, len);
}

Table Table::nested(int i) const {
    Vec v = vec(i);
    if (!v || !v.bytes_ok()) return Table{};
    return Table::root(Buf{v.bytes(), v.count});
}

Table Vec::table(uint32_t i) const {
    size_t p = pos + 4 * (size_t)i;
    return Table::at(b, p + b.at<uint32_t>(p));
}

std::string_view Vec::string(uint32_t i) const {
    size_t p = pos + 4 * (size_t)i;
    p += b.at<uint32_t>(p);
    uint32_t len = b.at<uint32_t>(p);
    if (p + 4 > b.n || len > b.n - p - 4) return {};
    return std::string_view((const char *)b.p + p + 4, len);
}

}  // namespace ls::fb
