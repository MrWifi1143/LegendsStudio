#include "terrain.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../fb/flatbuf.h"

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

bool TerrainEdit::load(Game &g, const std::string &area, std::string &err) {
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
            if (c.base.empty() || !read_path(g, c.base + ".trhf", c.hf, err) || !read_path(g, c.base + "_heightmap.bntx", hm, err) ||
                !read_path(g, c.base + "_normalmap.bntx", nm, err) || !c.hmap.parse(hm, err) || !c.nmap.parse(nm, err) ||
                !c.hmap.mip_linear(0, 0, 0, c.lh, w, h, err) || !c.nmap.mip_linear(0, 0, 0, c.ln, w, h, err))
                continue;
            fb::Table r = fb::Table::root(fb::Buf{c.hf.data(), c.hf.size()});
            fb::Table cell = r.table(1);
            c.cx = cell.scalar<float>(0, 1), c.cy = cell.scalar<float>(1, 1), c.cz = cell.scalar<float>(2, 1);
            c.nx = r.scalar<uint32_t>(3), c.nz = r.scalar<uint32_t>(4);
            fb::Vec hv = r.vec(5);
            c.hv = hv.pos;
            // (the textures must be the heightfield's grid: one texel a sample)
            if (c.nx < 2 || hv.count < c.nx * c.nz || c.hmap.tex[0].width != c.nx || c.hmap.tex[0].height != c.nz ||
                c.nmap.tex[0].width != c.nx || c.nmap.tex[0].height != c.nz) { err = c.base + ": its maps aren't its heightfield's size"; continue; }
            c.ox = ci * (c.nx - 1) * c.cx, c.oz = ri * (c.nz - 1) * c.cz;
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

bool TerrainEdit::dirty() const {
    for (const TerrainChunk &c : chunks_) if (c.dirty) return true;
    return false;
}

bool TerrainEdit::save(Game &g, std::string &err) {
    for (TerrainChunk &c : chunks_) {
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
