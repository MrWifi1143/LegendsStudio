#include "texcache.h"

#include "../formats/terrain.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#include "../formats/texture.h"
#include "gl.h"

#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT 0x8C4D
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT 0x8C4E
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#endif
#ifndef GL_COMPRESSED_RED_RGTC1
#define GL_COMPRESSED_RED_RGTC1 0x8DBB
#define GL_COMPRESSED_SIGNED_RED_RGTC1 0x8DBC
#define GL_COMPRESSED_RG_RGTC2 0x8DBD
#define GL_COMPRESSED_SIGNED_RG_RGTC2 0x8DBE
#endif
#ifndef GL_NUM_EXTENSIONS
#define GL_NUM_EXTENSIONS 0x821D
#endif
#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8 0x8C43
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif

namespace ls {

TexCache &textures() {
    static TexCache c;
    return c;
}

unsigned TexCache::get(const std::string &path, bool first) {
    if (path.empty() || !enabled) return 0;
    auto it = map_.find(path);
    if (it == map_.end()) {
        map_.emplace(path, Entry{});
        if (first) queue_.push_front(path);
        else queue_.push_back(path);
        return 0;
    }
    return it->second.id;
}

const TexCache::Entry *TexCache::entry(const std::string &path) const {
    auto it = map_.find(path);
    return it == map_.end() ? nullptr : &it->second;
}

unsigned DrawMaterial::tex(int slot, const std::string &path) const {
    uint64_t gen = textures().generation();
    if (tex_gen != gen) {
        tex_gen = gen;
        for (unsigned &i : tex_ids) i = ~0u;
    }
    if (tex_ids[slot] == ~0u) tex_ids[slot] = textures().get(path, slot == 2);  // (a palette: tiny, and every colour of it)
    return tex_ids[slot];
}

void TexCache::forget(const std::string &path) {
    auto it = map_.find(path);
    if (it == map_.end()) return;
    gen_++;
    if (it->second.id) glDeleteTextures(1, &it->second.id);
    queue_.erase(std::remove(queue_.begin(), queue_.end(), path), queue_.end());
    map_.erase(it);
}

void TexCache::clear() {
    gen_++;
    for (auto &[p, e] : map_) if (e.id) glDeleteTextures(1, &e.id);
    map_.clear();
    queue_.clear();
}

void TexCache::pump(Game &g, double budget_ms) {
    uint64_t start = SDL_GetTicksNS();
    while (!queue_.empty() && (SDL_GetTicksNS() - start) / 1e6 < budget_ms) {
        std::string p = queue_.front();
        queue_.pop_front();
        auto it = map_.find(p);
        if (it != map_.end() && !it->second.done) load(g, p, it->second);
    }
}

void TexCache::update_bc7(const std::string &path, uint32_t bx, uint32_t by, uint32_t bw, uint32_t bh, const uint8_t *blocks, const uint8_t *rgba) {
    auto it = map_.find(path);
    if (it == map_.end() || !it->second.id) return;  // (not loaded yet: it will be read from the edited data... or the game's)
    glBindTexture(GL_TEXTURE_2D, it->second.id);
    if (it->second.compressed)
        ls_glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, (int)bx * 4, (int)by * 4, (int)bw * 4, (int)bh * 4, GL_COMPRESSED_RGBA_BPTC_UNORM, (int)(bw * bh * 16), blocks);
    else
        glTexSubImage2D(GL_TEXTURE_2D, 0, (int)bx * 4, (int)by * 4, (int)bw * 4, (int)bh * 4, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void TexCache::load(Game &g, const std::string &path, Entry &e) {
    e.done = true;
    gen_++;
    if (caps_ < 0) {
        caps_ = 0;
        int n = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (int i = 0; i < n; i++) {
            const char *x = (const char *)ls_glGetStringi(GL_EXTENSIONS, (unsigned)i);
            if (!x) continue;
            if (!std::strcmp(x, "GL_EXT_texture_compression_s3tc")) caps_ |= 1;
            if (!std::strcmp(x, "GL_ARB_texture_compression_bptc") || !std::strcmp(x, "GL_EXT_texture_compression_bptc")) caps_ |= 2;
            if (!std::strcmp(x, "GL_EXT_texture_filter_anisotropic") || !std::strcmp(x, "GL_ARB_texture_filter_anisotropic")) caps_ |= 4;
        }
    }
    std::string file = path;
    int layer = 0;
    if (size_t h = path.rfind('#'); h != std::string::npos) file = path.substr(0, h), layer = std::atoi(path.c_str() + h + 1);
    int fi = g.find(fnv1a64(file));
    Bytes b;
    Bntx t;
    if (fi < 0) { e.err = "missing"; return; }
    if (!g.read(g.files()[fi], b, e.err) || !t.parse(b, e.err) || t.tex.empty()) return;
    const TexInfo &ti = t.tex[0];
    TexFormat f = tex_format(ti.format);
    e.w = ti.width, e.h = ti.height, e.format = std::string(f.name) + (f.srgb ? " sRGB" : ""), e.srgb = f.srgb;
    f.srgb = false;  // (uploaded as UNORM, see Entry::srgb)
    unsigned glf = 0;
    switch (f.kind) {
    case TexFormat::BC1: glf = caps_ & 1 ? (f.srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT : GL_COMPRESSED_RGBA_S3TC_DXT1_EXT) : 0; break;
    case TexFormat::BC2: glf = caps_ & 1 ? (f.srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT : GL_COMPRESSED_RGBA_S3TC_DXT3_EXT) : 0; break;
    case TexFormat::BC3: glf = caps_ & 1 ? (f.srgb ? GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT) : 0; break;
    case TexFormat::BC4: glf = f.sign ? 0 : GL_COMPRESSED_RED_RGTC1; break;
    case TexFormat::BC7: glf = caps_ & 2 ? (f.srgb ? GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM : GL_COMPRESSED_RGBA_BPTC_UNORM) : 0; break;
    default: break;
    }
    unsigned id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    uint32_t mips = 0;
    // (a terrain splat map being painted: its edited blocks, not the file's)
    const TerrainChunk *painted = nullptr;
    if (layer < 2)
        for (const TerrainChunk &c : terrain_edit().chunks())
            if (c.splat_dirty && c.sw && file == c.base + "_splat_alpha.bntx") painted = &c;
    for (uint32_t m = 0; m < ti.mips; m++) {
        Bytes lin;
        uint32_t w, h;
        std::string err;
        if (painted && m == 0) lin = painted->sl[layer], w = painted->sw, h = painted->sh;
        else if (layer >= (int)ti.layers || !t.mip_linear(0, (int)m, layer, lin, w, h, err)) break;
        if (glf) {
            ls_glCompressedTexImage2D(GL_TEXTURE_2D, (int)m, glf, (int)w, (int)h, 0, (int)lin.size(), lin.data());
            e.compressed = true;
        } else {
            std::vector<uint8_t> px;
            if (!decode_blocks(f, lin.data(), lin.size(), w, h, px, err)) { if (!m) e.err = err; break; }
            glTexImage2D(GL_TEXTURE_2D, (int)m, f.srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, (int)w, (int)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        }
        if (glGetError() != GL_NO_ERROR) { if (!m) e.err = "the driver refused the texture"; break; }
        mips++;
    }
    if (!mips) {
        glDeleteTextures(1, &id);
        if (e.err.empty()) e.err = "not loaded";
        return;
    }
    if (f.kind == TexFormat::BC4) {  // (one channel: shown grey)
        int sw[4] = {GL_RED, GL_RED, GL_RED, GL_ONE};
        glTexParameteriv(GL_TEXTURE_2D, 0x8E46 /* GL_TEXTURE_SWIZZLE_RGBA */, sw);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (int)mips - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if ((caps_ & 4) && mips > 1) glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, 8.0f);  // (sharp at grazing angles)
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
    e.id = id, e.mips = mips;
}

DrawMaterial draw_material(const Material *m, const std::string &name) {
    DrawMaterial d;
    uint32_t h = (uint32_t)fnv1a64(name);
    d.flat[0] = 0.5f + (h & 255) / 255.0f * 0.4f;
    d.flat[1] = 0.5f + ((h >> 8) & 255) / 255.0f * 0.4f;
    d.flat[2] = 0.5f + ((h >> 16) & 255) / 255.0f * 0.4f;
    std::string mn = name;
    for (char &ch : mn) ch = (char)std::tolower((unsigned char)ch);
    for (const char *k : {"shadow", "dither", "occlu", "_col", "mask", "invisible", "hologram", "glare", "light"})
        d.helper |= mn.find(k) != std::string::npos;
    if (!m) return d;
    std::string sh = m->shader;
    for (char &ch : sh) ch = (char)std::tolower((unsigned char)ch);
    if (sh.find("shadow") != std::string::npos || sh.find("occlu") != std::string::npos) d.helper = true;
    auto tex = [&](const char *k) {
        auto it = m->textures.find(k);
        return it == m->textures.end() ? std::string() : it->second;
    };
    if (sh == "terrain") {
        d.terrain = true, d.helper = false;
        d.splat[0] = tex("SplatAlpha") + "#0", d.splat[1] = tex("SplatAlpha") + "#1";
        for (int i = 0; i < 8; i++) {
            std::string c = tex(("SplatColor" + std::to_string(i)).c_str());
            if (c.empty()) break;
            d.layer_tex[i] = c;
            d.layer_st[i] = m->vec4("SplatST" + std::to_string(i), {4, 4, 0, 0});
            d.nlayers = i + 1;
        }
        d.flat[0] = 0.45f, d.flat[1] = 0.55f, d.flat[2] = 0.38f;
        return d;
    }
    if (sh.find("water") != std::string::npos) {  // (its albedo is foam: the colour is the water's fog colour)
        auto fog_far = m->vec4("WaterFogColorFar", {0.05f, 0.12f, 0.16f, 1}), fog_near = m->vec4("WaterFogColorNear", fog_far);
        for (int c = 0; c < 3; c++) {
            float lin = std::min(1.0f, (fog_far[c] * 0.6f + fog_near[c] * 0.4f) * 3.0f);
            d.flat[c] = std::pow(lin, 1 / 2.2f);
        }
        d.helper = false;
        return d;
    }
    d.albedo = tex("BaseColorMap");
    d.layer_mask = tex("LayerMaskMap");
    d.base = m->vec4("BaseColor", {1, 1, 1, 1});
    d.uvso = m->vec4("UVScaleOffset", {1, 1, 0, 0});
    if (d.uvso[0] == 0 && d.uvso[1] == 0) d.uvso = {1, 1, 0, 0};
    for (int i = 0; i < 4; i++) {
        auto it = m->vec4s.find("BaseColorLayer" + std::to_string(i + 1));
        if (it != m->vec4s.end()) d.layers[i] = it->second, d.layered = true;
        else d.layers[i] = {1, 1, 1, 0};
    }
    if (d.layer_mask.empty()) d.layered = false;
    if (sh == "ikcharactertransparent") d.helper = true;
    if (sh.find("unlit") != std::string::npos)
        for (const char *k : {"fire", "flame", "eff", "glow", "spark", "aura"}) d.additive |= mn.find(k) != std::string::npos;  // (overlays: lenses, blush, holograms - drawn as helpers)
    if (sh == "ikcharacter" || sh == "ikcharactertransparent") {  // (characters, Pokemon: toon shading)
        d.toon = true;
        d.shadow = m->vec4("ShadowingColor", {0.6f, 0.5f, 0.5f, 0});
        for (int i = 0; i < 4; i++) {
            std::string n = std::to_string(i + 1);
            d.lms[i] = m->num("LayerMaskScale" + n, 1);
            d.shadow_layers[i] = m->vec4("ShadowingColorLayer" + n, {d.layers[i][0] * d.shadow[0], d.layers[i][1] * d.shadow[1], d.layers[i][2] * d.shadow[2], 0});
        }
        d.saturation = m->num("SaturationPower", 1);
        d.darkness = m->num("BaseColorDarkness", 0);
        d.occlusion = m->num("OcclusionStrength", 1);
        d.half_lambert = m->num("HalfLambertBias", 0);
        d.shading_bias = m->num("ShadingBias", 1);
        d.shadowing_bias = m->num("ShadowingBias", 1);
        d.lym_scaled = m->integer("UVIndexLayerMask", -1) < 0;
        auto mirrored = [&](const char *slot, int c) { auto it = m->wrap.find(slot); return it != m->wrap.end() && it->second[c] == 6 ? 1.0f : 0.0f; };
        if (m->option("EnableHolocastEffect")) d.holo = m->vec4("HolocastColor", {0.2f, 3.4f, 3.4f, 1}), d.holo[3] = 1;
        d.mirror = {mirrored("BaseColorMap", 0), mirrored("BaseColorMap", 1), mirrored("LayerMaskMap", 0), mirrored("LayerMaskMap", 1)};  // (the game's shader: < 0 the albedo's scaled uvs, 0 uv0, 1 uv1)
    }
    if (m->option("EnableColorTableMap") && !tex("ColorTableMap").empty()) {
        d.color_table = tex("ColorTableMap");
        d.ct_div = std::max(1, m->integer("ColorTableDivideNumber", 32));
        for (int i = 0; i < 4; i++) d.ct_index[i] = m->integer("BaseColorIndex" + std::to_string(i + 1), 1);
        if (!d.layer_mask.empty()) d.layered = true;
    }
    {
        std::string ao = tex("OcclusionMap");
        if (ao.empty()) ao = tex("AOMap");
        if (!ao.empty() && m->integer("UVIndexAO", -1) <= 0) d.ao = ao;
    }
    if (m->option("EnableAlphaTest")) d.discard = m->num("DiscardValue", 0.5f);
    if (sh == "ikcharactertransparent") d.blend = true, d.discard = -1;  // (glasses: lenses blended over the face by their alpha)
    // a material that's helper-ish by name but has a real colour map stays visible (e.g. "street_light")
    if (d.helper && !d.albedo.empty() && sh != "decal" && mn.find("shadow") == std::string::npos && mn.find("occlu") == std::string::npos &&
        mn.find("dither") == std::string::npos && mn.find("_col") == std::string::npos)
        d.helper = false;
    return d;
}

static const char *kVs = R"(#version 330 core
in vec3 a_pos;
in vec3 a_nrm;
in vec2 a_uv;
in vec3 a_col;
in vec4 a_i0, a_i1, a_i2, a_i3;  // (instanced: each copy's world matrix, by columns)
uniform mat4 u_mvp, u_model, u_vp;
uniform int u_inst;
out vec3 v_n;
out vec2 v_uv;
out vec3 v_c;
out vec3 v_w;
void main() {
    mat4 m = u_inst == 1 ? mat4(a_i0, a_i1, a_i2, a_i3) : u_model;
    gl_Position = u_inst == 1 ? u_vp * (m * vec4(a_pos, 1.0)) : u_mvp * vec4(a_pos, 1.0);
    v_n = mat3(m) * a_nrm;
    v_uv = vec2(a_uv.x, 1.0 - a_uv.y);  // (Trinity's v runs up from the image's bottom)
    v_c = a_col;
    v_w = (m * vec4(a_pos, 1.0)).xyz;
}
)";
static const char *kFs = R"(#version 330 core
in vec3 v_n;
in vec2 v_uv;
in vec3 v_c;
in vec3 v_w;
uniform int u_mode;
uniform sampler2D u_s0, u_s1, u_t0, u_t1, u_t2, u_t3, u_t4, u_t5, u_t6, u_t7, u_ct, u_ao;
uniform vec4 u_st[8];
uniform int u_nlayers;
uniform vec4 u_color, u_base, u_uvso, u_tint, u_shadow, u_ctidx, u_lms;
uniform vec4 u_slayer[4];
uniform vec4 u_satdark;
uniform float u_blend;
uniform vec4 u_toonp, u_mirror, u_holo;
vec2 mir(vec2 c, vec2 m) { return mix(c, 1.0 - abs(mod(c, 2.0) - 1.0), m); }  // (mirrored-repeat samplers)
uniform vec4 u_layer[4];
uniform float u_unlit;
uniform float u_has_alb, u_has_lym, u_discard, u_alb_srgb, u_toon, u_has_ct, u_ctdiv, u_has_ao, u_fog;
uniform vec3 u_eye;
uniform sampler2D u_alb, u_lym;
out vec4 o;
vec3 lin(vec3 c) { return pow(c, vec3(2.2)); }
const vec3 SUN = vec3(0.3487, 0.8460, 0.4031);
const vec3 SKY = vec3(0.52, 0.64, 0.82), GROUND = vec3(0.30, 0.28, 0.25), HAZE = vec3(0.62, 0.70, 0.80);
// light and haze: a sun, a sky / ground ambient, optional toon (the lit side and a shadowed tone), distance haze
vec3 shade(vec3 lit, vec3 dark, vec3 n, float ao) {
    float ndl = dot(n, SUN);
    vec3 amb = mix(GROUND, SKY, n.y * 0.5 + 0.5);
    vec3 c;
    if (u_toon > 0.5) {
        float k = smoothstep(-0.02, 0.18, ndl);
        c = mix(dark * (0.55 + 0.25 * amb), lit * (0.78 + 0.32 * ndl), k) * mix(1.0, ao, 0.6);
    } else
        c = lit * (amb * 0.62 * ao + vec3(1.0, 0.95, 0.86) * 0.82 * max(ndl, 0.0) * mix(1.0, ao, 0.5));
    float f = u_fog > 0.0 ? 1.0 - exp(-u_fog * length(v_w - u_eye)) : 0.0;
    c = mix(c, lin(HAZE), clamp(f, 0.0, 0.85));
    return c;
}
void main() {
    vec3 n = length(v_n) > 0.0 ? normalize(v_n) : vec3(0.0, 1.0, 0.0);
    if (dot(n, u_eye - v_w) < 0.0) n = -n;  // (the side facing the camera: some meshes face inwards or are mirrored)
    float d = max(dot(n, SUN), 0.0) * 0.7 + 0.3;
    if (u_mode == 0) { o = vec4(u_color.rgb * (0.35 + 0.65 * d) + u_color.a, 1.0); return; }
    if (u_mode == 2) { o = vec4(v_c * (0.35 + 0.65 * d), 1.0); return; }
    if (u_mode == 3) { o = vec4(v_c, 1.0); return; }
    if (u_mode == 7) { o = vec4(v_c * (0.55 + 0.45 * d), u_color.a); return; }  // (an overlay, lit a little)
    if (u_mode == 6) {  // the sky: v_uv.y up the target
        vec3 c = mix(lin(HAZE), lin(vec3(0.33, 0.47, 0.72)), clamp((1.0 - v_uv.y) * 1.6 - 0.75, 0.0, 1.0));
        o = vec4(pow(c, vec3(1.0 / 2.2)), 1.0);
        return;
    }
    if (u_mode == 4) {  // terrain: the layers by the splat map (its rows along the height grid's z), each tiled in metres
        vec2 su = v_uv;
        vec4 a = texture(u_s0, su), b = texture(u_s1, su);
        float w[8] = float[8](a.r, a.g, a.b, a.a, b.r, b.g, b.b, b.a);
        vec3 c = vec3(0.0);
        float sum = 0.0;
        vec2 p = v_w.xz;
        if (u_nlayers > 0) {  // (the first layer, the cliff, is triplanar: projected from the three axes by the normal)
            vec3 an = abs(n) + 0.0001;
            an = pow(an, vec3(4.0));
            an /= an.x + an.y + an.z;
            vec3 tri = an.x * lin(texture(u_t0, v_w.zy / u_st[0].xy).rgb) + an.y * lin(texture(u_t0, v_w.xz / u_st[0].xy).rgb) +
                       an.z * lin(texture(u_t0, v_w.xy / u_st[0].xy).rgb);
            c += w[0] * tri;
            sum += w[0];
        }
        if (u_nlayers > 1) { c += w[1] * lin(texture(u_t1, p / u_st[1].xy).rgb); sum += w[1]; }
        if (u_nlayers > 2) { c += w[2] * lin(texture(u_t2, p / u_st[2].xy).rgb); sum += w[2]; }
        if (u_nlayers > 3) { c += w[3] * lin(texture(u_t3, p / u_st[3].xy).rgb); sum += w[3]; }
        if (u_nlayers > 4) { c += w[4] * lin(texture(u_t4, p / u_st[4].xy).rgb); sum += w[4]; }
        if (u_nlayers > 5) { c += w[5] * lin(texture(u_t5, p / u_st[5].xy).rgb); sum += w[5]; }
        if (u_nlayers > 6) { c += w[6] * lin(texture(u_t6, p / u_st[6].xy).rgb); sum += w[6]; }
        if (u_nlayers > 7) { c += w[7] * lin(texture(u_t7, p / u_st[7].xy).rgb); sum += w[7]; }
        c = sum > 0.001 ? c / sum : lin(texture(u_t0, p / u_st[0].xy).rgb);
        c = shade(c, c * 0.5, n, 1.0);
        c = mix(c, u_tint.rgb, u_tint.a);
        o = vec4(pow(max(c, vec3(0.0)), vec3(1.0 / 2.2)), 1.0);
        return;
    }
    vec2 uv = v_uv * u_uvso.xy + u_uvso.zw;
    if (u_toon > 0.5) uv = vec2((v_uv.x - u_uvso.z) * u_uvso.x, 1.0 - ((1.0 - v_uv.y) - u_uvso.w) * u_uvso.y);  // (Z-A: (uv - offset) x scale)
    vec4 t = u_has_alb > 0.5 ? texture(u_alb, mir(uv, u_mirror.xy)) : vec4(1.0);
    if (u_discard >= 0.0 && t.a < u_discard) discard;
    if (u_alb_srgb > 0.5) t.rgb = pow(t.rgb, vec3(2.2));
    vec3 lit = t.rgb * u_base.rgb, dark = lit * (u_shadow.rgb * 1.4 + 0.2);
    if (u_toon > 0.5) {  // Z-A characters and Pokemon (IkCharacter), as the game's pixel shader does it
        dark = u_shadow.rgb;
        if (u_has_lym > 0.5) {
            vec4 w = texture(u_lym, mir(u_toonp.w > 0.5 ? uv : v_uv, u_mirror.zw)) * u_lms;  // (UVIndexLayerMask -1: the albedo's uvs; 0: unscaled)
            float w0 = clamp(1.0 - (w.r + w.g + w.b + w.a), 0.0, 1.0);
            lit *= w0, dark *= w0;
            for (int i = 0; i < 4; i++) {
                vec3 lc = u_layer[i].rgb, dc = u_slayer[i].rgb;
                if (u_has_ct > 0.5) {  // (the layer's colour from the palette: column BaseColorIndexN, lit row / shadow row)
                    float x = (u_ctidx[i] - 0.5) / u_ctdiv;
                    lc = lin(textureLod(u_ct, vec2(x, 0.25), 0.0).rgb);
                    dc = lin(textureLod(u_ct, vec2(x, 0.75), 0.0).rgb);
                }
                lit = mix(lit, lc * t.rgb, w[i]);
                dark = mix(dark, dc, w[i]);
            }
        }
        lit *= 1.0 - u_satdark.y;
        lit = mix(vec3(dot(lit, vec3(0.2126729, 0.7151522, 0.0721750))), lit, u_satdark.x);
        // the shadow colour multiplies the colour where the toon light turns away (the game: x mix(1, shadow, amount))
        // and in occluded parts (x saturate(shadow + AO ^ OcclusionStrength))
        float occ = u_has_ao > 0.5 ? pow(max(texture(u_ao, v_uv).r, 0.0), u_satdark.z) : 1.0;
        if (u_unlit > 0.5 && u_unlit < 2.5) { o = vec4(pow(max(u_unlit > 1.5 ? dark : lit, vec3(0.0)), vec3(1.0 / 2.2)), 1.0); return; }  // (tests: the layer colours, no light)
        lit *= clamp(dark + occ, 0.0, 1.0);
        // the game's shading amount: half Lambert h, pushed towards h^2 by HalfLambertBias, then the ShadingBias /
        // ShadowingBias window - the colour x mix(1, shadow colour, amount)
        float h = 0.5 + 0.5 * dot(n, SUN);
        float tl = mix(h, h * h, u_toonp.x);
        float lo = (0.5 - 0.5 * u_toonp.y) * u_toonp.z, hi = (0.5 + 0.5 * u_toonp.y) * u_toonp.z;
        float amount = clamp(1.0 - (tl - lo) / max(hi - lo, 1e-4), 0.0, 1.0);
        if (u_unlit > 2.5) amount = u_unlit > 3.5 ? 0.0 : 1.0;  // (tests: 3 all shaded, 4 all lit, no light)
        vec3 c = lit * mix(vec3(1.0), dark, amount);
        if (u_holo.w > 0.5) {  // (a hologram: its brightness in the holocast colour, its edges glowing)
            float rim = pow(1.0 - abs(dot(n, normalize(u_eye - v_w))), 3.0);
            float lines = 0.6 + 0.4 * step(0.5, fract(v_w.y * 30.0));  // (its scan lines)
            c = u_holo.rgb * ((0.006 + 0.03 * dot(lit, vec3(0.2126, 0.7152, 0.0722))) * lines + 0.5 * rim);
        }
        if (u_unlit < 2.5) {  // (the scene's light: sky and haze; the game adds its lights in a later pass)
            vec3 amb = mix(GROUND, SKY, n.y * 0.5 + 0.5);
            c *= 0.82 + 0.18 * amb;
            float f = u_fog > 0.0 ? 1.0 - exp(-u_fog * length(v_w - u_eye)) : 0.0;
            c = mix(c, lin(HAZE), clamp(f, 0.0, 0.85));
        }
        c = mix(c, u_tint.rgb, u_tint.a);
        o = vec4(pow(max(c, vec3(0.0)), vec3(1.0 / 2.2)), u_blend > 0.5 ? t.a : 1.0);
        return;
    } else if (u_has_lym > 0.5) {
        vec4 m = texture(u_lym, v_uv);  // (the layer mask covers the uvs unscaled)
        for (int i = 0; i < 4; i++) {
            vec3 lc = u_layer[i].rgb, dc = u_layer[i].rgb * (u_shadow.rgb * 1.4 + 0.2);
            if (u_has_ct > 0.5) {  // (the layer's colour from a palette, lit row and shadow row)
                float x = (u_ctidx[i] - 0.5) / u_ctdiv;
                lc = lin(textureLod(u_ct, vec2(x, 0.25), 0.0).rgb);
                dc = lin(textureLod(u_ct, vec2(x, 0.75), 0.0).rgb);
            }
            float k = clamp(m[i], 0.0, 1.0);
            lit = mix(lit, lc * t.rgb, k);
            dark = mix(dark, dc * t.rgb, k);
        }
    }
    float ao = u_has_ao > 0.5 ? texture(u_ao, v_uv).r : 1.0;
    vec3 c = shade(lit, dark, n, ao);
    c = mix(c, u_tint.rgb, u_tint.a);
    o = vec4(pow(max(c, vec3(0.0)), vec3(1.0 / 2.2)), 1.0);  // (linear light to the 8-bit target)
}
)";

void MatShader::ensure() {
    if (prog_) return;
    auto compile = [&](unsigned kind, const char *src) {
        unsigned s = ls_glCreateShader(kind);
        ls_glShaderSource(s, 1, &src, nullptr);
        ls_glCompileShader(s);
        int ok = 0;
        ls_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char b[1024]; ls_glGetShaderInfoLog(s, sizeof b, nullptr, b); log += b; }
        return s;
    };
    prog_ = ls_glCreateProgram();
    ls_glAttachShader(prog_, compile(GL_VERTEX_SHADER, kVs));
    ls_glAttachShader(prog_, compile(GL_FRAGMENT_SHADER, kFs));
    ls_glBindAttribLocation(prog_, 0, "a_pos");
    ls_glBindAttribLocation(prog_, 1, "a_nrm");
    ls_glBindAttribLocation(prog_, 2, "a_uv");
    ls_glBindAttribLocation(prog_, 3, "a_col");
    for (int i = 0; i < 4; i++) ls_glBindAttribLocation(prog_, 4 + i, ("a_i" + std::to_string(i)).c_str());
    ls_glLinkProgram(prog_);
    int ok = 0;
    ls_glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
    if (!ok) log += "the material shader didn't link";
    auto u = [&](const char *n) { return ls_glGetUniformLocation(prog_, n); };
    u_mvp = u("u_mvp"), u_model = u("u_model"), u_mode = u("u_mode"), u_color = u("u_color"), u_base = u("u_base");
    u_layer = u("u_layer"), u_uvso = u("u_uvso"), u_has_alb = u("u_has_alb"), u_has_lym = u("u_has_lym");
    u_discard = u("u_discard"), u_alb = u("u_alb"), u_lym = u("u_lym"), u_tint = u("u_tint");
    u_alb_srgb = u("u_alb_srgb");
    u_st = u("u_st"), u_nlayers = u("u_nlayers");
    u_eye = u("u_eye"), u_fog = u("u_fog"), u_toon = u("u_toon"), u_shadow = u("u_shadow"), u_has_ct = u("u_has_ct");
    u_ctidx = u("u_ctidx"), u_ctdiv = u("u_ctdiv"), u_has_ao = u("u_has_ao");
    u_lms = u("u_lms"), u_slayer = u("u_slayer"), u_satdark = u("u_satdark"), u_blend = u("u_blend"), u_toonp = u("u_toonp"), u_mirror = u("u_mirror"), u_holo = u("u_holo");
    u_vp = u("u_vp"), u_inst = u("u_inst");
    ls_glUseProgram(prog_);
    if (const char *ul = std::getenv("LS_UNLIT")) ls_glUniform1f(u("u_unlit"), (float)std::atof(ul));  // (tests: 1 lit colours, 2 shadow colours, 3 all shaded, 4 all lit)
    ls_glUniform1i(u_alb, 0);
    ls_glUniform1i(u_lym, 1);
    ls_glUniform1i(u("u_s0"), 2);
    ls_glUniform1i(u("u_s1"), 3);
    for (int i = 0; i < 8; i++) ls_glUniform1i(u(("u_t" + std::to_string(i)).c_str()), 4 + i);
    ls_glUniform1i(u("u_ct"), 12);
    ls_glUniform1i(u("u_ao"), 13);
    ls_glUseProgram(0);
}

void MatShader::use_instanced(const float vp[16]) {
    ls_glUseProgram(prog_);
    ls_glUniformMatrix4fv(u_vp, 1, GL_FALSE, vp);
    ls_glUniform1i(u_inst, 1);
}

void MatShader::use(const float mvp[16], const float model[16]) {
    ls_glUseProgram(prog_);
    ls_glUniform1i(u_inst, 0);
    ls_glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
    float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    ls_glUniformMatrix4fv(u_model, 1, GL_FALSE, model ? model : id);
}

void MatShader::set_view(const float eye[3], float fog) {
    ls_glUniform3f(u_eye, eye[0], eye[1], eye[2]);
    ls_glUniform1f(u_fog, fog);
}

void MatShader::sky() {
    if (!sky_vao_) {
        // two triangles over clip space; uv.y 0 at the bottom, 1 at the top
        const float v[] = {-1, -1, 0, 0, 0, 0, 0, 0, 1, -1, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0, 0, 0, 1, 1,
                           -1, -1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, -1, 1, 0, 0, 0, 0, 0, 1};
        ls_glGenVertexArrays(1, &sky_vao_);
        ls_glGenBuffers(1, &sky_vbo_);
        ls_glBindVertexArray(sky_vao_);
        ls_glBindBuffer(GL_ARRAY_BUFFER, sky_vbo_);
        ls_glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
        ls_glEnableVertexAttribArray(0);
        ls_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void *)0);
        ls_glEnableVertexAttribArray(1);
        ls_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void *)12);
        ls_glEnableVertexAttribArray(2);
        ls_glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void *)24);
        ls_glBindVertexArray(0);
    }
    const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    use(id, id);
    ls_glUniform1i(u_mode, 6);
    ls_glBindVertexArray(sky_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    ls_glBindVertexArray(0);
}

void MatShader::set_flat(const float c[3], float lift) {
    ls_glUniform1i(u_mode, 0);
    ls_glUniform4f(u_color, c[0], c[1], c[2], lift);
}

void MatShader::set_vertex_colors(bool lit) { ls_glUniform1i(u_mode, lit ? 2 : 3); }

void MatShader::set_vertex_colors_alpha(float alpha) {
    ls_glUniform1i(u_mode, 7);
    ls_glUniform4f(u_color, 0, 0, 0, alpha);
}

void MatShader::set_material(const DrawMaterial &m, bool textured, const float tint[4]) {
    if (m.terrain && textured) {
        unsigned s0 = m.tex(4, m.splat[0]), s1 = m.tex(5, m.splat[1]), t0 = m.tex(6, m.layer_tex[0]);
        if (s0 && t0) {
            ls_glUniform1i(u_mode, 4);
            ls_glActiveTexture(GL_TEXTURE0 + 2);
            glBindTexture(GL_TEXTURE_2D, s0);
            ls_glActiveTexture(GL_TEXTURE0 + 3);
            glBindTexture(GL_TEXTURE_2D, s1);
            float st[32];
            for (int i = 0; i < 8; i++) {
                ls_glActiveTexture(GL_TEXTURE0 + 4 + i);
                glBindTexture(GL_TEXTURE_2D, i < m.nlayers ? m.tex(6 + i, m.layer_tex[i]) : 0);
                for (int c = 0; c < 4; c++) st[i * 4 + c] = m.layer_st[i][c];
                if (st[i * 4] == 0) st[i * 4] = 4;
                if (st[i * 4 + 1] == 0) st[i * 4 + 1] = 4;
            }
            ls_glActiveTexture(GL_TEXTURE0);
            ls_glUniform4fv(u_st, 8, st);
            ls_glUniform1i(u_nlayers, m.nlayers);
            float none[4] = {0, 0, 0, 0};
            ls_glUniform4fv(u_tint, 1, tint ? tint : none);
            return;
        }
    }
    unsigned alb = textured ? m.tex(0, m.albedo) : 0, lym = textured && m.layered ? m.tex(1, m.layer_mask) : 0;
    if (!alb && !(textured && m.layered && lym)) {  // (no texture (yet): its flat colour)
        float c[3] = {m.flat[0], m.flat[1], m.flat[2]};
        if (tint && tint[3] > 0) for (int i = 0; i < 3; i++) c[i] = c[i] * (1 - tint[3]) + tint[i] * tint[3];
        set_flat(c);
        return;
    }
    ls_glUniform1i(u_mode, 1);
    ls_glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, alb);
    ls_glActiveTexture(GL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, lym);
    ls_glActiveTexture(GL_TEXTURE0);
    ls_glUniform1f(u_has_alb, alb ? 1.0f : 0.0f);
    ls_glUniform1f(u_has_lym, lym ? 1.0f : 0.0f);
    const TexCache::Entry *ae = alb ? textures().entry(m.albedo) : nullptr;
    ls_glUniform1f(u_alb_srgb, ae && ae->srgb ? 1.0f : 0.0f);
    ls_glUniform4fv(u_base, 1, m.base.data());
    ls_glUniform4fv(u_uvso, 1, m.uvso.data());
    float l[16];
    for (int i = 0; i < 4; i++) std::memcpy(&l[i * 4], m.layers[i].data(), 16);
    ls_glUniform4fv(u_layer, 4, l);
    ls_glUniform1f(u_discard, m.discard);
    ls_glUniform1f(u_toon, m.toon ? 1.0f : 0.0f);
    ls_glUniform4fv(u_lms, 1, m.lms.data());
    float sl[16];
    for (int i = 0; i < 4; i++) std::memcpy(&sl[i * 4], m.shadow_layers[i].data(), 16);
    ls_glUniform4fv(u_slayer, 4, sl);
    ls_glUniform4f(u_satdark, m.saturation, m.darkness, m.occlusion, 0);
    ls_glUniform1f(u_blend, m.blend ? 1.0f : 0.0f);
    ls_glUniform4f(u_toonp, m.half_lambert, m.shading_bias, m.shadowing_bias, m.lym_scaled ? 1.0f : 0.0f);
    ls_glUniform4fv(u_mirror, 1, m.mirror.data());
    ls_glUniform4fv(u_holo, 1, m.holo.data());
    ls_glUniform4fv(u_shadow, 1, m.shadow.data());
    unsigned ct = m.color_table.empty() ? 0 : m.tex(2, m.color_table), ao = m.ao.empty() ? 0 : m.tex(3, m.ao);
    ls_glActiveTexture(GL_TEXTURE0 + 12);
    glBindTexture(GL_TEXTURE_2D, ct);
    ls_glActiveTexture(GL_TEXTURE0 + 13);
    glBindTexture(GL_TEXTURE_2D, ao);
    ls_glActiveTexture(GL_TEXTURE0);
    ls_glUniform1f(u_has_ct, ct ? 1.0f : 0.0f);
    ls_glUniform1f(u_has_ao, ao ? 1.0f : 0.0f);
    float ci[4] = {(float)m.ct_index[0], (float)m.ct_index[1], (float)m.ct_index[2], (float)m.ct_index[3]};
    ls_glUniform4fv(u_ctidx, 1, ci);
    ls_glUniform1f(u_ctdiv, (float)m.ct_div);
    float none[4] = {0, 0, 0, 0};
    ls_glUniform4fv(u_tint, 1, tint ? tint : none);
}

}  // namespace ls
