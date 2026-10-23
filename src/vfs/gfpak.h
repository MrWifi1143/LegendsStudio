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

private:
    std::string path_;
    std::vector<GfpakEntry> entries_;
};

}  // namespace ls
