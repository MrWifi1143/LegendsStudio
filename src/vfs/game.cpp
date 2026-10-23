#include "game.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace ls {

const char *game_title(GameKind k) {
    switch (k) {
    case GameKind::Arceus: return "Pokemon Legends: Arceus";
    case GameKind::ZA: return "Pokemon Legends: Z-A";
    default: return "(no game)";
    }
}

bool Game::open(const std::string &romfs, std::string &err) {
    romfs_ = romfs;  // (a Game opens once: the app makes a new one per game)
    std::error_code ec;
    if (fs::exists(romfs + "/arc/data.trpfd", ec)) {
        if (!trinity_.open(romfs, err)) return false;
        kind_ = GameKind::ZA;
        files_.reserve(trinity_.files().size());
        for (const TrinityEntryInfo &e : trinity_.files()) files_.push_back(FileRef{e.hash, "", -1, 0, e.pack, false});
        refresh_names();
        return true;
    }
    if (fs::exists(romfs + "/bin", ec)) return open_pla(err);
    err = "not a Legends RomFS (no arc/data.trpfd, no bin/): " + romfs;
    return false;
}

bool Game::open_pla(std::string &err) {
    kind_ = GameKind::Arceus;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(romfs_, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string rel = fs::relative(it->path(), romfs_, ec).generic_string();
        names_.add(rel);
        files_.push_back(FileRef{fnv1a64(rel), rel, -1, 0, 0, false});
        if (it->path().extension() == ".gfpak") {
            auto c = std::make_unique<Container>();
            c->path = rel;
            std::string e2;
            if (!c->pak.open(it->path().string(), e2)) continue;  // (listed as a file anyway)
            int ci = (int)containers_.size();
            for (uint32_t i = 0; i < c->pak.entries().size(); i++) files_.push_back(FileRef{c->pak.entries()[i].path_hash, "", ci, i, 0, false});
            containers_.push_back(std::move(c));
        }
    }
    if (files_.empty()) { err = "no files under " + romfs_; return false; }
    refresh_names();
    return true;
}

void Game::refresh_names() {
    if (hashes_.size() != files_.size()) {
        hashes_.clear();
        index_.clear();
        for (size_t i = 0; i < files_.size(); i++) hashes_.insert(files_[i].hash), index_.emplace(files_[i].hash, (int)i);
    }
    for (FileRef &f : files_)
        if (f.path.empty())
            if (const std::string *n = names_.find(f.hash)) f.path = *n;
    if (!mod_.empty()) {
        std::error_code ec;
        for (FileRef &f : files_) f.modded = !f.path.empty() && fs::exists(mod_ + "/" + f.path, ec);
    }
}

void Game::set_mod(const std::string &mod_romfs) {
    mod_ = mod_romfs;
    for (FileRef &f : files_) f.modded = false;
    refresh_names();
}

std::vector<int> Game::read_order() const {
    std::vector<int> o(files_.size());
    for (size_t i = 0; i < o.size(); i++) o[i] = (int)i;
    std::stable_sort(o.begin(), o.end(), [&](int a, int b) {
        const FileRef &x = files_[a], &y = files_[b];
        return x.container != y.container ? x.container < y.container : x.pack < y.pack;
    });
    return o;
}

std::string Game::display_name(const FileRef &f) const {
    std::string n = f.path.empty() ? "#" + hex64(f.hash) : f.path;
    if (f.container >= 0) n = containers_[f.container]->path + " : " + n;
    return n;
}

bool Game::read(const FileRef &f, Bytes &out, std::string &err) {
    if (!mod_.empty() && !f.path.empty() && read_file(mod_ + "/" + f.path, out)) return true;  // the mod's copy first
    if (f.container >= 0) return containers_[f.container]->pak.read(f.index, out, err);
    if (kind_ == GameKind::ZA) return trinity_.read(f.hash, out, err);
    if (!read_file(romfs_ + "/" + f.path, out)) { err = "can't read " + f.path; return false; }
    return true;
}

bool Game::write_mod(const FileRef &f, const Bytes &data, std::string &err) {
    if (mod_.empty()) { err = "no mod is open (File > New mod)"; return false; }
    if (f.path.empty()) { err = "this file has no known name yet: a mod file needs its path"; return false; }
    if (f.container >= 0) { err = "files inside a .gfpak are saved by writing the whole pack (not yet)"; return false; }
    if (!write_file(mod_ + "/" + f.path, data.data(), data.size())) { err = "can't write into " + mod_; return false; }
    if (kind_ == GameKind::ZA) return update_mod_trpfd(err);
    return true;
}

bool Game::update_mod_trpfd(std::string &err) {
    std::unordered_set<uint64_t> in_mod;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(mod_, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string rel = fs::relative(it->path(), mod_, ec).generic_string();
        if (rel != "arc/data.trpfd" && trinity_.has(fnv1a64(rel))) in_mod.insert(fnv1a64(rel));
    }
    std::string fd = mod_ + "/arc/data.trpfd", bp = mod_ + "/arc/data.trpfs.bpatch";
    if (in_mod.empty()) { fs::remove(fd, ec); fs::remove(bp, ec); return true; }
    Bytes out;
    if (!trinity_.trpfd_without(in_mod, out, err)) return false;
    if (!write_file(fd, out.data(), out.size())) { err = "can't write " + fd; return false; }
    // the recomp's byte patches: each file's entry in its pack renamed ("LSBP", 1, count, {u64 offset, u32 8, u64 hash})
    std::vector<std::pair<uint64_t, uint64_t>> ren;
    if (!trinity_.pack_renames(in_mod, ren, err)) return false;
    Bytes b(12);
    std::memcpy(b.data(), "LSBP", 4);
    uint32_t ver = 1, cnt = (uint32_t)ren.size(), sz = 8;
    std::memcpy(b.data() + 4, &ver, 4);
    std::memcpy(b.data() + 8, &cnt, 4);
    for (auto &r : ren) {
        size_t at = b.size();
        b.resize(at + 20);
        std::memcpy(b.data() + at, &r.first, 8);
        std::memcpy(b.data() + at + 8, &sz, 4);
        std::memcpy(b.data() + at + 12, &r.second, 8);
    }
    if (!write_file(bp, b.data(), b.size())) { err = "can't write " + bp; return false; }
    return true;
}

}  // namespace ls
