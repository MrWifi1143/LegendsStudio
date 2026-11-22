#include "message.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ls {

static void utf8(std::string &o, uint32_t c) {
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) o += (char)(0xc0 | c >> 6), o += (char)(0x80 | (c & 63));
    else if (c < 0x10000) o += (char)(0xe0 | c >> 12), o += (char)(0x80 | ((c >> 6) & 63)), o += (char)(0x80 | (c & 63));
    else o += (char)(0xf0 | c >> 18), o += (char)(0x80 | ((c >> 12) & 63)), o += (char)(0x80 | ((c >> 6) & 63)), o += (char)(0x80 | (c & 63));
}

std::string msg_decode(const std::u16string &u) {
    std::string o;
    for (size_t i = 0; i < u.size(); i++) {
        uint32_t c = u[i];
        if (c == 0) break;
        if (c == 0x10 && i + 1 < u.size()) {  // a control code
            size_t n = u[i + 1];
            o += "[VAR";
            for (size_t k = 0; k < n && i + 2 + k < u.size(); k++) {
                char b[8];
                std::snprintf(b, sizeof b, " %04X", (unsigned)u[i + 2 + k]);
                o += b;
            }
            o += "]";
            i += 1 + n;
            continue;
        }
        if (c == '[') { o += "\\["; continue; }  // (a literal bracket, so [VAR stays unambiguous)
        if (c == '\\') { o += "\\\\"; continue; }
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < u.size()) {
            c = 0x10000 + ((c - 0xd800) << 10) + (u[i + 1] - 0xdc00);
            i++;
        }
        utf8(o, c);
    }
    return o;
}

std::u16string msg_encode(const std::string &s) {
    std::u16string u;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == '[' || s[i + 1] == '\\')) { u += (char16_t)s[i + 1]; i += 2; continue; }
        if (s.compare(i, 4, "[VAR") == 0) {
            size_t e = s.find(']', i);
            if (e != std::string::npos) {
                std::vector<uint16_t> w;
                const char *p = s.c_str() + i + 4;
                const char *end = s.c_str() + e;
                while (p < end) {
                    char *q;
                    unsigned long v = std::strtoul(p, &q, 16);
                    if (q == p) break;
                    w.push_back((uint16_t)v);
                    p = q;
                }
                u += (char16_t)0x10, u += (char16_t)w.size();
                for (uint16_t x : w) u += (char16_t)x;
                i = e + 1;
                continue;
            }
        }
        unsigned char c = (unsigned char)s[i];
        uint32_t cp;
        int n;
        if (c < 0x80) cp = c, n = 1;
        else if ((c >> 5) == 6) cp = c & 31, n = 2;
        else if ((c >> 4) == 14) cp = c & 15, n = 3;
        else cp = c & 7, n = 4;
        for (int k = 1; k < n && i + k < s.size(); k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 63);
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            u += (char16_t)(0xd800 + (cp >> 10)), u += (char16_t)(0xdc00 + (cp & 1023));
        } else u += (char16_t)cp;
    }
    return u;
}

static uint64_t fnv(const std::string &s) {
    uint64_t h = 0xcbf29ce484222645ull;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

bool MsgFile::parse(const Bytes &d, const Bytes *tbl, std::string &err) {
    lines.clear(), extra_labels.clear();
    if (d.size() < 0x14) { err = "not a message file"; return false; }
    uint16_t sections = rd<uint16_t>(d.data(), d.size(), 0), n = rd<uint16_t>(d.data(), d.size(), 2);
    uint32_t so = rd<uint32_t>(d.data(), d.size(), 12);
    if (sections != 1 || so + 4 + 8ull * n > d.size()) { err = "not a message file"; return false; }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t off = rd<uint32_t>(d.data(), d.size(), so + 4 + 8 * i);
        uint16_t len = rd<uint16_t>(d.data(), d.size(), so + 8 + 8 * i), fl = rd<uint16_t>(d.data(), d.size(), so + 10 + 8 * i);
        if (so + off + 2ull * len > d.size()) { err = "message line past the file's end"; return false; }
        std::u16string u;
        uint16_t key = (uint16_t)(0x7C89 + 0x2983 * i);
        for (uint32_t k = 0; k < len; k++) {
            u += (char16_t)(rd<uint16_t>(d.data(), d.size(), so + off + 2 * k) ^ key);
            key = (uint16_t)((key << 3) | (key >> 13));
        }
        MsgLine l;
        l.flags = fl, l.length = len;
        l.text = msg_decode(u);
        lines.push_back(std::move(l));
    }
    if (tbl && tbl->size() >= 8 && !std::memcmp(tbl->data(), "AHTB", 4)) {
        uint32_t cnt = rd<uint32_t>(tbl->data(), tbl->size(), 4);
        size_t p = 8;
        for (uint32_t i = 0; i < cnt && p + 10 <= tbl->size(); i++) {
            uint64_t h = rd<uint64_t>(tbl->data(), tbl->size(), p);
            uint16_t ln = rd<uint16_t>(tbl->data(), tbl->size(), p + 8);
            if (p + 10 + ln > tbl->size()) break;
            std::string name((const char *)tbl->data() + p + 10, ln ? ln - 1 : 0);
            p += 10 + ln;
            if (i < lines.size()) lines[i].label = name, lines[i].hash = h;
            else extra_labels.emplace_back(h, name);
        }
    }
    return true;
}

Bytes MsgFile::write_dat() const {
    size_t n = lines.size();
    Bytes sec(4 + 8 * n, 0);
    for (size_t i = 0; i < n; i++) {
        while (sec.size() % 4) sec.push_back(0);
        std::u16string u = msg_encode(lines[i].text);
        u += (char16_t)0;
        while (u.size() < lines[i].length) u += (char16_t)0;
        uint32_t off = (uint32_t)sec.size();
        uint16_t len = (uint16_t)u.size(), fl = lines[i].flags;
        std::memcpy(&sec[4 + 8 * i], &off, 4), std::memcpy(&sec[8 + 8 * i], &len, 2), std::memcpy(&sec[10 + 8 * i], &fl, 2);
        uint16_t key = (uint16_t)(0x7C89 + 0x2983 * i);
        for (char16_t c : u) {
            uint16_t x = (uint16_t)c ^ key;
            sec.push_back((uint8_t)x), sec.push_back((uint8_t)(x >> 8));
            key = (uint16_t)((key << 3) | (key >> 13));
        }
    }
    while (sec.size() % 4) sec.push_back(0);
    uint32_t size = (uint32_t)sec.size();
    std::memcpy(&sec[0], &size, 4);
    Bytes out(0x10, 0);
    uint16_t one = 1, cnt = (uint16_t)n;
    uint32_t key0 = 0, so = 0x10;
    std::memcpy(&out[0], &one, 2), std::memcpy(&out[2], &cnt, 2), std::memcpy(&out[4], &size, 4), std::memcpy(&out[8], &key0, 4), std::memcpy(&out[12], &so, 4);
    out.insert(out.end(), sec.begin(), sec.end());
    return out;
}

Bytes MsgFile::write_tbl() const {
    Bytes out = {'A', 'H', 'T', 'B', 0, 0, 0, 0};
    uint32_t cnt = 0;
    auto put = [&](uint64_t h, const std::string &name) {
        if (!h) h = fnv(name);
        uint16_t ln = (uint16_t)(name.size() + 1);
        out.insert(out.end(), (uint8_t *)&h, (uint8_t *)&h + 8);
        out.insert(out.end(), (uint8_t *)&ln, (uint8_t *)&ln + 2);
        out.insert(out.end(), name.begin(), name.end());
        out.push_back(0);
        cnt++;
    };
    for (const MsgLine &l : lines) put(l.hash, l.label);
    for (auto &[h, n] : extra_labels) put(h, n);
    std::memcpy(&out[4], &cnt, 4);
    return out;
}

MsgStore &messages() {
    static MsgStore s;
    return s;
}

MsgFile *MsgStore::get(Game &g, const std::string &path) {
    auto it = files_.find(path);
    if (it == files_.end()) {
        Entry e;
        std::string tp = path.substr(0, path.size() - 4) + ".tbl";
        int fi = g.find(fnv1a64(path)), ti = g.find(fnv1a64(tp));
        // (both names known before reading: Game::read takes the mod's copy by path, and a .tbl without its name was
        // read from the game - a second msgadd then lost the first one's label)
        if ((fi >= 0 && g.files()[(size_t)fi].path.empty()) || (ti >= 0 && g.files()[(size_t)ti].path.empty())) {
            g.names().add(path), g.names().add(tp);
            g.refresh_names();
            fi = g.find(fnv1a64(path)), ti = g.find(fnv1a64(tp));
        }
        Bytes d, t;
        std::string err;
        if (fi >= 0 && g.read(g.files()[fi], d, err)) {
            bool has_t = ti >= 0 && g.read(g.files()[ti], t, err);
            e.ok = e.f.parse(d, has_t ? &t : nullptr, err);
        }
        it = files_.emplace(path, std::move(e)).first;
    }
    return it->second.ok ? &it->second.f : nullptr;
}

bool MsgStore::set(const std::string &path, size_t line, const std::string &text) {
    auto it = files_.find(path);
    if (it == files_.end() || !it->second.ok || line >= it->second.f.lines.size()) return false;
    it->second.f.lines[line].text = text;
    it->second.dirty = true;
    return true;
}

std::string MsgStore::text(const std::string &path, size_t line) const {
    auto it = files_.find(path);
    return it == files_.end() || !it->second.ok || line >= it->second.f.lines.size() ? std::string() : it->second.f.lines[line].text;
}

bool MsgStore::add_line(Game &g, const std::string &path, const std::string &label, const std::string &text, uint16_t flags) {
    if (!get(g, path)) return false;
    Entry &e = files_[path];
    MsgLine l;
    l.label = label, l.text = text, l.flags = flags;  // (flags: like the line it's made from)
    for (unsigned char c : label) l.hash = (l.hash ? l.hash : 0xcbf29ce484222645ull), l.hash = (l.hash ^ c) * 0x100000001b3ull;  // (its label's FNV-1a 64: found by it at once)
    e.f.lines.push_back(l);
    e.dirty = e.labels = true;
    return true;
}

bool MsgStore::remove_line(const std::string &path, const std::string &label) {
    auto it = files_.find(path);
    if (it == files_.end()) return false;
    int i = it->second.f.find(label);
    if (i < 0) return false;
    it->second.f.lines.erase(it->second.f.lines.begin() + i);
    it->second.dirty = it->second.labels = true;
    return true;
}

bool MsgStore::dirty() const {
    for (auto &[p, e] : files_) if (e.dirty) return true;
    return false;
}

bool MsgStore::save(Game &g, std::string &err) {
    for (auto &[p, e] : files_) {
        if (!e.dirty) continue;
        int fi = g.find(fnv1a64(p));
        if (fi < 0) { err = "no file " + p; return false; }
        g.names().add(p);
        g.refresh_names();
        if (!g.write_mod(g.files()[fi], e.f.write_dat(), err)) return false;
        if (e.labels) {  // (lines added: their labels too)
            std::string tp = p.substr(0, p.size() - 4) + ".tbl";
            int ti = g.find(fnv1a64(tp));
            if (ti < 0) { err = "no file " + tp; return false; }
            g.names().add(tp);
            g.refresh_names();
            if (!g.write_mod(g.files()[ti], e.f.write_tbl(), err)) return false;
            e.labels = false;
        }
        e.dirty = false;
    }
    return true;
}

int MsgFile::find(const std::string &label) const {
    for (size_t i = 0; i < lines.size(); i++) if (lines[i].label == label) return (int)i;
    return -1;
}

std::string speaker_tag(Game &g, uint64_t name_label) {
    MsgFile *m = name_label ? messages().get(g, "bin/message/English/common/namelist.dat") : nullptr;
    int i = m ? m->find(name_label) : -1;
    if (i < 0) return "";
    char b[32];
    std::snprintf(b, sizeof b, "[VAR 0114 %04X]", i);
    return b;
}

int MsgFile::find(uint64_t hash) const {
    for (size_t i = 0; i < lines.size(); i++) if (lines[i].hash == hash) return (int)i;
    return -1;
}

}  // namespace ls
