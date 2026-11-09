#include "texpack.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>

#include "texture.h"

namespace ls {

bool texpack_export(Game &g, const std::string &out, long max, const std::string &part, TexExportStats &st,
                    const std::function<void(long)> &progress, std::string &err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::path(out) / "textures", ec);
    FILE *man = std::fopen((fs::path(out) / "manifest.tsv").string().c_str(), "w");
    if (!man) { err = "can't write " + out + "/manifest.tsv"; return false; }
    std::fprintf(man, "# key\tkind\twidth\theight\tformat\tsrgb\tmips\tlayers\tname\tsource\n");
    std::set<uint64_t> done;
    for (int fi : g.read_order()) {
        if (max && st.exported >= max) break;
        const FileRef &f = g.files()[fi];
        Bytes b;
        std::string e2;
        if (!g.read(f, b, e2) || b.size() < 0x40 || std::memcmp(b.data(), "BNTX", 4)) continue;
        Bntx t;
        if (!t.parse(b, e2)) { st.failed++; continue; }
        st.files++;
        char src[40];
        std::snprintf(src, sizeof src, "#%016llx", (unsigned long long)f.hash);
        const std::string source = f.path.empty() ? src : f.path;
        for (size_t k = 0; k < t.tex.size(); k++) {
            const TexInfo &ti = t.tex[k];
            if (!part.empty() && ti.name.find(part) == std::string::npos) continue;
            TexFormat tf = tex_format(ti.format);
            const char *kind = tex_pack_kind(ti, tf);
            std::string why;
            if (!std::strcmp(kind, "hdr")) why = "skip-hdr";
            else if (ti.depth > 1) why = "skip-3d";
            else if (ti.layers > 1) why = "skip-layers";
            Bytes lin;
            uint32_t w = 0, h = 0;
            uint64_t key = 0;
            if (why.empty() && !t.mip_linear((int)k, 0, 0, lin, w, h, e2)) why = "skip-format";
            if (why.empty()) key = tex_pack_key(lin.data(), lin.size());
            if (why.empty() && done.count(key)) { st.dupes++; continue; }
            std::vector<uint8_t> px;
            if (why.empty() && !t.rgba((int)k, 0, px, w, h, e2)) why = "skip-format";
            char hex[24];
            std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)key);
            if (why.empty()) {
                if (!png_write((fs::path(out) / "textures" / (std::string(hex) + ".png")).string(), px.data(), w, h)) {
                    std::fclose(man);
                    err = "can't write into " + out + "/textures";
                    return false;
                }
                done.insert(key);
                st.exported++;
                st.kinds[kind]++;
                if (progress && st.exported % 500 == 0) progress(st.exported);
            } else {
                st.skipped++;
            }
            std::fprintf(man, "%s\t%s\t%u\t%u\t%s\t%d\t%u\t%u\t%s\t%s#%zu\n", why.empty() ? hex : "-", why.empty() ? kind : why.c_str(),
                         ti.width, ti.height, tf.name, tf.srgb ? 1 : 0, ti.mips, ti.layers, ti.name.c_str(), source.c_str(), k);
        }
    }
    std::fclose(man);
    return true;
}

void bc4_encode_block(const uint8_t v[16], uint8_t out[8]) {
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; i++) lo = std::min(lo, (int)v[i]), hi = std::max(hi, (int)v[i]);
    out[0] = (uint8_t)hi, out[1] = (uint8_t)lo;  // (e0 > e1: e0, e1 and six steps between)
    uint64_t bits = 0;
    if (hi > lo)
        for (int i = 0; i < 16; i++) {
            int k = (int)std::lround((double)(hi - v[i]) / (hi - lo) * 7);  // (0 at e0 .. 7 at e1)
            bits |= (uint64_t)(k == 0 ? 0 : k == 7 ? 1 : k + 1) << (3 * i);
        }
    for (int i = 0; i < 6; i++) out[2 + i] = (uint8_t)(bits >> (8 * i));
}

namespace {

float srgb_to_lin(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float lin_to_srgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; }

// The next level down (2x2 averages; odd sizes: the last row / column counted twice). Colour in sRGB is averaged as
// light (linear), normal maps as vectors then renormalized.
std::vector<uint8_t> half(const std::vector<uint8_t> &px, uint32_t w, uint32_t h, uint32_t &nw, uint32_t &nh, bool srgb, bool normal) {
    nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    std::vector<uint8_t> o((size_t)nw * nh * 4);
    for (uint32_t y = 0; y < nh; y++)
        for (uint32_t x = 0; x < nw; x++) {
            float acc[4] = {0, 0, 0, 0};
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++) {
                    uint32_t sx = std::min(w - 1, x * 2 + dx), sy = std::min(h - 1, y * 2 + dy);
                    const uint8_t *p = &px[((size_t)sy * w + sx) * 4];
                    for (int c = 0; c < 4; c++) {
                        float v = p[c] / 255.0f;
                        if (srgb && c < 3) v = srgb_to_lin(v);
                        if (normal && c < 2) v = v * 2 - 1;
                        acc[c] += v / 4;
                    }
                }
            if (normal) {
                float l = std::sqrt(acc[0] * acc[0] + acc[1] * acc[1]);
                if (l > 1) acc[0] /= l, acc[1] /= l;
                float z = std::sqrt(std::max(0.0f, 1 - acc[0] * acc[0] - acc[1] * acc[1]));
                acc[0] = acc[0] * 0.5f + 0.5f, acc[1] = acc[1] * 0.5f + 0.5f, acc[2] = z * 0.5f + 0.5f, acc[3] = 1;
            }
            uint8_t *q = &o[((size_t)y * nw + x) * 4];
            for (int c = 0; c < 4; c++) {
                float v = srgb && c < 3 ? lin_to_srgb(acc[c]) : acc[c];
                q[c] = (uint8_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255);
            }
        }
    return o;
}

// One level as blocks: 7 BC7 / 5 BC5 / 4 BC4 (block = 4x4 pixels; edges clamped)
void encode_level(const std::vector<uint8_t> &px, uint32_t w, uint32_t h, int bc, Bytes &out) {
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (uint32_t by = 0; by < bh; by++)
        for (uint32_t bx = 0; bx < bw; bx++) {
            uint8_t blk[64];
            for (int i = 0; i < 16; i++) {
                uint32_t x = std::min(w - 1, bx * 4 + (i & 3)), y = std::min(h - 1, by * 4 + (i >> 2));
                std::memcpy(blk + i * 4, &px[((size_t)y * w + x) * 4], 4);
            }
            uint8_t enc[16];
            if (bc == 7) bc7_encode_block(blk, enc), out.insert(out.end(), enc, enc + 16);
            else {
                uint8_t ch[16];
                for (int c = 0; c < (bc == 5 ? 2 : 1); c++) {
                    for (int i = 0; i < 16; i++) ch[i] = blk[i * 4 + c];
                    bc4_encode_block(ch, enc);
                    out.insert(out.end(), enc, enc + 8);
                }
            }
        }
}

void put32(Bytes &b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }

// DDS with a DX10 header: BC7 98 / 99 sRGB, BC5 83, BC4 80
Bytes dds_file(uint32_t w, uint32_t h, uint32_t mips, uint32_t dxgi, const Bytes &data, uint32_t top_size) {
    Bytes f = {'D', 'D', 'S', ' '};
    put32(f, 124);
    put32(f, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000);  // caps, height, width, pixel format, mip count, linear size
    put32(f, h), put32(f, w), put32(f, top_size), put32(f, 0), put32(f, mips);
    for (int i = 0; i < 11; i++) put32(f, 0);
    put32(f, 32), put32(f, 0x4), f.insert(f.end(), {'D', 'X', '1', '0'});  // pixel format: a FourCC, "DX10"
    for (int i = 0; i < 5; i++) put32(f, 0);
    put32(f, 0x1000 | 0x8 | 0x400000);  // texture, complex, mipmap
    for (int i = 0; i < 4; i++) put32(f, 0);
    put32(f, dxgi), put32(f, 3), put32(f, 0), put32(f, 1), put32(f, 0);  // DX10: format, 2D, -, 1 array element, -
    f.insert(f.end(), data.begin(), data.end());
    return f;
}

}  // namespace

bool texpack_build(const std::string &pack, int threads, TexBuildStats &st, const std::function<void(long, long)> &progress,
                   std::string &err) {
    namespace fs = std::filesystem;
    std::map<std::string, std::pair<std::string, bool>> kind;  // key -> the original's format, sRGB
    if (FILE *m = std::fopen((fs::path(pack) / "manifest.tsv").string().c_str(), "r")) {
        char line[2048];
        while (std::fgets(line, sizeof line, m)) {
            if (line[0] == '#') continue;
            char key[32] = "", k[32] = "", fmt[32] = "";
            unsigned w, h, srgb = 0;
            if (std::sscanf(line, "%31s %31s %u %u %31s %u", key, k, &w, &h, fmt, &srgb) >= 6) kind[key] = {fmt, srgb != 0};
        }
        std::fclose(m);
    }
    fs::path dir = fs::path(pack) / "textures";
    std::vector<fs::path> pngs;
    std::error_code ec;
    for (auto &e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == ".png") pngs.push_back(e.path());
    if (ec) { err = "can't read " + dir.string(); return false; }
    std::atomic<size_t> next{0};
    std::atomic<long> done{0}, kept{0}, failed{0};
    std::mutex pm;
    auto work = [&] {
        for (size_t i; (i = next++) < pngs.size();) {
            fs::path png = pngs[i], dds = fs::path(png).replace_extension(".dds");
            std::error_code e1;
            if (fs::exists(dds, e1) && fs::last_write_time(dds, e1) >= fs::last_write_time(png, e1)) { kept++; continue; }
            Bytes file;
            std::vector<uint8_t> px;
            uint32_t w, h;
            std::string e2;
            if (!read_file(png.string(), file) || !png_read(file, px, w, h, e2)) { failed++; continue; }
            auto it = kind.find(png.stem().string());
            std::string fmt = it != kind.end() ? it->second.first : "BC7";  // (the original's: one channel stays one)
            bool srgb = it != kind.end() ? it->second.second : true;
            bool normal = fmt == "BC5", mask = fmt == "BC4" || fmt == "R8";
            int bc = normal ? 5 : mask ? 4 : 7;
            uint32_t dxgi = normal ? 83 : mask ? 80 : srgb ? 99 : 98;
            Bytes data;
            uint32_t mips = 0, top = 0, lw = w, lh = h;
            for (std::vector<uint8_t> lv = px;;) {
                size_t before = data.size();
                encode_level(lv, lw, lh, bc, data);
                if (!mips) top = (uint32_t)(data.size() - before);
                mips++;
                if (lw == 1 && lh == 1) break;
                uint32_t nw, nh;
                lv = half(lv, lw, lh, nw, nh, srgb && !normal && !mask, normal);
                lw = nw, lh = nh;
            }
            Bytes out = dds_file(w, h, mips, dxgi, data, top);
            if (!write_file(dds.string(), out.data(), out.size())) { failed++; continue; }
            long d = ++done;
            if (progress && d % 200 == 0) { std::lock_guard<std::mutex> l(pm); progress(d, (long)pngs.size()); }
        }
    };
    int n = threads > 0 ? threads : (int)std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> pool;
    for (int t = 0; t < n; t++) pool.emplace_back(work);
    for (auto &t : pool) t.join();
    st.done = done, st.kept = kept, st.failed = failed;
    return true;
}

}  // namespace ls
