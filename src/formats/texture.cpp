#include "texture.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <thread>

#include "miniz.h"
#include "bc6h.h"

namespace ls {

TexFormat tex_format(uint32_t code) {
    TexFormat f;
    uint32_t type = code >> 8, data = code & 0xff;
    f.srgb = data == 6;
    f.sign = data == 2 || data == 5;
    auto set = [&](TexFormat::Kind k, uint32_t bw, uint32_t bh, uint32_t bpp, const char *n) { f.kind = k, f.bw = bw, f.bh = bh, f.bpp = bpp, f.name = n; };
    switch (type) {
    case 0x02: set(TexFormat::R8, 1, 1, 1, "R8"); break;
    case 0x09: set(TexFormat::RG8, 1, 1, 2, "RG8"); break;
    case 0x0a: if (data == 5) set(TexFormat::R16F, 1, 1, 2, "R16F"); break;  // (Arceus's terrain heightmaps)
    case 0x0e: set(TexFormat::RGB10A2, 1, 1, 4, "RGB10A2"); break;           // (their normal maps)
    case 0x0b: set(TexFormat::RGBA8, 1, 1, 4, "RGBA8"); break;
    case 0x0c: set(TexFormat::BGRA8, 1, 1, 4, "BGRA8"); break;
    case 0x1a: set(TexFormat::BC1, 4, 4, 8, "BC1"); break;
    case 0x1b: set(TexFormat::BC2, 4, 4, 16, "BC2"); break;
    case 0x1c: set(TexFormat::BC3, 4, 4, 16, "BC3"); break;
    case 0x1d: set(TexFormat::BC4, 4, 4, 8, "BC4"); break;
    case 0x1e: set(TexFormat::BC5, 4, 4, 16, "BC5"); break;
    case 0x1f: set(TexFormat::BC6H, 4, 4, 16, "BC6H"), f.sign = data == 5; break;
    case 0x20: set(TexFormat::BC7, 4, 4, 16, "BC7"); break;
    default:
        if (type >= 0x2d && type <= 0x3a) {
            static const uint8_t dims[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
            set(TexFormat::ASTC, dims[type - 0x2d][0], dims[type - 0x2d][1], 16, "ASTC");
        }
    }
    return f;
}

static uint32_t u32at(const Bytes &b, size_t o) { return rd<uint32_t>(b.data(), b.size(), o); }
static uint64_t u64at(const Bytes &b, size_t o) { return rd<uint64_t>(b.data(), b.size(), o); }

bool bntx_rename(Bytes &f, const std::string &name, std::string &err) {
    if (f.size() < 0x40 || std::memcmp(f.data(), "BNTX", 4) || std::memcmp(f.data() + 0x20, "NX  ", 4)) { err = "not a BNTX texture"; return false; }
    if (u32at(f, 0x24) != 1) { err = "not a single texture"; return false; }
    size_t brti = (size_t)u64at(f, (size_t)u64at(f, 0x28));
    if (brti + 0xa0 > f.size() || std::memcmp(f.data() + brti, "BRTI", 4)) { err = "bad BNTX texture info"; return false; }
    size_t nm = (size_t)u64at(f, brti + 0x60);
    if (nm + 2 > f.size()) { err = "bad texture name"; return false; }
    uint16_t len = rd<uint16_t>(f.data(), f.size(), nm);
    if (name.empty() || name.size() > len || nm + 2 + len + 1 > f.size()) { err = "the new name is longer than the old"; return false; }
    uint16_t nl = (uint16_t)name.size();
    std::memcpy(f.data() + nm, &nl, 2);
    std::memcpy(f.data() + nm + 2, name.data(), nl);
    std::memset(f.data() + nm + 2 + nl, 0, (size_t)len - nl + 1);
    size_t dic = (size_t)u64at(f, 0x38);  // (_DIC: count, then nodes {u32 bit, u16 left, u16 right, u64 key}: the root, the entry)
    if (dic && dic + 8 + 32 <= f.size() && !std::memcmp(f.data() + dic, "_DIC", 4) && u32at(f, dic + 4) == 1) {
        uint32_t bit = 0;  // (the first bit of the key, counted from its last character's lowest)
        while (bit < 8u * nl && !((uint8_t)name[nl - 1 - bit / 8] >> (bit % 8) & 1)) bit++;
        std::memcpy(f.data() + dic + 8 + 16, &bit, 4);
    }
    return true;
}

std::string bntx_unique_name(const std::string &like_name, const std::string &path) {
    size_t L = like_name.size();
    std::string tail = L >= 4 ? like_name.substr(L - 4) : like_name;
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)fnv1a64(path));
    std::string head = std::string("lz") + hex;
    size_t want = L - tail.size();
    while (head.size() < want) head += "z";
    return head.substr(0, want) + tail;
}

bool Bntx::parse(const Bytes &data, std::string &err) {
    file = data;
    tex.clear();
    if (file.size() < 0x40 || std::memcmp(file.data(), "BNTX", 4) || std::memcmp(file.data() + 0x20, "NX  ", 4)) { err = "not a BNTX texture"; return false; }
    uint32_t n = u32at(file, 0x24);
    uint64_t arr = u64at(file, 0x28);
    brtd = (size_t)u64at(file, 0x30);
    if (n > 4096 || arr + 8ull * n > file.size() || brtd + 0x10 > file.size()) { err = "bad BNTX header"; return false; }
    for (uint32_t k = 0; k < n; k++) {
        size_t t = (size_t)u64at(file, arr + 8 * k);
        if (t + 0xa0 > file.size() || std::memcmp(file.data() + t, "BRTI", 4)) { err = "bad BNTX texture info"; return false; }
        TexInfo ti;
        ti.at = t;
        ti.tile = rd<uint16_t>(file.data(), file.size(), t + 0x12);
        ti.mips = rd<uint16_t>(file.data(), file.size(), t + 0x16);
        ti.format = u32at(file, t + 0x1c);
        ti.width = u32at(file, t + 0x24), ti.height = u32at(file, t + 0x28), ti.depth = std::max(1u, u32at(file, t + 0x2c));
        ti.layers = std::max(1u, u32at(file, t + 0x30));
        ti.bh_log2 = u32at(file, t + 0x34) & 7;
        ti.image_size = u32at(file, t + 0x50), ti.alignment = u32at(file, t + 0x54);
        size_t nm = (size_t)u64at(file, t + 0x60);
        if (nm + 2 <= file.size()) {
            uint16_t l = rd<uint16_t>(file.data(), file.size(), nm);
            if (nm + 2 + l <= file.size()) ti.name.assign((const char *)file.data() + nm + 2, l);
        }
        size_t mp = (size_t)u64at(file, t + 0x70);
        if (ti.mips > 32 || mp + 8ull * ti.mips > file.size()) { err = "bad mip table"; return false; }
        for (uint32_t m = 0; m < ti.mips; m++) ti.mip_offsets.push_back(u64at(file, mp + 8 * m));
        tex.push_back(std::move(ti));
    }
    return true;
}

// Tegra X1 block linear: 64-byte x 8-row GOBs stacked block_height (GOBs) high
static size_t gob_offset(size_t xb, size_t y, size_t width_gobs, size_t bh) {
    size_t gob = (y / (8 * bh)) * 512 * bh * width_gobs + (xb / 64) * 512 * bh + ((y % (8 * bh)) / 8) * 512;
    size_t x = xb % 64, yy = y % 8;
    return gob + (x / 32) * 256 + (yy / 2) * 64 + ((x % 32) / 16) * 32 + (yy % 2) * 16 + (x % 16);
}

static size_t mip_block_height(size_t height_blocks, size_t bh) {
    while (bh > 1 && height_blocks <= (bh / 2) * 8) bh /= 2;
    return bh;
}

bool Bntx::mip_linear(int t, int mip, int layer, Bytes &out, uint32_t &w, uint32_t &h, std::string &err) const {
    if (t < 0 || t >= (int)tex.size()) { err = "no such texture"; return false; }
    const TexInfo &ti = tex[t];
    TexFormat f = tex_format(ti.format);
    if (f.kind == TexFormat::Unknown) { err = "texture format " + std::to_string(ti.format) + " not supported"; return false; }
    if (mip < 0 || mip >= (int)ti.mips) { err = "no such mip"; return false; }
    w = std::max(1u, ti.width >> mip), h = std::max(1u, ti.height >> mip);
    size_t wb = (w + f.bw - 1) / f.bw, hb = (h + f.bh - 1) / f.bh, row = wb * f.bpp;
    size_t base = (size_t)ti.mip_offsets[mip];
    if (layer > 0) base += (size_t)layer * (ti.image_size / ti.layers);
    out.assign(row * hb, 0);
    if (ti.tile == 1) {  // linear (pitch aligned to 32)
        size_t pitch = (row + 31) / 32 * 32;
        if (base + pitch * (hb - 1) + row > file.size()) { err = "texture data cut short"; return false; }
        for (size_t y = 0; y < hb; y++) std::memcpy(&out[y * row], &file[base + y * pitch], row);
        return true;
    }
    size_t bh = mip_block_height(hb, (size_t)1 << ti.bh_log2);
    size_t width_gobs = (row + 63) / 64;
    size_t size = width_gobs * 512 * bh * ((hb + 8 * bh - 1) / (8 * bh));
    if (base + size > file.size()) { err = "texture data cut short"; return false; }
    const uint8_t *src = file.data() + base;
    for (size_t y = 0; y < hb; y++)
        for (size_t x = 0; x < row; x += 16) {  // (16-byte runs stay contiguous in a GOB)
            size_t n = std::min<size_t>(16, row - x);
            std::memcpy(&out[y * row + x], src + gob_offset(x, y, width_gobs, bh), n);
        }
    return true;
}

bool Bntx::mip_store(int t, int mip, int layer, const Bytes &in, std::string &err) {
    if (t < 0 || t >= (int)tex.size()) { err = "no such texture"; return false; }
    const TexInfo &ti = tex[t];
    TexFormat f = tex_format(ti.format);
    if (f.kind == TexFormat::Unknown || mip < 0 || mip >= (int)ti.mips) { err = "no such mip / format"; return false; }
    uint32_t w = std::max(1u, ti.width >> mip), h = std::max(1u, ti.height >> mip);
    size_t wb = (w + f.bw - 1) / f.bw, hb = (h + f.bh - 1) / f.bh, row = wb * f.bpp;
    if (in.size() != row * hb) { err = "the image isn't that mip's size"; return false; }
    size_t base = (size_t)ti.mip_offsets[mip];
    if (layer > 0) base += (size_t)layer * (ti.image_size / ti.layers);
    if (ti.tile == 1) {
        size_t pitch = (row + 31) / 32 * 32;
        if (base + pitch * (hb - 1) + row > file.size()) { err = "texture data cut short"; return false; }
        for (size_t y = 0; y < hb; y++) std::memcpy(&file[base + y * pitch], &in[y * row], row);
        return true;
    }
    size_t bh = mip_block_height(hb, (size_t)1 << ti.bh_log2), width_gobs = (row + 63) / 64;
    size_t size = width_gobs * 512 * bh * ((hb + 8 * bh - 1) / (8 * bh));
    if (base + size > file.size()) { err = "texture data cut short"; return false; }
    for (size_t y = 0; y < hb; y++)
        for (size_t x = 0; x < row; x += 16) std::memcpy(&file[base + gob_offset(x, y, width_gobs, bh)], &in[y * row + x], std::min<size_t>(16, row - x));
    return true;
}

float half_to_float(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? std::ldexp((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}

uint16_t float_to_half(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000;
    int e = (int)((x >> 23) & 255) - 127 + 15;
    uint32_t m = x & 0x7fffff;
    if (e <= 0) return (uint16_t)s;  // (too small: zero)
    if (e >= 31) return (uint16_t)(s | 0x7c00);
    uint32_t r = s | (uint32_t)e << 10 | m >> 13;
    if (m & 0x1000) r++;  // (rounded)
    return (uint16_t)r;
}

// ---- block decoders ----

static void rgb565(uint16_t c, uint8_t o[3]) {
    o[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31), o[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63), o[2] = (uint8_t)((c & 31) * 255 / 31);
}

static void bc1_block(const uint8_t *b, uint8_t out[64], bool bc1_alpha) {
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    uint8_t pal[4][4];
    rgb565(c0, pal[0]), rgb565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    if (c0 > c1 || !bc1_alpha) {
        for (int i = 0; i < 3; i++) pal[2][i] = (uint8_t)((2 * pal[0][i] + pal[1][i]) / 3), pal[3][i] = (uint8_t)((pal[0][i] + 2 * pal[1][i]) / 3);
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int i = 0; i < 3; i++) pal[2][i] = (uint8_t)((pal[0][i] + pal[1][i]) / 2), pal[3][i] = 0;
        pal[2][3] = 255, pal[3][3] = 0;
    }
    uint32_t bits = (uint32_t)b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
    for (int p = 0; p < 16; p++) std::memcpy(&out[p * 4], pal[(bits >> (2 * p)) & 3], 4);
}

static void bc4_block(const uint8_t *b, uint8_t out[16], bool sign) {
    float e0, e1;
    if (sign) e0 = std::max((int8_t)b[0] / 127.0f, -1.0f), e1 = std::max((int8_t)b[1] / 127.0f, -1.0f);
    else e0 = b[0] / 255.0f, e1 = b[1] / 255.0f;
    float pal[8] = {e0, e1};
    if (e0 > e1) for (int i = 1; i < 7; i++) pal[i + 1] = ((7 - i) * e0 + i * e1) / 7;
    else {
        for (int i = 1; i < 5; i++) pal[i + 1] = ((5 - i) * e0 + i * e1) / 5;
        pal[6] = sign ? -1.0f : 0.0f, pal[7] = 1;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int p = 0; p < 16; p++) {
        float v = pal[(bits >> (3 * p)) & 7];
        if (sign) v = v * 0.5f + 0.5f;  // (shown as 0..1)
        out[p] = (uint8_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255);
    }
}

// BC7 (all eight modes)
namespace bc7 {

struct Bits {
    const uint8_t *b;
    int pos = 0;
    uint32_t get(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, pos++) v |= (uint32_t)((b[pos >> 3] >> (pos & 7)) & 1) << i;
        return v;
    }
};

static const uint16_t part2[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660,
    0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c, 0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22};

static const uint8_t part3[64][16] = {
    {0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2},{0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1},{0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1},{0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2},{0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2},{0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1},{0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1},
    {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2},{0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2},{0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2},{0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2},
    {0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2},{0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2},{0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2},{0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0},
    {0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2},{0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0},{0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2},{0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1},
    {0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2},{0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1},{0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2},{0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0},
    {0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0},{0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2},{0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0},{0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1},
    {0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2},{0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2},{0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1},{0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1},
    {0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2},{0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1},{0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2},{0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0},
    {0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0},{0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0},{0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0},{0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1},
    {0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1},{0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2},{0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1},{0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2},
    {0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1},{0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1},{0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1},{0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1},
    {0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2},{0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1},{0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2},{0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2},
    {0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2},{0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2},{0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2},{0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2},
    {0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2},{0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2},{0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2},{0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2},
    {0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1},{0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2},{0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2},{0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0}};

static const uint8_t anchor2[64] = {15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,2,8,2,2,8,8,15,2,8,2,2,8,8,2,2,
                                    15,15,6,8,2,8,15,15,2,8,2,2,2,15,15,6,6,2,6,8,15,15,2,2,15,15,15,15,15,2,2,15};
static const uint8_t anchor3a[64] = {3,3,15,15,8,3,15,15,8,8,6,6,6,5,3,3,3,3,8,15,3,3,6,10,5,8,8,6,8,5,15,15,
                                     8,15,3,5,6,10,8,15,15,3,15,5,15,15,15,15,3,15,5,5,5,8,5,10,5,10,8,13,15,12,3,3};
static const uint8_t anchor3b[64] = {15,8,8,3,15,15,3,8,15,15,15,15,15,15,15,8,15,8,15,3,15,8,15,8,3,15,6,10,15,15,10,8,
                                     15,3,15,10,10,8,9,10,6,15,8,15,3,6,6,8,15,3,15,15,15,15,15,15,15,15,15,15,3,15,15,8};

static const uint8_t w2[4] = {0, 21, 43, 64}, w3[8] = {0, 9, 18, 27, 37, 46, 55, 64},
                     w4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

static int interp(int a, int b, int idx, int bits) {
    const uint8_t *w = bits == 2 ? w2 : bits == 3 ? w3 : w4;
    return (a * (64 - w[idx]) + b * w[idx] + 32) >> 6;
}

static void block(const uint8_t *src, uint8_t out[64]) {
    Bits r{src};
    int mode = 0;
    while (mode < 8 && !r.get(1)) mode++;
    if (mode == 8) { std::memset(out, 0, 64); return; }
    static const int ns[8] = {3, 2, 3, 2, 1, 1, 1, 2}, pb[8] = {4, 6, 6, 6, 0, 0, 0, 6}, cb[8] = {4, 6, 5, 7, 5, 7, 7, 5},
                     ab[8] = {0, 0, 0, 0, 6, 8, 7, 5}, epb[8] = {1, 0, 0, 1, 0, 0, 1, 1}, spb[8] = {0, 1, 0, 0, 0, 0, 0, 0},
                     ib[8] = {3, 3, 2, 2, 2, 2, 4, 2}, ib2[8] = {0, 0, 0, 0, 3, 2, 0, 0};
    int part = (int)r.get(pb[mode]), rot = mode == 4 || mode == 5 ? (int)r.get(2) : 0, isel = mode == 4 ? (int)r.get(1) : 0;
    int n = ns[mode];
    int ep[6][4] = {};
    for (int c = 0; c < 3; c++)
        for (int e = 0; e < n * 2; e++) ep[e][c] = (int)r.get(cb[mode]);
    if (ab[mode])
        for (int e = 0; e < n * 2; e++) ep[e][3] = (int)r.get(ab[mode]);
    else
        for (int e = 0; e < n * 2; e++) ep[e][3] = 255;
    int cbits = cb[mode], abits = ab[mode];
    if (epb[mode]) {
        for (int e = 0; e < n * 2; e++) {
            int p = (int)r.get(1);
            for (int c = 0; c < 4; c++) ep[e][c] = ep[e][c] << 1 | p;
        }
        cbits++, abits = abits ? abits + 1 : 0;
    } else if (spb[mode]) {
        for (int s = 0; s < n; s++) {
            int p = (int)r.get(1);
            for (int e = s * 2; e < s * 2 + 2; e++)
                for (int c = 0; c < 4; c++) ep[e][c] = ep[e][c] << 1 | p;
        }
        cbits++, abits = abits ? abits + 1 : 0;
    }
    for (int e = 0; e < n * 2; e++) {
        for (int c = 0; c < 3; c++) ep[e][c] = (ep[e][c] << (8 - cbits)) | (ep[e][c] >> (2 * cbits - 8));
        if (abits) ep[e][3] = (ep[e][3] << (8 - abits)) | (ep[e][3] >> (2 * abits - 8));
    }
    auto subset = [&](int p) { return n == 1 ? 0 : n == 2 ? (part2[part] >> p) & 1 : part3[part][p]; };
    int idx[16], idx2[16] = {};
    int b1 = ib[mode], b2 = ib2[mode];
    for (int p = 0; p < 16; p++) {
        bool a = p == 0 || (n == 2 && p == anchor2[part]) || (n == 3 && (p == anchor3a[part] || p == anchor3b[part]));
        idx[p] = (int)r.get(a ? b1 - 1 : b1);
    }
    if (b2)
        for (int p = 0; p < 16; p++) idx2[p] = (int)r.get(p == 0 ? b2 - 1 : b2);
    for (int p = 0; p < 16; p++) {
        int s = subset(p);
        const int *e0 = ep[s * 2], *e1 = ep[s * 2 + 1];
        int px[4];
        if (b2) {
            int ci = isel ? idx2[p] : idx[p], ai = isel ? idx[p] : idx2[p], cbi = isel ? b2 : b1, abi = isel ? b1 : b2;
            for (int c = 0; c < 3; c++) px[c] = interp(e0[c], e1[c], ci, cbi);
            px[3] = interp(e0[3], e1[3], ai, abi);
        } else
            for (int c = 0; c < 4; c++) px[c] = interp(e0[c], e1[c], idx[p], b1);
        if (rot) std::swap(px[3], px[rot - 1]);
        for (int c = 0; c < 4; c++) out[p * 4 + c] = (uint8_t)px[c];
    }
}

}  // namespace bc7

bool decode_blocks(const TexFormat &f, const uint8_t *src, size_t n, uint32_t w, uint32_t h, std::vector<uint8_t> &rgba,
                   std::string &err) {
    size_t wb = (w + f.bw - 1) / f.bw, hb = (h + f.bh - 1) / f.bh;
    if (n < wb * hb * f.bpp) { err = "texture data cut short"; return false; }
    rgba.assign((size_t)w * h * 4, 255);
    if (f.bw == 1) {
        for (size_t i = 0; i < (size_t)w * h; i++) {
            const uint8_t *s = src + i * f.bpp;
            uint8_t *o = &rgba[i * 4];
            switch (f.kind) {
            case TexFormat::RGBA8: std::memcpy(o, s, 4); break;
            case TexFormat::BGRA8: o[0] = s[2], o[1] = s[1], o[2] = s[0], o[3] = s[3]; break;
            case TexFormat::R8: o[0] = o[1] = o[2] = s[0]; break;
            case TexFormat::RG8: o[0] = s[0], o[1] = s[1], o[2] = 0; break;
            case TexFormat::R16F: {  // (a height 0..1, shown grey)
                float v = half_to_float((uint16_t)(s[0] | s[1] << 8));
                o[0] = o[1] = o[2] = (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f);
                break;
            }
            case TexFormat::RGB10A2: {
                uint32_t v = (uint32_t)s[0] | s[1] << 8 | s[2] << 16 | (uint32_t)s[3] << 24;
                o[0] = (uint8_t)((v & 1023) >> 2), o[1] = (uint8_t)(((v >> 10) & 1023) >> 2), o[2] = (uint8_t)(((v >> 20) & 1023) >> 2), o[3] = (uint8_t)((v >> 30) * 85);
                break;
            }
            default: err = "format not decoded"; return false;
            }
        }
        return true;
    }
    if (f.kind == TexFormat::ASTC) { err = std::string(f.name) + " textures aren't decoded yet"; return false; }
    uint8_t blk[64];
    for (size_t by = 0; by < hb; by++)
        for (size_t bx = 0; bx < wb; bx++) {
            const uint8_t *s = src + (by * wb + bx) * f.bpp;
            switch (f.kind) {
            case TexFormat::BC1: bc1_block(s, blk, true); break;
            case TexFormat::BC2:
                bc1_block(s + 8, blk, false);
                for (int p = 0; p < 16; p++) blk[p * 4 + 3] = (uint8_t)(((s[p / 2] >> (4 * (p & 1))) & 15) * 17);
                break;
            case TexFormat::BC3: {
                bc1_block(s + 8, blk, false);
                uint8_t a[16];
                bc4_block(s, a, false);
                for (int p = 0; p < 16; p++) blk[p * 4 + 3] = a[p];
                break;
            }
            case TexFormat::BC4: {
                uint8_t a[16];
                bc4_block(s, a, f.sign);
                for (int p = 0; p < 16; p++) blk[p * 4] = blk[p * 4 + 1] = blk[p * 4 + 2] = a[p], blk[p * 4 + 3] = 255;
                break;
            }
            case TexFormat::BC5: {
                uint8_t r[16], gch[16];
                bc4_block(s, r, f.sign), bc4_block(s + 8, gch, f.sign);
                for (int p = 0; p < 16; p++) {  // (a normal map: z rebuilt)
                    float x = r[p] / 127.5f - 1, y = gch[p] / 127.5f - 1, z = std::sqrt(std::max(0.0f, 1 - x * x - y * y));
                    blk[p * 4] = r[p], blk[p * 4 + 1] = gch[p], blk[p * 4 + 2] = (uint8_t)std::lround((z * 0.5f + 0.5f) * 255), blk[p * 4 + 3] = 255;
                }
                break;
            }
            case TexFormat::BC7: bc7::block(s, blk); break;
            case TexFormat::BC6H: {  // (HDR: shown with a soft roll-off, x / (1 + x), as sRGB)
                float px[48];
                bc6h_decode_block(s, px, f.sign);
                for (int p = 0; p < 16; p++) {
                    for (int c = 0; c < 3; c++) {
                        float v = std::max(0.0f, px[p * 3 + c]);
                        blk[p * 4 + c] = (uint8_t)std::lround(std::pow(v / (1 + v), 1 / 2.2f) * 255);
                    }
                    blk[p * 4 + 3] = 255;
                }
                break;
            }
            default: err = "format not decoded"; return false;
            }
            for (int py = 0; py < 4; py++)
                for (int px = 0; px < 4; px++) {
                    size_t x = bx * 4 + px, y = by * 4 + py;
                    if (x < w && y < h) std::memcpy(&rgba[(y * w + x) * 4], &blk[(py * 4 + px) * 4], 4);
                }
        }
    return true;
}

bool Bntx::rgb_float(int t, int mip, int layer, std::vector<float> &out, uint32_t &w, uint32_t &h, std::string &err) const {
    Bytes lin;
    if (!mip_linear(t, mip, layer, lin, w, h, err)) return false;
    TexFormat f = tex_format(tex[t].format);
    out.assign((size_t)w * h * 3, 0.0f);
    if (f.kind == TexFormat::BC6H) {
        size_t wb = (w + 3) / 4, hb = (h + 3) / 4;
        for (size_t by = 0; by < hb; by++)
            for (size_t bx = 0; bx < wb; bx++) {
                float px[48];
                bc6h_decode_block(lin.data() + (by * wb + bx) * 16, px, f.sign);
                for (int p = 0; p < 16; p++) {
                    size_t x = bx * 4 + p % 4, y = by * 4 + p / 4;
                    if (x < w && y < h) std::memcpy(&out[(y * w + x) * 3], &px[p * 3], 12);
                }
            }
        return true;
    }
    std::vector<uint8_t> px;
    if (!decode_blocks(f, lin.data(), lin.size(), w, h, px, err)) return false;
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int c = 0; c < 3; c++) out[i * 3 + c] = px[i * 4 + c] / 255.0f;
    return true;
}

bool Bntx::rgba(int t, int mip, std::vector<uint8_t> &out, uint32_t &w, uint32_t &h, std::string &err) const {
    Bytes lin;
    if (!mip_linear(t, mip, 0, lin, w, h, err)) return false;
    return decode_blocks(tex_format(tex[t].format), lin.data(), lin.size(), w, h, out, err);
}

// ---- writing ----

static void put32(Bytes &b, size_t o, uint32_t v) { std::memcpy(&b[o], &v, 4); }
static void put64(Bytes &b, size_t o, uint64_t v) { std::memcpy(&b[o], &v, 8); }

// a half-size mip (box filter; sRGB averaged in linear light)
static std::vector<uint8_t> half(const std::vector<uint8_t> &src, uint32_t w, uint32_t h, bool srgb, uint32_t &nw, uint32_t &nh) {
    nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    std::vector<uint8_t> o((size_t)nw * nh * 4);
    static float to_lin[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; i++) { float c = i / 255.0f; to_lin[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
        init = true;
    }
    for (uint32_t y = 0; y < nh; y++)
        for (uint32_t x = 0; x < nw; x++)
            for (int c = 0; c < 4; c++) {
                float s = 0;
                int k = 0;
                for (uint32_t dy = 0; dy < 2; dy++)
                    for (uint32_t dx = 0; dx < 2; dx++) {
                        uint32_t sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
                        uint8_t v = src[((size_t)sy * w + sx) * 4 + c];
                        s += srgb && c < 3 ? to_lin[v] : v / 255.0f, k++;
                    }
                s /= (float)k;
                if (srgb && c < 3) s = s <= 0.0031308f ? s * 12.92f : 1.055f * std::pow(s, 1 / 2.4f) - 0.055f;
                o[((size_t)y * nw + x) * 4 + c] = (uint8_t)std::lround(std::clamp(s, 0.0f, 1.0f) * 255);
            }
    return o;
}

namespace {
// one subset of a block fitted as BC7 does: its pixels' colours as points on a line between two endpoints of cbits
// bits + a p-bit each, at 2^ibits steps. The error, the endpoints (q: the bits, p: the p-bits), each member's index
struct Bc7Fit { long err = -1; int q[2][4] = {}, p[2] = {0, 0}; int idx[16] = {}; };

int bc7_expand(int q, int p, int cbits) {  // (the endpoint's 8-bit value, as the decoder makes it)
    int v = q << 1 | p, n = cbits + 1;
    return n >= 8 ? v : (v << (8 - n)) | (v >> (2 * n - 8));
}

// (chans: which of the pixel's channels, nch of them; pbit: each endpoint has a p-bit, else cbits are all its bits)
Bc7Fit bc7_fit(const uint8_t px[64], const int *mem, int n, int cbits, int ibits, const int *chans = nullptr, int nch = 4, bool pbit = true) {
    static const int kAll[4] = {0, 1, 2, 3};
    if (!chans) chans = kAll;
    const uint8_t *w = ibits == 2 ? bc7::w2 : bc7::w4;
    int steps = 1 << ibits, qmax = (1 << cbits) - 1;
    auto P = [&](int i, int c) { return (int)px[mem[i] * 4 + chans[c]]; };
    auto expand = [&](int q, int pb) {
        if (pbit) return bc7_expand(q, pb, cbits);
        return cbits >= 8 ? q : (q << (8 - cbits)) | (q >> (2 * cbits - 8));
    };
    float mean[4] = {0, 0, 0, 0};
    for (int i = 0; i < n; i++) for (int c = 0; c < nch; c++) mean[c] += P(i, c) / (float)n;
    float cov[4][4] = {};
    for (int i = 0; i < n; i++)
        for (int a = 0; a < nch; a++)
            for (int b = 0; b < nch; b++) cov[a][b] += (P(i, a) - mean[a]) * (P(i, b) - mean[b]);
    // the main axis: power iteration, started from the covariance's widest column (splat weights add up to a
    // constant: (1, 1, 1, 1) is often across their spread, not along it)
    int wide = 0;
    for (int a = 1; a < nch; a++) if (cov[a][a] > cov[wide][wide]) wide = a;
    float axis[4] = {cov[0][wide], cov[1][wide], cov[2][wide], cov[3][wide]};
    if (cov[wide][wide] < 1e-6f) axis[0] = axis[1] = axis[2] = axis[3] = 0.5f;
    for (int it = 0; it < 12; it++) {
        float nx[4] = {0, 0, 0, 0}, l = 0;
        for (int a = 0; a < nch; a++) for (int b = 0; b < nch; b++) nx[a] += cov[a][b] * axis[b];
        for (int a = 0; a < nch; a++) l += nx[a] * nx[a];
        if (l < 1e-12f) break;
        l = std::sqrt(l);
        for (int a = 0; a < nch; a++) axis[a] = nx[a] / l;
    }
    float tmin = 1e9f, tmax = -1e9f;
    for (int i = 0; i < n; i++) {
        float t = 0;
        for (int c = 0; c < nch; c++) t += (P(i, c) - mean[c]) * axis[c];
        tmin = std::min(tmin, t), tmax = std::max(tmax, t);
    }
    float e[2][4];
    for (int c = 0; c < nch; c++) e[0][c] = std::clamp(mean[c] + tmin * axis[c], 0.0f, 255.0f), e[1][c] = std::clamp(mean[c] + tmax * axis[c], 0.0f, 255.0f);
    Bc7Fit best;
    for (int round = 0; round < 3; round++) {
        for (int p0 = 0; p0 < (pbit ? 2 : 1); p0++)
            for (int p1 = 0; p1 < (pbit ? 2 : 1); p1++) {
                Bc7Fit f;
                f.p[0] = p0, f.p[1] = p1;
                int v[2][4];
                for (int k = 0; k < 2; k++)
                    for (int c = 0; c < nch; c++) {  // (the nearest the bits can make)
                        int pk = f.p[k], q = pbit ? (int)std::lround((e[k][c] / 255.0f * ((2 << cbits) - 1) - pk) / 2) : (int)std::lround(e[k][c] / 255.0f * qmax), bq = 0, bd = 1 << 30;
                        for (int t = q - 1; t <= q + 1; t++) {
                            int tq = std::clamp(t, 0, qmax), d = std::abs(expand(tq, pk) - (int)std::lround(e[k][c]));
                            if (d < bd) bd = d, bq = tq;
                        }
                        f.q[k][c] = bq, v[k][c] = expand(bq, pk);
                    }
                int pal[16][4];
                for (int k = 0; k < steps; k++)
                    for (int c = 0; c < nch; c++) pal[k][c] = (v[0][c] * (64 - w[k]) + v[1][c] * w[k] + 32) >> 6;
                f.err = 0;
                for (int i = 0; i < n; i++) {
                    long bd = -1;
                    for (int k = 0; k < steps; k++) {
                        long d = 0;
                        for (int c = 0; c < nch; c++) { long x = P(i, c) - pal[k][c]; d += x * x; }
                        if (bd < 0 || d < bd) bd = d, f.idx[i] = k;
                    }
                    f.err += bd;
                }
                if (best.err < 0 || f.err < best.err) best = f;
            }
        if (best.err == 0) break;
        // the endpoints again by least squares for these indices: px = (1 - t) e0 + t e1
        float aa = 0, ab = 0, bb = 0, ax[4] = {0, 0, 0, 0}, bx[4] = {0, 0, 0, 0};
        for (int i = 0; i < n; i++) {
            float t = w[best.idx[i]] / 64.0f, s0 = 1 - t;
            aa += s0 * s0, ab += s0 * t, bb += t * t;
            for (int c = 0; c < nch; c++) ax[c] += s0 * P(i, c), bx[c] += t * P(i, c);
        }
        float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-6f) break;
        for (int c = 0; c < nch; c++) {
            e[0][c] = std::clamp((ax[c] * bb - bx[c] * ab) / det, 0.0f, 255.0f);
            e[1][c] = std::clamp((bx[c] * aa - ax[c] * ab) / det, 0.0f, 255.0f);
        }
    }
    return best;
}

struct Bc7Out {
    uint8_t *o;
    int pos = 0;
    void put(uint32_t v, int n) { for (int i = 0; i < n; i++, pos++) if (v >> i & 1) o[pos >> 3] |= (uint8_t)(1 << (pos & 7)); }
};
}  // namespace

void bc7_encode_block(const uint8_t px[64], uint8_t out[16]) {
    // mode 6: the whole block on one line (7-bit endpoints, 16 steps)
    int all[16];
    for (int i = 0; i < 16; i++) all[i] = i;
    Bc7Fit m6 = bc7_fit(px, all, 16, 7, 4);
    // mode 7: two lines, the block split by one of BC7's 64 partitions (5-bit endpoints, 4 steps) - where layers meet
    long best7 = -1;
    int bpart = 0;
    Bc7Fit b7[2];
    if (m6.err > 16 * 4 * 4)  // (worth it only where one line is off by more than about 2 a channel)
        for (int part = 0; part < 64; part++) {
            int mem[2][16], cnt[2] = {0, 0};
            for (int i = 0; i < 16; i++) { int sub = (bc7::part2[part] >> i) & 1; mem[sub][cnt[sub]++] = i; }
            Bc7Fit f0 = bc7_fit(px, mem[0], cnt[0], 5, 2), f1 = bc7_fit(px, mem[1], cnt[1], 5, 2);
            long e = f0.err + f1.err;
            if (best7 < 0 || e < best7) best7 = e, bpart = part, b7[0] = f0, b7[1] = f1;
        }
    // mode 5: one channel on a line of its own (rotated into the alpha's place: 8-bit ends), the other three on
    // another (7-bit), 4 steps each - where one layer comes and goes against the rest
    long best5 = -1;
    int brot = 0;
    Bc7Fit b5c, b5a;
    if (m6.err > 16 * 4 * 4)
        for (int rot = 0; rot < 4; rot++) {
            int sep = rot ? rot - 1 : 3, col[3], nc = 0;
            for (int c = 0; c < 4; c++) if (c != sep) col[nc++] = c;
            Bc7Fit fc = bc7_fit(px, all, 16, 7, 2, col, 3, false), fa = bc7_fit(px, all, 16, 8, 2, &sep, 1, false);
            if (best5 < 0 || fc.err + fa.err < best5) best5 = fc.err + fa.err, brot = rot, b5c = fc, b5a = fa;
        }
    std::memset(out, 0, 16);
    Bc7Out w{out};
    if (best5 >= 0 && best5 < m6.err && (best7 < 0 || best5 <= best7)) {
        // (stored: the colour channels in order with the separate one's place taken by alpha - the decoder swaps them back)
        int sep = brot ? brot - 1 : 3, cslot[3], nc = 0;
        for (int c = 0; c < 4; c++) if (c != sep) cslot[nc++] = c;
        int q3[2][3];  // (R, G, B as stored: channel sep's place holds the original alpha)
        for (int k = 0; k < 2; k++)
            for (int c = 0; c < 3; c++) {
                int orig = c == sep ? 3 : c;  // (stored channel c holds original channel orig)
                for (int j = 0; j < 3; j++) if (cslot[j] == orig) q3[k][c] = b5c.q[k][j];
            }
        if (b5c.idx[0] >= 2) { for (int c = 0; c < 3; c++) std::swap(q3[0][c], q3[1][c]); for (int &i : b5c.idx) i = 3 - i; }
        if (b5a.idx[0] >= 2) { std::swap(b5a.q[0][0], b5a.q[1][0]); for (int &i : b5a.idx) i = 3 - i; }
        w.put(1u << 5, 6);
        w.put((uint32_t)brot, 2);
        for (int c = 0; c < 3; c++) w.put((uint32_t)q3[0][c], 7), w.put((uint32_t)q3[1][c], 7);
        w.put((uint32_t)b5a.q[0][0], 8), w.put((uint32_t)b5a.q[1][0], 8);
        for (int i = 0; i < 16; i++) w.put((uint32_t)b5c.idx[i], i ? 2 : 1);
        for (int i = 0; i < 16; i++) w.put((uint32_t)b5a.idx[i], i ? 2 : 1);
        return;
    }
    if (best7 < 0 || m6.err <= best7) {
        if (m6.idx[0] >= 8) {  // (the anchor's index has its top bit implied 0: swap the ends)
            for (int c = 0; c < 4; c++) std::swap(m6.q[0][c], m6.q[1][c]);
            std::swap(m6.p[0], m6.p[1]);
            for (int &i : m6.idx) i = 15 - i;
        }
        w.put(1u << 6, 7);
        for (int c = 0; c < 4; c++) w.put((uint32_t)m6.q[0][c], 7), w.put((uint32_t)m6.q[1][c], 7);
        w.put((uint32_t)m6.p[0], 1), w.put((uint32_t)m6.p[1], 1);
        for (int i = 0; i < 16; i++) w.put((uint32_t)m6.idx[i], i ? 4 : 3);
        return;
    }
    // (each subset's anchor - pixel 0, and anchor2[part] - has its index's top bit implied 0)
    int idx[16], k[2] = {0, 0};
    for (int i = 0; i < 16; i++) { int sub = (bc7::part2[bpart] >> i) & 1; idx[i] = b7[sub].idx[k[sub]++]; }
    for (int sub = 0; sub < 2; sub++) {
        int anchor = sub ? bc7::anchor2[bpart] : 0;
        if (idx[anchor] < 2) continue;
        for (int c = 0; c < 4; c++) std::swap(b7[sub].q[0][c], b7[sub].q[1][c]);
        std::swap(b7[sub].p[0], b7[sub].p[1]);
        for (int i = 0; i < 16; i++) if (((bc7::part2[bpart] >> i) & 1) == sub) idx[i] = 3 - idx[i];
    }
    w.put(1u << 7, 8);
    w.put((uint32_t)bpart, 6);
    for (int c = 0; c < 4; c++)
        for (int sub = 0; sub < 2; sub++) w.put((uint32_t)b7[sub].q[0][c], 5), w.put((uint32_t)b7[sub].q[1][c], 5);
    for (int sub = 0; sub < 2; sub++) w.put((uint32_t)b7[sub].p[0], 1), w.put((uint32_t)b7[sub].p[1], 1);
    for (int i = 0; i < 16; i++) w.put((uint32_t)idx[i], i == 0 || i == bc7::anchor2[bpart] ? 1 : 2);
}

bool Bntx::replaced_layers(int t, uint32_t w, uint32_t h, const std::vector<Bytes> &layers, Bytes &out, std::string &err) const {
    if (t < 0 || t >= (int)tex.size() || tex.size() != 1) { err = "only single-texture BNTX files can be replaced"; return false; }
    const TexInfo &ti = tex[t];
    TexFormat f = tex_format(ti.format);
    if (f.bw != 4 || layers.empty() || !w || !h || w > 16384 || h > 16384) { err = "not a block-compressed texture / bad size"; return false; }
    size_t wb = (w + 3) / 4, hb = (h + 3) / 4, row = wb * f.bpp;
    uint32_t bh_log2 = 4;
    while (bh_log2 > 0 && (hb + 7) / 8 <= (1u << (bh_log2 - 1))) bh_log2--;
    size_t bh = (size_t)1 << bh_log2, width_gobs = (row + 63) / 64;
    size_t size = width_gobs * 512 * bh * ((hb + 8 * bh - 1) / (8 * bh));  // (a whole number of GOB blocks: layers stay aligned)
    size_t data_start = ti.mip_offsets.empty() ? brtd + 0x10 : (size_t)ti.mip_offsets[0];
    Bytes data(size * layers.size(), 0);
    for (size_t L = 0; L < layers.size(); L++) {
        if (layers[L].size() != row * hb) { err = "a layer isn't the texture's size"; return false; }
        for (size_t y = 0; y < hb; y++)
            for (size_t x = 0; x < row; x += 16) std::memcpy(&data[L * size + gob_offset(x, y, width_gobs, bh)], &layers[L][y * row + x], std::min<size_t>(16, row - x));
    }
    uint32_t rlt = u32at(file, 0x18);
    if (rlt > file.size() || rlt < brtd || std::memcmp(file.data() + rlt, "_RLT", 4)) { err = "unexpected BNTX layout"; return false; }
    Bytes rlt_block(file.begin() + rlt, file.end());
    out.assign(file.begin(), file.begin() + (long)data_start);
    out.insert(out.end(), data.begin(), data.end());
    while (out.size() % 8) out.push_back(0);
    size_t new_rlt = out.size();
    out.insert(out.end(), rlt_block.begin(), rlt_block.end());
    uint64_t brtd_size = new_rlt - brtd;
    put64(out, brtd + 8, brtd_size);
    put32(out, 0x18, (uint32_t)new_rlt);
    put32(out, 0x1c, (uint32_t)out.size());
    put32(out, new_rlt + 4, (uint32_t)new_rlt);
    uint32_t nsec = u32at(out, new_rlt + 8);
    for (uint32_t s = 0; s < nsec && s < 8; s++) {
        size_t so = new_rlt + 0x10 + s * 0x18;
        if (u32at(out, so + 8) == brtd) put32(out, so + 12, (uint32_t)brtd_size);
    }
    size_t a = ti.at;
    uint16_t m16 = 1;
    std::memcpy(&out[a + 0x16], &m16, 2);
    put32(out, a + 0x24, w), put32(out, a + 0x28, h);
    put32(out, a + 0x30, (uint32_t)layers.size());
    put32(out, a + 0x34, (u32at(out, a + 0x34) & ~7u) | bh_log2);
    put32(out, a + 0x50, (uint32_t)data.size());
    put32(out, a + 0x54, 512);
    size_t mp = (size_t)u64at(out, a + 0x70);
    for (uint32_t m = 0; m < ti.mips; m++) put64(out, mp + 8 * m, data_start);
    return true;
}

void rgba_fit(std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h, uint32_t max_side, bool srgb) {
    while (max_side && std::max(w, h) > max_side && w > 1 && h > 1) {
        uint32_t nw, nh;
        rgba = half(rgba, w, h, srgb, nw, nh);
        w = nw, h = nh;
    }
}

// an RGBA image as BC7 blocks, rows of blocks (edge pixels repeated into a last partial block), on all cores
static Bytes bc7_blocks(const std::vector<uint8_t> &img, uint32_t w, uint32_t h) {
    uint32_t bw = (w + 3) / 4, bhh = (h + 3) / 4;
    Bytes out((size_t)bw * bhh * 16);
    auto rows = [&](uint32_t y0, uint32_t y1) {
        uint8_t px[64];
        for (uint32_t by = y0; by < y1; by++)
            for (uint32_t bx = 0; bx < bw; bx++) {
                for (int i = 0; i < 16; i++) {
                    uint32_t x = std::min(w - 1, bx * 4 + (uint32_t)(i & 3)), y = std::min(h - 1, by * 4 + (uint32_t)(i >> 2));
                    std::memcpy(px + 4 * i, &img[((size_t)y * w + x) * 4], 4);
                }
                bc7_encode_block(px, &out[((size_t)by * bw + bx) * 16]);
            }
    };
    unsigned nt = std::max(1u, std::min(std::thread::hardware_concurrency(), bhh / 4));
    if (nt <= 1) { rows(0, bhh); return out; }
    std::vector<std::thread> th;
    for (unsigned k = 0; k < nt; k++) th.emplace_back(rows, bhh * k / nt, bhh * (k + 1) / nt);
    for (auto &x : th) x.join();
    return out;
}

bool Bntx::replaced(int t, const uint8_t *rgba_in, uint32_t w, uint32_t h, Bytes &out, std::string &err, bool bc7) const {
    if (t < 0 || t >= (int)tex.size()) { err = "no such texture"; return false; }
    if (tex.size() != 1) { err = "only single-texture BNTX files can be replaced"; return false; }
    const TexInfo &ti = tex[t];
    if (ti.layers != 1 || ti.depth != 1) { err = "array / 3D textures can't be replaced"; return false; }
    if (!w || !h || w > 8192 || h > 8192) { err = "image size out of range"; return false; }
    bool srgb = tex_format(ti.format).srgb;
    uint32_t mips = 1;
    while (mips < ti.mips && (w >> mips) >= 1 && (h >> mips) >= 1 && (std::max(w, h) >> mips) > 0) mips++;
    mips = std::min(mips, ti.mips);
    // block height for the top mip: as the original layout would pick (height in GOB rows, at most 16)
    uint32_t bh_log2 = 4, rows0 = bc7 ? (h + 3) / 4 : h;  // (BC7: rows of blocks)
    while (bh_log2 > 0 && (rows0 + 7) / 8 <= (1u << (bh_log2 - 1))) bh_log2--;
    size_t bh0 = (size_t)1 << bh_log2;
    // the data: each mip swizzled, aligned to 512
    Bytes data;
    std::vector<uint64_t> offs;
    std::vector<uint8_t> level(rgba_in, rgba_in + (size_t)w * h * 4);
    uint32_t lw = w, lh = h;
    size_t data_start = ti.mip_offsets.empty() ? brtd + 0x10 : (size_t)ti.mip_offsets[0];
    for (uint32_t m = 0; m < mips; m++) {
        while (data.size() % 512) data.push_back(0);
        offs.push_back(data_start + data.size());
        Bytes blocks;
        const uint8_t *src = level.data();
        size_t row = (size_t)lw * 4, nrows = lh;
        if (bc7) blocks = bc7_blocks(level, lw, lh), src = blocks.data(), row = (size_t)((lw + 3) / 4) * 16, nrows = (lh + 3) / 4;
        size_t width_gobs = (row + 63) / 64;
        size_t bh = mip_block_height(nrows, bh0);
        size_t size = width_gobs * 512 * bh * ((nrows + 8 * bh - 1) / (8 * bh));
        size_t at = data.size();
        data.resize(at + size, 0);
        for (size_t y = 0; y < nrows; y++)
            for (size_t x = 0; x < row; x += 16) std::memcpy(&data[at + gob_offset(x, y, width_gobs, bh)], &src[y * row + x], std::min<size_t>(16, row - x));
        if (m + 1 < mips) {
            uint32_t nw, nh;
            level = half(level, lw, lh, srgb, nw, nh);
            lw = nw, lh = nh;
        }
    }
    // the file: everything before the data as it was, the new data block, the relocation table moved after it
    uint32_t rlt = u32at(file, 0x18);
    if (rlt > file.size() || rlt < brtd || std::memcmp(file.data() + rlt, "_RLT", 4)) { err = "unexpected BNTX layout"; return false; }
    Bytes rlt_block(file.begin() + rlt, file.end());
    out.assign(file.begin(), file.begin() + (long)data_start);
    out.insert(out.end(), data.begin(), data.end());
    while (out.size() % 8) out.push_back(0);
    size_t new_rlt = out.size();
    out.insert(out.end(), rlt_block.begin(), rlt_block.end());
    uint64_t brtd_size = new_rlt - brtd;
    put64(out, brtd + 8, brtd_size);
    put32(out, 0x18, (uint32_t)new_rlt);
    put32(out, 0x1c, (uint32_t)out.size());
    put32(out, new_rlt + 4, (uint32_t)new_rlt);
    uint32_t nsec = u32at(out, new_rlt + 8);
    for (uint32_t s = 0; s < nsec && s < 8; s++) {  // (the section holding the data block gets its new size)
        size_t so = new_rlt + 0x10 + s * 0x18;
        if (u32at(out, so + 8) == brtd) put32(out, so + 12, (uint32_t)brtd_size);
    }
    // the texture info
    size_t a = ti.at;
    uint16_t m16 = (uint16_t)mips;
    std::memcpy(&out[a + 0x16], &m16, 2);
    put32(out, a + 0x1c, bc7 ? (srgb ? 0x2006 : 0x2001) : (srgb ? 0x0b06 : 0x0b01));
    put32(out, a + 0x24, w), put32(out, a + 0x28, h);
    put32(out, a + 0x34, (u32at(out, a + 0x34) & ~7u) | bh_log2);
    put32(out, a + 0x50, (uint32_t)data.size());
    put32(out, a + 0x54, 512);
    size_t mp = (size_t)u64at(out, a + 0x70);
    for (uint32_t m = 0; m < ti.mips; m++) put64(out, mp + 8 * m, offs[std::min(m, mips - 1)]);
    return true;
}

// ---- PNG ----

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

bool png_read(const Bytes &f, std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h, std::string &err) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    if (f.size() < 33 || std::memcmp(f.data(), sig, 8)) { err = "not a PNG file"; return false; }
    int depth = 0, ctype = 0, interlace = 0;
    Bytes idat, plte, trns;
    for (size_t at = 8; at + 12 <= f.size();) {
        uint32_t len = be32(&f[at]);
        if (at + 12 + len > f.size()) break;
        const uint8_t *d = &f[at + 8];
        std::string type((const char *)&f[at + 4], 4);
        if (type == "IHDR") w = be32(d), h = be32(d + 4), depth = d[8], ctype = d[9], interlace = d[12];
        else if (type == "PLTE") plte.assign(d, d + len);
        else if (type == "tRNS") trns.assign(d, d + len);
        else if (type == "IDAT") idat.insert(idat.end(), d, d + len);
        else if (type == "IEND") break;
        at += 12 + len;
    }
    if (depth != 8) { err = "only 8-bit PNG images are read (save it as 8 bits per channel)"; return false; }
    if (interlace) { err = "interlaced PNG images aren't read (save it without interlacing)"; return false; }
    int ch = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!ch || !w || !h || w > 16384 || h > 16384) { err = "unsupported PNG"; return false; }
    size_t stride = (size_t)w * ch, raw_n = (stride + 1) * h;
    Bytes raw(raw_n);
    mz_ulong n = (mz_ulong)raw_n;
    if (mz_uncompress(raw.data(), &n, idat.data(), (mz_ulong)idat.size()) != MZ_OK || n != raw_n) { err = "PNG data is damaged"; return false; }
    Bytes img(stride * h), prev(stride, 0);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = &raw[y * (stride + 1)];
        uint8_t ft = s[0], *o = &img[y * stride];
        s++;
        for (size_t x = 0; x < stride; x++) {
            int a = x >= (size_t)ch ? o[x - ch] : 0, b = prev[x], c = x >= (size_t)ch ? prev[x - ch] : 0, v = s[x];
            switch (ft) {
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4: {
                int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                break;
            }
            default: break;
            }
            o[x] = (uint8_t)v;
        }
        std::memcpy(prev.data(), o, stride);
    }
    rgba.resize((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        const uint8_t *p = &img[i * ch];
        uint8_t *o = &rgba[i * 4];
        switch (ctype) {
        case 0: o[0] = o[1] = o[2] = p[0], o[3] = 255; break;
        case 4: o[0] = o[1] = o[2] = p[0], o[3] = p[1]; break;
        case 2: o[0] = p[0], o[1] = p[1], o[2] = p[2], o[3] = 255; break;
        case 6: std::memcpy(o, p, 4); break;
        case 3:
            if ((size_t)p[0] * 3 + 2 < plte.size()) o[0] = plte[p[0] * 3], o[1] = plte[p[0] * 3 + 1], o[2] = plte[p[0] * 3 + 2];
            else o[0] = o[1] = o[2] = 0;
            o[3] = p[0] < trns.size() ? trns[p[0]] : 255;
            break;
        }
    }
    return true;
}

bool png_write(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h) {
    size_t n = 0;
    void *png = tdefl_write_image_to_png_file_in_memory(rgba, (int)w, (int)h, 4, &n);
    if (!png) return false;
    bool ok = write_file(path, (const uint8_t *)png, n);
    mz_free(png);
    return ok;
}

Bytes png_encode(const uint8_t *rgba, uint32_t w, uint32_t h) {
    size_t n = 0;
    void *png = tdefl_write_image_to_png_file_in_memory(rgba, (int)w, (int)h, 4, &n);
    if (!png) return {};
    Bytes out((const uint8_t *)png, (const uint8_t *)png + n);
    mz_free(png);
    return out;
}

uint64_t tex_pack_key(const uint8_t *p, size_t n) {  // (the recomps' textures.c hash_full, | 1)
    uint64_t h0 = 0x9E3779B97F4A7C15ull ^ (uint64_t)n, h1 = 0xC2B2AE3D27D4EB4Full, h2 = 0x165667B19E3779F9ull, h3 = 0x27D4EB2F165667C5ull;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t v[4];
        std::memcpy(v, p + i, 32);
        h0 = (h0 ^ v[0]) * 0x100000001B3ull; h0 ^= h0 >> 29;
        h1 = (h1 ^ v[1]) * 0x100000001B3ull; h1 ^= h1 >> 29;
        h2 = (h2 ^ v[2]) * 0x100000001B3ull; h2 ^= h2 >> 29;
        h3 = (h3 ^ v[3]) * 0x100000001B3ull; h3 ^= h3 >> 29;
    }
    uint64_t h = h0 ^ (h1 * 0x9E3779B97F4A7C15ull) ^ (h2 * 0xC2B2AE3D27D4EB4Full) ^ (h3 * 0x165667B19E3779F9ull);
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return (h ^ (h >> 31)) | 1;
}

const char *tex_pack_kind(const TexInfo &ti, const TexFormat &f) {
    // (by the format alone: a name like "_windmask" on a 4-channel BC7 would have lost channels as a one-channel mask)
    (void)ti;
    if (f.kind == TexFormat::BC6H || f.kind == TexFormat::R16F) return "hdr";
    if (f.kind == TexFormat::BC5) return "normal";
    if (f.kind == TexFormat::BC4 || f.kind == TexFormat::R8) return "mask";
    return f.srgb ? "color" : "data";
}

}  // namespace ls
