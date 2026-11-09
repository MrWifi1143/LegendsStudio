// Texture packs: every texture of the open game exported for editing / upscaling, under the key the recomps look
// replacements up by (texture.h tex_pack_key). The pack itself is made from the export by tools/texpack_upscale.py and
// played as a mod: <mods>/<name>/texpack/<key>.png (the recomps' runtime/nvn/vulkan/texpack.c).
//
//   <out>/textures/<key>.png   level 0, layer 0, decoded to RGBA (sRGB textures as their sRGB bytes)
//   <out>/manifest.tsv         key, kind (texture.h tex_pack_kind), size, format, sRGB, mips, layers, name, source file#index
//
// Each content once (the same texture in several packs: one file). Listed but not exported (kind skip-*): BC6H / float
// (hdr), 3D, arrays and cube maps (the runtime replaces single 2D textures only), formats that don't decode.
#pragma once
#include <functional>
#include <map>
#include <string>

#include "../vfs/game.h"

namespace ls {

struct TexExportStats {
    long files = 0, exported = 0, dupes = 0, skipped = 0, failed = 0;
    std::map<std::string, long> kinds;
};

// max: stop after that many textures (0: all); part: only textures whose name has it. progress(exported) now and then.
bool texpack_export(Game &g, const std::string &out, long max, const std::string &part, TexExportStats &st,
                    const std::function<void(long)> &progress, std::string &err);

// A pack's PNGs made GPU-ready: <pack>/textures/<key>.dds beside each <key>.png - BC5 where the original was BC5 (normal
// maps), BC4 where it was BC4 / R8 (masks), BC7 for the rest (sRGB when the original was), all mips (normal maps renormalized per level) - so the recomp uploads
// them as they are: no decoding, a quarter / an eighth of RGBA8's video memory. The kinds and sRGB come from
// <pack>/manifest.tsv (tools/texpack_upscale.py writes it; else the export's). Existing .dds newer than their PNG are
// kept. threads: 0 = all cores. progress(done, total) now and then.
struct TexBuildStats {
    long done = 0, kept = 0, failed = 0;
};
bool texpack_build(const std::string &pack, int threads, TexBuildStats &st, const std::function<void(long, long)> &progress,
                   std::string &err);

// BC4 (one channel, 8 bytes) of a 4x4 block of values
void bc4_encode_block(const uint8_t v[16], uint8_t out[8]);

}  // namespace ls
