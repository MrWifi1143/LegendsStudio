#include "gfpak.h"

#include <algorithm>

namespace ls {

// Header 0x18: magic "GFLXPACK", u32 version, u32 relocated, i32 files, i32 folders; then i64 file table offset, i64 path
// hashes offset, i64 folder offsets[folders]. Path hashes: u64[files]. A folder: {u64 hash, i32 count, u32 pad} then
// count x {u64 name hash, i32 index, u32 pad}. File table: files x {u16 level, u16 compression, i32 size, i32 packed
// size, i32 pad, i64 offset}.
bool Gfpak::open(const std::string &path, std::string &err) {
    // the tables sit before the data: read a first chunk, then up to the furthest table found in it
    Bytes d;
    uint64_t total = file_size(path);
    if (total == ~0ull || !read_file(path, d, 0, std::min<uint64_t>(total, 1 << 20))) { err = "can't read " + path; return false; }
    const uint8_t *p = d.data();
    size_t n = d.size();
    if (n < 0x28 || std::memcmp(p, "GFLXPACK", 8)) { err = "not a GFPAK"; return false; }
    {
        int32_t nf = rd<int32_t>(p, n, 0x10), nd = rd<int32_t>(p, n, 0x14);
        uint64_t need = std::max<uint64_t>(rd<uint64_t>(p, n, 0x18) + (uint64_t)std::max(nf, 0) * 0x18,
                                           rd<uint64_t>(p, n, 0x20) + (uint64_t)std::max(nf, 0) * 8);
        need = std::max<uint64_t>(need, 0x28 + (uint64_t)std::max(nd, 0) * 8);
        for (int f = 0; f < nd && f < 100000; f++) {
            uint64_t fo = rd<uint64_t>(p, n, 0x28 + (size_t)f * 8);
            need = std::max<uint64_t>(need, fo + 0x10 + (uint64_t)std::max(rd<int32_t>(p, n, fo + 8), 0) * 0x10);
        }
        if (need > n && need <= total && need < (256ull << 20)) {
            if (!read_file(path, d, 0, need)) { err = "can't read " + path; return false; }
            p = d.data(), n = d.size();
        }
    }
    int32_t files = rd<int32_t>(p, n, 0x10), folders = rd<int32_t>(p, n, 0x14);
    uint64_t ftab = rd<uint64_t>(p, n, 0x18), hashes = rd<uint64_t>(p, n, 0x20);
    if (files < 0 || folders < 0 || files > 1000000 || ftab + (uint64_t)files * 0x18 > n || hashes + (uint64_t)files * 8 > n) {
        err = "GFPAK: bad header";
        return false;
    }
    entries_.assign((size_t)files, GfpakEntry{});
    for (int i = 0; i < files; i++) {
        GfpakEntry &e = entries_[i];
        size_t o = ftab + (size_t)i * 0x18;
        e.path_hash = rd<uint64_t>(p, n, hashes + (size_t)i * 8);
        e.codec = codec_gfpak(rd<uint16_t>(p, n, o + 2));
        e.size = rd<uint32_t>(p, n, o + 4);
        e.packed = rd<uint32_t>(p, n, o + 8);
        e.offset = rd<uint64_t>(p, n, o + 0x10);
    }
    for (int f = 0; f < folders; f++) {
        uint64_t fo = rd<uint64_t>(p, n, 0x28 + (size_t)f * 8);
        uint64_t fh = rd<uint64_t>(p, n, fo);
        int32_t cnt = rd<int32_t>(p, n, fo + 8);
        for (int k = 0; k < cnt && k < files; k++) {
            size_t eo = fo + 0x10 + (size_t)k * 0x10;
            int32_t idx = rd<int32_t>(p, n, eo + 8);
            if (idx >= 0 && idx < files) entries_[idx].name_hash = rd<uint64_t>(p, n, eo), entries_[idx].folder_hash = fh;
        }
    }
    for (GfpakEntry &e : entries_)
        if (e.offset > total || e.packed > total - e.offset) e.packed = 0, e.size = 0;  // (outside the file: unreadable)
    path_ = path;
    return true;
}

bool Gfpak::read(size_t i, Bytes &out, std::string &err) const {
    if (path_.empty() || i >= entries_.size()) { err = "no such entry"; return false; }
    const GfpakEntry &e = entries_[i];
    Bytes in;
    if (!read_file(path_, in, e.offset, e.packed)) { err = "GFPAK: read failed"; return false; }
    out.resize(e.size);
    return decompress(e.codec, in.data(), in.size(), out.data(), e.size, err);
}

}  // namespace ls
