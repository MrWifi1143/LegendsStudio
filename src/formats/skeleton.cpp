#include "skeleton.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../fb/flatbuf.h"
#include "level.h"

namespace ls {

static void vec3_at(const fb::Table &t, int field, float out[3], int64_t *at) {
    uint16_t o = t.ok ? t.field_off(field) : 0;
    if (!o) return;
    std::memcpy(out, t.b.p + t.pos + o, 12);
    if (at) *at = (int64_t)(t.pos + o);
}

bool Skeleton::parse(const Bytes &data, std::string &err) {
    file = data;
    fb::Buf b{file.data(), file.size()};
    fb::Table root = fb::Table::root(b);
    fb::Vec nodes = root.vec(1), joints = root.vec(2);
    if (!root.ok || !nodes || !nodes.fits(4) || (joints && !joints.fits(4))) { err = "not a skeleton"; return false; }
    for (uint32_t i = 0; i < nodes.count; i++) {
        fb::Table n = nodes.table(i);
        Bone bo;
        bo.name = n.string(0);
        fb::Table tr = n.table(1);
        vec3_at(tr, 0, bo.s, &bo.at[0]);
        vec3_at(tr, 1, bo.r, &bo.at[1]);
        vec3_at(tr, 2, bo.t, &bo.at[2]);
        bo.parent = n.has(4) ? n.scalar<int32_t>(4) : -1;
        bo.joint = n.has(5) ? n.scalar<int32_t>(5) : -1;
        if (n.has(6)) bo.parent_name = n.string(6);
        if (bo.parent >= (int)i) bo.parent = -1;  // (parents come first)
        bones.push_back(bo);
    }
    inverse_bind.assign(joints.count, std::vector<float>(16, 0.0f));
    joint_bone.assign(joints.count, -1);
    for (uint32_t j = 0; j < joints.count; j++) {
        fb::Table m = joints.table(j).table(2);
        float rows[4][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
        for (int k = 0; k < 4; k++) vec3_at(m, k, rows[k], nullptr);
        std::vector<float> &M = inverse_bind[j];
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) M[c * 4 + r] = rows[c][r];
        M[15] = 1;
    }
    for (size_t i = 0; i < bones.size(); i++)
        if (bones[i].joint >= 0 && bones[i].joint < (int)joint_bone.size()) joint_bone[bones[i].joint] = (int)i;
    palette_offset = root.has(4) ? root.scalar<int32_t>(4) : 0;
    return true;
}

void Skeleton::attach(const Skeleton &part) {
    int base = (int)bones.size();
    std::vector<int> map(part.bones.size(), -1);  // part bone -> bone here
    for (size_t i = 0; i < part.bones.size(); i++) {
        const Bone &pb = part.bones[i];
        if (int k = find(pb.name); k >= 0 && k < base) { map[i] = k; continue; }  // (the body's own bone)
        Bone b = pb;
        b.joint = -1;
        b.at[0] = b.at[1] = b.at[2] = -1;
        b.parent = pb.parent >= 0 && pb.parent < (int)i && pb.parent_name.empty() ? map[pb.parent] : find(pb.parent_name);
        map[i] = (int)bones.size();
        bones.push_back(std::move(b));
    }
    for (size_t i = 0; i < part.bones.size(); i++) {
        int j = part.bones[i].joint;
        if (j < 0 || j >= (int)part.inverse_bind.size() || map[i] < 0) continue;
        size_t slot = (size_t)(part.palette_offset + j);
        if (slot >= inverse_bind.size()) inverse_bind.resize(slot + 1, std::vector<float>(16, 0.0f)), joint_bone.resize(slot + 1, -1);
        inverse_bind[slot] = part.inverse_bind[j];
        joint_bone[slot] = map[i];
    }
}

int Skeleton::find(const std::string &name) const {
    for (size_t i = 0; i < bones.size(); i++) if (bones[i].name == name) return (int)i;
    return -1;
}

void Skeleton::set_rest(int k, const float s[3], const float r[3], const float t[3]) {
    Bone &b = bones[k];
    const float *src[3] = {s, r, t};
    float *dst[3] = {b.s, b.r, b.t};
    for (int c = 0; c < 3; c++) {
        std::memcpy(dst[c], src[c], 12);
        if (b.at[c] >= 0) std::memcpy(file.data() + b.at[c], src[c], 12);
    }
}

// ---- quaternions
// As the game decodes them (Z-A's main, 0x7001e43adc): each of the three stored components is n * (pi/2) / 32767 - pi/4,
// the fourth (index in bits 0-1) is sqrt(1 - the others' squares), and bit 2 negates the whole quaternion (the same
// rotation)
static const float kQuatScale = 1.57079633f / 32767.0f, kQuatBias = -0.78539816f;

void quat_unpack(uint16_t x, uint16_t y, uint16_t z, float q[4]) {
    uint64_t pack = (uint64_t)z << 32 | (uint64_t)y << 16 | x;
    float v[3];
    for (int i = 0; i < 3; i++) v[i] = (float)((pack >> (3 + 15 * i)) & 0x7FFF) * kQuatScale + kQuatBias;
    float m = std::sqrt(std::max(0.0f, 1 - v[0] * v[0] - v[1] * v[1] - v[2] * v[2]));
    int missing = (int)(pack & 3), k = 0;
    for (int i = 0; i < 4; i++) q[i] = i == missing ? m : v[k++];
    if (pack & 4) for (int i = 0; i < 4; i++) q[i] = -q[i];
}

void quat_pack(const float qin[4], uint16_t out[3]) {
    float q[4];
    float l = std::sqrt(qin[0] * qin[0] + qin[1] * qin[1] + qin[2] * qin[2] + qin[3] * qin[3]);
    for (int i = 0; i < 4; i++) q[i] = l > 0 ? qin[i] / l : (i == 3);
    int missing = 0;
    for (int i = 1; i < 4; i++) if (std::fabs(q[i]) > std::fabs(q[missing])) missing = i;
    if (q[missing] < 0) for (float &c : q) c = -c;  // (the left out component is rebuilt positive)
    uint64_t pack = (uint64_t)missing;
    for (int i = 0, k = 0; i < 4; i++) {
        if (i == missing) continue;
        long u = std::lround((q[i] - kQuatBias) / kQuatScale);
        pack |= (uint64_t)std::clamp(u, 0L, 32767L) << (3 + 15 * k++);
    }
    out[0] = (uint16_t)pack, out[1] = (uint16_t)(pack >> 16), out[2] = (uint16_t)(pack >> 32);
}

static void quat_slerp(const float *a, const float *b, float t, float *o) {
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], bb[4] = {b[0], b[1], b[2], b[3]};
    if (d < 0) { d = -d; for (float &x : bb) x = -x; }
    float wa = 1 - t, wb = t;
    if (d < 0.9995f) {
        float th = std::acos(d), s = std::sin(th);
        wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
    }
    float l = 0;
    for (int i = 0; i < 4; i++) o[i] = wa * a[i] + wb * bb[i], l += o[i] * o[i];
    l = std::sqrt(l);
    for (int i = 0; i < 4; i++) o[i] /= l > 0 ? l : 1;
}

// ---- animations
static bool read_vec_track(fb::Table t, int type_field, int value_field, VecTrack &out) {
    uint8_t type = t.scalar<uint8_t>(type_field);
    out.type = type;
    fb::Table v = t.table(value_field);
    if (!type || !v.ok) return false;
    if (type == 1) {
        float x[3] = {0, 0, 0};
        uint16_t o = v.field_off(0);
        if (o && v.pos + o + 12 <= v.b.n) std::memcpy(x, v.b.p + v.pos + o, 12);
        out.v.assign(x, x + 3);
        return true;
    }
    fb::Vec vals = v.vec(type == 2 ? 0 : 1);
    if (type > 4 || !vals.fits(12)) return false;
    for (uint32_t i = 0; i < vals.count; i++)
        for (int c = 0; c < 3; c++) out.v.push_back(vals.b.at<float>(vals.pos + i * 12 + c * 4));
    if (type >= 3) {
        fb::Vec fr = v.vec(0);
        if (!fr.fits(type == 3 ? 2 : 1)) return false;
        for (uint32_t i = 0; i < fr.count; i++) out.frames.push_back(type == 3 ? fr.scalar<uint16_t>(i) : fr.scalar<uint8_t>(i));
    }
    return !out.v.empty();
}

static bool read_rot_track(fb::Table t, int type_field, int value_field, RotTrack &out) {
    uint8_t type = t.scalar<uint8_t>(type_field);
    out.type = type;
    fb::Table v = t.table(value_field);
    if (!type || !v.ok) return false;
    auto one = [&](size_t pos) {
        float q[4];
        quat_unpack(v.b.at<uint16_t>(pos), v.b.at<uint16_t>(pos + 2), v.b.at<uint16_t>(pos + 4), q);
        out.q.insert(out.q.end(), q, q + 4);
        out.at.push_back((int64_t)pos);
    };
    if (type == 1) {
        uint16_t o = v.field_off(0);
        if (o) one(v.pos + o);
        else out.q.insert(out.q.end(), {0, 0, 0, 1}), out.at.push_back(-1);
        return true;
    }
    fb::Vec vals = v.vec(type == 2 ? 0 : 1);
    if (type > 4 || !vals.fits(6)) return false;
    for (uint32_t i = 0; i < vals.count; i++) one(vals.pos + i * 6);
    if (type >= 3) {
        fb::Vec fr = v.vec(0);
        if (!fr.fits(type == 3 ? 2 : 1)) return false;
        for (uint32_t i = 0; i < fr.count; i++) out.frames.push_back(type == 3 ? fr.scalar<uint16_t>(i) : fr.scalar<uint8_t>(i));
    }
    return !out.q.empty();
}

bool Animation::parse(const Bytes &data, std::string &err) {
    file = data;
    fb::Table root = fb::Table::root(fb::Buf{file.data(), file.size()});
    if (!root.ok) { err = "not an animation"; return false; }
    fb::Table info = root.table(0);
    loops = info.scalar<uint32_t>(0) != 0;
    frames = info.scalar<uint32_t>(1);
    fps = info.scalar<uint32_t>(2, 30);
    fb::Vec tr = root.table(1).vec(0);
    if (!tr.fits(4)) { err = "not an animation"; return false; }
    for (uint32_t i = 0; i < tr.count; i++) {
        fb::Table t = tr.table(i);
        BoneTrack bt;
        bt.bone = t.string(0);
        bt.has_s = read_vec_track(t, 1, 2, bt.s);
        bt.has_r = read_rot_track(t, 3, 4, bt.r);
        bt.has_t = read_vec_track(t, 5, 6, bt.t);
        tracks.push_back(std::move(bt));
    }
    if (tracks.empty()) { err = "no bone tracks"; return false; }
    return true;
}

bool Animation::set_rotation_key(int track, size_t key, const float q[4]) {
    RotTrack &r = tracks[track].r;
    if (key >= r.at.size() || r.at[key] < 0) return false;
    uint16_t p[3];
    quat_pack(q, p);
    std::memcpy(file.data() + r.at[key], p, 6);
    quat_unpack(p[0], p[1], p[2], &r.q[key * 4]);
    return true;
}

// value at frame f: keyed (frames listed), every frame, or fixed
static void sample_vec(const VecTrack &tr, float f, float o[3]) {
    size_t n = tr.v.size() / 3;
    if (!n) return;
    if (n == 1) { std::memcpy(o, tr.v.data(), 12); return; }
    float a = 0, b = 0;
    size_t i0 = 0, i1 = 0;
    if (tr.frames.empty()) {
        float x = std::clamp(f, 0.0f, (float)(n - 1));
        i0 = (size_t)x, i1 = std::min(i0 + 1, n - 1), a = x - (float)i0;
    } else {
        size_t k = 0;
        while (k + 1 < tr.frames.size() && tr.frames[k + 1] <= f) k++;
        i0 = std::min(k, n - 1), i1 = std::min(k + 1, n - 1);
        float f0 = tr.frames[i0], f1 = tr.frames[std::min(i1, tr.frames.size() - 1)];
        a = f1 > f0 ? std::clamp((f - f0) / (f1 - f0), 0.0f, 1.0f) : 0;
    }
    b = a;
    for (int c = 0; c < 3; c++) o[c] = tr.v[i0 * 3 + c] * (1 - b) + tr.v[i1 * 3 + c] * b;
}

static void sample_rot(const RotTrack &tr, float f, float o[4]) {
    size_t n = tr.q.size() / 4;
    if (!n) return;
    if (n == 1) { std::memcpy(o, tr.q.data(), 16); return; }
    size_t i0, i1;
    float a;
    if (tr.frames.empty()) {
        float x = std::clamp(f, 0.0f, (float)(n - 1));
        i0 = (size_t)x, i1 = std::min(i0 + 1, n - 1), a = x - (float)i0;
    } else {
        size_t k = 0;
        while (k + 1 < tr.frames.size() && tr.frames[k + 1] <= f) k++;
        i0 = std::min(k, n - 1), i1 = std::min(k + 1, n - 1);
        float f0 = tr.frames[i0], f1 = tr.frames[std::min(i1, tr.frames.size() - 1)];
        a = f1 > f0 ? std::clamp((f - f0) / (f1 - f0), 0.0f, 1.0f) : 0;
    }
    quat_slerp(&tr.q[i0 * 4], &tr.q[i1 * 4], a, o);
}

static void mat_from_sqt(const float s[3], const float q[4], const float t[3], float m[16]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float R[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                  2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                  2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)};  // row-major
    mat_identity(m);
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) m[c * 4 + r] = R[r * 3 + c] * s[c];
    m[12] = t[0], m[13] = t[1], m[14] = t[2];
}

// rest rotation: x, then y, then z (R = Rz Ry Rx) - checked against the inverse bind matrices
void quat_from_euler_xyz(const float r[3], float q[4]) {
    float cx = std::cos(r[0] / 2), sx = std::sin(r[0] / 2), cy = std::cos(r[1] / 2), sy = std::sin(r[1] / 2);
    float cz = std::cos(r[2] / 2), sz = std::sin(r[2] / 2);
    q[0] = cz * cy * sx - sz * sy * cx;
    q[1] = cz * sy * cx + sz * cy * sx;
    q[2] = sz * cy * cx - cz * sy * sx;
    q[3] = cz * cy * cx + sz * sy * sx;
}

void quat_mul(const float a[4], const float b[4], float o[4]) {
    float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    std::memcpy(o, r, 16);
}

int Animation::turn(int track, const float dq[4]) {
    RotTrack &r = tracks[track].r;
    int n = 0;
    for (size_t k = 0; k < r.at.size(); k++) {
        float q[4];
        quat_mul(&r.q[k * 4], dq, q);
        n += set_rotation_key(track, k, q);
    }
    return n;
}

void evaluate_pose(const Skeleton &sk, const Animation *anim, float frame, std::vector<float> &world) {
    size_t n = sk.bones.size();
    world.assign(n * 16, 0.0f);
    std::vector<const BoneTrack *> tr(n, nullptr);
    if (anim)
        for (const BoneTrack &t : anim->tracks) {
            int b = sk.find(t.bone);
            if (b >= 0) tr[b] = &t;
        }
    for (size_t i = 0; i < n; i++) {
        const Bone &b = sk.bones[i];
        float s[3], q[4], t[3];
        std::memcpy(s, b.s, 12), std::memcpy(t, b.t, 12);
        quat_from_euler_xyz(b.r, q);
        if (tr[i]) {
            if (tr[i]->has_s) sample_vec(tr[i]->s, frame, s);
            if (tr[i]->has_r) sample_rot(tr[i]->r, frame, q);
            if (tr[i]->has_t) sample_vec(tr[i]->t, frame, t);
        }
        float local[16];
        mat_from_sqt(s, q, t, local);
        if (b.parent >= 0) mat_mul(&world[b.parent * 16], local, &world[i * 16]);
        else std::memcpy(&world[i * 16], local, 64);
    }
}

void skin_matrices(const Skeleton &sk, const std::vector<float> &world, std::vector<float> &skin) {
    size_t nj = sk.inverse_bind.size();
    skin.assign(nj * 16, 0.0f);
    for (size_t j = 0; j < nj; j++) {
        int b = sk.joint_bone[j];
        if (b < 0) { mat_identity(&skin[j * 16]); continue; }
        mat_mul(&world[b * 16], sk.inverse_bind[j].data(), &skin[j * 16]);
    }
}

}  // namespace ls
