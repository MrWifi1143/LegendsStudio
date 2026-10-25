#include "reflection.h"

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ls::fb {

int scalar_size(BaseType t) {
    switch (t) {
    case BaseType::UType: case BaseType::Bool: case BaseType::Byte: case BaseType::UByte: return 1;
    case BaseType::Short: case BaseType::UShort: return 2;
    case BaseType::Int: case BaseType::UInt: case BaseType::Float: return 4;
    case BaseType::Long: case BaseType::ULong: case BaseType::Double: return 8;
    default: return 0;
    }
}

const char *base_type_name(BaseType t) {
    static const char *const n[] = {"none", "utype", "bool", "i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64",
                                    "f32", "f64", "string", "vector", "table", "union", "array", "vector64"};
    return (size_t)t < sizeof n / sizeof *n ? n[(size_t)t] : "?";
}

// reflection.fbs (google/flatbuffers): Schema {objects, enums, file_ident, file_ext, root_table, ...}; Object {name,
// fields, is_struct, minalign, bytesize, ...}; Field {name, type, id, offset, default_integer, default_real, deprecated,
// ...}; Type {base_type, element, index = -1, fixed_length, ...}; Enum {name, values, is_union, ...}; EnumVal {name, value}
static RType read_type(const Table &t) {
    RType r;
    r.base = (BaseType)t.scalar<uint8_t>(0);
    r.element = (BaseType)t.scalar<uint8_t>(1);
    r.index = t.scalar<int32_t>(2, -1);
    r.fixed_length = t.scalar<uint16_t>(3);
    return r;
}

bool Schema::parse(const uint8_t *p, size_t n, std::string &err) {
    if (n < 8 || std::memcmp(p + 4, "BFBS", 4)) { err = "not a binary schema (BFBS)"; return false; }
    Buf b{p, n};
    Table root_t = Table::root(b);
    if (!root_t.ok) { err = "BFBS: no root"; return false; }
    Vec objs = root_t.vec(0), ens = root_t.vec(1);
    for (uint32_t i = 0; i < objs.count; i++) {
        Table o = objs.table(i);
        RObject ro;
        ro.name = o.string(0);
        ro.is_struct = o.scalar<uint8_t>(2) != 0;
        ro.bytesize = o.scalar<uint32_t>(4);
        ro.minalign = std::max(1u, o.scalar<uint32_t>(3, 1));
        Vec fs = o.vec(1);
        for (uint32_t k = 0; k < fs.count; k++) {
            Table f = fs.table(k);
            RField rf;
            rf.name = f.string(0);
            rf.type = read_type(f.table(1));
            rf.id = f.scalar<uint16_t>(2);
            rf.offset = f.scalar<uint16_t>(3);
            rf.def_int = f.scalar<int64_t>(4);
            rf.def_real = f.scalar<double>(5);
            rf.deprecated = f.scalar<uint8_t>(6) != 0;
            ro.fields.push_back(std::move(rf));
        }
        std::sort(ro.fields.begin(), ro.fields.end(), [](const RField &a, const RField &c) { return a.id < c.id; });
        objects.push_back(std::move(ro));
    }
    for (uint32_t i = 0; i < ens.count; i++) {
        Table e = ens.table(i);
        REnum re;
        re.name = e.string(0);
        re.is_union = e.scalar<uint8_t>(2) != 0;
        Vec vs = e.vec(1);
        for (uint32_t k = 0; k < vs.count; k++) {
            Table v = vs.table(k);
            re.values.push_back({v.scalar<int64_t>(1), std::string(v.string(0))});
            Table ut = v.table(3);  // (EnumVal.union_type)
            re.union_obj.push_back(ut.ok ? ut.scalar<int32_t>(2, -1) : -1);
        }
        enums.push_back(std::move(re));
    }
    Table rt = root_t.table(4);
    std::string rname(rt.ok ? rt.string(0) : std::string_view());
    for (size_t i = 0; i < objects.size(); i++) if (objects[i].name == rname) root = (int)i;
    if (root < 0) { err = "BFBS: no root table"; return false; }
    return true;
}

bool Schema::from_text(const std::string &text, std::string &err) {
    *this = Schema();
    std::vector<std::string> tok;
    for (size_t i = 0; i < text.size();) {
        char c = text[i];
        if (std::isspace((unsigned char)c) || c == ';' || c == ',') { i++; continue; }
        if (c == '{' || c == '}' || c == '[' || c == ']') { tok.emplace_back(1, c), i++; continue; }
        size_t j = i;
        while (j < text.size() && (std::isalnum((unsigned char)text[j]) || text[j] == '_')) j++;
        if (j == i) { err = std::string("schema text: unexpected '") + c + "'"; return false; }
        tok.push_back(text.substr(i, j - i)), i = j;
    }
    struct Pending { size_t obj, field; std::string type; bool vec; };
    std::vector<Pending> pend;
    for (size_t i = 0; i < tok.size();) {
        if (i + 1 >= tok.size() || tok[i + 1] != "{") { err = "schema text: a table name and { expected"; return false; }
        RObject o;
        o.name = tok[i];
        i += 2;
        while (i < tok.size() && tok[i] != "}") {
            if (i + 2 >= tok.size()) { err = "schema text: a field is cut short"; return false; }
            RField f;
            f.id = (uint16_t)std::atoi(tok[i].c_str());
            f.offset = (uint16_t)(4 + 2 * f.id);  // (its vtable slot, as a .bfbs gives it: decode() reads the field by it)
            f.name = tok[i + 1];
            i += 2;
            bool vec = tok[i] == "[";
            if (vec) i++;
            std::string ty = tok[i++];
            if (vec && (i >= tok.size() || tok[i++] != "]")) { err = "schema text: ] expected"; return false; }
            pend.push_back({objects.size(), o.fields.size(), ty, vec});
            o.fields.push_back(std::move(f));
        }
        i++;
        objects.push_back(std::move(o));
    }
    static const std::pair<const char *, BaseType> sc[] = {{"bool", BaseType::Bool}, {"u8", BaseType::UByte}, {"i8", BaseType::Byte},
        {"u16", BaseType::UShort}, {"i16", BaseType::Short}, {"u32", BaseType::UInt}, {"i32", BaseType::Int}, {"u64", BaseType::ULong},
        {"i64", BaseType::Long}, {"f32", BaseType::Float}, {"f64", BaseType::Double}, {"string", BaseType::String}};
    for (const Pending &p : pend) {
        RType &t = objects[p.obj].fields[p.field].type;
        BaseType b = BaseType::None;
        int index = -1;
        for (auto &[n, v] : sc) if (p.type == n) b = v;
        if (b == BaseType::None) {
            for (size_t k = 0; k < objects.size(); k++) if (objects[k].name == p.type) index = (int)k, b = BaseType::Obj;
            if (index < 0) { err = "schema text: no table " + p.type; return false; }
        }
        if (p.vec) t.base = BaseType::Vector, t.element = b, t.index = index;
        else t.base = b, t.index = index;
    }
    for (RObject &o : objects)
        std::sort(o.fields.begin(), o.fields.end(), [](const RField &a, const RField &c) { return a.id < c.id; });
    root = objects.empty() ? -1 : 0;
    return root >= 0;
}

std::string scalar_text(BaseType t, const uint8_t *p) {
    char b[64];
    switch (t) {
    case BaseType::Bool: return rd<uint8_t>(p, 8, 0) ? "true" : "false";
    case BaseType::Byte: std::snprintf(b, sizeof b, "%d", rd<int8_t>(p, 8, 0)); break;
    case BaseType::UType: case BaseType::UByte: std::snprintf(b, sizeof b, "%u", rd<uint8_t>(p, 8, 0)); break;
    case BaseType::Short: std::snprintf(b, sizeof b, "%d", rd<int16_t>(p, 8, 0)); break;
    case BaseType::UShort: std::snprintf(b, sizeof b, "%u", rd<uint16_t>(p, 8, 0)); break;
    case BaseType::Int: std::snprintf(b, sizeof b, "%d", rd<int32_t>(p, 8, 0)); break;
    case BaseType::UInt: std::snprintf(b, sizeof b, "%u", rd<uint32_t>(p, 8, 0)); break;
    case BaseType::Long: std::snprintf(b, sizeof b, "%" PRId64, rd<int64_t>(p, 8, 0)); break;
    case BaseType::ULong: std::snprintf(b, sizeof b, "%" PRIu64, rd<uint64_t>(p, 8, 0)); break;
    case BaseType::Float: std::snprintf(b, sizeof b, "%g", rd<float>(p, 8, 0)); break;
    case BaseType::Double: std::snprintf(b, sizeof b, "%g", rd<double>(p, 8, 0)); break;
    default: return "?";
    }
    return b;
}

bool scalar_parse(BaseType t, const std::string &s, uint8_t *p) {
    char *end = nullptr;
    const char *c = s.c_str();
    auto ok = [&] { return end && end != c && *end == 0; };
    switch (t) {
    case BaseType::Bool: {
        if (s == "true" || s == "1") { p[0] = 1; return true; }
        if (s == "false" || s == "0") { p[0] = 0; return true; }
        return false;
    }
    case BaseType::Float: { float v = std::strtof(c, &end); if (!ok()) return false; std::memcpy(p, &v, 4); return true; }
    case BaseType::Double: { double v = std::strtod(c, &end); if (!ok()) return false; std::memcpy(p, &v, 8); return true; }
    default: break;
    }
    int sz = scalar_size(t);
    if (!sz) return false;
    bool sgn = t == BaseType::Byte || t == BaseType::Short || t == BaseType::Int || t == BaseType::Long;
    if (sgn) {
        long long v = std::strtoll(c, &end, 0);
        if (!ok()) return false;
        if (sz < 8) { long long lim = 1ll << (sz * 8 - 1); if (v < -lim || v >= lim) return false; }
        std::memcpy(p, &v, sz);  // (little-endian: the low bytes)
    } else {
        if (s[0] == '-') return false;
        unsigned long long v = std::strtoull(c, &end, 0);
        if (!ok()) return false;
        if (sz < 8 && v >> (sz * 8)) return false;
        std::memcpy(p, &v, sz);
    }
    return true;
}

namespace {

struct Dec {
    const Schema &s;
    Buf b;
    size_t max_items;
    std::string enum_name(int idx, int64_t v) const {
        if (idx < 0 || idx >= (int)s.enums.size()) return "";
        for (const auto &e : s.enums[idx].values) if (e.first == v) return e.second;
        return "";
    }
    Value scalar(const std::string &name, BaseType t, int enum_idx, int64_t pos, int64_t def_i, double def_r) {
        Value v;
        v.name = name, v.scalar = t, v.pos = pos;
        v.type = enum_idx >= 0 && enum_idx < (int)s.enums.size() ? s.enums[enum_idx].name : base_type_name(t);
        if (pos >= 0) v.text = scalar_text(t, b.p + pos);
        else if (t == BaseType::Float || t == BaseType::Double) { char x[32]; std::snprintf(x, sizeof x, "%g", def_r); v.text = x; }
        else v.text = std::to_string(def_i);
        if (enum_idx >= 0 && pos >= 0) {
            int64_t iv = 0;
            int sz = scalar_size(t);
            std::memcpy(&iv, b.p + pos, sz);
            if (sz < 8 && (t == BaseType::Byte || t == BaseType::Short || t == BaseType::Int)) iv = (iv << (64 - 8 * sz)) >> (64 - 8 * sz);
            std::string en = enum_name(enum_idx, iv);
            if (!en.empty()) v.text += "  (" + en + ")";
        }
        if (pos < 0) v.text += "  (default)";
        return v;
    }
    Value structv(const std::string &name, int oi, size_t pos, int depth) {
        Value v;
        v.name = name;
        const RObject &o = s.objects[oi];
        v.type = o.name;
        if (depth > 32) return v;
        for (const RField &f : o.fields) {
            size_t fp = pos + f.offset;
            if (f.type.base == BaseType::Obj && f.type.index >= 0 && s.objects[f.type.index].is_struct)
                v.kids.push_back(structv(f.name, f.type.index, fp, depth + 1));
            else if (scalar_size(f.type.base) && fp + scalar_size(f.type.base) <= b.n)
                v.kids.push_back(scalar(f.name, f.type.base, f.type.index, (int64_t)fp, 0, 0));
        }
        return v;
    }
    Value table(const std::string &name, int oi, const Table &t, int depth) {
        Value v;
        v.name = name;
        const RObject &o = s.objects[oi];
        v.type = o.name;
        if (!t.ok || depth > 32) { v.text = "(missing)"; return v; }
        for (const RField &f : o.fields) {
            if (f.deprecated) continue;
            int idx = (f.offset - 4) / 2;
            uint16_t fo = t.field_off(idx);
            size_t fp = t.pos + fo;
            const RType &ty = f.type;
            if (scalar_size(ty.base)) {
                v.kids.push_back(scalar(f.name, ty.base, ty.index, fo ? (int64_t)fp : -1, f.def_int, f.def_real));
            } else if (ty.base == BaseType::String) {
                Value k;
                k.name = f.name, k.type = "string";
                k.text = fo ? "\"" + std::string(t.string(idx)) + "\"" : "(none)";
                v.kids.push_back(std::move(k));
            } else if (ty.base == BaseType::Obj && ty.index >= 0) {
                if (s.objects[ty.index].is_struct) {
                    if (fo) v.kids.push_back(structv(f.name, ty.index, fp, depth + 1));
                } else if (fo) v.kids.push_back(table(f.name, ty.index, t.table(idx), depth + 1));
                else { Value k; k.name = f.name; k.type = s.objects[ty.index].name; k.text = "(none)"; v.kids.push_back(k); }
            } else if (ty.base == BaseType::Vector) {
                Vec vec = t.vec(idx);
                Value k;
                k.name = f.name;
                if (!vec) { k.type = "vector"; k.text = "(none)"; v.kids.push_back(std::move(k)); continue; }
                bool obj = ty.element == BaseType::Obj && ty.index >= 0;
                bool st = obj && s.objects[ty.index].is_struct;
                k.type = std::string("[") + (obj ? s.objects[ty.index].name : base_type_name(ty.element)) + "] x " + std::to_string(vec.count);
                for (uint32_t e = 0; e < vec.count && e < max_items; e++) {
                    std::string en = "[" + std::to_string(e) + "]";
                    if (st) k.kids.push_back(structv(en, ty.index, vec.pos + (size_t)e * s.objects[ty.index].bytesize, depth + 1));
                    else if (obj) k.kids.push_back(table(en, ty.index, vec.table(e), depth + 1));
                    else if (ty.element == BaseType::String) {
                        Value sv; sv.name = en; sv.type = "string"; sv.text = "\"" + std::string(vec.string(e)) + "\""; k.kids.push_back(sv);
                    } else if (int sz = scalar_size(ty.element)) {
                        size_t ep = vec.pos + (size_t)e * sz;
                        if (ep + sz <= b.n) k.kids.push_back(scalar(en, ty.element, ty.index, (int64_t)ep, 0, 0));
                    }
                }
                v.kids.push_back(std::move(k));
            } else {
                Value k;
                k.name = f.name, k.type = base_type_name(ty.base), k.text = fo ? "(not shown)" : "(none)";
                v.kids.push_back(std::move(k));
            }
        }
        return v;
    }
};

}  // namespace

Value decode(const Schema &s, const uint8_t *p, size_t n, size_t max_items) {
    Dec d{s, Buf{p, n}, max_items};
    if (s.root < 0) return Value{"root", "", "no schema", BaseType::None, -1, {}};
    return d.table("root", s.root, Table::root(d.b), 0);
}

}  // namespace ls::fb
