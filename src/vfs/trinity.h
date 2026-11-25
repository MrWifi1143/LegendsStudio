// Z-A's (and Scarlet / Violet's) Trinity file system: romfs/arc/data.trpfd (every file's path hash -> the pack holding
// it), data.trpfs ("ONEPACK": the packs, found by the hash of their names) and the TRPAK packs (sorted file hashes,
// each entry compressed on its own). Read-only: mods are written as loose files (vfs/game.h).
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../core/bytes.h"
#include "codec.h"

namespace ls {

struct TrinityEntryInfo {
    uint64_t hash;
    uint32_t pack;  // index into packs()
};

class TrinityFs {
public:
    bool open(const std::string &romfs, std::string &err);
    const std::vector<TrinityEntryInfo> &files() const { return files_; }
    const std::vector<std::string> &packs() const { return pack_names_; }
    uint64_t pack_offset(uint32_t i) const { return i < packs_.size() ? packs_[i].offset : 0; }  // (in data.trpfs)
    uint64_t pack_size(uint32_t i) const { return i < packs_.size() ? packs_[i].size : 0; }
    bool has(uint64_t hash) const { return index_.count(hash) != 0; }
    // the file's bytes, decompressed; false with err when it can't be read (Oodle without a decoder, damage)
    bool read(uint64_t hash, Bytes &out, std::string &err, Codec *codec = nullptr);
    // what a file's entry says without decompressing it
    bool stat(uint64_t hash, uint64_t &size, Codec &codec, std::string &err);

    // romfs/arc/data.trpfd without the given files: the game then loads them as loose files (romfs/<path>), the way
    // Trinity mods work. Built from the game's own trpfd; elements are removed in place (offsets re-based).
    bool trpfd_without(const std::unordered_set<uint64_t> &remove, Bytes &out, std::string &err) const;
    // ... but Z-A loads whole packs, and a file found in a loaded pack is never looked up there: each one's entry in
    // its pack gets an unused hash instead (one that keeps the pack's hashes sorted). Returns {offset in
    // data.trpfs, new hash} pairs for the recomp's byte patches (romfs/arc/data.trpfs.bpatch)
    bool pack_renames(const std::unordered_set<uint64_t> &files, std::vector<std::pair<uint64_t, uint64_t>> &out, std::string &err);
    // (research) the packs holding a copy of the file: the trpfd's first
    std::vector<uint32_t> packs_with(uint64_t hash, std::string &err);

private:
    std::string romfs_;
    struct Pack {
        uint64_t offset = 0, size = 0;
        Bytes data;  // (loaded on first use; the most recent few are kept)
        uint64_t used = 0;
    };
    bool load_pack(uint32_t i, std::string &err);
    bool entry(uint32_t pack, uint64_t hash, const uint8_t *&data, size_t &n, uint64_t &size, Codec &codec, std::string &err);
    std::string trpfs_;
    std::vector<TrinityEntryInfo> files_;
    std::unordered_map<uint64_t, uint32_t> index_;  // hash -> files_ index
    std::vector<std::string> pack_names_;
    std::vector<Pack> packs_;
    // every pack's sorted hash vector (where it is in data.trpfs, its hashes): read once, for pack_renames - a file
    // can sit in several packs (a model's trmmt in its own pack and in the outfit's), and each copy must be renamed
    struct PackHashes { uint64_t at = 0; std::vector<uint64_t> hashes; };
    std::vector<PackHashes> pack_hashes_;
    bool read_pack_hashes(std::string &err);
    uint64_t clock_ = 0, cached_bytes_ = 0;
    std::mutex lock_;
};

}  // namespace ls
