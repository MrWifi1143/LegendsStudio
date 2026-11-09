// Trinity scenes (.trscn, Z-A / Scarlet-Violet): a FlatBuffer {name, ..., entries} where every entry is {type name,
// the component's own FlatBuffer (nested, as bytes), child entries, id}. A level is a tree of trinity_SceneObject
// entries (name and placement) holding components: trinity_ModelComponent (a .trmdl), trinity_ModelInstancerComponent
// (a .trins: the model's placements), collision, scene points, property sheets, sub-scenes...
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct SceneEntry {
    std::string type;          // "trinity_SceneObject", ...
    size_t data = 0, size = 0; // the component's FlatBuffer: bytes [data, data + size) of the scene file
    uint64_t id = 0;
    std::vector<SceneEntry> kids;
};

struct Scene {
    std::string name;
    std::vector<SceneEntry> entries;
    bool parse(const Bytes &file, std::string &err);
};

// A scene as an editable tree (objects added, copied, removed), written again with the builder: root {0 name, 1 a
// label ("---- Default ----"), 4 entries, 5 [string] the scenes it refers to, 6 u8}; each entry's component buffer
// kept byte for byte (16-aligned, as a nested FlatBuffer wants).
struct SceneNode {
    std::string type;
    Bytes data;
    uint64_t id = 0;
    bool has_type = false, has_data = false, has_kids = false, has_id = false;
    std::vector<SceneNode> kids;
};

struct SceneTree {
    std::string name, label;
    std::vector<std::string> refs;
    uint8_t flag = 0;
    bool has_name = false, has_label = false, has_entries = false, has_refs = false, has_flag = false;
    std::vector<SceneNode> entries;
    bool read(const Bytes &file, std::string &err);
    Bytes write() const;
    // an entry by its index path (top level, then children); its vector and index there
    SceneNode *at(const std::vector<uint32_t> &path, std::vector<SceneNode> **in = nullptr, size_t *index = nullptr);
};

// a nested FlatBuffer (a component's data) with the string at field `field` of its root table changed (the new one
// appended at its end, the field pointed at it); false when the root has no such field
bool nested_set_string(Bytes &data, int field, const std::string &s);
// the same for a string in nested tables: fields {1, 1, 0} = root field 1 -> its field 1 -> field 0 (a collision
// component's .trcol path)
bool nested_set_string_at(Bytes &data, const std::vector<int> &fields, const std::string &s);


}  // namespace ls
