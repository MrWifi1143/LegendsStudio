// Lush Foliage: more trees in Arceus's forests, as data (a mod's romfs). Each area's trees are instancers beside its
// terrain - <chunk>.trtrr {4 [{0 model, 1 [.trins]}]}, one .trins per model and map tile ("<chunk>_<model>_X6Z0_d0"):
// {0 "SrtInstanceBuffer", 2 instance count, 4 {0 [ubyte]: 64-byte column-major matrices}}. foliage_area adds copies of
// the area's trees beside the ones that are there: same model, same tile, a random turn and size, standing on the
// terrain's height (TerrainEdit), on the same ground layer as the tree it copies (no trees on paths, sand or dirt), in
// forests only (trees around already), clear of other trees, placed props and NPCs. The .trins files grow (a new
// matrix vector appended, the table pointed at it, the count raised).
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct FoliageOpts {
    float trees = 1.5f;      // trees afterwards per tree before (1.5: half as many again)
    uint32_t seed = 1;
    bool shrubs = true;      // (plants_shrub* too)
    float min_gap = 4.5f;    // metres between trunks, at least
    float reach = 12.0f;     // a copy stands this far from its tree at most
    float clear = 3.0f;      // metres kept free around props (beyond their own size) and NPCs
    bool verbose = false;
    // the outskirts: ground nobody gets to (out of the playing area: far from every prop, NPC and tree, but on the
    // navigation mesh - not water, not cliffs) filled with forest clumps of the area's own trees
    float outskirts = 0;     // how much of that ground becomes forest, 0..1 (0: none)
    float out_margin = 45;   // metres kept from the playing area's things
    float out_gap = 7;       // metres between their trees
    float banks = 0.35f;     // the steep banks beside the playing area: this share of the spots the outskirts would take
                             // (every tree near the player costs the game CPU time each frame: banks are all near)
};

struct FoliageResult {
    int before = 0, added = 0, files = 0, added_trees = 0;  // (added_trees: in new files)
    std::vector<std::pair<std::string, Bytes>> out;    // (the files changed - .trins grown, the .trtrr: path, new bytes)
    std::vector<std::pair<std::string, Bytes>> new_files;  // (new .trins - the outskirts' tiles that had none of that tree)
    std::string sibling;                               // (an existing file of their folder: Game::add_mod_files)
    // the same as a patch of the game's files - only the trees' matrices and file names (no game data): what the
    // recomp's --build-trees applies to the player's own files (foliage_write_patch)
    struct PatchOp {
        int kind = 0;               // 0: these matrices appended to the existing file path; 1: path made new from tmpl (a
                                    // file of the same tree), listed in model's group of trtrr
        std::string pack, path, tmpl, model, trtrr;
        std::vector<float> mats;
    };
    std::vector<PatchOp> ops;
    std::string log;
};

bool foliage_area(Game &g, const std::string &area, const FoliageOpts &o, FoliageResult &r, std::string &err);
// "LFT1", u32 ops, each {u8 kind, str pack, str path, str tmpl, str model, str trtrr, u32 trees, f32[16] each}; str =
// u16 length + bytes. The recomp's runtime/oodle_server.c (--build-trees) reads it.
bool foliage_write_patch(const std::string &file, const std::vector<FoliageResult::PatchOp> &ops, std::string &err);

}  // namespace ls
