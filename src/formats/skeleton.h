// Trinity skeletons and animations (both Legends games).
//   .trskl  {1 nodes: [{0 name, 1 transform {0 scale, 1 rotation (radians, applied x, then y, then z), 2 translation},
//            2 scale pivot, 3 rotation pivot, 4 parent index, 5 joint index}], 2 joints: [{0 segment scale
//            compensate, 1 influences skinning, 2 inverse bind matrix {0 x axis, 1 y axis, 2 z axis, 3 translation}}]}
//            (a mesh's blend indices are joint indices)
//   .tranm  {0 info {0 loops, 1 frames, 2 frame rate}, 1 {0 tracks: [{0 bone name, 1 / 2 scale, 3 / 4 rotation,
//            5 / 6 translation}]}}: each a union (type, table): 1 fixed {0 value}, 2 every frame {0 [values]},
//            3 keyed {0 [u16 frame], 1 [values]}, 4 keyed {0 [u8 frame], 1 [values]}. Vectors are 3 floats;
//            rotations 3 u16 packing a quaternion (the largest component left out: its index in bits 0-1, bit 2
//            negating the whole, the other three 15 bits each, n * (pi/2) / 32767 - pi/4).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct Bone {
    std::string name;
    int parent = -1, joint = -1;
    std::string parent_name;  // (a part's skeleton: the bone of the body it hangs from, when its parent isn't its own)
    float s[3] = {1, 1, 1}, r[3] = {0, 0, 0}, t[3] = {0, 0, 0};
    int64_t at[3] = {-1, -1, -1};  // byte offsets of the scale / rotation / translation in the .trskl (-1: absent)
};

struct Skeleton {
    std::vector<Bone> bones;
    std::vector<std::vector<float>> inverse_bind;  // per joint, column-major 4x4
    std::vector<int> joint_bone;                    // joint -> bone
    Bytes file;                                     // (edits of the rest pose go here)
    int palette_offset = 0;  // a part's skeleton (Z-A's customisable clothes, hair, faces): where its joints start in
                             // the body's palette (its mesh's blend indices count the body's joints first)
    bool parse(const Bytes &data, std::string &err);
    int find(const std::string &name) const;
    void set_rest(int bone, const float s[3], const float r[3], const float t[3]);  // (into file too)
    // a part's skeleton added to this one (the body): its bones under theirs, its joints from its palette offset
    void attach(const Skeleton &part);
};

struct VecTrack {
    std::vector<uint16_t> frames;  // empty: one value per frame (or a single fixed value)
    std::vector<float> v;          // xyz ...
    uint8_t type = 0;              // as the file had it (1-4; 0 made here: rig.cpp writes it keyed, as the games' own)
};
struct RotTrack {
    std::vector<uint16_t> frames;
    std::vector<float> q;          // xyzw ...
    std::vector<int64_t> at;       // byte offset of each packed value in the .tranm (keyed and fixed tracks)
    uint8_t type = 0;
};
struct BoneTrack {
    std::string bone;
    VecTrack s, t;
    RotTrack r;
    bool has_s = false, has_r = false, has_t = false;
};

struct Animation {
    std::string name;
    uint32_t frames = 0, fps = 30;
    bool loops = false;
    std::vector<BoneTrack> tracks;
    Bytes file;
    bool parse(const Bytes &data, std::string &err);
    // a keyed rotation value changed: re-packed in place (true when the file held it)
    bool set_rotation_key(int track, size_t key, const float q[4]);
    // every stored rotation of a track turned by dq (in the bone's own space: q * dq); returns the keys changed
    int turn(int track, const float dq[4]);
    int find(const std::string &bone) const {
        for (size_t i = 0; i < tracks.size(); i++) if (tracks[i].bone == bone) return (int)i;
        return -1;
    }
};

void quat_unpack(uint16_t x, uint16_t y, uint16_t z, float q[4]);
void quat_pack(const float q[4], uint16_t out[3]);
void quat_mul(const float a[4], const float b[4], float out[4]);
void quat_from_euler_xyz(const float r[3], float q[4]);  // radians: x, then y, then z

// The pose at frame f (fractional): each bone's world matrix (column-major 4x4); anim null: the rest pose
void evaluate_pose(const Skeleton &sk, const Animation *anim, float frame, std::vector<float> &world);
// Per joint skin matrices (world * inverse bind) from a pose
void skin_matrices(const Skeleton &sk, const std::vector<float> &world, std::vector<float> &skin);

}  // namespace ls
