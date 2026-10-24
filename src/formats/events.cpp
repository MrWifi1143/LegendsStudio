#include "events.h"

#include <algorithm>
#include <cstring>
#include <regex>
#include <set>

#include "../fb/flatbuf.h"
#include "luadec.h"
#include "message.h"

namespace ls {

namespace {

std::string sv(std::string_view s) { return std::string(s); }

// field i of t as a vector of strings (Arceus's condition field 1 is a u64 in some tables, a [string] in others: the
// bytes decide - an offset to a vector whose every entry is a readable string)
size_t slot_of(const fb::Table &t, int i) {  // (where field i's value is in the file: 0 when absent)
    uint16_t fo = t.field_off(i);
    return fo ? t.pos + fo : 0;
}

bool strings_at(const fb::Table &t, int i, std::vector<std::string> &out, std::vector<size_t> *slots = nullptr) {
    uint16_t fo = t.field_off(i);
    if (!fo) return false;
    size_t slot = t.pos + fo;
    uint32_t o = t.b.at<uint32_t>(slot);
    size_t v = slot + o;
    if (!o || (o & 3) || v + 4 > t.b.n) return false;
    uint32_t n = t.b.at<uint32_t>(v);
    if (n > 64 || v + 4 + 4ull * n > t.b.n) return false;
    std::vector<std::string> r;
    std::vector<size_t> sl;
    for (uint32_t k = 0; k < n; k++) {
        size_t s = v + 4 + 4 * k;
        sl.push_back(s);
        uint32_t so = t.b.at<uint32_t>(s);
        size_t sp = s + so;
        if (!so || sp + 4 > t.b.n) return false;
        uint32_t len = t.b.at<uint32_t>(sp);
        if (sp + 4 + len >= t.b.n || t.b.p[sp + 4 + len] != 0) return false;
        std::string str((const char *)t.b.p + sp + 4, len);
        for (unsigned char c : str) if (c < 0x20) return false;
        r.push_back(std::move(str));
    }
    out = std::move(r);
    if (slots) *slots = std::move(sl);
    return true;
}

EvCond read_cond(const fb::Table &c) {
    EvCond e;
    e.kind = c.scalar<uint64_t>(0);
    if (!strings_at(c, 1, e.args)) e.value = c.scalar<uint64_t>(1);
    e.work = sv(c.string(2)), e.from = sv(c.string(3)), e.to = sv(c.string(4));
    e.at_work = slot_of(c, 2), e.at_from = slot_of(c, 3), e.at_to = slot_of(c, 4);
    return e;
}

void vec3(const fb::Table &t, float out[3]) {
    for (int k = 0; k < 3; k++) out[k] = t.ok ? t.scalar<float>(k) : 0;
}

bool read_path(Game &g, const std::string &path, Bytes &out) {
    int i = g.find(fnv1a64(path));
    std::string err;
    return i >= 0 && g.read(g.files()[i], out, err);
}

}  // namespace

// (worked out from what the triggers using them carry; the game names them only by hash)
const char *EventData::where_kind(uint64_t k) {
    switch (k) {
    case 0xbd5314ec693575d4ull: case 0xdb75191d739e26dfull: case 0x56aabcf8a448a948ull: case 0xc01e67ca2aad4dfaull: return "you enter the zone";
    case 0xab00e1a6f5d27687ull: return "you talk to";
    case 0x2e632ed350d2bc4dull: return "this script has run:";
    case 0x7e23ecd43ce201a1ull: case 0x624711d8cfec1c7full: return "you arrive in";
    case 0xf8026805b0390a1eull: return "you go through the door";
    case 0x64224581923358e9ull: return "you examine";
    case 0x7dacdfc0f3964597ull: case 0xb7942bc60882a228ull: return "the battle with";
    case 0x63cfde902fa005e7ull: return "you throw at";
    }
    return "";
}

const char *EventData::cond_kind(uint64_t k) {
    switch (k) {
    case 0x8e77d62d1e38721eull: return "story";
    case 0xcbf29ce484222645ull: return "";
    case 0x43c4820f12b5385cull: return "the script's result";
    case 0x3ddd5feb4a68a149ull: case 0x2719cb6b0bcc8398ull: return "flag set";
    case 0x861ac906050fbc07ull: return "flag clear";
    case 0xb1d54ca3acfd951cull: return "after";
    }
    return "";
}

const char *EventData::action_kind(uint64_t k) {
    switch (k) {
    case 0x466c5dfffa6047deull: return "runs";
    case 0x2719cb6b0bcc8398ull: return "sets flag";
    case 0x861ac906050fbc07ull: return "clears flag";
    case 0x1223758e1f82495eull: return "warps to";
    case 0x5b3f92d4849ab3aeull: return "changes area to";
    case 0xf688862e367cf429ull: return "uses the door";
    case 0x388689e19b68d6f9ull: return "shows the message";
    case 0xea08f03627ca535full: return "has them say";
    case 0x555fcea6d6c83adbull: return "sets";
    case 0x2baed33b647a894full: case 0x53d11252a6f42576ull: return "sets the state";
    case 0x1f9c392cefbb1b58ull: case 0x7f22b0cafa5dfd63ull: case 0xacdcfb9b749a3d26ull: case 0x8f4ecba903be3cd2ull: return "updates the request";
    case 0xb54d19ca9f2b27a8ull: return "places";
    case 0x8cd4cd78ea36ef55ull: return "runs the preset";
    case 0x82e032de25ce78e0ull: return "gives the Pokemon";
    }
    return "";
}

std::string EventData::name(uint64_t h) const {
    auto it = names_.find(h);
    return it != names_.end() ? it->second : "#" + hex64(h);
}

std::string EventData::describe(const EvTrigger &t) const {
    const char *w = where_kind(t.where_kind);
    std::string s = std::string("When ") + (*w ? w : "?") + " " + (t.where.empty() ? "" : t.where);
    std::string when;
    for (const EvCond &c : t.conds) {
        if (c.work.empty() && c.args.empty() && (!c.value || c.value == 0xcbf29ce484222645ull)) continue;  // (empty: FNV of "")
        std::string ct = c.text();
        if (ct == "(always)" && c.value) ct = name(c.value);
        const char *k = cond_kind(c.kind);
        when += (when.empty() ? "" : ", ") + (*k && std::string(k) != "story" ? std::string(k) + " " : "") + ct;
    }
    if (!when.empty()) s += " (" + when + ")";
    s += ":";
    bool first = true;
    for (const EvAction &a : t.actions) {
        const char *k = action_kind(a.kind);
        std::string args;
        for (const std::string &x : a.args) args += (args.empty() ? "" : " ") + x;
        if (!*k && args.empty()) continue;
        s += std::string(first ? " " : "; ") + (*k ? k : "?") + (args.empty() ? "" : " " + args);
        first = false;
    }
    return s;
}

std::string EvCond::text() const {
    std::string s;
    if (!work.empty()) {
        s = work;
        if (!from.empty() || !to.empty()) s += " " + from + (to.empty() || to == from ? "" : " - " + to);
    }
    for (const std::string &a : args) s += (s.empty() ? "" : " ") + a;
    return s.empty() ? "(always)" : s;
}

std::string EvAction::script() const {
    for (const std::string &a : args) {
        std::string l = a;
        for (char &c : l) c = (char)std::tolower((unsigned char)c);
        if (l.rfind("ev_", 0) == 0 || (a.size() > 2 && std::isupper((unsigned char)a[0]) && a.find('.') == std::string::npos &&
                                        a.find('/') == std::string::npos && a != "pos"))
            return a;
    }
    return "";
}

std::string script_class(const std::string &name) {
    std::string s = name;
    if (!s.empty()) s[0] = (char)std::toupper((unsigned char)s[0]);
    return s;
}

bool EventData::load(Game &g, std::string &err) {
    if (loaded_) return true;
    loaded_ = true;
    const std::string sp = "bin/haxe/release/event/", tp = "bin/event/event_progress/trigger/";
    for (const FileRef &f : g.files()) {
        const std::string &p = f.path;
        if (p.rfind(sp, 0) == 0 && p.size() > 5 && p.compare(p.size() - 5, 5, ".blua") == 0) {
            EvScript s;
            s.path = p, s.name = p.substr(sp.size(), p.size() - sp.size() - 5);
            if (s.name.rfind("ev_main_", 0) == 0) s.group = "Story", s.phase = std::atoi(s.name.c_str() + 8);
            else if (s.name.rfind("ev_sub", 0) == 0) s.group = "Requests";
            else s.group = "Other";
            scripts_.push_back(s);
        } else if (p.rfind(tp, 0) == 0 && p.size() > 4 && p.compare(p.size() - 4, 4, ".bin") == 0) {
            Bytes &b = trig_bytes_[p];
            if (!g.read(f, b, err)) continue;
            fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
            fb::Vec v = r.vec(0);
            std::string file = p.substr(tp.size(), p.size() - tp.size() - 4);
            for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
                fb::Table t = v.table(i);
                if (!t.ok) continue;
                EvTrigger tr;
                tr.file = file;
                fb::Table w = t.table(0);
                if (w.ok) tr.where_kind = w.scalar<uint64_t>(0), tr.where = sv(w.string(2)), tr.where2 = sv(w.string(3)), tr.where3 = sv(w.string(4)), tr.at_where = slot_of(w, 2), tr.at_where_kind = slot_of(w, 0);
                tr.path = p;
                fb::Vec cs = t.vec(1), as = t.vec(2);
                for (uint32_t k = 0; cs && cs.fits(4) && k < cs.count; k++) {
                    fb::Table c = cs.table(k);
                    if (c.ok) tr.conds.push_back(read_cond(c));
                }
                for (uint32_t k = 0; as && as.fits(4) && k < as.count; k++) {
                    fb::Table a = as.table(k);
                    if (!a.ok) continue;
                    EvAction ac;
                    ac.kind = a.scalar<uint64_t>(0);
                    strings_at(a, 1, ac.args, &ac.at_args);
                    tr.actions.push_back(ac);
                }
                triggers_.push_back(std::move(tr));
            }
        }
    }
    // hashed names: every string the triggers and the scripts' constants hold (flags, works, NPCs, zones...)
    auto add = [&](const std::string &n) { if (!n.empty()) names_.emplace(fnv1a64(n), n); };
    for (const EvTrigger &t : triggers_) {
        add(t.where), add(t.where2), add(t.where3);
        for (const EvCond &c : t.conds) { add(c.work); for (auto &x : c.args) add(x); }
        for (const EvAction &a : t.actions) for (auto &x : a.args) add(x);
    }
    for (const EvScript &sc : scripts_) {
        add(sc.name), add(script_class(sc.name));
        Bytes b;
        LuaProto lp;
        int fi = g.find(fnv1a64(sc.path));
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !lua_read(b, lp, err)) continue;
        std::vector<const LuaProto *> st{&lp};
        std::set<std::string> here;
        while (!st.empty()) {
            const LuaProto *q = st.back();
            st.pop_back();
            for (const LuaConst &k : q->k) if (k.kind == LuaConst::Str && k.s.size() < 96) add(k.s), here.insert(k.s);
            for (const LuaProto &c : q->protos) st.push_back(&c);
        }
        int me = (int)(&sc - scripts_.data());
        for (const std::string &h : here) users_[h].push_back(me);
    }
    err.clear();
    for (auto it = users_.begin(); it != users_.end();)  // (the command library's strings: in every script, no one's)
        it = it->second.size() > 60 ? users_.erase(it) : std::next(it);
    std::vector<std::string> names_by_index;
    for (const EvScript &sc : scripts_) names_by_index.push_back(sc.name);
    users_names_.clear();
    for (auto &[k, v] : users_) {
        std::vector<std::string> &n = users_names_[k];
        for (int i : v) n.push_back(names_by_index[i]);
    }
    users_.clear();
    std::sort(scripts_.begin(), scripts_.end(), [](const EvScript &a, const EvScript &b) {
        if (a.group != b.group) return a.group == "Story" || (a.group == "Requests" && b.group == "Other");
        if (a.phase != b.phase) return a.phase < b.phase;
        return a.name < b.name;
    });
    return true;
}

static std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::vector<const EvTrigger *> EventData::triggers_of(const std::string &script) const {
    std::vector<const EvTrigger *> out;
    std::string want = lower(script);
    for (const EvTrigger &t : triggers_)
        for (const EvAction &a : t.actions) {
            bool hit = false;
            for (const std::string &x : a.args) {
                std::string l = lower(x);
                hit |= l == want || (l.rfind(want, 0) == 0 && l.size() > want.size() && l[want.size()] == '_');  // (ev_main_014800_talk_result)
            }
            if (hit) { out.push_back(&t); break; }
        }
    return out;
}

bool EventData::set_u64(const std::string &file, size_t at, uint64_t v) {
    auto it = trig_bytes_.find(file);
    if (it == trig_bytes_.end() || !at || at + 8 > it->second.size()) return false;
    std::memcpy(it->second.data() + at, &v, 8);
    dirty_.insert(file);
    return true;
}

bool EventData::set_float(const std::string &file, size_t at, float v) {
    auto it = trig_bytes_.find(file);
    if (it == trig_bytes_.end() || !at || at + 4 > it->second.size()) return false;
    std::memcpy(it->second.data() + at, &v, 4);
    dirty_.insert(file);
    return true;
}

EvZone *EventData::zone_mut(Game &g, const std::string &area, const std::string &name) {
    zones(g, area);
    for (EvZone &z : zones_[area]) if (z.name == name) return &z;
    return nullptr;
}

bool EventData::set_string(const std::string &file, size_t slot, std::string &s, const std::string &v) {
    auto it = trig_bytes_.find(file);
    if (it == trig_bytes_.end() || !slot || slot + 4 > it->second.size()) return false;
    Bytes &b = it->second;
    {   // (no longer than the string there: written in its place - the file otherwise unchanged, as the game reads it)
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
                s = v;
                dirty_.insert(file);
                names_.emplace(fnv1a64(v), v);
                return true;
            }
        }
    }
    while (b.size() % 4) b.push_back(0);  // (longer: the new string at the end, a forward offset from anywhere before it)
    size_t at = b.size();
    uint32_t len = (uint32_t)v.size(), rel = (uint32_t)(at - slot);
    b.resize(at + 4 + len + 1, 0);
    std::memcpy(b.data() + at, &len, 4);
    std::memcpy(b.data() + at + 4, v.data(), len);
    while (b.size() % 4) b.push_back(0);
    std::memcpy(b.data() + slot, &rel, 4);
    s = v;
    dirty_.insert(file);
    names_.emplace(fnv1a64(v), v);
    return true;
}

EvScriptEdit *EventData::script_edit(Game &g, const std::string &name) {
    auto it = edits_.find(name);
    if (it != edits_.end()) return &it->second;
    for (const EvScript &s : scripts_) {
        if (s.name != name) continue;
        Bytes b;
        std::string err;
        EvScriptEdit e;
        int fi = g.find(fnv1a64(s.path));
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !lua_read(b, e.code, err)) return nullptr;
        e.name = name, e.path = s.path;
        e.listing = lua_listing(e.code);
        std::string want = lower(script_class(name));
        for (const LuaMethod &m : e.listing.methods) if (lower(m.cls) == want) e.methods.push_back(m);
        return &edits_.emplace(name, std::move(e)).first->second;
    }
    return nullptr;
}

const LuaConst *EventData::value(const EvScriptEdit &e, const LuaKRef &r) const {
    const LuaProto *p = lua_proto(e.code, r.path);
    return p && r.k >= 0 && r.k < (int)p->k.size() ? &p->k[(size_t)r.k] : nullptr;
}

bool EventData::set_value(EvScriptEdit &e, const LuaKRef &r, const LuaConst &v, std::string &err) {
    bool shared;
    if (!lua_set_const(e.code, r, v, shared, err)) return false;
    if (shared) err = "this function has too many values: every use of the old one changed";
    e.dirty = true;
    e.listing = lua_listing(e.code);  // (a constant of its own may have been made: the references change)
    e.methods.clear();
    std::string want = lower(script_class(e.name));
    for (const LuaMethod &m : e.listing.methods) if (lower(m.cls) == want) e.methods.push_back(m);
    text_.erase(e.name);  // (the readable view: made again from the edited code)
    return true;
}

bool EventData::line_ref(Game &g, const std::string &label, std::string &file, size_t &line) {
    line_text(g, label);  // (the index of every line, read once)
    auto it = lines_.find(fnv1a64(label));
    if (it == lines_.end()) return false;
    file = it->second.first, line = it->second.second;
    return true;
}

bool EventData::save(Game &g, std::string &err) {
    for (const std::string &p : dirty_) {
        int fi = g.find(fnv1a64(p));
        if (fi < 0) { err = "no " + p; return false; }
        g.names().add(p), g.refresh_names();
        if (!g.write_mod(g.files()[fi], trig_bytes_[p], err)) return false;
    }
    dirty_.clear();
    for (auto &[k, e] : edits_) {  // (the edited scripts: their bytecode written again)
        if (!e.dirty) continue;
        int fi = g.find(fnv1a64(e.path));
        if (fi < 0) { err = "no " + e.path; return false; }
        g.names().add(e.path), g.refresh_names();
        if (!g.write_mod(g.files()[fi], lua_write(e.code), err)) return false;
        e.dirty = false;
    }
    return true;
}

std::vector<std::string> EventData::users(const std::string &name) const {
    auto it = users_names_.find(name);
    if (it == users_names_.end()) return {};
    std::vector<std::string> v = it->second;
    std::sort(v.begin(), v.end());
    return v;
}

std::string EventData::next_of(const std::string &script) const {
    std::string me = lower(script);
    for (const EvTrigger &t : triggers_)  // (an event the game runs once this one has)
        if (t.where_kind == 0x2e632ed350d2bc4dull && lower(t.where) == me)
            for (const EvAction &a : t.actions) {
                std::string s = lower(a.script());
                if (!s.empty() && s != me) return s;
            }
    int phase = -1;
    for (const EvScript &s : scripts_) if (s.name == me) phase = s.phase;
    if (phase < 0) return "";
    for (const EvScript &s : scripts_) if (s.group == "Story" && s.phase > phase) return s.name;
    return "";
}

std::vector<const EvTrigger *> EventData::triggers_at(const std::string &where) const {
    std::vector<const EvTrigger *> out;
    for (const EvTrigger &t : triggers_) if (t.where == where) out.push_back(&t);
    return out;
}

std::string EventData::area_of(const std::string &script) const { return area_of(script, 0); }

std::string EventData::area_of(const std::string &script, int depth) const {
    for (const EvTrigger *t : triggers_of(script)) {
        if (t->where_kind == 0x2e632ed350d2bc4dull && depth < 8 && lower(t->where) != lower(script)) {  // (runs after another: its area)
            std::string a = area_of(lower(t->where), depth + 1);
            if (!a.empty()) return a;
        }
        size_t k = t->where.find("_area");  // (pos_area01_002 -> ha_area01; pos_area00_s01_... -> ha_area00_s01)
        if (k != std::string::npos) {
            std::string a = t->where.substr(k + 1, 6);
            size_t s = k + 7;
            if (t->where.compare(s, 2, "_s") == 0 && s + 4 <= t->where.size() && std::isdigit((unsigned char)t->where[s + 2])) a += t->where.substr(s, 4);
            return "ha_" + a;
        }
        if (t->file.rfind("trigger_map_", 0) == 0) return "ha_" + t->file.substr(12);
    }
    return "";
}

const std::vector<EvZone> &EventData::zones(Game &g, const std::string &area) {
    auto it = zones_.find(area);
    if (it != zones_.end()) return it->second;
    std::vector<EvZone> &out = zones_[area];
    std::string zp = "bin/field/param/placement/" + area + "/pos/pos.bin";
    Bytes &b = trig_bytes_[zp];  // (kept: its strings and positions can be changed)
    if (b.empty() && !read_path(g, zp, b)) return out;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec v = r.vec(0);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table z = v.table(i);
        if (!z.ok) continue;
        EvZone e;
        e.name = sv(z.string(0)), e.path = zp;
        e.size[0] = z.scalar<float>(5, 1), e.size[1] = z.scalar<float>(6, 1), e.size[2] = z.scalar<float>(7, 1);
        fb::Vec vs = z.vec(2);
        for (uint32_t k = 0; vs && vs.fits(4) && k < vs.count; k++) {
            fb::Table t = vs.table(k);
            if (!t.ok) continue;
            EvZone::Variant var;
            var.when.work = sv(t.string(2)), var.when.from = sv(t.string(3)), var.when.to = sv(t.string(4));
            var.when.at_work = slot_of(t, 2), var.when.at_from = slot_of(t, 3), var.when.at_to = slot_of(t, 4);
            vec3(t.table(7), var.pos), vec3(t.table(8), var.rot);
            fb::Table pt = t.table(7);
            for (int c = 0; c < 3 && pt.ok; c++) var.at_pos[c] = slot_of(pt, c);
            e.variants.push_back(var);
        }
        out.push_back(std::move(e));
    }
    return out;
}

const std::vector<EvPath> &EventData::paths(Game &g, const std::string &area) {
    auto it = paths_.find(area);
    if (it != paths_.end()) return it->second;
    std::vector<EvPath> &out = paths_[area];
    Bytes b;
    if (!read_path(g, "bin/field/param/placement/" + area + "/path/path.bin", b)) return out;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec v = r.vec(0);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table p = v.table(i);
        if (!p.ok) continue;
        EvPath e;
        e.name = sv(p.string(0));
        fb::Vec pts = p.vec(2);
        for (uint32_t k = 0; pts && pts.fits(4) && k < pts.count; k++) {
            fb::Table t = pts.table(k);
            if (!t.ok) continue;
            std::array<float, 3> q{};
            vec3(t.table(7), q.data());
            if (k && q[0] == 0 && q[1] == 0 && q[2] == 0) q = e.points.back();  // (a point left at its default: where the last was)
            e.points.push_back(q);
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::string EventData::line_text(Game &g, const std::string &label) {
    if (!lines_read_) {  // (every English script message file: label hash -> its line)
        lines_read_ = true;
        const std::string pre = "bin/message/English/";
        for (const FileRef &f : g.files()) {
            if (f.path.rfind(pre, 0) != 0 || f.path.size() < 4 || f.path.compare(f.path.size() - 4, 4, ".dat") != 0) continue;
            MsgFile *m = messages().get(g, f.path);
            if (!m) continue;
            for (size_t i = 0; i < m->lines.size(); i++)
                if (m->lines[i].hash) lines_.emplace(m->lines[i].hash, std::make_pair(f.path, i));
        }
    }
    auto it = lines_.find(fnv1a64(label));
    return it == lines_.end() ? "" : messages().text(it->second.first, it->second.second);
}

const std::string &EventData::script_text(Game &g, const std::string &name) {
    auto it = text_.find(name);
    if (it != text_.end()) return it->second;
    std::string &out = text_[name];
    for (const EvScript &s : scripts_) {
        if (s.name != name) continue;
        Bytes b;
        LuaProto lp;
        std::string err;
        int fi = g.find(fnv1a64(s.path));
        auto ed = edits_.find(name);
        if (ed != edits_.end()) lp = ed->second.code;  // (being edited: as it is now)
        else if (fi < 0 || !g.read(g.files()[fi], b, err) || !lua_read(b, lp, err)) { out = "-- " + (err.empty() ? "not found" : err); break; }
        out = haxe_pretty(lua_decompile(lp), script_class(name));
        // the lines said: each message label's text beside it
        std::string withtext;
        for (size_t at = 0; at < out.size();) {
            size_t e = out.find('\n', at);
            if (e == std::string::npos) e = out.size();
            std::string l = out.substr(at, e - at);
            size_t q = l.find("\"msg_");
            if (q != std::string::npos) {
                size_t q2 = l.find('"', q + 1);
                std::string t = q2 == std::string::npos ? "" : line_text(g, l.substr(q + 1, q2 - q - 1));
                for (char &c : t) if (c == '\n' || c == '\r') c = ' ';
                for (size_t v; (v = t.find("[VAR ")) != std::string::npos;) {  // (the text's control tags: pauses, colours, gender)
                    size_t ve = t.find(']', v);
                    t.erase(v, ve == std::string::npos ? std::string::npos : ve - v + 1);
                }
                if (!t.empty()) l += "  -- \"" + (t.size() > 160 ? t.substr(0, 157) + "..." : t) + "\"";
            }
            withtext += l + "\n";
            at = e + 1;
        }
        out = withtext;
        break;
    }
    return out;
}

// ---- the readable view

namespace {

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? "" : s.substr(a);
}

// the rewrites of one line: names for the hashes, the module tables' prefixes gone
std::string pretty_line(std::string l) {
    static const std::regex hash(R"(r\d+\._FnvHash\.FnvHash_Impl_\._new\(FnvHash64\.new\(("[^"]*")\)\))"),
        hash2(R"(_FnvHash\.FnvHash_Impl_\._new\(FnvHash64\.new\(("[^"]*")\)\))"), mod(R"(\br\d+\.(?=[A-Z_][A-Za-z0-9_]*[.:(]))"),
        self(R"(\ba0\b)");
    if (l.find("FnvHash64") != std::string::npos) l = std::regex_replace(l, hash, "$1"), l = std::regex_replace(l, hash2, "$1");
    l = std::regex_replace(l, mod, "");
    l = std::regex_replace(l, self, "self");
    return l;
}

}  // namespace

std::string haxe_pretty(const std::string &src, const std::string &cls) {
    std::vector<std::string> lines;
    for (size_t a = 0; a <= src.size();) {
        size_t e = src.find('\n', a);
        if (e == std::string::npos) e = src.size();
        lines.push_back(src.substr(a, e - a));
        a = e + 1;
    }
    // the event's class: "<...>.<Class>.prototype = rK("<Method>", function ..." at the chunk's top level (the library's
    // classes - MainEventScript with its own Body - come first)
    std::string want = "." + cls + ".prototype = ";
    for (char &c : want) c = (char)std::tolower((unsigned char)c);
    int start = -1;
    for (int i = 0; i < (int)lines.size() && start < 0; i++) {
        if (lines[i].find(", function(") == std::string::npos || lines[i].find(".prototype = ") == std::string::npos) continue;
        std::string l = lines[i];
        for (char &c : l) c = (char)std::tolower((unsigned char)c);
        if (l.find(want) != std::string::npos) start = i;
    }
    if (start < 0) return "-- (the event's class " + cls + " wasn't found in the script)\n";
    int end = start + 1;
    while (end < (int)lines.size() && !(lines[end].rfind("end", 0) == 0 && lines[end].back() == ')' && lines[end].find(", function(") == std::string::npos)) end++;
    // methods: "<Name>", function(<args>) ... end
    static const std::regex head(R"rx("([A-Za-z_][A-Za-z0-9_]*)", function\(([^)]*)\)$)rx");
    struct M { std::string name, args; std::vector<std::string> body; };
    std::vector<M> ms;
    for (int i = start; i <= end && i < (int)lines.size(); i++) {
        std::smatch m;
        const std::string &l = lines[i];
        if ((i == start || l.rfind("end, ", 0) == 0) && std::regex_search(l, m, head)) {
            ms.push_back(M{m[1].str(), m[2].str(), {}});
            continue;
        }
        if (i == end || ms.empty()) continue;
        ms.back().body.push_back(l.size() >= 4 ? l.substr(4) : trim(l));
    }
    std::string out;
    for (M &m : ms) {
        // the frame waits: rA = 0 ::Lx:: if rA >= N then goto Ly end ... coroutine.yield() goto Lx ::Ly:: -> Wait(N)
        std::vector<std::string> b;
        for (size_t i = 0; i < m.body.size(); i++) {
            std::string l = pretty_line(m.body[i]);
            if (i + 7 < m.body.size()) {
                std::smatch a, c;
                std::string t0 = trim(m.body[i]), t2 = trim(m.body[i + 2]);
                static const std::regex z(R"(^(\w+) = 0$)"), cmp(R"(^if (\w+) >= (\S+) then goto (L\d+) end$)");
                if (std::regex_match(t0, a, z) && std::regex_match(t2, c, cmp) && c[1] == a[1] && trim(m.body[i + 5]) == "_G.coroutine.yield()" &&
                    trim(m.body[i + 7]) == "::" + c[3].str() + "::" && trim(m.body[i + 4]).find("IsSkip()") != std::string::npos) {
                    b.push_back(l.substr(0, l.size() - trim(l).size()) + "Wait(" + c[2].str() + ")");
                    i += 7;
                    continue;
                }
            }
            // a command the skip button skips: if not (X.s_scriptObjectHandle:IsSkip()) then <one line> end -> the line
            if (i + 2 < m.body.size() && trim(m.body[i]).rfind("if not (", 0) == 0 && trim(m.body[i]).find("s_scriptObjectHandle:IsSkip()) then") != std::string::npos &&
                trim(m.body[i + 2]) == "end") {
                b.push_back(pretty_line(m.body[i + 1].size() >= 4 ? m.body[i + 1].substr(4) : m.body[i + 1]));
                i += 2;
                continue;
            }
            b.push_back(l);
        }
        // a register holding a literal, read in the lines after it: the literal in them (until it's assigned again; not
        // across labels, where a loop could come back)
        static const std::regex lit(R"(^(\s*)(r\d+) = ("[^"]*"|-?[0-9.]+|nil|true|false)$)");
        for (size_t i = 0; i < b.size(); i++) {
            std::smatch mm;
            if (!std::regex_match(b[i], mm, lit)) continue;
            std::string reg = mm[2].str(), val = mm[3].str();
            std::regex use("\\b" + reg + "\\b"), assign("^\\s*" + reg + " = ");
            size_t k = i + 1;
            bool ok = true;
            for (; k < b.size(); k++) {
                if (std::regex_search(b[k], assign)) break;
                std::string t = trim(b[k]);
                if (t.rfind("::", 0) == 0 || t.rfind("goto ", 0) == 0 || t.find(" then goto ") != std::string::npos ||
                    t.rfind("while ", 0) == 0 || t.rfind("for ", 0) == 0 || t == "end" || t == "else") { ok = !std::regex_search(b[k], use); if (std::regex_search(b[k], use)) ok = false; if (!ok) break; }
            }
            if (!ok) continue;
            for (size_t q = i + 1; q < k; q++) b[q] = std::regex_replace(b[q], use, val);
            b.erase(b.begin() + (long)i), i--;
        }
        std::string args = std::regex_replace(m.args, std::regex(R"(\ba0\b)"), "self");
        out += "function " + m.name + "(" + args + ")\n";
        for (const std::string &l : b) out += (l.empty() ? "" : "    " + l) + "\n";
        out += "end\n\n";
    }
    return out;
}

std::string haxe_pretty_line(const std::string &l) { return pretty_line(l); }

std::vector<std::pair<uint64_t, std::string>> where_kinds() {
    static const uint64_t ks[] = {0xbd5314ec693575d4ull, 0xab00e1a6f5d27687ull, 0x2e632ed350d2bc4dull, 0x7e23ecd43ce201a1ull,
                                  0xf8026805b0390a1eull, 0x64224581923358e9ull, 0x7dacdfc0f3964597ull, 0x63cfde902fa005e7ull};
    std::vector<std::pair<uint64_t, std::string>> v;
    for (uint64_t k : ks) v.push_back({k, EventData::where_kind(k)});
    return v;
}

EventData &event_data() {
    static EventData d;
    return d;
}

}  // namespace ls
