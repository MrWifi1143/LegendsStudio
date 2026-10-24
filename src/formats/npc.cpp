#include "npc.h"

#include <algorithm>
#include <cstring>

#include "../fb/flatbuf.h"
#include "model.h"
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
                    if (const fb::DVal *so = fld(d, ac, "spawnerObjectInfoList"))
                        for (const fb::DVal &o : so->items) {
                            std::string on = str(d, o, "objectName");
                            if (!on.empty()) object_npc_[on] = n.id;
                        }
                }
                if (n.when.empty()) n.when = "always";
                npcs_[n.id] = std::move(n);
            }
        }
    }
    tables.push_back(std::move(sp));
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

std::vector<std::string> NpcData::parts(Game &g, const std::string &asset) {
    auto c = parts_cache_.find(asset);
    if (c != parts_cache_.end()) return c->second;
    std::vector<std::string> &out = parts_cache_[asset];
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
                if (!m.empty()) out.push_back(path_normalize(path_dir(tpath) + m));
            } else if (e->type == "trinity_CharacterCreationMasterComponent") {
                fb::Vec v = t.vec(15);
                if (v.count && v.fits(4)) ccdatam = v.table(0).string(1), variant = v.table(0).string(2);
            }
        }
        if (!ccdatam.empty()) {  // a human: its character's parts
            Bytes cm, cd;
            if (!read_path(g, ccdatam, cm)) continue;
            std::vector<std::string> ss;
            strings_in(cm, ss);
            std::string ccdata;
            for (size_t i = 0; i < ss.size(); i++)
                if (ss[i].size() > 7 && ss[i].compare(ss[i].size() - 7, 7, ".ccdata") == 0 && (ccdata.empty() || (i + 1 < ss.size() && ss[i + 1] == variant)))
                    ccdata = path_normalize(path_dir(ccdatam) + ss[i]);
            if (ccdata.empty() || !read_path(g, ccdata, cd)) continue;
            ss.clear();
            strings_in(cd, ss);
            for (const std::string &s : ss)
                if (s.size() > 6 && s.compare(s.size() - 6, 6, ".trmdl") == 0) {
                    std::string m = path_normalize(path_dir(ccdata) + s);
                    if (std::find(out.begin(), out.end(), m) == out.end()) out.push_back(m);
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
