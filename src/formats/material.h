// Trinity materials (.trmtr, both games), as far as the editor's viewport draws them: each material's shader, its
// texture files, and its colour / UV parameters.
//   .trmtr: {1 [material {0 name, 1 [shader {0 name, 1 [option {0 name, 1 value}]}], 2 [texture {0 slot name,
//   1 file (relative to the .trmtr), 2 sampler index}], 3 [sampler {9 wrap u, 10 wrap v, 12 border colour}],
//   4 [float {0 name, 1 value}], 7 [vec4 {0 name, 1 x y z w}],
//   9 [int {0 name, 1 value}],
//   15 render type}]}; the .trmdl lists its .trmtr files in field 3.
// Pokemon (shader IkCharacter in Z-A, Standard in Arceus) colour a mostly white albedo with BaseColorLayer1..4
// through the LayerMaskMap's four channels.
#pragma once
#include <array>
#include <map>
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct Material {
    std::string name, shader, render;
    std::map<std::string, std::string> textures;  // slot ("BaseColorMap", "LayerMaskMap", ...) -> game path
    std::map<std::string, std::array<int, 2>> wrap;  // slot -> its sampler's NVN wrap modes u, v (0 clamp, 1 repeat,
                                                     // 6 mirrored repeat, 7 clamp to edge)
    std::map<std::string, std::string> options;   // shader options ("EnableAlphaTest" -> "True")
    std::map<std::string, float> floats;
    std::map<std::string, int> ints;              // ("ColorTableDivideNumber", "BaseColorIndex1"...)
    std::map<std::string, std::array<float, 4>> vec4s;
    std::map<std::string, int64_t> vec4_at;  // (byte offsets of the vec4 values in the .trmtr: edited in place)
    std::string file;  // the .trmtr
    std::array<float, 4> vec4(const std::string &k, std::array<float, 4> def) const {
        auto it = vec4s.find(k);
        return it == vec4s.end() ? def : it->second;
    }
    int integer(const std::string &k, int def) const {
        auto it = ints.find(k);
        return it == ints.end() ? def : it->second;
    }
    float num(const std::string &k, float def) const {
        auto it = floats.find(k);
        return it == floats.end() ? def : it->second;
    }
    bool option(const std::string &k) const {
        auto it = options.find(k);
        return it != options.end() && (it->second == "True" || it->second == "true");
    }
};

bool parse_materials(const Bytes &trmtr, const std::string &trmtr_path, std::vector<Material> &out, std::string &err);
// every material of a model (from all of its .trmtr files), by name
bool load_materials(Game &g, const std::string &trmdl, std::map<std::string, Material> &out, std::string &err);

}  // namespace ls
