#include "nso.h"

#include <lz4.h>

#include <algorithm>

namespace ls {

// "NSO0", u32 version, u32 reserved, u32 flags (bits 0-2: text / ro / data compressed); segment headers at 0x10, 0x20,
// 0x30 {u32 file offset, u32 memory offset, u32 size, u32 ...}; compressed sizes at 0x60 (u32 x 3)
bool nso_image(const std::string &path, Bytes &image, std::string &err) {
    Bytes f;
    if (!read_file(path, f) || f.size() < 0x100 || std::memcmp(f.data(), "NSO0", 4)) { err = "not an NSO: " + path; return false; }
    const uint8_t *p = f.data();
    size_t n = f.size();
    uint32_t flags = rd<uint32_t>(p, n, 0xC), end = 0;
    for (int s = 0; s < 3; s++) end = std::max(end, rd<uint32_t>(p, n, 0x10 + 0x10 * s + 4) + rd<uint32_t>(p, n, 0x10 + 0x10 * s + 8));
    if (end > (512u << 20)) { err = "NSO: implausible size"; return false; }
    image.assign(end, 0);
    for (int s = 0; s < 3; s++) {
        uint32_t fo = rd<uint32_t>(p, n, 0x10 + 0x10 * s), mo = rd<uint32_t>(p, n, 0x14 + 0x10 * s), sz = rd<uint32_t>(p, n, 0x18 + 0x10 * s);
        uint32_t csz = rd<uint32_t>(p, n, 0x60 + 4 * s);
        bool comp = (flags >> s) & 1;
        uint32_t in = comp ? csz : sz;
        if ((uint64_t)fo + in > n || (uint64_t)mo + sz > end) { err = "NSO: segment outside the file"; return false; }
        if (comp) {
            if (LZ4_decompress_safe((const char *)p + fo, (char *)image.data() + mo, (int)csz, (int)sz) != (int)sz) {
                err = "NSO: LZ4 error";
                return false;
            }
        } else std::memcpy(image.data() + mo, p + fo, sz);
    }
    return true;
}

}  // namespace ls
