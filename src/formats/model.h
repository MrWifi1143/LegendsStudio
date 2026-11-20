// Trinity models (both Legends games): .trmdl (its meshes and materials) -> .trmsh (each shape's vertex layout,
// index format and per-material ranges) -> .trmbf (the vertex and index bytes). Loaded here as plain triangles for
// the level view: positions, normals, 32-bit indices and the material ranges.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct MeshPart {
    uint32_t first = 0, count = 0;  // indices
    std::string material;
    std::string shape;  // (the .trmsh shape it comes from: "body_mesh_shape")
};

struct Model {
    std::vector<float> pos, nrm;      // xyz per vertex
    std::vector<float> uv;            // the first texture coordinates, 2 per vertex (0 where a shape has none)
    std::vector<uint8_t> joints;      // 4 joint indices per vertex (skinned models; empty otherwise)
    std::vector<float> weights;       // 4 weights per vertex
    std::string skeleton;             // the .trskl the .trmdl names ("" none)
    std::string material_file;        // (a mesh made here, the Arceus terrain: the .trmtr it's drawn with)
    std::vector<uint32_t> idx;
    std::vector<MeshPart> parts;
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};  // bounds
    bool empty() const { return idx.empty(); }
};

// path: the .trmdl's game path. Only the first mesh file (the most detailed level) is read.
bool load_model(Game &g, const std::string &path, Model &out, std::string &err);

// "a/b/../c/x.ext" -> "a/c/x.ext"
std::string path_normalize(const std::string &p);
std::string path_dir(const std::string &p);  // "a/b/x.ext" -> "a/b/"

}  // namespace ls
