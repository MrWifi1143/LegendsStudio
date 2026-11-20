// The game's textures on the GPU for the views: .bntx files by game path, loaded a few at a time within a time budget
// per frame (a level asks for thousands), compressed formats uploaded as they are when the driver takes them
// (BC1-BC7), the rest decoded to RGBA. Also the material shader both views draw with.
#pragma once
#include <array>
#include <deque>
#include <string>
#include <unordered_map>

#include "../formats/material.h"
#include "../vfs/game.h"

namespace ls {

class TexCache {
public:
    struct Entry {
        unsigned id = 0;
        uint32_t w = 0, h = 0, mips = 0;
        std::string format, err;
        bool done = false, srgb = false, compressed = false;  // (compressed: uploaded as BC blocks)  // (sRGB data is uploaded as plain UNORM: the shader converts, thumbnails show right)
    };
    unsigned get(const std::string &path, bool first = false);  // (first: asked for ahead of the others - palettes)  // the GL texture, 0 while it loads (or failed); asks for it ("x.bntx#1": layer 1 of an array)
    const Entry *entry(const std::string &path) const;
    void pump(Game &g, double budget_ms);   // loads what was asked for, for up to budget_ms
    void forget(const std::string &path);   // (read again: a custom texture went into the mod)
    // a BC7 texture's top mip changed in place, a rectangle of whole blocks (bx, by, bw, bh in blocks): blocks there
    // as BC7 (rows of 16-byte blocks), rgba the same pixels decoded - whichever the texture was uploaded as
    void update_bc7(const std::string &path, uint32_t bx, uint32_t by, uint32_t bw, uint32_t bh, const uint8_t *blocks, const uint8_t *rgba);
    void clear();
    size_t pending() const { return queue_.size(); }
    uint64_t generation() const { return gen_ * 2 + enabled; }  // (changes when any texture's id may have: loaded, forgotten)
    size_t loaded() const { return map_.size() - queue_.size(); }
    bool enabled = true;

private:
    void load(Game &g, const std::string &path, Entry &e);
    std::unordered_map<std::string, Entry> map_;
    std::deque<std::string> queue_;
    uint64_t gen_ = 1;
    int caps_ = -1;  // bit 0 S3TC, bit 1 BPTC
};

TexCache &textures();  // (the app's one cache: both views share their textures)

// A material as the views draw it
struct DrawMaterial {
    std::string albedo, layer_mask;  // texture paths ("" none)
    std::array<float, 4> base = {1, 1, 1, 1}, uvso = {1, 1, 0, 0};
    std::array<std::array<float, 4>, 4> layers{};
    bool layered = false;
    float discard = -1;  // alpha test threshold (-1 none)
    bool helper = false; // shadow casters, occluders, decals and the like (drawn only on request)
    float flat[3] = {0.7f, 0.7f, 0.72f};  // the colour without textures
    // characters (IkCharacter): toon shading (a shadowed tone instead of falling light), and their colour layers
    // from a palette texture (ColorTableMap): columns BaseColorIndex1..4 of ColorTableDivideNumber, lit row / shadow row
    bool toon = false;
    bool blend = false;     // (see-through, blended by its albedo's alpha: Z-A's IkCharacterTransparent - glasses)
    bool additive = false;  // (glowing effects - fire, sparks: an unlit shader's fire / flame / effect materials, added
                            // over the scene in a pass of their own)
    std::array<float, 4> shadow = {0.6f, 0.5f, 0.5f, 0};
    // (Z-A characters, as the game's IkCharacter pixel shader mixes them: each layer's weight = its LayerMaskMap
    // channel x LayerMaskScaleN; the lit colour starts at (1 - the weights' sum) x albedo x BaseColor and is mixed
    // towards albedo x the layer's colour, the shadow colour starts at (1 - sum) x ShadowingColor and is mixed towards
    // the layer's shadow colour - the palette's lower row or ShadowingColorLayerN. The shadow colour multiplies the lit
    // colour on the shaded side (x mix(1, shadow, shadow amount)) and in occluded parts (x saturate(shadow + AO ^
    // OcclusionStrength)))
    std::array<float, 4> lms = {1, 1, 1, 1};
    std::array<std::array<float, 4>, 4> shadow_layers{};
    float saturation = 1, darkness = 0, occlusion = 1, half_lambert = 0, shading_bias = 1, shadowing_bias = 1;
    bool lym_scaled = false;
    std::array<float, 4> holo = {0, 0, 0, 0};  // (EnableHolocastEffect: a hologram in HolocastColor; w 1 on)
    std::array<float, 4> mirror = {0, 0, 0, 0};  // (albedo u, v, layer mask u, v: their samplers mirror-repeat)
    std::string color_table;
    int ct_div = 32;
    std::array<int, 4> ct_index = {1, 1, 1, 1};
    std::string ao;  // (an occlusion map over the first uvs)
    // terrain (shader "Terrain"): up to 8 layers' colour maps, each tiled by its SplatST, blended by the splat map's
    // two array layers (RGBA, RGBA)
    bool terrain = false;
    std::string splat[2];
    std::array<std::string, 8> layer_tex;
    std::array<std::array<float, 4>, 8> layer_st{};
    int nlayers = 0;
    // (its textures' GL ids, looked up by path once per TexCache::generation: a city's thousands of draws a frame
    // don't hash their paths every time)
    mutable uint64_t tex_gen = 0;
    mutable unsigned tex_ids[14] = {};
    unsigned tex(int slot, const std::string &path) const;  // (slot: 0 albedo, 1 layer mask, 2 colour table, 3 ao, 4/5 splats, 6.. layers)
};
DrawMaterial draw_material(const Material *m, const std::string &name);

class MatShader {
public:
    void ensure();
    // mode 0: flat colour, 1: the material, 2: vertex colours (attribute 3)
    void use(const float mvp[16], const float model[16]);
    // instanced: each copy's world matrix from attributes 4-7 (one per copy), placed by vp
    void use_instanced(const float vp[16]);
    void set_flat(const float c[3], float lift = 0);
    void set_vertex_colors(bool lit = true);
    void set_material(const DrawMaterial &m, bool textured, const float tint[4] = nullptr);
    void set_view(const float eye[3], float fog);  // (lighting: where the camera is, how thick the distance haze)
    void sky();                                    // a sky gradient over the whole target (before the scene)
    void set_vertex_colors_alpha(float alpha);     // unlit vertex colours at this opacity (overlays: navmeshes)
    unsigned program() const { return prog_; }
    std::string log;

private:
    unsigned prog_ = 0;
    int u_mvp = -1, u_model = -1, u_mode = -1, u_color = -1, u_base = -1, u_layer = -1, u_uvso = -1, u_has_alb = -1, u_has_lym = -1,
        u_discard = -1, u_alb = -1, u_lym = -1, u_tint = -1, u_alb_srgb = -1, u_st = -1, u_nlayers = -1;
    int u_vp = -1, u_inst = -1;
    int u_eye = -1, u_fog = -1, u_toon = -1, u_shadow = -1, u_has_ct = -1, u_ctidx = -1, u_ctdiv = -1, u_has_ao = -1;
    int u_lms = -1, u_slayer = -1, u_satdark = -1, u_blend = -1, u_toonp = -1, u_mirror = -1, u_holo = -1;
    unsigned sky_vao_ = 0, sky_vbo_ = 0;
};

}  // namespace ls
