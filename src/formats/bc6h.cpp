#include "bc6h.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#define BCDEC_IMPLEMENTATION
#define BCDEC_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../third_party/bcdec/bcdec.h"
#pragma GCC diagnostic pop

#include "texture.h"

namespace ls {

void bc6h_decode_block(const uint8_t in[16], float out[48], bool is_signed) { bcdec_bc6h_float(in, out, 4 * 3, is_signed ? 1 : 0); }

// ---- the encoder: one-region modes 11 (10.10), 12 (11.9), 13 (12.8), 14 (16.4) ----
// Work happens in the "unquantized" 16-bit domain U the hardware interpolates in: a texel's half bits = (U * 31) >> 6.
namespace {

const int kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Bits {
    uint8_t b[16] = {};
    int pos = 0;
    void put(uint32_t v, int n) {  // n bits, lowest first
        for (int i = 0; i < n; i++, pos++)
            if ((v >> i) & 1) b[pos >> 3] |= (uint8_t)(1u << (pos & 7));
    }
    void put_rev(uint32_t v, int hi, int lo) {  // bits hi..lo, the highest first (the spec's "x[lo:hi]")
        for (int i = hi; i >= lo; i--, pos++)
            if ((v >> i) & 1) b[pos >> 3] |= (uint8_t)(1u << (pos & 7));
    }
};

int unq(int x, int bits) {
    if (bits >= 15) return x;
    if (x == 0) return 0;
    if (x == (1 << bits) - 1) return 0xFFFF;
    return ((x << 16) + 0x8000) >> bits;
}
// the code whose unquantized value is nearest u
int quant(float u, int bits) {
    int mx = (1 << bits) - 1;
    if (bits >= 15) return std::clamp((int)std::lround(u), 0, mx);
    int x = std::clamp((int)std::floor(u * (float)(1 << bits) / 65536.0f - 0.5f), 0, mx);
    int best = x;
    float be = 1e30f;
    for (int c = std::max(0, x - 1); c <= std::min(mx, x + 2); c++) {
        float e = std::fabs((float)unq(c, bits) - u);
        if (e < be) be = e, best = c;
    }
    return best;
}

struct Mode { int code, wbits, dbits; };
const Mode kModes[4] = {{0x03, 10, 10}, {0x07, 11, 9}, {0x0b, 12, 8}, {0x0f, 16, 4}};

// error of a block for quantized endpoints e[2][3] (codes), indices chosen; returns the error, fills idx
float fit_indices(const float tgt[48], const int e[2][3], int bits, int idx[16]) {
    float pal[16][3];
    for (int i = 0; i < 16; i++)
        for (int c = 0; c < 3; c++) {
            int a = unq(e[0][c], bits), b = unq(e[1][c], bits);
            pal[i][c] = (float)(((a * (64 - kW4[i]) + b * kW4[i] + 32) >> 6) * 31 >> 6);
        }
    float tot = 0;
    for (int p = 0; p < 16; p++) {
        float be = 1e30f;
        int bi = 0;
        for (int i = 0; i < 16; i++) {
            float d0 = pal[i][0] - tgt[p * 3], d1 = pal[i][1] - tgt[p * 3 + 1], d2 = pal[i][2] - tgt[p * 3 + 2];
            float d = d0 * d0 + d1 * d1 + d2 * d2;
            if (d < be) be = d, bi = i;
        }
        idx[p] = bi;
        tot += be;
    }
    return tot;
}

void emit(const Mode &m, const int e[2][3], const int idx_in[16], uint8_t out[16]) {
    int e0[3], e1[3], idx[16];
    std::memcpy(idx, idx_in, sizeof idx);
    std::memcpy(e0, e[0], sizeof e0), std::memcpy(e1, e[1], sizeof e1);
    if (idx[0] & 8) {  // (the anchor's top bit is implied 0: swap the ends)
        std::swap(e0, e1);
        for (int &i : idx) i = 15 - i;
    }
    int x[3];
    for (int c = 0; c < 3; c++) x[c] = m.code == 0x03 ? e1[c] : (e1[c] - e0[c]) & ((1 << m.dbits) - 1);
    Bits b;
    b.put((uint32_t)m.code, 5);
    for (int c = 0; c < 3; c++) b.put((uint32_t)e0[c], 10);
    for (int c = 0; c < 3; c++) {
        b.put((uint32_t)x[c], m.dbits);
        if (m.code == 0x07) b.put((uint32_t)e0[c] >> 10, 1);
        else if (m.code == 0x0b) b.put_rev((uint32_t)e0[c], 11, 10);
        else if (m.code == 0x0f) b.put_rev((uint32_t)e0[c], 15, 10);
    }
    b.put((uint32_t)idx[0], 3);
    for (int p = 1; p < 16; p++) b.put((uint32_t)idx[p], 4);
    std::memcpy(out, b.b, 16);
}

}  // namespace

void bc6h_encode_block(const float in[48], uint8_t out[16]) {
    // targets as half bits (the hardware's interpolation domain is linear in them)
    float tgt[48];
    for (int i = 0; i < 48; i++) {
        float v = std::isfinite(in[i]) ? std::clamp(in[i], 0.0f, 65000.0f) : 0.0f;
        tgt[i] = (float)float_to_half(v);
    }
    // endpoints: the line through the mean along the principal axis (in half-bit space), its extent over the pixels
    float mean[3] = {0, 0, 0};
    for (int p = 0; p < 16; p++)
        for (int c = 0; c < 3; c++) mean[c] += tgt[p * 3 + c] / 16;
    float cov[6] = {};
    for (int p = 0; p < 16; p++) {
        float d[3] = {tgt[p * 3] - mean[0], tgt[p * 3 + 1] - mean[1], tgt[p * 3 + 2] - mean[2]};
        cov[0] += d[0] * d[0], cov[1] += d[0] * d[1], cov[2] += d[0] * d[2], cov[3] += d[1] * d[1], cov[4] += d[1] * d[2], cov[5] += d[2] * d[2];
    }
    float ax[3] = {1, 1, 1};
    for (int it = 0; it < 8; it++) {
        float n[3] = {cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2], cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2],
                      cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2]};
        float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l < 1e-6f) break;
        for (int c = 0; c < 3; c++) ax[c] = n[c] / l;
    }
    float tmin = 1e30f, tmax = -1e30f;
    for (int p = 0; p < 16; p++) {
        float t = (tgt[p * 3] - mean[0]) * ax[0] + (tgt[p * 3 + 1] - mean[1]) * ax[1] + (tgt[p * 3 + 2] - mean[2]) * ax[2];
        tmin = std::min(tmin, t), tmax = std::max(tmax, t);
    }
    float ends[2][3];  // (as U values)
    for (int c = 0; c < 3; c++) {
        ends[0][c] = std::clamp((mean[c] + ax[c] * tmin) * 64.0f / 31.0f, 0.0f, 65535.0f);
        ends[1][c] = std::clamp((mean[c] + ax[c] * tmax) * 64.0f / 31.0f, 0.0f, 65535.0f);
    }
    float best = 1e30f;
    for (const Mode &m : kModes) {
        int e[2][3];
        bool ok = true;
        for (int c = 0; c < 3; c++) {
            e[0][c] = quant(ends[0][c], m.wbits), e[1][c] = quant(ends[1][c], m.wbits);
            if (m.code != 0x03) {  // (a delta mode: the second end within reach of the first)
                int lim = (1 << (m.dbits - 1)) - 1, d = e[1][c] - e[0][c];
                if (d > lim || d < -lim - 1) { ok = false; break; }
            }
        }
        if (!ok) continue;
        int idx[16];
        float err = fit_indices(tgt, e, m.wbits, idx);
        // a few rounds of nudging the ends a code either way
        for (int round = 0; round < 2 && err > 0; round++)
            for (int k = 0; k < 6; k++)
                for (int s = -1; s <= 1; s += 2) {
                    int t[2][3];
                    std::memcpy(t, e, sizeof t);
                    int &v = t[k / 3][k % 3];
                    v += s;
                    if (v < 0 || v >= (1 << m.wbits)) continue;
                    if (m.code != 0x03) {
                        int lim = (1 << (m.dbits - 1)) - 1, d = t[1][k % 3] - t[0][k % 3];
                        if (d > lim || d < -lim - 1) continue;
                    }
                    int ti[16];
                    float te = fit_indices(tgt, t, m.wbits, ti);
                    if (te < err) err = te, std::memcpy(e, t, sizeof t), std::memcpy(idx, ti, sizeof idx);
                }
        if (err < best) best = err, emit(m, e, idx, out);
        if (best == 0) break;
    }
}

}  // namespace ls
