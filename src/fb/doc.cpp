#include "doc.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace ls::fb {

DVal *DVal::field(uint16_t id) {
    for (auto &[i, v] : fields) if (i == id) return &v;
    return nullptr;
}

const DVal *DVal::field(uint16_t id) const {
    for (auto &[i, v] : fields) if (i == id) return &v;
    return nullptr;
}

namespace {

struct Reader {
    const Schema &s;
    Buf b;
    bool ok = true;
    int depth = 0, unknown = 0;

    size_t deref(size_t at) {  // a uoffset at at
        uint32_t o = b.at<uint32_t>(at);
        if (!o || at + o >= b.n) { ok = false; return 0; }
        return at + o;
    }
    std::string str_at(size_t at) {
        uint32_t n = b.at<uint32_t>(at);
        if (at + 4 + n > b.n) { ok = false; return ""; }
        return std::string((const char *)b.p + at + 4, n);
    }
    DVal table(int obj, size_t pos) {
        DVal v;
        v.kind = DVal::Table, v.obj = obj;
        if (++depth > 64 || obj < 0 || obj >= (int)s.objects.size()) { ok = false; depth--; return v; }
        Table t = Table::at(b, pos);
        if (!t.ok) { ok = false; depth--; return v; }
        const RObject &o = s.objects[obj];
        for (int id = 0; id < t.nfields(); id++)
            if (t.has(id) && std::none_of(o.fields.begin(), o.fields.end(), [id](const RField &f) { return f.id == id; })) unknown++;
        for (const RField &f : o.fields) {
            uint16_t off = t.field_off(f.id);
            if (!off) continue;
            size_t at = t.pos + off;
            DVal x;
            switch (f.type.base) {
            case BaseType::String: x.kind = DVal::String, x.str = str_at(deref(at)); break;
            case BaseType::Obj:
                if (f.type.index >= 0 && f.type.index < (int)s.objects.size() && s.objects[f.type.index].is_struct) {
                    x.kind = DVal::Struct, x.obj = f.type.index;
                    size_t n = s.objects[f.type.index].bytesize;
                    if (at + n > b.n) { ok = false; break; }
                    x.raw.assign(b.p + at, b.p + at + n), x.src = (int64_t)at;
                } else x = table(f.type.index, deref(at));
                break;
            case BaseType::Union: {  // (its type is the field before it)
                const DVal *ty = v.field(f.id - 1);
                int k = ty && !ty->raw.empty() ? ty->raw[0] : 0, uo = -1;
                if (f.type.index >= 0 && f.type.index < (int)s.enums.size()) {
                    const REnum &e = s.enums[f.type.index];
                    for (size_t q = 0; q < e.values.size(); q++)
                        if (e.values[q].first == k && q < e.union_obj.size()) uo = e.union_obj[q];
                }
                if (uo < 0) continue;  // (NONE)
                x = table(uo, deref(at));
                break;
            }
            case BaseType::Vector: {
                size_t vp = deref(at);
                uint32_t cnt = b.at<uint32_t>(vp);
                x.kind = DVal::Vector, x.base = f.type.element;
                size_t first = vp + 4;
                BaseType el = f.type.element;
                if (el == BaseType::String) {
                    if (first + 4ull * cnt > b.n) { ok = false; break; }
                    for (uint32_t i = 0; i < cnt; i++) {
                        DVal e;
                        e.kind = DVal::String, e.str = str_at(deref(first + 4 * i));
                        x.items.push_back(std::move(e));
                    }
                } else if (el == BaseType::Obj && f.type.index >= 0 && f.type.index < (int)s.objects.size()) {
                    const RObject &eo = s.objects[f.type.index];
                    x.obj = f.type.index;
                    if (eo.is_struct) {
                        if (first + (size_t)eo.bytesize * cnt > b.n) { ok = false; break; }
                        for (uint32_t i = 0; i < cnt; i++) {
                            DVal e;
                            e.kind = DVal::Struct, e.obj = f.type.index;
                            e.raw.assign(b.p + first + (size_t)eo.bytesize * i, b.p + first + (size_t)eo.bytesize * (i + 1));
                            e.src = (int64_t)(first + (size_t)eo.bytesize * i);
                            x.items.push_back(std::move(e));
                        }
                    } else {
                        if (first + 4ull * cnt > b.n) { ok = false; break; }
                        for (uint32_t i = 0; i < cnt && ok; i++) x.items.push_back(table(f.type.index, deref(first + 4 * i)));
                    }
                } else {
                    int sz = scalar_size(el);
                    if (!sz || first + (size_t)sz * cnt > b.n) { ok = sz != 0 && ok; if (!sz) ok = false; break; }
                    for (uint32_t i = 0; i < cnt; i++) {
                        DVal e;
                        e.kind = DVal::Scalar, e.base = el;
                        e.raw.assign(b.p + first + (size_t)sz * i, b.p + first + (size_t)sz * (i + 1));
                        e.src = (int64_t)(first + (size_t)sz * i);
                        x.items.push_back(std::move(e));
                    }
                }
                break;
            }
            default: {
                int sz = scalar_size(f.type.base);
                if (!sz || at + sz > b.n) { ok = false; break; }
                x.kind = DVal::Scalar, x.base = f.type.base;
                x.raw.assign(b.p + at, b.p + at + sz), x.src = (int64_t)at;
            }
            }
            if (!ok) break;
            v.fields.emplace_back(f.id, std::move(x));
        }
        depth--;
        return v;
    }
};

NodeP write_table(const Schema &s, const DVal &v) {
    NodeP n = node();
    for (const auto &[id, x] : v.fields) {
        switch (x.kind) {
        case DVal::Scalar: n->scalar(id, x.raw.data(), x.raw.size()); break;
        case DVal::String: n->string(id, x.str); break;
        case DVal::Struct: n->scalar(id, x.raw.data(), x.raw.size(), x.obj >= 0 ? std::min<size_t>(s.objects[x.obj].minalign, 8) : 4); break;
        case DVal::Table: n->table(id, write_table(s, x)); break;
        case DVal::Vector: {
            if (x.base == BaseType::String) {
                std::vector<std::string> ss;
                for (const DVal &e : x.items) ss.push_back(e.str);
                n->strings(id, std::move(ss));
            } else if (x.base == BaseType::Obj && x.obj >= 0 && !s.objects[x.obj].is_struct) {
                std::vector<NodeP> ts;
                for (const DVal &e : x.items) ts.push_back(write_table(s, e));
                n->tables(id, std::move(ts));
            } else {
                size_t elem = x.base == BaseType::Obj && x.obj >= 0 ? s.objects[x.obj].bytesize : (size_t)scalar_size(x.base);
                size_t align = x.base == BaseType::Obj && x.obj >= 0 ? s.objects[x.obj].minalign : elem;
                Bytes raw;
                for (const DVal &e : x.items) raw.insert(raw.end(), e.raw.begin(), e.raw.end());
                n->elems(id, raw.data(), elem ? raw.size() / elem : 0, std::max<size_t>(elem, 1), align);
            }
            break;
        }
        default: break;
        }
    }
    return n;
}

bool patch(const DVal &v, Bytes &out) {  // v's values into out at their places; false: one has none
    if (v.kind == DVal::Scalar || v.kind == DVal::Struct) {
        if (v.src < 0 || (size_t)v.src + v.raw.size() > out.size()) return false;
        std::memcpy(out.data() + v.src, v.raw.data(), v.raw.size());
        return true;
    }
    for (const auto &[id, x] : v.fields) if (!patch(x, out)) return false;
    for (const DVal &x : v.items) if (!patch(x, out)) return false;
    return true;
}

}  // namespace

bool Doc::read(const Schema &s, const uint8_t *p, size_t n, std::string &err) {
    schema = &s;
    src.assign(p, p + n), reshaped = false;
    Reader r{s, Buf{p, n}};
    if (n < 8) { err = "too short"; return false; }
    root = r.table(s.root, r.deref(0));
    unknown = r.unknown;
    if (!r.ok) { err = "the file doesn't follow its schema"; return false; }
    return true;
}

Bytes Doc::write() const {
    if (!reshaped && !src.empty()) {
        Bytes out = src;
        if (patch(root, out)) return out;
    }
    return build(*write_table(*schema, root));
}

const RField *Doc::field_of(const DVal &t, const std::string &name) const {
    if (t.kind != DVal::Table || t.obj < 0) return nullptr;
    for (const RField &f : schema->objects[t.obj].fields) if (f.name == name) return &f;
    return nullptr;
}

DVal *Doc::at(const std::string &path, bool create) {
    DVal *v = &root;
    size_t s = 0;
    while (v && s < path.size()) {
        size_t e = path.find('/', s);
        if (e == std::string::npos) e = path.size();
        std::string seg = path.substr(s, e - s);
        s = e + 1;
        if (seg.empty()) continue;
        if (v->kind == DVal::Vector) {
            size_t i = (size_t)std::strtoul(seg.c_str(), nullptr, 10);
            v = i < v->items.size() ? &v->items[i] : nullptr;
        } else if (v->kind == DVal::Table) {
            const RField *f = field_of(*v, seg);
            if (!f) return nullptr;
            DVal *x = v->field(f->id);
            if (!x && create) {  // (absent: made, by its type)
                DVal nv;
                BaseType bt = f->type.base;
                if (bt == BaseType::String) nv.kind = DVal::String;
                else if (bt == BaseType::Vector) nv.kind = DVal::Vector, nv.base = f->type.element, nv.obj = f->type.index;
                else if (bt == BaseType::Obj && f->type.index >= 0) {
                    const RObject &o = schema->objects[f->type.index];
                    nv.obj = f->type.index;
                    if (o.is_struct) nv.kind = DVal::Struct, nv.raw.assign(o.bytesize, 0);
                    else nv.kind = DVal::Table;
                } else if (scalar_size(bt)) {
                    nv.kind = DVal::Scalar, nv.base = bt, nv.raw.assign(scalar_size(bt), 0);
                    if (bt == BaseType::Float) { float d = (float)f->def_real; std::memcpy(nv.raw.data(), &d, 4); }
                    else if (bt == BaseType::Double) std::memcpy(nv.raw.data(), &f->def_real, 8);
                    else std::memcpy(nv.raw.data(), &f->def_int, nv.raw.size());
                } else return nullptr;
                auto it = std::lower_bound(v->fields.begin(), v->fields.end(), f->id, [](const auto &p, uint16_t id) { return p.first < id; });
                it = v->fields.insert(it, {f->id, std::move(nv)});
                reshaped = true;
                x = &it->second;
            }
            v = x;
        } else return nullptr;
    }
    return v;
}

bool Doc::set_string(const std::string &path, const std::string &val) {
    DVal *v = at(path, true);
    if (!v || v->kind != DVal::String) return false;
    if (v->str != val) reshaped = true;
    v->str = val;
    return true;
}

bool Doc::set_scalar(const std::string &path, const std::string &text) {
    DVal *v = at(path, true);
    if (!v || v->kind != DVal::Scalar) return false;
    Bytes b(v->raw.size());
    if (!scalar_parse(v->base, text, b.data())) return false;
    v->raw = b;
    return true;
}

bool Doc::duplicate(const std::string &vp, size_t i) {
    DVal *v = at(vp);
    if (!v || v->kind != DVal::Vector || i >= v->items.size()) return false;
    DVal copy = v->items[i];
    reshaped = true;
    v->items.insert(v->items.begin() + (long)i + 1, std::move(copy));
    return true;
}

bool Doc::remove(const std::string &vp, size_t i) {
    DVal *v = at(vp);
    if (!v || v->kind != DVal::Vector || i >= v->items.size()) return false;
    v->items.erase(v->items.begin() + (long)i);
    reshaped = true;
    return true;
}

int Doc::append(const std::string &vp) {
    DVal *v = at(vp, true);
    if (!v || v->kind != DVal::Vector) return -1;
    DVal e;
    if (v->base == BaseType::String) e.kind = DVal::String;
    else if (v->base == BaseType::Obj && v->obj >= 0) {
        const RObject &o = schema->objects[v->obj];
        e.obj = v->obj;
        if (o.is_struct) e.kind = DVal::Struct, e.raw.assign(o.bytesize, 0);
        else e.kind = DVal::Table;
    } else if (scalar_size(v->base)) e.kind = DVal::Scalar, e.base = v->base, e.raw.assign(scalar_size(v->base), 0);
    else return -1;
    v->items.push_back(std::move(e));
    reshaped = true;
    return (int)v->items.size() - 1;
}

std::string Doc::get_string(const std::string &path) const {
    DVal *v = const_cast<Doc *>(this)->at(path);
    return v && v->kind == DVal::String ? v->str : std::string();
}

}  // namespace ls::fb
