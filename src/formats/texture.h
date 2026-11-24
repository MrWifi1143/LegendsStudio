// Nintendo BNTX textures (both Legends games): read, unswizzled (Tegra block linear), decoded to RGBA for the
// viewport and PNG export; and rebuilt with a new image (RGBA8, sRGB when the original was) for custom textures.
//   header: "BNTX", 0x18 relocation table offset, 0x1c file size; "NX  " at 0x20: 0x24 count, 0x28 info pointers,
//   0x30 the data block ("BRTD", its size at +8, data from +0x10). BRTI (texture info): 0x12 tile mode, 0x16 mips,
//   0x1c format, 0x24 width, 0x28 height, 0x2c depth, 0x30 layers, 0x34 block height log2, 0x50 image size,
//   0x54 alignment, 0x60 name, 0x70 mip offsets (absolute). "_RLT": section 1 is the data block.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct TexFormat {
    uint32_t bw = 1, bh = 1, bpp = 4;  // block size in pixels, bytes per block
    bool srgb = false;
    enum Kind { Unknown, RGBA8, BGRA8, R8, RG8, R16F, RGB10A2, BC1, BC2, BC3, BC4, BC5, BC6H, BC7, ASTC } kind = Unknown;
    bool sign = false;  // (BC4 / BC5 / BC6H signed)
    const char *name = "?";
};
TexFormat tex_format(uint32_t code);

struct TexInfo {
    std::string name;
    uint32_t format = 0, width = 0, height = 0, depth = 1, layers = 1, mips = 1, tile = 0, bh_log2 = 0;
    uint32_t image_size = 0, alignment = 512;
    std::vector<uint64_t> mip_offsets;  // absolute
    size_t at = 0;                      // the BRTI
};

struct Bntx {
    Bytes file;
    std::vector<TexInfo> tex;
    size_t brtd = 0;
    bool parse(const Bytes &data, std::string &err);
    // one mip of one layer, unswizzled: rows of blocks (compressed) or pixels; w / h its size in pixels
    bool mip_linear(int t, int mip, int layer, Bytes &out, uint32_t &w, uint32_t &h, std::string &err) const;
    // decoded to RGBA8 (all the formats the games use)
    bool rgba(int t, int mip, std::vector<uint8_t> &out, uint32_t &w, uint32_t &h, std::string &err) const;
    // one mip of one layer written back from its unswizzled form (as mip_linear gives it), in place: same size
    bool mip_store(int t, int mip, int layer, const Bytes &linear, std::string &err);
    // one mip of one layer as RGB floats (BC6H, the HDR light maps; other formats as 0..1)
    bool rgb_float(int t, int mip, int layer, std::vector<float> &out, uint32_t &w, uint32_t &h, std::string &err) const;
    // the file with texture t replaced by block data of the same format (a BC6H light map array): w x h, one mip, one entry
    // of `layers` per array layer, each in rows of blocks (as mip_linear gives them)
    bool replaced_layers(int t, uint32_t w, uint32_t h, const std::vector<Bytes> &layers, Bytes &out, std::string &err) const;
    // the file with texture t replaced by an RGBA image (mips generated, as many as the original has room for)
    // bc7: stored as BC7 (our encoder, threaded: a quarter of RGBA8's size) instead of RGBA8
    bool replaced(int t, const uint8_t *rgba, uint32_t w, uint32_t h, Bytes &out, std::string &err, bool bc7 = false) const;
};

// a one-texture BNTX's texture renamed in place (the name in its string table: the header's file name, the dictionary's key and the
// texture info's name all point at it; the dictionary's bit index worked out again). `name` at most as long as the old name.
// The game keeps textures by this name: two files whose texture has the same name show one picture (Z-A: room materials copied
// from one template drew the template's texture until each texture got a name of its own - checked in game)
bool bntx_rename(Bytes &file, const std::string &name, std::string &err);
// a unique name for a texture made from `like_name` for the game file `path`: as long as like_name, its last 4 characters
// ("_alb", "_nrm"...) kept, the rest a hash of path
std::string bntx_unique_name(const std::string &like_name, const std::string &path);

// an RGBA image halved (box filter, sRGB-aware) until neither side is over max_side
void rgba_fit(std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h, uint32_t max_side, bool srgb);

float half_to_float(uint16_t h);
uint16_t float_to_half(float f);
bool decode_blocks(const TexFormat &f, const uint8_t *src, size_t n, uint32_t w, uint32_t h, std::vector<uint8_t> &rgba,
                   std::string &err);

// BC7 encoded, mode 6 (one subset, RGBA endpoints of 7 bits + a p-bit, 4-bit indices): a 4x4 block of RGBA8 pixels
// (rows of 4) -> 16 bytes. Good for smooth data (splat weights); the decoder gives back within a few steps of each value
void bc7_encode_block(const uint8_t rgba[64], uint8_t out[16]);

// Texture packs (cli texexport, tools/texpack_upscale.py, the recomps' runtime/nvn/vulkan/texpack.c): a replacement is
// named by this key - the recomps' textures.c hash_full of level 0's unswizzled block rows (layer 0, as mip_linear gives
// them), | 1: the same bytes the runtime holds when the game uploads the texture. Keep the two in step.
uint64_t tex_pack_key(const uint8_t *p, size_t n);
// What a texture holds, by its format (names lie: "_windmask" is a 4-channel BC7): "color" (sRGB: AI upscaling is fine),
// "normal" (BC5: filter + renormalize), "mask" (BC4 / R8, one channel: plain filtering), "data" (other linear: plain
// filtering), "hdr" (BC6H / float: not exported)
const char *tex_pack_kind(const TexInfo &ti, const TexFormat &f);

// PNG: read (8-bit gray / gray-alpha / RGB / RGBA / palette, not interlaced) and write (RGBA)
bool png_read(const Bytes &file, std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h, std::string &err);
bool png_write(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h);
Bytes png_encode(const uint8_t *rgba, uint32_t w, uint32_t h);  // (in memory; empty on failure)

}  // namespace ls
