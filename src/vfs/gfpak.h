// GFPAK ("GFLXPACK"), Legends: Arceus's archives (bin/archive/**.gfpak): files named by FNV-1a 64 hashes of their
// full paths, grouped in folders, each compressed on its own (none, zlib, LZ4 or Oodle).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "codec.h"

namespace ls {

struct GfpakEntry {
    uint64_t path_hash = 0, name_hash = 0, folder_hash = 0;
    Codec codec = Codec::None;
    uint32_t size = 0, packed = 0;
    uint64_t offset = 0;
};

class Gfpak {
public:
    bool open(const std::string &path, std::string &err);  // reads only its tables; entries are read on demand
    const std::vector<GfpakEntry> &entries() const { return entries_; }
    bool read(size_t i, Bytes &out, std::string &err) const;
    // pack (a whole .gfpak's bytes) with entry i replaced by data: LZ4-compressed and appended, only its record changed
    static bool replace_entry(Bytes &pack, size_t i, const Bytes &data, std::string &err);
    // pack with new entries (path hash, file name hash, data) put in the folder an existing entry (sibling: its path hash)
    // is in: the tables rebuilt in the game's order (header, folder offsets, path hashes, folders, file table, data), the
    // data shifted after them, the new entries LZ4-compressed at the end
    struct NewEntry { uint64_t path_hash, name_hash; Bytes data; uint64_t folder = 0; };  // (folder: its folder's hash - 0: the sibling's; a
    // folder the pack lacks is added)
    static bool add_entries(Bytes &pack, uint64_t sibling, const std::vector<NewEntry> &add, std::string &err);
    // a new pack of one folder (folder: FNV-1a 64 of its path with the trailing '/') holding these files, LZ4 each;
    // header and record flags as in `like` (a pack of the game's of the same kind)
    static bool build(const Bytes &like, uint64_t folder, const std::vector<NewEntry> &files, Bytes &out, std::string &err);

private:
    std::string path_;
    std::vector<GfpakEntry> entries_;
};

}  // namespace ls
