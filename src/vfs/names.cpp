#include "names.h"

#include <cctype>
#include <cstdio>
#include <fstream>

namespace ls {

void Names::add(const std::string &path) {
    if (!path.empty()) map_.emplace(fnv1a64(path), path);
}

static bool path_char(uint8_t c) { return std::isalnum(c) || c == '_' || c == '/' || c == '.' || c == '-'; }

size_t Names::discover(const uint8_t *d, size_t n, const std::function<bool(uint64_t)> &known) {
    size_t found = 0;
    for (size_t i = 0; i < n;) {
        if (!path_char(d[i])) { i++; continue; }
        size_t j = i;
        while (j < n && path_char(d[j])) j++;
        size_t len = j - i;
        if (len >= 5 && len < 512) {
            std::string s((const char *)d + i, len);
            while (!s.empty() && (s[0] == '/' || s[0] == '.')) s.erase(0, 1);  // ("./x", "/x")
            if (s.rfind("romfs/", 0) == 0) s.erase(0, 6);
            size_t dot = s.rfind('.'), slash = s.find('/');
            if (dot != std::string::npos && slash != std::string::npos && dot > slash) {
                uint64_t h = fnv1a64(s);
                if (!map_.count(h) && known(h)) map_.emplace(h, s), found++;
            } else if (slash != std::string::npos && s.back() != '/') {  // (the game's code names tables without their extension)
                for (const char *e : {".bin", ".bfbs", ".trscn", ".trsot", ".trmdl", ".trpfs", ".blua", ".dat"}) {
                    std::string c = s + e;
                    uint64_t h = fnv1a64(c);
                    if (!map_.count(h) && known(h)) map_.emplace(h, c), found++;
                }
            }
        }
        i = j;
    }
    return found;
}

size_t Names::expand(const std::function<bool(uint64_t)> &known) {
    static const char *const exts[] = {"bin", "bfbs", "trmdl", "trmsh", "trmbf", "trmtr", "trmmt", "trskl", "tranm", "trpokecfg",
                                       "bntx", "trscn", "trsot", "trsog", "trins", "trtrr", "tracn", "tracs", "tracr", "tracp",
                                       "trcma", "trabt", "trabb", "trlgt", "trsha", "trtch", "trefc", "trpmcatalog", "dat", "tbl",
                                       "json", "txt", "blua", "lua", "ptcl", "bfres", "trpak"};
    size_t total = 0;
    for (size_t added = 1; added;) {
        added = 0;
        std::vector<std::string> paths;
        paths.reserve(map_.size());
        for (const auto &kv : map_) paths.push_back(kv.second);
        for (const std::string &p : paths) {
            // a folder named "x_" holds the scene "x_/x_0.trscn" (and a template "x_/x_0.trsot"): Z-A's rule
            for (size_t sl = p.find('/'); sl != std::string::npos; sl = p.find('/', sl + 1)) {
                if (sl == 0 || p[sl - 1] != '_') continue;
                size_t st = p.rfind('/', sl - 1);
                std::string dir = p.substr(0, sl), base = p.substr(st == std::string::npos ? 0 : st + 1, sl - (st == std::string::npos ? 0 : st + 1));
                for (const char *e : {"0.trscn", "0.trsot"}) {
                    std::string c = dir + "/" + base + e;
                    uint64_t h = fnv1a64(c);
                    if (!map_.count(h) && known(h)) map_.emplace(h, c), added++;
                }
            }
            size_t dot = p.rfind('.'), slash = p.rfind('/');
            if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) continue;
            std::string stem = p.substr(0, dot + 1);
            for (const char *e : exts) {
                std::string c = stem + e;
                uint64_t h = fnv1a64(c);
                if (!map_.count(h) && known(h)) map_.emplace(h, c), added++;
            }
        }
        total += added;
    }
    return total;
}

size_t Names::load_list(const std::string &file) {
    std::ifstream in(file);
    size_t n = 0;
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t sp = line.find_first_of(" \t");
        std::string path = line;
        if (sp != std::string::npos) {  // "<hash> <path>": the path is what counts (the hash is recomputed)
            std::string first = line.substr(0, sp);
            bool hex = first.size() >= 8;
            for (char c : first) hex &= std::isxdigit((unsigned char)c) || c == 'x' || c == 'X';
            if (hex) path = line.substr(line.find_first_not_of(" \t", sp));
        }
        size_t before = map_.size();
        add(path);
        n += map_.size() > before;
    }
    return n;
}

bool Names::save(const std::string &file) const {
    FILE *f = std::fopen((file + ".tmp").c_str(), "w");
    if (!f) return false;
    for (const auto &kv : map_) std::fprintf(f, "%s\n", kv.second.c_str());
    bool ok = std::fclose(f) == 0;
    return ok && std::rename((file + ".tmp").c_str(), file.c_str()) == 0;
}

}  // namespace ls
