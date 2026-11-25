// Big maps' material atlases: many materials of one model merged into a few, their pictures packed into atlas pictures.
//
// Why: Z-A gives every part of a loaded model (a mesh's run of one material) ~10.5 slots of a fixed pool of GPU buffer handles
// (32,768 slots, f_7001811e80: abort when its free list is empty) - and a converted Source map has thousands of materials (gm_gmall_2:
// 3,835; its 64 m tiles and 3,058 instanced props came to ~7,000 model materials = ~80,000 slots: the game aborted while loading).
// A model whose materials are all copies of one template differing only by their base colour picture (Studio's room models) can
// draw them as one material over an atlas instead: one part per model and kind (opaque / cut-out).
//
// Pictures that repeat (a wall's UVs over many tiles of its texture) can't simply be moved into an atlas: each triangle is cut along
// whole UV units so every piece lies in one unit square, moved into [0, 1] there. Each picture sits in its atlas cell with a
// border of its own wrapped texels (filtering across a cut sees the neighbouring tile's texels, as the repeating texture would).
// A material whose triangles would be cut into too many pieces (a tiny texture repeated over a big floor) stays a material of its own.
#pragma once

#include <cstddef>
#include <functional>
#include <set>
#include <string>

#include "gltf.h"

namespace ls {

struct AtlasOptions {
    uint32_t cell = 256;        // a picture's cell in the atlas (a power of two): the picture cell - 2 x cell / 16 wide, the rest its border
    uint32_t max_side = 2048;   // an atlas picture's largest side
    float max_growth = 8;       // a material's triangles may become at most this many times as many pieces (+ 512), else it stays
    std::set<std::string> keep; // materials left as they are
};
struct AtlasStats {
    size_t groups = 0;        // models (mesh groups) that got an atlas
    size_t merged = 0;        // model materials merged into atlases
    size_t atlases = 0;       // atlas materials made
    size_t kept = 0;          // model materials left (too many pieces, no picture readable, alone in their kind)
    size_t tris_in = 0, tris_out = 0;  // (the merged materials' triangles before / after the cuts)
    size_t pixels = 0;        // atlas pixels
};

// The model materials of each group (group_of(prim mesh) -> the model the prim goes to; prims of one group with the same
// material = one model material) that would go into atlases and how many atlas cells they take: per group, per kind
// (alpha mode 0 / not 0), the materials with a picture or a colour, two or more of a kind. Counts only (for budgets).
struct AtlasPlan {
    size_t cells = 0;          // pictures placed (one per model material merged)
    size_t parts_before = 0;   // model materials (all)
    size_t parts_after = 0;    // model materials after merging (atlases + the rest)
    size_t atlases = 0, kept = 0;
};
AtlasPlan atlas_plan(const ImportScene &sc, const std::function<std::string(const std::string &)> &group_of, const AtlasOptions &o);

// Merges them: new materials "lzat<n>" (their pictures added to sc.rig.images, alpha mode as their kind's), the prims' uv0 moved
// into the atlas (cut where they span several UV units), prims of one mesh and atlas joined into one.
bool atlas_scene(ImportScene &sc, const std::function<std::string(const std::string &)> &group_of, const AtlasOptions &o,
                 AtlasStats &st, std::string &err);

}  // namespace ls
