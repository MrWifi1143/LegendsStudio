#include "bytes.h"

#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

#ifdef _WIN32
#define fseeko _fseeki64  // (64-bit offsets: Z-A's data.trpfs is 4.7 GB)
#define ftello _ftelli64

#endif

namespace ls {

namespace {

// ---- RomFS images: header {u64 size 0x50, dir hash off/size, dir table off/size, file hash off/size, file table
// off/size, data off}; dir entry {u32 parent, sibling, first child dir, first file, hash next, name len, name}; file
// entry {u32 parent, sibling, u64 data off, u64 size, u32 hash next, name len, name} (4-byte aligned)
struct RomfsImage {
    std::unordered_map<std::string, std::pair<uint64_t, uint64_t>> files;  // path -> {absolute offset, size}
    std::vector<std::string> order;
    std::set<std::string> dirs;
};
std::mutex g_img_lock;
std::map<std::string, std::unique_ptr<RomfsImage>> g_imgs;  // (by the image's path as given)

std::string norm(std::string p) {
    for (char &c : p) if (c == '\\') c = '/';
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

// the mounted image path starts with and the rest ("" for none)
const RomfsImage *image_of(const std::string &path, std::string &rel) {
    if (g_imgs.empty()) return nullptr;
    std::string p = norm(path);
    std::lock_guard<std::mutex> g(g_img_lock);
    for (auto &kv : g_imgs)
        if (p.size() > kv.first.size() + 1 && p.compare(0, kv.first.size(), kv.first) == 0 && p[kv.first.size()] == '/') {
            rel = p.substr(kv.first.size() + 1);
            return kv.second.get();
        }
    return nullptr;
}

bool raw_read(const std::string &path, Bytes &out, uint64_t offset, uint64_t size) {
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

}  // namespace

bool romfs_image_probe(const std::string &file) {
    Bytes h;
    if (!raw_read(file, h, 0, 0x50)) return false;
    uint64_t total = 0;
    {
        std::error_code ec;
        total = std::filesystem::file_size(file, ec);
        if (ec) return false;
    }
    if (rd<uint64_t>(h.data(), h.size(), 0) != 0x50) return false;
    for (int i = 1; i < 10; i++)
        if (rd<uint64_t>(h.data(), h.size(), (size_t)i * 8) > total) return false;
    return true;
}

bool romfs_image_mount(const std::string &image_in, std::string &err) {
    std::string image = norm(image_in);
    {
        std::lock_guard<std::mutex> g(g_img_lock);
        if (g_imgs.count(image)) return true;
    }
    if (!romfs_image_probe(image)) { err = image + ": not a RomFS image"; return false; }
    Bytes h;
    raw_read(image, h, 0, 0x50);
    auto q = [&](int i) { return rd<uint64_t>(h.data(), h.size(), (size_t)i * 8); };
    uint64_t dir_off = q(3), dir_n = q(4), file_off = q(7), file_n = q(8), data = q(9);
    Bytes dt, ft;
    if (dir_n > (64u << 20) || file_n > (256u << 20) || !raw_read(image, dt, dir_off, dir_n) || !raw_read(image, ft, file_off, file_n)) {
        err = image + ": can't read its tables";
        return false;
    }
    auto img = std::make_unique<RomfsImage>();
    // a walk from the root directory (entry 0): its directories depth-first, each one's files
    std::vector<std::pair<uint32_t, std::string>> todo{{0u, std::string()}};
    size_t guard = 0;
    while (!todo.empty() && guard++ < 4000000) {
        auto [d, prefix] = todo.back();
        todo.pop_back();
        if ((uint64_t)d + 24 > dt.size()) continue;
        const uint8_t *p = dt.data();
        size_t n = dt.size();
        if (!prefix.empty()) img->dirs.insert(prefix.substr(0, prefix.size() - 1));
        for (uint32_t c = rd<uint32_t>(p, n, d + 8), k = 0; c != 0xFFFFFFFFu && (uint64_t)c + 24 <= n && k < 1000000; c = rd<uint32_t>(p, n, c + 4), k++) {
            uint32_t nl = rd<uint32_t>(p, n, c + 20);
            if ((uint64_t)c + 24 + nl > n) break;
            todo.push_back({c, prefix + std::string((const char *)p + c + 24, nl) + "/"});
        }
        const uint8_t *fp = ft.data();
        size_t fn = ft.size();
        for (uint32_t f = rd<uint32_t>(p, n, d + 12), k = 0; f != 0xFFFFFFFFu && (uint64_t)f + 32 <= fn && k < 4000000; f = rd<uint32_t>(fp, fn, f + 4), k++) {
            uint32_t nl = rd<uint32_t>(fp, fn, f + 28);
            if ((uint64_t)f + 32 + nl > fn) break;
            std::string path = prefix + std::string((const char *)fp + f + 32, nl);
            img->files[path] = {data + rd<uint64_t>(fp, fn, f + 8), rd<uint64_t>(fp, fn, f + 16)};
            img->order.push_back(path);
        }
    }
    if (img->files.empty()) { err = image + ": no files in the image"; return false; }
    std::lock_guard<std::mutex> g(g_img_lock);
    g_imgs.emplace(image, std::move(img));
    return true;
}

std::vector<std::string> romfs_image_files(const std::string &image) {
    std::lock_guard<std::mutex> g(g_img_lock);
    auto it = g_imgs.find(norm(image));
    return it == g_imgs.end() ? std::vector<std::string>() : it->second->order;
}

bool romfs_image_has_dir(const std::string &image, const std::string &dir) {
    std::lock_guard<std::mutex> g(g_img_lock);
    auto it = g_imgs.find(norm(image));
    return it != g_imgs.end() && it->second->dirs.count(dir) != 0;
}

bool read_file(const std::string &path, Bytes &out, uint64_t offset, uint64_t size) {
    std::string rel;
    if (const RomfsImage *img = image_of(path, rel)) {
        auto it = img->files.find(rel);
        if (it == img->files.end() || offset > it->second.second) return false;
        uint64_t left = it->second.second - offset;
        if (size == ~0ull) size = left;
        if (size > left) return false;
        std::string ip = norm(path).substr(0, norm(path).size() - rel.size() - 1);
        if (size == 0) { out.clear(); return true; }
        return raw_read(ip, out, it->second.first + offset, size);
    }
    return raw_read(path, out, offset, size);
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
    std::string rel;
    if (const RomfsImage *img = image_of(path, rel)) {
        auto it = img->files.find(rel);
        return it == img->files.end() ? ~0ull : it->second.second;
    }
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
