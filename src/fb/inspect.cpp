#include "inspect.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace ls::fb {

static bool printable(std::string_view s) {
    if (s.empty() || s.size() > 4096) return false;
    for (unsigned char c : s) if (c < 0x20 || c > 0x7e) return false;
    return true;
}

static Node table_node(Buf b, size_t pos, int depth, size_t max_items);

// a 4-byte field at abs position p that may be an offset: what it points at, or false
static bool offset_node(Buf b, size_t p, int depth, size_t max_items, Node &out) {
    uint32_t rel = b.at<uint32_t>(p);
    if (!rel || rel & 3 || p + rel + 4 > b.n) return false;
    size_t t = p + rel;
    uint32_t len = b.at<uint32_t>(t);
    if (len < b.n - t - 4) {  // string: len chars + NUL
        std::string_view s((const char *)b.p + t + 4, len);
        if (len >= 2 && t + 4 + len < b.n && b.p[t + 4 + len] == 0 && printable(s)) { out.value = "\"" + std::string(s) + "\""; return true; }
    }
    Table tb = Table::at(b, t);
    if (tb.ok && tb.vt_len <= 4 + 2 * 64 && depth > 0) {
        out = table_node(b, t, depth - 1, max_items);
        return true;
    }
    if (len && len < 1000000 && t + 4 + (uint64_t)len <= b.n) {  // vector: of offsets (tables / strings) or of scalars
        out.value = "vector [" + std::to_string(len) + "]";
        bool offs = (uint64_t)len * 4 <= b.n - t - 4;
        for (size_t i = 0; i < len && i < max_items && depth > 0; i++) {
            Node k;
            k.label = "[" + std::to_string(i) + "]";
            if (!(offs && offset_node(b, t + 4 + 4 * i, depth - 1, max_items, k))) {
                char v[64];
                std::snprintf(v, sizeof v, "%u (0x%08x)", b.at<uint32_t>(t + 4 + 4 * i), b.at<uint32_t>(t + 4 + 4 * i));
                k.value = v;
            }
            out.kids.push_back(std::move(k));
        }
        return true;
    }
    return false;
}

static Node table_node(Buf b, size_t pos, int depth, size_t max_items) {
    Node n;
    Table t = Table::at(b, pos);
    n.value = "table, " + std::to_string(t.nfields()) + " fields";
    std::vector<std::pair<uint16_t, int>> offs;  // field offset, index
    for (int i = 0; i < t.nfields(); i++) if (uint16_t o = t.field_off(i)) offs.push_back({o, i});
    std::sort(offs.begin(), offs.end());
    // inline size of the table (vtable's second u16)
    uint16_t tsize = b.at<uint16_t>(t.vt + 2);
    for (size_t k = 0; k < offs.size(); k++) {
        uint16_t o = offs[k].first;
        int size = (int)((k + 1 < offs.size() ? offs[k + 1].first : tsize) - o);
        Node f;
        f.label = "field " + std::to_string(offs[k].second);
        size_t p = pos + o;
        char v[96];
        if (size >= 4 && size < 8 && offset_node(b, p, depth, max_items, f)) {
            f.label = "field " + std::to_string(offs[k].second);
        } else if (size >= 8) {
            uint64_t x = b.at<uint64_t>(p);
            double d;
            std::memcpy(&d, &x, 8);
            std::snprintf(v, sizeof v, "u64 %llu (0x%016llx)", (unsigned long long)x, (unsigned long long)x);
            f.value = v;
        } else if (size >= 4) {
            uint32_t x = b.at<uint32_t>(p);
            float fl;
            std::memcpy(&fl, &x, 4);
            std::snprintf(v, sizeof v, "u32 %u / i32 %d / f32 %g", x, (int32_t)x, fl);
            f.value = v;
        } else if (size >= 2) {
            std::snprintf(v, sizeof v, "u16 %u", b.at<uint16_t>(p));
            f.value = v;
        } else {
            std::snprintf(v, sizeof v, "u8 %u", b.at<uint8_t>(p));
            f.value = v;
        }
        n.kids.push_back(std::move(f));
    }
    return n;
}

Node inspect(const uint8_t *p, size_t n, int max_depth, size_t max_items) {
    Buf b{p, n};
    Table root = Table::root(b);
    if (!root.ok) return Node{"root", "not a FlatBuffer (no valid root table)", {}};
    Node r = table_node(b, root.pos, max_depth, max_items);
    r.label = "root";
    return r;
}

}  // namespace ls::fb
