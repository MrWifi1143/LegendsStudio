#include "scene.h"

#include <cstring>

#include "../fb/builder.h"
#include "../fb/flatbuf.h"

namespace ls {

// root {0 name, ..., 4 entries: [Entry]}; Entry {0 type name, 1 data: [ubyte] (a FlatBuffer), 2 children: [Entry], 3 id}
static void read_entries(const fb::Vec &v, size_t base, std::vector<SceneEntry> &out, int depth) {
    if (!v || depth > 64) return;
    for (uint32_t i = 0; i < v.count; i++) {
        fb::Table t = v.table(i);
        if (!t.ok) continue;
        SceneEntry e;
        e.type = t.string(0);
        fb::Vec d = t.vec(1);
        if (d && d.bytes_ok()) e.data = base + d.pos, e.size = d.count;
        e.id = t.scalar<uint64_t>(3);
        read_entries(t.vec(2), base, e.kids, depth + 1);
        out.push_back(std::move(e));
    }
}

bool Scene::parse(const Bytes &file, std::string &err) {
    fb::Table root = fb::Table::root(fb::Buf{file.data(), file.size()});
    if (!root.ok) { err = "not a FlatBuffer"; return false; }
    name = root.string(0);
    read_entries(root.vec(4), 0, entries, 0);
    if (entries.empty()) { err = "no scene entries"; return false; }
    return true;
}

static void read_nodes(const fb::Vec &v, std::vector<SceneNode> &out, int depth, bool &ok) {
    if (!v) return;
    if (depth > 64) { ok = false; return; }
    for (uint32_t i = 0; i < v.count; i++) {
        fb::Table t = v.table(i);
        if (!t.ok) { ok = false; return; }
        SceneNode n;
        if ((n.has_type = t.has(0))) n.type = t.string(0);
        if ((n.has_data = t.has(1))) {
            fb::Vec d = t.vec(1);
            if (!d.bytes_ok()) { ok = false; return; }
            n.data.assign(d.bytes(), d.bytes() + d.count);
        }
        if ((n.has_kids = t.has(2))) read_nodes(t.vec(2), n.kids, depth + 1, ok);
        if ((n.has_id = t.has(3))) n.id = t.scalar<uint64_t>(3);
        if (t.nfields() > 4) for (int f = 4; f < t.nfields(); f++) ok &= !t.has(f);  // (a field this doesn't know: not rewritten)
        out.push_back(std::move(n));
    }
}

bool SceneTree::read(const Bytes &file, std::string &err) {
    *this = SceneTree();
    fb::Table r = fb::Table::root(fb::Buf{file.data(), file.size()});
    if (!r.ok) { err = "not a FlatBuffer"; return false; }
    for (int f = 0; f < r.nfields(); f++)
        if (r.has(f) && (f == 2 || f == 3 || f > 6)) { err = "a scene field this editor doesn't know (" + std::to_string(f) + ")"; return false; }
    if ((has_name = r.has(0))) name = r.string(0);
    if ((has_label = r.has(1))) label = r.string(1);
    if ((has_refs = r.has(5))) {
        fb::Vec v = r.vec(5);
        for (uint32_t i = 0; v && i < v.count; i++) refs.emplace_back(v.string(i));
    }
    if ((has_flag = r.has(6))) flag = r.scalar<uint8_t>(6);
    bool ok = true;
    if ((has_entries = r.has(4))) read_nodes(r.vec(4), entries, 0, ok);
    if (!ok) { err = "the scene's entries don't read"; return false; }
    return true;
}

static fb::NodeP write_node(const SceneNode &n) {
    fb::NodeP w = fb::node();
    if (n.has_type) w->string(0, n.type);
    if (n.has_data) w->bytes(1, n.data.data(), n.data.size(), 16);
    if (n.has_kids) {
        std::vector<fb::NodeP> ks;
        for (const SceneNode &k : n.kids) ks.push_back(write_node(k));
        w->tables(2, std::move(ks));
    }
    if (n.has_id) w->u64(3, n.id);
    return w;
}

Bytes SceneTree::write() const {
    fb::NodeP r = fb::node();
    if (has_name) r->string(0, name);
    if (has_label) r->string(1, label);
    if (has_entries) {
        std::vector<fb::NodeP> es;
        for (const SceneNode &e : entries) es.push_back(write_node(e));
        r->tables(4, std::move(es));
    }
    if (has_refs) r->strings(5, refs);
    if (has_flag) r->u8(6, flag);
    return fb::build(*r);
}

SceneNode *SceneTree::at(const std::vector<uint32_t> &path, std::vector<SceneNode> **in, size_t *index) {
    std::vector<SceneNode> *v = &entries;
    SceneNode *n = nullptr;
    for (size_t i = 0; i < path.size(); i++) {
        if (i) v = &n->kids;
        if (path[i] >= v->size()) return nullptr;
        n = &(*v)[path[i]];
        if (in) *in = v;
        if (index) *index = path[i];
    }
    return n;
}

bool nested_set_string(Bytes &d, int field, const std::string &s) {
    fb::Table t = fb::Table::root(fb::Buf{d.data(), d.size()});
    uint16_t fo = t.field_off(field);
    if (!fo) return false;
    size_t slot = t.pos + fo;
    while (d.size() % 4) d.push_back(0);
    size_t at = d.size();
    uint32_t len = (uint32_t)s.size(), rel = (uint32_t)(at - slot);
    d.resize(at + 4 + len + 1, 0);
    std::memcpy(d.data() + at, &len, 4);
    std::memcpy(d.data() + at + 4, s.data(), len);
    while (d.size() % 4) d.push_back(0);
    std::memcpy(d.data() + slot, &rel, 4);
    return true;
}

bool nested_set_string_at(Bytes &d, const std::vector<int> &fields, const std::string &s) {
    if (fields.empty()) return false;
    fb::Table t = fb::Table::root(fb::Buf{d.data(), d.size()});
    for (size_t i = 0; i + 1 < fields.size() && t.ok; i++) t = t.table(fields[i]);
    uint16_t fo = t.ok ? t.field_off(fields.back()) : 0;
    if (!fo) return false;
    size_t slot = t.pos + fo;
    while (d.size() % 4) d.push_back(0);
    size_t at = d.size();
    uint32_t len = (uint32_t)s.size(), rel = (uint32_t)(at - slot);
    d.resize(at + 4 + len + 1, 0);
    std::memcpy(d.data() + at, &len, 4);
    std::memcpy(d.data() + at + 4, s.data(), len);
    while (d.size() % 4) d.push_back(0);
    std::memcpy(d.data() + slot, &rel, 4);
    return true;
}

}  // namespace ls
