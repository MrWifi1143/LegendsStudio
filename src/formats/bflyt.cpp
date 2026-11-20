// nn::ui2d layouts read (formats/bflyt.h).
//   SARC: "SARC" header (+0x4 its size, +0xc where the data begins), then "SFAT" (+0x6 entry count; 16 bytes an entry:
//   name hash, attributes - top byte set: a name at (low 24 bits) x 4 in SFNT -, begin, end) and "SFNT" (the names).
//   BFLYT: "FLYT" header (+0x6 its size, +0x10 the section count), then sections (magic, size): lyt1 (+0x8 origin, +0xc
//   width, +0x10 height), pan1 / pic1 / txt1 / wnd1 / prt1 / bnd1 / ali1 / scr1 panes - +0x8 flags (bit 0 visible), +0xa
//   alpha, +0xc name (24), +0x2c translate xyz, +0x38 rotate xyz, +0x44 scale xy, +0x4c size wh - and pas1 / pae1 around
//   the panes under the last one.
#include "bflyt.h"

#include <cstring>

namespace ls {

bool sarc_list(const Bytes &arc, std::vector<SarcEntry> &out, std::string &err) {
    const uint8_t *p = arc.data();
    size_t n = arc.size();
    out.clear();
    if (n < 0x20 || std::memcmp(p, "SARC", 4)) { err = "not a SARC archive"; return false; }
    uint16_t hl = rd<uint16_t>(p, n, 4);
    uint32_t data = rd<uint32_t>(p, n, 0xc);
    if (hl + 12 > n || std::memcmp(p + hl, "SFAT", 4)) { err = "no SFAT"; return false; }
    uint16_t count = rd<uint16_t>(p, n, hl + 6);
    size_t fnt = hl + 12 + (size_t)count * 16;
    if (fnt + 8 > n || std::memcmp(p + fnt, "SFNT", 4)) { err = "no SFNT"; return false; }
    size_t names = fnt + 8;
    for (uint16_t i = 0; i < count; i++) {
        size_t e = hl + 12 + (size_t)i * 16;
        uint32_t attr = rd<uint32_t>(p, n, e + 4), b = rd<uint32_t>(p, n, e + 8), en = rd<uint32_t>(p, n, e + 12);
        SarcEntry s;
        if (attr >> 24) {
            size_t at = names + (size_t)(attr & 0xffffff) * 4;
            while (at < n && p[at] && s.name.size() < 512) s.name += (char)p[at++];
        }
        s.begin = data + b, s.end = data + en;
        if (s.end < s.begin || s.end > n) continue;
        out.push_back(s);
    }
    return true;
}

const char *ui_pane_type(const std::string &k) {
    if (k == "pan1") return "Pane";
    if (k == "pic1") return "Picture";
    if (k == "txt1") return "TextBox";
    if (k == "wnd1") return "Window";
    if (k == "prt1") return "Parts";
    if (k == "bnd1") return "Bounding";
    if (k == "ali1") return "Alignment";
    if (k == "scr1") return "Scissor";
    if (k == "cpt1") return "Capture";
    return "?";
}

bool bflyt_read(const uint8_t *p, size_t n, UiLayout &out, std::string &err) {
    out.panes.clear();
    if (n < 0x14 || std::memcmp(p, "FLYT", 4)) { err = "not a BFLYT layout"; return false; }
    size_t at = rd<uint16_t>(p, n, 6);
    uint16_t sections = rd<uint16_t>(p, n, 0x10);
    int depth = 0;
    for (uint16_t i = 0; i < sections && at + 8 <= n; i++) {
        std::string magic((const char *)p + at, 4);
        uint32_t size = rd<uint32_t>(p, n, at + 4);
        if (size < 8 || at + size > n) break;
        if (magic == "lyt1") {
            out.w = rd<float>(p, n, at + 0xc), out.h = rd<float>(p, n, at + 0x10);
        } else if (magic == "pas1") {
            depth++;
        } else if (magic == "pae1") {
            if (depth > 0) depth--;
        } else if (std::strcmp(ui_pane_type(magic), "?") && size >= 0x54) {
            UiPane q;
            q.kind = magic, q.depth = depth;
            q.visible = (p[at + 8] & 1) != 0;
            q.alpha = p[at + 0xa];
            for (int k = 0; k < 24 && p[at + 0xc + k]; k++) q.name += (char)p[at + 0xc + k];
            for (int k = 0; k < 3; k++) q.t[k] = rd<float>(p, n, at + 0x2c + 4 * k), q.r[k] = rd<float>(p, n, at + 0x38 + 4 * k);
            for (int k = 0; k < 2; k++) q.s[k] = rd<float>(p, n, at + 0x44 + 4 * k), q.size[k] = rd<float>(p, n, at + 0x4c + 4 * k);
            out.panes.push_back(q);
        }
        at += size;
    }
    if (out.panes.empty()) { err = "no panes"; return false; }
    return true;
}

bool arc_layouts(const Bytes &arc, std::vector<UiLayout> &out, std::string &err) {
    std::vector<SarcEntry> es;
    out.clear();
    if (!sarc_list(arc, es, err)) return false;
    for (const SarcEntry &e : es) {
        if (e.end - e.begin < 4 || std::memcmp(arc.data() + e.begin, "FLYT", 4)) continue;
        UiLayout l;
        std::string name = e.name;
        size_t slash = name.rfind('/');
        if (slash != std::string::npos) name = name.substr(slash + 1);
        if (name.size() > 6 && name.compare(name.size() - 6, 6, ".bflyt") == 0) name.resize(name.size() - 6);
        l.name = name;
        std::string e2;
        if (bflyt_read(arc.data() + e.begin, e.end - e.begin, l, e2)) out.push_back(std::move(l));
    }
    if (out.empty() && err.empty()) err = "no layouts in it";
    return !out.empty();
}

}  // namespace ls
