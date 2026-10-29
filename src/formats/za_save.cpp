#include "za_save.h"

#include <cmath>
#include <cstring>

namespace ls {

namespace {

const uint8_t INTRO[64] = {
    0x9E, 0xC9, 0x9C, 0xD7, 0x0E, 0xD3, 0x3C, 0x44, 0xFB, 0x93, 0x03, 0xDC, 0xEB, 0x39, 0xB4, 0x2A, 0x19, 0x47, 0xE9, 0x63, 0x4B, 0xA2,
    0x33, 0x44, 0x16, 0xBF, 0x82, 0xA2, 0xBA, 0x63, 0x55, 0xB6, 0x3D, 0x9D, 0xF2, 0x4B, 0x5F, 0x7B, 0x6A, 0xB2, 0x62, 0x1D, 0xC2, 0x1B,
    0x68, 0xE5, 0xC8, 0xB5, 0x3A, 0x05, 0x90, 0x00, 0xE8, 0xA8, 0x10, 0x3D, 0xE2, 0xEC, 0xF0, 0x0C, 0xB2, 0xED, 0x4F, 0x6D};
const uint8_t OUTRO[64] = {
    0xD6, 0xC0, 0x1C, 0x59, 0x8B, 0xC8, 0xB8, 0xCB, 0x46, 0xE1, 0x53, 0xFC, 0x82, 0x8C, 0x75, 0x75, 0x13, 0xE0, 0x45, 0xDF, 0x32, 0x69,
    0x3C, 0x75, 0xF0, 0x59, 0xF8, 0xD9, 0xA2, 0x5F, 0xB2, 0x17, 0xE0, 0x80, 0x52, 0xDB, 0xEA, 0x89, 0x73, 0x99, 0x75, 0x79, 0xAF, 0xCB,
    0x2E, 0x80, 0x07, 0xE6, 0xF1, 0x26, 0xE0, 0x03, 0x0A, 0xE6, 0x6F, 0xF6, 0x41, 0xBF, 0x7E, 0x59, 0xC2, 0xAE, 0x55, 0xFD};
const uint8_t PAD[127] = {  // (repeats every 127 bytes)
    0xA0, 0x92, 0xD1, 0x06, 0x07, 0xDB, 0x32, 0xA1, 0xAE, 0x01, 0xF5, 0xC5, 0x1E, 0x84, 0x4F, 0xE3, 0x53, 0xCA, 0x37, 0xF4, 0xA7, 0xB0,
    0x4D, 0xA0, 0x18, 0xB7, 0xC2, 0x97, 0xDA, 0x5F, 0x53, 0x2B, 0x75, 0xFA, 0x48, 0x16, 0xF8, 0xD4, 0x8A, 0x6F, 0x61, 0x05, 0xF4, 0xE2,
    0xFD, 0x04, 0xB5, 0xA3, 0x0F, 0xFC, 0x44, 0x92, 0xCB, 0x32, 0xE6, 0x1B, 0xB9, 0xB1, 0x2E, 0x01, 0xB0, 0x56, 0x53, 0x36, 0xD2, 0xD1,
    0x50, 0x3D, 0xDE, 0x5B, 0x2E, 0x0E, 0x52, 0xFD, 0xDF, 0x2F, 0x7B, 0xCA, 0x63, 0x50, 0xA4, 0x67, 0x5D, 0x23, 0x17, 0xC0, 0x52, 0xE1,
    0xA6, 0x30, 0x7C, 0x2B, 0xB6, 0x70, 0x36, 0x5B, 0x2A, 0x27, 0x69, 0x33, 0xF5, 0x63, 0x7B, 0x36, 0x3F, 0x26, 0x9B, 0xA3, 0xED, 0x7A,
    0x53, 0x00, 0xA4, 0x48, 0xB3, 0x50, 0x9E, 0x14, 0xA0, 0x52, 0xDE, 0x7E, 0x10, 0x2B, 0x1B, 0x77, 0x6E};

int value_size(uint8_t t) {  // (a number's bytes; -1 not a number)
    switch (t) {
    case 3: case 8: case 12: return 1;
    case 9: case 13: return 2;
    case 10: case 14: case 16: return 4;
    case 11: case 15: case 17: return 8;
    default: return -1;
    }
}

// a block's stream: the key advanced once per set bit, then its bytes least significant first, advancing every 4
struct XorShift {
    uint32_t s;
    int c = 0;
    static uint32_t adv(uint32_t v) { v ^= v << 2; v ^= v >> 15; v ^= v << 13; return v; }
    explicit XorShift(uint32_t key) : s(key) {
        for (uint32_t k = key; k; k &= k - 1) s = adv(s);
    }
    uint8_t next() {
        uint8_t r = (uint8_t)(s >> (c * 8));
        if (c == 3) s = adv(s), c = 0;
        else c++;
        return r;
    }
    uint32_t next32() { uint32_t a = next(), b = next(), d = next(), e = next(); return a | b << 8 | d << 16 | e << 24; }
};

uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
void put32(Bytes &b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }

void hash_of(const uint8_t *stored, size_t n, uint8_t out[32]) {
    Bytes all(INTRO, INTRO + 64);
    all.insert(all.end(), stored, stored + n);
    all.insert(all.end(), OUTRO, OUTRO + 64);
    sha256(all.data(), all.size(), out);
}

}  // namespace

bool ZaSave::load(const Bytes &file, std::string &err) {
    blocks.clear();
    if (file.size() < 64) { err = "not a Z-A save (too small)"; return false; }
    size_t n = file.size() - 32;
    uint8_t h[32];
    hash_of(file.data(), n, h);
    if (std::memcmp(h, file.data() + n, 32)) { err = "not a Z-A save, or damaged (its hash doesn't match)"; return false; }
    Bytes p(file.begin(), file.begin() + (long)n);
    for (size_t i = 0; i < n; i++) p[i] ^= PAD[i % 127];
    size_t o = 0;
    while (o < n) {
        if (o + 5 > n) { err = "the save's blocks end early"; return false; }
        ZaSaveBlock b;
        b.key = rd32(&p[o]);
        o += 4;
        XorShift x(b.key);
        b.type = p[o++] ^ x.next();
        size_t len = 0;
        if (b.type == 1 || b.type == 2) len = 0;
        else if (b.type == 4) {
            if (o + 4 > n) { err = "the save's blocks end early"; return false; }
            len = rd32(&p[o]) ^ x.next32(), o += 4;
        } else if (b.type == 5) {
            if (o + 5 > n) { err = "the save's blocks end early"; return false; }
            uint32_t count = rd32(&p[o]) ^ x.next32();
            o += 4;
            b.sub = p[o++] ^ x.next();
            int es = value_size(b.sub);
            if (es < 0) { err = "a save block of an unknown kind"; return false; }
            len = (size_t)count * es;
        } else {
            int es = value_size(b.type);
            if (es < 0) { err = "a save block of an unknown kind"; return false; }
            len = (size_t)es;
        }
        if (o + len > n) { err = "the save's blocks end early"; return false; }
        b.data.assign(p.begin() + (long)o, p.begin() + (long)(o + len));
        for (uint8_t &c : b.data) c ^= x.next();
        o += len;
        blocks.push_back(std::move(b));
    }
    return true;
}

Bytes ZaSave::write() const {
    Bytes out;
    for (const ZaSaveBlock &b : blocks) {
        put32(out, b.key);
        XorShift x(b.key);
        out.push_back(b.type ^ x.next());
        if (b.type == 4) put32(out, (uint32_t)b.data.size() ^ x.next32());
        else if (b.type == 5) {
            int es = value_size(b.sub);
            put32(out, (uint32_t)(b.data.size() / (es > 0 ? es : 1)) ^ x.next32());
            out.push_back(b.sub ^ x.next());
        }
        for (uint8_t c : b.data) out.push_back(c ^ x.next());
    }
    for (size_t i = 0; i < out.size(); i++) out[i] ^= PAD[i % 127];
    uint8_t h[32];
    hash_of(out.data(), out.size(), h);
    out.insert(out.end(), h, h + 32);
    return out;
}

ZaSaveBlock *ZaSave::find(uint32_t key) {
    for (ZaSaveBlock &b : blocks)
        if (b.key == key) return &b;
    return nullptr;
}

bool ZaSave::place(std::string &level, float pos[3], float &yaw_deg) const {
    for (const ZaSaveBlock &b : blocks) {
        if (b.key != PLACE || b.type != 4 || b.data.size() < 64) continue;
        level.assign((const char *)b.data.data(), strnlen((const char *)b.data.data(), 32));
        float f[8];
        std::memcpy(f, b.data.data() + 32, sizeof f);
        pos[0] = f[0], pos[1] = f[1], pos[2] = f[2];
        yaw_deg = 2 * std::atan2(f[5], f[7]) * 180 / 3.14159265f;
        return true;
    }
    return false;
}

bool ZaSave::set_place(const std::string &level, const float pos[3], float yaw_deg) {
    ZaSaveBlock *b = find(PLACE);
    if (!b || b->type != 4 || b->data.size() < 64 || level.empty() || level.size() > 31) return false;
    std::memset(b->data.data(), 0, 32);
    std::memcpy(b->data.data(), level.data(), level.size());
    float h = yaw_deg * 3.14159265f / 360;
    float f[8] = {pos[0], pos[1], pos[2], 0, 0, std::sin(h), 0, std::cos(h)};
    std::memcpy(b->data.data() + 32, f, sizeof f);
    return true;
}

namespace {
const uint32_t NAMED[5] = {0x58505C5E, 0xED6F46E7, 0xFADA7742, 0xB9B223B9, 0x03913534};
uint64_t name_hash(const std::string &s) {
    uint64_t h = 0xcbf29ce484222645ull;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}
}  // namespace

bool ZaSave::named(const std::string &name, uint64_t &value) const {
    uint64_t h = name_hash(name);
    for (const ZaSaveBlock &b : blocks) {
        bool ours = false;
        for (uint32_t k : NAMED) ours |= b.key == k;
        if (!ours || b.type != 4) continue;
        for (size_t o = 0; o + 16 <= b.data.size(); o += 16) {
            uint64_t k;
            std::memcpy(&k, &b.data[o], 8);
            if (k == h) { std::memcpy(&value, &b.data[o + 8], 8); return true; }
        }
    }
    return false;
}

bool ZaSave::set_named(const std::string &name, uint64_t value) {
    uint64_t h = name_hash(name);
    for (ZaSaveBlock &b : blocks) {
        bool ours = false;
        for (uint32_t k : NAMED) ours |= b.key == k;
        if (!ours || b.type != 4) continue;
        for (size_t o = 0; o + 16 <= b.data.size(); o += 16) {
            uint64_t k;
            std::memcpy(&k, &b.data[o], 8);
            if (k == h) { std::memcpy(&b.data[o + 8], &value, 8); return true; }
        }
    }
    return false;
}

// ---- SHA-256 (FIPS 180-4)
void sha256(const uint8_t *data, size_t n, uint8_t out[32]) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t H[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    auto rotr = [](uint32_t v, int s) { return v >> s | v << (32 - s); };
    auto block = [&](const uint8_t *p) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = H[0], b = H[1], c = H[2], d = H[3], e = H[4], f = H[5], g = H[6], h = H[7];
        for (int i = 0; i < 64; i++) {
            uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        H[0] += a, H[1] += b, H[2] += c, H[3] += d, H[4] += e, H[5] += f, H[6] += g, H[7] += h;
    };
    size_t full = n / 64 * 64;
    for (size_t i = 0; i < full; i += 64) block(data + i);
    uint8_t tail[128] = {0};
    size_t r = n - full;
    std::memcpy(tail, data + full, r);
    tail[r] = 0x80;
    size_t tl = r + 9 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) tail[tl - 1 - i] = (uint8_t)(bits >> (8 * i));
    block(tail);
    if (tl == 128) block(tail + 64);
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(H[i] >> (24 - 8 * k));
}

}  // namespace ls
