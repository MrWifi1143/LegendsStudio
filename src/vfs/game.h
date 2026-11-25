// One game's files as the editor sees them: the user's own extracted RomFS (read-only) with the active mod's folder
// over it (mods/<name>/romfs/<game path>, the layout the recomps' LayeredFS reads). Reads prefer the mod's copy; every
// write goes to the mod folder, never to the game's files.
//   Z-A:  files by path hash in the Trinity file system (names from vfs/names.h)
//   PLA:  loose files under romfs/bin/..., and the files inside each .gfpak (names by hash, as for Z-A)
#pragma once
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "gfpak.h"
#include "names.h"
#include "trinity.h"

namespace ls {

enum class GameKind { None, Arceus, ZA };
const char *game_title(GameKind k);
class Game;
// (formats/bflyt.h) where an interface archive (.arc) may be: Z-A ui/..., Arceus bin/appli/... loose or an entry of a
// bin/archive/appli/*.gfpak (its languages' packs left out) - the path to show for it, "" not one
std::string ui_arc_path(Game &g, const struct FileRef &f);
// a romfs setting as the user gave it -> the RomFS to open: the folder itself, its romfs/ or extracted/romfs/, or the
// recomps' romfs.bin image there
std::string resolve_romfs(const std::string &given);

struct FileRef {
    uint64_t hash = 0;     // FNV-1a 64 of the RomFS-relative path
    std::string path;      // known name, or "" (shown by hash)
    int container = -1;    // PLA: index of the .gfpak holding it (-1: a loose file / the Trinity FS)
    uint32_t index = 0;    // its entry in that container
    uint32_t pack = 0;     // Z-A: the TRPAK holding it (reading files pack by pack keeps each pack loaded once)
    bool modded = false;   // the active mod has a copy
    bool extra = false;    // (a file only the mod has: a new event script...)
};

class Game {
public:
    bool open(const std::string &romfs, std::string &err);  // detects the game from the files
    GameKind kind() const { return kind_; }
    const std::string &romfs() const { return romfs_; }  // (a folder, or a RomFS image file read as one)
    std::string exefs() const;                             // the exefs/ folder beside it (names from the game's code)
    Names &names() { return names_; }
    const std::vector<FileRef> &files() const { return files_; }
    bool has_hash(uint64_t h) const { return hashes_.count(h) != 0; }
    int find(uint64_t h) const {  // files() index, -1 when absent
        auto it = index_.find(h);
        return it == index_.end() ? -1 : it->second;
    }
    std::vector<int> read_order() const;  // files() indices grouped by pack / container (bulk reads)

    void set_mod(const std::string &mod_romfs);  // "" none (Arceus: the mod's own new loose files listed too)
    int add_file(const std::string &path);       // (a new file of the mod's, listed: its files() index)
    const std::string &mod() const { return mod_; }
    const TrinityFs &trinity() const { return trinity_; }  // (Z-A)
    bool read(const FileRef &f, Bytes &out, std::string &err);
    bool read_original(const FileRef &f, Bytes &out, std::string &err);  // (the game's own copy, whatever the mod has)
    bool write_mod(const FileRef &f, const Bytes &data, std::string &err);
    // PLA: new files (full RomFS paths, beside sibling - an existing file of the same folder) into the mod's copy of
    // sibling's .gfpak
    bool add_mod_files(const std::string &sibling, const std::vector<std::pair<std::string, Bytes>> &files, std::string &err);
    // a file into the mod: the game's own replaced, a new one added (beside sibling in its pack, or loose - Z-A's
    // file index updated)
    bool put_mod_file(const std::string &sibling, const std::string &path, const Bytes &data, std::string &err);
    // the mod's copy of f dropped: the game's own file again (a .gfpak entry: put back as it was in the mod's pack)
    bool revert_mod(const FileRef &f, std::string &err);
    std::string mod_path(const FileRef &f) const;  // the file write_mod writes for it (a .gfpak entry: its pack); "" none  // (needs a path and an active mod)
    // Z-A: the mod's arc/data.trpfd, so the game loads the mod's files loose (redone after every save)
    bool update_mod_trpfd(std::string &err);
    std::string display_name(const FileRef &f) const;
    std::string container_path(int c) const;  // (PLA: the .gfpak's RomFS path; "" none)
    void refresh_names();  // after Names learnt more
    // Z-A: scenes name their sub-scenes and templates by relative paths ("../x_/x.trscn", stored as "x_/x_0.trscn"):
    // followed from every known scene until nothing new turns up. Returns the names learnt.
    size_t follow_scenes();

private:
    bool open_pla(std::string &err);
    GameKind kind_ = GameKind::None;
    bool image_ = false;  // (romfs_ is a RomFS image)
    std::string romfs_, mod_;
    TrinityFs trinity_;
    struct Container { std::string path; Gfpak pak; };
    void index_mod_pack(int container);  // (the entries a mod's copy of a pack has beyond the game's: listed as extra files)
    std::vector<std::unique_ptr<Container>> containers_;
    std::vector<FileRef> files_;
    std::unordered_set<uint64_t> hashes_;
    std::unordered_map<uint64_t, int> index_;  // (the first file with that hash)
    Names names_;
};

}  // namespace ls
