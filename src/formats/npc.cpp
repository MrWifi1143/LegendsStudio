#include "npc.h"

#include <algorithm>
#include <set>
#include <filesystem>
#include <fstream>
#include <cctype>
#include <cstring>

#include "../fb/flatbuf.h"
#include "model.h"
#include "material.h"
#include "message.h"
#include "scene.h"

namespace ls {

NpcData &npc_data() {
    static NpcData d;
    return d;
}

static bool read_path(Game &g, const std::string &p, Bytes &out) {
    int i = g.find(fnv1a64(p));
    std::string err;
    return i >= 0 && g.read(g.files()[i], out, err);
}

static void strings_in(const Bytes &b, std::vector<std::string> &out);

// "dir/name.ext", or as Z-A stores it, "dir/name_/name_0.ext" / "dir/name_0.ext"
static bool read_any(Game &g, const std::string &path, Bytes &out, std::string *found = nullptr) {
    std::vector<std::string> c = {path};
    size_t dot = path.rfind('.');
    if (dot != std::string::npos) {
        std::string stem = path.substr(0, dot), ext = path.substr(dot);
        size_t sl = stem.rfind('/');
        std::string base = sl == std::string::npos ? stem : stem.substr(sl + 1);
        c.push_back(stem + "_0" + ext);
        c.push_back(stem + "_/" + base + "_0" + ext);
        if (base.size() > 1 && base.back() == '_') c.push_back(stem + "/" + base.substr(0, base.size() - 1) + "_0" + ext);
    }
    for (const std::string &p : c)
        if (read_path(g, p, out)) {
            if (found) *found = p;
            return true;
        }
    return false;
}

// a table's field by name, in a document
static const fb::DVal *fld(const fb::Doc &d, const fb::DVal &t, const char *name) {
    const fb::RField *f = d.field_of(t, name);
    return f ? t.field(f->id) : nullptr;
}

static std::string str(const fb::Doc &d, const fb::DVal &t, const char *name) {
    const fb::DVal *v = fld(d, t, name);
    return v && v->kind == fb::DVal::String ? v->str : "";
}

static bool load_table(Game &g, const std::string &bin, NpcData::Table &t, std::string &err) {
    Bytes b, sb;
    std::string sp = bin.substr(0, bin.size() - 4) + ".bfbs";
    if (!read_path(g, bin, b) || !read_path(g, sp, sb)) { err = "no " + bin; return false; }
    t.path = bin;
    return t.schema.parse(sb.data(), sb.size(), err) && t.doc.read(t.schema, b.data(), b.size(), err);
}

// npc_talk_data's layout (every field the file uses, all 4 bytes: strings, u32, f32, vectors)
static void talk_schema(fb::Schema &s) {
    auto F = [](const char *n, uint16_t id, fb::BaseType b, fb::BaseType el = fb::BaseType::None, int idx = -1) {
        fb::RField f;
        f.name = n, f.id = id, f.type.base = b, f.type.element = el, f.type.index = idx;
        return f;
    };
    using B = fb::BaseType;
    auto O = [&](const char *n, std::vector<fb::RField> fs) {
        fb::RObject o;
        o.name = n, o.fields = std::move(fs), o.minalign = 4;
        s.objects.push_back(std::move(o));
    };
    O("Root", {F("entries", 0, B::Vector, B::Obj, 1)});
    O("Entry", {F("id", 0, B::String), F("variants", 1, B::Vector, B::Obj, 2)});
    O("Variant", {F("groups", 0, B::Vector, B::Obj, 3), F("events", 1, B::Vector, B::Obj, 6), F("lines", 2, B::Vector, B::Obj, 5)});
    O("Group", {F("conds", 0, B::Vector, B::Obj, 4)});
    O("Cond", {F("name", 0, B::String), F("op", 1, B::UInt), F("params", 2, B::Vector, B::String)});
    O("Line", {F("label", 0, B::String), F("file", 1, B::String), F("kind", 2, B::String), F("distance", 5, B::Float), F("unknown6", 6, B::Float)});
    O("Event", {F("a", 0, B::String), F("b", 1, B::String), F("c", 2, B::String)});
    s.root = 0;
}

bool NpcData::load(Game &g, std::string &err) {
    *this = NpcData();
    loaded_ = true;
    if (g.kind() == GameKind::Arceus) {
        // the characters: each one's models, its body and its idle (the body's motion folder: the wait loop its
        // resource list (.tracr) names)
        Bytes cb;
        int ci = g.find(0xa9dd65d3b72d71e3ull);
        std::string ce;
        if (ci >= 0 && g.read(g.files()[ci], cb, ce)) {
            fb::Table r = fb::Table::root(fb::Buf{cb.data(), cb.size()});
            fb::Vec v = r.vec(0);
            auto strs = [](fb::Table t, int f) {
                std::vector<std::string> out;
                fb::Vec sv = t.vec(f);
                for (uint32_t k = 0; k < sv.count && sv.fits(4); k++) out.emplace_back(sv.string(k));
                return out;
            };
            for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
                fb::Table t = v.table(i);
                std::vector<std::string> models = strs(t.table(4), 1), motions = strs(t.table(3), 1);
                std::string body, idle;
                for (const std::string &m : models)
                    if (m.find("/model/base/") != std::string::npos && m.size() > 6) body = m.substr(0, m.size() - 6) + ".trskl";
                if (!motions.empty() && motions[0].size() > 6) {
                    Bytes rb;
                    std::string tracr = motions[0].substr(0, motions[0].size() - 6) + ".tracr";
                    std::vector<std::string> ss;
                    if (read_path(g, tracr, rb)) strings_in(rb, ss);
                    for (const std::string &x : ss)
                        if (x.size() > 22 && x.compare(x.size() - 22, 22, "_02001_wait01_loop.tranm") == 0) idle = path_dir(tracr) + x;
                    for (const std::string &x : ss)  // (else a plain "_NNNNN_wait01_loop", not a chair's or the like)
                        if (idle.empty() && x.size() > 24 && x.compare(x.size() - 18, 18, "_wait01_loop.tranm") == 0 &&
                            std::isdigit((unsigned char)x[x.size() - 19]))
                            idle = path_dir(tracr) + x;
                    if (idle.empty())
                        for (const std::string &x : ss)
                            if (x.find("wait01_loop.tranm") != std::string::npos) { idle = path_dir(tracr) + x; break; }
                }
                // its colours (9 {1..9 [per model: a byte]}): each model's three layer colours (RGB, RGB, RGB); the
                // body's first, the skin
                fb::Table ct = t.table(9);
                auto col = [&](int k, size_t j) {  // (0xRRGGBB, or -1 when unset)
                    int c[3];
                    for (int q = 0; q < 3; q++) {
                        fb::Vec cv = ct.vec(1 + k * 3 + q);
                        c[q] = j < cv.count && cv.fits(4) ? (int)cv.scalar<int32_t>(j) & 255 : 0;
                    }
                    return c[0] | c[1] | c[2] ? c[0] << 16 | c[1] << 8 | c[2] : -1;
                };
                int skin = -1;
                for (size_t j = 0; j < models.size(); j++)
                    if (models[j].find("/model/base/") != std::string::npos) skin = col(0, j);
                arceus_names_[t.scalar<uint64_t>(0)] = t.scalar<uint64_t>(2);
                std::vector<NpcPart> &parts = arceus_chars_[t.scalar<uint64_t>(0)];
                for (size_t j = 0; j < models.size(); j++) {
                    const std::string &m = models[j];
                    if (m.empty() || m.find("/model/base/") != std::string::npos) continue;
                    NpcPart p;
                    p.model = m, p.idle = idle, p.body = body;
                    if (ct.ok) p.colors["#layers"] = {col(0, j), col(1, j), col(2, j), skin};
                    parts.push_back(p);
                }
            }
        }
        // the talk tables: lines by NPC name (its area and story prefix left out: "area00_s01_npc_senior" -> "npc_senior")
        for (const FileRef &f : g.files()) {
            if (f.path.rfind("bin/event/event_progress/npc_talk_table/", 0) != 0 || f.path.size() < 5) continue;
            Bytes b;
            std::string e;
            if (!g.read(f, b, e)) continue;
            fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
            fb::Vec v = r.vec(0);
            std::string table = f.path.substr(f.path.rfind('/') + 1);
            for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
                fb::Table t = v.table(i);
                std::string name(t.string(0)), file(t.string(3));
                size_t np = name.find("npc");
                std::string key = np == std::string::npos ? name : name.substr(np);
                fb::Vec ls = t.vec(1);
                for (uint32_t k = 0; k < ls.count && ls.fits(4); k++) {
                    TalkLine tl;
                    tl.hash = ls.table(k).scalar<uint64_t>(2);
                    if (tl.hash == 0xcbf29ce484222645ull || !tl.hash) continue;  // (an empty label)
                    tl.file = "bin/message/English/" + file;
                    tl.when = name + " (" + table + ")";
                    arceus_talk_.emplace(key, tl);
                }
            }
        }
        return true;
    }
    // Z-A: the placement spawners
    auto sp = std::make_unique<Table>();
    if (!load_table(g, "world/ik_data/field/npc_spawner/placement_npc_spawner_data/placement_npc_spawner_data/placement_npc_spawner_data_array.bin", *sp, err))
        return false;
    {
        const fb::Doc &d = sp->doc;
        const fb::DVal *vals = fld(d, d.root, "values");
        for (size_t i = 0; vals && i < vals->items.size(); i++) {
            const fb::DVal *rows = fld(d, vals->items[i], "root");
            for (size_t k = 0; rows && k < rows->items.size(); k++) {
                const fb::DVal &e = rows->items[k];
                NpcInfo n;
                n.id = str(d, e, "id"), n.asset = str(d, e, "assetId");
                n.table = 0, n.path = "values/" + std::to_string(i) + "/root/" + std::to_string(k);
                const fb::DVal *conds = fld(d, e, "appearingConditionList");
                for (size_t c = 0; conds && c < conds->items.size(); c++) {
                    const fb::DVal &ac = conds->items[c];
                    std::string w;
                    if (const fb::DVal *el = fld(d, ac, "element"))
                        for (const fb::DVal &x : el->items)
                            if (const fb::DVal *ps = fld(d, x, "param"))
                                for (const fb::DVal &p : ps->items) {
                                    std::string cn = str(d, p, "condition");
                                    if (cn.size() > 10 && cn.compare(cn.size() - 10, 10, "_condition") == 0) cn.resize(cn.size() - 10);
                                    if (const fb::DVal *pa = fld(d, p, "param"))
                                        for (const fb::DVal &x : pa->items)
                                            if (x.kind == fb::DVal::String && !x.str.empty()) cn += " " + x.str;
                                            else if (x.kind == fb::DVal::Scalar) cn += " " + fb::scalar_text(x.base, x.raw.data());
                                    if (!cn.empty() && cn != "force") w += (w.empty() ? "" : ", ") + cn;
                                }
                    if (!w.empty()) n.when += (n.when.empty() ? "" : " | ") + w;
                    SpawnWhen sw;  // (the same, for the story filter)
                    if (const fb::DVal *el = fld(d, ac, "element"))
                        for (const fb::DVal &x : el->items) {
                            std::vector<NpcCond> any;
                            if (const fb::DVal *ps = fld(d, x, "param"))
                                for (const fb::DVal &p : ps->items) {
                                    NpcCond c;
                                    c.name = str(d, p, "condition");
                                    if (const fb::DVal *o = fld(d, p, "op"); o && o->raw.size() == 4) std::memcpy(&c.op, o->raw.data(), 4);
                                    if (const fb::DVal *pa = fld(d, p, "param"))
                                        for (const fb::DVal &v : pa->items) c.params.push_back(v.kind == fb::DVal::String ? v.str : fb::scalar_text(v.base, v.raw.data()));
                                    if (c.name == "phase_condition")
                                        for (const std::string &v : c.params) phase_marks_.push_back(std::atoi(v.c_str()));
                                    any.push_back(std::move(c));
                                }
                            if (!any.empty()) sw.elements.push_back(std::move(any));
                        }
                    if (const fb::DVal *so = fld(d, ac, "spawnerObjectInfoList"))
                        for (const fb::DVal &o : so->items) {
                            std::string on = str(d, o, "objectName");
                            if (!on.empty()) object_npc_[on] = n.id, object_when_[on] = sw;
                        }
                }
                if (n.when.empty()) n.when = "always";
                npcs_[n.id] = std::move(n);
            }
        }
    }
    tables.push_back(std::move(sp));
    std::sort(phase_marks_.begin(), phase_marks_.end());
    phase_marks_.erase(std::unique(phase_marks_.begin(), phase_marks_.end()), phase_marks_.end());
    // looks
    Table assets, tmpl;
    std::string e2;
    if (load_table(g, "world/ik_data/field/npc/npc_asset_data/npc_asset_data/npc_asset_data.bin", assets, e2)) {
        const fb::Doc &d = assets.doc;
        if (const fb::DVal *rows = fld(d, d.root, "root"))
            for (const fb::DVal &e : rows->items) {
                std::string id = str(d, e, "assetId");
                asset_ids_.push_back(id);
                if (const fb::DVal *ni = fld(d, e, "npcInfoList"))
                    for (const fb::DVal &x : ni->items) {
                        const fb::DVal *t = fld(d, x, "objectTemplateId");
                        int32_t v = 0;
                        if (t && t->raw.size() == 4) std::memcpy(&v, t->raw.data(), 4);
                        asset_templates_[id].push_back(v);
                    }
            }
        std::sort(asset_ids_.begin(), asset_ids_.end());
    }
    if (load_table(g, "world/ik_data/field/npc/npc_object_template_data/npc_object_template_data/npc_object_template_data.bin", tmpl, e2)) {
        const fb::Doc &d = tmpl.doc;
        if (const fb::DVal *rows = fld(d, d.root, "root"))
            for (const fb::DVal &e : rows->items) {
                const fb::DVal *t = fld(d, e, "id");
                int32_t v = 0;
                if (t && t->raw.size() == 4) std::memcpy(&v, t->raw.data(), 4);
                std::string p = str(d, e, "path");
                if (!p.empty()) templates_[v] = p;
            }
    }
    // what they say
    Bytes tb;
    if (read_path(g, "ik_event/bin/npc_talk_data/npc_talk_data.bin", tb)) {
        talk_ = std::make_unique<Table>();
        talk_->path = "ik_event/bin/npc_talk_data/npc_talk_data.bin";
        talk_schema(talk_->schema);
        std::string e3;
        if (!talk_->doc.read(talk_->schema, tb.data(), tb.size(), e3)) talk_.reset();
        else
            for (auto &[id, n] : npcs_) refresh_talk(g, n);
    }
    return true;
}

int NpcData::talk_entry(const std::string &id, bool create) {
    if (!talk_) return -1;
    fb::Doc &d = talk_->doc;
    const fb::DVal *es = fld(d, d.root, "entries");
    for (size_t i = 0; es && i < es->items.size(); i++)
        if (str(d, es->items[i], "id") == id) return (int)i;
    if (!create) return -1;
    int i = d.append("entries");
    if (i < 0) return -1;
    d.set_string("entries/" + std::to_string(i) + "/id", id);
    talk_->dirty = true;
    return i;
}

void NpcData::refresh_talk(Game &g, NpcInfo &n) {
    n.talk.clear();
    int ei = talk_entry(n.id, false);
    if (ei < 0) return;
    fb::Doc &d = talk_->doc;
    const fb::DVal *vars = d.at("entries/" + std::to_string(ei) + "/variants");
    for (size_t k = 0; vars && k < vars->items.size(); k++) {
        const fb::DVal &var = vars->items[k];
        std::string when;
        if (const fb::DVal *gs = fld(d, var, "groups"))
            for (const fb::DVal &grp : gs->items) {
                std::string gw;
                if (const fb::DVal *cs = fld(d, grp, "conds"))
                    for (const fb::DVal &c : cs->items) {
                        std::string cn = str(d, c, "name");
                        if (cn.size() > 10 && cn.compare(cn.size() - 10, 10, "_condition") == 0) cn.resize(cn.size() - 10);
                        if (const fb::DVal *ps = fld(d, c, "params"))
                            for (const fb::DVal &p : ps->items) if (!p.str.empty()) cn += " " + p.str;
                        if (cn != "force") gw += (gw.empty() ? "" : ", ") + cn;
                    }
                if (!gw.empty()) when += (when.empty() ? "" : "  or  ") + gw;
            }
        if (const fb::DVal *ls = fld(d, var, "lines"))
            for (const fb::DVal &lt : ls->items) {
                TalkLine tl;
                tl.label = str(d, lt, "label");
                std::string file = str(d, lt, "file");
                for (const char *dir : {"sk", "script", "common"}) {
                    std::string p = std::string("ik_message/dat/English/") + dir + "/" + file + ".dat";
                    if (g.find(fnv1a64(p)) >= 0) { tl.file = p; break; }
                }
                if (tl.file.empty()) tl.file = "ik_message/dat/English/script/" + file + ".dat";
                tl.when = when.empty() ? "always" : when;
                tl.variant = (int)k;
                n.talk.push_back(tl);
            }
    }
}

bool NpcData::add_line(Game &g, NpcInfo &n, int variant, const std::string &text, const std::string &fallback, std::string &err) {
    int ei = talk_entry(n.id, true);
    if (ei < 0) { err = "no talk data"; return false; }
    fb::Doc &d = talk_->doc;
    std::string vp = "entries/" + std::to_string(ei) + "/variants";
    const fb::DVal *vars = d.at(vp, true);
    if (variant < 0 || !vars || variant >= (int)vars->items.size()) {  // (a new variant: said always)
        variant = d.append(vp);
        std::string gp = vp + "/" + std::to_string(variant) + "/groups";
        int gi = d.append(gp);
        int ci = d.append(gp + "/" + std::to_string(gi) + "/conds");
        d.set_string(gp + "/" + std::to_string(gi) + "/conds/" + std::to_string(ci) + "/name", "force_condition");
    }
    std::string file = fallback;
    for (const TalkLine &t : n.talk) if (!t.file.empty()) { file = t.file; break; }
    if (file.empty()) { err = "no message file to put the line in"; return false; }
    std::string base = file.substr(file.rfind('/') + 1);
    base = base.substr(0, base.rfind('.'));
    // its label: new in that file
    MsgFile *mf = messages().get(g, file);
    if (!mf) { err = "can't read " + file; return false; }
    std::string label;
    for (int k = 1;; k++) {
        label = "msg_ls_" + n.id + "_" + std::to_string(k);
        if (mf->find(label) < 0) break;
    }
    for (const std::string &lang : languages(g.kind())) {
        std::string p = lang == "English" ? file : message_in(g, file, lang);
        if (!p.empty()) messages().add_line(g, p, label, text);
    }
    std::string lp = vp + "/" + std::to_string(variant) + "/lines";
    int li = d.append(lp);
    std::string at = lp + "/" + std::to_string(li);
    d.set_string(at + "/label", label);
    d.set_string(at + "/file", base);
    d.set_string(at + "/kind", "0");
    talk_->dirty = true;
    refresh_talk(g, n);
    return true;
}

bool cond_holds(const NpcCond &c, const StoryState &s) {
    const std::string &n = c.name;
    if (n == "time_noon_condition") return s.day;
    if (n == "time_night_condition") return !s.day;
    if (n == "flag_condition" && !c.params.empty() && s.flags) {  // (1: set, 2: not set)
        auto it = s.flags->find(c.params[0]);
        if (it == s.flags->end()) return true;
        return c.op == 2 ? it->second == 0 : it->second != 0;
    }
    bool work = n == "work_condition" && c.params.size() > 1 && s.works;
    if (work && !s.works->count(c.params[0])) return true;
    if ((n == "phase_condition" && !c.params.empty()) || work) {
        size_t o = work ? 1 : 0;  // (a work's: its name, then the values)
        int a = std::atoi(c.params[o].c_str()), b = c.params.size() > o + 1 ? std::atoi(c.params[o + 1].c_str()) : a;
        int v = work ? s.works->at(c.params[0]) : s.phase;
        switch (c.op) {  // (the operators as the game's data reads: 1 =, 2 !=, 3 <, 4 <=, 5 >, 6 >=, 7 / 8 / 100 ranges)
        case 1: return v == a;
        case 2: return v != a;
        case 3: return v < a;
        case 4: return v <= a;
        case 5: return v > a;
        case 6: return v >= a;
        case 7: return v > a && v < b;
        case 8: case 100: return v >= a && v <= b;
        default: return true;
        }
    }
    return true;  // (force, flags, quests, zones: what the editor can't know)
}

bool spawn_visible(const SpawnWhen &w, const StoryState &s) {
    for (const std::vector<NpcCond> &any : w.elements) {
        bool ok = false;
        for (const NpcCond &c : any) ok |= cond_holds(c, s);
        if (!ok) return false;
    }
    return true;
}

const SpawnWhen *NpcData::when_of(const std::string &name) const {
    auto it = object_when_.find(name);
    return it == object_when_.end() ? nullptr : &it->second;
}

NpcInfo *NpcData::by_object(const std::string &name) {
    auto it = object_npc_.find(name);
    if (it == object_npc_.end()) return nullptr;
    auto n = npcs_.find(it->second);
    return n == npcs_.end() ? nullptr : &n->second;
}

std::vector<TalkLine> NpcData::talk_arceus(const std::string &npc_name) const {
    size_t np = npc_name.find("npc");
    std::string key = np == std::string::npos ? npc_name : npc_name.substr(np);
    std::vector<TalkLine> out;
    auto [a, b] = arceus_talk_.equal_range(key);
    for (auto it = a; it != b; ++it) out.push_back(it->second);
    return out;
}

static void strings_in(const Bytes &b, std::vector<std::string> &out) {  // (printable runs, as the tools' "strings")
    std::string cur;
    for (uint8_t c : b) {
        if (c >= 0x20 && c < 0x7f) cur += (char)c;
        else {
            if (cur.size() >= 4) out.push_back(cur);
            cur.clear();
        }
    }
    if (cur.size() >= 4) out.push_back(cur);
}

uint64_t NpcData::arceus_name(uint64_t chara) const {
    auto it = arceus_names_.find(chara);
    return it == arceus_names_.end() ? 0 : it->second;
}

std::vector<NpcPart> NpcData::arceus_look(uint64_t chara) const {
    auto it = arceus_chars_.find(chara);
    return it == arceus_chars_.end() ? std::vector<NpcPart>() : it->second;
}

const NpcPart *NpcData::arceus_part(const std::string &model) const {
    for (auto &[ch, parts] : arceus_chars_)
        for (const NpcPart &p : parts)
            if (p.model == model && !p.body.empty()) return &p;
    return nullptr;
}

std::vector<const NpcPart *> NpcData::arceus_parts(const std::string &model) const {
    std::vector<const NpcPart *> out;
    for (auto &[ch, parts] : arceus_chars_)
        for (const NpcPart &p : parts)
            if (p.model == model && !p.body.empty()) out.push_back(&p);
    return out;
}

// Z-A's part -> body table comes from reading every look (~30 s): kept in the editor's folder (za_looks.txt) under a
// key of the game's RomFS (its path, data.trpfd's size and time) and the mod (its path and the newest time of the
// files a look is made from: scenes, character data, tables)
static std::string looks_cache_path() {
#ifdef _WIN32
    const char *b = std::getenv("APPDATA");
    return std::string(b ? b : ".") + "/LegendsStudio/za_looks.txt";
#else
    const char *x = std::getenv("XDG_CONFIG_HOME"), *h = std::getenv("HOME");
    return (x && *x ? std::string(x) : std::string(h ? h : ".") + "/.config") + "/LegendsStudio/za_looks.txt";
#endif
}

static std::string looks_cache_key(Game &g) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto stamp = [&](const fs::path &p) {
        auto t = fs::last_write_time(p, ec);
        if (ec) return std::string("-");
        return std::to_string(fs::file_size(p, ec)) + "@" + std::to_string((long long)t.time_since_epoch().count());
    };
    std::string k = "v1|" + g.romfs() + "|" + stamp(fs::path(g.romfs()) / "arc" / "data.trpfd") + "|" + g.mod() + "|";
    long long newest = 0;
    if (!g.mod().empty() && fs::is_directory(g.mod(), ec))
        for (auto it = fs::recursive_directory_iterator(g.mod(), ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::string ext = it->path().extension().string();
            if (ext != ".trscn" && ext != ".bin" && ext.rfind(".ccdata", 0) != 0 && ext != ".trmdl") continue;
            auto t = fs::last_write_time(it->path(), ec);
            if (!ec) newest = std::max(newest, (long long)t.time_since_epoch().count());
        }
    return k + std::to_string(newest);
}

std::vector<NpcPart> NpcData::za_parts(Game &g, const std::string &model) {
    if (!za_by_model_done_) {
        za_by_model_done_ = true;
        std::string key = looks_cache_key(g), path = looks_cache_path();
        std::ifstream in(path);
        std::string line;
        if (in && std::getline(in, line) && line == key) {
            while (std::getline(in, line)) {
                size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
                if (b == std::string::npos) continue;
                NpcPart p;
                p.model = line.substr(0, a), p.body = line.substr(a + 1, b - a - 1), p.idle = line.substr(b + 1);
                za_by_model_.emplace(p.model, p);
            }
        } else {
            for (const std::string &a : asset_ids_)
                for (const NpcPart &p : look(g, a))
                    if (!p.body.empty()) za_by_model_.emplace(p.model, p);
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
            std::ofstream o(path + ".tmp");
            o << key << "\n";
            std::set<std::string> seen;  // (one line per model / body / idle)
            for (auto &[m, p] : za_by_model_)
                if (seen.insert(m + "\t" + p.body + "\t" + p.idle).second) o << m << "\t" << p.body << "\t" << p.idle << "\n";
            o.close();
            if (o) std::filesystem::rename(path + ".tmp", path, ec);
        }
    }
    std::vector<NpcPart> out;
    for (auto [it, end] = za_by_model_.equal_range(model); it != end; ++it) out.push_back(it->second);
    return out;
}

std::vector<std::string> NpcData::models_on_body(Game &g, const std::string &body) {
    std::set<std::string> out;
    if (g.kind() == GameKind::Arceus) {
        for (auto &[ch, parts] : arceus_chars_)
            for (const NpcPart &p : parts)
                if (p.body == body) out.insert(p.model);
    } else {
        za_parts(g, "");  // (the table built)
        for (auto &[m, p] : za_by_model_)
            if (p.body == body) out.insert(m);
    }
    return std::vector<std::string>(out.begin(), out.end());
}

std::string NpcPart::key() const {
    std::string k = "npc:" + model + "|" + idle + "|" + body + "|";
    for (auto &[m, c] : colors) k += m + "=" + std::to_string(c[0]) + "," + std::to_string(c[1]) + "," + std::to_string(c[2]) + "," + std::to_string(c[3]) + ";";
    for (auto &[m, v] : ints) k += m + "=" + std::to_string(v) + ";";
    char b[96];
    for (auto &[m, v] : vecs) std::snprintf(b, sizeof b, "=%.6g,%.6g,%.6g,%.6g;", v[0], v[1], v[2], v[3]), k += m + b;
    if (!hide.empty()) {
        k += "!hide=";
        for (const std::string &h : hide) k += h + ",";
        k += ";";
    }
    if (!materials.empty()) {
        k += "!mtr=";
        for (const std::string &f : materials) k += f + ",";
        k += ";";
    }
    return k;
}

bool NpcPart::parse(const std::string &key, NpcPart &o) {
    if (key.rfind("npc:", 0) != 0) return false;
    size_t a = key.find('|', 4), m = a == std::string::npos ? a : key.find('|', a + 1);
    size_t b = m == std::string::npos ? m : key.find('|', m + 1);
    if (b == std::string::npos) return false;
    o.model = key.substr(4, a - 4), o.idle = key.substr(a + 1, m - a - 1), o.body = key.substr(m + 1, b - m - 1);
    o.colors.clear(), o.ints.clear(), o.vecs.clear(), o.hide.clear(), o.materials.clear();
    for (size_t p = b + 1; p < key.size();) {
        size_t e = key.find(';', p), q = key.find('=', p);
        if (e == std::string::npos || q == std::string::npos || q > e) break;
        std::string name = key.substr(p, q - p), val = key.substr(q + 1, e - q - 1);
        if (name == "!hide" || name == "!mtr") {  // (comma-ended lists)
            for (size_t s0 = 0, c; (c = val.find(',', s0)) != std::string::npos; s0 = c + 1)
                if (name == "!hide") o.hide.insert(val.substr(s0, c - s0));
                else o.materials.push_back(val.substr(s0, c - s0));
        } else if (name.find('/') == std::string::npos) {  // (a material's four palette columns / Arceus's "#layers")
            std::array<int, 4> c{};
            std::sscanf(val.c_str(), "%d,%d,%d,%d", &c[0], &c[1], &c[2], &c[3]);
            o.colors[name] = c;
        } else if (val.find(',') == std::string::npos) {
            o.ints[name] = std::atoi(val.c_str());
        } else {
            std::array<float, 4> v{};
            std::sscanf(val.c_str(), "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]);
            o.vecs[name] = v;
        }
        p = e + 1;
    }
    return true;
}

// a motion set's idle loop, from the set itself: its .tracn names its .tracr (the "resource" list), which names every
// .tranm it plays - so no file names need to be known (the game's motion files are mostly unnamed in data.trpfd)
std::string NpcData::idle_of(Game &g, const std::string &tracn) {
    auto c = tracn_idle_.find(tracn);
    if (c != tracn_idle_.end()) return c->second;
    std::string &out = tracn_idle_[tracn];
    std::string dir = path_dir(tracn), tracr;
    Bytes nb, rb;
    std::vector<std::string> ss;
    if (read_path(g, tracn, nb)) strings_in(nb, ss);
    for (const std::string &x : ss)
        if (x.size() > 6 && x.compare(x.size() - 6, 6, ".tracr") == 0) { tracr = dir + x; break; }
    if (tracr.empty() && tracn.size() > 6) tracr = tracn.substr(0, tracn.size() - 6) + ".tracr";  // (as named alike)
    ss.clear();
    if (!read_path(g, tracr, rb)) return out;
    strings_in(rb, ss);
    std::string any;  // ("<id>_00001_defaultwait01_loop" first, then another default wait loop, then any wait loop)
    for (const std::string &x : ss) {
        if (x.size() < 11 || x.compare(x.size() - 11, 11, "_loop.tranm") != 0 || g.find(fnv1a64(dir + x)) < 0) continue;
        if (x.find("_00001_defaultwait01_loop.") != std::string::npos) return out = dir + x;
        if (x.find("defaultwait") != std::string::npos && (any.empty() || any.find("defaultwait") == std::string::npos)) any = dir + x;
        else if (any.empty() && x.find("wait") != std::string::npos && x.find("battlewait") == std::string::npos) any = dir + x;
    }
    return out = any;
}

std::string NpcData::idle_in(Game &g, const std::string &dir) {  // a motion folder's idle loop
    if (idles_.empty())
        for (const FileRef &f : g.files())
            if (f.path.size() > 24 && f.path.compare(f.path.size() - 24, 24, "defaultwait01_loop.tranm") == 0) idles_[path_dir(f.path)].push_back(f.path);
    auto it = idles_.find(dir);
    if (it != idles_.end() && !it->second.empty()) {
        std::string best = it->second[0];  // (the plain one: "<id>_00001_defaultwait01_loop")
        for (const std::string &p : it->second) if (p.find("_00001_") != std::string::npos) best = p;
        return best;
    }
    // (names unknown: the folder's own motion set, "<dir>/trNNNN_NN_.../" -> "trNNNN_NN_base.tracn")
    std::string d = dir;
    while (!d.empty() && d.back() == '/') d.pop_back();
    std::string folder = d.substr(d.rfind('/') + 1);
    size_t u = folder.find('_');
    if (u == std::string::npos) return "";
    size_t u2 = folder.find('_', u + 1);
    std::string id = folder.substr(0, u2 == std::string::npos ? folder.size() : u2);
    return idle_of(g, d + "/" + id + "_base.tracn");
}

// a Z-A part's .trmmt with the character's options (option set name -> option number) into p.ints / p.vecs / p.hide /
// p.materials.
//   .trmmt {2 [variation {0 name, 1 [.trmtr: the variation's own material files], 2 [mesh {0 name, 1 shown}],
//   3 [set {0 name, 9 kind, 10 data}]}]}; kind 1 = colours: data {0 options, 1 [material {0 name, 3 [vec4 parameter
//   {0 name, 1 [vec4, one an option]}], 4 [int parameter {0 name, 1 [int, one an option]}]}]}; kind 2 = meshes shown:
//   data {0 options, 2 [mesh {0 name, 1 [bool, one an option]}]}. A set the character gives no option keeps the
//   material's own values / the variation's meshes.
void apply_trmmt(const Bytes &mb, const std::string &variation, const std::map<std::string, int> &options, NpcPart &p, const std::string &dir) {
    fb::Table mr = fb::Table::root(fb::Buf{mb.data(), mb.size()});
    fb::Vec mvars = mr.vec(2);
    int pick = -1;
    for (uint32_t a = 0; a < mvars.count && mvars.fits(4); a++)
        if (std::string(mvars.table(a).string(0)) == variation || (pick < 0 && a == 0)) pick = (int)a;
    if (pick < 0) return;
    fb::Table mv = mvars.table((uint32_t)pick);
    fb::Vec files = mv.vec(1);
    for (uint32_t k = 0; k < files.count && files.fits(4); k++)
        if (!files.string(k).empty()) p.materials.push_back(path_normalize(dir + std::string(files.string(k))));
    fb::Vec meshes = mv.vec(2);
    for (uint32_t k = 0; k < meshes.count && meshes.fits(4); k++)
        if (!meshes.table(k).scalar<uint8_t>(1)) p.hide.insert(std::string(meshes.table(k).string(0)));
    fb::Vec sets = mv.vec(3);
    for (uint32_t b = 0; b < sets.count && sets.fits(4); b++) {
        fb::Table st = sets.table(b);
        auto ov = options.find(std::string(st.string(0)));
        if (ov == options.end()) continue;
        int n = ov->second, kind = st.scalar<uint8_t>(9);
        fb::Table data = st.table(10);
        if (kind == 2) {
            fb::Vec ms = data.vec(2);
            for (uint32_t q = 0; q < ms.count && ms.fits(4); q++) {
                fb::Table mt = ms.table(q);
                fb::Vec on = mt.vec(1);
                if (n < 0 || (uint32_t)n >= on.count || !on.fits(1)) continue;
                std::string mesh(mt.string(0));
                if (on.scalar<uint8_t>((uint32_t)n)) p.hide.erase(mesh);
                else p.hide.insert(mesh);
            }
            continue;
        }
        if (kind != 1) continue;
        fb::Vec ms = data.vec(1);
        for (uint32_t q = 0; q < ms.count && ms.fits(4); q++) {
            fb::Table mt = ms.table(q);
            std::string mname(mt.string(0));
            fb::Vec vp = mt.vec(3);
            for (uint32_t w = 0; w < vp.count && vp.fits(4); w++) {
                fb::Table pr = vp.table(w);
                fb::Vec vals = pr.vec(1);
                if (n < 0 || (uint32_t)n >= vals.count || !vals.fits(16)) continue;
                std::array<float, 4> v;
                for (int c = 0; c < 4; c++) v[c] = vals.scalar<float>((uint32_t)n * 4 + c);
                p.vecs[mname + "/" + std::string(pr.string(0))] = v;
            }
            fb::Vec ip = mt.vec(4);
            for (uint32_t w = 0; w < ip.count && ip.fits(4); w++) {
                fb::Table pr = ip.table(w);
                fb::Vec vals = pr.vec(1);
                if (n < 0 || (uint32_t)n >= vals.count || !vals.fits(4)) continue;
                p.ints[mname + "/" + std::string(pr.string(0))] = vals.scalar<int32_t>((uint32_t)n);
            }
        }
    }
}

// a motion's .tracm beside its .tranm (Z-A: meshes shown / hidden, material values animated): the meshes it shows
// hidden in its first frame - a Pokemon's other ears, closed eyes and the like.
//   .tracm {1 [track {0 mesh shape, 5 visibility {2 {0 kind, 1 {0 shown}}}}]}
void tracm_hidden(Game &g, const std::string &tranm, std::set<std::string> &hide) {
    if (tranm.size() < 6 || tranm.compare(tranm.size() - 6, 6, ".tranm") != 0) return;
    Bytes b;
    if (!read_path(g, tranm.substr(0, tranm.size() - 6) + ".tracm", b)) return;
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec tracks = r.vec(1);
    for (uint32_t i = 0; i < tracks.count && tracks.fits(4); i++) {
        fb::Table t = tracks.table(i);
        if (!t.has(5)) continue;
        fb::Table v = t.table(5).table(2);
        if (!v.ok || !v.has(1)) continue;
        if (!v.table(1).scalar<uint8_t>(0)) hide.insert(std::string(t.string(0)));
    }
}

void apply_look(const NpcPart &p, Material &m) {
    std::string pre = m.name + "/";
    for (auto it = p.ints.lower_bound(pre); it != p.ints.end() && it->first.compare(0, pre.size(), pre) == 0; ++it)
        m.ints[it->first.substr(pre.size())] = it->second;
    for (auto it = p.vecs.lower_bound(pre); it != p.vecs.end() && it->first.compare(0, pre.size(), pre) == 0; ++it)
        m.vec4s[it->first.substr(pre.size())] = it->second;
}

std::vector<NpcPart> NpcData::look(Game &g, const std::string &asset) {
    auto c = parts_cache_.find(asset);
    if (c != parts_cache_.end()) return c->second;
    std::vector<NpcPart> &out = parts_cache_[asset];
    auto at = asset_templates_.find(asset);
    if (at == asset_templates_.end()) return out;
    for (int tid : at->second) {
        auto tp = templates_.find(tid);
        if (tp == templates_.end()) continue;
        Bytes tb;
        std::string tpath;
        if (!read_any(g, tp->second, tb, &tpath)) continue;
        Scene sc;
        std::string err;
        if (!sc.parse(tb, err)) continue;
        std::string ccdatam, variant;
        std::vector<std::string> models;
        std::vector<const SceneEntry *> stack;
        for (const SceneEntry &e : sc.entries) stack.push_back(&e);
        while (!stack.empty()) {
            const SceneEntry *e = stack.back();
            stack.pop_back();
            for (const SceneEntry &k : e->kids) stack.push_back(&k);
            if (e->data + e->size > tb.size()) continue;
            fb::Table t = fb::Table::root(fb::Buf{tb.data() + e->data, e->size});
            if (e->type == "trinity_ModelComponent") {
                std::string m(t.string(0));
                if (!m.empty()) models.push_back(path_normalize(path_dir(tpath) + m));
            } else if (e->type == "trinity_CharacterCreationMasterComponent") {
                fb::Vec v = t.vec(15);
                if (v.count && v.fits(4)) ccdatam = v.table(0).string(1), variant = v.table(0).string(2);
            }
        }
        for (const std::string &m : models) {  // (a model of its own: Pokemon, unique characters)
            NpcPart p;
            p.model = m;
            std::string d = path_dir(m);
            if (size_t k = d.find("/model_"); k != std::string::npos) p.idle = idle_in(g, d.substr(0, k) + "/motion_" + d.substr(k + 7));
            out.push_back(p);
        }
        if (!ccdatam.empty()) {  // a human made of parts: .ccdatam -> the variant's .ccdata -> its parts and colours
            Bytes cm, cd;
            if (!read_path(g, ccdatam, cm)) continue;
            std::vector<std::string> ss;
            strings_in(cm, ss);
            std::string ccdata;
            for (size_t i = 0; i < ss.size(); i++)
                if (ss[i].size() > 7 && ss[i].compare(ss[i].size() - 7, 7, ".ccdata") == 0 && (ccdata.empty() || (i + 1 < ss.size() && ss[i + 1] == variant)))
                    ccdata = path_normalize(path_dir(ccdatam) + ss[i]);
            if (ccdata.empty() || !read_path(g, ccdata, cd)) continue;
            std::string cdir = path_dir(ccdata), idle;
            ss.clear();
            strings_in(cd, ss);
            for (const std::string &x : ss)  // (the base body's motion folder: its idle)
                if (x.size() > 11 && x.compare(x.size() - 11, 11, "_base.tracn") == 0 && idle.empty()) {
                    std::string tracn = path_normalize(cdir + x);
                    idle = idle_in(g, path_dir(tracn));
                    if (idle.empty()) idle = idle_of(g, tracn);
                }
            std::string vname = variant.substr(variant.rfind('_') + 1);  // ("tr0048_00_fa01_ra02" -> "ra02")
            fb::Table root = fb::Table::root(fb::Buf{cd.data(), cd.size()});
            // the variant's colour options: part -> (option set name -> value)
            std::map<std::string, std::map<std::string, int>> options;
            std::map<std::string, std::string> part_variation;  // (the variant's own variation of a part, e.g. "tex_01")
            fb::Vec vars = root.vec(3);
            for (uint32_t i = 0; i < vars.count && vars.fits(4); i++) {
                fb::Table v = vars.table(i);
                if (std::string(v.string(0)) != vname && vars.count > 1) continue;
                fb::Vec ps = v.vec(1);
                for (uint32_t k = 0; k < ps.count && ps.fits(4); k++) {
                    fb::Table pt = ps.table(k);
                    fb::Vec os = pt.vec(2);
                    options[std::string(pt.string(0))];
                    if (!pt.string(1).empty()) part_variation[std::string(pt.string(0))] = pt.string(1);
                    for (uint32_t q = 0; q < os.count && os.fits(4); q++) options[std::string(pt.string(0))][std::string(os.table(q).string(0))] = os.table(q).scalar<int32_t>(1);
                }
                break;
            }
            fb::Vec parts = root.vec(0);
            std::string body;  // (the "default" part: the body, a skeleton without meshes)
            for (uint32_t i = 0; i < parts.count && parts.fits(4); i++) {
                std::string model(parts.table(i).string(2));
                if (model.find("/model_cc_base/") != std::string::npos && model.size() > 6)
                    body = path_normalize(cdir + model.substr(0, model.size() - 6) + ".trskl");
            }
            for (uint32_t i = 0; i < parts.count && parts.fits(4); i++) {
                fb::Table pt = parts.table(i);
                std::string pname(pt.string(0)), model(pt.string(2)), mmt(pt.string(3)), variation(pt.string(5));
                if (model.empty() || model.find("/model_cc_base/") != std::string::npos) continue;
                NpcPart p;
                p.model = path_normalize(cdir + model);
                bool dup = false;  // (the template's own model named again)
                for (const NpcPart &q : out) dup |= q.model == p.model;
                if (dup) continue;
                p.idle = idle;
                p.body = body;
                // its colours: the options the variant gives this part (by option set name), each picking its value of
                // the parameter lists its .trmmt ties to them
                // (and its variation: the meshes it shows, the material files it's drawn with)
                if (auto pv = part_variation.find(pname); pv != part_variation.end()) variation = pv->second;
                auto oit = options.find(pname);
                if (!mmt.empty()) {
                    Bytes mb;
                    static const std::map<std::string, int> none;
                    std::string mmt_path = path_normalize(cdir + mmt);
                    if (read_path(g, mmt_path, mb)) apply_trmmt(mb, variation, oit != options.end() ? oit->second : none, p, path_dir(mmt_path));
                }
                out.push_back(p);
            }
        }
        if (!out.empty()) break;
    }
    return out;
}

bool NpcData::set_asset(NpcInfo &n, const std::string &asset) {
    if (n.table < 0 || n.table >= (int)tables.size()) return false;
    Table &t = *tables[n.table];
    if (!t.doc.set_string(n.path + "/assetId", asset)) return false;
    n.asset = asset;
    t.dirty = true;
    return true;
}

bool NpcData::dirty() const {
    for (const auto &t : tables) if (t->dirty) return true;
    return talk_ && talk_->dirty;
}

bool NpcData::save(Game &g, std::string &err) {
    for (auto &t : tables) {
        if (!t->dirty) continue;
        int fi = g.find(fnv1a64(t->path));
        if (fi < 0) { err = "no file " + t->path; return false; }
        g.names().add(t->path);
        g.refresh_names();
        if (!g.write_mod(g.files()[fi], t->doc.write(), err)) return false;
        t->dirty = false;
    }
    if (talk_ && talk_->dirty) {
        int fi = g.find(fnv1a64(talk_->path));
        if (fi < 0) { err = "no file " + talk_->path; return false; }
        g.names().add(talk_->path);
        g.refresh_names();
        if (!g.write_mod(g.files()[fi], talk_->doc.write(), err)) return false;
        talk_->dirty = false;
    }
    return true;
}

const std::vector<std::string> &languages(GameKind k) {
    static const std::vector<std::string> za = {"English", "JPN", "JPN_KANJI", "French", "Italian", "German", "Spanish", "LATAM", "Korean", "Simp_Chinese", "Trad_Chinese"};
    static const std::vector<std::string> pla = {"English", "JPN", "JPN_KANJI", "French", "Italian", "German", "Spanish", "Korean", "Simp_Chinese", "Trad_Chinese"};
    return k == GameKind::Arceus ? pla : za;
}

std::string message_in(Game &g, const std::string &english, const std::string &lang) {
    size_t p = english.find("/English/");
    if (p == std::string::npos) return "";
    std::string q = english.substr(0, p + 1) + lang + english.substr(p + 8);
    return g.find(fnv1a64(q)) >= 0 ? q : "";
}

}  // namespace ls
