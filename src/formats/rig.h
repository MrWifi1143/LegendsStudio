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

// Where a model's bones and motions are: its skeleton (the .trmdl's own; an Arceus character's part has none - the body
// skeleton of a character wearing it) and its motion set (<set>_base.tracr beside the model or in ../anm/ - Pokemon -
// else the character's motion folder, <dir>/<dir name>_base.tracr). Either can be given.
struct RigFiles {
    std::string skeleton, motions;
    std::string part_motions;  // (a part's own motion set: its own bones' motions - one looping state; Arceus
                               // cc/motion/<kind>/<name>/<name>_base.tracr, Z-A beside the model)
    std::string part;  // a part's own skeleton (Arceus dresses with a "cloth" bone, Z-A's clothes: palette offset > 0 -
                       // its joints from there in the body's palette): new bones go into it; skeleton is the body's
    std::vector<std::string> sets;  // every motion set to keep in step (motions first; a part several characters
                                    // wear: each one's - they share the body skeleton)
};
RigFiles rig_files(Game &g, const std::string &trmdl, const std::string &skeleton = "", const std::string &motions = "");
std::vector<std::string> motion_set_motions(Game &g, const std::string &tracr);  // (its .tranm files' game paths)
// the skeleton a model's blend indices count: the body's, with a part's own skeleton attached (its bones under the
// body bones they name, its joints at their palette slots - bones[].joint the slot); *part: the part's own, parsed
bool rig_skeleton(Game &g, const RigFiles &rf, Skeleton &out, Skeleton *part, std::string &err);
// A skeleton of its own for a part that had none (a new .trskl): part.bones its nodes (parent -1 + parent_name = a
// body bone; else one of its own by index), part.inverse_bind its joints - from part.palette_offset in the body's palette
bool make_part_skeleton(const Skeleton &part, Bytes &out, std::string &err);
// the .trmdl with its skeleton named (field 2 {0 file name}; a part that had none)
bool trmdl_with_skeleton(const Bytes &trmdl, const std::string &file_name, Bytes &out, std::string &err);
// (where a part's own skeleton starts in the body's palette when Studio makes one: Arceus outfits' slot, 137)
constexpr int kArceusPartPalette = 137;

// Arceus: a motion set of its own for a part that had none (after its skeleton was made: its own bones posed by it,
// e.g. a cape swaying) - like_model's part set copied (.tracr/.tracs/.tracp; .tracl with the part's nodes; .tracn
// without spring bones; its motions with rest tracks for the part's nodes) under cc/motion/<kind>/<name>/, and the
// set added (slot + .tracn) to every character in the character table that wears the part. Writes into the mod.
bool make_part_set(Game &g, const std::string &part_model, const std::string &like_model, std::vector<std::string> &notes,
                   std::string &err);
// (a part of the same kind - cc/model/<kind>/ - that characters list a motion set for: make_part_set's default like)
std::string like_part_model(Game &g, const std::string &part_model);

// the lowest palette slot another part worn on this body takes (its skeleton's offset; Arceus faces 72 - right after
// the body's 72 joints - Z-A faces ~164, clothes 204), *who its model; INT32_MAX: none - new body joints go below it
int palette_floor(Game &g, const std::string &body, std::string *who = nullptr);

// The model's motion layer config (<anm dir>/<model>_base.tracl, both games: {0 {0 [layer {1 name, 2 bone / material
// masks...}], 1, 2 [node names]}}) lists the skeleton's node names: motions only pose the nodes it names - a new bone
// missing from it stays at rest under its parent whatever its tracks say. Its list made the skeleton's (file order):
// the new list is appended to the file and the field pointed at it, everything else kept byte for byte.
// Returns false (out untouched) when the model has no .tracl.
bool tracl_with_nodes(Game &g, const std::string &tracr, const Bytes &skeleton_file, std::pair<std::string, Bytes> &out,
                      std::string &err);

// Every motion of the model given a track (its rest) for each bone the game's own skeleton doesn't have, the motion
// as the game has it otherwise: the files to write. (A model import with new bones does this, so no stock motion
// leaves a new bone without a track.)
// follow: a new bone -> the bone it moves with when that isn't its parent in the skeleton (Arceus's new bones hang from
// "origin"): that bone's motion is baked into its track, frame by frame
bool motions_with_new_bones(Game &g, const RigFiles &rf, const Bytes &skeleton_file,
                            std::vector<std::pair<std::string, Bytes>> &files, std::string &err,
                            const std::map<std::string, std::string> &follow = {});

// the motions a target names: a .tranm path, "all" (every motion of the model), or a part of their names
// ("defaultwait01_loop": the model's idles)
std::vector<std::string> motion_targets(Game &g, const RigFiles &rf, const std::string &target);
// A glTF animation made into each of those motions, against the model's skeleton (the mod's copy - with its new
// bones): the motion files to write (game path -> contents), notes
bool import_animation(Game &g, const RigFiles &rf, const GltfRig &rig, const AnimImportOptions &opt,
                      const std::vector<std::string> &targets, std::vector<std::pair<std::string, Bytes>> &files,
                      std::vector<std::string> &notes, std::string &err);

// NEW MOTIONS. A model's motions are named in its resource list (<model>_base.tracr {0 {0 [resource {0 name,
// 3 {0 {0 .tranm}, 1 {0 .tracm}, 2 {0 .traef}}}], 1 [blend groups]}}) and played by its state machine (_base.tracs
// {0 {0 [layer {0 "Base" / "eye01", 1 state}]}}; state {0 path, 1 kind (1 entry, 2 exit, 3 any), 3 motion {0 {0 resource
// name}, 1 speed ...}, 4 [transition {0 target path, 6 [condition {0 parameter, 1 op (4 ==), 2 type, 3 {0 value}}]}],
// 5 [states]}; parameters (once_action_int, ..._trigger) in _base.tracp).
// The resource list grown by a copy of resource like, named name, its .tranm file tranm (its other files like's)
bool tracr_add_motion(const Bytes &in, const std::string &like, const std::string &name, const std::string &tranm, Bytes &out,
                      std::string &err);
// the motion states whose path has state_part and that play clip_from ("": any) made to play clip_to: how many (b
// changed in place, or a longer name appended at its end)
int tracs_set_clip(Bytes &b, const std::string &state_part, const std::string &clip_from, const std::string &clip_to);
// the .tracr resources whose name has name_part made to play file (a .tranm beside the set) under their own names -
// for characters that play resources by name (scripts, facilities) rather than through the state machine: how many
int tracr_set_file(Bytes &b, const std::string &name_part, const std::string &file);
// (the states playing a clip: path -> clip, for listings)
std::vector<std::pair<std::string, std::string>> tracs_motion_states(const Bytes &b);
// the state machine's parameter routes: each transition that has conditions - from, to, "param == value" (op 4; other
// ops as "op N"; the value table's field 0, an int) - what a script sets to reach a state (Legends Lua n:anim / n:trigger)
struct TracsRoute {
    std::string from, to;
    std::vector<std::string> when;
};
std::vector<TracsRoute> tracs_routes(const Bytes &b);

// a model's files named (its .trmdl, meshes, buffers, skeleton, material file): reads take the mod's copies of them
void name_model_files(Game &g, const std::string &trmdl);

// the file's rig scaled (its translations, rest and animated) like an import's scale
void scale_rig(GltfRig &rig, float k);

// The motions of a model by its resource list (<anm dir>/<model>_base.tracr: Z-A beside the model, Arceus in ../anm/):
// their game paths
std::vector<std::string> model_motions(Game &g, const std::string &trmdl);

}  // namespace ls
