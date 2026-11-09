// Arceus's terrain, sculpted: each chunk (bin/field/terrain/<area>/terrain/<chunk>) is a heightfield three times over -
// <chunk>.trhf {1 cell size {x, height scale, z}, 3 / 4 samples per side, 5 [f32 heights 0..1]} (what the player
// walks on), <chunk>_heightmap.bntx (R16F, the same heights: what's drawn) and <chunk>_normalmap.bntx (RGB10A2: the
// slope's normal x, up, z as 0..1, alpha 3: its lighting). A brush changes all three; the chunk's place in the area is
// its cell in <area>_terrain_table.bin's grid. What it's covered with: <chunk>.trmtr (shader Terrain) blends up to 8
// ground layers (SplatColor0.. - the cliff first, triplanar) by <chunk>_splat_alpha.bntx, BC7 1024x1024 with 2 array
// layers: each texel's weights, RGBA RGBA, adding up to 255 (its rows along z, as the heights').
#pragma once
#include <string>
#include <vector>

#include "../vfs/game.h"
#include "texture.h"

namespace ls {

struct TerrainChunk {
    std::string base;                  // (".../terrain/area00_0_0")
    Bytes hf;                          // the .trhf
    Bntx hmap, nmap;                   // the textures (edited in place)
    Bytes lh, ln;                      // their top mips, unswizzled
    size_t hv = 0;                     // where the heights start in hf
    float cx = 1, cy = 1, cz = 1, ox = 0, oz = 0;
    uint32_t nx = 0, nz = 0;
    bool dirty = false;
    Bntx splat;                        // (its splat map; sw 0: none)
    Bytes sl[2];                       // (its two layers' blocks, unswizzled - BC7)
    std::vector<uint8_t> sp[2];        // (the same decoded, RGBA8)
    uint32_t sw = 0, sh = 0;
    bool splat_dirty = false;
    float height(uint32_t x, uint32_t z) const;          // (in metres)
    void set_height(uint32_t x, uint32_t z, float metres);
};

class TerrainEdit {
public:
    enum Mode { Raise, Lower, Smooth, Flatten };
    // (look_only: heights and ground layers only - no drawn maps, nothing to save: foliage placement)
    bool load(Game &g, const std::string &area, std::string &err, bool look_only = false);
    bool loaded() const { return !chunks_.empty(); }
    const std::string &area() const { return area_; }
    // the brush at world x z: radius metres, strength metres (raise / lower: at the centre; smooth: 0..1 a pass;
    // flatten: towards `level`), falling off smoothly to its edge. The samples changed, by chunk: their bounds
    struct Changed { int chunk; uint32_t x0, z0, x1, z1; };
    std::vector<Changed> brush(float x, float z, float radius, float strength, Mode mode, float level = 0);
    float height_at(float x, float z) const;  // (NaN off the terrain)
    // painting: layer (0.. layers()) brushed in at x z - its weight raised by strength (0..1 a dab) at the centre,
    // falling off to radius, the others lowered to keep the sum; the blocks re-encoded (BC7). The blocks changed
    struct Painted { int chunk; uint32_t bx0, by0, bx1, by1; };
    std::vector<Painted> paint(float x, float z, float radius, float strength, int layer);
    const std::vector<std::string> &layers() const { return layers_; }  // (the ground layers' names: "ha_area01_grass01")
    int layer_at(float x, float z) const;  // (the heaviest layer there; -1 off the terrain)
    std::vector<TerrainChunk> &chunks() { return chunks_; }
    bool dirty() const;
    bool save(Game &g, std::string &err);  // (the three files of every chunk changed, into the mod)

private:
    std::string area_;
    std::vector<TerrainChunk> chunks_;
    std::vector<std::string> layers_;
};

TerrainEdit &terrain_edit();  // (the open level's)

}  // namespace ls
