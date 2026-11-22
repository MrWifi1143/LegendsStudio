#include "quests.h"

#include <algorithm>
#include <cstring>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "message.h"

namespace ls {

namespace {
const char *const kFiles[2] = {"bin/event/event_progress/quest_list_sub.bin", "bin/event/event_progress/quest_list_main.bin"};
const uint64_t kEmpty = 0xcbf29ce484222645ull;  // (FNV of "": none)

size_t slot(const fb::Table &t, int i) { uint16_t fo = t.ok ? t.field_off(i) : 0; return fo ? t.pos + fo : 0; }

std::string str(const fb::Table &t, int i) { return t.ok ? std::string(t.string(i)) : ""; }

EvCond cond_of(const fb::Table &c) {
    EvCond e;
    if (!c.ok) return e;
    e.kind = c.scalar<uint64_t>(0), e.value = c.scalar<uint64_t>(1);
    e.work = str(c, 2), e.from = str(c, 3), e.to = str(c, 4);
    e.at_kind = slot(c, 0), e.at_value = slot(c, 1), e.at_work = slot(c, 2), e.at_from = slot(c, 3), e.at_to = slot(c, 4);
    return e;
}

EvAction action_of(const fb::Table &a) {
    EvAction x;
    if (!a.ok) return x;
    x.kind = a.scalar<uint64_t>(0), x.at_kind = slot(a, 0);
    fb::Vec v = a.vec(1);
    for (uint32_t k = 0; v && v.fits(4) && k < v.count; k++) {
        size_t s = v.pos + 4 * k;
        uint32_t o;
        std::memcpy(&o, a.b.p + s, 4);
        size_t sp = s + o;
        if (!o || sp + 4 > a.b.n) break;  // (a list of numbers, not of strings)
        uint32_t len;
        std::memcpy(&len, a.b.p + sp, 4);
        if (sp + 4 + len >= a.b.n || a.b.p[sp + 4 + len]) break;
        x.args.emplace_back((const char *)a.b.p + sp + 4, len);
        x.at_args.push_back(s);
    }
    return x;
}

bool put64(Bytes &b, size_t at, uint64_t v) {
    if (!at || at + 8 > b.size()) return false;
    std::memcpy(b.data() + at, &v, 8);
    return true;
}
}  // namespace

uint64_t quest_hash(const std::string &s) {
    uint64_t h = kEmpty;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

bool QuestData::load(Game &g, std::string &err) {
    if (loaded_) return true;
    loaded_ = true;
    event_data().load(g, err);  // (the names its triggers use: the requests' among them)
    for (int f = 0; f < 2; f++) {
        int fi = g.find(quest_hash(kFiles[f]));
        if (fi < 0 || !g.read(g.files()[fi], bytes_[f], err)) continue;
    }
    for (int f = 0; f < 2; f++) parse(g, f);
    err.clear();
    return !quests_.empty();
}

void QuestData::parse(Game &g, int f) {
    quests_.erase(std::remove_if(quests_.begin(), quests_.end(), [&](const Quest &q) { return q.file == kFiles[f]; }), quests_.end());
    const Bytes &b = bytes_[f];
    if (b.empty()) return;
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) {
        fb::Table t = v.table(i);
        if (!t.ok) continue;
        Quest q;
        q.file = kFiles[f], q.entry = i;
        q.name_hash = t.scalar<uint64_t>(1);
        q.name = event_data().name(q.name_hash);
        q.number = t.scalar<uint32_t>(2), q.at_number = slot(t, 2), q.at_name = slot(t, 1);
        q.title = t.scalar<uint64_t>(4), q.at_title = slot(t, 4);
        if (q.name.empty() || q.name[0] == '#') {  // (not named by a trigger: by its title's label, msg_questlist_questname_<name>)
            MsgFile *m = messages().get(g, q.text_file());
            int li = m ? m->find(q.title) : -1;
            const std::string pre = "msg_questlist_questname_";
            if (li >= 0 && m->lines[(size_t)li].label.rfind(pre, 0) == 0) q.name = m->lines[(size_t)li].label.substr(pre.size()), event_data().note_name(q.name);
        }
        q.client = t.scalar<uint64_t>(5), q.at_client = slot(t, 5);
        fb::Vec vals = t.vec(8), rw = t.vec(6), op = t.vec(7), ou = t.vec(9), dn = t.vec(10), ob = t.vec(11), mk = t.vec(12);
        for (uint32_t k = 0; vals && k < vals.count; k++) {
            QuestStage s;
            s.value = vals.scalar<uint32_t>(k), s.at_value = vals.pos + 4 * k;
            if (k < ou.count) { fb::Table x = ou.table(k); s.outline = x.scalar<uint64_t>(0), s.at_outline = slot(x, 0); }
            if (k < ob.count) { fb::Table x = ob.table(k); s.objective = x.scalar<uint64_t>(0), s.at_objective = slot(x, 0); }
            if (k < mk.count) {
                fb::Table x = mk.table(k);
                s.marker = x.scalar<uint64_t>(0), s.marker_area = x.scalar<uint64_t>(1), s.at_marker = slot(x, 0), s.at_marker_area = slot(x, 1);
            }
            if (k < rw.count) { EvAction a = action_of(rw.table(k)); if (a.kind && a.kind != kEmpty) s.rewards.push_back(a); }
            if (k < op.count) s.opens = cond_of(op.table(k));
            if (k < dn.count) s.done = cond_of(dn.table(k));
            q.stages.push_back(s);
        }
        quests_.push_back(std::move(q));
    }
}

std::string QuestData::text(Game &g, const Quest &q, uint64_t h, bool client) {
    if (!h || h == kEmpty) return "";
    MsgFile *m = messages().get(g, client ? "bin/message/English/common/namelist.dat" : q.text_file());
    int i = m ? m->find(h) : -1;
    return i < 0 ? "" : m->lines[(size_t)i].text;
}

std::string QuestData::description(Game &g, const Quest &q) {
    MsgFile *m = messages().get(g, "bin/message/English/script/quest_borad.dat");
    int i = m ? m->find("quest_desc_" + q.name) : -1;
    return i < 0 ? "" : m->lines[(size_t)i].text;
}

bool QuestData::set_text(Game &g, const Quest &q, uint64_t h, const std::string &text, bool client) {
    std::string file = client ? "bin/message/English/common/namelist.dat" : q.text_file();
    MsgFile *m = messages().get(g, file);
    int i = m ? m->find(h) : -1;
    return i >= 0 && messages().set(file, (size_t)i, text);
}

bool QuestData::set_value(Quest &q, size_t k, uint32_t v) {
    if (k >= q.stages.size() || !q.stages[k].at_value) return false;
    Bytes &b = bytes_[file_index(q)];
    std::memcpy(b.data() + q.stages[k].at_value, &v, 4);
    q.stages[k].value = v;
    dirty_[file_index(q)] = true;
    return true;
}

bool QuestData::set_reward_arg(Quest &q, size_t k, size_t i, size_t j, const std::string &v) {
    if (k >= q.stages.size() || i >= q.stages[k].rewards.size() || j >= q.stages[k].rewards[i].at_args.size()) return false;
    EvAction &a = q.stages[k].rewards[i];
    if (!fb::set_string(bytes_[file_index(q)], a.at_args[j], v)) return false;
    a.args[j] = v;
    dirty_[file_index(q)] = true;
    return true;
}

bool QuestData::set_client(Game &g, Quest &q, const std::string &name) {
    std::string label = "msg_namelist_quest_" + q.name;
    if (!q.at_client || !messages().add_line(g, "bin/message/English/common/namelist.dat", label, name)) return false;
    Bytes &b = bytes_[file_index(q)];
    uint64_t h = quest_hash(label);
    if (!put64(b, q.at_client, h)) return false;
    q.client = h;
    dirty_[file_index(q)] = true;
    return true;
}

bool QuestData::set_marker(Quest &q, size_t k, const std::string &target, const std::string &area) {
    if (k >= q.stages.size()) return false;
    Bytes &b = bytes_[file_index(q)];
    QuestStage &s = q.stages[k];
    uint64_t t = target.empty() ? kEmpty : quest_hash(target), a = area.empty() ? kEmpty : quest_hash(area);
    if (!put64(b, s.at_marker, t) || !put64(b, s.at_marker_area, a)) return false;
    s.marker = t, s.marker_area = a;
    dirty_[file_index(q)] = true;
    return true;
}

int QuestData::add(Game &g, int like, const std::string &name, uint32_t number, const std::string &title, std::string &err) {
    if (like < 0 || like >= (int)quests_.size()) { err = "no such request"; return -1; }
    for (const Quest &x : quests_) if (x.name == name) { err = name + " is taken"; return -1; }
    Quest from = quests_[(size_t)like];
    int f = file_index(from);
    // which entry of its file
    uint32_t idx = 0;
    for (const Quest &x : quests_) { if (&x == &quests_[(size_t)like]) break; if (x.file == from.file) idx++; }
    fb::GrowShape strs, act, cond, scal, tab, sh;
    strs.list = true, strs.strings = true;
    act.list = true, act.deep[1] = strs;
    cond.list = true, cond.strs = {2, 3, 4};
    scal.list = true, scal.scalars = true;
    tab.list = true;
    sh.deep[6] = act, sh.deep[7] = cond, sh.deep[8] = scal, sh.deep[9] = tab, sh.deep[10] = cond, sh.deep[11] = tab, sh.deep[12] = tab;
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow(bytes_[f], 0, {idx}, sh, out, made, err)) return -1;
    bytes_[f] = std::move(out);
    dirty_[f] = true;
    parse(g, f);
    Quest &q = quests_.back();
    Bytes &b = bytes_[f];
    put64(b, q.at_name, quest_hash(name));
    if (q.at_number) std::memcpy(b.data() + q.at_number, &number, 4);
    // its texts: lines of its own (copies of the one it was made from), so changing them leaves that one as it was
    std::string tf = q.text_file();
    auto line = [&](const std::string &label, const std::string &text) -> uint64_t {
        return put_line(g, tf, label, text) ? quest_hash(label) : 0;
    };
    if (uint64_t h = line("msg_questlist_questname_" + name, title)) put64(b, q.at_title, h);
    std::string desc = description(g, from);
    put_line(g, "bin/message/English/script/quest_borad.dat", "quest_desc_" + name, desc.empty() ? title : desc);
    for (size_t k = 0; k < q.stages.size(); k++) {
        QuestStage &s = q.stages[k];
        std::string key = name + "_" + std::to_string(k);
        if (s.objective && s.objective != kEmpty)
            if (uint64_t h = line("msg_questlist_purpose_" + key, text(g, from, from.stages[k].objective))) put64(b, s.at_objective, h);
        if (s.outline && s.outline != kEmpty)
            if (uint64_t h = line("msg_questlist_outline_" + key, text(g, from, from.stages[k].outline))) put64(b, s.at_outline, h);
    }
    if (!q.stages.empty()) {  // (it opens at once: its first stage's condition the story phase >= 0, else always)
        EvCond &o = q.stages[0].opens;
        if (o.work == "WPHA_STORY" && o.at_from) fb::set_string(b, o.at_from, "0"), put64(b, o.at_value, 0x34f605c97c571896ull);  // (>=)
        else put64(b, o.at_kind, 0x344570c1301a7584ull), put64(b, o.at_value, kEmpty);  // (force)
    }
    event_data().note_name(name);
    parse(g, f);
    for (size_t i = 0; i < quests_.size(); i++) if (quests_[i].name == name) return (int)i;
    return (int)quests_.size() - 1;
}

std::vector<const EvTrigger *> QuestData::triggers(Game &g, const Quest &q) {
    std::string err;
    EventData &ed = event_data();
    ed.load(g, err);
    static const uint64_t moves[] = {0xacdcfb9b749a3d26ull, 0x1f9c392cefbb1b58ull, 0x8f4ecba903be3cd2ull, 0x7f22b0cafa5dfd63ull};
    std::vector<const EvTrigger *> out;
    for (const EvTrigger &t : ed.triggers()) {
        bool hit = false;
        for (const EvAction &a : t.actions)
            for (uint64_t m : moves) hit |= a.kind == m && !a.args.empty() && a.args[0] == q.name;
        for (const EvCond &c : t.conds) hit |= c.kind == 0x2041c674206fe0a7ull && c.work == q.name;
        if (hit) out.push_back(&t);
    }
    return out;
}

bool QuestData::save(Game &g, std::string &err) {
    for (int f = 0; f < 2; f++) {
        if (!dirty_[f]) continue;
        int fi = g.find(quest_hash(kFiles[f]));
        if (fi < 0 || !g.write_mod(g.files()[fi], bytes_[f], err)) { if (err.empty()) err = std::string("no ") + kFiles[f]; return false; }
        dirty_[f] = false;
    }
    return true;
}

bool QuestData::remove(Game &g, const Quest &q, std::string &err) {
    int f = file_index(q);
    if (!fb::remove_entry(bytes_[f], 0, q.entry, err)) return false;
    dirty_[f] = true;
    parse(g, f);
    return true;
}

void QuestData::restore(Game &g, int f, const Bytes &b) {
    bytes_[f] = b, dirty_[f] = true;
    parse(g, f);
}

bool QuestData::put_line(Game &g, const std::string &path, const std::string &label, const std::string &text) {
    MsgFile *m = messages().get(g, path);
    if (!m) return false;
    int i = m->find(label);
    return i >= 0 ? messages().set(path, (size_t)i, text) : messages().add_line(g, path, label, text);
}

int QuestData::find(const std::string &name) const {
    for (size_t i = 0; i < quests_.size(); i++) if (quests_[i].name == name) return (int)i;
    return -1;
}

fb::Table QuestData::entry_table(const Quest &q) const {
    const Bytes &b = bytes_[file_index(q)];
    return fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0).table(q.entry);
}

bool QuestData::set_rows(Game &g, const std::string &name, const std::vector<uint32_t> &values, std::string &err) {
    int k = find(name);
    if (k < 0) { err = "no request " + name; return false; }
    if (values.empty()) { err = "no rows"; return false; }
    int f = file_index(quests_[(size_t)k]);
    // each list: the copies of its template row added, then its old rows after row 0 taken out
    fb::GrowShape act, cond, tab;
    act.deep[1].list = true, act.deep[1].strings = true;
    cond.strs = {2, 3, 4};
    struct L { int field, like; const fb::GrowShape *sh; };
    const L lists[] = {{6, 0, &act}, {7, 1, &cond}, {9, 0, &tab}, {10, 0, &cond}, {11, 1, &tab}, {12, 0, &tab}};
    for (const L &l : lists) {
        const Quest &q = quests_[(size_t)find(name)];
        fb::Vec v = entry_table(q).vec(l.field);
        if (!v || v.count <= (uint32_t)l.like) { err = "row list " + std::to_string(l.field) + " too short"; return false; }
        uint32_t had = v.count;
        Bytes out;
        std::vector<size_t> made;
        if (values.size() > 1 &&
            !fb::grow_at(bytes_[f], {fb::Step{0, (int)q.entry}}, l.field, std::vector<uint32_t>(values.size() - 1, (uint32_t)l.like), *l.sh, out, made, err))
            return false;
        if (values.size() > 1) bytes_[f] = std::move(out);
        for (uint32_t r = had - 1; r >= 1; r--)
            if (!fb::remove_at(bytes_[f], {fb::Step{0, (int)q.entry}}, l.field, r, err)) return false;
        parse(g, f);
    }
    // the values: a list of their own at the file's end (offsets point forward), the field pointed at it
    const Quest &q = quests_[(size_t)find(name)];
    fb::Table t = entry_table(q);
    uint16_t fo = t.field_off(8);
    if (!fo) { err = "no values list"; return false; }
    Bytes &b = bytes_[f];
    size_t slot = t.pos + fo;
    while (b.size() % 4) b.push_back(0);
    size_t at = b.size();
    uint32_t n = (uint32_t)values.size(), rel = (uint32_t)(at - slot);
    b.resize(at + 4 + 4 * n);
    std::memcpy(b.data() + at, &n, 4);
    std::memcpy(b.data() + at + 4, values.data(), 4 * n);
    std::memcpy(b.data() + slot, &rel, 4);
    dirty_[f] = true;
    parse(g, f);
    return true;
}

bool QuestData::set_row_label(Quest &q, size_t row, bool outline, uint64_t h) {
    fb::Vec v = entry_table(q).vec(outline ? 9 : 11);
    if (!v || row >= v.count) return false;
    fb::Table x = v.table((uint32_t)row);
    uint16_t fo = x.field_off(0);
    if (!fo) return false;
    Bytes &b = bytes_[file_index(q)];
    put64(b, x.pos + fo, h);
    if (row < q.stages.size()) (outline ? q.stages[row].outline : q.stages[row].objective) = h;
    dirty_[file_index(q)] = true;
    return true;
}

bool QuestData::set_reward(Quest &q, size_t row, uint64_t kind, const std::vector<std::string> &args) {
    fb::Vec v = entry_table(q).vec(6);
    if (!v || row >= v.count) return false;
    fb::Table x = v.table((uint32_t)row);
    fb::Vec a = x.vec(1);
    uint16_t fo = x.field_off(0);
    if (!fo || !a || args.size() > a.count) return false;
    Bytes &b = bytes_[file_index(q)];
    put64(b, x.pos + fo, kind);
    size_t list = a.pos;  // (its strings' slots; the count just before)
    for (size_t i = 0; i < args.size(); i++) if (!fb::set_string(b, list + 4 * i, args[i])) return false;
    uint32_t n = (uint32_t)std::max<size_t>(1, args.size());
    if (args.empty()) fb::set_string(b, list, "");
    std::memcpy(b.data() + list - 4, &n, 4);
    dirty_[file_index(q)] = true;
    return true;
}

QuestData &quest_data() {
    static QuestData d;
    return d;
}

}  // namespace ls
