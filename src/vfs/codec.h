// Decompression for the games' archives. zlib and LZ4 are built in; Oodle (most Z-A packs, PLA's Pokemon packs) is
// proprietary and never shipped: it comes from a library the user points at (their own oo2core, see README), or
// from files already unpacked with the user's own game code (vfs/unpacked.h).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace ls {

enum class Codec { None, Zlib, Lz4, Oodle, Unknown };

Codec codec_trinity(int8_t v);  // TRPAK: -1 none, 1 zlib, 2 LZ4, 3-7 Oodle
Codec codec_gfpak(uint16_t v);  // GFPAK: 0 none, 1 zlib, 2 LZ4, 3-7 Oodle
const char *codec_name(Codec c);

// out must hold exactly out_n bytes (the archives store the decompressed size)
bool decompress(Codec c, const uint8_t *in, size_t in_n, uint8_t *out, size_t out_n, std::string &err);

// Oodle: load OodleLZ_Decompress from the user's library. Empty path: look for a library next to the program.
bool oodle_load(const std::string &path, std::string &err);
// ... or have a recomp decode with the game's own OodleLZ_Decompress: `lasrecomp extracted --oodle-server` in the
// recomp's folder (its data root, holding extracted/ and build/), a child process answering over pipes
// (exe: the program when it isn't in the folder - a Linux AppImage, whose data folder is the root)
bool oodle_server_start(const std::string &recomp_root, std::string &err, const std::string &exe = "");
// a decoder started on its own and stopped again: can this recomp decode? (the setup guide's check; any thread)
bool oodle_server_probe(const std::string &recomp_root, const std::string &exe, std::string &err);
bool oodle_available();

}  // namespace ls
