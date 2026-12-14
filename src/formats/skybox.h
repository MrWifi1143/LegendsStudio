// Skies of their own for new maps (both games): a room file's "skybox" - six cube faces (a Source / GMod skybox's
// rt bk lf ft up dn, or an OpenGL cubemap's px nx py ny pz nz) or one equirectangular panorama, PNG or Radiance .hdr - made
// into ONE picture: the cube's faces side by side (3 x 2), each with a border taken from its neighbours by direction (no seams
// with filtering and mips), on a sphere round the map (the cube's faces pushed out, inward) drawn by an unlit material. The game's own sky stays out
// (it would sit behind the box anyway); its fog, sun light and time of day are left as they are.
//
// Directions are the room's frame (the glTF's: y up, -z north). A face is the view from the middle looking along it, not
// mirrored. Source faces (gmod2studio's frame: Source (x, y, z) -> (x, z, -y)): rt +x, lf -x, bk -z, ft +z (top edges up),
// up +y (top edge -x), dn -y (top edge +x). OpenGL cubemap faces (as exporters write them; the cube's z flipped into the room:
// pz is the front, north): px +x, nx -x, pz -z, nz +z (top edges up), py +y (top edge +z), ny -y (top edge -z).
// Panorama: its middle looks north (-z), east (+x) at three quarters, the top row straight up.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ls {

struct Json;
struct ImportScene;

struct SkyImage {
    uint32_t w = 0, h = 0;
    std::vector<float> rgb;  // linear, 3 floats a pixel, rows from the top
    // a pixel bilinearly (u, v in 0..1 from the top-left; clamped at the edges)
    void sample(float u, float v, float out[3]) const;
};
// PNG (sRGB -> linear) or Radiance .hdr (linear, RGBE: flat or run-length rows)
bool sky_image_load(const std::string &file, SkyImage &out, std::string &err);

struct SkyCube {
    // six faces (any size each) with their looking direction and the direction of their top edge, or one panorama
    std::vector<SkyImage> faces;
    std::vector<std::array<float, 3>> fwd, up;
    SkyImage pano;
    bool is_pano = false;
    // the sky's colour seen along dir (any length)
    void sample(const float dir[3], float out[3]) const;
};

// the room file's "skybox" read: {"faces": {"rt": "sky_rt.png", ...} | ["px.png", "nx.png", "py.png", "ny.png", "pz.png", "nz.png"],
// "image": "panorama.png|.hdr", "yaw": degrees (turns the sky round y, east toward south), ...}; files relative to dir
bool sky_cube_load(const Json &sj, const std::string &dir, SkyCube &out, std::string &log, std::string &err);

// The atlas: 3 x 2 cells of (face + 2 border) pixels - +x, -x, +y on top, -y, +z, -z below - as RGBA8 sRGB. exposure
// multiplies the light (HDR pictures: what reaches 1.0 is white); saturation pushes colours away from their grey (linear light,
// Rec. 709 luminance kept). Colours past 1.0 (saturation, exposure) are kept by storing the atlas darker: returns that factor
// (>= 1: the material's intensity x it gives the light back). out: its size in w, h.
float sky_atlas(const SkyCube &c, uint32_t face, uint32_t border, float exposure, std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h,
                float yaw_deg = 0, float saturation = 1, float max_headroom = 1);

// The sky's model: the cube's six faces (n x n quads each) pushed out onto a sphere of radius `half` metres round centre, turned
// inward, with the atlas's UVs, one prim of `material`; the atlas as the material's picture (PNG, rig.images / material_image).
// up_normals: every vertex's normal straight up instead of inward - a lit sky (its picture the colour of a lit material) then takes the
// light a flat floor in the open does: the sun's, the sky's, the moon's - all over alike, following the time of day.
void sky_box_scene(float half, const float centre[3], uint32_t face, uint32_t border, const std::vector<uint8_t> &rgba, uint32_t w,
                   uint32_t h, const std::string &material, ImportScene &sc, int n = 16, bool up_normals = false);

}  // namespace ls
