// Havok AI navmesh files (.trnm) read and written whole: hkaiNavMesh + its face tree + its cluster graph, both games.
//   Z-A (Havok 2022.2): a container [u32 n][n x {u32 name length, name, u32 size, entry}] of tagfiles - "TypeCompendium"
//   (TCM0: every type), "RootLevelContainer" (TAG0 {SDKV, DATA, TCRF = the compendium's id, INDX {ITEM}}) and four small
//   ones (GroupNames, GroupFaceTables, ManualUserEdges, ConnectUserEdgeToExternalNavmesh: empty in every file we make).
//   Root: named variants "NavMesh" hkaiNavMesh, "Graph" hkaiClusterGraph, "TraversalAnnotation" hkaiTraversalAnnotationLibrary.
//   Arceus (Havok 2020.2): one tagfile (TAG0 {SDKV, DATA, TYPE, INDX {ITEM}}); "NavMesh" hkaiNavMesh, "NavGraph"
//   hkaiDirectedGraphExplicitCost; a face carries its cluster (Z-A: the graph's featureToNodeIndex).
//
// The layout Havok writes (checked: every game file of this shape written back byte for byte, navtest):
//   items: 1 the root, 2 its named variants, then the variants' objects in their order, then their names / class names (each
//   string once); then every object in item order numbers its arrays (members' order, empty ones none) and then what it
//   points to. DATA: each object in item order, followed by its arrays (the named variants by their strings); each at its
//   type's alignment, the section padded to 16.
//   hkaiNavMesh (Z-A 128 bytes / Arceus 112): faces, edges, vertices, streamingSets, faceData, edgeData (arrays = item
//   numbers), faceDataStriding (Z-A 2, Arceus 1), edgeDataStriding 1, flags u8 @32, aabb @48 (the vertices' box 0.1 m bigger;
//   w -0.1 / 0.1 (Z-A), -1 / 1 (Arceus)), erosionRadius 0.1 @80, Z-A: up (0 1 0 0) @96, userData u64 @112, face iterator
//   @120, clearance cache @124; Arceus: userData @84, face iterator @92, clearance cache @96.
//   Face: i32 first edge, i32 first user edge (-1), i16 edges, i16 user edges (Arceus: + i16 cluster, u16 padding 0xcdcd).
//   Edge: i32 a, b (vertices: a face's edges go a -> b round it, the signed area x z' - x' z NEGATIVE), u32 opposite edge,
//   u32 opposite face (both ~0 at the outline), u8 flags (4 = original), u8 0, u16 user edge cost.
//   Face tree: hkaiNavMeshStaticTreeFaceIterator -> hkcdStaticAabbTree -> Impl {u32 node array, pad, hkAabb domain @16 (the
//   faces' box)} -> Aabb6BytesCodec nodes (formats/havokcol.h hknav_rect: xyz nibbles shrinking the parent's box by
//   n * n / 226 of its size; internal (hiData & 0x80): left child next, right child at i + 2 * leaves under the left one;
//   a leaf: face (hiData << 16 | loData)).
//   Cluster graph (Z-A hkaiClusterGraph 44 bytes: positions, nodes, edges, nodeData, edgeData, featureToNodeIndex, strides,
//   streamingSets, userData; Arceus hkaiDirectedGraphExplicitCost 40: no featureToNodeIndex): a node per group of ~20
//   faces at its middle, {first edge, edges}; edge {u16 cost (bfloat16: the float's top half, the walk between the two),
//   u16 flags, u32 target node}.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct HkNavFace { int32_t edge = 0, user_edge = -1; int16_t n = 0, nuser = 0, cluster = 0; uint16_t pad = 0xcdcd; };
struct HkNavEdge { int32_t a = 0, b = 0; uint32_t opp_edge = ~0u, opp_face = ~0u; uint8_t flags = 4, pad = 0; uint16_t cost = 0; };
struct HkNavTreeNode { uint8_t xyz[3] = {0, 0, 0}, hi = 0; uint16_t lo = 0; };
struct HkNavGraph {
    std::vector<std::array<float, 4>> pos;
    std::vector<std::array<int32_t, 2>> nodes;  // first edge, edges
    struct Edge { uint16_t cost = 0, flags = 0; uint32_t target = 0; };
    std::vector<Edge> edges;
    std::vector<uint32_t> node_data, edge_data;
    std::vector<int32_t> f2n;  // (Z-A: each face's node)
    int32_t nstride = 0, estride = 0;
    uint64_t user = 0;
};
struct HkNavMesh {
    std::vector<HkNavFace> faces;
    std::vector<HkNavEdge> edges;
    std::vector<std::array<float, 4>> verts;
    std::vector<int32_t> fdata, edata;
    int32_t fstride = 2, estride = 1;
    uint8_t flags = 0;
    float aabb[8] = {0, 0, 0, 0, 0, 0, 0, 0};  // min xyzw, max xyzw
    float erosion = 0.1f, up[4] = {0, 1, 0, 0};
    uint64_t user = 0;
    float domain[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    std::vector<HkNavTreeNode> tree;
};
struct HkNavLib {  // hkaiTraversalAnnotationLibrary (Z-A): jumps / drops between faces (kept as they are: the elements' bytes)
    float up[4] = {0, 1, 0, 0};
    std::vector<float> data;                 // intervalPartitionLibrary
    std::vector<std::array<uint8_t, 8>> records;
    struct Pair { std::array<uint8_t, 80> raw{}; std::vector<int32_t> a, b; };  // userEdgePairs (raw: userDataA / B zeroed)
    std::vector<Pair> pairs;
    std::vector<std::array<uint8_t, 48>> annotations;
    std::vector<std::array<float, 4>> vectors;
};
struct HkNavFile {
    bool za = true;
    struct Variant { std::string name, cls; int kind = 0, index = 0; };  // kind 0 navmesh, 1 graph, 2 traversal library
    std::vector<Variant> variants;
    std::vector<HkNavMesh> meshes;
    std::vector<HkNavGraph> graphs;
    std::vector<HkNavLib> libs;
};

// read: false (and why) for what this doesn't keep (streaming sets - Lumiose's quarters -, clearance caches)
bool hknav_read(const Bytes &file, HkNavFile &out, std::string &err);
// written as the game writes it; tpl = a game navmesh file of the same game (its types, Z-A: its other entries)
bool hknav_write(const HkNavFile &nav, const Bytes &tpl, Bytes &out, std::string &err);

// The parts made from a mesh's faces: the face tree (domain + nodes), the aabb, the cluster graph (and faces' clusters)
void hknav_build_tree(HkNavMesh &m, bool za);
void hknav_build_graph(HkNavMesh &m, HkNavGraph &g, bool za, int per_cluster = 20);
// a face's index at x z (the face tree walked as the game would; the highest face under y + 1), -1 none (tests)
int hknav_find_face(const HkNavMesh &m, float x, float y, float z);
// checks: faces convex and wound as the game's, edges' opposites paired, the tree holding every face's box; "" = fine
std::string hknav_check(const HkNavMesh &m);
// a new file: one navmesh (+ its graph and an empty traversal library) as the game's own small ones
HkNavFile hknav_single(bool za, HkNavMesh mesh, HkNavGraph graph);

}  // namespace ls
