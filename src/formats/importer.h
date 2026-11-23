// The custom model importer: a mesh from glTF / GLB / OBJ put in place of an existing game model's geometry. The
// model keeps its files, skeleton, materials and vertex layout; every LOD's .trmsh / .trmbf is rebuilt with the
// imported triangles.
//   - imported meshes go to the shape with the same name (as exported: "<model>_body_mesh_shape"; Blender's ".001"
//     endings and "_lodN" ignored), anything else to the model's biggest shape; shapes nothing goes to are emptied
//     (or kept, keep_unmatched)
//   - within a shape, to the part using the material of the same name, else its first part
//   - skin weights by joint name (the skeleton's bone, or its nearest parent that is a joint); an unskinned mesh on
//     a skinned shape follows the joint nearest each vertex
//   - new bones (ImportOptions::bones, formats/rig.h): the skeleton (.trskl) written with them after its own; the
//     shapes' influence lists name the joints they now use
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "gltf.h"

namespace ls {

struct ImportOptions {
    float scale = 1;
    bool keep_unmatched = false;
    // the file's joints: 0 matched to the game skeleton's bones by name (others' weights go to the nearest joint),
    // 1 those the skeleton lacks ADDED as new bones (under their parent in the file, else "origin"), 2 its own
    // skeleton: every joint a new bone (a fully custom model; the game's bones stay, unused, for what the game looks up
    // by name - a name the game already has gets "_cm")
    int bones = 0;
    std::string attach;     // (new bones without a parent of their own: under this bone; "" = "origin", else the root)
    std::string skeleton, motions;  // (formats/rig.h RigFiles: "" = found - an Arceus character part's body / motion set)
    bool shared_body = false;       // (new bones for a part with no skeleton of its own: into the shared body anyway)
    bool no_new_part = false;       // (Arceus: refuse instead of giving such a part a skeleton of its own)
    int flat_new = -1;      // new bones only right under the game's own bones (1), chained as in the file (0), -1: as the
                            // game needs it - flat in Arceus (it poses new-under-new bones wrongly), chained in Z-A
    // a material no part of the shape uses gets a part of its own (its triangles drawn with that material - the
    // .trmtr must have it: interior.h clones the base's materials for a room's), instead of going to the first part
    bool new_parts = false;
    bool drop_unused = false;  // (with new_parts: the shape's own parts nothing went to left out of the mesh, not kept as an empty draw)
    bool textures = false;  // the file's base colour images (PNG) as the materials' colour maps (their layer masks
                            // cleared, normal maps flat and occlusion white: those were painted for the game's uvs)
};

struct ImportResult {
    std::vector<std::pair<std::string, Bytes>> files;  // game path -> new contents
    std::vector<std::string> notes;
    // (Arceus: the part got a skeleton of its own - once the files are in the mod, it needs a motion set of its own
    // listed for its characters (rig.h make_part_set): without one the game hangs at the title)
    bool needs_part_set = false;
};
// after an import's files are written: what it still needs (the new part's motion set), into the mod
bool finish_import(Game &g, const std::string &trmdl, const ImportResult &r, std::vector<std::string> &notes, std::string &err);

bool import_model(Game &g, const std::string &trmdl, const ImportScene &in, const ImportOptions &opt, ImportResult &out,
                  std::string &err);

}  // namespace ls
