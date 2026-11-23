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

// A glTF file's node tree, skins and animations (rigging: new bones, motions)
struct GltfRigNode {
    std::string name;
    int parent = -1;
    float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};  // its own (rest) local transform
    float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // rest, in the file's model space
    bool joint = false;  // (some skin's joint)
};
struct GltfChannel {
    int node = -1;
    int path = 0;    // 0 translation, 1 rotation, 2 scale
    int interp = 0;  // 0 linear, 1 step, 2 cubic spline (values: in-tangent, value, out-tangent per key)
    std::vector<float> times, values;
};
struct GltfAnimation {
    std::string name;
    float start = 0, end = 0;  // seconds
    std::vector<GltfChannel> channels;
};
struct GltfImage {
    std::string name, mime;
    Bytes data;  // the encoded file (PNG / JPEG)
};
struct GltfRig {
    std::vector<GltfRigNode> nodes;
    std::vector<GltfAnimation> anims;
    std::vector<GltfImage> images;
    std::vector<std::pair<std::string, int>> material_image;  // material name -> its base colour image (-1 none)
    struct MaterialLight {
        std::string name;
        float base[4] = {1, 1, 1, 1}, emissive[3] = {0, 0, 0};
        int alpha = 0;           // alphaMode: 0 OPAQUE, 1 MASK, 2 BLEND
        float cutoff = 0.5f;     // alphaCutoff (MASK)
    };
    std::vector<MaterialLight> material_light;  // material name -> baseColorFactor, emissiveFactor x emissive_strength (light baking)
    // a node's local transform at time (seconds) of animation anim (-1: its rest)
    void local_at(int node, int anim, float time, float t[3], float r[4], float s[3]) const;
    int find(const std::string &name) const;
};

struct ImportScene {
    std::vector<ImportPrim> prims;
    std::vector<std::string> warnings;
    GltfRig rig;  // (glTF: its nodes, animations and images)
};

bool load_gltf(const std::string &file, ImportScene &out, std::string &err);  // .gltf or .glb
bool load_obj(const std::string &file, ImportScene &out, std::string &err);
bool load_import(const std::string &file, ImportScene &out, std::string &err);  // by extension
bool load_gltf_rig(const std::string &file, GltfRig &out, std::string &err);    // (only the rig: nodes, animations, images)

// The model (its most detailed mesh) as .glb (one file) or .gltf (+ .bin beside it)
bool export_gltf(Game &g, const std::string &trmdl, const std::string &out_file, std::string &err);

}  // namespace ls
