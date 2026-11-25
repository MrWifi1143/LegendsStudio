// BC6H (unsigned half float RGB, 4x4 blocks of 16 bytes): decoded with bcdec (MIT, third_party/bcdec) and encoded by our
// own encoder - mode 11 (one region, 10-bit endpoints) and mode 3 / 2-region modes tried per block, the best kept.
// Z-A's baked light maps are BC6H texture arrays (formats/lightmap.h).
#pragma once
#include <cstdint>

namespace ls {
// one block -> 16 pixels of RGB floats (rows of 4)
void bc6h_decode_block(const uint8_t in[16], float out[48], bool is_signed = false);
// 16 pixels of RGB floats (>= 0; rows of 4) -> one unsigned (UF16) block
void bc6h_encode_block(const float in[48], uint8_t out[16]);
}  // namespace ls
