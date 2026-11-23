// A Trinity mesh (.trmsh + its .trmbf) read whole, every vertex attribute decoded, so it can be written back with new
// geometry in the same vertex layout. The .trmsh keeps its structure (shapes, materials, layouts): only its counts,
// index type, bounds and joint influence sums are patched in place. The .trmbf is rebuilt.
//   .trmsh shape: {0 name, 1 bounds {0 min, 1 max}, 2 index type (0 u8, 1 u16, 2 u32), 3 [layout {0 [attribute
//   {0 stream, 1 kind, 2 layer, 3 format, 4 offset}], 1 [stride {0 size}]}], 4 [part {0 index count, 1 first index,
//   3 material}], 9 bounding sphere (x y z r), 10 [influence {0 joint, 1 weight sum}], 12 mesh name}
//   .trmbf: {1 [shape buffers {0 [index buffer {0 bytes}], 1 [vertex stream {0 bytes}], 2 [] (Z-A)}]}
// Attribute kinds: 1 position, 2 normal, 3 tangent, 5 color, 6 uv, 7 blend indices, 8 blend weights.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct VAttr {
    uint32_t stream = 0, kind = 0, layer = 0, format = 0, offset = 0;
};

struct ShapePart {
    uint32_t first = 0, count = 0;
    std::string material;
    int64_t at_first = -1, at_count = -1;  // byte offsets in the .trmsh (-1: absent, i.e. 0)
    bool added = false;                    // (a new part: write_mesh rebuilds the .trmsh with it, a copy of the shape's first)
    bool dropped = false;                  // (a part left out: write_mesh rebuilds the .trmsh without it - no draw of its own)
};

struct Influence {
    uint32_t joint = 0;
    float value = 0;
    int64_t at_value = -1;
};

struct Shape {
    std::string name, mesh_name;
    bool dropped = false;  // (a shape left out: write_mesh rebuilds the .trmsh / .trmbf without it)
    uint32_t index_type = 1;
    int64_t at_index_type = -1, at_bounds = -1, at_sphere = -1;  // (bounds: min then max, 24 bytes)
    std::vector<VAttr> attrs;
    std::vector<uint32_t> strides;  // per stream
    std::vector<ShapePart> parts;
    std::vector<Influence> influences;
    bool zero_stream_field = false;  // (the .trmbf buffer has field 2)
    // decoded: 4 floats per vertex per attribute (unorm formats as 0..1, uint formats as their integers)
    uint32_t nverts = 0;
    std::vector<std::vector<float>> data;
    std::vector<uint32_t> idx;
    const std::vector<float> *find(uint32_t kind, uint32_t layer = 0) const;
};

struct MeshFile {
    std::string msh_path, mbf_path;
    Bytes msh, mbf;
    std::vector<Shape> shapes;
};

bool read_mesh(Game &g, const std::string &msh_path, MeshFile &out, std::string &err);
// the .trmsh patched and the .trmbf rebuilt from shapes' data / idx / parts
bool write_mesh(const MeshFile &m, Bytes &msh, Bytes &mbf, std::string &err);

int attr_size(uint32_t format);  // bytes (0: a format not known)
void attr_decode(uint32_t format, const uint8_t *p, float o[4]);
void attr_encode(uint32_t format, const float v[4], uint8_t *p);

// The .trmdl's mesh files (LODs, most detailed first) and patchable bounds
struct ModelFile {
    std::string path, skeleton;
    std::vector<std::string> meshes;
    Bytes data;
    int64_t at_bounds = -1, at_sphere = -1;
};
bool read_model_file(Game &g, const std::string &path, ModelFile &out, std::string &err);

}  // namespace ls
