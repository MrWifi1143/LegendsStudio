#include "builder.h"

#include <algorithm>
#include <cstring>

namespace ls::fb {

WNode &WNode::scalar(int id, const void *p, size_t n, size_t align) {
    Field f;
    f.kind = Field::Scalar, f.id = id, f.align = align ? align : std::min<size_t>(n, 8);
    f.raw.assign((const uint8_t *)p, (const uint8_t *)p + n);
    fields.push_back(std::move(f));
    return *this;
}

WNode &WNode::table(int id, NodeP t) {
    Field f;
    f.kind = Field::Table, f.id = id, f.table = std::move(t);
    fields.push_back(std::move(f));
    return *this;
}

WNode &WNode::tables(int id, std::vector<NodeP> ts) {
    Field f;
    f.kind = Field::Tables, f.id = id, f.tables = std::move(ts);
    fields.push_back(std::move(f));
    return *this;
}

WNode &WNode::bytes(int id, const uint8_t *p, size_t n, size_t align) {
    Field f;
    f.kind = Field::Bytes, f.id = id, f.align = align;
    f.raw.assign(p, p + n);
    fields.push_back(std::move(f));
    return *this;
}

WNode &WNode::string(int id, const std::string &s) {
    Field f;
    f.kind = Field::String, f.id = id, f.str = s;
    fields.push_back(std::move(f));
    return *this;
}

WNode &WNode::elems(int id, const uint8_t *p, size_t count, size_t elem, size_t align) {
    Field f;
    f.kind = Field::Elems, f.id = id, f.elem = elem, f.align = std::max<size_t>(align, 1);
    f.raw.assign(p, p + count * elem);
    fields.push_back(std::move(f));
    return *this;
}

WNode &WNode::strings(int id, std::vector<std::string> ss) {
    Field f;
    f.kind = Field::Strings, f.id = id, f.strs = std::move(ss);
    fields.push_back(std::move(f));
    return *this;
}

namespace {

struct Writer {
    ls::Bytes out;
    void pad_to(size_t a) { while (out.size() % a) out.push_back(0); }
    void put32(size_t at, uint32_t v) { std::memcpy(out.data() + at, &v, 4); }
    size_t str(const std::string &s) {
        pad_to(4);
        size_t at = out.size();
        out.resize(at + 4 + s.size() + 1, 0);
        put32(at, (uint32_t)s.size());
        std::memcpy(out.data() + at + 4, s.data(), s.size());
        return at;
    }
    // an offset field at `slot` pointing at `target` (which comes later)
    void link(size_t slot, size_t target) { put32(slot, (uint32_t)(target - slot)); }

    size_t table(const WNode &n) {
        // layout: soffset, then the fields largest first (natural alignment), offsets as 4 bytes
        struct Slot { const Field *f; size_t size, align, at; };
        std::vector<Slot> slots;
        int max_id = -1;
        for (const Field &f : n.fields) {
            size_t sz = f.kind == Field::Scalar ? f.raw.size() : 4, al = f.kind == Field::Scalar ? f.align : 4;
            slots.push_back({&f, sz, al, 0});
            max_id = std::max(max_id, f.id);
        }
        std::stable_sort(slots.begin(), slots.end(), [](const Slot &a, const Slot &b) { return a.align > b.align; });
        size_t pos = 4;  // (relative to the table start, which is aligned to 8)
        for (Slot &s : slots) {
            pos = (pos + s.align - 1) / s.align * s.align;
            s.at = pos;
            pos += s.size;
        }
        size_t tsize = (pos + 3) / 4 * 4;
        // the vtable: u16 size, u16 table size, u16 per field; placed so the table after it lands on 8
        size_t vsize = 4 + 2 * (size_t)(max_id + 1);
        size_t vt = out.size();
        size_t t = (vt + vsize + 7) / 8 * 8;
        vt = t - vsize;
        out.resize(t + tsize, 0);
        uint16_t vs = (uint16_t)vsize, ts = (uint16_t)tsize;
        std::memcpy(out.data() + vt, &vs, 2), std::memcpy(out.data() + vt + 2, &ts, 2);
        for (const Slot &s : slots) {
            uint16_t o = (uint16_t)s.at;
            std::memcpy(out.data() + vt + 4 + 2 * s.f->id, &o, 2);
        }
        int32_t so = (int32_t)(t - vt);
        std::memcpy(out.data() + t, &so, 4);
        for (const Slot &s : slots)
            if (s.f->kind == Field::Scalar) std::memcpy(out.data() + t + s.at, s.f->raw.data(), s.f->raw.size());
        // the children, after
        for (const Slot &s : slots) {
            const Field &f = *s.f;
            size_t slot = t + s.at;
            switch (f.kind) {
            case Field::Scalar: break;
            case Field::Table: link(slot, table(*f.table)); break;
            case Field::String: {
                pad_to(4);
                size_t at = out.size();
                uint32_t len = (uint32_t)f.str.size();
                out.resize(at + 4 + len + 1, 0);
                put32(at, len);
                std::memcpy(out.data() + at + 4, f.str.data(), len);
                link(slot, at);
                break;
            }
            case Field::Bytes: {
                size_t a = std::max<size_t>(f.align, 4);
                while ((out.size() + 4) % a) out.push_back(0);
                size_t at = out.size();
                out.resize(at + 4 + f.raw.size(), 0);
                put32(at, (uint32_t)f.raw.size());
                if (!f.raw.empty()) std::memcpy(out.data() + at + 4, f.raw.data(), f.raw.size());
                link(slot, at);
                break;
            }
            case Field::Elems: {
                size_t a = std::max<size_t>(f.align, 4);
                while ((out.size() + 4) % a) out.push_back(0);
                size_t at = out.size();
                out.resize(at + 4 + f.raw.size(), 0);
                put32(at, (uint32_t)(f.raw.size() / std::max<size_t>(f.elem, 1)));
                if (!f.raw.empty()) std::memcpy(out.data() + at + 4, f.raw.data(), f.raw.size());
                link(slot, at);
                break;
            }
            case Field::Strings: {
                pad_to(4);
                size_t at = out.size();
                out.resize(at + 4 + 4 * f.strs.size(), 0);
                put32(at, (uint32_t)f.strs.size());
                link(slot, at);
                for (size_t i = 0; i < f.strs.size(); i++) link(at + 4 + 4 * i, str(f.strs[i]));
                break;
            }
            case Field::Tables: {
                pad_to(4);
                size_t at = out.size();
                out.resize(at + 4 + 4 * f.tables.size(), 0);
                put32(at, (uint32_t)f.tables.size());
                link(slot, at);
                for (size_t i = 0; i < f.tables.size(); i++) link(at + 4 + 4 * i, table(*f.tables[i]));
                break;
            }
            }
        }
        return t;
    }
};

}  // namespace

ls::Bytes build(const WNode &root) {
    Writer w;
    w.out.resize(4, 0);
    w.link(0, w.table(root));
    w.pad_to(4);
    return std::move(w.out);
}

}  // namespace ls::fb
