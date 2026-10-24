#include "arceus_tables.h"

namespace ls {

namespace {

// (63 areas surveyed: the parts' fields 3, 6 - 11 single bytes, 5 four; a placement's strings 2 - 6 mostly empty,
// some UTF-8 ("●=") - 5 and 6 never anything else, taken for strings)
const char *const kBgParts = R"(
    BgParts { 0 parts [Part] }
    Part { 0 name string; 1 id u64; 2 model u64; 3 f3 u8; 4 placements [Placement]; 5 f5 u32; 6 f6 u8; 7 f7 u8;
           8 f8 u8; 9 f9 u8; 10 f10 u8; 11 f11 u8 }
    Placement { 0 id u64; 1 f1 u64; 2 s2 string; 3 s3 string; 4 s4 string; 5 s5 string; 6 s6 string;
                7 position Vec3; 8 rotation Vec3; 9 scale Vec3 }
    Vec3 { 0 x f32; 1 y f32; 2 z f32 }
)";

}  // namespace

const fb::Schema *arceus_schema(const std::string &path) {
    static fb::Schema bg;
    static bool made = false;
    if (!made) {
        std::string err;
        made = bg.from_text(kBgParts, err);
    }
    if (path.size() >= 12 && path.compare(path.size() - 12, 12, "bg_parts.bin") == 0) return made ? &bg : nullptr;
    return nullptr;
}

}  // namespace ls
