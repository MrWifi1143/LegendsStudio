#include "grow.h"

#include <cstring>

namespace ls::fb {

namespace {

struct Grower {
    const Bytes &in;
    std::vector<uint8_t> f;                                  // (what goes in front of the old buffer)
    std::vector<std::pair<size_t, size_t>> to_old;           // (a uoffset in f -> an old position)
    std::vector<std::pair<size_t, size_t>> vt_old;           // (a table in f -> its old vtable)
    std::string err;

    uint32_t u32(size_t o) const { uint32_t v; std::memcpy(&v, in.data() + o, 4); return v; }
    int32_t i32(size_t o) const { int32_t v; std::memcpy(&v, in.data() + o, 4); return v; }
    uint16_t u16(size_t o) const { uint16_t v; std::memcpy(&v, in.data() + o, 2); return v; }
    void put32(size_t at, uint32_t v) { std::memcpy(f.data() + at, &v, 4); }
    void align(size_t a, size_t r = 0) { while (f.size() % a != r % a) f.push_back(0); }

    // a field's offset target when it looks like one (inside the buffer, 4-aligned): else 0 (a number)
    size_t target(size_t slot) const {
        if (slot & 3) return 0;  // (an offset's slot is 4-aligned: a byte or a short field isn't one)
        uint32_t o = u32(slot);
        size_t t = slot + o;
        return o && !(o & 3) && t + 4 <= in.size() ? t : 0;
    }

    // a copy of the old string at t (its own: edits in place stay the copy's); its position in f
    size_t string(size_t t) {
        uint32_t n = u32(t);
        if (t + 4 + n >= in.size()) { err = "a string out of the file"; return 0; }
        align(4);
        size_t q = f.size();
        f.insert(f.end(), in.data() + t, in.data() + t + 4 + n + 1);
        return q;
    }

    // a copy of the old table at p, with what shape copies too; its position in f
    size_t table(size_t p, const GrowShape &sh) {
        if (p + 4 > in.size()) { err = "a table out of the file"; return 0; }
        size_t vt = p - i32(p);
        if (vt + 4 > in.size()) { err = "a vtable out of the file"; return 0; }
        uint16_t vsize = u16(vt), tsize = u16(vt + 2);
        if (vsize < 4 || p + tsize > in.size()) { err = "a bad vtable"; return 0; }
        align(8, p);  // (same alignment as before: its 8-byte fields stay aligned)
        size_t q = f.size();
        f.insert(f.end(), in.data() + p, in.data() + p + tsize);
        vt_old.push_back({q, vt});
        std::vector<std::pair<size_t, const GrowShape *>> later;  // (deep fields: copied after this table)
        for (int id = 0; 4 + 2 * id < vsize; id++) {
            uint16_t fo = u16(vt + 4 + 2 * id);
            if (!fo) continue;
            auto d = sh.deep.find(id);
            if (d != sh.deep.end() && target(p + fo)) later.push_back({fo, &d->second});
            else if (sh.strs.count(id) && target(p + fo)) later.push_back({fo, nullptr});
            else if (sh.share.count(id) && target(p + fo)) to_old.push_back({q + fo, target(p + fo)});
        }
        for (auto &[fo, dsh] : later) {
            size_t t = target(p + fo), at = q + fo, nq;
            if (!dsh) {  // (a string)
                nq = string(t);
                if (!err.empty()) return 0;
            } else if (dsh->list && dsh->scalars) {
                uint32_t n = u32(t);
                if (t + 4 + 4ull * n > in.size()) { err = "a list out of the file"; return 0; }
                align(4);
                nq = f.size();
                f.insert(f.end(), in.data() + t, in.data() + t + 4 + 4 * n);
            } else if (dsh->list) {
                uint32_t n = u32(t);
                if (t + 4 + 4ull * n > in.size()) { err = "a list out of the file"; return 0; }
                align(4);
                nq = f.size();
                f.resize(f.size() + 4 + 4 * n);
                put32(nq, n);
                std::vector<size_t> elems;
                for (uint32_t k = 0; k < n; k++) {
                    size_t e = t + 4 + 4 * k;
                    elems.push_back(e + u32(e));
                }
                for (uint32_t k = 0; k < elems.size(); k++) {
                    size_t c = dsh->strings ? string(elems[k]) : table(elems[k], *dsh);
                    if (!err.empty()) return 0;
                    put32(nq + 4 + 4 * k, (uint32_t)(c - (nq + 4 + 4 * k)));
                }
            } else {
                nq = table(t, *dsh);
                if (!err.empty()) return 0;
            }
            put32(at, (uint32_t)(nq - at));
        }
        return q;
    }
};

}  // namespace

bool grow(const Bytes &in, int vf, const std::vector<uint32_t> &idx, const GrowShape &shape, Bytes &out,
          std::vector<size_t> &copies, std::string &err, const Bytes *extra, const std::vector<int> &path) {
    std::vector<Step> steps;
    for (int f : path) steps.push_back({f, -1});
    return grow_at(in, steps, vf, idx, shape, out, copies, err, extra);
}

bool grow_at(const Bytes &in, const std::vector<Step> &path, int vf, const std::vector<uint32_t> &idx, const GrowShape &shape,
             Bytes &out, std::vector<size_t> &copies, std::string &err, const Bytes *extra) {
    Grower g{in, {}, {}, {}, {}};
    if (in.size() < 8) { err = "too small"; return false; }
    size_t root = g.u32(0);
    if (root + 4 > in.size()) { err = "no root"; return false; }
    // the root's offset, then the new root and each table down the path: every field kept pointing at the old data
    // but the next one down (and, at the end, the list)
    g.f.resize(4);
    size_t at = 0, nroot = 0, lfo = 0;
    for (size_t level = 0; level <= path.size(); level++) {
        int fid = level < path.size() ? path[level].field : vf;
        size_t rvt = root - g.i32(root);
        if (rvt + 4 > in.size()) { err = "a bad vtable"; return false; }
        uint16_t rvs = g.u16(rvt);
        lfo = 4 + 2 * fid < rvs ? g.u16(rvt + 4 + 2 * fid) : 0;
        if (!lfo) { err = level < path.size() ? "no table on the path" : "the table has no such list"; return false; }
        GrowShape rsh;
        for (int id = 0; 4 + 2 * id < rvs; id++) if (id != fid) rsh.share.insert(id);
        nroot = g.table(root, rsh);
        if (!g.err.empty()) { err = g.err; return false; }
        g.put32(at, (uint32_t)(nroot - at));
        if (level == path.size()) break;
        at = nroot + lfo;
        root = root + lfo + g.u32(root + lfo);
        if (root + 4 > in.size()) { err = "a table out of the file"; return false; }
        if (int ei = path[level].index; ei >= 0) {  // (an entry of a list: the list copied - its other entries pointing
            size_t ol = root;                       // at the old ones - and this entry's table copied next)
            uint32_t on = g.u32(ol);
            if ((uint32_t)ei >= on || ol + 4 + 4ull * on > in.size()) { err = "no such entry on the path"; return false; }
            g.align(4);
            size_t cl = g.f.size();
            g.f.resize(cl + 4 + 4 * on);
            g.put32(cl, on);
            g.put32(at, (uint32_t)(cl - at));
            for (uint32_t k = 0; k < on; k++)
                if (k != (uint32_t)ei) g.to_old.push_back({cl + 4 + 4 * k, ol + 4 + 4 * k + g.u32(ol + 4 + 4 * k)});
            at = cl + 4 + 4 * (size_t)ei;
            root = ol + 4 + 4 * (size_t)ei + g.u32(ol + 4 + 4 * (size_t)ei);
            if (root + 4 > in.size()) { err = "a table out of the file"; return false; }
        }
    }
    size_t list = root + lfo + g.u32(root + lfo);
    uint32_t n = g.u32(list);
    for (uint32_t i : idx) if (i >= n) { err = "no such entry"; return false; }
    // the list: the old entries, then the copies
    g.align(4);
    size_t nl = g.f.size();
    std::vector<size_t> extra_tables;  // (the new tables' places in extra)
    if (extra && extra->size() >= 8) {
        const Bytes &x = *extra;
        auto xu32 = [&x](size_t o) { uint32_t v; std::memcpy(&v, x.data() + o, 4); return v; };
        auto xi32 = [&x](size_t o) { int32_t v; std::memcpy(&v, x.data() + o, 4); return v; };
        size_t xr = xu32(0), xvt = xr - xi32(xr);
        uint16_t xfo;
        std::memcpy(&xfo, x.data() + xvt + 4, 2);
        size_t xl = xr + xfo + xu32(xr + xfo);
        for (uint32_t k = 0, xn = xu32(xl); k < xn; k++) extra_tables.push_back(xl + 4 + 4 * k + xu32(xl + 4 + 4 * k));
    }
    size_t total = n + idx.size() + extra_tables.size();
    g.f.resize(g.f.size() + 4 + 4 * total);
    g.put32(nl, (uint32_t)total);
    g.put32(nroot + lfo, (uint32_t)(nl - (nroot + lfo)));
    for (uint32_t k = 0; k < n; k++) {
        size_t e = list + 4 + 4 * k;
        g.to_old.push_back({nl + 4 + 4 * k, e + g.u32(e)});
    }
    std::vector<size_t> made;
    for (size_t k = 0; k < idx.size(); k++) {
        size_t e = list + 4 + 4 * idx[k];
        size_t c = g.table(e + g.u32(e), shape);
        if (!g.err.empty()) { err = g.err; return false; }
        g.put32(nl + 4 + 4 * (n + k), (uint32_t)(c - (nl + 4 + 4 * (n + k))));
        made.push_back(c);
    }
    if (!extra_tables.empty()) {  // (the new tables: their buffer as a block, the list's last entries pointing into it)
        g.align(16);
        size_t base = g.f.size();
        g.f.insert(g.f.end(), extra->begin(), extra->end());
        for (size_t k = 0; k < extra_tables.size(); k++) {
            size_t at = nl + 4 + 4 * (n + idx.size() + k);
            g.put32(at, (uint32_t)(base + extra_tables[k] - at));
            made.push_back(base + extra_tables[k]);
        }
    }
    // the old buffer after it, as a block (16-aligned: its alignment kept)
    g.align(16);
    size_t shift = g.f.size();
    for (auto &[at, old] : g.to_old) g.put32(at, (uint32_t)(old + shift - at));
    for (auto &[at, vt] : g.vt_old) { int32_t so = (int32_t)((int64_t)at - (int64_t)(vt + shift)); std::memcpy(g.f.data() + at, &so, 4); }
    out.assign(g.f.begin(), g.f.end());
    out.insert(out.end(), in.begin(), in.end());
    copies = made;
    return true;
}

bool remove_entry(Bytes &b, int vf, uint32_t idx, std::string &err) { return remove_at(b, {}, vf, idx, err); }

bool remove_at(Bytes &b, const std::vector<Step> &path, int vf, uint32_t idx, std::string &err) {
    auto u32 = [&b](size_t o) { uint32_t v; std::memcpy(&v, b.data() + o, 4); return v; };
    auto put = [&b](size_t o, uint32_t v) { std::memcpy(b.data() + o, &v, 4); };
    if (b.size() < 8) { err = "too small"; return false; }
    size_t root = u32(0);
    if (root + 4 > b.size()) { err = "no root"; return false; }
    for (const Step &st : path) {  // (down to the table holding the list)
        int32_t vo;
        std::memcpy(&vo, b.data() + root, 4);
        size_t vt = root - vo;
        uint16_t vs = 0, fo = 0;
        if (vt + 4 <= b.size()) std::memcpy(&vs, b.data() + vt, 2);
        if (4 + 2 * st.field < vs) std::memcpy(&fo, b.data() + vt + 4 + 2 * st.field, 2);
        if (!fo) { err = "no table on the path"; return false; }
        root = root + fo + u32(root + fo);
        if (st.index >= 0) {
            if (root + 4 > b.size() || (uint32_t)st.index >= u32(root)) { err = "no such entry on the path"; return false; }
            root = root + 4 + 4 * (size_t)st.index + u32(root + 4 + 4 * (size_t)st.index);
        }
        if (root + 4 > b.size()) { err = "a table out of the file"; return false; }
    }
    int32_t so;
    std::memcpy(&so, b.data() + root, 4);
    size_t rvt = root - so;
    uint16_t rvs, lfo = 0;
    std::memcpy(&rvs, b.data() + rvt, 2);
    if (4 + 2 * vf < rvs) std::memcpy(&lfo, b.data() + rvt + 4 + 2 * vf, 2);
    if (!lfo) { err = "the table has no such list"; return false; }
    size_t list = root + lfo + u32(root + lfo);
    uint32_t n = list + 4 <= b.size() ? u32(list) : 0;
    if (idx >= n || list + 4 + 4ull * n > b.size()) { err = "no such entry"; return false; }
    for (uint32_t k = idx + 1; k < n; k++) put(list + 4 * k, u32(list + 4 + 4 * k) + 4);
    put(list, n - 1);
    return true;
}

bool set_string(Bytes &b, size_t slot, const std::string &v) {
    if (!slot || slot + 4 > b.size()) return false;
    uint32_t o, old;
    std::memcpy(&o, b.data() + slot, 4);
    size_t sp = slot + o;
    if (o && sp + 4 <= b.size()) {
        std::memcpy(&old, b.data() + sp, 4);
        if (v.size() <= old && sp + 4 + old < b.size()) {
            uint32_t len = (uint32_t)v.size();
            std::memcpy(b.data() + sp, &len, 4);
            std::memcpy(b.data() + sp + 4, v.data(), len);
            std::memset(b.data() + sp + 4 + len, 0, old - len + 1);
            return true;
        }
    }
    while (b.size() % 4) b.push_back(0);
    size_t at = b.size();
    uint32_t len = (uint32_t)v.size(), rel = (uint32_t)(at - slot);
    b.resize(at + 4 + len + 1, 0);
    std::memcpy(b.data() + at, &len, 4);
    std::memcpy(b.data() + at + 4, v.data(), len);
    while (b.size() % 4) b.push_back(0);
    std::memcpy(b.data() + slot, &rel, 4);
    return true;
}

}  // namespace ls::fb
