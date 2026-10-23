// Model exchange with 3D tools: a game model written as glTF 2.0 (.glb, or .gltf + .bin) with its skeleton, skin
// weights, UVs and material names, for Blender and the like; and meshes read back from glTF / GLB / OBJ files for
// the importer (formats/importer.h).
#pragma once
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

// One primitive of an imported file, in the model's space (bind pose for skinned meshes)
struct ImportPrim {
    std::string mesh, material;
    std::vector<float> pos, nrm, uv0, uv1, col;  // 3, 3, 2, 2, 4 floats per vertex (nrm / uv / col may be empty); uvs as
                                                  // glTF has them (v from the image's top; the game's runs up)
    std::vector<uint16_t> joints;                 // 4 per vertex: indices into skin_joints (empty: not skinned)
    std::vector<float> weights;                   // 4 per vertex
    std::vector<std::string> skin_joints;         // joint (bone) names
    std::vector<uint32_t> idx;                    // triangles
    size_t verts() const { return pos.size() / 3; }
};

struct ImportScene {
    std::vector<ImportPrim> prims;
    std::vector<std::string> warnings;
};

bool load_gltf(const std::string &file, ImportScene &out, std::string &err);  // .gltf or .glb
bool load_obj(const std::string &file, ImportScene &out, std::string &err);
bool load_import(const std::string &file, ImportScene &out, std::string &err);  // by extension

// The model (its most detailed mesh) as .glb (one file) or .gltf (+ .bin beside it)
bool export_gltf(Game &g, const std::string &trmdl, const std::string &out_file, std::string &err);

}  // namespace ls
