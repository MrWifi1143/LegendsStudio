#include "skybox.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "../core/bytes.h"
#include "../core/json.h"
#include "gltf.h"
#include "texture.h"

namespace ls {

static float srgb_to_lin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
static float lin_to_srgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; }

void SkyImage::sample(float u, float v, float out[3]) const {
    if (!w || !h) { out[0] = out[1] = out[2] = 0; return; }
    float x = std::clamp(u * w - 0.5f, 0.f, (float)w - 1), y = std::clamp(v * h - 0.5f, 0.f, (float)h - 1);
    uint32_t x0 = (uint32_t)x, y0 = (uint32_t)y, x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    float fx = x - x0, fy = y - y0;
    for (int c = 0; c < 3; c++) {
        float a = rgb[((size_t)y0 * w + x0) * 3 + c], b = rgb[((size_t)y0 * w + x1) * 3 + c];
        float d = rgb[((size_t)y1 * w + x0) * 3 + c], e = rgb[((size_t)y1 * w + x1) * 3 + c];
        out[c] = (a * (1 - fx) + b * fx) * (1 - fy) + (d * (1 - fx) + e * fx) * fy;
    }
}

// Radiance RGBE (.hdr): "#?RADIANCE" / "#?RGBE" header lines, a blank line, "-Y h +X w", then rows - flat RGBE, or new-style
// run-length (2 2 hi lo, then each of the 4 channels in runs)
static bool hdr_read(const Bytes &f, SkyImage &out, std::string &err) {
    size_t p = 0;
    auto line = [&]() {
        std::string s;
        while (p < f.size() && f[p] != '\n') s += (char)f[p++];
        if (p < f.size()) p++;
        return s;
    };
    std::string l = line();
    if (l.rfind("#?", 0) != 0) { err = "not a Radiance .hdr"; return false; }
    while (p < f.size() && !(l = line()).empty())
        if (l.rfind("FORMAT=", 0) == 0 && l != "FORMAT=32-bit_rle_rgbe") { err = "only RGBE .hdr files"; return false; }
    l = line();
    int w = 0, h = 0;
    char ya = 0, xa = 0, ys = 0, xs = 0;
    if (std::sscanf(l.c_str(), "%c%c %d %c%c %d", &ys, &ya, &h, &xs, &xa, &w) != 6 || ya != 'Y' || xa != 'X' || w <= 0 || h <= 0) {
        err = "unusual .hdr orientation: " + l;
        return false;
    }
    out.w = (uint32_t)w, out.h = (uint32_t)h;
    out.rgb.assign((size_t)w * h * 3, 0.f);
    std::vector<uint8_t> row((size_t)w * 4);
    for (int y = 0; y < h; y++) {
        if (p + 4 > f.size()) { err = ".hdr: truncated"; return false; }
        if (w >= 8 && w < 32768 && f[p] == 2 && f[p + 1] == 2 && ((f[p + 2] << 8) | f[p + 3]) == w) {
            p += 4;
            for (int c = 0; c < 4; c++)
                for (int x = 0; x < w;) {
                    if (p >= f.size()) { err = ".hdr: truncated"; return false; }
                    int n = f[p++];
                    if (n > 128) {
                        n -= 128;
                        if (p >= f.size() || x + n > w) { err = ".hdr: bad run"; return false; }
                        uint8_t v = f[p++];
                        for (int k = 0; k < n; k++) row[(size_t)(x++) * 4 + c] = v;
                    } else {
                        if (n == 0 || p + n > f.size() || x + n > w) { err = ".hdr: bad run"; return false; }
                        for (int k = 0; k < n; k++) row[(size_t)(x++) * 4 + c] = f[p++];
                    }
                }
        } else {
            if (p + (size_t)w * 4 > f.size()) { err = ".hdr: truncated"; return false; }
            std::memcpy(row.data(), &f[p], (size_t)w * 4), p += (size_t)w * 4;
        }
        int yy = ys == '-' ? y : h - 1 - y;
        for (int x = 0; x < w; x++) {
            int xx = xs == '+' ? x : w - 1 - x;
            const uint8_t *e = &row[(size_t)x * 4];
            float k = e[3] ? std::ldexp(1.f, (int)e[3] - 136) : 0.f;
            for (int c = 0; c < 3; c++) out.rgb[((size_t)yy * w + xx) * 3 + c] = (e[c] + 0.5f) * k;
        }
    }
    return true;
}

bool sky_image_load(const std::string &file, SkyImage &out, std::string &err) {
    Bytes f;
    if (!read_file(file, f)) { err = "can't read " + file; return false; }
    if (f.size() > 2 && f[0] == '#' && f[1] == '?') {
        if (!hdr_read(f, out, err)) { err = file + ": " + err; return false; }
        return true;
    }
    std::vector<uint8_t> px;
    uint32_t w = 0, h = 0;
    if (!png_read(f, px, w, h, err)) { err = file + ": " + err + " (PNG or Radiance .hdr)"; return false; }
    out.w = w, out.h = h;
    out.rgb.resize((size_t)w * h * 3);
    float lut[256];
    for (int i = 0; i < 256; i++) lut[i] = srgb_to_lin(i / 255.f);
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int c = 0; c < 3; c++) out.rgb[i * 3 + c] = lut[px[i * 4 + c]];
    return true;
}

void SkyCube::sample(const float d[3], float out[3]) const {
    float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l <= 0) { out[0] = out[1] = out[2] = 0; return; }
    float x = d[0] / l, y = d[1] / l, z = d[2] / l;
    if (is_pano) {
        const float pi = 3.14159265358979f;
        float u = 0.5f + std::atan2(x, -z) / (2 * pi), v = 0.5f - std::asin(std::clamp(y, -1.f, 1.f)) / pi;
        u -= std::floor(u);
        pano.sample(u, v, out);
        return;
    }
    // (the face this direction leaves the cube through: the most along it)
    size_t best = 0;
    float bd = -2;
    for (size_t i = 0; i < faces.size(); i++) {
        float dd = x * fwd[i][0] + y * fwd[i][1] + z * fwd[i][2];
        if (dd > bd) bd = dd, best = i;
    }
    if (faces.empty() || bd <= 0) { out[0] = out[1] = out[2] = 0; return; }
    const auto &F = fwd[best], &U = up[best];
    float R[3] = {F[1] * U[2] - F[2] * U[1], F[2] * U[0] - F[0] * U[2], F[0] * U[1] - F[1] * U[0]};  // (forward x up)
    float sx = (x * R[0] + y * R[1] + z * R[2]) / bd, sy = (x * U[0] + y * U[1] + z * U[2]) / bd;
    faces[best].sample((sx + 1) / 2, (1 - sy) / 2, out);
}

bool sky_cube_load(const Json &sj, const std::string &dir, SkyCube &out, std::string &log, std::string &err) {
    out = SkyCube();
    auto rel = [&](const std::string &p) {
        if (p.empty() || p[0] == '/' || (p.size() > 1 && p[1] == ':') || dir.empty()) return p;
        return dir + (dir.back() == '/' || dir.back() == '\\' ? "" : "/") + p;
    };
    if (sj["image"].type == Json::Str) {
        if (!sky_image_load(rel(sj["image"].string()), out.pano, err)) return false;
        out.is_pano = true;
        log += "  sky: panorama " + sj["image"].string() + " " + std::to_string(out.pano.w) + "x" + std::to_string(out.pano.h) + "\n";
        return true;
    }
    struct Side { const char *name; std::array<float, 3> f, u; };
    // (Source / GMod: rt bk lf ft up dn - Quake's st_to_vec in the converter's frame; OpenGL cubemap: px nx py ny pz nz, z flipped)
    // (Quake's st_to_vec drawn with its skytexorder {0,2,1,3,4,5}: lf is the -x face, bk the +y one - checked on HL2's skies: every
    // edge meets its neighbour's, rt -> ft -> lf -> bk round to the right, rt's top on up's bottom)
    static const Side src[] = {{"rt", {1, 0, 0}, {0, 1, 0}}, {"bk", {0, 0, -1}, {0, 1, 0}}, {"lf", {-1, 0, 0}, {0, 1, 0}},
                               {"ft", {0, 0, 1}, {0, 1, 0}}, {"up", {0, 1, 0}, {-1, 0, 0}}, {"dn", {0, -1, 0}, {1, 0, 0}}};
    static const Side gl[] = {{"px", {1, 0, 0}, {0, 1, 0}}, {"nx", {-1, 0, 0}, {0, 1, 0}}, {"py", {0, 1, 0}, {0, 0, 1}},
                              {"ny", {0, -1, 0}, {0, 0, -1}}, {"pz", {0, 0, -1}, {0, 1, 0}}, {"nz", {0, 0, 1}, {0, 1, 0}}};
    static const std::pair<const char *, const char *> alias[] = {{"right", "px"}, {"left", "nx"}, {"top", "py"}, {"bottom", "ny"},
                                                                  {"front", "pz"}, {"back", "nz"}};
    const Json &fj = sj["faces"];
    std::vector<std::pair<std::string, std::string>> files;  // (face name, file)
    if (fj.type == Json::Arr) {
        if (fj.size() != 6) { err = "skybox faces: six files (px nx py ny pz nz), or an object by face name"; return false; }
        for (size_t i = 0; i < 6; i++) files.push_back({gl[i].name, fj[i].string()});
    } else if (fj.type == Json::Obj) {
        for (auto &[k, v] : fj.obj) {
            std::string n = k;
            for (auto &[a, b] : alias) if (n == a) n = b;
            files.push_back({n, v.string()});
        }
    } else {
        err = "skybox: \"faces\" (six pictures) or \"image\" (a panorama)";
        return false;
    }
    for (auto &[n, file] : files) {
        const Side *s = nullptr;
        for (const Side &x : src) if (n == x.name) s = &x;
        for (const Side &x : gl) if (n == x.name) s = &x;
        if (!s) { err = "skybox: no face \"" + n + "\" (rt bk lf ft up dn, or px nx py ny pz nz)"; return false; }
        if (file.empty()) continue;  // (a face left out: black - a GMod sky's missing dn)
        SkyImage im;
        if (!sky_image_load(rel(file), im, err)) return false;
        out.faces.push_back(std::move(im)), out.fwd.push_back(s->f), out.up.push_back(s->u);
    }
    if (out.faces.empty()) { err = "skybox: no face pictures"; return false; }
    log += "  sky: " + std::to_string(out.faces.size()) + " faces (" + std::to_string(out.faces[0].w) + "x" + std::to_string(out.faces[0].h) + ")\n";
    return true;
}

// the atlas cells: +x -x +y / -y +z -z, each face's look and top edge as SkyCube's (the room's frame), turned to the box's faces
static const float kCell[6][2][3] = {{{1, 0, 0}, {0, 1, 0}}, {{-1, 0, 0}, {0, 1, 0}}, {{0, 1, 0}, {0, 0, 1}},
                                     {{0, -1, 0}, {0, 0, -1}}, {{0, 0, 1}, {0, 1, 0}}, {{0, 0, -1}, {0, 1, 0}}};

float sky_atlas(const SkyCube &c, uint32_t face, uint32_t border, float exposure, std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h,
                float yaw_deg, float saturation, float max_headroom) {
    const uint32_t cs = face + 2 * border;
    w = cs * 3, h = cs * 2;
    rgba.assign((size_t)w * h * 4, 255);
    std::vector<float> lin((size_t)w * h * 3);
    const float ya = -yaw_deg * 3.14159265f / 180.f, cy = std::cos(ya), sy = std::sin(ya);
    auto rows = [&](uint32_t y0, uint32_t y1) {
        for (uint32_t y = y0; y < y1; y++)
            for (uint32_t x = 0; x < w; x++) {
                uint32_t ci = (y / cs) * 3 + x / cs;
                const float *F = kCell[ci][0], *U = kCell[ci][1];
                float R[3] = {F[1] * U[2] - F[2] * U[1], F[2] * U[0] - F[0] * U[2], F[0] * U[1] - F[1] * U[0]};
                // (the texel's centre on the face: -1..1 inside the face, past it in the border - the neighbours' directions)
                float s = ((float)(x % cs) + 0.5f - border) / face * 2 - 1, t = ((float)(y % cs) + 0.5f - border) / face * 2 - 1;
                float d[3];
                for (int k = 0; k < 3; k++) d[k] = F[k] + s * R[k] - t * U[k];
                float r[3] = {d[0] * cy - d[2] * sy, d[1], d[0] * sy + d[2] * cy}, col[3];  // (the sky turned by yaw: east toward south)
                c.sample(r, col);
                float L = 0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2];
                float *o = &lin[((size_t)y * w + x) * 3];
                for (int k = 0; k < 3; k++) o[k] = std::max(0.f, (L + saturation * (col[k] - L)) * exposure);
            }
    };
    unsigned nt = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> th;
    for (unsigned i = 0; i < nt; i++) th.emplace_back(rows, h * i / nt, h * (i + 1) / nt);
    for (auto &t : th) t.join();
    // (headroom: the brightest channel's 99.9th percentile, at most max_headroom - stored darker by it)
    float scale = 1;
    if (max_headroom > 1) {
        std::vector<float> mx((size_t)w * h);
        for (size_t i = 0; i < mx.size(); i++) mx[i] = std::max({lin[i * 3], lin[i * 3 + 1], lin[i * 3 + 2]});
        size_t k = mx.size() * 999 / 1000;
        std::nth_element(mx.begin(), mx.begin() + (long)k, mx.end());
        scale = std::clamp(mx[k], 1.f, max_headroom);
    }
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int k = 0; k < 3; k++) rgba[i * 4 + k] = (uint8_t)std::lround(lin_to_srgb(std::clamp(lin[i * 3 + k] / scale, 0.f, 1.f)) * 255);
    return scale;
}

void sky_box_scene(float half, const float centre[3], uint32_t face, uint32_t border, const std::vector<uint8_t> &rgba, uint32_t w,
                   uint32_t h, const std::string &material, ImportScene &sc, int n, bool up_normals) {
    ImportPrim p;
    p.mesh = material, p.material = material;
    const uint32_t cs = face + 2 * border;
    n = std::max(1, n);
    for (int ci = 0; ci < 6; ci++) {
        const float *F = kCell[ci][0], *U = kCell[ci][1];
        float R[3] = {F[1] * U[2] - F[2] * U[1], F[2] * U[0] - F[0] * U[2], F[0] * U[1] - F[1] * U[0]};
        const float u0 = (float)((ci % 3) * cs + border) / w, v0 = (float)((ci / 3) * cs + border) / h;
        const float du = (float)face / w, dv = (float)face / h;
        const uint32_t base = (uint32_t)p.verts();
        for (int j = 0; j <= n; j++)
            for (int i = 0; i <= n; i++) {
                float s = (float)i / n * 2 - 1, t = (float)j / n * 2 - 1;  // (t down the picture)
                // (on a sphere, not the cube: no corners at 1.7x the distance - the game's far plane is between 5.1 and 6.1 km (a 5.5 km
                // box lost its far faces in game); the cube face's (s, t) stay the UVs - exact at the vertices, close enough between)
                float d[3], l = 0;
                for (int k = 0; k < 3; k++) d[k] = F[k] + s * R[k] - t * U[k], l += d[k] * d[k];
                l = std::sqrt(l);
                for (int k = 0; k < 3; k++) p.pos.push_back(centre[k] + half * d[k] / l);
                for (int k = 0; k < 3; k++) p.nrm.push_back(up_normals ? (k == 1 ? 1.f : 0.f) : -F[k]);
                p.uv0.push_back(u0 + du * i / n), p.uv0.push_back(v0 + dv * j / n);
                p.col.insert(p.col.end(), {1, 1, 1, 1});
            }
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                uint32_t a = base + (uint32_t)(j * (n + 1) + i), b = a + 1, c = a + (uint32_t)(n + 1), d = c + 1;
                // (seen from inside, looking along F: right = R, up = U; counter-clockwise there = the front)
                p.idx.insert(p.idx.end(), {a, c, b, b, c, d});
            }
    }
    sc.prims.push_back(std::move(p));
    GltfImage im;
    im.name = material + ".png", im.mime = "image/png";
    Bytes png = png_encode(rgba.data(), w, h);
    im.data.assign(png.begin(), png.end());
    sc.rig.images.push_back(std::move(im));
    sc.rig.material_image.push_back({material, (int)sc.rig.images.size() - 1});
    GltfRig::MaterialLight ml;
    ml.name = material;
    sc.rig.material_light.push_back(ml);
}

}  // namespace ls
