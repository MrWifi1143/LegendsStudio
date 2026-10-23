#include "scene.h"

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

}  // namespace ls
