// Z-A's save file (save/save_0/main): Game Freak's "SwishCrypto" format, as PKHeX documents it (read for reference;
// written here): the file is blocks then a SHA-256 of (64 intro bytes + the stored blocks + 64 outro bytes); the blocks
// are XORed with a 127-byte pad; each block is {key u32, then - XORed with a XorShift32 stream seeded from the key -
// its type byte and its value: a bool (no bytes), a number, an object (u32 length + bytes) or an array (u32 count, the
// element type, the elements)}. Edited saves are written back the same way (an untouched save byte for byte).
// The player's place is block 0x910D381F (112 bytes): the level id (char[32]: "t1" Lumiose, "t1_i001" Hotel Z ...),
// the position (x y z, then 0) and the facing (a quaternion x y z w). Loading a save puts the game there, in that level:
// what Play here into another level uses (on the Play save copy). Verified in game: a Lumiose save set to t1_i001
// (1.04 0.01 -9.2) started in Hotel Z's lobby.
// Flags and works (ik_event/bin/flag/*.bin's names) are kept in five blocks of 16-byte entries {FNV-1a 64 of the name,
// u64 value}: event flags 0x58505C5E, system flags 0xED6F46E7, system works 0xFADA7742 (SYS_WORK_PHASE...), quest
// works 0xB9B223B9, side-quest (momiji) works 0x03913534. Every declared name has its entry from a new game on (the
// empty ones hold the hash of ""), so a value is set where its name is.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct ZaSaveBlock {
    uint32_t key = 0;
    uint8_t type = 0, sub = 0;  // (1 / 2 bool false / true, 4 object, 5 array of sub, 8.. numbers)
    Bytes data;                 // (the value, decrypted)
};

struct ZaSave {
    std::vector<ZaSaveBlock> blocks;
    bool load(const Bytes &file, std::string &err);  // (false: not a Z-A save, damaged, or its hash doesn't match)
    Bytes write() const;
    ZaSaveBlock *find(uint32_t key);

    static constexpr uint32_t PLACE = 0x910D381F;
    // the player's place: level id, position, facing in degrees about the vertical (from the quaternion)
    bool place(std::string &level, float pos[3], float &yaw_deg) const;
    bool set_place(const std::string &level, const float pos[3], float yaw_deg);
    // a flag's or work's value by its name (false: not one of the save's)
    bool named(const std::string &name, uint64_t &value) const;
    bool set_named(const std::string &name, uint64_t value);
};

// SHA-256 (the save's hash)
void sha256(const uint8_t *data, size_t n, uint8_t out[32]);

}  // namespace ls
