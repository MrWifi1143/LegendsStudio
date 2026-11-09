#include "texpack.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>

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

}  // namespace ls
