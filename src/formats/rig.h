// Rigging (both Legends games): skeletons with new bones, motions written from scratch, and glTF animations turned
// into the game's motions.
//   New bones go AFTER the skeleton's own nodes and joints, so every index the game's files hold (mesh blend
//   indices, parents, the mesh visibility nodes) stays as it was. A joint's inverse bind matrix is the inverse of its
//   bone's rest world matrix. Motions bind to bones BY NAME (each .tranm track names its bone): a motion without a
//   track for a new bone leaves it at its rest transform, under its (animated) parent.
//   Limits: blend indices are RGBA8 (format 22) in every game mesh, so a model has at most 256 joints; the most any
//   game model uses is 181 (Z-A) / 160 (Arceus).
#pragma once
#include <map>
#include <string>
#include <vector>

#include "../fb/raw.h"
#include "gltf.h"
#include "skeleton.h"

namespace ls {

constexpr int kMaxJoints = 256;

// shapes of the Trinity files for fb::raw_read
const fb::RawShape &trskl_shape();
const fb::RawShape &trmsh_shape();

// The skeleton file written again: the file's own nodes and joints as they are (rest transforms from sk), with the
// bones and joints sk has beyond the file's (add_bone's): the joints at the end, the nodes (new_bones_after_joints)
// right after the file's last bone with a joint - before its mesh / visibility nodes, the later nodes' indices (and
// parents) moved up - else at the end. (Read back, the bones come in the file's order.)
bool write_skeleton(const Skeleton &sk, Bytes &out, std::string &err, bool new_bones_after_joints = true);
// a new bone under parent (-1: none) whose rest world (model space) matrix is world; with a joint (skinnable: its
// inverse bind = the inverse of that rest) when joint. Returns its index
int add_bone(Skeleton &sk, const std::string &name, int parent, const float world[16], bool joint = true);
// each bone's rest world matrix (column-major 4x4, bones.size() * 16)
void rest_world(const Skeleton &sk, std::vector<float> &world);
// where new bones without a parent of their own go: "origin" (moves with the model, as its own mesh does), else
// the first root
int default_attach_bone(const Skeleton &sk);

// A .tranm from an Animation's tracks (an.file ignored): each track's scale, rotation and translation as one fixed
// value, one value per frame, or keyed (frames listed)
Bytes write_animation(const Animation &an);

// matrix <-> scale, rotation (quaternion xyzw / euler radians x then y then z, as .trskl rest rotations), translation
void mat_decompose(const float m[16], float s[3], float q[4], float t[3]);
void quat_to_euler_xyz(const float q[4], float r[3]);
void mat_compose(const float s[3], const float q[4], const float t[3], float m[16]);

struct AnimImportOptions {
    int anim = 0;              // the file's animation
    float fps = 0;             // frames per second (0: the replaced motion's, else 30)
    bool merge = false;        // the replaced motion's own tracks kept for the bones the file doesn't animate (its length
                               // and rate kept too: the file's animation loops over it - unless own_length)
    bool own_length = false;   // (merge) the file's length: the motion's own tracks loop over it instead
    int loops = -1;            // -1: as the replaced motion (else "loop" in the name)
    bool only_animated = true; // tracks only for the bones the file's animation has channels for (else every bone it maps)
    // the game's own skeleton's bone names: every OTHER bone (a new one) gets a track in every motion - the file's
    // values, else its rest - because a new bone a motion has no track for isn't left at its rest by the game (Arceus
    // posed untracked new bones wrongly: a custom model's untracked root / body came out turned and shifted)
    std::vector<std::string> game_bones;
};

// A glTF animation as a motion for the skeleton sk (bones matched by name; a bone "<name>_cm" made by a custom model
// import is preferred over the game's own <name>). Bones are retargeted through their rest poses: the file's bone
// axes (Blender turns them) don't need to match the game's. base: the motion being replaced (its fps / loop flag /
// tracks for merge), or null.
bool gltf_to_animation(const GltfRig &rig, const Skeleton &sk, const AnimImportOptions &opt, const Animation *base,
                       Animation &out, std::vector<std::string> &notes, std::string &err);

// The model's motion layer config (<anm dir>/<model>_base.tracl, both games: {0 {0 [layer {1 name, 2 bone / material
// masks...}], 1, 2 [node names]}}) lists the skeleton's node names: motions only pose the nodes it names - a new bone
// missing from it stays at rest under its parent whatever its tracks say. Its list made the skeleton's (file order):
// the new list is appended to the file and the field pointed at it, everything else kept byte for byte.
// Returns false (out untouched) when the model has no .tracl.
bool tracl_with_nodes(Game &g, const std::string &trmdl, const Bytes &skeleton_file, std::pair<std::string, Bytes> &out,
                      std::string &err);

// Every motion of the model given a track (its rest) for each bone the game's own skeleton doesn't have, the motion
// as the game has it otherwise: the files to write. (A model import with new bones does this, so no stock motion
// leaves a new bone without a track.)
// follow: a new bone -> the bone it moves with when that isn't its parent in the skeleton (Arceus's new bones hang from
// "origin"): that bone's motion is baked into its track, frame by frame
bool motions_with_new_bones(Game &g, const std::string &trmdl, const Bytes &skeleton_file,
                            std::vector<std::pair<std::string, Bytes>> &files, std::string &err,
                            const std::map<std::string, std::string> &follow = {});

// the motions a target names: a .tranm path, "all" (every motion of the model), or a part of their names
// ("defaultwait01_loop": the model's idles)
std::vector<std::string> motion_targets(Game &g, const std::string &trmdl, const std::string &target);
// A glTF animation made into each of those motions, against the model's skeleton (the mod's copy - with its new
// bones): the motion files to write (game path -> contents), notes
bool import_animation(Game &g, const std::string &trmdl, const GltfRig &rig, const AnimImportOptions &opt,
                      const std::vector<std::string> &targets, std::vector<std::pair<std::string, Bytes>> &files,
                      std::vector<std::string> &notes, std::string &err);

// a model's files named (its .trmdl, meshes, buffers, skeleton, material file): reads take the mod's copies of them
void name_model_files(Game &g, const std::string &trmdl);

// the file's rig scaled (its translations, rest and animated) like an import's scale
void scale_rig(GltfRig &rig, float k);

// The motions of a model by its resource list (<anm dir>/<model>_base.tracr: Z-A beside the model, Arceus in ../anm/):
// their game paths
std::vector<std::string> model_motions(Game &g, const std::string &trmdl);

}  // namespace ls
