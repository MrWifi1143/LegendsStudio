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

}  // namespace ls
