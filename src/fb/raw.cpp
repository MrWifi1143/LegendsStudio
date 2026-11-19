#include "raw.h"

#include <algorithm>
#include <vector>

namespace ls::fb {

static size_t raw_align(size_t n) {  // (an inline value's alignment from its size: the largest power of two in it, up to 8)
    size_t a = 1;
    while (a < 8 && n % (a * 2) == 0) a *= 2;
    return a;
}

NodeP raw_read(const Table &t, const RawShape &shape) {
    NodeP n = node();
    if (!t.ok) return n;
    size_t tsize = t.b.at<uint16_t>(t.vt + 2);
    std::vector<std::pair<uint16_t, int>> offs;  // (offset in the table, field)
    for (int i = 0; i < t.nfields(); i++)
        if (uint16_t o = t.field_off(i)) offs.push_back({o, i});
    std::sort(offs.begin(), offs.end());
    for (size_t k = 0; k < offs.size(); k++) {
        auto [o, id] = offs[k];
        size_t end = k + 1 < offs.size() ? offs[k + 1].first : std::max<size_t>(tsize, o);
        auto it = shape.kind.find(id);
        if (it == shape.kind.end()) {  // an inline value: its bytes as they are
            size_t sz = end - o;
            if (!sz || t.pos + end > t.b.n) continue;
            n->scalar(id, t.b.p + t.pos + o, sz, raw_align(sz));
            continue;
        }
        static const RawShape none;
        auto si = shape.sub.find(id);
        const RawShape &sub = si == shape.sub.end() ? none : si->second;
        switch (it->second) {
        case 's': n->string(id, std::string(t.string(id))); break;
        case 't': n->table(id, raw_read(t.table(id), sub)); break;
        case 'T': {
            Vec v = t.vec(id);
            std::vector<NodeP> ts;
            for (uint32_t i = 0; i < v.count && v.fits(4); i++) ts.push_back(raw_read(v.table(i), sub));
            n->tables(id, std::move(ts));
            break;
        }
        case 'S': {
            Vec v = t.vec(id);
            std::vector<std::string> ss;
            for (uint32_t i = 0; i < v.count && v.fits(4); i++) ss.emplace_back(v.string(i));
            n->strings(id, std::move(ss));
            break;
        }
        case 'e': {
            Vec v = t.vec(id);
            int e = shape.elem.count(id) ? shape.elem.at(id) : 4;
            if (!v.fits((size_t)e)) n->elems(id, nullptr, 0, (size_t)e, raw_align((size_t)e));
            else n->elems(id, v.bytes(), v.count, (size_t)e, raw_align((size_t)e));
            break;
        }
        default: break;
        }
    }
    return n;
}

Field *raw_field(WNode &n, int id) {
    for (Field &f : n.fields)
        if (f.id == id) return &f;
    return nullptr;
}

void raw_set(WNode &n, Field f) {
    if (Field *x = raw_field(n, f.id)) *x = std::move(f);
    else n.fields.push_back(std::move(f));
}

void raw_erase(WNode &n, int id) {
    n.fields.erase(std::remove_if(n.fields.begin(), n.fields.end(), [&](const Field &f) { return f.id == id; }), n.fields.end());
}

}  // namespace ls::fb
