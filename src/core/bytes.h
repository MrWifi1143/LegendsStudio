// Byte buffers and little-endian reads with bounds checks (game files are untrusted input: a bad offset reads 0).
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ls {

using Bytes = std::vector<uint8_t>;

bool read_file(const std::string &path, Bytes &out, uint64_t offset = 0, uint64_t size = ~0ull);
bool write_file(const std::string &path, const uint8_t *data, size_t size);  // (creates the parent folders)
uint64_t file_size(const std::string &path);  // ~0 when missing

// A RomFS image (the recomps' extracted/romfs.bin, as their setup writes it from the user's dump) read as a folder:
// once mounted, read_file / file_size of "<image>/<path inside>" read that file out of the image.
bool romfs_image_mount(const std::string &image, std::string &err);  // (parsed once; again: true at once)
bool romfs_image_probe(const std::string &file);                      // a RomFS image's header?
std::vector<std::string> romfs_image_files(const std::string &image); // every file's path inside, '/'-separated
bool romfs_image_has_dir(const std::string &image, const std::string &dir);  // ("bin", "arc"...)

template <class T> inline T rd(const uint8_t *p, size_t n, size_t off) {
    T v{};
    if (off <= n && sizeof(T) <= n - off) std::memcpy(&v, p + off, sizeof(T));
    return v;
}

// FNV-1a 64: the hash the Trinity file system and GFPAK use for paths and names
inline uint64_t fnv1a64(const char *s, size_t n) {
    uint64_t h = 0xCBF29CE484222645ull;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 0x100000001B3ull;
    return h;
}
inline uint64_t fnv1a64(const std::string &s) { return fnv1a64(s.data(), s.size()); }

std::string hex64(uint64_t v);

}  // namespace ls
