// Light baking (Z-A interiors): our own baker, in the spirit of Source's VRAD - light maps for a new room's model.
//   1. a second UV set (the light map's) laid out over the room by xatlas (MIT, third_party/xatlas): charts packed into
//      one atlas at a texel density, aligned to the 4 x 4 blocks BC6H stores; vertices split along chart seams
//   2. every texel of the atlas lit by a CPU path tracer over the room's triangles (a BVH): direct light from point /
//      spot / sun lights (soft shadows: lights have a radius), emissive surfaces (sampled as area lights), the sky through
//      openings, and N bounces of indirect light gathered from the previous pass's light map (radiosity in light map
//      space, coloured by the surfaces' base colour pictures); texels inside geometry found and pushed out (no leaks)
//   3. dilated past the chart edges, the indirect part denoised (an edge-stopping filter in texel space), and written as
//      the game stores it: a BC6H texture array of 2 layers (formats/bc6h.h) - layer 0 the light (linear HDR, what a white
//      surface reflects), layer 1 the direct light at about 1/80 (the game's own maps: ~1.2% of layer 0, its own intensity
//      in the light files: GILightCommon/LightMapIntensity1)
// The room's materials then keep EnableLightMap with the new map (UVIndexLightMap 1): formats/interior.cpp.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "gltf.h"

namespace ls {

struct BakeLight {
    enum Type { Point, Spot, Sun } type = Point;
    float pos[3] = {0, 3, 0};
    float dir[3] = {0, -1, 0};   // (spot, sun: where it shines)
    float color[3] = {1, 1, 1};
    float intensity = 20;        // point / spot: E = intensity x cos / d^2 (20 = a ceiling lamp 2.5 m up lights the floor
                                 // to about 1, the game's own interiors' level); sun: the irradiance it gives (x pi)
    float radius = 0.1f;         // soft shadows: the light's size (sun: its angular radius in degrees)
    float range = 0;             // (> 0: fades to nothing there)
    float atten[3] = {0, 0, 1};  // point / spot falloff: E = intensity x cos / (c + l d + q d^2), d in metres (Source's
                                 // _constant/_linear/_quadratic_attn, _fifty_percent_distance - converted: gmod2studio)
    float cone = 45, cone_inner = 30;  // spot: outer / inner half-angles (degrees)
};

struct BakeSettings {
    std::vector<BakeLight> lights;
    float density = 12;          // texels per metre
    bool focus = false;          // (a box where the density holds; faces outside it get density x outside)
    float focus_lo[3] = {0, 0, 0}, focus_hi[3] = {0, 0, 0}, outside = 0.25f;
    int max_size = 2048;         // the atlas's largest side (the density drops to fit)
    int bounces = 3;
    int samples = 256;           // indirect rays per texel per bounce
    int light_samples = 24;      // shadow rays per light per texel (soft shadows)
    float sky[3] = {0, 0, 0};    // sky radiance (rays leaving the room)
    float exposure = 1;          // everything scaled
    bool auto_exposure = false;  // ("exposure": "auto") scaled so the floors' median light (texels facing up) is exposure_target
    float exposure_target = 0.45f;  // (the game's own rooms: light maps 0.3-0.6 - outdoor maps want about half)
    float emissive = 1;          // emissive materials' strength (glTF emissiveFactor x strength)
    std::map<std::string, std::array<float, 3>> emissive_materials;  // (more: material name -> radiance)
    float albedo_scale = 1;      // the bounce colour: base colour x this (clamped 0.95)
    float layer1 = 0.012f;       // layer 1 = direct light x this
    bool probe = true;           // (a diffuse probe of the room too: BakeOutput::probe)
    bool clear_blend = true;     // (glTF BLEND materials - glass, windows - cast no shadow: lamps light through them, as VRAD's $translucent)
    bool cast_shadows = true;    // (the room's materials get CastShadow 1: the game's real-time shadows from it fall on people)
    float probe_level = 0.77f;   // its mean
    bool probe_floors = false;   // ("probe_level": "floors") its mean = the floors' median light instead: people as lit as the ground
                                 // around them (a night map: dark away from its lamps), not at an interior's grey
    bool denoise = true;
    int threads = 0;             // 0: all cores
    struct Camera { std::string name; float pos[3] = {0, 1.6f, 0}, at[3] = {0, 1.6f, -1}; float fov = 70; int w = 960, h = 540; };
    std::vector<Camera> previews;  // (pictures of the baked room, ray traced: base colour x light map - for checking a bake)
};

// geometry that blocks and reflects light but gets no light map (props: the game's models placed in the room)
struct BakeOccluder {
    std::vector<float> pos;      // 3 per vertex, world
    std::vector<uint32_t> idx;
    float albedo[3] = {0.5f, 0.5f, 0.5f};
};

struct BakeOutput {
    uint32_t w = 0, h = 0;
    std::vector<float> l0, l1;   // RGB per texel, rows from the top (v = 0: the glTF's uv convention)
    std::vector<uint8_t> valid;  // (texels on the room)
    std::vector<std::pair<std::string, std::vector<uint8_t>>> previews;  // RGBA, the cameras' sizes
    // the room's light as a diffuse probe for characters and props (the env set's probemain_diffuse: a cube, faces +X -X
    // +Y -Y +Z -Z of probe_size^2 RGB), seen from the room's middle, 1.2 m over its floor; scaled to the game's own
    // interior probes' level (they're a plain grey ~0.77) - the room's colour and where its light comes from, kept
    std::vector<float> probe;
    int probe_size = 0;
    std::string log;
};

// sc's primitives get their light map uvs (uv1; vertices split where charts part) and the light is baked for those whose
// material `lightmapped` accepts (others only block and reflect). progress(stage, fraction) may be null.
bool light_bake(ImportScene &sc, const std::function<bool(const std::string &)> &lightmapped, const std::vector<BakeOccluder> &occ,
                const BakeSettings &s, BakeOutput &out, std::string &err,
                const std::function<void(const std::string &, float)> &progress = nullptr);

// the baked light as Z-A's light map file: a BC6H 2-layer array (the template: one of t1_i003's own maps)
class Game;
bool za_lightmap_file(Game &g, const BakeOutput &b, Bytes &out, std::string &err);
// the probe as Z-A's probemain_diffuse.bntx (a BC6H cube; the template: env_t1_i003's)
bool za_probe_file(Game &g, const BakeOutput &b, Bytes &out, std::string &err);

// room.json's "bake" object -> settings ({"lights": [{"type": "point", "pos": [..], "color": [..], "intensity": 20,
// "radius": 0.1, "range": 0, "dir": [..], "cone": 45, "cone_inner": 30}], "density", "max_size", "bounces", "samples",
// "light_samples", "sky": [r, g, b], "exposure", "emissive", "emissive_materials": {"name": [r, g, b]}, "albedo",
// "layer1", "probe", "probe_level", "cast_shadows", "denoise", "threads", "focus": {"min", "max", "outside"}, "previews": [{"name", "pos", "at", "fov", "w", "h"}]})
struct Json;
bool bake_settings_from_json(const Json &j, BakeSettings &s, std::string &err);

}  // namespace ls
