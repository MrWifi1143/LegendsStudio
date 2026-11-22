#include "events.h"

#include "../fb/builder.h"
#include "../fb/grow.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <functional>
#include <regex>
#include <set>

#include "../fb/flatbuf.h"
#include "luadec.h"
extern "C" {
#include "lauxlib.h"
#include "lua.h"
}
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
    e.at_kind = slot_of(c, 0);
    if (e.args.empty()) e.at_value = slot_of(c, 1);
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

// the trigger kinds, by hash: the game's own names (found by hashing the words of its strings: pos_enter, npc_talk,
// flag_set...), for the few not found a label worked out from what the triggers using them carry
namespace {
struct KindInfo { uint64_t hash; const char *id, *when, *cond, *action; };
const KindInfo kKinds[] = {
#include "eventkinds.inc"
};
const KindInfo *kind_info(uint64_t k) {
    for (const KindInfo &i : kKinds) if (i.hash == k) return &i;
    return nullptr;
}
}  // namespace

const char *EventData::kind_id(uint64_t k) {
    const KindInfo *i = kind_info(k);
    return i && i->id ? i->id : "";
}

const char *EventData::where_kind(uint64_t k) {
    const KindInfo *i = kind_info(k);
    return i && i->when ? i->when : "";
}

const char *EventData::cond_kind(uint64_t k) {
    if (k == 0xcbf29ce484222645ull) return "";  // (FNV of "": none)
    const KindInfo *i = kind_info(k);
    return i && i->cond ? i->cond : "";
}

const char *EventData::action_kind(uint64_t k) {
    const KindInfo *i = kind_info(k);
    return i && i->action ? i->action : "";
}

const char *EventData::compare_op(uint64_t v) {  // (a condition's comparison: field 1)
    switch (v) {
    case 0xb763cbe88b6f844full: return "=";   // equal
    case 0x88c99e99f1fc6c55ull: return "!=";  // not_equal
    case 0x34f605c97c571896ull: return ">=";  // greater_than_equal
    case 0x488b1f9fbc949365ull: return "<=";  // less_than_equal
    case 0xe5e34d77dc75e2efull: return "between";
    }
    return "";
}

std::string EventData::name(uint64_t h) const {
    auto it = names_.find(h);
    return it != names_.end() ? it->second : "#" + hex64(h);
}

std::string EventData::describe(const EvTrigger &t) const {
    const char *w = where_kind(t.where_kind);
    auto unk = [](uint64_t k) { return "#" + hex64(k).substr(0, 4); };
    std::string s = "When " + (*w ? std::string(w) : unk(t.where_kind)) + " " + (t.where.empty() ? "" : t.where);
    std::string when;
    for (const EvCond &c : t.conds) {
        if (c.work.empty() && c.args.empty() && (!c.value || c.value == 0xcbf29ce484222645ull)) continue;  // (empty: FNV of "")
        std::string ct = c.text();
        const char *op = compare_op(c.value);
        if (*op && std::strcmp(op, "=") && std::strcmp(op, "between") && !c.work.empty() && ct.size() > c.work.size())
            ct = c.work + " " + op + ct.substr(c.work.size());  // (WPHA_STORY <= 110199)
        else if (!std::strcmp(op, "!=")) ct = "not " + ct;
        const char *k = cond_kind(c.kind);
        std::string kk = *k ? k : unk(c.kind);
        when += (when.empty() ? "" : ", ") + (kk != "story" && kk != "work" ? kk + " " : "") + ct;
    }
    if (!when.empty()) s += " (" + when + ")";
    s += ":";
    bool first = true;
    for (const EvAction &a : t.actions) {
        const char *k = action_kind(a.kind);
        std::string args;
        for (const std::string &x : a.args) args += (args.empty() ? "" : " ") + x;
        if (!*k && args.empty()) continue;
        s += std::string(first ? " " : "; ") + (*k ? std::string(k) : unk(a.kind)) + (args.empty() ? "" : " " + args);
        first = false;
    }
    return s;
}

static std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::vector<EvPhase> &EventData::phases(Game &g) {
    if (phases_read_) return phases_;
    phases_read_ = true;
    Bytes &b = trig_bytes_[phase_path()];
    if (b.empty() && !read_path(g, phase_path(), b)) return phases_;
    parse_phases();
    return phases_;
}

void EventData::parse_phases() {
    phases_.clear();
    const Bytes &b = trig_bytes_[phase_path()];
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec v = r.vec(0);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table t = v.table(i);
        if (!t.ok) continue;
        EvPhase ph;
        ph.phase = (int)t.scalar<uint32_t>(0), ph.at_phase = slot_of(t, 0), ph.entry = i;
        fb::Vec cs = t.vec(1), as = t.vec(2);
        for (uint32_t k = 0; cs && cs.fits(4) && k < cs.count; k++) {
            fb::Table c = cs.table(k);
            if (!c.ok) continue;
            EvCond e = read_cond(c);
            if (e.kind != 0xcbf29ce484222645ull || !e.work.empty()) ph.conds.push_back(e);  // (unused slots: FNV of "")
        }
        for (uint32_t k = 0; as && as.fits(4) && k < as.count; k++) {
            fb::Table a = as.table(k);
            if (!a.ok) continue;
            EvAction ac;
            ac.kind = a.scalar<uint64_t>(0), ac.at_kind = slot_of(a, 0);
            strings_at(a, 2, ac.args, &ac.at_args);
            ph.actions.push_back(ac);
        }
        phases_.push_back(std::move(ph));
    }
}

// ---- new things


namespace {
const char *const kScriptRecords = "bin/event/script_id_record_release.bin";

fb::GrowShape trigger_shape() {  // (a trigger copy: its where, conditions and actions its own; strings shared until set)
    fb::GrowShape where, cond, act, strs, sh;
    strs.list = true, strs.strings = true;
    where.strs = {2, 3, 4};
    cond.list = true, cond.strs = {2, 3, 4, 5, 6}, cond.deep[1] = strs;  // (field 1: a comparison, or a list of names)
    act.list = true, act.deep[1] = strs, act.deep[2] = strs;  // (a trigger's arguments are field 1, a phase's field 2)
    sh.deep[0] = where, sh.deep[1] = cond, sh.deep[2] = act;
    return sh;
}

fb::GrowShape phase_shape() {  // (a phase copy: field 0 its number, then the same conditions and actions as a trigger's)
    fb::GrowShape sh = trigger_shape();
    sh.deep.erase(0);
    return sh;
}
}  // namespace

int EventData::add_trigger(const EvTrigger &t, std::string &err) {
    auto it = trig_bytes_.find(t.path);
    if (it == trig_bytes_.end()) { err = "its file isn't read"; return -1; }
    // which entry of its file it is: the n-th trigger read from it
    uint32_t n = 0;
    bool found = false;
    for (const EvTrigger &x : triggers_) {
        if (x.path != t.path) continue;
        if (&x == &t) { found = true; break; }
        n++;
    }
    if (!found) { err = "not one of the triggers"; return -1; }
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(it->second, 0, {n}, trigger_shape(), out, made, err)) return -1;
    it->second = std::move(out);
    dirty_.insert(t.path);
    std::string path = t.path;
    triggers_.erase(std::remove_if(triggers_.begin(), triggers_.end(), [&](const EvTrigger &x) { return x.path == path; }), triggers_.end());
    parse_triggers(path);
    return (int)triggers_.size() - 1;
}

std::map<std::string, int> EventData::story_flags(Game &g, int story) {
    std::vector<const EvPhase *> ps;
    for (const EvPhase &p : phases(g)) if (p.phase < story) ps.push_back(&p);
    std::stable_sort(ps.begin(), ps.end(), [](const EvPhase *a, const EvPhase *b) { return a->phase < b->phase; });
    std::map<std::string, int> out;
    for (const EvPhase *p : ps)
        for (const EvAction &a : p->actions)
            if ((a.kind == 0x2719cb6b0bcc8398ull || a.kind == 0x861ac906050fbc07ull) && !a.args.empty() && !a.args[0].empty())  // (flag_set / flag_reset)
                out[a.args[0]] = a.kind == 0x2719cb6b0bcc8398ull;
    return out;
}

bool EventData::remove_trigger(const EvTrigger &t, std::string &err) {
    auto it = trig_bytes_.find(t.path);
    if (it == trig_bytes_.end()) { err = "its file isn't read"; return false; }
    std::string path = t.path;
    if (!fb::remove_entry(it->second, 0, t.entry, err)) return false;
    dirty_.insert(path);
    triggers_.erase(std::remove_if(triggers_.begin(), triggers_.end(), [&](const EvTrigger &x) { return x.path == path; }), triggers_.end());
    parse_triggers(path);
    return true;
}

bool EventData::remove_phase(Game &g, int k, std::string &err) {
    std::vector<EvPhase> &ps = phases(g);
    if (k < 0 || k >= (int)ps.size()) { err = "no such phase"; return false; }
    if (!fb::remove_entry(trig_bytes_[phase_path()], 0, ps[(size_t)k].entry, err)) return false;
    dirty_.insert(phase_path());
    parse_phases();
    return true;
}

bool EventData::remove_zone(Game &g, const std::string &area, const std::string &name, std::string &err) {
    const std::vector<EvZone> &zs = zones(g, area);
    std::string zp = "bin/field/param/placement/" + area + "/pos/pos.bin";
    for (const EvZone &z : zs) {
        if (z.name != name) continue;
        if (!fb::remove_entry(trig_bytes_[zp], 0, z.entry, err)) return false;
        dirty_.insert(zp);
        zones_.erase(area);
        return true;
    }
    err = "no zone " + name + " in " + area;
    return false;
}

int EventData::add_phase(Game &g, int like, std::string &err) {
    std::vector<EvPhase> &ps = phases(g);
    if (like < 0 || like >= (int)ps.size()) { err = "no such phase"; return -1; }
    if (!ps[(size_t)like].at_phase) { err = "phase 0 can't be copied (its number isn't stored): copy another"; return -1; }
    int num = ps[(size_t)like].phase;
    Bytes &b = trig_bytes_[phase_path()];
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(b, 0, {(uint32_t)like}, phase_shape(), out, made, err)) return -1;
    b = std::move(out);
    dirty_.insert(phase_path());
    parse_phases();
    int k = (int)phases_.size() - 1;
    int next = num + 1;  // (just after it: a free number, so the game takes it next)
    for (bool clash = true; clash;) {
        clash = false;
        for (const EvPhase &p : phases_) if (p.phase == next && &p != &phases_.back()) clash = true, next++;
    }
    set_phase_number(phases_[(size_t)k], next);
    return k;
}

bool EventData::new_script(Game &g, const std::string &from, const std::string &name, std::string &err) {
    std::string nm = lower(name);
    if (nm.empty() || nm.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) { err = "a name of letters, digits and _"; return false; }
    for (const EvScript &s : scripts_) if (s.name == nm) { err = nm + " is taken"; return false; }
    EvScriptEdit *src = script_edit(g, from);
    if (!src) { err = "no script " + from; return false; }
    std::string cls_from = script_class(from), cls = script_class(nm), path = "bin/haxe/release/event/" + nm + ".blua";  // (cls_from: the record's spelling below)
    // the game's list of scripts: a record like from's {class, package, script, messages}
    Bytes &rec = trig_bytes_[kScriptRecords];
    if (rec.empty() && !read_path(g, kScriptRecords, rec)) { err = "no " + std::string(kScriptRecords); return false; }
    fb::Table r = fb::Table::root(fb::Buf{rec.data(), rec.size()});
    fb::Vec v = r.vec(0);
    int at = -1;  // (its record: by its script's path - its class's own spelling there, "EmptyEvent")
    std::string from_path = "bin/haxe/release/event/" + lower(from) + ".blua";
    for (uint32_t i = 0; v && i < v.count && at < 0; i++)
        if (lower(std::string(v.table(i).string(2))) == from_path) at = (int)i, cls_from = std::string(v.table(i).string(0));
    for (uint32_t i = 0; v && i < v.count && at < 0; i++) if (lower(std::string(v.table(i).string(0))) == lower(cls_from)) at = (int)i;
    if (at < 0) { err = cls_from + " isn't in the game's list of scripts"; return false; }
    fb::GrowShape sh;
    sh.strs = {0, 1, 2, 3};
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(rec, 0, {(uint32_t)at}, sh, out, made, err)) return false;
    fb::Table c = fb::Table::root(fb::Buf{out.data(), out.size()}).vec(0).table(v.count);
    size_t s0 = c.pos + c.field_off(0), s2 = c.pos + c.field_off(2);
    if (!c.field_off(0) || !c.field_off(2) || !fb::set_string(out, s0, cls) || !fb::set_string(out, s2, path)) { err = "its record can't be written"; return false; }
    rec = std::move(out);
    dirty_.insert(kScriptRecords);
    // the script: from's code with its class named for the new one
    EvScriptEdit e = *src;
    e.sources.clear();  // (sources written for from's methods are from's)
    std::vector<LuaProto *> st{&e.code};
    int renamed = 0;
    while (!st.empty()) {
        LuaProto *q = st.back();
        st.pop_back();
        for (LuaConst &k : q->k) {  // (the class, and its full Haxe name "main.Ev_main_012610")
            if (k.kind != LuaConst::Str) continue;
            if (k.s == cls_from) k.s = cls, renamed++;
            else if (k.s.size() > cls_from.size() && k.s.compare(k.s.size() - cls_from.size() - 1, std::string::npos, "." + cls_from) == 0)
                k.s = k.s.substr(0, k.s.size() - cls_from.size()) + cls, renamed++;
        }
        for (LuaProto &p : q->protos) st.push_back(&p);
    }
    if (!renamed) { err = "its class name wasn't found in its code"; return false; }
    e.name = nm, e.path = path, e.dirty = true;
    e.listing = lua_listing(e.code);
    e.methods.clear();
    for (const LuaMethod &m : e.listing.methods) if (lower(m.cls) == lower(cls)) e.methods.push_back(m);
    edits_[nm] = std::move(e);
    g.add_file(path);
    EvScript s;
    s.name = nm, s.path = path;
    if (nm.rfind("ev_main_", 0) == 0) s.group = "Story", s.phase = std::atoi(nm.c_str() + 8);
    else if (nm.rfind("ev_sub", 0) == 0) s.group = "Requests";
    else s.group = "Other";
    scripts_.push_back(s);
    names_.emplace(fnv1a64(cls), cls);
    text_.erase(nm);
    return true;
}

std::string EventData::add_zone(Game &g, const std::string &area, const float pos[3], std::string &err, const std::string &base_) {
    const std::vector<EvZone> &zs = zones(g, area);
    std::string zp = "bin/field/param/placement/" + area + "/pos/pos.bin";
    Bytes &b = trig_bytes_[zp];
    if (b.empty() || zs.empty()) { err = "this area has no trigger zones to make one from"; return ""; }
    fb::GrowShape var, sh;
    var.list = true, var.strs = {2, 3, 4, 5, 6};
    for (int t = 7; t <= 9; t++) var.deep[t] = fb::GrowShape{};
    sh.strs = {0}, sh.deep[2] = var;
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    uint32_t like = 0;  // (a zone with one variant if there is one)
    for (uint32_t i = 0; i < v.count; i++) if (v.table(i).vec(2).count == 1) { like = i; break; }
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(b, 0, {like}, sh, out, made, err)) return "";
    std::set<std::string> names;
    for (const EvZone &z : zs) names.insert(z.name);
    std::string base = base_.empty() ? "pos_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + "_new_" : base_, name;
    for (int n = 1; name.empty() || names.count(name); n++) name = base + std::to_string(n);
    fb::Vec ov = fb::Table::root(fb::Buf{out.data(), out.size()}).vec(0);
    fb::Table c = ov.table(ov.count - 1);
    auto put64 = [&out](const fb::Table &t, int f, uint64_t x) { if (uint16_t fo = t.field_off(f)) std::memcpy(out.data() + t.pos + fo, &x, 8); };
    put64(c, 1, fnv1a64(name));
    fb::Vec vs = c.vec(2);
    if (!vs.count) { err = "the zone copied has no place"; return ""; }
    uint32_t one = 1;
    std::memcpy(out.data() + vs.pos - 4, &one, 4);  // (one variant: always there)
    fb::Table t = vs.table(0);
    put64(t, 0, 0x344570c1301a7584ull), put64(t, 1, 0xcbf29ce484222645ull);
    fb::Table pt = t.table(7), rt = t.table(8);
    for (int a = 0; a < 3 && pt.ok; a++) if (uint16_t fo = pt.field_off(a)) std::memcpy(out.data() + pt.pos + fo, &pos[a], 4);
    for (int a = 0; a < 3 && rt.ok; a++) if (uint16_t fo = rt.field_off(a)) { float z = 0; std::memcpy(out.data() + rt.pos + fo, &z, 4); }
    for (int f = 5; f <= 7; f++) if (uint16_t fo = c.field_off(f)) { float z = 3; std::memcpy(out.data() + c.pos + fo, &z, 4); }  // (3 m each way)
    std::vector<size_t> slots;
    for (int f = 2; f <= 6; f++) if (uint16_t fo = t.field_off(f)) slots.push_back(t.pos + fo);
    for (size_t sl : slots) fb::set_string(out, sl, "");
    if (!c.field_off(0) || !fb::set_string(out, c.pos + c.field_off(0), name)) { err = "its name can't be set"; return ""; }
    b = std::move(out);
    dirty_.insert(zp);
    zones_.erase(area);
    names_.emplace(fnv1a64(name), name);
    return name;
}

int EventData::add_message_trigger(Game &g, const std::string &area, bool talk, const std::string &where, const std::string &npc,
                                   const std::string &text, std::string &label, std::string &err, uint64_t speaker) {
    const uint64_t want = talk ? 0xab00e1a6f5d27687ull : 0xbd5314ec693575d4ull;     // (npc_talk / pos_enter)
    const uint64_t says = talk ? 0xea08f03627ca535full : 0x388689e19b68d6f9ull;    // (simple_message_chara / _system)
    std::string mine = "bin/event/event_progress/trigger/trigger_map_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + ".bin";
    const EvTrigger *like = nullptr;
    size_t nargs = talk ? 3 : 2;
    for (int pass = 0; pass < 3 && !like; pass++)  // (one of the area's own file first: saying it, then doing anything)
        for (const EvTrigger &t : triggers_)
            if ((pass == 2 || t.path == mine) && t.where_kind == want && !t.actions.empty() && (pass == 1 || t.actions[0].kind == says) &&
                t.actions[0].at_kind && t.actions[0].args.size() == nargs && t.actions[0].at_args.size() == nargs) { like = &t; break; }
    if (!like) { err = "no trigger of that kind to make one from"; return -1; }
    // its line: a new label in the message file the copied trigger's line is in
    std::string dat = "bin/message/English/" + (like->actions[0].kind == says ? like->actions[0].args[1]
                                                 : "script/z_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + ".dat");
    MsgFile *mf = messages().get(g, dat);
    if (!mf) { err = "no message file " + dat; return -1; }
    std::string base = "msg_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + "_new_";
    line_text(g, "");  // (every label known: a new one unlike any)
    for (int n = 1; label.empty() || mf->find(label) >= 0 || lines_.count(fnv1a64(label)); n++) label = base + std::to_string(n);
    if (!messages().add_line(g, dat, label, (talk ? "[VAR BD06 0000]" : "") + text + speaker_tag(g, speaker))) { err = "the line can't be added"; return -1; }
    note_line(label, dat, mf->lines.size() - 1);
    int k = add_trigger(*like, err);
    if (k < 0) return -1;
    EvTrigger &t = triggers_[(size_t)k];
    set_string(t.path, t.at_where, t.where, where);
    for (EvCond &c : t.conds) {  // (no condition: each made the empty one)
        if (c.at_kind) set_u64(t.path, c.at_kind, 0xcbf29ce484222645ull), c.kind = 0xcbf29ce484222645ull;
        if (c.at_value) set_u64(t.path, c.at_value, 0xcbf29ce484222645ull), c.value = 0xcbf29ce484222645ull;
        for (auto [slot, str] : {std::make_pair(c.at_work, &c.work), std::make_pair(c.at_from, &c.from), std::make_pair(c.at_to, &c.to)})
            if (slot) set_string(t.path, slot, *str, "");
    }
    EvAction &a = t.actions[0];
    if (a.kind != says) set_u64(t.path, a.at_kind, says), a.kind = says;
    set_string(t.path, a.at_args[0], a.args[0], label);
    set_string(t.path, a.at_args[1], a.args[1], dat.substr(std::string("bin/message/English/").size()));
    if (talk) set_string(t.path, a.at_args[2], a.args[2], npc);
    {   // (its other actions cut: its list is the copy's own - the file's last trigger)
        Bytes &b = trig_bytes_[t.path];
        fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
        fb::Vec acts = v.table(v.count - 1).vec(2);
        uint32_t one = 1;
        if (acts.count > 1) std::memcpy(b.data() + acts.pos - 4, &one, 4);
        std::string path = t.path;
        triggers_.erase(std::remove_if(triggers_.begin(), triggers_.end(), [&](const EvTrigger &x) { return x.path == path; }), triggers_.end());
        parse_triggers(path);
        k = (int)triggers_.size() - 1;
    }
    return k;
}

int EventData::add_own_trigger(Game &g, const EvTriggerDef &d, std::string &err) {
    // into a file the game loads and keeps (trigger_global.bin): the trigger built, then grown in after the file's own
    // (a file of the editor's own isn't read - the game reads only the trigger files it lists, and a 152nd crashed it)
    const std::string file = own_trigger_path();
    auto it = trig_bytes_.find(file);
    if (it == trig_bytes_.end() || it->second.empty()) { err = "no " + file; return -1; }
    fb::NodeP w = fb::node();
    w->u64(0, d.where_kind).string(2, d.where).string(3, "").string(4, "");
    std::vector<fb::NodeP> cs, as;
    for (const auto &c : d.conds) {
        fb::NodeP n = fb::node();
        n->u64(0, c.kind).u64(1, c.op).string(2, c.work).string(3, c.from).string(4, c.to);
        cs.push_back(n);
    }
    if (cs.empty()) {  // (none: the empty condition, as the game's own triggers have)
        fb::NodeP n = fb::node();
        n->u64(0, 0xcbf29ce484222645ull).u64(1, 0xcbf29ce484222645ull).string(2, "").string(3, "").string(4, "");
        cs.push_back(n);
    }
    for (const auto &a : d.actions) {
        fb::NodeP n = fb::node();
        n->u64(0, a.kind).strings(1, a.args);
        as.push_back(n);
    }
    fb::NodeP t = fb::node();
    t->table(0, w).tables(1, cs).tables(2, as);
    fb::WNode root;
    root.tables(0, {t});
    Bytes mini = fb::build(root), out;
    std::vector<size_t> made;
    if (!fb::grow(it->second, 0, {}, fb::GrowShape{}, out, made, err, &mini)) return -1;
    it->second = std::move(out);
    dirty_.insert(file);
    triggers_.erase(std::remove_if(triggers_.begin(), triggers_.end(), [&](const EvTrigger &x) { return x.path == file; }), triggers_.end());
    parse_triggers(file);
    for (const auto &a : d.actions) for (const std::string &x : a.args) names_.emplace(fnv1a64(x), x);
    for (const auto &c : d.conds) names_.emplace(fnv1a64(c.work), c.work);
    return (int)triggers_.size() - 1;
}

namespace {
int dump_writer(lua_State *, const void *p, size_t n, void *ud) {
    Bytes &b = *(Bytes *)ud;
    b.insert(b.end(), (const uint8_t *)p, (const uint8_t *)p + n);
    return 0;
}

}  // namespace

// Lua source compiled (the editor's Lua 5.3.6, as the game's: the same bytecode format) and read back
bool lua_compile(const std::string &src, LuaProto &out, std::string &err) {
    lua_State *L = luaL_newstate();
    if (!L) { err = "no Lua"; return false; }
    bool ok = luaL_loadbufferx(L, src.data(), src.size(), "=legends_studio", "t") == LUA_OK;
    if (!ok) err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "doesn't compile";
    Bytes b;
    if (ok) ok = lua_dump(L, dump_writer, &b, 0) == 0;
    lua_close(L);
    return ok && lua_read(b, out, err);
}

// (the wrapper's first line: r20 the command package, and the chunk's other locals a method may read - r21's
// PlannerCommandUtility and the like - which replace_method gives it when the chunk's methods capture them)
#define LS_CHUNK_LOCALS "local r20, r10, r11, r12, r13, r14, r15, r16, r17, r18, r19, r21, r22, r23, r24, r25, r26, r27, r28, r29\n"
std::string lua_method_chunk(const std::string &src) {
    return LS_CHUNK_LOCALS "return function(a0)\nlocal self = a0\nlocal function H(s) return r20._FnvHash.FnvHash_Impl_._new(FnvHash64.new(s)) end\n" + src + "\nend\n";
}

namespace {
LuaProto *proto_at(LuaProto &main, const std::vector<int> &path) {
    LuaProto *p = &main;
    for (int i : path) { if (i < 0 || i >= (int)p->protos.size()) return nullptr; p = &p->protos[(size_t)i]; }
    return p;
}

// which of a function's upvalues it reads a key of (GETTABUP <upvalue>[<key>]): the command package's, _ENV's
int upvalue_reading(const LuaProto &f, const std::string &key) {
    for (uint32_t i : f.code) {
        if ((i & 0x3f) != 6) continue;  // (GETTABUP)
        uint32_t b = (i >> 23) & 0x1ff, c = (i >> 14) & 0x1ff;
        if ((c & 0x100) && (c & 0xff) < f.k.size() && f.k[c & 0xff].kind == LuaConst::Str && f.k[c & 0xff].s == key) return (int)b;
    }
    return -1;
}

// the same, looked for in its inner functions too (a method compiled here reads the package in its H(): that one's
// upvalue is one of f's own when it isn't a local of f's)
int upvalue_reading_deep(const LuaProto &f, const std::string &key) {
    int i = upvalue_reading(f, key);
    if (i >= 0) return i;
    for (const LuaProto &c : f.protos) {
        int j = upvalue_reading_deep(c, key);
        if (j >= 0 && j < (int)c.upvals.size() && c.upvals[(size_t)j].first == 0) return c.upvals[(size_t)j].second;
    }
    return -1;
}

void strip_debug(LuaProto &f) {  // (like the game's: no source, lines, local or upvalue names)
    f.source.clear(), f.lines.clear(), f.locals.clear();
    f.upnames = std::vector<std::string>(f.upvals.size());
    for (LuaProto &c : f.protos) strip_debug(c);
}

// a chunk "local r20 ...\nreturn function(a0) ... end" compiled, and its function put in place of `into` (a method of a
// script), its upvalues those of `into` (r20: the command package, _ENV) - and, for a method made in the chunk's main
// function (main given), any rN another of its methods captures: that chunk local. what: the script, for the error;
// check: looks at the compiled function before it goes in (false: refused, err said why). new_walk_event's and
// set_method_source's
bool replace_method(LuaProto *into, const std::string &chunk_src, const std::string &what, std::string &err, const LuaProto *main = nullptr,
                    const std::function<bool(const LuaProto &, std::string &)> &check = nullptr) {
    int up_pkg = upvalue_reading_deep(*into, "_FnvHash"), up_env = upvalue_reading_deep(*into, "FnvHash64");
    if (up_pkg < 0) up_pkg = upvalue_reading_deep(*into, "FieldObjectCommand");
    if (up_env < 0) up_env = upvalue_reading_deep(*into, "_G");
    if (up_pkg < 0 || up_env < 0) { err = what + "'s code isn't as expected"; return false; }
    LuaProto chunk;
    if (!lua_compile(chunk_src, chunk, err)) return false;
    if (chunk.protos.empty()) { err = "nothing compiled"; return false; }
    LuaProto fn = chunk.protos[0];
    if (check && !check(fn, err)) return false;
    std::set<int> captured;  // (the main function's registers its methods keep: the chunk's locals)
    if (main)
        for (const LuaProto &c : main->protos)
            for (auto [stack, idx] : c.upvals) if (stack) captured.insert(idx);
    std::vector<std::pair<uint8_t, uint8_t>> ups;
    for (size_t i = 0; i < fn.upvals.size(); i++) {
        std::string nm = i < fn.upnames.size() ? fn.upnames[i] : "";
        int reg = nm.size() > 1 && nm[0] == 'r' && std::all_of(nm.begin() + 1, nm.end(), ::isdigit) ? std::atoi(nm.c_str() + 1) : -1;
        if (nm == "r20") ups.push_back(into->upvals[(size_t)up_pkg]);
        else if (nm == "_ENV") ups.push_back(into->upvals[(size_t)up_env]);
        else if (reg >= 0 && captured.count(reg)) ups.push_back({1, (uint8_t)reg});
        else {
            err = reg >= 0 ? nm + " isn't one of this script's chunk locals (only the ones its methods use: r20 the commands, r21 PlannerCommandUtility...)"
                           : "an upvalue it can't have: " + nm;
            return false;
        }
    }
    fn.upvals = ups;
    strip_debug(fn);
    *into = std::move(fn);
    return true;
}

// the wrapper a method's source is compiled in: a0 / self the event, H("name") a name hash (the chunk's r20 the
// command package, FnvHash64 through _ENV). The source's line 1 is the chunk's 5th
const char *kSourcePrelude = LS_CHUNK_LOCALS "return function(a0)\nlocal self = a0\nlocal function H(s) return r20._FnvHash.FnvHash_Impl_._new(FnvHash64.new(s)) end\n";
const int kPreludeLines = 4;
}  // namespace

bool EventData::new_walk_event(Game &g, const std::string &name, const std::string &npc, const std::vector<std::array<float, 3>> &pts,
                               bool run, std::string &err, bool realtime) {
    EvWalkOptions o;
    o.run = run, o.realtime = realtime;
    return new_walk_event(g, name, npc, pts, o, err);
}

bool EventData::new_walk_event(Game &g, const std::string &name, const std::string &npc, const std::vector<std::array<float, 3>> &pts,
                               const EvWalkOptions &opt, std::string &err) {
    if (pts.empty()) { err = "no points to walk"; return false; }
    // the template: a story event's script (an event proper: the player held, the characters ready) whose code has
    // FObjMove and FObjMoveWait - Haxe leaves out what a script doesn't use, so EmptyEvent's has neither.
    // Real-time: the intro's walk to Jubilife, whose code has the RealTimeEventCommand ones, FObjMove and ChrMsgAuto
    std::vector<const char *> like = opt.realtime ? std::vector<const char *>{"ev_main_001225"} : std::vector<const char *>{"ev_main_012610", "ev_main_012800"};
    std::string from;
    for (const char *l : like) for (const EvScript &sc : scripts_) if (sc.name == l && from.empty()) from = l;
    if (from.empty()) { err = "no event script to make it from"; return false; }
    bool says = std::any_of(opt.lines.begin(), opt.lines.end(), [](const std::string &x) { return !x.empty(); });
    if (says && !opt.realtime) { err = "lines on the way need You follow (a real-time event)"; return false; }
    if (!new_script(g, from, name, err)) return false;
    EvScriptEdit &e = edits_[lower(name)];
    LuaProto *body = nullptr, *pre = nullptr;
    for (const LuaMethod &m : e.methods) {
        if (m.name == "Body") body = proto_at(e.code, m.path);
        if (m.name == "PreBody") pre = proto_at(e.code, m.path);
    }
    if (!body) { err = from + " has no Body"; return false; }
    // the lines: new ones in the message file the script's record names (chap_01.dat for these)
    std::string dat = "bin/message/English/script/chap_01.dat";
    auto line = [&](const std::string &label, const std::string &text) {
        MsgFile *mf = messages().get(g, dat);
        if (!mf || !messages().add_line(g, dat, label, text + speaker_tag(g, opt.speaker))) return false;  // (its name box)
        note_line(label, dat, mf->lines.size() - 1);
        return true;
    };
    std::string cls = script_class(name), base = "msg_" + lower(name) + "_";
    auto hash = [](const std::string &s) { return "r20._FnvHash.FnvHash_Impl_._new(FnvHash64.new(\"" + s + "\"))"; };
    // compiles fn's source and puts it in place of `into`, its upvalues those of `into` (r20: the command package, _ENV)
    auto replace = [&](LuaProto *into, const std::string &body_src) {
        return replace_method(into, "local r20\nreturn function(a0)\n" + body_src + "end\n", from, err);
    };
    char buf[512];
    if (opt.realtime) {  // (PreBody: the NPC leading, and its come-back lines or none)
        if (!pre) { err = from + " has no PreBody"; return false; }
        std::string src = "  r20.RealTimeEventCommand.RTEvInitialize(" + hash(cls) + ", " + hash(npc) + ")\n";
        std::array<std::string, 4> w = {"msg_ev001220_talk_05", "msg_ev001220_talk_04", "msg_ev001220_talk_07", "msg_ev001220_talk_06"};
        if (opt.warn == 2)
            for (int i = 0; i < 4; i++) {
                std::string t = opt.warn_text[(size_t)i].empty() ? opt.warn_text[0] : opt.warn_text[(size_t)i];
                if (t.empty()) t = "Wait for me!";
                w[(size_t)i] = base + "back_" + std::to_string(i + 1);
                if (!line(w[(size_t)i], "[VAR BD06 0000]" + t)) { err = "no " + dat; return false; }
            }
        if (opt.warn)
            src += "  r20.RealTimeEventCommand.RTEvWarningInitialize(" + hash(npc) + ", " + hash(w[0]) + ", " + hash(w[1]) + ", " + hash(w[2]) + ", " +
                   hash(w[3]) + ", 60)\n";
        if (!replace(pre, src)) return false;
    }
    std::string src = "  local o = " + hash(npc) + "\n";
    for (size_t i = 0; i < pts.size(); i++) {  // (FObjMove's order: x, z, y)
        const auto &p = pts[i];
        std::snprintf(buf, sizeof buf, "  r20.FieldObjectCommand.FObjMove(o, %.3f, %.3f, %.3f, %s)\n", p[0], p[2], p[1], opt.run ? "true" : "false");
        src += buf;
        if (i < opt.lines.size() && !opt.lines[i].empty()) {  // (said as it walks on: an auto-advancing bubble)
            std::string label = base + "line_" + std::to_string(i + 1);
            if (!line(label, opt.lines[i])) { err = "no " + dat; return false; }
            std::string extra = opt.style == 1 ? "" : ", 0, true, 0, " + std::to_string(opt.style);  // (ChrMsgAuto's 7th: the window's look)
            src += "  r20.MessageCommand.ChrMsgAuto(o, " + hash(label) + ", 90" + extra + ")\n  r20.MessageCommand.ChrMsgAutoWait()\n";
        }
        src += opt.realtime ? "  r20.RealTimeEventCommand.RTEvMovePointWait(o, true)\n" : "  r20.FieldObjectCommand.FObjMoveWait(o)\n";
    }
    src += "  return 0\n";
    if (!replace(body, src)) return false;
    e.listing = lua_listing(e.code);
    e.methods.clear();
    for (const LuaMethod &m : e.listing.methods) if (lower(m.cls) == lower(script_class(name))) e.methods.push_back(m);
    e.dirty = true;
    text_.erase(lower(name));
    names_.emplace(fnv1a64(npc), npc);
    return true;
}

void EventData::restore_file(const std::string &file, const Bytes &b) {
    trig_bytes_[file] = b;
    dirty_.insert(file);
    const std::string pl = "bin/field/param/placement/";
    if (file == phase_path()) parse_phases();
    else if (file.rfind(pl, 0) == 0 && file.size() > 12 && file.compare(file.size() - 12, 12, "/pos/pos.bin") == 0)
        zones_.erase(file.substr(pl.size(), file.size() - 12 - pl.size()));  // (its zones read again)
    else if (file.rfind("bin/event/event_progress/trigger/", 0) == 0) {
        triggers_.erase(std::remove_if(triggers_.begin(), triggers_.end(), [&](const EvTrigger &x) { return x.path == file; }), triggers_.end());
        parse_triggers(file);
    }
}

int EventData::phase_index(Game &g, const std::string &script) {
    std::vector<EvPhase> &ps = phases(g);
    std::string up = script;
    for (char &c : up) c = (char)std::toupper((unsigned char)c);
    if (up.rfind("EV_MAIN_", 0) == 0) up = "FEVE_EV" + up.substr(8) + "_END";  // (ev_main_012810 -> FEVE_EV012810_END)
    for (size_t i = 0; i < ps.size(); i++)
        for (const EvCond &c : ps[i].conds) if (c.work == up) return (int)i;
    int n = -1, me = -1;
    for (const EvScript &s : scripts_) if (s.name == script) me = s.phase;
    for (size_t i = 0; me >= 0 && i < ps.size(); i++) if (ps[i].phase <= me) n = (int)i;
    return n;
}

std::string EventData::describe(const EvPhase &p) const {
    std::string s = "moves on when";
    bool first = true;
    for (const EvCond &c : p.conds) {
        const char *k = cond_kind(c.kind);
        const char *op = compare_op(c.value);
        s += std::string(first ? " " : " and ") + (*k ? k : "?") + " " + c.text() + (!std::strcmp(op, "!=") ? " is off" : "");
        first = false;
    }
    if (first) s += " (always)";
    s += ":";
    first = true;
    for (const EvAction &a : p.actions) {
        const char *k = action_kind(a.kind);
        std::string args;
        for (const std::string &x : a.args) args += (args.empty() ? "" : " ") + x;
        s += std::string(first ? " " : "; ") + (*k ? std::string(k) : "#" + hex64(a.kind).substr(0, 4)) + (args.empty() ? "" : " " + args);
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

bool ev_cond_holds(const EvCond &c, const StoryState &s) {
    if (c.work.empty() && c.args.empty()) return true;
    const char *op = EventData::compare_op(c.value);
    auto cmp = [&](int v) {
        int a = std::atoi(c.from.c_str()), b = c.to.empty() ? -1 : std::atoi(c.to.c_str());
        if (!std::strcmp(op, "=")) return v == a;
        if (!std::strcmp(op, "!=")) return v != a;
        if (!std::strcmp(op, ">=")) return v >= a;
        if (!std::strcmp(op, "<=")) return v <= a;
        return v >= a && (b < 0 || v <= b);  // (between, or none given)
    };
    if (c.work == "WPHA_STORY") return cmp(s.phase);
    if (c.work.rfind("sub_", 0) == 0) return cmp(0);  // (a side request's progress: not taken yet)
    if (c.kind == 0x3ddd5feb4a68a149ull && s.flags) {  // (a flag: the story's, where it times it)
        auto it = s.flags->find(c.work);
        if (it == s.flags->end()) return true;
        bool want = !(c.from == "FALSE" || c.from == "false" || c.from == "0"), set = it->second != 0;
        return !std::strcmp(op, "!=") ? set != want : set == want;
    }
    return true;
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
            parse_triggers(p);
        }
    }
    after_load(g, err);
    return true;
}

void EventData::parse_triggers(const std::string &p) {
    by_arg_ok_ = false;
    const std::string tp = "bin/event/event_progress/trigger/";
    {
        {
            const Bytes &b = trig_bytes_[p];
            fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
            fb::Vec v = r.vec(0);
            std::string file = p.substr(tp.size(), p.size() - tp.size() - 4);
            for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
                fb::Table t = v.table(i);
                if (!t.ok) continue;
                EvTrigger tr;
                tr.file = file, tr.entry = i;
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
                    ac.kind = a.scalar<uint64_t>(0), ac.at_kind = slot_of(a, 0);
                    strings_at(a, 1, ac.args, &ac.at_args);
                    tr.actions.push_back(ac);
                }
                triggers_.push_back(std::move(tr));
            }
        }
    }
}

void EventData::after_load(Game &g, std::string &err) {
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
}

std::vector<const EvTrigger *> EventData::triggers_of(const std::string &script) const {
    if (!by_arg_ok_) {  // (an argument naming it, or starting with it and a '_': ev_main_014800_talk_result)
        by_arg_.clear();
        for (size_t i = 0; i < triggers_.size(); i++)
            for (const EvAction &a : triggers_[i].actions)
                for (const std::string &x : a.args) {
                    std::string l = lower(x);
                    auto put = [&](const std::string &k) {
                        std::vector<uint32_t> &v = by_arg_[k];
                        if (v.empty() || v.back() != (uint32_t)i) v.push_back((uint32_t)i);
                    };
                    put(l);
                    for (size_t k = 1; k < l.size(); k++) if (l[k] == '_') put(l.substr(0, k));
                }
        by_arg_ok_ = true;
    }
    std::vector<const EvTrigger *> out;
    auto it = by_arg_.find(lower(script));
    if (it != by_arg_.end()) for (uint32_t i : it->second) out.push_back(&triggers_[i]);
    return out;
}

bool EventData::set_u64(const std::string &file, size_t at, uint64_t v) {
    auto it = trig_bytes_.find(file);
    if (it == trig_bytes_.end() || !at || at + 8 > it->second.size()) return false;
    std::memcpy(it->second.data() + at, &v, 8);
    dirty_.insert(file);
    return true;
}

bool EventData::set_phase_number(EvPhase &p, int v) {
    auto it = trig_bytes_.find(phase_path());
    if (it == trig_bytes_.end() || !p.at_phase || p.at_phase + 4 > it->second.size()) return false;  // (phase 0: no field)
    uint32_t u = (uint32_t)v;
    std::memcpy(it->second.data() + p.at_phase, &u, 4);
    p.phase = v;
    dirty_.insert(phase_path());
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
    if (it == trig_bytes_.end() || !fb::set_string(it->second, slot, v)) return false;
    s = v;
    by_arg_ok_ = false;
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
        load_sources(g, e);
        return &edits_.emplace(name, std::move(e)).first->second;
    }
    return nullptr;
}

void EventData::relist(EvScriptEdit &e) {
    e.listing = lua_listing(e.code);
    e.methods.clear();
    std::string want = lower(script_class(e.name));
    for (const LuaMethod &m : e.listing.methods) if (lower(m.cls) == want) e.methods.push_back(m);
    e.dirty = true;
    text_.erase(e.name);  // (the readable view: made again from the edited code)
}

std::string EventData::sources_dir(const Game &g) const {
    std::string m = g.mod();
    while (m.size() > 1 && m.back() == '/') m.pop_back();
    if (m.empty()) return "";
    std::filesystem::path p = std::filesystem::path(m).parent_path();  // (the mod's folder: its romfs's parent)
    return ((p.empty() ? std::filesystem::path(".") : p) / "legends-studio" / "scripts").string();
}

void EventData::load_sources(const Game &g, EvScriptEdit &e) {
    std::string dir = sources_dir(g), pre = e.name + ".";  // (<script>.<method>.lua)
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return;
    for (const auto &f : std::filesystem::directory_iterator(dir, ec)) {
        std::string fn = f.path().filename().string();
        if (fn.rfind(pre, 0) != 0 || fn.size() < pre.size() + 5 || fn.compare(fn.size() - 4, 4, ".lua") != 0) continue;
        Bytes b;
        if (read_file(f.path().string(), b)) e.sources[fn.substr(pre.size(), fn.size() - pre.size() - 4)] = std::string(b.begin(), b.end());
    }
}

const LuaProto *EventData::method_code(const EvScriptEdit &e, const std::string &method) const {
    for (const LuaMethod &m : e.methods) if (m.name == method) return lua_proto(e.code, m.path);
    return nullptr;
}

void EventData::restore_method(EvScriptEdit &e, const std::string &method, const LuaProto &code, const std::string &source, bool own) {
    for (const LuaMethod &m : e.methods)
        if (m.name == method) if (LuaProto *p = proto_at(e.code, m.path)) *p = code;
    if (own) e.sources[method] = source;
    else e.sources.erase(method);
    relist(e);
}

bool EventData::set_method_source(Game &g, const std::string &script, const std::string &method, const std::string &source, std::string &err) {
    EvScriptEdit *e = script_edit(g, script);
    if (!e) { err = "no script " + script; return false; }
    LuaProto *into = nullptr;
    bool top = false;  // (made in the chunk's main function: its locals reachable)
    for (const LuaMethod &m : e->methods) if (m.name == method) into = proto_at(e->code, m.path), top = m.path.size() == 1;
    if (!into) { err = script_class(script) + " has no method " + method; return false; }
    // the commands it calls (r20.Cls.Name(...)) must be ones this chunk has: Haxe kept only those its own code uses, any
    // other is nil in the game
    std::set<std::string> have, classes;
    for (const EvCommandInfo &c : script_commands(g, script)) have.insert(c.cls + "." + c.name), classes.insert(c.cls);
    auto check = [&](const LuaProto &fn, std::string &why) {
        std::function<bool(const LuaProto &)> walk = [&](const LuaProto &f) {
            auto kstr = [&](uint32_t rk) -> const std::string * {
                return (rk & 0x100) && (rk & 0xff) < f.k.size() && f.k[rk & 0xff].kind == LuaConst::Str ? &f.k[rk & 0xff].s : nullptr;
            };
            for (size_t pc = 0; pc < f.code.size(); pc++) {
                uint32_t i = f.code[pc], a = (i >> 6) & 0xff, b = (i >> 23) & 0x1ff, c = (i >> 14) & 0x1ff;
                const std::string *cls = (i & 0x3f) == 6 ? kstr(c) : nullptr;  // (GETTABUP r20[Cls])
                if (!cls || b >= f.upnames.size() || f.upnames[b] != "r20" || (*cls)[0] == '_' || pc + 1 >= f.code.size()) continue;
                uint32_t j = f.code[pc + 1], op = j & 0x3f;
                const std::string *name = (op == 7 || op == 12) && ((j >> 23) & 0x1ff) == a ? kstr((j >> 14) & 0x1ff) : nullptr;  // (GETTABLE / SELF [Name])
                if (!name) continue;
                uint32_t r = (j >> 6) & 0xff;
                bool called = op == 12;
                for (size_t q = pc + 2; q < f.code.size() && !called; q++) {  // (its result called before it's written over)
                    uint32_t k = f.code[q];
                    if (((k >> 6) & 0xff) != r) continue;
                    called = (k & 0x3f) == 36;  // (CALL)
                    break;
                }
                if (!called || have.count(*cls + "." + *name)) continue;
                int line = pc + 1 < f.lines.size() ? f.lines[pc + 1] - kPreludeLines : 0;
                why = (line > 0 ? "line " + std::to_string(line) + ": " : std::string()) + "r20." + *cls + "." + *name + " isn't in this script: " +
                      (classes.count(*cls) ? "its chunk has no such command" : "its chunk has no " + *cls) +
                      " (each script carries only the commands its own code uses: make the event from one that uses it)";
                return false;
            }
            for (const LuaProto &p : f.protos) if (!walk(p)) return false;
            return true;
        };
        return walk(fn);
    };
    if (!replace_method(into, kSourcePrelude + source + "\nend\n", script, err, top ? &e->code : nullptr, check)) {
        // Lua's "legends_studio:7: ... near ..." -> "line 3: ..." (the wrapper's lines before the source's taken off; an
        // error at the wrapper's own end - a stray end in the source - told at the source's last line)
        static const std::regex at(R"(legends_studio:(\d+):)");
        std::smatch m;
        int last = std::max(1, (int)std::count(source.begin(), source.end(), '\n') + (source.empty() || source.back() != '\n'));
        if (std::regex_search(err, m, at)) err = "line " + std::to_string(std::clamp(std::atoi(m[1].str().c_str()) - kPreludeLines, 1, last)) + ":" + m.suffix().str();
        return false;
    }
    e->sources[method] = source;
    relist(*e);
    return true;
}

std::string EventData::method_source(Game &g, const std::string &script, const std::string &method, bool &own) {
    own = false;
    EvScriptEdit *e = script_edit(g, script);
    if (!e) return "";
    auto it = e->sources.find(method);
    if (it != e->sources.end()) { own = true; return it->second; }
    // what the method does now, as source that compiles again (lua_editable): its notes first, as comments
    for (const LuaMethod &m : e->methods) {
        if (m.name != method) continue;
        std::string notes, src = lua_editable(e->code, m.path, &notes), out;
        for (size_t a = 0; a < notes.size();) {
            size_t z = notes.find('\n', a);
            if (z == std::string::npos) z = notes.size();
            if (z > a) out += "-- !! " + notes.substr(a, z - a) + "\n";
            a = z + 1;
        }
        return out + src;
    }
    return "return 0";
}

std::vector<EvCommandInfo> EventData::script_commands(Game &g, const std::string &script) {
    std::vector<EvCommandInfo> out;
    EvScriptEdit *e = script_edit(g, script);
    if (!e) return out;
    std::string src = lua_decompile(e->code);
    // the package table's name (r20 mostly: the one _FnvHash is in), then its 'r20["Cls"]["Name"] = function(a0, ...)'
    // lines at the chunk's top (the keys shown as .Name when the decompiler could: both forms)
    static const std::regex pkg_re(R"rx((\br\d+)(?:\._FnvHash\b|\["_FnvHash"\]))rx"),
        def(R"rx(^\s*(r\d+)(?:\.([A-Za-z_]\w*)|\["([A-Za-z_]\w*)"\])(?:\.([A-Za-z_]\w*)|\["([A-Za-z_]\w*)"\]) = function\(([^)]*)\)\s*$)rx");
    std::smatch m;
    std::string pkg;
    if (std::regex_search(src, m, pkg_re)) pkg = m[1].str();
    std::set<std::pair<std::string, std::string>> seen;
    for (size_t a = 0; a < src.size();) {
        size_t z = src.find('\n', a);
        if (z == std::string::npos) z = src.size();
        std::string l = src.substr(a, z - a);
        a = z + 1;
        if (l.find(" = function(") == std::string::npos || !std::regex_match(l, m, def)) continue;
        if (!pkg.empty() && m[1].str() != pkg) continue;
        EvCommandInfo c;
        c.cls = m[2].matched ? m[2].str() : m[3].str();
        c.name = m[4].matched ? m[4].str() : m[5].str();
        if (!seen.insert({c.cls, c.name}).second) continue;
        std::string args = m[6].str();
        c.varargs = args.find("...") != std::string::npos;
        for (size_t i = 0; i < args.size(); i++)
            if (args[i] == 'a' && (i == 0 || args[i - 1] == ' ' || args[i - 1] == ',')) c.nparams++;
        out.push_back(c);
    }
    std::sort(out.begin(), out.end(), [](const EvCommandInfo &x, const EvCommandInfo &y) { return x.cls != y.cls ? x.cls < y.cls : x.name < y.name; });
    return out;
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
        if (fi < 0) fi = g.add_file(e.path);  // (a new script)
        g.names().add(e.path), g.refresh_names();
        if (!g.write_mod(g.files()[fi], lua_write(e.code), err)) return false;
        std::string dir = sources_dir(g);  // (the user's source for a method: kept beside the mod, shown again when it's opened)
        for (const auto &[method, src] : e.sources) {
            std::string f = dir + "/" + e.name + "." + method + ".lua";
            if (!dir.empty() && !write_file(f, (const uint8_t *)src.data(), src.size())) { err = "can't write " + f; return false; }
        }
        for (const LuaMethod &m : e.methods) {  // (a method back to the game's code - undone: no source of the user's left behind)
            std::error_code ec;
            if (!dir.empty() && !e.sources.count(m.name)) std::filesystem::remove(dir + "/" + e.name + "." + m.name + ".lua", ec);
        }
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
        e.name = sv(z.string(0)), e.path = zp, e.entry = i;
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
        // the frame waits: rA = 0 while rA < N do rA = rA + 1 if ...IsSkip() then break end coroutine.yield() end -> Wait(N)
        // (and the older goto form: rA = 0 ::Lx:: if rA >= N then goto Ly end ... coroutine.yield() goto Lx ::Ly::)
        std::vector<std::string> b;
        for (size_t i = 0; i < m.body.size(); i++) {
            std::string l = pretty_line(m.body[i]);
            if (i + 5 < m.body.size()) {
                std::smatch a, c;
                std::string t0 = trim(m.body[i]), t1 = trim(m.body[i + 1]);
                static const std::regex z(R"(^(\w+) = 0$)"), wh(R"(^while (\w+) < (\S+) do$)");
                if (std::regex_match(t0, a, z) && std::regex_match(t1, c, wh) && c[1] == a[1] && trim(m.body[i + 2]) == a[1].str() + " = " + a[1].str() + " + 1" &&
                    trim(m.body[i + 3]).find("IsSkip() then break end") != std::string::npos && trim(m.body[i + 4]) == "_G.coroutine.yield()" &&
                    trim(m.body[i + 5]) == "end") {
                    b.push_back(l.substr(0, l.size() - trim(l).size()) + "Wait(" + c[2].str() + ")");
                    i += 5;
                    continue;
                }
            }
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
    std::vector<std::pair<uint64_t, std::string>> v;
    for (const KindInfo &i : kKinds)
        if (i.when) v.push_back({i.hash, std::string(i.when) + (i.id ? std::string("  (") + i.id + ")" : "")});
    return v;
}

std::vector<std::pair<uint64_t, std::string>> action_kinds() {
    std::vector<std::pair<uint64_t, std::string>> v;
    for (const KindInfo &i : kKinds)
        if (i.action) v.push_back({i.hash, std::string(i.action) + (i.id ? std::string("  (") + i.id + ")" : "")});
    std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.second < b.second; });
    return v;
}

uint64_t kind_by_id(const std::string &id) {
    for (const KindInfo &i : kKinds) if (i.id && id == i.id) return i.hash;
    return 0;
}

EventData &event_data() {
    static EventData d;
    return d;
}

}  // namespace ls
