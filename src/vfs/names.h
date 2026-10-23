// File names for path hashes. The archives store only FNV-1a 64 hashes of paths, so names come from:
//  - hash lists the user loads (one path per line, or "<hex hash> <path>"; community lists work as they are)
//  - paths found inside the game's own files (models name their meshes and textures, scenes their templates...):
//    discover() hashes every path-like string and keeps the ones the game has
//  - Arceus's loose files (their real paths)
// What it learnt is saved next to the editor's settings, so a scan is done once.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

#include "../core/bytes.h"

namespace ls {

class Names {
public:
    void add(const std::string &path);
    const std::string *find(uint64_t hash) const {
        auto it = map_.find(hash);
        return it == map_.end() ? nullptr : &it->second;
    }
    size_t size() const { return map_.size(); }
    const auto &all() const { return map_; }  // hash -> path
    // strings in data that look like RomFS paths ("dir/name.ext"), added when known(hash) says the game has them
    size_t discover(const uint8_t *data, size_t n, const std::function<bool(uint64_t)> &known);
    // every known path with other extensions the game uses (a table's .bfbs schema, a model's mesh / skeleton...),
    // kept when known(hash) says they exist; repeats until nothing new turns up
    size_t expand(const std::function<bool(uint64_t)> &known);
    size_t load_list(const std::string &file);
    bool save(const std::string &file) const;

private:
    std::unordered_map<uint64_t, std::string> map_;
};

}  // namespace ls
