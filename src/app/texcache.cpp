#include "texcache.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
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

unsigned TexCache::get(const std::string &path) {
    if (path.empty() || !enabled) return 0;
    auto it = map_.find(path);
    if (it == map_.end()) {
        map_.emplace(path, Entry{});
        queue_.push_back(path);
        return 0;
    }
    return it->second.id;
}

const TexCache::Entry *TexCache::entry(const std::string &path) const {
    auto it = map_.find(path);
    return it == map_.end() ? nullptr : &it->second;
}

void TexCache::forget(const std::string &path) {
    auto it = map_.find(path);
    if (it == map_.end()) return;
    if (it->second.id) glDeleteTextures(1, &it->second.id);
    queue_.erase(std::remove(queue_.begin(), queue_.end(), path), queue_.end());
    map_.erase(it);
}

void TexCache::clear() {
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

void TexCache::load(Game &g, const std::string &path, Entry &e) {
    e.done = true;
    if (caps_ < 0) {
        caps_ = 0;
        int n = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (int i = 0; i < n; i++) {
            const char *x = (const char *)ls_glGetStringi(GL_EXTENSIONS, (unsigned)i);
            if (!x) continue;
            if (!std::strcmp(x, "GL_EXT_texture_compression_s3tc")) caps_ |= 1;
            if (!std::strcmp(x, "GL_ARB_texture_compression_bptc") || !std::strcmp(x, "GL_EXT_texture_compression_bptc")) caps_ |= 2;
        }
    }
    int fi = g.find(fnv1a64(path));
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
    for (uint32_t m = 0; m < ti.mips; m++) {
        Bytes lin;
        uint32_t w, h;
        std::string err;
        if (!t.mip_linear(0, (int)m, 0, lin, w, h, err)) break;
        if (glf) {
            ls_glCompressedTexImage2D(GL_TEXTURE_2D, (int)m, glf, (int)w, (int)h, 0, (int)lin.size(), lin.data());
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
    if (m->option("EnableAlphaTest")) d.discard = m->num("DiscardValue", 0.5f);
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
uniform mat4 u_mvp, u_model;
out vec3 v_n;
out vec2 v_uv;
out vec3 v_c;
void main() { gl_Position = u_mvp * vec4(a_pos, 1.0); v_n = mat3(u_model) * a_nrm; v_uv = vec2(a_uv.x, 1.0 - a_uv.y);  /* (Trinity's v runs up from the image's bottom) */ v_c = a_col; }
)";
static const char *kFs = R"(#version 330 core
in vec3 v_n;
in vec2 v_uv;
in vec3 v_c;
uniform int u_mode;
uniform vec4 u_color, u_base, u_uvso, u_tint;
uniform vec4 u_layer[4];
uniform float u_has_alb, u_has_lym, u_discard, u_alb_srgb;
uniform sampler2D u_alb, u_lym;
out vec4 o;
void main() {
    vec3 n = length(v_n) > 0.0 ? normalize(v_n) : vec3(0.0, 1.0, 0.0);
    float d = abs(dot(n, normalize(vec3(0.35, 1.0, 0.25))));  // (both sides: some meshes face inwards)
    if (u_mode == 0) { o = vec4(u_color.rgb * (0.35 + 0.65 * d) + u_color.a, 1.0); return; }
    if (u_mode == 2) { o = vec4(v_c * (0.35 + 0.65 * d), 1.0); return; }
    if (u_mode == 3) { o = vec4(v_c, 1.0); return; }
    vec2 uv = v_uv * u_uvso.xy + u_uvso.zw;
    vec4 t = u_has_alb > 0.5 ? texture(u_alb, uv) : vec4(1.0);
    if (u_discard >= 0.0 && t.a < u_discard) discard;
    if (u_alb_srgb > 0.5) t.rgb = pow(t.rgb, vec3(2.2));
    vec3 c = t.rgb * u_base.rgb;
    if (u_has_lym > 0.5) {
        vec4 m = texture(u_lym, v_uv);  // (the layer mask covers the uvs unscaled)
        for (int i = 0; i < 4; i++) c = mix(c, u_layer[i].rgb * t.rgb, clamp(m[i], 0.0, 1.0));
    }
    c *= 0.4 + 0.75 * d;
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
    ls_glLinkProgram(prog_);
    int ok = 0;
    ls_glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
    if (!ok) log += "the material shader didn't link";
    auto u = [&](const char *n) { return ls_glGetUniformLocation(prog_, n); };
    u_mvp = u("u_mvp"), u_model = u("u_model"), u_mode = u("u_mode"), u_color = u("u_color"), u_base = u("u_base");
    u_layer = u("u_layer"), u_uvso = u("u_uvso"), u_has_alb = u("u_has_alb"), u_has_lym = u("u_has_lym");
    u_discard = u("u_discard"), u_alb = u("u_alb"), u_lym = u("u_lym"), u_tint = u("u_tint");
    u_alb_srgb = u("u_alb_srgb");
    ls_glUseProgram(prog_);
    ls_glUniform1i(u_alb, 0);
    ls_glUniform1i(u_lym, 1);
    ls_glUseProgram(0);
}

void MatShader::use(const float mvp[16], const float model[16]) {
    ls_glUseProgram(prog_);
    ls_glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
    float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    ls_glUniformMatrix4fv(u_model, 1, GL_FALSE, model ? model : id);
}

void MatShader::set_flat(const float c[3], float lift) {
    ls_glUniform1i(u_mode, 0);
    ls_glUniform4f(u_color, c[0], c[1], c[2], lift);
}

void MatShader::set_vertex_colors(bool lit) { ls_glUniform1i(u_mode, lit ? 2 : 3); }

void MatShader::set_material(const DrawMaterial &m, bool textured, const float tint[4]) {
    unsigned alb = textured ? textures().get(m.albedo) : 0, lym = textured && m.layered ? textures().get(m.layer_mask) : 0;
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
    float none[4] = {0, 0, 0, 0};
    ls_glUniform4fv(u_tint, 1, tint ? tint : none);
}

}  // namespace ls
