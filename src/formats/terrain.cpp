#include "terrain.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../fb/flatbuf.h"
#include "material.h"

namespace ls {

static bool read_path(Game &g, const std::string &p, Bytes &out, std::string &err) {
    int i = g.find(fnv1a64(p));
    if (i < 0) { err = "no " + p; return false; }
    return g.read(g.files()[i], out, err);
}

float TerrainChunk::height(uint32_t x, uint32_t z) const {
    float v;
    std::memcpy(&v, hf.data() + hv + 4ull * (std::min(z, nz - 1) * nx + std::min(x, nx - 1)), 4);
    return v * cy;
}

void TerrainChunk::set_height(uint32_t x, uint32_t z, float m) {
    float v = std::clamp(m / cy, 0.0f, 1.0f);  // (the heights are 0..1 of the scale)
    std::memcpy(hf.data() + hv + 4ull * (z * nx + x), &v, 4);
    uint16_t hh = float_to_half(v);
    std::memcpy(&lh[2ull * (z * nx + x)], &hh, 2);
    dirty = true;
}

bool TerrainEdit::load(Game &g, const std::string &area, std::string &err, bool look_only) {
    *this = TerrainEdit();
    area_ = area;
    std::string tdir = "bin/field/terrain/" + area + "/";
    Bytes tt;
    if (!read_path(g, tdir + area + "_terrain_table.bin", tt, err)) return false;
    fb::Vec rows = fb::Table::root(fb::Buf{tt.data(), tt.size()}).vec(4);
    for (uint32_t ri = 0; ri < rows.count; ri++) {
        fb::Vec cs = rows.table(ri).vec(0);
        for (uint32_t ci = 0; ci < cs.count; ci++) {
            TerrainChunk c;
            c.base = std::string(cs.string(ci));
            Bytes hm, nm;
            uint32_t w, h;
            if (c.base.empty() || !read_path(g, c.base + ".trhf", c.hf, err)) continue;
            if (!look_only && (!read_path(g, c.base + "_heightmap.bntx", hm, err) || !read_path(g, c.base + "_normalmap.bntx", nm, err) ||
                               !c.hmap.parse(hm, err) || !c.nmap.parse(nm, err) || !c.hmap.mip_linear(0, 0, 0, c.lh, w, h, err) ||
                               !c.nmap.mip_linear(0, 0, 0, c.ln, w, h, err)))
                continue;
            fb::Table r = fb::Table::root(fb::Buf{c.hf.data(), c.hf.size()});
            fb::Table cell = r.table(1);
            c.cx = cell.scalar<float>(0, 1), c.cy = cell.scalar<float>(1, 1), c.cz = cell.scalar<float>(2, 1);
            c.nx = r.scalar<uint32_t>(3), c.nz = r.scalar<uint32_t>(4);
            fb::Vec hv = r.vec(5);
            c.hv = hv.pos;
            // (the textures must be the heightfield's grid: one texel a sample)
            if (c.nx < 2 || hv.count < c.nx * c.nz || (!look_only && (c.hmap.tex[0].width != c.nx || c.hmap.tex[0].height != c.nz ||
                c.nmap.tex[0].width != c.nx || c.nmap.tex[0].height != c.nz))) { err = c.base + ": its maps aren't its heightfield's size"; continue; }
            c.ox = ci * (c.nx - 1) * c.cx, c.oz = ri * (c.nz - 1) * c.cz;
            // its splat map (painting): both layers' blocks and their pixels
            Bytes sb;
            std::string e2;
            if (read_path(g, c.base + "_splat_alpha.bntx", sb, e2) && c.splat.parse(sb, e2) && !c.splat.tex.empty() &&
                tex_format(c.splat.tex[0].format).kind == TexFormat::BC7 && c.splat.tex[0].layers >= 2) {
                uint32_t w2, h2;
                bool ok = true;
                for (int L = 0; L < 2 && ok; L++)
                    ok = c.splat.mip_linear(0, 0, L, c.sl[L], w2, h2, e2) && decode_blocks(tex_format(c.splat.tex[0].format), c.sl[L].data(), c.sl[L].size(), w2, h2, c.sp[L], e2);
                if (ok && w2 % 4 == 0 && h2 % 4 == 0) c.sw = w2, c.sh = h2;
            }
            if (layers_.empty()) {  // (the ground layers: the first chunk's material's)
                Bytes mb;
                std::vector<Material> ms;
                if (read_path(g, c.base + ".trmtr", mb, e2) && parse_materials(mb, c.base + ".trmtr", ms, e2))
                    for (const Material &m : ms)
                        for (int i = 0; i < 8; i++) {
                            auto it = m.textures.find("SplatColor" + std::to_string(i));
                            if (it == m.textures.end()) break;
                            std::string nm = it->second.substr(it->second.rfind('/') + 1);
                            if (nm.size() > 9 && nm.compare(nm.size() - 9, 9, "_alb.bntx") == 0) nm.resize(nm.size() - 9);
                            layers_.push_back(nm);
                        }
            }
            chunks_.push_back(std::move(c));
        }
    }
    if (chunks_.empty() && err.empty()) err = "no terrain chunks";
    return !chunks_.empty();
}

float TerrainEdit::height_at(float x, float z) const {
    for (const TerrainChunk &c : chunks_) {
        float fx = (x - c.ox) / c.cx, fz = (z - c.oz) / c.cz;
        if (fx < 0 || fz < 0 || fx > c.nx - 1 || fz > c.nz - 1) continue;
        uint32_t ix = (uint32_t)fx, iz = (uint32_t)fz;
        float tx = fx - ix, tz = fz - iz;
        float a = c.height(ix, iz), b = c.height(ix + 1, iz), d = c.height(ix, iz + 1), e = c.height(ix + 1, iz + 1);
        return (a * (1 - tx) + b * tx) * (1 - tz) + (d * (1 - tx) + e * tx) * tz;
    }
    return NAN;
}

std::vector<TerrainEdit::Changed> TerrainEdit::brush(float x, float z, float radius, float strength, Mode mode, float level) {
    std::vector<Changed> out;
    for (size_t k = 0; k < chunks_.size(); k++) {
        TerrainChunk &c = chunks_[k];
        int x0 = (int)std::floor((x - radius - c.ox) / c.cx), x1 = (int)std::ceil((x + radius - c.ox) / c.cx);
        int z0 = (int)std::floor((z - radius - c.oz) / c.cz), z1 = (int)std::ceil((z + radius - c.oz) / c.cz);
        x0 = std::max(x0, 0), z0 = std::max(z0, 0), x1 = std::min(x1, (int)c.nx - 1), z1 = std::min(z1, (int)c.nz - 1);
        if (x0 > x1 || z0 > z1) continue;
        std::vector<float> before;  // (smooth: from the heights as they were)
        if (mode == Smooth)
            for (int zz = z0 - 1; zz <= z1 + 1; zz++)
                for (int xx = x0 - 1; xx <= x1 + 1; xx++) before.push_back(c.height((uint32_t)std::clamp(xx, 0, (int)c.nx - 1), (uint32_t)std::clamp(zz, 0, (int)c.nz - 1)));
        int bw = x1 - x0 + 3;
        auto B = [&](int xx, int zz) { return before[(size_t)((zz - z0 + 1) * bw + (xx - x0 + 1))]; };
        bool any = false;
        for (int zz = z0; zz <= z1; zz++)
            for (int xx = x0; xx <= x1; xx++) {
                float wx = c.ox + xx * c.cx, wz = c.oz + zz * c.cz, d = std::sqrt((wx - x) * (wx - x) + (wz - z) * (wz - z));
                if (d >= radius) continue;
                float f = 0.5f + 0.5f * std::cos(3.14159265f * d / radius);  // (a smooth fall-off)
                float h = c.height((uint32_t)xx, (uint32_t)zz), nh = h;
                switch (mode) {
                case Raise: nh = h + strength * f; break;
                case Lower: nh = h - strength * f; break;
                case Flatten: nh = h + (level - h) * std::min(1.0f, strength * f); break;
                case Smooth: {
                    float avg = (B(xx - 1, zz) + B(xx + 1, zz) + B(xx, zz - 1) + B(xx, zz + 1) + B(xx, zz)) / 5;
                    nh = h + (avg - h) * std::min(1.0f, strength * f);
                    break;
                }
                }
                c.set_height((uint32_t)xx, (uint32_t)zz, nh);
                any = true;
            }
        if (!any) continue;
        // the normals around it again: central differences of the heights (as the game's own map has them)
        int nx0 = std::max(x0 - 1, 0), nz0 = std::max(z0 - 1, 0), nx1 = std::min(x1 + 1, (int)c.nx - 1), nz1 = std::min(z1 + 1, (int)c.nz - 1);
        for (int zz = nz0; zz <= nz1; zz++)
            for (int xx = nx0; xx <= nx1; xx++) {
                uint32_t xl = (uint32_t)std::max(xx - 1, 0), xr = (uint32_t)std::min(xx + 1, (int)c.nx - 1);
                uint32_t zl = (uint32_t)std::max(zz - 1, 0), zr = (uint32_t)std::min(zz + 1, (int)c.nz - 1);
                float dx = (c.height(xr, (uint32_t)zz) - c.height(xl, (uint32_t)zz)) / ((xr - xl) * c.cx);
                float dz = (c.height((uint32_t)xx, zr) - c.height((uint32_t)xx, zl)) / ((zr - zl) * c.cz);
                float l = std::sqrt(dx * dx + 1 + dz * dz), n[3] = {-dx / l, 1 / l, -dz / l};
                uint32_t v = 3u << 30;
                for (int k2 = 0; k2 < 3; k2++) v |= (uint32_t)std::lround((n[k2] * 0.5f + 0.5f) * 1023) << (10 * k2);
                std::memcpy(&c.ln[4ull * ((uint32_t)zz * c.nx + (uint32_t)xx)], &v, 4);
            }
        out.push_back(Changed{(int)k, (uint32_t)nx0, (uint32_t)nz0, (uint32_t)nx1, (uint32_t)nz1});
    }
    return out;
}

std::vector<TerrainEdit::Painted> TerrainEdit::paint(float x, float z, float radius, float strength, int layer) {
    std::vector<Painted> out;
    int nl = std::max(1, (int)layers_.size());
    if (layer < 0 || layer >= std::min(nl, 8)) return out;
    for (size_t k = 0; k < chunks_.size(); k++) {
        TerrainChunk &c = chunks_[k];
        if (!c.sw) continue;
        float W = (c.nx - 1) * c.cx, D = (c.nz - 1) * c.cz;
        // (texel centres: column = u * width, row = v * height - as the heights run)
        auto tx = [&](float wx) { return (wx - c.ox) / W * c.sw - 0.5f; };
        auto ty = [&](float wz) { return (wz - c.oz) / D * c.sh - 0.5f; };
        int x0 = (int)std::floor(tx(x - radius)), x1 = (int)std::ceil(tx(x + radius));
        int y0 = (int)std::floor(ty(z - radius)), y1 = (int)std::ceil(ty(z + radius));
        x0 = std::max(x0, 0), y0 = std::max(y0, 0), x1 = std::min(x1, (int)c.sw - 1), y1 = std::min(y1, (int)c.sh - 1);
        if (x0 > x1 || y0 > y1) continue;
        bool any = false;
        for (int yy = y0; yy <= y1; yy++)
            for (int xx = x0; xx <= x1; xx++) {
                float wx = c.ox + (xx + 0.5f) / c.sw * W, wz = c.oz + (yy + 0.5f) / c.sh * D;
                float d = std::sqrt((wx - x) * (wx - x) + (wz - z) * (wz - z));
                if (d >= radius) continue;
                float a = std::min(1.0f, strength * (0.5f + 0.5f * std::cos(3.14159265f * d / radius)));
                uint8_t *p[8];
                for (int ch = 0; ch < 8; ch++) p[ch] = &c.sp[ch / 4][((size_t)yy * c.sw + xx) * 4 + ch % 4];
                float w[8], others = 0;
                for (int ch = 0; ch < nl; ch++) w[ch] = *p[ch], others += ch == layer ? 0 : w[ch];
                float nw = w[layer] + (255 - w[layer]) * a, scale = others > 0 ? (255 - nw) / others : 0;
                int sum = 0, put[8];
                for (int ch = 0; ch < nl; ch++) put[ch] = ch == layer ? 0 : (int)std::lround(w[ch] * scale), sum += put[ch];
                put[layer] = std::clamp(255 - sum, 0, 255);  // (the rest: the sum stays 255)
                for (int ch = 0; ch < nl; ch++) *p[ch] = (uint8_t)put[ch];
                any = true;
            }
        if (!any) continue;
        // the blocks it touched, encoded again (both layers: the others' weights moved too)
        uint32_t bx0 = (uint32_t)x0 / 4, by0 = (uint32_t)y0 / 4, bx1 = (uint32_t)x1 / 4, by1 = (uint32_t)y1 / 4, bw = c.sw / 4;
        for (int L = 0; L < 2; L++)
            for (uint32_t by = by0; by <= by1; by++)
                for (uint32_t bx = bx0; bx <= bx1; bx++) {
                    uint8_t blk[64];
                    for (int r = 0; r < 4; r++) std::memcpy(blk + r * 16, &c.sp[L][((size_t)(by * 4 + r) * c.sw + bx * 4) * 4], 16);
                    bc7_encode_block(blk, &c.sl[L][((size_t)by * bw + bx) * 16]);
                }
        c.splat_dirty = true;
        out.push_back(Painted{(int)k, bx0, by0, bx1, by1});
    }
    return out;
}

int TerrainEdit::layer_at(float x, float z) const {
    for (const TerrainChunk &c : chunks_) {
        if (!c.sw) continue;
        float u = (x - c.ox) / ((c.nx - 1) * c.cx), v = (z - c.oz) / ((c.nz - 1) * c.cz);
        if (u < 0 || v < 0 || u >= 1 || v >= 1) continue;
        size_t i = (size_t)(v * c.sh) * c.sw + (size_t)(u * c.sw);
        int best = -1, bw = -1, nl = std::max(1, (int)layers_.size());
        for (int ch = 0; ch < std::min(nl, 8); ch++) if (c.sp[ch / 4][i * 4 + ch % 4] > bw) bw = c.sp[ch / 4][i * 4 + ch % 4], best = ch;
        return best;
    }
    return -1;
}

bool TerrainEdit::dirty() const {
    for (const TerrainChunk &c : chunks_) if (c.dirty || c.splat_dirty) return true;
    return false;
}

bool TerrainEdit::save(Game &g, std::string &err) {
    for (TerrainChunk &c : chunks_) {
        if (c.splat_dirty) {  // (its splat map: both layers back into the file)
            if (!c.splat.mip_store(0, 0, 0, c.sl[0], err) || !c.splat.mip_store(0, 0, 1, c.sl[1], err)) return false;
            int i = g.find(fnv1a64(c.base + "_splat_alpha.bntx"));
            if (i < 0 || !g.write_mod(g.files()[i], c.splat.file, err)) { if (err.empty()) err = "no " + c.base + "_splat_alpha.bntx"; return false; }
            c.splat_dirty = false;
        }
        if (!c.dirty) continue;
        if (!c.hmap.mip_store(0, 0, 0, c.lh, err) || !c.nmap.mip_store(0, 0, 0, c.ln, err)) return false;
        for (auto [path, bytes] : {std::make_pair(c.base + ".trhf", &c.hf), std::make_pair(c.base + "_heightmap.bntx", &c.hmap.file),
                                   std::make_pair(c.base + "_normalmap.bntx", &c.nmap.file)}) {
            int i = g.find(fnv1a64(path));
            if (i < 0 || !g.write_mod(g.files()[i], *bytes, err)) { if (err.empty()) err = "no " + path; return false; }
        }
        c.dirty = false;
    }
    return true;
}

TerrainEdit &terrain_edit() {
    static TerrainEdit t;
    return t;
}

}  // namespace ls
