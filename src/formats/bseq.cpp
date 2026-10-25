#include "bseq.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ls {

namespace {
uint32_t u32(const Bytes &b, size_t at) { uint32_t v; std::memcpy(&v, b.data() + at, 4); return v; }
uint64_t u64(const Bytes &b, size_t at) { uint64_t v; std::memcpy(&v, b.data() + at, 8); return v; }
}  // namespace

bool Bseq::parse(const Bytes &b, std::string &err) {
    *this = Bseq();
    if (b.size() < 0x18 || std::memcmp(b.data(), "SESD", 4)) { err = "not a sequence (SESD)"; return false; }
    frames = u32(b, 12);
    uint32_t nt = u32(b, 0x14);
    size_t pos = 0x18;
    if (pos + 12ull * nt > b.size()) { err = "its command types run past its end"; return false; }
    for (uint32_t i = 0; i < nt; i++, pos += 12) types[u64(b, pos)] = u32(b, pos + 8);
    while (pos + 12 + 48 + 8 <= b.size()) {
        BseqCmd c;
        c.at = pos, c.start = u32(b, pos), c.end = u32(b, pos + 4), c.track = u32(b, pos + 8);
        size_t p = pos + 12;
        for (int k = 0; k < 4; k++, p += 12) c.fields[k] = u32(b, p + 8);
        c.type = u64(b, p);
        auto t = types.find(c.type);
        if (t == types.end()) { err = "a command of a type it doesn't list, at " + std::to_string(pos); return false; }
        c.at_data = p + 8, c.size = t->second;
        if (c.at_data + c.size > b.size()) { err = "a command runs past its end"; return false; }
        cmds.push_back(c);
        pos = c.at_data + c.size;
    }
    return true;
}

const char *bseq_type_name(uint64_t t) {
    switch (t) {
    case 0x80bcb397ffc8d8b6ull: return "cutscene";
    case 0xaf8d93f685c2ff1cull: return "camera";
    case 0xd72313dcea8f6312ull: return "model";
    case 0xf78744ce3ad97ce0ull: return "animation";
    case 0x46e4dbd918b9f143ull: return "position";
    case 0x67b8cdd06d2ec6c1ull: return "rotation";
    case 0x2c19f3517dbe93eeull: return "scale";
    case 0xea15fcf6fa768f5aull: return "effect";
    case 0xacd6e6401c92ca04ull: return "sound";
    case 0x72528376e768826eull: return "stop sound";
    case 0x56a2a958745e7f77ull: case 0xe1276bdd218106edull: return "rumble";
    case 0x788e360afc008647ull: return "lighting";
    case 0xc53e7e440f352cecull: case 0x726e76e4b0b929beull: case 0x651f1864c614c174ull: case 0xc7afe591805036b4ull: return "sound mode";
    case 0xcfac484e7d72c9b9ull: case 0xb92221a89df5fbb0ull: case 0x49f5cb5061a72f87ull: return "place";
    case 0x50d6452fe94d41c4ull: case 0x1bafdf25420a5018ull: return "light";
    case 0x6a24ce22aedd1315ull: return "UI animation";
    case 0xb01733c79418e812ull: return "UI layout";
    case 0x54bad945bc6b9693ull: return "value";
    case 0xe7375b751ceca83bull: return "trigger";
    case 0x870a977921b91883ull: return "character";
    case 0xb86acdf03b51f6abull: return "item";
    }
    return "";
}

std::vector<BseqPart> bseq_parts(const uint8_t *d, uint32_t size) {
    std::vector<BseqPart> out;
    auto text_char = [](uint8_t c) { return c >= 0x20 && c < 0x7f; };
    for (size_t at = 0; at < size;) {
        // a string: printable bytes to a NUL; its buffer the largest of 16 / 32 ... 256 bytes that ends before
        // anything else (the game's buffers are those sizes: a number after one stays a number)
        size_t e = at;
        while (e < size && text_char(d[e])) e++;
        if (at % 4 == 0 && e - at >= 2 && e < size && d[e] == 0 && (std::isalpha(d[at]) || d[at] == '_')) {
            size_t z = e;
            while (z < size && d[z] == 0) z++;
            size_t end = 0;
            for (size_t n = 16; n <= 256; n *= 2) if (at + n <= z && at + n > e) end = at + n;
            if (!end) end = z >= size ? size : std::max(e + 1, z / 4 * 4);
            out.push_back(BseqPart{BseqPart::Text, at, end - at});
            at = end;
            continue;
        }
        if (at + 4 > size) { out.push_back(BseqPart{BseqPart::Int, at, size - at}); break; }
        uint32_t w;
        std::memcpy(&w, d + at, 4);
        float f;
        std::memcpy(&f, &w, 4);
        bool fl = w && std::isfinite(f) && std::fabs(f) > 1e-6f && std::fabs(f) < 1e7f && (w & 0x7f800000) != 0;
        out.push_back(BseqPart{fl ? BseqPart::Float : BseqPart::Int, at, 4});
        at += 4;
    }
    return out;
}

std::string bseq_text(const uint8_t *d, const BseqPart &p) {
    std::string s;
    for (size_t i = 0; i < p.len && d[p.at + i]; i++) s += (char)d[p.at + i];
    return s;
}

std::string bseq_summary(const uint8_t *d, uint32_t size) {
    std::string out;
    for (const BseqPart &p : bseq_parts(d, size)) {
        std::string one;
        if (p.kind == BseqPart::Text) one = bseq_text(d, p);
        else if (p.len == 4) {
            uint32_t w;
            float f;
            std::memcpy(&w, d + p.at, 4), std::memcpy(&f, d + p.at, 4);
            char b[32];
            if (p.kind == BseqPart::Float) std::snprintf(b, sizeof b, "%g", f);
            else std::snprintf(b, sizeof b, "%d", (int)w);
            one = b;
        }
        if (!one.empty() && one != "0") out += (out.empty() ? "" : ", ") + one;
        if (out.size() > 90) break;
    }
    if (size >= 8 && out.rfind("data:/", 0) == 0) out = out.substr(out.rfind('/') + 1);  // (a path: its file)
    return out;
}

bool bseq_set(Bytes &file, const BseqCmd &c, const BseqPart &p, const std::string &value, std::string &err) {
    if (c.at_data + p.at + p.len > file.size() || p.at + p.len > c.size) { err = "not in the file"; return false; }
    uint8_t *d = file.data() + c.at_data + p.at;
    if (p.kind == BseqPart::Text) {
        if (value.size() >= p.len) { err = "too long: " + std::to_string(p.len - 1) + " characters at most here"; return false; }
        std::memset(d, 0, p.len);
        std::memcpy(d, value.data(), value.size());
        return true;
    }
    if (p.len != 4) { err = "not a number"; return false; }
    char *end = nullptr;
    if (p.kind == BseqPart::Float) {
        float f = std::strtof(value.c_str(), &end);
        if (end == value.c_str()) { err = "a number"; return false; }
        std::memcpy(d, &f, 4);
    } else {
        long v = std::strtol(value.c_str(), &end, 0);
        if (end == value.c_str()) { err = "a whole number"; return false; }
        uint32_t u = (uint32_t)v;
        std::memcpy(d, &u, 4);
    }
    return true;
}

void bseq_set_frames(Bytes &file, const BseqCmd &c, uint32_t start, uint32_t end) {
    if (c.at + 8 > file.size()) return;
    std::memcpy(file.data() + c.at, &start, 4), std::memcpy(file.data() + c.at + 4, &end, 4);
}

int bseq_duplicate(Bytes &file, int i, int track) {
    Bseq q;
    std::string err;
    if (!q.parse(file, err) || i < 0 || i >= (int)q.cmds.size()) return -1;
    const BseqCmd &c = q.cmds[(size_t)i];
    size_t end = c.at_data + c.size;
    Bytes one(file.begin() + (long)c.at, file.begin() + (long)end);
    if (track >= 0) { uint32_t t = (uint32_t)track; std::memcpy(one.data() + 8, &t, 4); }
    file.insert(file.begin() + (long)end, one.begin(), one.end());
    return i + 1;
}

bool bseq_remove(Bytes &file, int i) {
    Bseq q;
    std::string err;
    if (!q.parse(file, err) || i < 0 || i >= (int)q.cmds.size()) return false;
    const BseqCmd &c = q.cmds[(size_t)i];
    file.erase(file.begin() + (long)c.at, file.begin() + (long)(c.at_data + c.size));
    return true;
}

int bseq_duplicate_track(Bytes &file, uint32_t track, int new_track) {
    Bseq q;
    std::string err;
    if (!q.parse(file, err)) return -1;
    std::vector<int> ids;
    std::map<uint32_t, bool> used;
    for (size_t i = 0; i < q.cmds.size(); i++) {
        used[q.cmds[i].track] = true;
        if (q.cmds[i].track == track) ids.push_back((int)i);
    }
    if (ids.empty()) return -1;
    uint32_t nt = new_track >= 0 ? (uint32_t)new_track : 1000;
    while (new_track < 0 && used.count(nt)) nt++;
    // (each copy just after its original - from the last, so the earlier indices hold)
    for (size_t k = ids.size(); k-- > 0;) bseq_duplicate(file, ids[k], (int)nt);
    return (int)nt;
}

}  // namespace ls
