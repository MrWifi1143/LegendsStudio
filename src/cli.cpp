// legends-studio-cli: the editor's file system from the command line (checks, scripting).
//   legends-studio-cli <romfs> info                 game, files, named files
//   legends-studio-cli <romfs> ls [filter]          files (path or #hash, size, compression)
//   legends-studio-cli <romfs> cat <path|#hash> <out>
//   legends-studio-cli <romfs> names <list.txt>     load a hash list, print how many it named
//   legends-studio-cli <romfs> discover <out.txt>   read every file for the paths it names; save the names found
// --oodle <library>: the user's Oodle library for Oodle-compressed files; --recomp <folder>: the Z-A recomp's folder,
// whose game code decodes them instead.
#include <cstdio>
#include <cstring>
#include <string>

#include "vfs/game.h"

using namespace ls;

int main(int argc, char **argv) {
    std::string oodle, recomp;
    int a = 1;
    for (;;) {
        if (a + 1 < argc && !std::strcmp(argv[a], "--oodle")) oodle = argv[a + 1], a += 2;
        else if (a + 1 < argc && !std::strcmp(argv[a], "--recomp")) recomp = argv[a + 1], a += 2;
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
    } else if (cmd == "discover" && argc - a > 2) {
        g.names().load_list(argv[a + 2]);
        size_t found = 0, read = 0, failed = 0;
        for (const FileRef &f : g.files()) {
            Bytes b;
            if (!g.read(f, b, err)) { failed++; continue; }
            read++;
            found += g.names().discover(b.data(), b.size(), [&](uint64_t h) { return g.has_hash(h); });
            if (read % 20000 == 0) std::fprintf(stderr, "%zu read, %zu names\n", read, found);
        }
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
