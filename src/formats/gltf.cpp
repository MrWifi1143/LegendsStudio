#include "gltf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>

#include "../core/json.h"
#include "miniz.h"
#include "level.h"
#include "material.h"
#include "texture.h"
#include "meshio.h"
#include "model.h"
#include "rig.h"
#include "skeleton.h"

namespace ls {

// ---- shared ----

static void quat_to_mat(const float q[4], float m[16]) {  // column-major rotation
    float x = q[0], y = q[1], z = q[2], w = q[3];
    mat_identity(m);
    m[0] = 1 - 2 * (y * y + z * z), m[1] = 2 * (x * y + z * w), m[2] = 2 * (x * z - y * w);
    m[4] = 2 * (x * y - z * w), m[5] = 1 - 2 * (x * x + z * z), m[6] = 2 * (y * z + x * w);
    m[8] = 2 * (x * z + y * w), m[9] = 2 * (y * z - x * w), m[10] = 1 - 2 * (x * x + y * y);
}

static void xform_point(const float m[16], const float *p, float *o) {
    float r[3];
    for (int i = 0; i < 3; i++) r[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
    std::memcpy(o, r, 12);
}

static void xform_dir(const float m[16], const float *p, float *o) {
    float r[3];
    for (int i = 0; i < 3; i++) r[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2];
    std::memcpy(o, r, 12);
}

static std::string ext_of(const std::string &f) {
    size_t d = f.rfind('.');
    std::string e = d == std::string::npos ? "" : f.substr(d + 1);
    for (char &c : e) c = (char)std::tolower((unsigned char)c);
    return e;
}

static std::string dir_of(const std::string &f) {
    size_t s = f.find_last_of("/\\");
    return s == std::string::npos ? "" : f.substr(0, s + 1);
}

// ---- export ----

namespace {

struct BinWriter {
    std::string bin, views, accs;
    int nviews = 0, naccs = 0;
    int view(const void *p, size_t n, int target) {
        while (bin.size() % 4) bin += '\0';
        size_t off = bin.size();
        bin.append((const char *)p, n);
        char b[160];
        std::snprintf(b, sizeof b, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu%s}", nviews ? "," : "", off, n,
                      target == 1 ? ",\"target\":34962" : target == 2 ? ",\"target\":34963" : "");
        views += b;
        return nviews++;
    }
    int acc(int view, int ctype, size_t count, const char *type, bool normalized = false, const std::string &minmax = "") {
        char b[200];
        std::snprintf(b, sizeof b, "%s{\"bufferView\":%d,\"componentType\":%d,\"count\":%zu,\"type\":\"%s\"%s", naccs ? "," : "", view,
                      ctype, count, type, normalized ? ",\"normalized\":true" : "");
        accs += b + minmax + "}";
        return naccs++;
    }
};

std::string fnum(float v) {
    if (!std::isfinite(v)) v = 0;
    char b[32];
    std::snprintf(b, sizeof b, "%.9g", v);
    return b;
}

std::string farr(const float *v, int n) {
    std::string s = "[";
    for (int i = 0; i < n; i++) s += (i ? "," : "") + fnum(v[i]);
    return s + "]";
}

}  // namespace

bool export_gltf(Game &g, const std::string &trmdl, const std::string &out_file, std::string &err) {
    ModelFile mf;
    if (!read_model_file(g, trmdl, mf, err)) return false;
    MeshFile mesh;
    if (!read_mesh(g, mf.meshes[0], mesh, err)) return false;
    Skeleton sk;
    bool skinned_model = false;
    {  // (a character's part: the body's skeleton - with the part's own attached, when it has one)
        RigFiles rf = rig_files(g, trmdl);
        std::string e2;
        if (!rf.skeleton.empty() && rig_skeleton(g, rf, sk, nullptr, e2) && !sk.bones.empty()) skinned_model = true;
    }
    // the palette slots that have a bone (a part's attached skeleton leaves gaps - other parts' slots): the skin's
    // joints, in order; blend indices renumbered to them
    std::vector<int> slot_joint;
    std::vector<size_t> skin_slots;
    if (skinned_model)
        for (size_t k = 0; k < sk.inverse_bind.size(); k++) {
            bool has = k < sk.joint_bone.size() && sk.joint_bone[k] >= 0;
            slot_joint.push_back(has ? (int)skin_slots.size() : 0);
            if (has) skin_slots.push_back(k);
        }
    BinWriter w;
    std::map<std::string, int> mats;
    std::vector<std::string> mat_order;
    std::string mats_json, meshes_json, nodes_json;
    int nnodes = 0;
    std::vector<int> scene_nodes;
    // the skeleton's bones: nodes 0..n-1
    if (skinned_model) {
        std::vector<std::vector<int>> kids(sk.bones.size());
        for (size_t i = 0; i < sk.bones.size(); i++)
            if (sk.bones[i].parent >= 0 && sk.bones[i].parent < (int)sk.bones.size()) kids[sk.bones[i].parent].push_back((int)i);
            else scene_nodes.push_back((int)i);
        for (size_t i = 0; i < sk.bones.size(); i++) {
            const Bone &b = sk.bones[i];
            float q[4];
            quat_from_euler_xyz(b.r, q);
            nodes_json += std::string(i ? "," : "") + "{\"name\":" + json_escape(b.name) + ",\"translation\":" + farr(b.t, 3) +
                          ",\"rotation\":" + farr(q, 4) + ",\"scale\":" + farr(b.s, 3);
            if (!kids[i].empty()) {
                nodes_json += ",\"children\":[";
                for (size_t k = 0; k < kids[i].size(); k++) nodes_json += (k ? "," : "") + std::to_string(kids[i][k]);
                nodes_json += "]";
            }
            nodes_json += "}";
        }
        nnodes = (int)sk.bones.size();
    }
    int ibm = -1;
    size_t nj = skinned_model ? skin_slots.size() : 0;
    if (nj) {
        std::vector<float> m(nj * 16);
        for (size_t j = 0; j < nj; j++) std::memcpy(&m[j * 16], sk.inverse_bind[skin_slots[j]].data(), 64);
        ibm = w.acc(w.view(m.data(), m.size() * 4, 0), 5126, nj, "MAT4");
    }
    int nmeshes = 0;
    for (const Shape &s : mesh.shapes) {
        if (!s.nverts || s.idx.empty()) continue;
        const std::vector<float> *pos = s.find(1), *nrm = s.find(2), *uv0 = s.find(6, 0), *uv1 = s.find(6, 1), *col = s.find(5);
        const std::vector<float> *ji = s.find(7), *jw = s.find(8);
        if (!pos) continue;
        std::string attrs;
        std::vector<float> p3(s.nverts * 3);
        float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        for (uint32_t v = 0; v < s.nverts; v++)
            for (int c = 0; c < 3; c++) p3[v * 3 + c] = (*pos)[v * 4 + c], lo[c] = std::min(lo[c], p3[v * 3 + c]), hi[c] = std::max(hi[c], p3[v * 3 + c]);
        attrs += "\"POSITION\":" + std::to_string(w.acc(w.view(p3.data(), p3.size() * 4, 1), 5126, s.nverts, "VEC3", false,
                                                         ",\"min\":" + farr(lo, 3) + ",\"max\":" + farr(hi, 3)));
        if (nrm) {
            std::vector<float> n3(s.nverts * 3);
            for (uint32_t v = 0; v < s.nverts; v++) {
                const float *n = &(*nrm)[v * 4];
                float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                for (int c = 0; c < 3; c++) n3[v * 3 + c] = l > 1e-8f ? n[c] / l : (c == 1);
            }
            attrs += ",\"NORMAL\":" + std::to_string(w.acc(w.view(n3.data(), n3.size() * 4, 1), 5126, s.nverts, "VEC3"));
        }
        int layer = 0;
        for (const std::vector<float> *uv : {uv0, uv1}) {
            if (!uv) continue;
            std::vector<float> t2(s.nverts * 2);
            for (uint32_t v = 0; v < s.nverts; v++) t2[v * 2] = (*uv)[v * 4], t2[v * 2 + 1] = 1 - (*uv)[v * 4 + 1];  // (glTF's v runs down)
            attrs += ",\"TEXCOORD_" + std::to_string(layer++) + "\":" + std::to_string(w.acc(w.view(t2.data(), t2.size() * 4, 1), 5126, s.nverts, "VEC2"));
        }
        if (col) attrs += ",\"COLOR_0\":" + std::to_string(w.acc(w.view(col->data(), col->size() * 4, 1), 5126, s.nverts, "VEC4"));
        bool skin = nj && ji && jw;
        if (skin) {
            std::vector<uint16_t> j4(s.nverts * 4);
            std::vector<float> w4(s.nverts * 4);
            for (uint32_t v = 0; v < s.nverts; v++) {
                float sum = 0;
                for (int c = 0; c < 4; c++) {
                    uint32_t j = (uint32_t)(*ji)[v * 4 + c];
                    float x = (*jw)[v * 4 + c];
                    if (j >= slot_joint.size() || (j && !slot_joint[j] && (j >= sk.joint_bone.size() || sk.joint_bone[j] < 0))) j = 0, x = 0;
                    else j = (uint32_t)slot_joint[j];
                    j4[v * 4 + c] = (uint16_t)j, w4[v * 4 + c] = x, sum += x;
                }
                if (sum <= 0) w4[v * 4] = 1, sum = 1;
                for (int c = 0; c < 4; c++) w4[v * 4 + c] /= sum;
            }
            attrs += ",\"JOINTS_0\":" + std::to_string(w.acc(w.view(j4.data(), j4.size() * 2, 1), 5123, s.nverts, "VEC4"));
            attrs += ",\"WEIGHTS_0\":" + std::to_string(w.acc(w.view(w4.data(), w4.size() * 4, 1), 5126, s.nverts, "VEC4"));
        }
        std::string prims;
        for (size_t k = 0; k < s.parts.size(); k++) {
            const ShapePart &p = s.parts[k];
            if (!p.count || p.first + p.count > s.idx.size()) continue;
            auto it = mats.find(p.material);
            if (it == mats.end()) {
                it = mats.emplace(p.material, (int)mats.size()).first;
                mat_order.push_back(p.material);
            }
            int ia = w.acc(w.view(&s.idx[p.first], (size_t)p.count * 4, 2), 5125, p.count, "SCALAR");
            prims += std::string(prims.empty() ? "" : ",") + "{\"attributes\":{" + attrs + "},\"indices\":" + std::to_string(ia) +
                     ",\"material\":" + std::to_string(it->second) + "}";
        }
        if (prims.empty()) continue;
        meshes_json += std::string(nmeshes ? "," : "") + "{\"name\":" + json_escape(s.name) + ",\"primitives\":[" + prims + "]}";
        nodes_json += std::string(nnodes ? "," : "") + "{\"name\":" + json_escape(s.name) + ",\"mesh\":" + std::to_string(nmeshes) +
                      (skin ? ",\"skin\":0" : "") + "}";
        scene_nodes.push_back(nnodes++);
        nmeshes++;
    }
    if (!nmeshes) { err = trmdl + ": nothing to export"; return false; }
    // the materials, each with its colour map: the albedo with the layer colours put in (the game's Pokemon colour a
    // white albedo through a layer mask), as PNG in the buffer
    std::map<std::string, Material> game_mats;
    std::string e3;
    load_materials(g, trmdl, game_mats, e3);
    std::string images_json, textures_json;
    int nimages = 0;
    bool used_transform = false;
    std::map<std::string, std::vector<uint8_t>> decoded;  // (by texture path)
    std::map<std::string, std::pair<uint32_t, uint32_t>> sizes;
    auto decode = [&](const std::string &path) -> const std::vector<uint8_t> * {
        auto it = decoded.find(path);
        if (it != decoded.end()) return it->second.empty() ? nullptr : &it->second;
        std::vector<uint8_t> &px = decoded[path];
        int fi = g.find(fnv1a64(path));
        Bytes b;
        Bntx t;
        uint32_t w = 0, h = 0;
        std::string e4;
        if (fi >= 0 && g.read(g.files()[fi], b, e4) && t.parse(b, e4) && t.rgba(0, 0, px, w, h, e4)) sizes[path] = {w, h};
        else px.clear();
        return px.empty() ? nullptr : &px;
    };
    auto to_lin = [](uint8_t c) { float x = c / 255.0f; return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); };
    auto to_srgb = [](float x) {
        x = std::clamp(x, 0.0f, 1.0f);
        return (uint8_t)std::lround((x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f) * 255);
    };
    for (size_t mi = 0; mi < mat_order.size(); mi++) {
        const std::string &name = mat_order[mi];
        auto it = game_mats.find(name);
        std::string m = "{\"name\":" + json_escape(name);
        if (it != game_mats.end()) {
            const Material &mt = it->second;
            auto tex = [&](const char *k) { auto x = mt.textures.find(k); return x == mt.textures.end() ? std::string() : x->second; };
            std::string alb = tex("BaseColorMap"), lym = tex("LayerMaskMap");
            std::array<float, 4> base = mt.vec4("BaseColor", {1, 1, 1, 1}), so = mt.vec4("UVScaleOffset", {1, 1, 0, 0});
            if (so[0] == 0 && so[1] == 0) so = {1, 1, 0, 0};
            const std::vector<uint8_t> *a = alb.empty() ? nullptr : decode(alb), *l = nullptr;
            bool layered = false;
            for (int k = 1; k <= 4; k++) layered |= mt.vec4s.count("BaseColorLayer" + std::to_string(k)) != 0;
            if (layered && !lym.empty()) l = decode(lym);
            std::vector<uint8_t> out;
            uint32_t ow = 0, oh = 0;
            bool transform = false;
            if (a && l) {  // baked at the layer mask's size, over the unscaled uvs
                auto [aw, ah] = sizes[alb];
                auto [lw, lh] = sizes[lym];
                ow = lw, oh = lh;
                out.resize((size_t)ow * oh * 4);
                for (uint32_t y = 0; y < oh; y++)
                    for (uint32_t x = 0; x < ow; x++) {
                        float u = (x + 0.5f) / ow, v = (y + 0.5f) / oh;
                        float au = u * so[0] + so[2], av = v * so[1] + so[3];
                        au -= std::floor(au), av -= std::floor(av);
                        const uint8_t *ap = &(*a)[((size_t)std::min(ah - 1, (uint32_t)(av * ah)) * aw + std::min(aw - 1, (uint32_t)(au * aw))) * 4];
                        const uint8_t *lp = &(*l)[((size_t)y * lw + x) * 4];
                        float c[3], t[3];
                        for (int k = 0; k < 3; k++) t[k] = to_lin(ap[k]), c[k] = t[k] * base[k];
                        for (int L = 0; L < 4; L++) {
                            auto lc = mt.vec4("BaseColorLayer" + std::to_string(L + 1), {1, 1, 1, 0});
                            float w = lp[L] / 255.0f;
                            for (int k = 0; k < 3; k++) c[k] = c[k] * (1 - w) + lc[k] * t[k] * w;
                        }
                        uint8_t *o = &out[((size_t)y * ow + x) * 4];
                        for (int k = 0; k < 3; k++) o[k] = to_srgb(c[k]);
                        o[3] = ap[3];
                    }
            } else if (a) {
                auto [aw, ah] = sizes[alb];
                ow = aw, oh = ah, out = *a;
                transform = so[0] != 1 || so[1] != 1 || so[2] != 0 || so[3] != 0;
            }
            if (!out.empty()) {
                size_t pn = 0;
                void *png = tdefl_write_image_to_png_file_in_memory(out.data(), (int)ow, (int)oh, 4, &pn);
                if (png) {
                    int view = w.view(png, pn, 0);
                    mz_free(png);
                    images_json += std::string(nimages ? "," : "") + "{\"name\":" + json_escape(name) + ",\"mimeType\":\"image/png\",\"bufferView\":" + std::to_string(view) + "}";
                    textures_json += std::string(nimages ? "," : "") + "{\"source\":" + std::to_string(nimages) + "}";
                    m += ",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":" + std::to_string(nimages);
                    if (transform) {
                        float sc[2] = {so[0], so[1]}, of[2] = {so[2], so[3]};
                        m += ",\"extensions\":{\"KHR_texture_transform\":{\"offset\":" + farr(of, 2) + ",\"scale\":" + farr(sc, 2) + "}}";
                        used_transform = true;
                    }
                    m += "}";
                    if (!l) m += ",\"baseColorFactor\":" + farr(base.data(), 4);
                    m += ",\"metallicFactor\":0,\"roughnessFactor\":0.8}";
                    nimages++;
                }
            }
            if (mt.option("EnableAlphaTest")) m += ",\"alphaMode\":\"MASK\",\"alphaCutoff\":" + fnum(mt.num("DiscardValue", 0.5f));
        }
        mats_json += std::string(mi ? "," : "") + m + "}";
    }
    while (w.bin.size() % 4) w.bin += '\0';
    bool glb = ext_of(out_file) == "glb";
    std::string bin_name = out_file.substr(dir_of(out_file).size());
    bin_name = bin_name.substr(0, bin_name.rfind('.')) + ".bin";
    std::string j = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Legends Studio\",\"extras\":{\"source\":" + json_escape(trmdl) + "}}";
    j += ",\"scene\":0,\"scenes\":[{\"nodes\":[";
    for (size_t i = 0; i < scene_nodes.size(); i++) j += (i ? "," : "") + std::to_string(scene_nodes[i]);
    j += "]}],\"nodes\":[" + nodes_json + "],\"meshes\":[" + meshes_json + "]";
    if (!mats_json.empty()) j += ",\"materials\":[" + mats_json + "]";
    if (nimages) j += ",\"images\":[" + images_json + "],\"textures\":[" + textures_json + "]";
    if (used_transform) j += ",\"extensionsUsed\":[\"KHR_texture_transform\"]";
    if (nj) {
        j += ",\"skins\":[{\"inverseBindMatrices\":" + std::to_string(ibm) + ",\"joints\":[";
        for (size_t k = 0; k < nj; k++) j += (k ? "," : "") + std::to_string(sk.joint_bone[skin_slots[k]]);
        j += "]}]";
    }
    j += ",\"buffers\":[{\"byteLength\":" + std::to_string(w.bin.size()) + (glb ? "" : ",\"uri\":" + json_escape(bin_name)) + "}]";
    j += ",\"bufferViews\":[" + w.views + "],\"accessors\":[" + w.accs + "]}";
    if (glb) {
        while (j.size() % 4) j += ' ';
        Bytes out;
        auto u32 = [&](uint32_t v) { out.insert(out.end(), (uint8_t *)&v, (uint8_t *)&v + 4); };
        u32(0x46546C67), u32(2), u32((uint32_t)(12 + 8 + j.size() + 8 + w.bin.size()));
        u32((uint32_t)j.size()), u32(0x4E4F534A);
        out.insert(out.end(), j.begin(), j.end());
        u32((uint32_t)w.bin.size()), u32(0x004E4942);
        out.insert(out.end(), w.bin.begin(), w.bin.end());
        if (!write_file(out_file, out.data(), out.size())) { err = "can't write " + out_file; return false; }
    } else {
        if (!write_file(out_file, (const uint8_t *)j.data(), j.size()) ||
            !write_file(dir_of(out_file) + bin_name, (const uint8_t *)w.bin.data(), w.bin.size())) {
            err = "can't write " + out_file;
            return false;
        }
    }
    return true;
}

// ---- glTF import ----

namespace {

std::string b64decode(const std::string &s) {
    static int t[256];
    static bool init = false;
    if (!init) {
        for (int &x : t) x = -1;
        const char *a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; i++) t[(unsigned char)a[i]] = i;
        init = true;
    }
    std::string o;
    int val = 0, bits = -8;
    for (unsigned char c : s) {
        if (t[c] < 0) continue;
        val = (val << 6) | t[c], bits += 6;
        if (bits >= 0) o += (char)((val >> bits) & 0xff), bits -= 8;
    }
    return o;
}

struct GltfFile {
    Json j;
    std::string dir;  // (the file's folder: images beside it)
    std::vector<Bytes> buffers;
    std::vector<std::string> warnings;

    // an accessor's elements as floats (comps per element)
    bool read(int ai, std::vector<float> &out, int &comps, bool as_int = false) {
        const Json &a = j["accessors"][(size_t)ai];
        if (a.type != Json::Obj) return false;
        static const std::map<std::string, int> kc = {{"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
        auto it = kc.find(a["type"].string());
        if (it == kc.end()) return false;
        comps = it->second;
        size_t count = (size_t)a["count"].number();
        int ct = a["componentType"].integer();
        bool norm = a["normalized"].type == Json::Bool && a["normalized"].b;
        int csz = ct == 5120 || ct == 5121 ? 1 : ct == 5122 || ct == 5123 ? 2 : 4;
        out.assign(count * comps, 0.0f);
        if (a.has("sparse")) warnings.push_back("a sparse accessor was read without its sparse values");
        if (!a.has("bufferView")) return true;
        const Json &v = j["bufferViews"][(size_t)a["bufferView"].integer()];
        int bi = v["buffer"].integer(0);
        if (bi < 0 || bi >= (int)buffers.size()) return false;
        const Bytes &b = buffers[bi];
        size_t base = (size_t)v["byteOffset"].number() + (size_t)a["byteOffset"].number();
        size_t stride = v.has("byteStride") ? (size_t)v["byteStride"].number() : (size_t)(csz * comps);
        if (count && base + (count - 1) * stride + (size_t)csz * comps > b.size()) return false;
        for (size_t e = 0; e < count; e++)
            for (int c = 0; c < comps; c++) {
                const uint8_t *p = b.data() + base + e * stride + (size_t)c * csz;
                float x = 0;
                switch (ct) {
                case 5120: { int8_t q = (int8_t)*p; x = norm && !as_int ? std::max(q / 127.0f, -1.0f) : q; break; }
                case 5121: x = norm && !as_int ? *p / 255.0f : *p; break;
                case 5122: { int16_t q; std::memcpy(&q, p, 2); x = norm && !as_int ? std::max(q / 32767.0f, -1.0f) : q; break; }
                case 5123: { uint16_t q; std::memcpy(&q, p, 2); x = norm && !as_int ? q / 65535.0f : q; break; }
                case 5125: { uint32_t q; std::memcpy(&q, p, 4); x = (float)q; break; }
                case 5126: std::memcpy(&x, p, 4); break;
                default: return false;
                }
                out[e * comps + c] = x;
            }
        return true;
    }

    // indices exactly (as floats they lose precision past 2^24 vertices: big maps)
    bool read_idx(int ai, std::vector<uint32_t> &out) {
        const Json &a = j["accessors"][(size_t)ai];
        if (a.type != Json::Obj || a["type"].string() != "SCALAR") return false;
        size_t count = (size_t)a["count"].number();
        int ct = a["componentType"].integer();
        int csz = ct == 5121 ? 1 : ct == 5123 ? 2 : ct == 5125 ? 4 : 0;
        if (!csz) return false;
        out.assign(count, 0);
        if (!a.has("bufferView")) return true;
        const Json &v = j["bufferViews"][(size_t)a["bufferView"].integer()];
        int bi = v["buffer"].integer(0);
        if (bi < 0 || bi >= (int)buffers.size()) return false;
        const Bytes &b = buffers[bi];
        size_t base = (size_t)v["byteOffset"].number() + (size_t)a["byteOffset"].number();
        size_t stride = v.has("byteStride") ? (size_t)v["byteStride"].number() : (size_t)csz;
        if (count && base + (count - 1) * stride + (size_t)csz > b.size()) return false;
        for (size_t e = 0; e < count; e++) {
            const uint8_t *q = b.data() + base + e * stride;
            if (csz == 1) out[e] = *q;
            else if (csz == 2) { uint16_t x; std::memcpy(&x, q, 2); out[e] = x; }
            else std::memcpy(&out[e], q, 4);
        }
        return true;
    }

    void local(const Json &n, float m[16]) {
        if (n["matrix"].size() == 16) {
            for (int i = 0; i < 16; i++) m[i] = (float)n["matrix"][(size_t)i].number();
            return;
        }
        float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
        for (int i = 0; i < 3 && n["translation"].size() == 3; i++) t[i] = (float)n["translation"][(size_t)i].number();
        for (int i = 0; i < 4 && n["rotation"].size() == 4; i++) r[i] = (float)n["rotation"][(size_t)i].number();
        for (int i = 0; i < 3 && n["scale"].size() == 3; i++) s[i] = (float)n["scale"][(size_t)i].number();
        quat_to_mat(r, m);
        for (int c = 0; c < 3; c++)
            for (int k = 0; k < 3; k++) m[c * 4 + k] *= s[c];
        m[12] = t[0], m[13] = t[1], m[14] = t[2];
    }
};

}  // namespace

// the JSON and its buffers
static bool open_gltf(const std::string &file, GltfFile &gf, std::string &err) {
    Bytes raw;
    if (!read_file(file, raw)) { err = "can't read " + file; return false; }
    std::string text;
    Bytes glb_bin;
    bool glb = raw.size() >= 12 && !std::memcmp(raw.data(), "glTF", 4);
    if (glb) {
        size_t at = 12;
        while (at + 8 <= raw.size()) {
            uint32_t len, type;
            std::memcpy(&len, &raw[at], 4), std::memcpy(&type, &raw[at + 4], 4);
            if (at + 8 + len > raw.size()) break;
            if (type == 0x4E4F534A) text.assign((const char *)&raw[at + 8], len);
            else if (type == 0x004E4942) glb_bin.assign(raw.begin() + (long)at + 8, raw.begin() + (long)(at + 8 + len));
            at += 8 + ((len + 3) & ~3u);
        }
    } else text.assign((const char *)raw.data(), raw.size());
    if (!Json::parse(text, gf.j, err)) { err = file + ": " + err; return false; }
    gf.dir = dir_of(file);
    const Json &j = gf.j;
    for (size_t i = 0; i < j["buffers"].size(); i++) {
        const Json &b = j["buffers"][i];
        Bytes data;
        const std::string &uri = b["uri"].string();
        if (uri.empty()) data = glb_bin;
        else if (uri.rfind("data:", 0) == 0) {
            size_t c = uri.find(',');
            std::string d = b64decode(c == std::string::npos ? "" : uri.substr(c + 1));
            data.assign(d.begin(), d.end());
        } else {
            std::string path = dir_of(file);
            for (size_t k = 0; k < uri.size(); k++)  // (%20 and the like)
                if (uri[k] == '%' && k + 2 < uri.size()) path += (char)std::strtol(uri.substr(k + 1, 2).c_str(), nullptr, 16), k += 2;
                else path += uri[k];
            if (!read_file(path, data)) { err = "can't read " + path; return false; }
        }
        gf.buffers.push_back(std::move(data));
    }
    return true;
}

static void read_rig(GltfFile &gf, GltfRig &rig);

bool load_gltf(const std::string &file, ImportScene &out, std::string &err) {
    GltfFile gf;
    if (!open_gltf(file, gf, err)) return false;
    const Json &j = gf.j;
    read_rig(gf, out.rig);
    // node world matrices (from every scene's roots; nodes no scene holds as identity-parented)
    size_t nn = j["nodes"].size();
    std::vector<std::vector<float>> world(nn, std::vector<float>(16, 0));
    std::vector<int> parent(nn, -1);
    for (size_t i = 0; i < nn; i++)
        for (size_t k = 0; k < j["nodes"][i]["children"].size(); k++) {
            int c = j["nodes"][i]["children"][k].integer();
            if (c >= 0 && c < (int)nn) parent[c] = (int)i;
        }
    std::vector<bool> done(nn, false);
    std::function<void(size_t)> solve = [&](size_t i) {
        if (done[i]) return;
        done[i] = true;  // (set first: a cycle stops here)
        float l[16];
        gf.local(j["nodes"][i], l);
        if (parent[i] >= 0) {
            solve((size_t)parent[i]);
            mat_mul(world[parent[i]].data(), l, world[i].data());
        } else std::memcpy(world[i].data(), l, 64);
    };
    for (size_t i = 0; i < nn; i++) solve(i);
    for (size_t ni = 0; ni < nn; ni++) {
        const Json &node = j["nodes"][ni];
        if (!node.has("mesh")) continue;
        const Json &mesh = j["meshes"][(size_t)node["mesh"].integer()];
        std::string mesh_name = !mesh["name"].string().empty() ? mesh["name"].string() : node["name"].string();
        const Json *skin = node.has("skin") ? &j["skins"][(size_t)node["skin"].integer()] : nullptr;
        std::vector<std::string> jnames;
        std::vector<std::vector<float>> jmat;  // joint world * inverse bind
        if (skin) {
            std::vector<float> ibm;
            int comps = 0;
            bool has_ibm = skin->has("inverseBindMatrices") && gf.read((*skin)["inverseBindMatrices"].integer(), ibm, comps) && comps == 16;
            for (size_t k = 0; k < (*skin)["joints"].size(); k++) {
                int jn = (*skin)["joints"][k].integer();
                jnames.push_back(jn >= 0 && jn < (int)nn ? j["nodes"][(size_t)jn]["name"].string() : "");
                std::vector<float> m(16);
                float ib[16];
                if (has_ibm && (k + 1) * 16 <= ibm.size()) std::memcpy(ib, &ibm[k * 16], 64);
                else mat_identity(ib);
                if (jn >= 0 && jn < (int)nn) mat_mul(world[jn].data(), ib, m.data());
                else mat_identity(m.data());
                jmat.push_back(m);
            }
        }
        for (size_t pi = 0; pi < mesh["primitives"].size(); pi++) {
            const Json &pr = mesh["primitives"][pi];
            int mode = pr["mode"].integer(4);
            if (mode != 4) { out.warnings.push_back(mesh_name + ": a primitive that isn't triangles was skipped"); continue; }
            const Json &at = pr["attributes"];
            ImportPrim p;
            p.mesh = mesh_name;
            if (pr.has("material")) p.material = j["materials"][(size_t)pr["material"].integer()]["name"].string();
            int comps = 0;
            std::vector<float> tmp;
            if (!at.has("POSITION") || !gf.read(at["POSITION"].integer(), p.pos, comps) || comps != 3) {
                out.warnings.push_back(mesh_name + ": a primitive without positions was skipped");
                continue;
            }
            size_t nv = p.verts();
            if (at.has("NORMAL") && gf.read(at["NORMAL"].integer(), tmp, comps) && comps == 3 && tmp.size() == nv * 3) p.nrm = tmp;
            if (at.has("TEXCOORD_0") && gf.read(at["TEXCOORD_0"].integer(), tmp, comps) && comps == 2 && tmp.size() == nv * 2) p.uv0 = tmp;
            if (at.has("TEXCOORD_1") && gf.read(at["TEXCOORD_1"].integer(), tmp, comps) && comps == 2 && tmp.size() == nv * 2) p.uv1 = tmp;
            if (at.has("COLOR_0") && gf.read(at["COLOR_0"].integer(), tmp, comps) && (comps == 3 || comps == 4) && tmp.size() == nv * comps) {
                p.col.resize(nv * 4);
                for (size_t v = 0; v < nv; v++)
                    for (int c = 0; c < 4; c++) p.col[v * 4 + c] = c < comps ? tmp[v * comps + c] : 1.0f;
            }
            if (pr.has("indices")) {
                if (!gf.read_idx(pr["indices"].integer(), p.idx)) { out.warnings.push_back(mesh_name + ": unreadable indices"); continue; }
            } else
                for (size_t v = 0; v < nv; v++) p.idx.push_back((uint32_t)v);
            p.idx.resize(p.idx.size() / 3 * 3);
            bool bad = false;
            for (uint32_t x : p.idx) bad |= x >= nv;
            if (bad) { out.warnings.push_back(mesh_name + ": indices past its vertices"); continue; }
            std::vector<float> jw;
            if (skin && at.has("JOINTS_0") && at.has("WEIGHTS_0") && gf.read(at["JOINTS_0"].integer(), tmp, comps, true) && comps == 4 &&
                tmp.size() == nv * 4 && gf.read(at["WEIGHTS_0"].integer(), jw, comps) && comps == 4 && jw.size() == nv * 4) {
                p.skin_joints = jnames;
                p.joints.resize(nv * 4);
                p.weights = jw;
                for (size_t k = 0; k < nv * 4; k++) {
                    p.joints[k] = (uint16_t)tmp[k];
                    if (p.joints[k] >= jnames.size()) p.joints[k] = 0, p.weights[k] = 0;
                }
                // the bind pose in model space: the skin's own joint matrices
                for (size_t v = 0; v < nv; v++) {
                    float P[3] = {0, 0, 0}, N[3] = {0, 0, 0}, sum = 0;
                    for (int c = 0; c < 4; c++) {
                        float x = p.weights[v * 4 + c];
                        if (x <= 0) continue;
                        const float *m = jmat[p.joints[v * 4 + c]].data();
                        float q[3], n[3];
                        xform_point(m, &p.pos[v * 3], q);
                        for (int k = 0; k < 3; k++) P[k] += x * q[k];
                        if (!p.nrm.empty()) {
                            xform_dir(m, &p.nrm[v * 3], n);
                            for (int k = 0; k < 3; k++) N[k] += x * n[k];
                        }
                        sum += x;
                    }
                    if (sum <= 0) continue;
                    for (int k = 0; k < 3; k++) p.pos[v * 3 + k] = P[k] / sum;
                    if (!p.nrm.empty()) std::memcpy(&p.nrm[v * 3], N, 12);
                }
            } else {
                const float *m = world[ni].data();
                for (size_t v = 0; v < nv; v++) {
                    xform_point(m, &p.pos[v * 3], &p.pos[v * 3]);
                    if (!p.nrm.empty()) xform_dir(m, &p.nrm[v * 3], &p.nrm[v * 3]);
                }
            }
            for (size_t v = 0; v < p.nrm.size() / 3; v++) {
                float *n = &p.nrm[v * 3], l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (l > 1e-8f) n[0] /= l, n[1] /= l, n[2] /= l;
            }
            out.prims.push_back(std::move(p));
        }
    }
    if (out.prims.empty()) { err = file + ": no triangle meshes in it"; return false; }
    for (const std::string &w : gf.warnings) out.warnings.push_back(w);
    return true;
}


// ---- glTF rig: nodes, animations, images ----

static std::string uri_path(const std::string &dir, const std::string &uri) {
    std::string path = dir;
    for (size_t k = 0; k < uri.size(); k++)  // (%20 and the like)
        if (uri[k] == '%' && k + 2 < uri.size()) path += (char)std::strtol(uri.substr(k + 1, 2).c_str(), nullptr, 16), k += 2;
        else path += uri[k];
    return path;
}

static void read_rig(GltfFile &gf, GltfRig &rig) {
    const Json &j = gf.j;
    size_t nn = j["nodes"].size();
    rig.nodes.assign(nn, GltfRigNode());
    for (size_t i = 0; i < nn; i++) {
        const Json &n = j["nodes"][i];
        GltfRigNode &r = rig.nodes[i];
        r.name = n["name"].string();
        if (r.name.empty()) r.name = "node" + std::to_string(i);
        if (n["matrix"].size() == 16) {
            float m[16];
            for (int k = 0; k < 16; k++) m[k] = (float)n["matrix"][(size_t)k].number();
            mat_decompose(m, r.s, r.r, r.t);
        } else {
            for (int k = 0; k < 3 && n["translation"].size() == 3; k++) r.t[k] = (float)n["translation"][(size_t)k].number();
            for (int k = 0; k < 4 && n["rotation"].size() == 4; k++) r.r[k] = (float)n["rotation"][(size_t)k].number();
            for (int k = 0; k < 3 && n["scale"].size() == 3; k++) r.s[k] = (float)n["scale"][(size_t)k].number();
        }
        for (size_t k = 0; k < n["children"].size(); k++) {
            int c = n["children"][k].integer();
            if (c >= 0 && c < (int)nn) rig.nodes[(size_t)c].parent = (int)i;
        }
    }
    std::vector<bool> done(nn, false);
    std::function<void(size_t)> solve = [&](size_t i) {
        if (done[i]) return;
        done[i] = true;
        GltfRigNode &r = rig.nodes[i];
        float l[16];
        mat_compose(r.s, r.r, r.t, l);
        if (r.parent >= 0) {
            solve((size_t)r.parent);
            mat_mul(rig.nodes[(size_t)r.parent].world, l, r.world);
        } else std::memcpy(r.world, l, 64);
    };
    for (size_t i = 0; i < nn; i++) solve(i);
    for (size_t s = 0; s < j["skins"].size(); s++)
        for (size_t k = 0; k < j["skins"][s]["joints"].size(); k++) {
            int jn = j["skins"][s]["joints"][k].integer();
            if (jn >= 0 && jn < (int)nn) rig.nodes[(size_t)jn].joint = true;
        }
    for (size_t a = 0; a < j["animations"].size(); a++) {
        const Json &an = j["animations"][a];
        GltfAnimation ga;
        ga.name = an["name"].string();
        if (ga.name.empty()) ga.name = "animation" + std::to_string(a);
        bool first = true;
        for (size_t c = 0; c < an["channels"].size(); c++) {
            const Json &ch = an["channels"][c];
            const Json &tg = ch["target"];
            const std::string &path = tg["path"].string();
            int pk = path == "translation" ? 0 : path == "rotation" ? 1 : path == "scale" ? 2 : -1;
            int node = tg["node"].integer(-1);
            if (pk < 0 || node < 0 || node >= (int)nn) continue;
            const Json &sm = an["samplers"][(size_t)ch["sampler"].integer()];
            GltfChannel gc;
            gc.node = node, gc.path = pk;
            const std::string &ip = sm["interpolation"].string();
            gc.interp = ip == "STEP" ? 1 : ip == "CUBICSPLINE" ? 2 : 0;
            int comps = 0, vc = 0;
            if (!gf.read(sm["input"].integer(), gc.times, comps) || comps != 1 || !gf.read(sm["output"].integer(), gc.values, vc)) continue;
            if (vc != (pk == 1 ? 4 : 3) || gc.times.empty() || gc.values.size() != gc.times.size() * (size_t)vc * (gc.interp == 2 ? 3 : 1)) continue;
            if (first) ga.start = gc.times.front(), ga.end = gc.times.back(), first = false;
            ga.start = std::min(ga.start, gc.times.front()), ga.end = std::max(ga.end, gc.times.back());
            ga.channels.push_back(std::move(gc));
        }
        if (!ga.channels.empty()) rig.anims.push_back(std::move(ga));
    }
    for (size_t i = 0; i < j["images"].size(); i++) {
        const Json &im = j["images"][i];
        GltfImage gi;
        gi.name = im["name"].string(), gi.mime = im["mimeType"].string();
        const std::string &uri = im["uri"].string();
        if (im.has("bufferView")) {
            const Json &v = j["bufferViews"][(size_t)im["bufferView"].integer()];
            int bi = v["buffer"].integer(0);
            size_t off = (size_t)v["byteOffset"].number(), len = (size_t)v["byteLength"].number();
            if (bi >= 0 && bi < (int)gf.buffers.size() && off + len <= gf.buffers[(size_t)bi].size())
                gi.data.assign(gf.buffers[(size_t)bi].begin() + (long)off, gf.buffers[(size_t)bi].begin() + (long)(off + len));
        } else if (uri.rfind("data:", 0) == 0) {
            size_t c = uri.find(',');
            std::string d = b64decode(c == std::string::npos ? "" : uri.substr(c + 1));
            gi.data.assign(d.begin(), d.end());
        } else if (!uri.empty()) {
            read_file(uri_path(gf.dir, uri), gi.data);
            if (gi.name.empty()) gi.name = uri;
        }
        rig.images.push_back(std::move(gi));
    }
    for (size_t m = 0; m < j["materials"].size(); m++) {
        const Json &mt = j["materials"][m];
        int img = -1;
        const Json &bt = mt["pbrMetallicRoughness"]["baseColorTexture"];
        if (bt.has("index")) {
            const Json &tx = j["textures"][(size_t)bt["index"].integer()];
            if (tx.has("source")) img = tx["source"].integer(-1);
        }
        rig.material_image.emplace_back(mt["name"].string(), img);
        GltfRig::MaterialLight ml;
        ml.name = mt["name"].string();
        const Json &bf = mt["pbrMetallicRoughness"]["baseColorFactor"], &ef = mt["emissiveFactor"];
        for (size_t k = 0; k < 4 && bf.size() >= 4; k++) ml.base[k] = (float)bf[k].number(1);
        float es = (float)mt["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"].number(1);
        for (size_t k = 0; k < 3 && ef.size() >= 3; k++) ml.emissive[k] = (float)ef[k].number(0) * es;
        const std::string am = mt["alphaMode"].string();
        ml.alpha = am == "MASK" ? 1 : am == "BLEND" ? 2 : 0;
        ml.cutoff = (float)mt["alphaCutoff"].number(0.5);
        rig.material_light.push_back(ml);
    }
}

bool load_gltf_rig(const std::string &file, GltfRig &out, std::string &err) {
    GltfFile gf;
    if (!open_gltf(file, gf, err)) return false;
    out = GltfRig();
    read_rig(gf, out);
    return true;
}

int GltfRig::find(const std::string &name) const {
    for (size_t i = 0; i < nodes.size(); i++) if (nodes[i].name == name) return (int)i;
    return -1;
}

static void lerp_key(const GltfChannel &c, float time, int n, float *o) {
    size_t k = c.times.size(), stride = (size_t)n * (c.interp == 2 ? 3 : 1), mid = c.interp == 2 ? (size_t)n : 0;
    if (time <= c.times.front() || k == 1) { std::memcpy(o, &c.values[mid], (size_t)n * 4); return; }
    if (time >= c.times.back()) { std::memcpy(o, &c.values[(k - 1) * stride + mid], (size_t)n * 4); return; }
    size_t i = 0;
    while (i + 2 < k && c.times[i + 1] <= time) i++;
    float t0 = c.times[i], t1 = c.times[i + 1], dt = t1 - t0, a = dt > 0 ? (time - t0) / dt : 0;
    const float *p0 = &c.values[i * stride + mid], *p1 = &c.values[(i + 1) * stride + mid];
    if (c.interp == 1) { std::memcpy(o, p0, (size_t)n * 4); return; }
    if (c.interp == 2) {  // Hermite: value, out-tangent of key i; in-tangent, value of key i + 1
        const float *b0 = &c.values[i * stride + 2 * (size_t)n], *a1 = &c.values[(i + 1) * stride];
        float a2 = a * a, a3 = a2 * a;
        for (int q = 0; q < n; q++)
            o[q] = (2 * a3 - 3 * a2 + 1) * p0[q] + (a3 - 2 * a2 + a) * dt * b0[q] + (-2 * a3 + 3 * a2) * p1[q] + (a3 - a2) * dt * a1[q];
    } else if (n == 4) {  // slerp
        float d = p0[0] * p1[0] + p0[1] * p1[1] + p0[2] * p1[2] + p0[3] * p1[3], s1 = 1;
        if (d < 0) d = -d, s1 = -1;
        float wa = 1 - a, wb = a;
        if (d < 0.9995f) {
            float th = std::acos(std::min(d, 1.0f)), sn = std::sin(th);
            wa = std::sin((1 - a) * th) / sn, wb = std::sin(a * th) / sn;
        }
        for (int q = 0; q < 4; q++) o[q] = wa * p0[q] + wb * s1 * p1[q];
    } else
        for (int q = 0; q < n; q++) o[q] = p0[q] * (1 - a) + p1[q] * a;
    if (n == 4) {
        float l = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2] + o[3] * o[3]);
        for (int q = 0; q < 4; q++) o[q] = l > 0 ? o[q] / l : (q == 3);
    }
}

void GltfRig::local_at(int node, int anim, float time, float t[3], float r[4], float s[3]) const {
    const GltfRigNode &n = nodes[(size_t)node];
    std::memcpy(t, n.t, 12), std::memcpy(r, n.r, 16), std::memcpy(s, n.s, 12);
    if (anim < 0 || anim >= (int)anims.size()) return;
    for (const GltfChannel &c : anims[(size_t)anim].channels)
        if (c.node == node) lerp_key(c, time, c.path == 1 ? 4 : 3, c.path == 0 ? t : c.path == 1 ? r : s);
}

// ---- OBJ import ----

bool load_obj(const std::string &file, ImportScene &out, std::string &err) {
    Bytes raw;
    if (!read_file(file, raw)) { err = "can't read " + file; return false; }
    std::vector<float> v, vt, vn;
    std::string obj = "mesh", mtl;
    std::map<std::string, size_t> current;  // (object + material) -> prim
    std::vector<std::map<std::string, uint32_t>> uniq;
    auto prim = [&]() -> size_t {
        std::string key = obj + "\n" + mtl;
        auto it = current.find(key);
        if (it != current.end()) return it->second;
        ImportPrim p;
        p.mesh = obj, p.material = mtl;
        out.prims.push_back(std::move(p));
        uniq.emplace_back();
        return current[key] = out.prims.size() - 1;
    };
    size_t at = 0;
    std::string line;
    while (at < raw.size()) {
        size_t e = at;
        while (e < raw.size() && raw[e] != '\n') e++;
        line.assign((const char *)&raw[at], e - at);
        at = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        std::string tag = line.substr(0, sp), rest = line.substr(sp + 1);
        const char *r = rest.c_str();
        char *end;
        if (tag == "v" || tag == "vn" || tag == "vt") {
            std::vector<float> &dst = tag == "v" ? v : tag == "vn" ? vn : vt;
            int n = tag == "vt" ? 2 : 3;
            for (int k = 0; k < n; k++) dst.push_back(std::strtof(r, &end)), r = end;
        } else if (tag == "o" || tag == "g") obj = rest;
        else if (tag == "usemtl") mtl = rest;
        else if (tag == "f") {
            size_t pi = prim();
            ImportPrim &p = out.prims[pi];
            std::vector<uint32_t> poly;
            for (const char *s = r; *s;) {
                while (*s == ' ' || *s == '\t') s++;
                if (!*s) break;
                const char *tok = s;
                while (*s && *s != ' ' && *s != '\t') s++;
                std::string t(tok, s);
                long iv = 0, it = 0, in = 0;
                size_t s1 = t.find('/');
                iv = std::strtol(t.c_str(), nullptr, 10);
                if (s1 != std::string::npos) {
                    size_t s2 = t.find('/', s1 + 1);
                    std::string a = t.substr(s1 + 1, s2 == std::string::npos ? std::string::npos : s2 - s1 - 1);
                    if (!a.empty()) it = std::strtol(a.c_str(), nullptr, 10);
                    if (s2 != std::string::npos) in = std::strtol(t.c_str() + s2 + 1, nullptr, 10);
                }
                auto fix = [](long i, size_t n) { return i < 0 ? (long)n + i : i - 1; };
                iv = fix(iv, v.size() / 3), it = it ? fix(it, vt.size() / 2) : -1, in = in ? fix(in, vn.size() / 3) : -1;
                if (iv < 0 || (size_t)iv >= v.size() / 3) { err = file + ": a face uses a vertex that doesn't exist"; return false; }
                std::string key = t;
                auto u = uniq[pi].find(key);
                if (u == uniq[pi].end()) {
                    uint32_t id = (uint32_t)p.verts();
                    p.pos.insert(p.pos.end(), &v[iv * 3], &v[iv * 3] + 3);
                    if (in >= 0 && (size_t)in < vn.size() / 3) p.nrm.insert(p.nrm.end(), &vn[in * 3], &vn[in * 3] + 3);
                    else p.nrm.insert(p.nrm.end(), {0, 0, 0});
                    if (it >= 0 && (size_t)it < vt.size() / 2) p.uv0.insert(p.uv0.end(), {vt[it * 2], 1 - vt[it * 2 + 1]});
                    else p.uv0.insert(p.uv0.end(), {0, 0});
                    u = uniq[pi].emplace(key, id).first;
                }
                poly.push_back(u->second);
            }
            for (size_t k = 2; k < poly.size(); k++) p.idx.insert(p.idx.end(), {poly[0], poly[k - 1], poly[k]});
        }
    }
    out.prims.erase(std::remove_if(out.prims.begin(), out.prims.end(), [](const ImportPrim &p) { return p.idx.empty(); }), out.prims.end());
    if (out.prims.empty()) { err = file + ": no faces in it"; return false; }
    for (ImportPrim &p : out.prims) {  // (normals the file left out are worked out by the importer)
        bool any = false;
        for (float x : p.nrm) any |= x != 0;
        if (!any) p.nrm.clear();
    }
    return true;
}

bool load_import(const std::string &file, ImportScene &out, std::string &err) {
    std::string e = ext_of(file);
    if (e == "obj") return load_obj(file, out, err);
    if (e == "gltf" || e == "glb") return load_gltf(file, out, err);
    err = file + ": import reads .glb, .gltf and .obj files";
    return false;
}

}  // namespace ls
