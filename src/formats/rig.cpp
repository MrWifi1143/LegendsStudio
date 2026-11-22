#include "rig.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include "../fb/flatbuf.h"
#include "../fb/grow.h"
#include "level.h"
#include "meshio.h"
#include "model.h"
#include "npc.h"

namespace ls {

// ---- shapes ----
//   .trskl {1 [node {0 name, 1 transform {0 scale, 1 rotation, 2 translation}, 2 scale pivot, 3 rotation pivot,
//           4 parent, 5 joint, 6 effect node (string; a Z-A part's body bone), 7 / 8 (u32)}], 2 [joint {0 u8, 1 u8,
//           2 inverse bind {0 x axis, 1 y axis, 2 z axis, 3 translation}}], 3 [constraint {0 name, 1, 2 bones,
//           3 kind ("TwistBend"; Z-A "CurveBlend"), 5 vec3, 6 quaternion (Arceus), Z-A: 7 [f32] curve, 8 / 9 / 10
//           channels ("rotate", "translate"), 11 / 13 / 17-20 small ints, 14-16 vec3}] (characters' bodies),
//           4 palette offset (a part's)}
//   .trmsh {1 [shape (meshio.h) ... 11 [] / 14 [] (always empty)], 2 buffer file}

const fb::RawShape &trskl_shape() {
    static fb::RawShape s = [] {
        fb::RawShape node, joint, cons;
        node.str(0).tab(1).str(6);
        joint.tab(2);
        cons.str(0).str(1).str(2).str(3).elems(7, 4).str(8).str(9).str(10);  // (Z-A characters' bodies: 7 a curve, f32s)
        fb::RawShape r;
        r.tabs(1, node).tabs(2, joint).tabs(3, cons);
        return r;
    }();
    return s;
}

const fb::RawShape &trmsh_shape() {
    static fb::RawShape s = [] {
        fb::RawShape layout, part, shape;
        layout.tabs(0).tabs(1);
        part.str(3);
        shape.str(0).tab(1).tabs(3, layout).tabs(4, part).tabs(10).elems(11, 4).str(12).elems(14, 4);
        fb::RawShape r;
        r.tabs(1, shape).str(2);
        return r;
    }();
    return s;
}

// ---- matrices ----

static void quat_to_rows(const float q[4], float R[9]) {  // row-major rotation
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float v[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                  2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                  2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)};
    std::memcpy(R, v, sizeof v);
}

static void rows_to_quat(const float R[9], float q[4]) {
    float tr = R[0] + R[4] + R[8];
    if (tr > 0) {
        float s = std::sqrt(tr + 1) * 2;
        q[3] = s / 4, q[0] = (R[7] - R[5]) / s, q[1] = (R[2] - R[6]) / s, q[2] = (R[3] - R[1]) / s;
    } else if (R[0] > R[4] && R[0] > R[8]) {
        float s = std::sqrt(1 + R[0] - R[4] - R[8]) * 2;
        q[3] = (R[7] - R[5]) / s, q[0] = s / 4, q[1] = (R[1] + R[3]) / s, q[2] = (R[2] + R[6]) / s;
    } else if (R[4] > R[8]) {
        float s = std::sqrt(1 + R[4] - R[0] - R[8]) * 2;
        q[3] = (R[2] - R[6]) / s, q[0] = (R[1] + R[3]) / s, q[1] = s / 4, q[2] = (R[5] + R[7]) / s;
    } else {
        float s = std::sqrt(1 + R[8] - R[0] - R[4]) * 2;
        q[3] = (R[3] - R[1]) / s, q[0] = (R[2] + R[6]) / s, q[1] = (R[5] + R[7]) / s, q[2] = s / 4;
    }
    float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) q[i] = l > 0 ? q[i] / l : (i == 3);
}

void mat_compose(const float s[3], const float q[4], const float t[3], float m[16]) {
    float R[9];
    quat_to_rows(q, R);
    mat_identity(m);
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) m[c * 4 + r] = R[r * 3 + c] * s[c];
    m[12] = t[0], m[13] = t[1], m[14] = t[2];
}

void mat_decompose(const float m[16], float s[3], float q[4], float t[3]) {
    for (int c = 0; c < 3; c++) s[c] = std::sqrt(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] + m[c * 4 + 2] * m[c * 4 + 2]);
    float det = m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
    if (det < 0) s[0] = -s[0];  // (a mirror: one axis flipped)
    float R[9];
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) R[r * 3 + c] = std::fabs(s[c]) > 1e-12f ? m[c * 4 + r] / s[c] : (r == c);
    rows_to_quat(R, q);
    t[0] = m[12], t[1] = m[13], t[2] = m[14];
}

// R = Rz Ry Rx (x, then y, then z): R[6] = -sin y, R[7] = cos y sin x, R[8] = cos y cos x, R[3] = cos y sin z,
// R[0] = cos y cos z
void quat_to_euler_xyz(const float q[4], float r[3]) {
    float R[9];
    quat_to_rows(q, R);
    float sy = std::clamp(-R[6], -1.0f, 1.0f);
    r[1] = std::asin(sy);
    if (std::fabs(sy) < 0.99999f) {
        r[0] = std::atan2(R[7], R[8]);
        r[2] = std::atan2(R[3], R[0]);
    } else {  // (gimbal lock: z folded into x)
        r[0] = std::atan2(-R[5], R[4]);
        r[2] = 0;
    }
}

// ---- skeletons ----

void rest_world(const Skeleton &sk, std::vector<float> &world) { evaluate_pose(sk, nullptr, 0, world); }

int default_attach_bone(const Skeleton &sk) {
    int o = sk.find("origin");
    if (o >= 0) return o;
    for (size_t i = 0; i < sk.bones.size(); i++) if (sk.bones[i].parent < 0) return (int)i;
    return -1;
}

int add_bone(Skeleton &sk, const std::string &name, int parent, const float world[16], bool joint) {
    std::vector<float> rw;
    rest_world(sk, rw);
    float local[16], pinv[16];
    if (parent >= 0 && mat_invert(&rw[(size_t)parent * 16], pinv)) mat_mul(pinv, world, local);
    else std::memcpy(local, world, 64), parent = parent >= 0 ? parent : -1;
    Bone b;
    b.name = name, b.parent = parent;
    float q[4];
    mat_decompose(local, b.s, q, b.t);
    quat_to_euler_xyz(q, b.r);
    if (joint) {
        // the inverse of the rest world as the game will build it (from the stored scale / euler / translation)
        float qe[4], l2[16], w2[16], ib[16];
        quat_from_euler_xyz(b.r, qe);
        mat_compose(b.s, qe, b.t, l2);
        if (parent >= 0) mat_mul(&rw[(size_t)parent * 16], l2, w2);
        else std::memcpy(w2, l2, 64);
        if (!mat_invert(w2, ib)) mat_identity(ib);
        b.joint = (int)sk.inverse_bind.size();
        sk.inverse_bind.emplace_back(ib, ib + 16);
        sk.joint_bone.push_back((int)sk.bones.size());
    }
    sk.bones.push_back(b);
    return (int)sk.bones.size() - 1;
}

static fb::NodeP vec3_table(const float a[3], const float b[3], const float c[3]) {
    fb::NodeP t = fb::node();
    t->scalar(0, a, 12, 4).scalar(1, b, 12, 4).scalar(2, c, 12, 4);
    return t;
}

bool write_skeleton(const Skeleton &sk, Bytes &out, std::string &err, bool new_bones_after_joints) {
    fb::Table root = fb::Table::root(fb::Buf{sk.file.data(), sk.file.size()});
    if (!root.ok) { err = "not a skeleton"; return false; }
    uint32_t n0 = root.vec(1).count, j0 = root.vec(2).count;
    if (sk.bones.size() < n0 || sk.inverse_bind.size() < j0) { err = "the skeleton lost bones (only adding is supported)"; return false; }
    if (sk.inverse_bind.size() > (size_t)kMaxJoints) {
        err = std::to_string(sk.inverse_bind.size()) + " joints: blend indices are bytes, a model can have at most " + std::to_string(kMaxJoints);
        return false;
    }
    fb::NodeP r = fb::raw_read(root, trskl_shape());
    fb::Field *nodes = fb::raw_field(*r, 1), *joints = fb::raw_field(*r, 2);
    if (!nodes || !joints) { err = "not a skeleton"; return false; }
    // the file's own nodes: rest transforms as sk has them (set_rest edits)
    for (uint32_t i = 0; i < n0 && i < nodes->tables.size(); i++) {
        const Bone &b = sk.bones[i];
        fb::Field f;
        f.kind = fb::Field::Table, f.id = 1, f.table = vec3_table(b.s, b.r, b.t);
        fb::raw_set(*nodes->tables[i], f);
    }
    // new nodes go right after the file's last bone that has a joint - before the mesh and visibility nodes the
    // skeletons end with; later nodes (and parents pointing at them) move up
    size_t at = n0;
    if (new_bones_after_joints) {
        at = 0;
        for (size_t i = 0; i < n0; i++) if (sk.bones[i].joint >= 0) at = i + 1;
        for (size_t i = n0; i < sk.bones.size(); i++)  // (never before a parent of theirs)
            if (sk.bones[i].parent >= 0 && sk.bones[i].parent < (int)n0) at = std::max(at, (size_t)sk.bones[i].parent + 1);
    }
    size_t k = sk.bones.size() - n0;
    auto file_index = [&](int i) -> int {
        if (i < 0) return i;
        if ((size_t)i < at) return i;
        if ((size_t)i < n0) return i + (int)k;
        return (int)at + (i - (int)n0);
    };
    if (k && at < n0)
        for (uint32_t i = 0; i < n0 && i < nodes->tables.size(); i++)
            if (fb::Field *pf = fb::raw_field(*nodes->tables[i], 4); pf && pf->kind == fb::Field::Scalar && pf->raw.size() >= 4) {
                int32_t v;
                std::memcpy(&v, pf->raw.data(), 4);
                v = file_index(v);
                std::memcpy(pf->raw.data(), &v, 4);
            }
    static const float zero[3] = {0, 0, 0};
    std::vector<fb::NodeP> added;
    for (size_t i = n0; i < sk.bones.size(); i++) {
        const Bone &b = sk.bones[i];
        if (b.parent >= (int)i) { err = "bone " + b.name + ": its parent comes after it"; return false; }
        fb::NodeP n = fb::node();
        int32_t parent = file_index(b.parent);
        n->string(0, b.name).table(1, vec3_table(b.s, b.r, b.t)).scalar(2, zero, 12, 4).scalar(3, zero, 12, 4);
        if (b.parent >= 0 || !b.parent_name.empty()) n->scalar(4, &parent, 4, 4);  // (a part's: -1, its parent named)
        if (b.joint >= 0) n->scalar(5, &b.joint, 4, 4);
        n->string(6, b.parent_name);
        // (the node kind fields some skeletons have, 7 / 8: as the parent's - a part's node under a body bone: as
        // the part's first node)
        int like = b.parent, top = (int)i;
        while (like >= (int)n0) top = like, like = sk.bones[(size_t)like].parent;  // (a new bone under new bones: as the chain's)
        if (like < 0 && !sk.bones[(size_t)top].parent_name.empty() && n0) like = 0;
        if (like >= 0 && (size_t)like < nodes->tables.size())
            for (int id : {7, 8})
                if (fb::Field *pf = fb::raw_field(*nodes->tables[(size_t)like], id); pf && pf->kind == fb::Field::Scalar) n->fields.push_back(*pf);
        added.push_back(n);
    }
    nodes->tables.insert(nodes->tables.begin() + (long)at, added.begin(), added.end());
    for (size_t j = j0; j < sk.inverse_bind.size(); j++) {
        // flags as the joint of the bone's parent has them (else both on, as most joints)
        uint8_t f0 = 1, f1 = 1;
        int b = j < sk.joint_bone.size() ? sk.joint_bone[j] : -1;
        int p = b >= 0 ? sk.bones[(size_t)b].parent : -1;
        while (p >= 0 && sk.bones[(size_t)p].joint < 0) p = sk.bones[(size_t)p].parent;
        if (p >= 0 && sk.bones[(size_t)p].joint < (int)j0) {
            fb::Table jt = root.vec(2).table((uint32_t)sk.bones[(size_t)p].joint);
            f0 = jt.scalar<uint8_t>(0, 1), f1 = jt.scalar<uint8_t>(1, 1);
        }
        const std::vector<float> &M = sk.inverse_bind[j];
        fb::NodeP m = fb::node();
        for (int c = 0; c < 4; c++) {
            float col[3] = {M[c * 4], M[c * 4 + 1], M[c * 4 + 2]};
            m->scalar(c, col, 12, 4);
        }
        fb::NodeP jn = fb::node();
        jn->u8(0, f0).u8(1, f1).table(2, m);
        joints->tables.push_back(jn);
    }
    out = fb::build(*r);
    return true;
}

bool make_part_skeleton(const Skeleton &part, Bytes &out, std::string &err) {
    if (part.bones.empty() || part.inverse_bind.empty()) { err = "no bones for the part's skeleton"; return false; }
    static const float zero[3] = {0, 0, 0};
    std::vector<fb::NodeP> nodes, joints;
    for (size_t i = 0; i < part.bones.size(); i++) {
        const Bone &b = part.bones[i];
        int32_t parent = b.parent, joint = b.joint;
        fb::NodeP n = fb::node();
        n->string(0, b.name).table(1, vec3_table(b.s, b.r, b.t)).scalar(2, zero, 12, 4).scalar(3, zero, 12, 4);
        n->scalar(4, &parent, 4, 4);
        if (joint >= 0) n->scalar(5, &joint, 4, 4);
        n->string(6, b.parent_name).u32(7, 2);  // (kind 2: as the game's part nodes - a "cloth", a face's)
        nodes.push_back(n);
    }
    for (const std::vector<float> &M : part.inverse_bind) {
        fb::NodeP m = fb::node();
        for (int c = 0; c < 4; c++) {
            float col[3] = {M[(size_t)c * 4], M[(size_t)c * 4 + 1], M[(size_t)c * 4 + 2]};
            m->scalar(c, col, 12, 4);
        }
        fb::NodeP jn = fb::node();
        jn->u8(0, 1).u8(1, 1).table(2, m);
        joints.push_back(jn);
    }
    fb::NodeP r = fb::node();
    r->tables(1, nodes).tables(2, joints).tables(3, {}).u32(4, (uint32_t)part.palette_offset);
    out = fb::build(*r);
    return true;
}

bool trmdl_with_skeleton(const Bytes &trmdl, const std::string &file_name, Bytes &out, std::string &err) {
    // .trmdl {1 [mesh {0 file}], 2 skeleton {0 file}, 3 [material files], 4 [lod {0 [{0 u32 mesh}], 1 kind}],
    //         5 bounds {0 min, 1 max}, 6 sphere}
    fb::Table root = fb::Table::root(fb::Buf{trmdl.data(), trmdl.size()});
    if (!root.ok) { err = "not a model file"; return false; }
    fb::RawShape mesh, skel, lod, entry, bounds, r;
    mesh.str(0), skel.str(0), lod.tabs(0, entry).str(1);
    r.tabs(1, mesh).tab(2, skel).strs(3).tabs(4, lod).tab(5, bounds);
    fb::NodeP n = fb::raw_read(root, r);
    fb::NodeP sk = fb::node();
    sk->string(0, file_name);
    fb::Field f;
    f.kind = fb::Field::Table, f.id = 2, f.table = sk;
    fb::raw_set(*n, f);
    out = fb::build(*n);
    return true;
}

// ---- motions ----

// a channel's keys: as the file had them (type 1-4), else (made here) keyed at every frame with byte frame numbers
// (type 4) as the games' own motions mostly are - up to 256 frames, then 16-bit ones (type 3)
static void keyed_frames(size_t n, uint8_t file_type, const std::vector<uint16_t> &frames, std::vector<uint16_t> &out, uint8_t &type) {
    out = frames;
    if (file_type == 2 && frames.empty()) { type = 2; return; }
    if (out.empty())
        for (size_t i = 0; i < n; i++) out.push_back((uint16_t)i);
    uint16_t last = out.empty() ? 0 : out.back();
    type = file_type == 3 || last > 255 ? 3 : 4;
}

static void put_frames(fb::WNode &t, uint8_t type, const std::vector<uint16_t> &fr) {
    if (type == 3) t.elems(0, (const uint8_t *)fr.data(), fr.size(), 2, 2);
    else {
        std::vector<uint8_t> b(fr.begin(), fr.end());
        t.elems(0, b.data(), b.size(), 1, 1);
    }
}

static fb::NodeP vec_channel(const VecTrack &tr, uint8_t &type) {
    fb::NodeP t = fb::node();
    size_t n = tr.v.size() / 3;
    if (n <= 1) {
        float v[3] = {0, 0, 0};
        if (n) std::memcpy(v, tr.v.data(), 12);
        type = 1;
        t->scalar(0, v, 12, 4);
        return t;
    }
    std::vector<uint16_t> fr;
    keyed_frames(n, tr.type, tr.frames, fr, type);
    if (type == 2) t->elems(0, (const uint8_t *)tr.v.data(), n, 12, 4);
    else put_frames(*t, type, fr), t->elems(1, (const uint8_t *)tr.v.data(), n, 12, 4);
    return t;
}

static fb::NodeP rot_channel(const RotTrack &tr, uint8_t &type) {
    fb::NodeP t = fb::node();
    size_t n = tr.q.size() / 4;
    std::vector<uint16_t> packed(std::max<size_t>(n, 1) * 3);
    if (!n) {
        const float id[4] = {0, 0, 0, 1};
        quat_pack(id, packed.data());
    }
    for (size_t i = 0; i < n; i++) quat_pack(&tr.q[i * 4], &packed[i * 3]);
    if (n <= 1) {
        type = 1;
        t->scalar(0, packed.data(), 6, 2);
        return t;
    }
    std::vector<uint16_t> fr;
    keyed_frames(n, tr.type, tr.frames, fr, type);
    if (type == 2) t->elems(0, (const uint8_t *)packed.data(), n, 6, 2);
    else put_frames(*t, type, fr), t->elems(1, (const uint8_t *)packed.data(), n, 6, 2);
    return t;
}

Bytes write_animation(const Animation &an) {
    fb::NodeP info = fb::node();
    info->u32(0, an.loops ? 1 : 0).u32(1, an.frames).u32(2, an.fps);
    std::vector<fb::NodeP> tracks;
    for (const BoneTrack &bt : an.tracks) {
        fb::NodeP t = fb::node();
        uint8_t ts = 1, tr = 1, tt = 1;
        VecTrack s1 = bt.s;
        if (!bt.has_s || s1.v.empty()) s1.v = {1, 1, 1}, s1.frames.clear();
        fb::NodeP s = vec_channel(s1, ts), r = rot_channel(bt.r, tr), tl = vec_channel(bt.t, tt);
        t->string(0, bt.bone).u8(1, ts).table(2, s).u8(3, tr).table(4, r).u8(5, tt).table(6, tl);
        tracks.push_back(t);
    }
    fb::NodeP body = fb::node();
    body->tables(0, tracks);
    fb::WNode root;
    root.table(0, info).table(1, body);
    return fb::build(root);
}

// ---- glTF animations ----

namespace {

struct BoneSample {  // one bone's values over the frames
    std::vector<float> s, q, t;
};

std::string strip_blender(std::string n) {  // "tail.001" -> "tail"
    size_t d = n.rfind('.');
    if (d != std::string::npos && d + 1 < n.size() && std::all_of(n.begin() + (long)d + 1, n.end(), ::isdigit)) n.resize(d);
    return n;
}

void collapse(std::vector<float> &v, int comps, float eps) {  // all frames the same: one value
    size_t n = v.size() / (size_t)comps;
    for (size_t i = 1; i < n; i++)
        for (int c = 0; c < comps; c++)
            if (std::fabs(v[i * (size_t)comps + (size_t)c] - v[(size_t)c]) > eps) return;
    v.resize((size_t)comps);
}

}  // namespace

bool gltf_to_animation(const GltfRig &rig, const Skeleton &sk, const AnimImportOptions &opt, const Animation *base,
                       Animation &out, std::vector<std::string> &notes, std::string &err) {
    if (opt.anim < 0 || opt.anim >= (int)rig.anims.size()) { err = "the file has no animation #" + std::to_string(opt.anim); return false; }
    const GltfAnimation &ga = rig.anims[(size_t)opt.anim];
    size_t nb = sk.bones.size(), ng = rig.nodes.size();
    // game bone -> file node (a custom model's "<name>_cm" first)
    std::vector<int> gnode(nb, -1);
    std::map<std::string, int> by_name;
    for (size_t i = 0; i < ng; i++) by_name.emplace(strip_blender(rig.nodes[i].name), (int)i);
    for (size_t b = 0; b < nb; b++) {
        const std::string &n = sk.bones[b].name;
        std::string plain = n.size() > 3 && !n.compare(n.size() - 3, 3, "_cm") ? n.substr(0, n.size() - 3) : n;
        auto it = by_name.find(plain);
        if (it == by_name.end()) continue;
        if (plain != n || sk.find(n + "_cm") < 0) gnode[b] = it->second;  // (n has a custom twin: the twin takes the node)
    }
    std::set<int> animated;  // (nodes the animation moves: a channel whose values leave the rest - exporters key every bone)
    for (const GltfChannel &c : ga.channels) {
        const GltfRigNode &nd = rig.nodes[(size_t)c.node];
        const float *rest = c.path == 0 ? nd.t : c.path == 1 ? nd.r : nd.s;
        int k = c.path == 1 ? 4 : 3;
        size_t stride = (size_t)k * (c.interp == 2 ? 3 : 1), mid = c.interp == 2 ? (size_t)k : 0;
        for (size_t i = 0; i < c.times.size() && !animated.count(c.node); i++) {
            const float *v = &c.values[i * stride + mid];
            if (k == 4) {
                float d = v[0] * rest[0] + v[1] * rest[1] + v[2] * rest[2] + v[3] * rest[3];
                if (std::fabs(d) < 0.99999f) animated.insert(c.node);
            } else
                for (int q = 0; q < 3; q++) if (std::fabs(v[q] - rest[q]) > 1e-4f * std::max(1.0f, std::fabs(rest[q]))) animated.insert(c.node);
        }
    }
    std::vector<bool> driven(nb, false), is_new(nb, false);
    int ndriven = 0;
    for (size_t b = 0; b < nb; b++) {
        is_new[b] = !opt.game_bones.empty() && sk.bones[b].joint >= 0 &&
                    std::find(opt.game_bones.begin(), opt.game_bones.end(), sk.bones[b].name) == opt.game_bones.end();
        if (gnode[b] >= 0 && (!opt.only_animated || animated.count(gnode[b]) || is_new[b])) driven[b] = true, ndriven++;
    }
    if (!ndriven) { err = "none of the animation's bones are in the skeleton (names must match)"; return false; }
    std::set<int> used;
    for (size_t b = 0; b < nb; b++) if (driven[b]) used.insert(gnode[b]);
    std::vector<std::string> unmatched;
    for (int n : animated)
        if (!used.count(n) && rig.nodes[(size_t)n].joint) unmatched.push_back(rig.nodes[(size_t)n].name);
    // timing
    float dur = std::max(0.0f, ga.end - ga.start);
    out = Animation();
    out.name = ga.name;
    out.fps = opt.fps > 0 ? (uint32_t)std::lround(opt.fps) : base ? base->fps : 30;
    if (!out.fps) out.fps = 30;
    bool keep_len = opt.merge && base && !opt.own_length;
    if (keep_len) out.fps = base->fps, out.frames = base->frames;
    else out.frames = (uint32_t)std::max(1L, std::lround(dur * (float)out.fps)) + 1;
    std::string lname = ga.name;
    for (char &c : lname) c = (char)std::tolower((unsigned char)c);
    out.loops = opt.loops >= 0 ? opt.loops != 0 : base ? base->loops : lname.find("loop") != std::string::npos;
    // rest poses and the per-bone offsets between the file's bone frames and the game's
    std::vector<float> rw;
    rest_world(sk, rw);
    std::vector<std::array<float, 16>> C(nb), Cinv(nb);
    for (size_t b = 0; b < nb; b++) {
        if (gnode[b] < 0) continue;
        float gi[16];
        if (!mat_invert(rig.nodes[(size_t)gnode[b]].world, gi)) mat_identity(gi);
        mat_mul(gi, &rw[b * 16], C[b].data());
        if (!mat_invert(C[b].data(), Cinv[b].data())) mat_identity(Cinv[b].data());
    }
    std::vector<int> base_track(nb, -1);
    if (base)
        for (size_t k = 0; k < base->tracks.size(); k++)
            if (int b = sk.find(base->tracks[k].bone); b >= 0) base_track[(size_t)b] = (int)k;
    std::vector<BoneSample> smp(nb);
    std::vector<float> gw(ng * 16), gl(ng * 16), world(nb * 16);
    for (uint32_t f = 0; f < out.frames; f++) {
        float time = ga.start + (float)f / (float)out.fps;
        if (keep_len && dur > 0) time = ga.start + std::fmod((float)f / (float)out.fps, dur);
        time = std::min(time, ga.end);
        // the file's pose
        std::vector<char> done(ng, 0);
        std::function<void(size_t)> solve = [&](size_t i) {
            if (done[i]) return;
            done[i] = 1;
            float t[3], q[4], s[3];
            rig.local_at((int)i, opt.anim, time, t, q, s);
            mat_compose(s, q, t, &gl[i * 16]);
            int p = rig.nodes[i].parent;
            if (p >= 0) {
                solve((size_t)p);
                mat_mul(&gw[(size_t)p * 16], &gl[i * 16], &gw[i * 16]);
            } else std::memcpy(&gw[i * 16], &gl[i * 16], 64);
        };
        for (size_t i = 0; i < ng; i++) solve(i);
        // the game's pose, parents first
        for (size_t b = 0; b < nb; b++) {
            const Bone &bo = sk.bones[b];
            int p = bo.parent;
            float local[16];
            if (driven[b]) {
                int g = gnode[b], gp = rig.nodes[(size_t)g].parent;
                int fp = -1;  // (the game's bone that is its parent in the file - not always its parent in the skeleton:
                              // Arceus's new bones hang from "origin", their motion relative to it)
                for (size_t k = 0; gp >= 0 && k < b && fp < 0; k++) if (gnode[k] == gp) fp = (int)k;
                if (fp >= 0) {  // the local motion under that bone carried over, then put under the skeleton's parent
                    float tmp[16], lc[16];
                    mat_mul(Cinv[(size_t)fp].data(), &gl[(size_t)g * 16], tmp);
                    mat_mul(tmp, C[b].data(), lc);
                    if (fp == p) std::memcpy(local, lc, 64);
                    else {
                        float wb[16], pinv[16];
                        mat_mul(&world[(size_t)fp * 16], lc, wb);
                        if (p >= 0 && mat_invert(&world[(size_t)p * 16], pinv)) mat_mul(pinv, wb, local);
                        else std::memcpy(local, wb, 64);
                    }
                } else {  // else through the world: where the file has the bone
                    float w[16], pinv[16];
                    mat_mul(&gw[(size_t)g * 16], C[b].data(), w);
                    if (p >= 0 && mat_invert(&world[(size_t)p * 16], pinv)) mat_mul(pinv, w, local);
                    else std::memcpy(local, w, 64);
                }
                float s[3], q[4], t[3];
                mat_decompose(local, s, q, t);
                BoneSample &bs = smp[b];
                if (!bs.q.empty()) {  // (the same hemisphere as the frame before: no flips)
                    const float *pq = &bs.q[bs.q.size() - 4];
                    if (pq[0] * q[0] + pq[1] * q[1] + pq[2] * q[2] + pq[3] * q[3] < 0) for (float &x : q) x = -x;
                }
                bs.s.insert(bs.s.end(), s, s + 3), bs.q.insert(bs.q.end(), q, q + 4), bs.t.insert(bs.t.end(), t, t + 3);
            } else {
                float s[3], q[4], t[3];
                std::memcpy(s, bo.s, 12), std::memcpy(t, bo.t, 12);
                quat_from_euler_xyz(bo.r, q);
                if (opt.merge && base && base_track[b] >= 0) {
                    // (the replaced motion's own value at this frame)
                    Animation one;
                    one.tracks.push_back(base->tracks[(size_t)base_track[b]]);
                    Skeleton s1;
                    s1.bones.push_back(bo);
                    s1.bones[0].parent = -1, s1.bones[0].name = base->tracks[(size_t)base_track[b]].bone;
                    std::vector<float> w1;
                    float bf = (float)f;
                    if (!keep_len) {  // (the motion's own frame at this time: looping when it loops)
                        bf = (float)f / (float)out.fps * (float)base->fps;
                        float period = (float)std::max<uint32_t>(base->frames, 2) - 1;
                        bf = base->loops ? std::fmod(bf, period) : std::min(bf, period);
                    }
                    evaluate_pose(s1, &one, bf, w1);
                    mat_decompose(w1.data(), s, q, t);
                    if (!keep_len) {  // (kept: its values at the new frames)
                        BoneSample &bs = smp[b];
                        if (!bs.q.empty()) {
                            const float *pq = &bs.q[bs.q.size() - 4];
                            if (pq[0] * q[0] + pq[1] * q[1] + pq[2] * q[2] + pq[3] * q[3] < 0) for (float &x : q) x = -x;
                        }
                        bs.s.insert(bs.s.end(), s, s + 3), bs.q.insert(bs.q.end(), q, q + 4), bs.t.insert(bs.t.end(), t, t + 3);
                    }
                }
                mat_compose(s, q, t, local);
            }
            if (p >= 0) mat_mul(&world[(size_t)p * 16], local, &world[b * 16]);
            else std::memcpy(&world[b * 16], local, 64);
        }
    }
    // tracks IN THE SKELETON'S NODE ORDER (as the games' own motions have them - the game binds them in order): the
    // driven bones (constant channels as one value) and (merge) the replaced motion's others
    int kept = 0;
    for (size_t b = 0; b < nb; b++) {
        if (driven[b]) {
            BoneTrack bt;
            bt.bone = sk.bones[b].name;
            bt.has_s = bt.has_r = bt.has_t = true;
            bt.s.v = smp[b].s, bt.r.q = smp[b].q, bt.t.v = smp[b].t;
            collapse(bt.s.v, 3, 1e-5f), collapse(bt.r.q, 4, 1e-6f), collapse(bt.t.v, 3, 1e-6f);
            out.tracks.push_back(std::move(bt));
        } else if (is_new[b] && !(base && base_track[b] >= 0)) {  // (a new bone the file doesn't have: held at its rest)
            BoneTrack bt;
            bt.bone = sk.bones[b].name;
            bt.has_s = bt.has_r = bt.has_t = true;
            float q[4];
            quat_from_euler_xyz(sk.bones[b].r, q);
            bt.s.v.assign(sk.bones[b].s, sk.bones[b].s + 3), bt.r.q.assign(q, q + 4), bt.t.v.assign(sk.bones[b].t, sk.bones[b].t + 3);
            out.tracks.push_back(std::move(bt));
        } else if (opt.merge && base && base_track[b] >= 0) {
            BoneTrack bt = base->tracks[(size_t)base_track[b]];
            if (!keep_len) {  // (the motion's own track resampled to the new length)
                bt.s.frames.clear(), bt.r.frames.clear(), bt.t.frames.clear();
                bt.s.type = bt.r.type = bt.t.type = 0;
                bt.s.v = smp[b].s, bt.r.q = smp[b].q, bt.t.v = smp[b].t;
                collapse(bt.s.v, 3, 1e-5f), collapse(bt.r.q, 4, 1e-6f), collapse(bt.t.v, 3, 1e-6f);
            }
            out.tracks.push_back(std::move(bt)), kept++;
        }
    }
    notes.push_back("\"" + ga.name + "\": " + std::to_string(out.frames) + " frames at " + std::to_string(out.fps) + " fps" +
                    (out.loops ? ", loops" : "") + ", " + std::to_string(ndriven) + " bones from the file" +
                    (kept ? ", " + std::to_string(kept) + " kept from the motion" : ""));
    if (!unmatched.empty()) {
        std::string s = std::to_string(unmatched.size()) + " animated joints aren't in the skeleton (import the model with new bones first):";
        for (size_t i = 0; i < unmatched.size() && i < 8; i++) s += " " + unmatched[i];
        notes.push_back(s);
    }
    return true;
}

void name_model_files(Game &g, const std::string &trmdl) {
    g.names().add(trmdl);
    g.refresh_names();
    ModelFile mf;
    std::string err;
    if (!read_model_file(g, trmdl, mf, err)) return;
    if (!mf.skeleton.empty()) g.names().add(mf.skeleton);
    for (const std::string &m : mf.meshes) {
        g.names().add(m);
        Bytes b;
        int fi = g.find(fnv1a64(m));
        if (fi >= 0 && g.read(g.files()[(size_t)fi], b, err)) {
            fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
            std::string buf(r.string(2));
            if (!buf.empty()) g.names().add(path_normalize(path_dir(m) + buf));
        }
    }
    fb::Table r = fb::Table::root(fb::Buf{mf.data.data(), mf.data.size()});
    fb::Vec mats = r.vec(3);
    for (uint32_t i = 0; i < mats.count && mats.fits(4); i++) g.names().add(path_normalize(path_dir(trmdl) + std::string(mats.string(i))));
    g.refresh_names();
}

static std::string anm_dir(Game &g, const std::string &trmdl) {
    std::string anm = path_dir(trmdl);
    if (g.kind() == GameKind::Arceus && anm.size() > 4 && !anm.compare(anm.size() - 4, 4, "mdl/")) anm = anm.substr(0, anm.size() - 4) + "anm/";
    return anm;
}

bool tracl_with_nodes(Game &g, const std::string &tracr, const Bytes &skeleton_file, std::pair<std::string, Bytes> &out,
                      std::string &err) {
    if (tracr.size() < 6) return false;
    std::string path = tracr.substr(0, tracr.size() - 6) + ".tracl";
    int fi = g.find(fnv1a64(path));
    Bytes b;
    if (fi < 0) return false;
    g.names().add(path);
    g.refresh_names();
    if (!g.read_original(g.files()[(size_t)fi], b, err)) return false;  // (the game's own: an earlier import's list replaced)
    fb::Table root = fb::Table::root(fb::Buf{b.data(), b.size()}), cfg = root.table(0);
    uint16_t o = cfg.ok ? cfg.field_off(2) : 0;
    fb::Vec old = cfg.vec(2);
    if (!o || !old || !old.fits(4)) { err = path + ": no node list"; return false; }
    Skeleton sk;
    if (!sk.parse(skeleton_file, err)) return false;
    std::vector<std::string> names;
    for (const Bone &bo : sk.bones) names.push_back(bo.name);
    size_t have = 0;  // (a list that isn't this skeleton's at all: left alone)
    for (uint32_t i = 0; i < old.count; i++) have += std::find(names.begin(), names.end(), std::string(old.string(i))) != names.end();
    if (have * 2 < old.count) { err = path + ": its node list isn't this skeleton's"; return false; }
    Bytes nb = b;
    while (nb.size() % 4) nb.push_back(0);
    size_t vec_at = nb.size(), slot = cfg.pos + o;
    nb.resize(vec_at + 4 + 4 * names.size(), 0);
    uint32_t cnt = (uint32_t)names.size();
    std::memcpy(&nb[vec_at], &cnt, 4);
    for (size_t i = 0; i < names.size(); i++) {
        while (nb.size() % 4) nb.push_back(0);
        size_t at = nb.size(), el = vec_at + 4 + 4 * i;
        uint32_t len = (uint32_t)names[i].size(), rel = (uint32_t)(at - el);
        nb.resize(at + 4 + len + 1, 0);
        std::memcpy(&nb[at], &len, 4), std::memcpy(&nb[at + 4], names[i].data(), len);
        std::memcpy(&nb[el], &rel, 4);
    }
    while (nb.size() % 4) nb.push_back(0);
    uint32_t rel = (uint32_t)(vec_at - slot);
    std::memcpy(&nb[slot], &rel, 4);
    out = {path, std::move(nb)};
    return true;
}

bool motions_with_new_bones(Game &g, const RigFiles &rf, const Bytes &skeleton_file,
                            std::vector<std::pair<std::string, Bytes>> &files, std::string &err,
                            const std::map<std::string, std::string> &follow) {
    Skeleton sk;
    if (!sk.parse(skeleton_file, err)) return false;
    std::vector<std::string> game_bones;
    int si = g.find(fnv1a64(rf.skeleton));
    Bytes ob;
    Skeleton osk;
    if (si < 0 || !g.read_original(g.files()[(size_t)si], ob, err) || !osk.parse(ob, err)) return false;
    for (const Bone &b : osk.bones) game_bones.push_back(b.name);
    std::vector<bool> is_new(sk.bones.size(), false);
    bool any = false;
    for (size_t b = 0; b < sk.bones.size(); b++)
        any |= is_new[b] = sk.bones[b].joint >= 0 && std::find(game_bones.begin(), game_bones.end(), sk.bones[b].name) == game_bones.end();
    if (!any) return true;
    std::vector<std::string> all;
    for (const std::string &set : rf.sets.empty() ? std::vector<std::string>{rf.motions} : rf.sets)
        for (const std::string &m : motion_set_motions(g, set)) all.push_back(m);
    for (const std::string &mp : all) {
        int fi = g.find(fnv1a64(mp));
        Bytes ab;
        Animation base, out;
        std::string e2;
        if (fi < 0 || !g.read_original(g.files()[(size_t)fi], ab, e2) || !base.parse(ab, e2)) continue;
        out.frames = base.frames, out.fps = base.fps, out.loops = base.loops;
        // new bones that follow another bone than their skeleton parent (Arceus: they hang from "origin"): its pose
        // through the motion baked into theirs, frame by frame
        size_t nb = sk.bones.size();
        std::vector<int> fol(nb, -1);
        bool bake = false;
        for (size_t b = 0; b < nb; b++)
            if (is_new[b]) {
                auto it = follow.find(sk.bones[b].name);
                int c = it == follow.end() ? -1 : sk.find(it->second);
                if (c >= 0 && c != sk.bones[b].parent) fol[b] = c, bake = true;
            }
        std::vector<BoneSample> smp(nb);
        if (bake) {
            std::vector<float> rw, world, w2(nb * 16);
            rest_world(sk, rw);
            for (uint32_t f = 0; f < std::max<uint32_t>(base.frames, 1); f++) {
                evaluate_pose(sk, &base, (float)f, world);
                w2 = world;
                for (size_t b = 0; b < nb; b++) {
                    if (fol[b] < 0) {
                        if (is_new[b] && sk.bones[b].parent >= 0) {  // (a new bone under a new bone: the moved parent)
                            float l[16], pinv[16];
                            mat_invert(&rw[(size_t)sk.bones[b].parent * 16], pinv);
                            mat_mul(pinv, &rw[b * 16], l);
                            mat_mul(&w2[(size_t)sk.bones[b].parent * 16], l, &w2[b * 16]);
                        }
                        continue;
                    }
                    float l[16], cinv[16], pinv[16], loc[16];
                    mat_invert(&rw[(size_t)fol[b] * 16], cinv);
                    mat_mul(cinv, &rw[b * 16], l);  // (its rest under the bone it follows)
                    mat_mul(&w2[(size_t)fol[b] * 16], l, &w2[b * 16]);
                    int p = sk.bones[b].parent;
                    if (p >= 0 && mat_invert(&w2[(size_t)p * 16], pinv)) mat_mul(pinv, &w2[b * 16], loc);
                    else std::memcpy(loc, &w2[b * 16], 64);
                    float sc[3], q[4], t[3];
                    mat_decompose(loc, sc, q, t);
                    BoneSample &bs = smp[b];
                    if (!bs.q.empty()) {
                        const float *pq = &bs.q[bs.q.size() - 4];
                        if (pq[0] * q[0] + pq[1] * q[1] + pq[2] * q[2] + pq[3] * q[3] < 0) for (float &x : q) x = -x;
                    }
                    bs.s.insert(bs.s.end(), sc, sc + 3), bs.q.insert(bs.q.end(), q, q + 4), bs.t.insert(bs.t.end(), t, t + 3);
                }
            }
        }
        std::vector<bool> placed(base.tracks.size(), false);
        for (size_t b = 0; b < nb; b++) {  // (node order, as the game's own)
            int k = base.find(sk.bones[b].name);
            if (k >= 0) out.tracks.push_back(base.tracks[(size_t)k]), placed[(size_t)k] = true;
            else if (is_new[b]) {
                BoneTrack bt;
                bt.bone = sk.bones[b].name;
                bt.has_s = bt.has_r = bt.has_t = true;
                if (fol[b] >= 0) {
                    bt.s.v = smp[b].s, bt.r.q = smp[b].q, bt.t.v = smp[b].t;
                    collapse(bt.s.v, 3, 1e-5f), collapse(bt.r.q, 4, 1e-6f), collapse(bt.t.v, 3, 1e-6f);
                } else {
                    float q[4];
                    quat_from_euler_xyz(sk.bones[b].r, q);
                    bt.s.v.assign(sk.bones[b].s, sk.bones[b].s + 3), bt.r.q.assign(q, q + 4), bt.t.v.assign(sk.bones[b].t, sk.bones[b].t + 3);
                }
                out.tracks.push_back(std::move(bt));
            }
        }
        for (size_t k = 0; k < base.tracks.size(); k++) if (!placed[k]) out.tracks.push_back(base.tracks[k]);  // (bones it names that the skeleton hasn't)
        files.emplace_back(mp, write_animation(out));
    }
    return true;
}

std::vector<std::string> motion_targets(Game &g, const RigFiles &rf, const std::string &target) {
    std::vector<std::string> out;
    if (target.size() > 6 && !target.compare(target.size() - 6, 6, ".tranm")) out.push_back(target);
    else if (target == "part") {  // (a part's own motions only: its own bones', e.g. a cape's)
        if (!rf.part_motions.empty()) out = motion_set_motions(g, rf.part_motions);
    } else {
        for (const std::string &set : rf.sets.empty() ? std::vector<std::string>{rf.motions} : rf.sets)
            for (const std::string &m : motion_set_motions(g, set))
                if (target == "all" || m.find(target) != std::string::npos) out.push_back(m);
        if (!rf.part_motions.empty())
            for (const std::string &m : motion_set_motions(g, rf.part_motions))
                if (target == "all" || m.find(target) != std::string::npos) out.push_back(m);
    }
    return out;
}

bool import_animation(Game &g, const RigFiles &rf, const GltfRig &rig, const AnimImportOptions &opt,
                      const std::vector<std::string> &targets, std::vector<std::pair<std::string, Bytes>> &files,
                      std::vector<std::string> &notes, std::string &err) {
    g.names().add(rf.skeleton);  // (named: the mod's skeleton is read - with its new bones)
    g.refresh_names();
    Skeleton sk;
    Bytes sb;
    int si = rf.skeleton.empty() ? -1 : g.find(fnv1a64(rf.skeleton));
    if (si < 0 || !g.read(g.files()[(size_t)si], sb, err) || !sk.parse(sb, err)) { err = "skeleton " + rf.skeleton + ": " + err; return false; }
    AnimImportOptions o2 = opt;  // (the game's own bones: the others are new and get a track in every motion)
    Bytes ob;
    Skeleton osk;
    std::string e3;
    if (o2.game_bones.empty() && g.read_original(g.files()[(size_t)si], ob, e3) && osk.parse(ob, e3))
        for (const Bone &bo : osk.bones) o2.game_bones.push_back(bo.name);
    // a part's own motions (its own set): the body with the part attached, so the part's bones are retargeted under
    // the body bones they hang from; only the part's nodes kept (its set's node list is the part's)
    Skeleton comb, part;
    AnimImportOptions op = opt;
    std::vector<std::string> part_nodes;
    if (!rf.part_motions.empty()) {
        g.names().add(rf.part);
        g.refresh_names();
        std::string e4;
        if (!rig_skeleton(g, rf, comb, &part, e4)) { err = "part skeleton: " + e4; return false; }
        for (const Bone &bo : part.bones) part_nodes.push_back(bo.name);
        Skeleton opart;
        Bytes pb;
        int pi = g.find(fnv1a64(rf.part));
        if (op.game_bones.empty()) {
            op.game_bones = o2.game_bones;
            if (pi >= 0 && g.read_original(g.files()[(size_t)pi], pb, e4) && opart.parse(pb, e4))
                for (const Bone &bo : opart.bones) op.game_bones.push_back(bo.name);
        }
    }
    std::string part_dir = rf.part_motions.empty() ? "" : path_dir(rf.part_motions);
    for (const std::string &tp : targets) {
        int fi = g.find(fnv1a64(tp));
        Animation base;
        Bytes ab;
        std::string e2;
        // (the game's own motion: merging again starts from it, not from an earlier import's)
        bool has_base = fi >= 0 && g.read_original(g.files()[(size_t)fi], ab, e2) && base.parse(ab, e2);
        if (!has_base && fi >= 0 && g.files()[(size_t)fi].extra)  // (a motion only the mod has: its own copy)
            has_base = g.read(g.files()[(size_t)fi], ab, e2) && base.parse(ab, e2);
        if (!has_base && std::getenv("LS_DEBUG_BASE"))
            notes.push_back(tp + ": no base (" + std::to_string(fi) + (fi >= 0 && g.files()[(size_t)fi].extra ? " extra" : "") + "): " + e2);
        bool in_part = !part_dir.empty() && path_dir(tp) == part_dir;
        Animation an;
        std::vector<std::string> n2;
        if (!gltf_to_animation(rig, in_part ? comb : sk, in_part ? op : o2, has_base ? &base : nullptr, an, n2, err)) { err = tp + ": " + err; return false; }
        if (in_part) {
            std::vector<BoneTrack> kept;
            for (BoneTrack &t : an.tracks)
                if (std::find(part_nodes.begin(), part_nodes.end(), t.bone) != part_nodes.end()) kept.push_back(std::move(t));
            an.tracks = std::move(kept);
            n2.push_back("the part's own motion: " + std::to_string(an.tracks.size()) + " of its bones");
        }
        files.emplace_back(tp, write_animation(an));
        for (const std::string &n : n2) notes.push_back(tp.substr(tp.rfind('/') + 1) + ": " + n);
    }
    return true;
}

bool tracr_add_motion(const Bytes &in, const std::string &like, const std::string &name, const std::string &tranm, Bytes &out,
                      std::string &err) {
    fb::Table r = fb::Table::root(fb::Buf{in.data(), in.size()}).table(0);
    fb::Vec res = r.vec(0);
    int k = -1;
    for (uint32_t i = 0; i < res.count && res.fits(4); i++) {
        std::string n(res.table(i).string(0));
        if (n == name) { err = "the model already has a motion " + name; return false; }
        if (n == like) k = (int)i;
    }
    if (k < 0) { err = "no motion " + like + " to copy"; return false; }
    fb::GrowShape file, files, entry;  // (the copy's name and file names its own; the rest of it is shared)
    file.strs.insert(0);
    for (int f = 0; f < 4; f++) files.deep[f] = file;
    entry.strs.insert(0);
    entry.deep[3] = files;
    std::vector<size_t> copies;
    if (!fb::grow_at(in, {{0, -1}}, 0, {(uint32_t)k}, entry, out, copies, err)) return false;
    fb::Table c = fb::Table::at(fb::Buf{out.data(), out.size()}, copies[0]);
    fb::Table f0 = c.table(3).table(0);
    if (!c.ok || !f0.ok) { err = "the copied motion has no .tranm"; return false; }
    size_t name_slot = c.pos + c.field_off(0), file_slot = f0.pos + f0.field_off(0);
    fb::set_string(out, name_slot, name);
    fb::set_string(out, file_slot, tranm);
    return true;
}

static void tracs_walk(const fb::Table &st, const std::function<void(const fb::Table &st, const fb::Table &clip)> &fn) {
    if (!st.ok) return;
    fb::Table m = st.table(3);
    if (m.ok) {
        fb::Table clip = m.table(0);
        if (clip.ok && clip.has(0)) fn(st, clip);
    }
    fb::Vec kids = st.vec(5);
    for (uint32_t i = 0; i < kids.count && kids.fits(4); i++) tracs_walk(kids.table(i), fn);
}

static void tracs_states(const Bytes &b, const std::function<void(const fb::Table &st, const fb::Table &clip)> &fn) {
    fb::Table cfg = fb::Table::root(fb::Buf{b.data(), b.size()}).table(0);
    fb::Vec layers = cfg.vec(0);
    for (uint32_t i = 0; i < layers.count && layers.fits(4); i++) tracs_walk(layers.table(i).table(1), fn);
}

std::vector<std::pair<std::string, std::string>> tracs_motion_states(const Bytes &b) {
    std::vector<std::pair<std::string, std::string>> out;
    tracs_states(b, [&](const fb::Table &st, const fb::Table &clip) { out.emplace_back(std::string(st.string(0)), std::string(clip.string(0))); });
    return out;
}

static void routes_walk(const fb::Table &st, std::vector<TracsRoute> &out) {
    if (!st.ok) return;
    fb::Vec tr = st.vec(4);
    for (uint32_t i = 0; i < tr.count && tr.fits(4); i++) {
        fb::Table t = tr.table(i);
        fb::Vec cs = t.vec(6);
        if (!cs || !cs.count) continue;
        TracsRoute r;
        r.from = std::string(st.string(0)), r.to = std::string(t.string(0));
        for (uint32_t k = 0; k < cs.count && cs.fits(4); k++) {
            fb::Table c = cs.table(k);
            uint32_t op = c.scalar<uint32_t>(1);
            uint8_t type = c.scalar<uint8_t>(2);  // (1 int, 2 float, 3 bool, 4 trigger)
            fb::Table vt = c.table(3);
            std::string v = type == 2 ? std::to_string(vt.scalar<float>(0)) : type == 3 ? (vt.scalar<uint8_t>(0) ? "true" : "false")
                          : std::to_string(vt.scalar<int32_t>(0));
            std::string name(c.string(0));
            r.when.push_back(type == 4 ? name + " (trigger)" : name + (op == 4 ? " == " : " op" + std::to_string(op) + " ") + v);
        }
        out.push_back(std::move(r));
    }
    fb::Vec kids = st.vec(5);
    for (uint32_t i = 0; i < kids.count && kids.fits(4); i++) routes_walk(kids.table(i), out);
}

std::vector<TracsRoute> tracs_routes(const Bytes &b) {
    std::vector<TracsRoute> out;
    fb::Table cfg = fb::Table::root(fb::Buf{b.data(), b.size()}).table(0);
    fb::Vec layers = cfg.vec(0);
    for (uint32_t i = 0; i < layers.count && layers.fits(4); i++) routes_walk(layers.table(i).table(1), out);
    return out;
}

int tracr_set_file(Bytes &b, const std::string &name_part, const std::string &file) {
    std::vector<size_t> slots;
    fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).table(0).vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
        fb::Table e = v.table(i), f0 = e.table(3).table(0);
        if (std::string(e.string(0)).find(name_part) != std::string::npos && f0.ok && f0.field_off(0)) slots.push_back(f0.pos + f0.field_off(0));
    }
    for (size_t s : slots) fb::set_string(b, s, file);
    return (int)slots.size();
}

int tracs_set_clip(Bytes &b, const std::string &state_part, const std::string &clip_from, const std::string &clip_to) {
    std::vector<size_t> slots;  // (found first: setting a longer name appends to b)
    tracs_states(b, [&](const fb::Table &st, const fb::Table &clip) {
        if (std::string(st.string(0)).find(state_part) != std::string::npos && (clip_from.empty() || clip.string(0) == clip_from))
            slots.push_back(clip.pos + clip.field_off(0));
    });
    for (size_t s : slots) fb::set_string(b, s, clip_to);
    return (int)slots.size();
}

void scale_rig(GltfRig &rig, float k) {
    for (GltfRigNode &n : rig.nodes) {
        for (int c = 0; c < 3; c++) n.t[c] *= k;
        for (int c = 12; c < 15; c++) n.world[c] *= k;
    }
    for (GltfAnimation &a : rig.anims)
        for (GltfChannel &c : a.channels)
            if (c.path == 0) for (float &v : c.values) v *= k;
}

RigFiles rig_files(Game &g, const std::string &trmdl, const std::string &skeleton, const std::string &motions) {
    RigFiles rf;
    rf.skeleton = skeleton, rf.motions = motions;
    ModelFile mf;
    std::string err;
    read_model_file(g, trmdl, mf, err);
    if (!mf.skeleton.empty()) {  // (a part's own skeleton: the body is found below)
        int si = g.find(fnv1a64(mf.skeleton));
        Bytes sb;
        if (si >= 0 && g.read(g.files()[(size_t)si], sb, err)) {
            fb::Table t = fb::Table::root(fb::Buf{sb.data(), sb.size()});
            if (t.ok && t.scalar<int32_t>(4) > 0) rf.part = mf.skeleton, mf.skeleton.clear();
        }
    }
    if (rf.skeleton.empty()) rf.skeleton = mf.skeleton;
    std::string dir = path_dir(trmdl), stem = trmdl.substr(dir.size());
    stem.resize(stem.size() > 6 ? stem.size() - 6 : 0);
    std::string own = anm_dir(g, trmdl) + stem + "_base.tracr";
    if (rf.motions.empty() && g.find(fnv1a64(own)) >= 0) rf.motions = own;
    bool part_set = !rf.part.empty() && (rf.motions.empty() || rf.motions == own);  // (a part's own set: its cloth's)
    // (a character's part - Arceus bin/chara/data/cc/, Z-A ik_chara/model_cc*: the characters wearing it; Z-A reads
    // every look once for that, ~30 s)
    bool chara = trmdl.find("chara/data/cc/") != std::string::npos || trmdl.find("ik_chara/model_cc") != std::string::npos ||
                 !rf.part.empty();
    if (chara && (rf.skeleton.empty() || rf.motions.empty() || part_set)) {
        if (!npc_data().loaded()) npc_data().load(g, err);
        // their motion set: <dir>/<dir name>_base.tracr (Arceus), else the idle's first two name parts (Z-A
        // motion_cc_base/em/cc0009_fat_m/cc0009_00_base.tracr)
        auto set_of = [&](const std::string &idle) {
            std::string md = path_dir(idle), name = md.substr(0, md.size() - 1);
            std::string a = md + name.substr(name.rfind('/') + 1) + "_base.tracr";
            if (g.find(fnv1a64(a)) >= 0) return a;
            std::string stem = idle.substr(md.size());
            size_t u = stem.find('_');
            u = u == std::string::npos ? u : stem.find('_', u + 1);
            return md + stem.substr(0, u) + "_base.tracr";
        };
        std::vector<NpcPart> za;
        std::vector<const NpcPart *> parts;
        if (g.kind() == GameKind::Arceus) parts = npc_data().arceus_parts(trmdl);
        else {
            za = npc_data().za_parts(g, trmdl);
            for (const NpcPart &p : za) parts.push_back(&p);
        }
        if (part_set && !parts.empty()) rf.motions.clear();
        for (const NpcPart *p : parts) {
            if (rf.skeleton.empty()) rf.skeleton = p->body;
            if (p->idle.empty() || p->body != rf.skeleton) continue;
            std::string set = set_of(p->idle);
            if (g.find(fnv1a64(set)) < 0) continue;
            if (rf.motions.empty()) rf.motions = set;
            if (std::find(rf.sets.begin(), rf.sets.end(), set) == rf.sets.end()) rf.sets.push_back(set);
        }
    }
    // (Arceus player clothes, bin/chara/data/pc/<body>/model/<kind>/: the player's body - one skeleton for both bodies,
    // the game ships only p2's, in bin/archive/chara/data/pc.gfpak)
    if (rf.skeleton.empty() && g.kind() == GameKind::Arceus && trmdl.find("chara/data/pc/") != std::string::npos)
        rf.skeleton = "bin/chara/data/pc/p2/model/base/p2_base0001_00_default/p2_base0001_00_default.trskl";
    // (Z-A player clothes, ik_chara/model_pc/<item>/: each a part skeleton of its own on the player's body p0_base)
    if (rf.skeleton.empty() && g.kind() == GameKind::ZA && trmdl.find("ik_chara/model_pc/") != std::string::npos)
        rf.skeleton = "ik_chara/model_pc_base/model/p0_base.trskl";
    if (rf.motions.empty()) rf.motions = own;
    if (!rf.part.empty()) {  // (the part's own set: beside it (Z-A), or its folder under motion/ instead of model/ (Arceus))
        std::string mot = dir;
        if (size_t m = mot.find("/model/"); m != std::string::npos) mot.replace(m, 7, "/motion/");
        for (const std::string &c : {dir + stem + "_base.tracr", mot + stem + "_base.tracr"})
            if (c != rf.motions && g.find(fnv1a64(c)) >= 0) { rf.part_motions = c; break; }
    }
    if (std::find(rf.sets.begin(), rf.sets.end(), rf.motions) == rf.sets.end()) rf.sets.insert(rf.sets.begin(), rf.motions);
    else if (rf.sets[0] != rf.motions) {
        rf.sets.erase(std::find(rf.sets.begin(), rf.sets.end(), rf.motions));
        rf.sets.insert(rf.sets.begin(), rf.motions);
    }
    return rf;
}

bool rig_skeleton(Game &g, const RigFiles &rf, Skeleton &out, Skeleton *part, std::string &err) {
    auto load = [&](const std::string &path, Skeleton &sk) {
        int si = path.empty() ? -1 : g.find(fnv1a64(path));
        Bytes b;
        if (si < 0 || !g.read(g.files()[(size_t)si], b, err) || !sk.parse(b, err)) { err = "skeleton " + path + ": " + err; return false; }
        return true;
    };
    out = Skeleton();
    if (!load(rf.skeleton, out)) return false;
    if (rf.part.empty()) return true;
    Skeleton p;
    if (!load(rf.part, p)) return false;
    out.attach(p);
    for (size_t j = (size_t)p.palette_offset; j < out.joint_bone.size(); j++)
        if (int b = out.joint_bone[j]; b >= 0) out.bones[(size_t)b].joint = (int)j;
    if (part) *part = std::move(p);
    return true;
}

int palette_floor(Game &g, const std::string &body, std::string *who) {
    static std::map<std::string, std::pair<int, std::string>> cache;
    auto c = cache.find(body);
    if (c == cache.end()) {
        std::string err;
        if (!npc_data().loaded()) npc_data().load(g, err);
        std::pair<int, std::string> lo = {INT32_MAX, ""};
        for (const std::string &m : npc_data().models_on_body(g, body)) {
            ModelFile mf;
            if (!read_model_file(g, m, mf, err) || mf.skeleton.empty()) continue;
            int si = g.find(fnv1a64(mf.skeleton));
            Bytes b;
            if (si < 0 || !g.read_original(g.files()[(size_t)si], b, err)) continue;
            fb::Table t = fb::Table::root(fb::Buf{b.data(), b.size()});
            int off = t.ok ? t.scalar<int32_t>(4) : 0;
            if (off > 0 && off < lo.first) lo = {off, m};
        }
        c = cache.emplace(body, lo).first;
    }
    if (who) *who = c->second.second;
    return c->second.first;
}

static void put_u32(Bytes &b, size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); }

// a vector of strings appended at the end of b, the uoffset at slot pointed at it (the old one left unused)
static void repoint_strings(Bytes &b, size_t slot, const std::vector<std::string> &ss) {
    while (b.size() % 4) b.push_back(0);
    size_t vec = b.size();
    b.resize(vec + 4 + 4 * ss.size(), 0);
    put_u32(b, vec, (uint32_t)ss.size());
    for (size_t i = 0; i < ss.size(); i++) {
        while (b.size() % 4) b.push_back(0);
        size_t at = b.size(), el = vec + 4 + 4 * i;
        b.resize(at + 4 + ss[i].size() + 1, 0);
        put_u32(b, at, (uint32_t)ss[i].size());
        std::memcpy(&b[at + 4], ss[i].data(), ss[i].size());
        put_u32(b, el, (uint32_t)(at - el));
    }
    while (b.size() % 4) b.push_back(0);
    put_u32(b, slot, (uint32_t)(vec - slot));
}

static std::vector<std::string> vec_strings(const fb::Table &t, int f) {
    std::vector<std::string> out;
    fb::Vec v = t.vec((uint16_t)f);
    for (uint32_t i = 0; v && i < v.count && v.fits(4); i++) out.emplace_back(v.string(i));
    return out;
}

bool make_part_set(Game &g, const std::string &part_model, const std::string &like_model, std::vector<std::string> &notes,
                   std::string &err) {
    if (g.kind() != GameKind::Arceus) { err = "Arceus only (Z-A parts' sets aren't listed per character)"; return false; }
    RigFiles rf = rig_files(g, part_model), lf = rig_files(g, like_model);
    if (rf.part.empty()) { err = part_model + " has no skeleton of its own (import new bones first)"; return false; }
    if (!rf.part_motions.empty()) { err = part_model + " already has its own motion set: " + rf.part_motions; return false; }
    if (lf.part_motions.empty()) { err = like_model + " has no motion set of its own to copy"; return false; }
    g.names().add(rf.part);
    g.refresh_names();
    Skeleton comb, part;
    if (!rig_skeleton(g, rf, comb, &part, err)) return false;
    std::string mdir = path_dir(part_model), stem = part_model.substr(mdir.size());
    stem.resize(stem.size() - 6);
    std::string ndir = mdir;
    if (size_t m = ndir.find("/model/"); m != std::string::npos) ndir.replace(m, 7, "/motion/");
    std::string ldir = path_dir(lf.part_motions), lbase = lf.part_motions.substr(0, lf.part_motions.size() - 6);  // (".../X_base")
    std::string nbase = ndir + stem + "_base";
    auto orig = [&](const std::string &p, Bytes &b) {
        int i = g.find(fnv1a64(p));
        return i >= 0 && g.read_original(g.files()[(size_t)i], b, err);
    };
    auto put = [&](const std::string &p, const Bytes &b) {
        if (!g.put_mod_file(part_model, p, b, err)) return false;
        notes.push_back(p + " (" + std::to_string(b.size()) + " bytes)");
        return true;
    };
    for (const char *ext : {".tracr", ".tracs", ".tracp"}) {
        Bytes b;
        if (!orig(lbase + ext, b)) { err = lbase + ext + ": " + err; return false; }
        if (!put(nbase + ext, b)) return false;
    }
    {  // .tracl: the part's nodes
        Bytes b;
        if (!orig(lbase + ".tracl", b)) { err = lbase + ".tracl: " + err; return false; }
        fb::Table cfg = fb::Table::root(fb::Buf{b.data(), b.size()}).table(0);
        uint16_t o = cfg.ok ? cfg.field_off(2) : 0;
        if (!o) { err = lbase + ".tracl: no node list"; return false; }
        std::vector<std::string> names;
        for (const Bone &bo : part.bones) names.push_back(bo.name);
        repoint_strings(b, cfg.pos + o, names);
        if (!put(nbase + ".tracl", b)) return false;
    }
    {  // .tracn: {0 [component {0 kind, 1 file}]} - the same kinds but spring bones, the files renamed
        Bytes b;
        if (!orig(lbase + ".tracn", b)) { err = lbase + ".tracn: " + err; return false; }
        fb::Vec v = fb::Table::root(fb::Buf{b.data(), b.size()}).vec(0);
        std::vector<fb::NodeP> comps;
        std::string lstem = lbase.substr(ldir.size()), nstem = stem + "_base";
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            fb::Table c = v.table(i);
            std::string kind(c.string(0)), file(c.string(1));
            if (kind == "spring_bone") continue;
            if (file.rfind(lstem, 0) == 0) file = nstem + file.substr(lstem.size());
            fb::NodeP n = fb::node();
            n->string(0, kind).string(1, file);
            comps.push_back(n);
        }
        fb::NodeP r = fb::node();
        r->tables(0, comps);
        if (!put(nbase + ".tracn", fb::build(*r))) return false;
    }
    for (const std::string &mp : motion_set_motions(g, lf.part_motions)) {  // its motions: the part's nodes at rest
        Bytes ab;
        Animation base, out;
        if (!orig(mp, ab) || !base.parse(ab, err)) { err = mp + ": " + err; return false; }
        out.frames = base.frames, out.fps = base.fps, out.loops = base.loops;
        for (const Bone &bo : part.bones) {
            BoneTrack t;
            t.bone = bo.name, t.has_s = t.has_r = t.has_t = true;
            t.s.v.assign(bo.s, bo.s + 3), t.t.v.assign(bo.t, bo.t + 3);
            float q[4];
            quat_from_euler_xyz(bo.r, q);
            t.r.q.assign(q, q + 4);
            out.tracks.push_back(std::move(t));
        }
        if (!put(ndir + mp.substr(ldir.size()), write_animation(out))) return false;
    }
    // the character table: every character wearing the part lists the set in the part's slot
    int ci = g.find(0xa9dd65d3b72d71e3ull);
    Bytes cb;
    if (ci < 0 || !g.read(g.files()[(size_t)ci], cb, err)) { err = "the character table: " + err; return false; }
    std::vector<size_t> slots0, slots1;
    std::vector<std::vector<std::string>> new0, new1;
    {
        fb::Table r = fb::Table::root(fb::Buf{cb.data(), cb.size()});
        fb::Vec v = r.vec(0);
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            fb::Table t = v.table(i), mt = t.table(4), st = t.table(3);
            std::vector<std::string> models = vec_strings(mt, 1), mslots = vec_strings(mt, 0);
            auto it = std::find(models.begin(), models.end(), part_model);
            if (it == models.end() || !st.ok || !st.field_off(0) || !st.field_off(1)) continue;
            std::string slot = (size_t)(it - models.begin()) < mslots.size() ? mslots[(size_t)(it - models.begin())] : "";
            std::vector<std::string> s0 = vec_strings(st, 0), s1 = vec_strings(st, 1);
            if (slot.empty() || std::find(s0.begin(), s0.end(), slot) != s0.end()) continue;
            s0.push_back(slot), s1.push_back(nbase + ".tracn");
            slots0.push_back(st.pos + st.field_off(0)), slots1.push_back(st.pos + st.field_off(1));
            new0.push_back(s0), new1.push_back(s1);
        }
    }
    for (size_t k = 0; k < slots0.size(); k++) repoint_strings(cb, slots0[k], new0[k]), repoint_strings(cb, slots1[k], new1[k]);
    if (slots0.empty()) notes.push_back("no character in the table wears it");
    else if (!g.write_mod(g.files()[(size_t)ci], cb, err)) return false;
    else notes.push_back(std::to_string(slots0.size()) + " characters list the new set");
    return true;
}

std::string like_part_model(Game &g, const std::string &part_model) {
    size_t k = part_model.find("/model/");
    if (k == std::string::npos) return "";
    std::string kind = part_model.substr(0, part_model.find('/', k + 7) + 1);  // (".../cc/model/dress/")
    int ci = g.find(0xa9dd65d3b72d71e3ull);
    Bytes cb;
    std::string err;
    if (ci < 0 || !g.read(g.files()[(size_t)ci], cb, err)) return "";
    fb::Vec v = fb::Table::root(fb::Buf{cb.data(), cb.size()}).vec(0);
    // (first an outfit of the same body type - the file name's first part, dm_ / df_ / bu_ ... - then any of the kind)
    std::string base = part_model.substr(part_model.rfind('/') + 1), type = base.substr(0, base.find('_') + 1);
    for (int pass = 0; pass < 2; pass++)
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            fb::Table t = v.table(i);
            std::vector<std::string> models = vec_strings(t.table(4), 1), mslots = vec_strings(t.table(4), 0), sslots = vec_strings(t.table(3), 0);
            for (size_t m = 0; m < models.size() && m < mslots.size(); m++) {
                std::string mb = models[m].substr(models[m].rfind('/') + 1);
                if (models[m] != part_model && models[m].rfind(kind, 0) == 0 && !mslots[m].empty() && (pass || mb.rfind(type, 0) == 0) &&
                    std::find(sslots.begin(), sslots.end(), mslots[m]) != sslots.end() && !rig_files(g, models[m]).part_motions.empty())
                    return models[m];
            }
        }
    return "";
}

std::vector<std::string> model_motions(Game &g, const std::string &trmdl) { return motion_set_motions(g, rig_files(g, trmdl).motions); }

std::vector<std::string> motion_set_motions(Game &g, const std::string &tracr) {
    std::vector<std::string> out;
    std::string anm = path_dir(tracr);
    int fi = g.find(fnv1a64(tracr));
    Bytes rb;
    std::string err;
    if (fi < 0 || !g.read(g.files()[(size_t)fi], rb, err)) return out;
    std::set<std::string> seen;
    std::string cur;
    for (size_t i = 0; i <= rb.size(); i++) {  // (its strings)
        char ch = i < rb.size() ? (char)rb[i] : 0;
        if (ch >= 0x20 && ch < 0x7f) { cur += ch; continue; }
        if (cur.size() > 6 && !cur.compare(cur.size() - 6, 6, ".tranm") && seen.insert(cur).second && g.find(fnv1a64(anm + cur)) >= 0)
            out.push_back(anm + cur);
        cur.clear();
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace ls
