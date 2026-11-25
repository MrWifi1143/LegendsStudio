#include "game.h"

#include "../formats/model.h"
#include "../formats/scene.h"
#include "../fb/flatbuf.h"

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

std::string resolve_romfs(const std::string &given) {
    std::error_code ec;
    std::string r = given;
    while (r.size() > 1 && (r.back() == '/' || r.back() == '\\')) r.pop_back();
    if (fs::is_regular_file(r, ec)) return r;  // (a romfs.bin picked itself)
    if (fs::exists(r + "/arc/data.trpfd", ec) || fs::is_directory(r + "/bin", ec)) return r;
    for (const char *sub : {"/romfs", "/extracted/romfs"})  // (the recomp's folder or its extracted/ picked)
        if (fs::exists(r + sub + "/arc/data.trpfd", ec) || fs::is_directory(r + sub + "/bin", ec)) return r + sub;
    for (const char *img : {"/romfs.bin", "/extracted/romfs.bin"})
        if (fs::is_regular_file(r + img, ec)) return r + img;
    return r;
}

bool Game::open(const std::string &romfs_given, std::string &err) {
    std::string romfs = resolve_romfs(romfs_given);
    romfs_ = romfs;  // (a Game opens once: the app makes a new one per game)
    std::error_code ec;
    if (fs::is_regular_file(romfs, ec)) {  // a RomFS image (the recomps' extracted/romfs.bin): read in place
        if (!romfs_image_mount(romfs, err)) return false;
        image_ = true;
        if (file_size(romfs + "/arc/data.trpfd") != ~0ull) {
            if (!trinity_.open(romfs, err)) return false;
            kind_ = GameKind::ZA;
            files_.reserve(trinity_.files().size());
            for (const TrinityEntryInfo &e : trinity_.files()) files_.push_back(FileRef{e.hash, "", -1, 0, e.pack, false});
            refresh_names();
            return true;
        }
        if (romfs_image_has_dir(romfs, "bin")) return open_pla(err);
        err = "not a Legends RomFS image (no arc/data.trpfd, no bin/): " + romfs;
        return false;
    }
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
    auto add = [&](const std::string &rel) {
        names_.add(rel);
        files_.push_back(FileRef{fnv1a64(rel), rel, -1, 0, 0, false});
        if (rel.size() > 6 && rel.compare(rel.size() - 6, 6, ".gfpak") == 0) {
            auto c = std::make_unique<Container>();
            c->path = rel;
            std::string e2;
            if (!c->pak.open(romfs_ + "/" + rel, e2)) return;  // (listed as a file anyway)
            int ci = (int)containers_.size();
            for (uint32_t i = 0; i < c->pak.entries().size(); i++) files_.push_back(FileRef{c->pak.entries()[i].path_hash, "", ci, i, 0, false});
            containers_.push_back(std::move(c));
        }
    };
    if (image_)
        for (const std::string &rel : romfs_image_files(romfs_)) add(rel);
    else
        for (auto it = fs::recursive_directory_iterator(romfs_, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec)) add(fs::relative(it->path(), romfs_, ec).generic_string());
    if (files_.empty()) { err = "no files under " + romfs_; return false; }
    refresh_names();
    return true;
}

std::string Game::exefs() const { return (fs::path(romfs_).parent_path() / "exefs").string(); }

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
    size_t before = files_.size();
    files_.erase(std::remove_if(files_.begin(), files_.end(), [](const FileRef &f) { return f.extra; }), files_.end());
    if (files_.size() != before) {  // (the last mod's new files gone: the index made again)
        index_.clear();
        for (size_t i = 0; i < files_.size(); i++) index_.emplace(files_[i].hash, (int)i);
    }
    for (FileRef &f : files_) f.modded = false;
    std::error_code ec;
    if (kind_ == GameKind::Arceus && !mod_.empty() && fs::is_directory(mod_ + "/bin", ec))
        for (auto it = fs::recursive_directory_iterator(mod_ + "/bin", ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string rel = fs::relative(it->path(), mod_, ec).generic_string();
            if (!ec && rel.find(".gfpak") == std::string::npos && find(fnv1a64(rel)) < 0) add_file(rel);
        }
    if (kind_ == GameKind::ZA && !mod_.empty() && fs::is_directory(mod_, ec))  // (Z-A: files only the mod has - a new quest's trigger file...)
        for (auto it = fs::recursive_directory_iterator(mod_, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string rel = fs::relative(it->path(), mod_, ec).generic_string();
            if (!ec && rel.rfind("arc/", 0) != 0 && rel.find(".bpatch") == std::string::npos && find(fnv1a64(rel)) < 0) add_file(rel);
        }
    if (!mod_.empty())
        for (size_t c = 0; c < containers_.size(); c++) index_mod_pack((int)c);
    refresh_names();
}

void Game::index_mod_pack(int c) {
    std::error_code ec;
    const std::string mp = mod_ + "/" + containers_[(size_t)c]->path;
    if (mod_.empty() || !fs::exists(mp, ec)) return;
    Gfpak pk;
    std::string err;
    if (!pk.open(mp, err)) return;
    const std::vector<GfpakEntry> &es = pk.entries();
    for (size_t i = containers_[(size_t)c]->pak.entries().size(); i < es.size(); i++) {  // (added entries come after the game's)
        if (find(es[i].path_hash) >= 0) continue;
        FileRef f;
        f.hash = es[i].path_hash, f.container = c, f.index = (uint32_t)i, f.extra = true, f.modded = true;
        files_.push_back(f);
        index_.emplace(f.hash, (int)files_.size() - 1);
    }
}

int Game::add_file(const std::string &path) {
    uint64_t h = fnv1a64(path);
    int i = find(h);
    if (i >= 0) return i;
    FileRef f;
    f.hash = h, f.path = path, f.extra = true, f.modded = true;
    files_.push_back(f);
    hashes_.insert(h);
    index_.emplace(h, (int)files_.size() - 1);
    names_.add(path);
    return (int)files_.size() - 1;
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

std::string Game::container_path(int c) const {
    return c >= 0 && c < (int)containers_.size() ? containers_[(size_t)c]->path : std::string();
}

std::string Game::display_name(const FileRef &f) const {
    std::string n = f.path.empty() ? "#" + hex64(f.hash) : f.path;
    if (f.container >= 0) n = containers_[f.container]->path + " : " + n;
    return n;
}

bool Game::read(const FileRef &f, Bytes &out, std::string &err) {
    if (!mod_.empty() && !f.path.empty() && read_file(mod_ + "/" + f.path, out)) return true;  // the mod's copy first
    if (f.container >= 0) {
        const std::string &cp = containers_[f.container]->path;
        std::error_code ec;
        if (!mod_.empty() && fs::exists(mod_ + "/" + cp, ec)) {  // (the mod's copy of the pack)
            Gfpak mp;
            if (mp.open(mod_ + "/" + cp, err)) return mp.read(f.index, out, err);
        }
        return containers_[f.container]->pak.read(f.index, out, err);
    }
    if (kind_ == GameKind::ZA) return trinity_.read(f.hash, out, err);
    if (!read_file(romfs_ + "/" + f.path, out)) { err = "can't read " + f.path; return false; }
    return true;
}

bool Game::read_original(const FileRef &f, Bytes &out, std::string &err) {
    if (f.extra) { err = "a file only the mod has"; return false; }
    if (f.container >= 0) return containers_[f.container]->pak.read(f.index, out, err);
    if (kind_ == GameKind::ZA) return trinity_.read(f.hash, out, err);
    if (!read_file(romfs_ + "/" + f.path, out)) { err = "can't read " + f.path; return false; }
    return true;
}

std::string Game::mod_path(const FileRef &f) const {
    if (mod_.empty()) return "";
    if (f.container >= 0) return mod_ + "/" + containers_[f.container]->path;
    return f.path.empty() ? "" : mod_ + "/" + f.path;
}

bool Game::write_mod(const FileRef &f, const Bytes &data, std::string &err) {
    if (mod_.empty()) { err = "no mod is open (File > New mod)"; return false; }
    if (f.container >= 0) {  // (inside a .gfpak: the mod gets the pack, this entry replaced)
        const std::string &cp = containers_[f.container]->path;
        Bytes pk;
        if (!read_file(mod_ + "/" + cp, pk) && !read_file(romfs_ + "/" + cp, pk)) { err = "can't read " + cp; return false; }
        if (!Gfpak::replace_entry(pk, f.index, data, err)) return false;
        if (!write_file(mod_ + "/" + cp, pk.data(), pk.size())) { err = "can't write into " + mod_; return false; }
        return true;
    }
    if (f.path.empty()) { err = "this file has no known name yet: a mod file needs its path"; return false; }
    if (!write_file(mod_ + "/" + f.path, data.data(), data.size())) { err = "can't write into " + mod_; return false; }
    if (kind_ == GameKind::ZA) return update_mod_trpfd(err);
    return true;
}

bool Game::add_mod_files(const std::string &sibling, const std::vector<std::pair<std::string, Bytes>> &files, std::string &err) {
    if (mod_.empty()) { err = "no mod is open"; return false; }
    int si = find(fnv1a64(sibling));
    if (si < 0 || files_[(size_t)si].container < 0) { err = sibling + ": not in a pack"; return false; }
    const std::string &cp = containers_[files_[(size_t)si].container]->path;
    Bytes pk;
    if (!read_file(mod_ + "/" + cp, pk) && !read_file(romfs_ + "/" + cp, pk)) { err = "can't read " + cp; return false; }
    std::vector<Gfpak::NewEntry> add;
    for (auto &[path, data] : files) {
        size_t sl = path.rfind('/');
        // (in its own folder: a new folder of the pack when the sibling's is another - the game finds files by folder and name)
        add.push_back({fnv1a64(path), fnv1a64(path.substr(sl == std::string::npos ? 0 : sl + 1)), data,
                       sl == std::string::npos ? 0 : fnv1a64(path.substr(0, sl + 1))});
    }
    if (!Gfpak::add_entries(pk, fnv1a64(sibling), add, err)) return false;
    if (!write_file(mod_ + "/" + cp, pk.data(), pk.size())) { err = "can't write into " + mod_; return false; }
    index_mod_pack(files_[(size_t)si].container);
    refresh_names();
    return true;
}

bool Game::put_mod_file(const std::string &sibling, const std::string &path, const Bytes &data, std::string &err) {
    int fi = find(fnv1a64(path));
    if (fi >= 0) return write_mod(files_[(size_t)fi], data, err);
    int si = find(fnv1a64(sibling));
    if (si >= 0 && files_[(size_t)si].container >= 0) {
        if (!add_mod_files(sibling, {{path, data}}, err)) return false;
    } else {
        if (mod_.empty()) { err = "no mod is open"; return false; }
        std::error_code ec;
        fs::create_directories(fs::path(mod_ + "/" + path).parent_path(), ec);
        if (!write_file(mod_ + "/" + path, data.data(), data.size())) { err = "can't write " + path; return false; }
        if (kind_ == GameKind::ZA && !update_mod_trpfd(err)) return false;
    }
    names().add(path);
    refresh_names();
    return true;
}

bool Game::revert_mod(const FileRef &f, std::string &err) {
    if (mod_.empty()) { err = "no mod is open"; return false; }
    std::error_code ec;
    if (f.container >= 0) {
        const std::string &cp = containers_[f.container]->path;
        Bytes pk, orig;
        if (!read_file(mod_ + "/" + cp, pk)) return true;  // (the mod has no copy of its pack)
        if (!containers_[f.container]->pak.read(f.index, orig, err) || !Gfpak::replace_entry(pk, f.index, orig, err)) return false;
        if (!write_file(mod_ + "/" + cp, pk.data(), pk.size())) { err = "can't write into " + mod_; return false; }
    } else if (!f.path.empty()) {
        fs::remove(mod_ + "/" + f.path, ec);
        if (kind_ == GameKind::ZA && !update_mod_trpfd(err)) return false;
    }
    refresh_names();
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

namespace ls {

size_t Game::follow_scenes() {
    if (kind_ != GameKind::ZA) return 0;
    size_t learnt = 0;
    // seeds: the patterns the game's code builds scene paths from ("%s/%s/sub_scene/%s_/%s.trscn" ...), filled with the
    // area ids and name tokens of every known path
    {
        std::unordered_set<std::string> tokens, areas;
        const std::string area_dir = "world/ik_scene/field/area/";
        for (const FileRef &f : files_) {
            const std::string &p = f.path;
            if (p.empty()) continue;
            size_t s0 = 0;
            while (s0 < p.size()) {
                size_t e = p.find('/', s0);
                std::string c = p.substr(s0, e == std::string::npos ? std::string::npos : e - s0);
                size_t dot = c.find('.');
                if (dot != std::string::npos) c = c.substr(0, dot);
                if (c.size() > 2 && c.compare(c.size() - 2, 2, "_0") == 0) c.resize(c.size() - 2);
                while (!c.empty() && c.back() == '_') c.pop_back();
                if (!c.empty() && c.size() < 64) tokens.insert(c);
                if (e == std::string::npos) break;
                s0 = e + 1;
            }
            if (p.rfind(area_dir, 0) == 0) {
                size_t e = p.find('/', area_dir.size());
                std::string a = p.substr(area_dir.size(), e - area_dir.size());
                while (!a.empty() && a.back() == '_') a.pop_back();
                areas.insert(a);
            }
        }
        for (const char *a : {"t1", "t2", "t3", "t4", "t1_last_battle", "zone"}) areas.insert(a);
        auto try_add = [&](const std::string &c) {
            uint64_t h = fnv1a64(c);
            if (has_hash(h) && !names_.find(h)) names_.add(c), learnt++;
        };
        for (const std::string &t : tokens) {
            try_add(area_dir + t + "_/" + t + "_0.trscn");
            for (const std::string &a : areas) {
                try_add(area_dir + a + "/sub_scene/" + t + "_/" + t + "_0.trscn");
                try_add(area_dir + a + "/" + t + "_/" + t + "_0.trscn");
            }
        }
        if (learnt) refresh_names();
    }
    std::unordered_set<uint64_t> done;
    for (bool more = true; more;) {
        more = false;
        std::vector<std::string> todo;
        for (const FileRef &f : files_) {
            size_t n = f.path.size();
            if (n > 6 && (f.path.compare(n - 6, 6, ".trscn") == 0 || f.path.compare(n - 6, 6, ".trsot") == 0) && !done.count(f.hash))
                todo.push_back(f.path), done.insert(f.hash);
        }
        for (const std::string &p : todo) {
            int fi = find(fnv1a64(p));
            Bytes b;
            std::string err;
            if (fi < 0 || !read(files_[fi], b, err)) continue;
            Scene sc;
            if (!sc.parse(b, err)) continue;
            std::string dir = path_dir(p);
            std::vector<const SceneEntry *> st;
            for (const SceneEntry &e : sc.entries) st.push_back(&e);
            while (!st.empty()) {
                const SceneEntry *e = st.back();
                st.pop_back();
                for (const SceneEntry &k : e->kids) st.push_back(&k);
                int field = e->type == "SubScene" ? 0 : e->type == "trinity_ObjectTemplate" ? 2 : -1;
                if (field < 0 || e->data + e->size > b.size()) continue;
                fb::Table t = fb::Table::root(fb::Buf{b.data() + e->data, e->size});
                std::string rel(t.ok ? t.string(field) : std::string_view());
                if (rel.empty()) continue;
                std::string full = path_normalize(dir + rel);
                size_t dot = full.rfind('.'), sl = full.rfind('/');
                if (dot == std::string::npos || sl == std::string::npos || dot < sl) continue;
                std::string stem = full.substr(0, dot), ext = full.substr(dot), base = stem.substr(sl + 1);
                for (const std::string &c : {full, stem + "_0" + ext, stem + "_/" + base + "_0" + ext}) {
                    uint64_t h = fnv1a64(c);
                    if (has_hash(h) && !names_.find(h)) { names_.add(c); learnt++; more = true; }
                }
            }
        }
        if (more) refresh_names();
    }
    return learnt;
}

}  // namespace ls

namespace ls {
std::string ui_arc_path(Game &g, const FileRef &f) {
    std::string p = f.container < 0 ? g.display_name(f) : (f.path.empty() ? "#" + hex64(f.hash) : f.path);
    static const char *langs[] = {"_eng.", "_fre.", "_ger.", "_ita.", "_jpn.", "_kor.", "_sch.", "_spa.", "_tch.", "_usa."};
    auto lang = [](const std::string &x) {
        for (const char *l : langs)
            if (x.find(l) != std::string::npos) return true;
        return false;
    };
    bool arc = p.size() > 4 && p.compare(p.size() - 4, 4, ".arc") == 0;
    if (arc && (p.rfind("ui/", 0) == 0 || p.find("bin/appli/") != std::string::npos)) return lang(p) ? "" : p;
    if (f.container < 0) return "";
    std::string c = g.container_path(f.container);
    if (c.find("archive/appli/") == std::string::npos || lang(c)) return "";
    if (!arc && !p.empty() && p[0] != '#') return "";  // (a named entry that isn't an .arc)
    return c + " : " + p;
}
}  // namespace ls
