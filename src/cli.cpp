// legends-studio-cli: the editor's file system from the command line (checks, scripting).
//   legends-studio-cli <romfs> info                 game, files, named files
//   legends-studio-cli <romfs> ls [filter]          files (path or #hash, size, compression)
//   legends-studio-cli <romfs> cat <path|#hash> <out>
//   legends-studio-cli <romfs> names <list.txt>     load a hash list, print how many it named
//   legends-studio-cli <romfs> discover <out.txt>   read every file for the paths it names; save the names found
//   legends-studio-cli <romfs> dump <path.bin> [max]  a table decoded with its .bfbs schema
//   legends-studio-cli --mod <mod romfs> <romfs> set <path.bin> <Field.Field...> <value>   a table value into the mod
//   legends-studio-cli <romfs> expand <names.txt>   only the extension pass over a saved name list
// --oodle <library>: the user's Oodle library for Oodle-compressed files; --recomp <folder>: the Z-A recomp's folder,
// whose game code decodes them instead.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "fb/reflection.h"
#include "vfs/game.h"

using namespace ls;

int main(int argc, char **argv) {
    std::string oodle, recomp, mod;
    int a = 1;
    for (;;) {
        if (a + 1 < argc && !std::strcmp(argv[a], "--oodle")) oodle = argv[a + 1], a += 2;
        else if (a + 1 < argc && !std::strcmp(argv[a], "--recomp")) recomp = argv[a + 1], a += 2;
        else if (a + 1 < argc && !std::strcmp(argv[a], "--mod")) mod = argv[a + 1], a += 2;
        else break;
    }
    if (argc - a < 2) {
        std::fprintf(stderr, "usage: %s [--oodle lib] [--recomp dir] <romfs> info|ls|cat|names ...\n", argv[0]);
        return 2;
    }
    std::string err;
    if (!oodle.empty() && !oodle_load(oodle, err)) std::fprintf(stderr, "%s\n", err.c_str());
    if (!recomp.empty() && !oodle_server_start(recomp, err)) std::fprintf(stderr, "%s\n", err.c_str());
    Game g;
    if (!g.open(argv[a], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (!mod.empty()) g.set_mod(mod);
    std::string cmd = argv[a + 1];
    if (cmd == "info") {
        size_t named = 0;
        for (const FileRef &f : g.files()) named += !f.path.empty();
        std::printf("%s: %zu files, %zu named\n", game_title(g.kind()), g.files().size(), named);
    } else if (cmd == "ls") {
        const char *filt = argc - a > 2 ? argv[a + 2] : nullptr;
        for (const FileRef &f : g.files()) {
            std::string n = g.display_name(f);
            if (filt && n.find(filt) == std::string::npos) continue;
            std::printf("%s\n", n.c_str());
        }
    } else if (cmd == "cat" && argc - a > 3) {
        std::string want = argv[a + 2];
        for (const FileRef &f : g.files()) {
            if (want != f.path && want != "#" + hex64(f.hash)) continue;
            Bytes b;
            if (!g.read(f, b, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            if (!write_file(argv[a + 3], b.data(), b.size())) { std::fprintf(stderr, "can't write %s\n", argv[a + 3]); return 1; }
            std::printf("%zu bytes\n", b.size());
            return 0;
        }
        std::fprintf(stderr, "no such file\n");
        return 1;
    } else if (cmd == "names" && argc - a > 2) {
        std::printf("%zu names loaded\n", g.names().load_list(argv[a + 2]));
        g.refresh_names();
        size_t named = 0;
        for (const FileRef &f : g.files()) named += !f.path.empty();
        std::printf("%zu of %zu files named\n", named, g.files().size());
    } else if (cmd == "scan" && argc - a > 3) {  // scan <names.txt> <any file>: paths named in that file (e.g. the game's code)
        g.names().load_list(argv[a + 2]);
        Bytes b;
        if (!read_file(argv[a + 3], b)) { std::fprintf(stderr, "can't read %s\n", argv[a + 3]); return 1; }
        size_t n = g.names().discover(b.data(), b.size(), [&](uint64_t h) { return g.has_hash(h); });
        n += g.names().expand([&](uint64_t h) { return g.has_hash(h); });
        g.names().save(argv[a + 2]);
        std::printf("%zu new names (%zu in the list)\n", n, g.names().size());
    } else if (cmd == "dump" && argc - a > 2) {
        std::string path = argv[a + 2];
        size_t maxn = argc - a > 3 ? (size_t)std::atol(argv[a + 3]) : 3;
        int fi = g.find(fnv1a64(path)), si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        if (fi < 0 || si < 0) { std::fprintf(stderr, "no such file, or no .bfbs beside it\n"); return 1; }
        Bytes d, sb;
        fb::Schema sc;
        if (!g.read(g.files()[fi], d, err) || !g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        fb::Value v = fb::decode(sc, d.data(), d.size(), maxn);
        struct P {
            static void out(const fb::Value &v, int depth) {
                std::printf("%*s%s: %s %s\n", depth * 2, "", v.name.c_str(), v.type.c_str(), v.text.c_str());
                for (const fb::Value &k : v.kids) out(k, depth + 1);
            }
        };
        P::out(v, 0);
    } else if (cmd == "set" && argc - a > 4) {
        std::string path = argv[a + 2], field = argv[a + 3], value = argv[a + 4];
        g.names().add(path);
        g.refresh_names();
        int fi = g.find(fnv1a64(path)), si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        if (fi < 0 || si < 0) { std::fprintf(stderr, "no such file, or no .bfbs beside it\n"); return 1; }
        Bytes d, sb;
        fb::Schema sc;
        if (!g.read(g.files()[fi], d, err) || !g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        fb::Value v = fb::decode(sc, d.data(), d.size());
        const fb::Value *cur = &v;
        for (size_t s0 = 0; s0 <= field.size();) {  // Field.Field.[3].Field
            size_t dot = field.find('.', s0);
            std::string part = field.substr(s0, dot == std::string::npos ? std::string::npos : dot - s0);
            const fb::Value *next = nullptr;
            for (const fb::Value &k : cur->kids) if (k.name == part) next = &k;
            if (!next) { std::fprintf(stderr, "no field %s\n", part.c_str()); return 1; }
            cur = next;
            if (dot == std::string::npos) break;
            s0 = dot + 1;
        }
        if (cur->pos < 0 || !fb::scalar_parse(cur->scalar, value, d.data() + cur->pos)) {
            std::fprintf(stderr, "%s: not a value this file holds, or %s is not a %s\n", field.c_str(), value.c_str(), fb::base_type_name(cur->scalar));
            return 1;
        }
        if (!g.write_mod(g.files()[fi], d, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s = %s (was %s), saved into %s\n", field.c_str(), value.c_str(), cur->text.c_str(), g.mod().c_str());
    } else if (cmd == "expand" && argc - a > 2) {
        g.names().load_list(argv[a + 2]);
        size_t n = g.names().expand([&](uint64_t h) { return g.has_hash(h); });
        g.names().save(argv[a + 2]);
        std::printf("%zu new names (%zu in the list)\n", n, g.names().size());
    } else if (cmd == "discover" && argc - a > 2) {
        g.names().load_list(argv[a + 2]);
        size_t found = 0, read = 0, failed = 0;
        for (int i : g.read_order()) {
            const FileRef &f = g.files()[i];
            Bytes b;
            if (!g.read(f, b, err)) {
                if (failed++ < 3) std::fprintf(stderr, "#%s (pack %u): %s\n", hex64(f.hash).c_str(), f.pack, err.c_str());
                continue;
            }
            read++;
            found += g.names().discover(b.data(), b.size(), [&](uint64_t h) { return g.has_hash(h); });
            if (read % 20000 == 0) std::fprintf(stderr, "%zu read, %zu names\n", read, found);
        }
        found += g.names().expand([&](uint64_t h) { return g.has_hash(h); });
        g.names().save(argv[a + 2]);
        g.refresh_names();
        size_t named = 0;
        for (const FileRef &f : g.files()) named += !f.path.empty();
        std::printf("%zu read, %zu unreadable, %zu new names; %zu of %zu files named\n", read, failed, found, named, g.files().size());
    } else {
        std::fprintf(stderr, "unknown command\n");
        return 2;
    }
    return 0;
}
