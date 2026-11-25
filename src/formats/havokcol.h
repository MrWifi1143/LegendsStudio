// Mesh collision (.trcol, both games): Havok physics tagfiles holding one hknpMeshShape and its hknpMaterialPalette.
// Z-A: Havok 2022.2 (SDKV 20220200), the shape holds its data; Arceus: Havok 2020.2 (20200200), the data in an
// hknpMeshShapeData behind a pointer plus its in-memory size (meshDataSize).
//
// The file: TAG0 {SDKV, DATA, TYPE {TST1, TNA1, FST1, TBDY, TPAD}, INDX {ITEM}} (sections: u32 big-endian
// flags << 30 | size, a 4-character tag). DATA holds every object and array one after another (each at its type's
// alignment, the section padded to 16); ITEM lists them ([u32 type | flags << 24 (0x10 object, 0x20 array), u32 offset,
// u32 count]); arrays, pointers and strings in DATA are u32 item numbers. Written here: the DATA and ITEM of our own
// shape, the TYPE section copied from one of the game's own .trcol files (the types are the same in every file).
//
// The shape (both games, verified by reading the game's files and by its builder's code):
//   - sections (GeometrySection) of up to 256 vertices / primitives: vertices u16 xyz; world = (sectionOffset +
//     v) * bitScale16Inv (1/512 m); primitives 4 u8 vertex ids, a triangle when c == d, else the quad (a b c) (a c d)
//   - each section's BVH: 4-wide nodes (hknpAabb8TreeNode, node 0 the root) of u8 boxes per slot, world =
//     (q + bitOffset) * bitScale8Inv; an empty slot has hx 0; data = child node or primitive; a node is a LEAF when
//     data[2] > data[3] (the game's builder orders slots 2 / 3 to say so); internal children follow their parent
//   - a top level hkcdSimdTree over the sections (float boxes; node 0 unused, node 1 the root, leaves flagged)
//   - shape keys: section << 9 | primitive << 1 | triangle of the quad; the shape tag table gives runs of keys a
//     material (an index into the palette: names such as "attr_shiba" / "attribute_wood" = the surface's sound / effects),
//     ending with (sections << 9 | 0x1fe, 0xffff)
//   - interiorPrimitiveBitField: 2 bits (Z-A) / 1 bit (Arceus) per primitive; written as 0 (its meaning isn't known)
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

class Game;

struct HkColSection {
    struct Node { uint8_t box[24]; uint8_t data[4]; };  // lx hx ly hy lz hz (4 slots each), data
    std::vector<Node> bvh;
    std::vector<std::array<uint8_t, 4>> prims;
    std::vector<std::array<uint16_t, 3>> verts;
    Bytes vextra;  // (Z-A's vertex bytes past whole vertices; none in the game's files)
    Bytes bits;
    int32_t so[3] = {0, 0, 0};
    float bs[3] = {0, 0, 0};
    int16_t bo[3] = {0, 0, 0};
};
struct HkColTopNode { float box[6][4]; uint32_t data[4]; bool leaf; };  // lx hx ly hy lz hz
struct HkCol {
    bool za = true;
    uint8_t type = 7, dispatch = 2, key_bits = 9;
    uint16_t flags = 4;
    float convex_radius = 0;
    uint64_t user_data = 0;
    uint32_t tag_codec = 0xffffffff;
    bool compact = true;
    float scale16[4] = {512, 512, 512, 0}, inv16[4] = {1 / 512.f, 1 / 512.f, 1 / 512.f, 0};
    int32_t mesh_data_size = 0;  // (Arceus)
    std::vector<std::pair<uint32_t, uint16_t>> tags;  // (first key, shape tag)
    std::vector<HkColTopNode> top;
    std::vector<HkColSection> sections;
    std::vector<std::string> mats;
    std::vector<uint16_t> mat_ids;
};

struct ColTri { float p[3][3]; uint16_t mat = 0; };

// parse / write the file as it is (write(read(f)) == f for the game's files, given a template with the same types)
bool hkcol_read(const Bytes &file, HkCol &out, std::string &err);
bool hkcol_write(const HkCol &c, const Bytes &type_template, Bytes &out, std::string &err);
// the triangles (world metres, the material index of each)
std::vector<ColTri> hkcol_triangles(const HkCol &c);
// a new shape from triangles: welded on the 1/512 m grid, split into sections, both trees built
bool hkcol_build(const std::vector<ColTri> &tris, const std::vector<std::string> &mats, bool za, HkCol &out, std::string &err);
// a game .trcol to copy the TYPE section from (Z-A: t1_i003's, Arceus: room_area00_s09's)
bool hkcol_template(Game &g, Bytes &out, std::string &err);
// ray cast through the trees (as the game's layout says) - tests: the nearest hit distance, or -1
float hkcol_raycast(const HkCol &c, const float o[3], const float d[3]);

// Any tagfile with some of its items replaced (item -> its new count and bytes; arrays / pointers / strings are item numbers,
// unchanged): DATA laid out again in the items' order, each at its old alignment (TYPE copied as it is)
bool hktag_rewrite(const Bytes &in, const std::map<uint32_t, std::pair<uint32_t, Bytes>> &repl, Bytes &out, std::string &err);

// A navmesh (.trnm, Arceus: hkaiNavMesh + its face tree + a one-cluster hkaiDirectedGraphExplicitCost) of one rectangle face at
// height y over x0..x1, z0..z1, written over a game navmesh (tpl, e.g. the photo studio's: its types and layout). The face
// tree is an hkcdStaticTree of Aabb6BytesCodec nodes: per node xyz[3] (each byte: hi nibble n -> min = parent min + n * n *
// extent / 226, lo nibble -> max = parent max - n * n * extent / 226), u8 hiData + u16 loData: internal (hiData & 0x80) - left
// child next, right child at i + 2 * data; leaf - the face index. In Arceus the player can't leave the area's navmesh.
bool hknav_rect(const Bytes &tpl, float x0, float z0, float x1, float z1, float y, Bytes &out, std::string &err);

}  // namespace ls
