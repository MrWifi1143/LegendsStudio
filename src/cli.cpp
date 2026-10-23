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
#include <algorithm>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "fb/inspect.h"
#include "fb/reflection.h"
#include "formats/level.h"
#include "formats/model.h"
#include "formats/scene.h"
#include "vfs/game.h"

using namespace ls;

static std::string names_default_pla() {
    const char *x = std::getenv("XDG_CONFIG_HOME"), *h = std::getenv("HOME");
    return (x && *x ? std::string(x) : std::string(h ? h : ".") + "/.config") + "/LegendsStudio/names_pla.txt";
}

static std::string names_default() {  // (the editor's remembered names, if any)
    const char *x = std::getenv("XDG_CONFIG_HOME"), *h = std::getenv("HOME");
    return (x && *x ? std::string(x) : std::string(h ? h : ".") + "/.config") + "/LegendsStudio/names_za.txt";  // (Z-A)
}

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
        int fi = want[0] == '#' ? g.find(std::strtoull(want.c_str() + 1, nullptr, 16)) : g.find(fnv1a64(want));
        if (fi < 0) { std::fprintf(stderr, "no such file\n"); return 1; }
        Bytes b;
        if (!g.read(g.files()[fi], b, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (!write_file(argv[a + 3], b.data(), b.size())) { std::fprintf(stderr, "can't write %s\n", argv[a + 3]); return 1; }
        std::printf("%zu bytes\n", b.size());
    } else if (cmd == "tree" && argc - a > 2) {  // tree <path|#hash|local file>: the schema-less FlatBuffer view
        std::string want = argv[a + 2];
        Bytes b;
        int fi = want[0] == '#' ? g.find(std::strtoull(want.c_str() + 1, nullptr, 16)) : g.find(fnv1a64(want));
        if (fi >= 0 ? !g.read(g.files()[fi], b, err) : !read_file(want, b)) { std::fprintf(stderr, "can't read %s %s\n", want.c_str(), err.c_str()); return 1; }
        struct P {
            static void out(const fb::Node &n, int d) {
                std::printf("%*s%s: %s\n", d * 2, "", n.label.c_str(), n.value.c_str());
                for (const fb::Node &k : n.kids) out(k, d + 1);
            }
        };
        P::out(fb::inspect(b.data(), b.size(), 8, 6), 0);
    } else if (cmd == "grep" && argc - a > 2) {  // grep <text> [<path>]: files containing text (only <path>'s pack when given)
        std::string text = argv[a + 2];
        int near = argc - a > 3 ? g.find(fnv1a64(argv[a + 3])) : -1;
        g.names().load_list(names_default());
        g.refresh_names();
        for (int i : g.read_order()) {
            const FileRef &f = g.files()[i];
            if (near >= 0 && (f.pack != g.files()[near].pack || f.container != g.files()[near].container)) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            if (std::search(b.begin(), b.end(), text.begin(), text.end()) != b.end()) std::printf("%s\n", g.display_name(f).c_str());
        }
    } else if (cmd == "scene" && argc - a > 2) {  // scene <path|#hash|file> [entries]: a .trscn's entries and their data
        std::string want = argv[a + 2];
        size_t maxn = argc - a > 3 ? (size_t)std::atol(argv[a + 3]) : 20;
        Bytes b;
        int fi = want[0] == '#' ? g.find(std::strtoull(want.c_str() + 1, nullptr, 16)) : g.find(fnv1a64(want));
        if (fi >= 0 ? !g.read(g.files()[fi], b, err) : !read_file(want, b)) { std::fprintf(stderr, "can't read %s\n", want.c_str()); return 1; }
        Scene sc;
        if (!sc.parse(b, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("scene %s: %zu entries\n", sc.name.c_str(), sc.entries.size());
        size_t shown = 0;
        struct P {
            static void node(const fb::Node &n, int d) {
                std::printf("%*s%s: %s\n", d * 2, "", n.label.c_str(), n.value.c_str());
                for (const fb::Node &k : n.kids) node(k, d + 1);
            }
            static void out(const Bytes &b, const SceneEntry &e, int d, size_t &shown, size_t maxn) {
                if (shown++ >= maxn) return;
                std::printf("%*s[%s] id %016llx, %zu bytes\n", d * 2, "", e.type.c_str(), (unsigned long long)e.id, e.size);
                if (e.size) {
                    fb::Node n = fb::inspect(b.data() + e.data, e.size, 3, 4);
                    for (const fb::Node &k : n.kids) node(k, d + 2);
                }
                for (const SceneEntry &k : e.kids) out(b, k, d + 1, shown, maxn);
            }
        };
        for (const SceneEntry &e : sc.entries) P::out(b, e, 1, shown, maxn);
    } else if (cmd == "level" && argc - a > 2) {  // level <scene.trscn>: its objects, models read, and what can move
        Level lv;
        if (g.kind() == GameKind::Arceus) {
            g.names().load_list(names_default_pla());
            g.refresh_names();
        }
        if (g.kind() == GameKind::Arceus ? !lv.load_area(g, argv[a + 2], err) : !lv.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::map<std::string, int> types;
        int movable = 0;
        for (const LevelObject &o : lv.objects) types[o.type]++, movable += o.kind != PlaceKind::None;
        std::printf("%zu objects (%d movable), %zu models, %zu files\n", lv.objects.size(), movable, lv.models.size(), lv.files.size());
        for (auto &t : types) std::printf("  %s: %d\n", t.first.c_str(), t.second);
        size_t ok = 0, tris = 0;
        for (const std::string &m : lv.models) {
            Model md;
            if (m[0] == '@') { ok++, tris += lv.inline_models[std::stoi(m.substr(1))].idx.size() / 3; continue; }
            if (load_model(g, m, md, err)) {
                ok++, tris += md.idx.size() / 3;
                if (std::getenv("LS_MATERIALS")) {
                    std::printf("  %s: %.0fx%.0fx%.0f m\n", m.c_str(), md.hi[0] - md.lo[0], md.hi[1] - md.lo[1], md.hi[2] - md.lo[2]);
                    for (const MeshPart &p : md.parts) std::printf("      %-40s %u tris\n", p.material.c_str(), p.count / 3);
                }
            }
            else if (ok < 3) std::printf("  model %s: %s\n", m.c_str(), err.c_str());
        }
        std::printf("models read: %zu of %zu, %zu triangles\n", ok, lv.models.size(), tris);
        for (size_t i = 0; i < lv.objects.size() && i < 8; i++) {
            const LevelObject &o = lv.objects[i];
            std::printf("  %-40s %-14s at %8.2f %8.2f %8.2f  %s\n", o.name.c_str(), o.type.c_str(), o.world[12], o.world[13], o.world[14], o.model.c_str());
        }
        for (size_t i = 0; i < lv.warnings.size() && i < 5; i++) std::printf("  warning: %s\n", lv.warnings[i].c_str());
    } else if (cmd == "move" && argc - a > 6) {  // --mod <dir> move <scene | Arceus area> <name part> dx dy dz
        Level lv;
        if (g.kind() == GameKind::Arceus) { g.names().load_list(names_default_pla()); g.refresh_names(); }
        if (g.kind() == GameKind::Arceus ? !lv.load_area(g, argv[a + 2], err) : !lv.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string part = argv[a + 3];
        float d[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
        int moved = 0;
        for (size_t i = 0; i < lv.objects.size(); i++) {
            LevelObject &o = lv.objects[i];
            if (o.owner != (int)i || o.kind == PlaceKind::None || o.name.find(part) == std::string::npos) continue;
            float m[16];
            std::memcpy(m, o.world, 64);
            for (int c = 0; c < 3; c++) m[12 + c] += d[c];
            lv.set_world((int)i, m);
            moved++;
        }
        int saved = 0;
        for (LevelFile &f : lv.files) {
            if (!f.dirty) continue;
            g.names().add(f.path);
            g.refresh_names();
            int fi = g.find(fnv1a64(f.path));
            if (fi < 0 || !g.write_mod(g.files()[fi], f.data, err)) { std::fprintf(stderr, "%s: %s\n", f.path.c_str(), err.c_str()); return 1; }
            saved++;
        }
        std::printf("%d objects moved, %d files saved into %s\n", moved, saved, g.mod().c_str());
    } else if (cmd == "put" && argc - a > 2) {  // --mod <dir> put <path>...: game files copied into the mod as they are
        for (int k = a + 2; k < argc; k++) {
            std::string p = argv[k];
            int fi = g.find(fnv1a64(p));
            Bytes b;
            if (fi < 0 || !g.read(g.files()[fi], b, err)) { std::fprintf(stderr, "%s: %s\n", p.c_str(), fi < 0 ? "no such file" : err.c_str()); return 1; }
            g.names().add(p);
            g.refresh_names();
            if (!g.write_mod(g.files()[fi], b, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s (%zu bytes) into the mod\n", p.c_str(), b.size());
        }
    } else if (cmd == "model" && argc - a > 2) {  // model <path.trmdl>: what the level view reads of it
        g.names().load_list(names_default());
        Model md;
        if (!load_model(g, argv[a + 2], md, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%zu vertices, %zu triangles, %zu parts, %.1f x %.1f x %.1f\n", md.pos.size() / 3, md.idx.size() / 3, md.parts.size(),
                    md.hi[0] - md.lo[0], md.hi[1] - md.lo[1], md.hi[2] - md.lo[2]);
        for (const MeshPart &p : md.parts) std::printf("  %s: %u triangles\n", p.material.c_str(), p.count / 3);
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
        g.refresh_names();
        n += g.follow_scenes();
        n += g.names().expand([&](uint64_t h) { return g.has_hash(h); });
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
        g.refresh_names();
        found += g.follow_scenes();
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
