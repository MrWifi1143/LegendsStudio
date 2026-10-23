#include "bytes.h"

#include <cstdio>
#include <filesystem>

#ifdef _WIN32
#define fseeko _fseeki64  // (64-bit offsets: Z-A's data.trpfs is 4.7 GB)
#define ftello _ftelli64

#endif

namespace ls {

bool read_file(const std::string &path, Bytes &out, uint64_t offset, uint64_t size) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    if (size == ~0ull) {
        std::fseek(f, 0, SEEK_END);
        long long end = (long long)ftello(f);
        size = end > (long long)offset ? (uint64_t)end - offset : 0;
    }
    out.resize(size);
    bool ok = fseeko(f, (long long)offset, SEEK_SET) == 0 && std::fread(out.data(), 1, size, f) == size;
    std::fclose(f);
    if (!ok) out.clear();
    return ok;
}

bool write_file(const std::string &path, const uint8_t *data, size_t size) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::string tmp = path + ".tmp";
    FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(data, 1, size, f) == size;
    ok &= std::fclose(f) == 0;
    if (ok) std::filesystem::rename(tmp, path, ec), ok = !ec;
    if (!ok) std::filesystem::remove(tmp, ec);
    return ok;
}

uint64_t file_size(const std::string &path) {
    std::error_code ec;
    uint64_t n = std::filesystem::file_size(path, ec);
    return ec ? ~0ull : n;
}

std::string hex64(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

}  // namespace ls
