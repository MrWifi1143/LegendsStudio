// Navigation meshes (.trnm, both games): where characters and Pokemon can walk, as Havok AI navmeshes (hkaiNavMesh).
//   Arceus: bin/field/terrain/<area>/navmesh/navmesh.trnm, one Havok tagfile (TAG0 {SDKV, DATA, TYPE {TST1 type names,
//   TNA1, FST1, TBDY}, INDX {ITEM}}); Z-A: field/navmesh/navmesh/<name>_navmesh.trnm, a container {u32 count, then
//   [u32 name length, name, u32 size, the entry]} of tagfiles ("TypeCompendium": the types the others use, through
//   TCRF; "RootLevelContainer": the navmeshes; "GroupNames", "ManualUserEdges"...).
//   A section: u32 big-endian (flags << 30 | size, size counting this header), 4-character tag; flags 1 = leaf.
//   ITEM: [u32 type index | flags << 24, u32 offset in DATA, u32 count]: every object and array of the file.
//   A navmesh's arrays follow each other: Face [{i32 first edge, i32 first user edge, i16 edges, i16 user edges
//   (Arceus: + i16 cluster, u16 padding)}], Edge [{i32 a, i32 b, u32 opposite edge, u32 opposite face (~0: none, an
//   outer edge), u8 flags, u8, u16 cost}], hkVector4 vertices [{x, y, z, w}], in world space.
// Arceus files hold two navmeshes (agent sizes: the first and larger one for people), Z-A's Lumiose four quarters
// (and empty streaming ones).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct NavMesh {
    std::vector<float> pos;          // xyz per vertex
    std::vector<uint32_t> poly;      // every face's vertices, in order
    std::vector<uint32_t> first;     // per face: where its vertices start in poly (and first.back() = poly.size())
    std::vector<uint8_t> outer;      // per poly entry: the edge from it to the next is an outer edge (no face beyond)
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    size_t faces() const { return first.empty() ? 0 : first.size() - 1; }
};

bool parse_navmeshes(const Bytes &file, std::vector<NavMesh> &out, std::string &err);
// the game's navmesh files (by path), the likeliest for a level first: Arceus area "ha_area01" -> its terrain's; Z-A
// scene ".../area/t1/..." -> "t1_navmesh" and the area's other ones
std::vector<std::string> navmesh_files(Game &g, const std::string &level);

}  // namespace ls
