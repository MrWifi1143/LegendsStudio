#include <cstdarg>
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
#include <functional>
#include <map>
#include <set>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "fb/doc.h"
#include "fb/flatbuf.h"
#include "fb/grow.h"
#include "fb/inspect.h"
#include "fb/reflection.h"
#include "formats/bflyt.h"
#include "formats/material.h"
#include "formats/level.h"
#include "formats/foliage.h"
#include "formats/outfits.h"
namespace ls { bool za_trmmt_roundtrip(const Bytes &in, Bytes &out); }
#include "formats/gltf.h"
#include "formats/importer.h"
#include "formats/message.h"
#include "formats/meshio.h"
#include "formats/navmesh.h"
#include "formats/havokcol.h"
#include "formats/hknav.h"
#include "formats/navgen.h"
#include "formats/pla_areas.h"
#include "formats/npc.h"
#include "formats/places.h"
#include "formats/pokemon.h"
#include "formats/questnative.h"
#include "formats/quests.h"
#include "formats/questdef.h"
#include "formats/za_questbin.h"
#include "formats/terrain.h"
#include "formats/texpack.h"
#include "formats/texture.h"
#include "formats/bc6h.h"
#include "formats/lightbake.h"
#include "formats/model.h"
#include "formats/arceus_tables.h"
#include "formats/events.h"
#include "formats/za_events.h"
#include "formats/evrun.h"
#include "formats/luadec.h"
#include "formats/bseq.h"
#include "formats/trtml.h"
#include "formats/za_evrun.h"
#include "formats/lua54c.h"
#include "formats/luadec54.h"
#include "vfs/installs.h"
#include "vfs/nso.h"
#include "formats/za_lua.h"
#include "formats/za_save.h"
#include "formats/scene.h"
#include "formats/skeleton.h"
#include "formats/rig.h"
#include "fb/raw.h"
#include "core/json.h"
#include "formats/interior.h"
#include "vfs/game.h"
#include "vfs/gfpak.h"

using namespace ls;

static std::string lower_copy(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Arceus: who an NPC ("area00_npc_guard_entrance") is, for its lines' name box: its namelist label hash (its area's
// npc.bin entry's, else its character's; 0 not found)
static uint64_t npc_speaker(Game &g, const std::string &npc) {
    std::string err;
    if (!npc_data().loaded()) npc_data().load(g, err);
    size_t k = npc.find("_npc");
    int fi = k == std::string::npos ? -1 : g.find(fnv1a64("bin/field/param/placement/ha_" + npc.substr(0, k) + "/npc/npc.bin"));
    Bytes d;
    if (fi < 0 || !g.read(g.files()[fi], d, err)) return 0;
    fb::Vec v = fb::Table::root(fb::Buf{d.data(), d.size()}).vec(0);
    for (uint32_t i = 0; i < v.count && v.fits(4); i++)
        if (fb::Table t = v.table(i); std::string(t.string(0)) == npc) return npc_data().arceus_speaker(t.scalar<uint64_t>(3), t.scalar<uint64_t>(2));
    return 0;
}

static std::string config_dir() {  // (the editor's folder, as app/settings.cpp has it: %APPDATA% on Windows)
#ifdef _WIN32
    const char *b = std::getenv("APPDATA");
    return std::string(b ? b : ".") + "/LegendsStudio";
#else
    const char *x = std::getenv("XDG_CONFIG_HOME"), *h = std::getenv("HOME");
    return (x && *x ? std::string(x) : std::string(h ? h : ".") + "/.config") + "/LegendsStudio";
#endif
}

static std::string names_default_pla() { return config_dir() + "/names_pla.txt"; }

static std::string names_default() { return config_dir() + "/names_za.txt"; }  // (the editor's remembered names, if any: Z-A)


// (zaevrun) a host that prints what the event does, its waits answered after a few frames
struct PrintHost : EvHost {
    long frame = 0;
    std::map<std::string, long> walk_until;
    long cam_until = 0, fade_until = 0;
    bool line = false;
    std::map<std::string, int> notes;
    bool quiet = false;
    void p(const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (quiet) return;
        va_list ap;
        va_start(ap, fmt);
        std::printf("%5ld  ", frame);
        std::vprintf(fmt, ap);
        std::printf("\n");
        va_end(ap);
    }
    void place(const std::string &o, const float q[3], float yaw, bool hy) override { p("place %s at %.2f %.2f %.2f%s%.1f", o.c_str(), q[0], q[1], q[2], hy ? " facing " : "", hy ? yaw : 0.f); }
    void move(const std::string &o, const float q[3], bool run) override { p("%s %s to %.2f %.2f %.2f", o.c_str(), run ? "runs" : "walks", q[0], q[1], q[2]); walk_until[o] = frame + 45; }
    bool moving(const std::string &o) override { return walk_until.count(o) && walk_until[o] > frame; }
    void turn(const std::string &o, float yaw) override { p("turn %s to %.1f", o.c_str(), yaw); }
    void look_at(const std::string &o, const std::string &t) override { p("%s turns to %s", o.c_str(), t.c_str()); }
    void visible(const std::string &o, bool on) override { p("%s %s", on ? "show" : "hide", o.c_str()); }
    void create(const std::string &o, bool, const std::string &m, const float *, float) override { p("create %s (%s)", o.c_str(), m.c_str()); }
    void remove(const std::string &o) override { p("remove %s", o.c_str()); }
    void camera(int frames, const float e[3], const float t[3]) override { p("camera over %d frames: eye %.2f %.2f %.2f -> %.2f %.2f %.2f", frames, e[0], e[1], e[2], t[0], t[1], t[2]); cam_until = frame + frames; }
    bool camera_moving() override { return cam_until > frame; }
    void camera_end() override { p("camera end"); }
    void say(const std::string &w, const std::string &l) override { say_in(w, l, ""); }
    void say_in(const std::string &w, const std::string &l, const std::string &f) override { p("say %s: %s (%s)", w.c_str(), l.c_str(), f.c_str()); line = true; }
    bool waiting_for_key() override { bool w = line; line = false; return w; }
    void close_message() override { p("message closed"); }
    void fade(bool out, int frames) override { p("fade %s over %d frames", out ? "out" : "in", frames); fade_until = frame + frames; }
    bool fading() override { return fade_until > frame; }
    void note(const std::string &w) override { notes[w]++; }
};

int main(int argc, char **argv) {
    std::string oodle, recomp, mod;
    int a = 1;
    for (;;) {
        if (a + 1 < argc && !std::strcmp(argv[a], "--oodle")) oodle = argv[a + 1], a += 2;
        else if (a + 1 < argc && !std::strcmp(argv[a], "--recomp")) recomp = argv[a + 1], a += 2;
        else if (a + 1 < argc && !std::strcmp(argv[a], "--mod")) mod = argv[a + 1], a += 2;
        else break;
    }
    if (argc - a >= 1 && !std::strcmp(argv[a], "setup")) {  // setup [probe] [folder...]: the recomps found (the setup guide's scan)
        bool probe = argc - a > 1 && !std::strcmp(argv[a + 1], "probe");
        std::vector<std::string> extra(argv + a + 1 + probe, argv + argc);
        for (const RecompInstall &r : find_recomp_installs(extra)) {
            std::printf("%s  [%s] %s\n  program: %s\n  game files: %s\n", r.root.c_str(), r.game == 0 ? "Z-A" : r.game == 1 ? "Arceus" : "?",
                        r.how.c_str(), r.exe.empty() ? "(none)" : r.exe.c_str(), r.romfs.empty() ? "(not set up)" : r.romfs.c_str());
            if (probe && !r.romfs.empty()) {
                std::string e;
                bool ok = oodle_server_probe(r.root, r.exe, e);
                std::printf("  Oodle decoder: %s\n", ok ? "OK" : e.c_str());
            }
        }
        for (auto &[path, g] : find_recomp_appimages()) std::printf("AppImage: %s [%s]\n", path.c_str(), g == 0 ? "Z-A" : "Arceus");
        return 0;
    }
    if (argc - a < 2) {
        std::fprintf(stderr, "usage: %s [--oodle lib] [--recomp dir] <romfs> info|ls|cat|names ...\n", argv[0]);
        return 2;
    }
    if (!std::strcmp(argv[a], "texpackbuild")) {  // texpackbuild <pack folder> [threads]: its PNGs as GPU-ready .dds (formats/texpack.h)
        TexBuildStats st;
        std::string e;
        if (!texpack_build(argv[a + 1], argc - a > 2 ? std::atoi(argv[a + 2]) : 0, st,
                           [](long d, long n) { std::printf("  %ld / %ld\n", d, n), std::fflush(stdout); }, e)) {
            std::fprintf(stderr, "%s\n", e.c_str());
            return 1;
        }
        std::printf("%ld textures compressed, %ld up to date, %ld failed\n", st.done, st.kept, st.failed);
        return st.failed && !st.done ? 1 : 0;
    }
    if (!std::strcmp(argv[a], "zasave")) {  // zasave <save main> [place <level> x y z yaw] [get <name>]: Z-A's save (no game files needed)
        Bytes f;
        std::string e;
        ZaSave sv;
        if (!read_file(argv[a + 1], f) || !sv.load(f, e)) { std::fprintf(stderr, "%s: %s\n", argv[a + 1], e.empty() ? "can't read" : e.c_str()); return 1; }
        std::string lv;
        float p[3], yaw;
        if (argc - a > 7 && !std::strcmp(argv[a + 2], "place")) {
            float to[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
            if (!sv.set_place(argv[a + 3], to, (float)std::atof(argv[a + 7]))) { std::fprintf(stderr, "no place block / bad level id\n"); return 1; }
            Bytes out = sv.write();
            if (!write_file(argv[a + 1], out.data(), out.size())) { std::fprintf(stderr, "can't write %s\n", argv[a + 1]); return 1; }
        }
        for (int i = a + 2; i + 1 < argc; i++)  // (... get <name>: a flag's or work's value)
            if (!std::strcmp(argv[i], "get")) {
                uint64_t v = 0;
                if (sv.named(argv[i + 1], v)) std::printf("%s = %llu\n", argv[i + 1], (unsigned long long)v);
                else std::printf("%s: not in the save\n", argv[i + 1]);
            }
        Bytes again = sv.write();
        std::printf("%zu blocks, written back %s\n", sv.blocks.size(), again == f || argc - a > 7 ? "identical" : "DIFFERENT");
        if (sv.place(lv, p, yaw)) std::printf("place: %s at %.2f %.2f %.2f facing %.1f\n", lv.c_str(), p[0], p[1], p[2], yaw);
        return 0;
    }
    std::string err;
    if (!oodle.empty() && !oodle_load(oodle, err)) std::fprintf(stderr, "%s\n", err.c_str());
    if (!recomp.empty() && !oodle_server_start(recomp, err)) std::fprintf(stderr, "%s\n", err.c_str());
    Game g;
    if (!g.open(argv[a], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (!mod.empty()) g.set_mod(mod);
    if (recomp.empty() && oodle.empty()) {  // (no --recomp: the editor's recomp folder for this game, as the GUI uses it)
        std::ifstream in(config_dir() + "/settings.ini");
        const char *want = g.kind() == GameKind::Arceus ? "recomp_pla" : "recomp_za";
        for (std::string line; std::getline(in, line);) {
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, line.find_last_not_of(" ", eq - 1) + 1), v = line.substr(eq + 1);
            v.erase(0, v.find_first_not_of(' '));
            if (k == want && !v.empty()) recomp = v;
        }
        if (!recomp.empty() && !oodle_server_start(recomp, err)) std::fprintf(stderr, "%s\n", err.c_str()), recomp.clear();
    }
    std::string cmd = argv[a + 1];
    if (cmd == "info") {
        size_t named = 0;
        for (const FileRef &f : g.files()) named += !f.path.empty();
        std::printf("%s: %zu files, %zu named\n", game_title(g.kind()), g.files().size(), named);
    } else if (cmd == "discover") {  // discover: every file (and the game's code) read for the paths it names - the GUI's Tools > Discover names, saved where it keeps them
        std::string nf = g.kind() == GameKind::Arceus ? names_default_pla() : names_default();
        g.names().load_list(nf);
        auto has = [&](uint64_t h) { return g.has_hash(h); };
        size_t found = 0, read = 0, failed = 0;
        for (int i : g.read_order()) {
            Bytes b;
            if (!g.read(g.files()[i], b, err)) { failed++; continue; }
            read++, found += g.names().discover(b.data(), b.size(), has);
        }
        Bytes img;
        if (nso_image(g.exefs() + "/main", img, err)) found += g.names().discover(img.data(), img.size(), has);
        else std::fprintf(stderr, "(the game's code: %s)\n", err.c_str());
        found += g.names().expand(has);
        g.refresh_names();
        if (g.kind() == GameKind::ZA) found += g.follow_scenes();
        std::filesystem::create_directories(config_dir());
        g.names().save(nf);
        std::printf("%zu files read, %zu unreadable, %zu new names -> %s\n", read, failed, found, nf.c_str());
    } else if (cmd == "ls") {
        const char *filt = argc - a > 2 ? argv[a + 2] : nullptr;
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());  // (the editor's known names)
        g.refresh_names();
        if (g.kind() == GameKind::ZA) g.follow_scenes();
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
    } else if (cmd == "uilayouts" || (cmd == "uipanes" && argc - a > 2)) {
        // uilayouts [filter]: the interface layouts in the game's .arc archives (Z-A ui/..., Arceus bin/appli/...) - what
        // the recomps' game UI edits call them; uipanes <layout | archive.arc>: a layout's panes (tree, place, size)
        std::string want = argc - a > 2 ? argv[a + 2] : "";
        bool panes = cmd == "uipanes";
        bool by_arc = panes && want.size() > 4 && want.compare(want.size() - 4, 4, ".arc") == 0;
        int shown = 0;
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());  // (the editor's known names)
        g.refresh_names();
        for (const FileRef &f : g.files()) {
            std::string pth = ui_arc_path(g, f);
            if (pth.empty()) continue;
            if (by_arc && pth != want) continue;
            Bytes b;
            std::string e;
            std::vector<UiLayout> ls_;
            if (!g.read(f, b, e) || !arc_layouts(b, ls_, e)) continue;
            for (const UiLayout &l : ls_) {
                if (!panes && !want.empty() && l.name.find(want) == std::string::npos && pth.find(want) == std::string::npos) continue;
                if (panes && !by_arc && l.name != want) continue;
                shown++;
                std::printf("%-40s %4zu panes  %gx%g  %s\n", l.name.c_str(), l.panes.size(), l.w, l.h, pth.c_str());
                if (!panes) continue;
                for (const UiPane &q : l.panes)
                    std::printf("  %*s%-24s %-9s %8.1f %8.1f  %7.1f x %-7.1f%s\n", q.depth * 2, "", q.name.c_str(), ui_pane_type(q.kind),
                                q.t[0], q.t[1], q.size[0] * q.s[0], q.size[1] * q.s[1], q.visible ? "" : "  (hidden)");
            }
            if (panes && shown && !by_arc) break;  // (a layout found: the first archive that has it)
        }
        if (!shown) { std::fprintf(stderr, "no such layout\n"); return 1; }
    } else if (cmd == "fbgrow" && argc - a > 4) {  // fbgrow <local file> <entry> <out> [npc|trigger]: root list 0 grown by a copy (tests)
        Bytes in, out;
        if (!read_file(argv[a + 2], in)) { std::fprintf(stderr, "can't read\n"); return 1; }
        fb::GrowShape sh;
        std::string kind = argc - a > 5 ? argv[a + 5] : "";
        if (kind == "npc") {
            sh.strs = {0}, sh.share = {5};
            fb::GrowShape var;
            var.list = true, var.strs = {2, 3, 4, 5, 6};
            for (int k = 7; k <= 9; k++) var.deep[k] = fb::GrowShape{};
            sh.deep[4] = var;
        }
        std::vector<size_t> copies;
        if (!fb::grow(in, 0, {(uint32_t)std::atoi(argv[a + 3])}, sh, out, copies, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (!write_file(argv[a + 4], out.data(), out.size())) return 1;
        std::printf("%zu -> %zu bytes, the copy at %zu\n", in.size(), out.size(), copies[0]);
    } else if (cmd == "packat" && argc - a > 3) {  // packat <.gfpak path> <offset>: the entry holding that byte of the pack
        if (g.kind() == GameKind::Arceus) g.names().load_list(names_default_pla()), g.refresh_names();
        Gfpak pk;
        if (!pk.open(g.romfs() + "/" + argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        uint64_t at = std::strtoull(argv[a + 3], nullptr, 0);
        for (size_t i = 0; i < pk.entries().size(); i++) {
            const GfpakEntry &e = pk.entries()[i];
            if (at >= e.offset && at < e.offset + e.packed) {
                int fi = g.find(e.path_hash);
                std::printf("entry %zu: #%016llx %s, +%llu of %u bytes (packed %u, codec %d)\n", i, (unsigned long long)e.path_hash,
                            fi >= 0 ? g.files()[fi].path.c_str() : "", (unsigned long long)(at - e.offset), e.size, e.packed, (int)e.codec);
            }
        }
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
    } else if (cmd == "grep" && argc - a > 2) {  // grep <text | #hex bytes> [<path>]: files containing it (only <path>'s pack when given)
        std::string text = argv[a + 2];
        if (text.size() > 1 && text[0] == '#') {  // ("#8b924d3c": those bytes, as written)
            std::string bytes;
            for (size_t i = 1; i + 1 < text.size(); i += 2) bytes += (char)std::strtoul(text.substr(i, 2).c_str(), nullptr, 16);
            text = bytes;
        }
        int near = argc - a > 3 ? g.find(fnv1a64(argv[a + 3])) : -1;
        g.names().load_list(names_default());
        g.refresh_names();
        for (int i : g.read_order()) {
            const FileRef &f = g.files()[i];
            if (near >= 0 && (f.pack != g.files()[near].pack || f.container != g.files()[near].container)) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            const std::vector<uint8_t> want(text.begin(), text.end());  // (as bytes: a char past 0x7f is negative, never equal)
            if (std::search(b.begin(), b.end(), want.begin(), want.end()) != b.end()) std::printf("%s\n", g.display_name(f).c_str());
        }
    } else if (cmd == "zaassets") {  // zaassets [filter]: Z-A's NPC looks (npc_asset_data ids) and how many models each
        if (!npc_data().load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const std::string &as : npc_data().assets())
            if (argc - a < 3 || as.find(argv[a + 2]) != std::string::npos) std::printf("%s %zu\n", as.c_str(), npc_data().look(g, as).size());
    } else if (cmd == "zalook" && argc - a > 2) {  // zalook <asset | spawner id>: (Z-A) an NPC look's parts and the values its options give their materials
        g.names().load_list(names_default());
        g.refresh_names();
        if (!npc_data().load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string asset = argv[a + 2];
        if (NpcInfo *n = npc_data().by_id(asset)) std::printf("%s: look %s\n", asset.c_str(), n->asset.c_str()), asset = n->asset;
        for (const NpcPart &p : npc_data().look(g, asset)) {
            std::printf("%s  (idle %s, body %s)\n", p.model.c_str(), p.idle.c_str(), p.body.c_str());
            for (auto &[k, v] : p.ints) std::printf("   %s = %d\n", k.c_str(), v);
            for (auto &[k, v] : p.vecs) std::printf("   %s = %.4f %.4f %.4f %.4f\n", k.c_str(), v[0], v[1], v[2], v[3]);
            for (const std::string &h : p.hide) std::printf("   hidden %s\n", h.c_str());
            for (const std::string &f : p.materials) std::printf("   materials %s\n", f.c_str());
        }
        if (asset == "all") {  // (zalook all: how many looks hide meshes / use a variation's own materials)
            int n = 0, nh = 0, nm = 0;
            std::map<std::string, int> hidden;
            for (const std::string &as : npc_data().assets()) {
                bool h = false, m = false;
                for (const NpcPart &p : npc_data().look(g, as)) {
                    for (const std::string &x : p.hide) if (x.find("_lod") == std::string::npos) h = true, hidden[x]++;
                    m |= !p.materials.empty();
                }
                n++, nh += h, nm += m;
                if ((h && nh <= 5) || (m && nm <= 5)) std::printf("   e.g. %s%s%s\n", as.c_str(), h ? " hides" : "", m ? " own materials" : "");
            }
            std::printf("%d looks: %d hide meshes, %d use a variation's own materials\n", n, nh, nm);
            for (auto &[k, v] : hidden) if (v > 20) std::printf("   %s %d\n", k.c_str(), v);
        }
    } else if (cmd == "pkmodel" && argc - a > 2) {  // pkmodel <species> [form]: a Pokemon's model (the game's catalog)
        NpcPart p;
        if (!pokemon_data().part(g, std::atoi(argv[a + 2]), argc - a > 3 ? std::atoi(argv[a + 3]) : 0, p)) { std::fprintf(stderr, "no model\n"); return 1; }
        std::printf("%s\n", p.model.c_str());
    } else if (cmd == "zaevrun" && argc - a > 2) {  // zaevrun <event> [max frames]: the event played in the editor's Lua 5.4, what it does printed
        ZaLua &z = za_lua();
        if (!z.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Bytes mb, eb;
        int mi = g.find(fnv1a64("script/lua/bin/release/main/main.blua")), ei = g.find(fnv1a64("script/lua/bin/release/event_ik/event_ik.blua"));
        if (mi < 0 || ei < 0 || !g.read(g.files()[(size_t)mi], mb, err) || !g.read(g.files()[(size_t)ei], eb, err)) { std::fprintf(stderr, "no scripts\n"); return 1; }
        if (std::string(argv[a + 2]) == "all") {  // (every event, quietly: how many end, how many fail and why)
            int ok = 0, failed = 0, long_ = 0;
            std::map<std::string, int> why;
            std::vector<std::string> longs;
            for (const ZaLuaEvent &e : z.events()) {
                PrintHost h;
                h.quiet = true;
                ZaEventRun run;
                bool started = run.start(mb, eb, e.name, e.cls, &h, err, &z.names());
                while (started && h.frame < 6000 && run.frame()) h.frame++;
                std::string er = !started ? err : run.error();
                if (!er.empty()) failed++, why[er.substr(0, 90)]++;
                else if (h.frame >= 6000) long_++, longs.push_back(e.name);
                else ok++;
            }
            std::printf("%d ended, %d still running after 6000 frames, %d failed\n", ok, long_, failed);
            for (auto &[w, n] : why) std::printf("%5d  %s\n", n, w.c_str());
            std::printf("still running:");
            for (size_t i = 0; i < longs.size() && i < 40; i++) std::printf(" %s", longs[i].c_str());
            std::printf("\n");
            return 0;
        }
        const ZaLuaEvent *e = z.event(argv[a + 2]);
        PrintHost h;
        ZaEventRun run;
        if (!run.start(mb, eb, argv[a + 2], e ? e->cls : "", &h, err, &z.names())) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        long maxf = argc - a > 3 ? std::atol(argv[a + 3]) : 20000;
        while (h.frame < maxf && run.frame()) h.frame++;
        std::printf("ended after %ld frames%s%s\n", run.frames(), run.error().empty() ? "" : ": ", run.error().c_str());
        std::printf("not shown:");
        for (auto &[n, c] : h.notes) std::printf(" %s x%d,", n.c_str(), c);
        std::printf("\n");
    } else if (cmd == "exeimage" && argc - a > 2) {  // exeimage <out>: the game's code (exefs/main) as one flat image, for a disassembler
        Bytes img;
        if (!nso_image(g.exefs() + "/main", img, err) || !write_file(argv[a + 2], img.data(), img.size())) { std::fprintf(stderr, "%s\n", err.empty() ? "can't write" : err.c_str()); return 1; }
        std::printf("%zu bytes\n", img.size());
    } else if (cmd == "exestrings") {  // exestrings [filter]: the printable strings in the game's code (exefs/main) containing filter
        Bytes img;
        if (!nso_image(g.exefs() + "/main", img, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string f = argc - a > 2 ? argv[a + 2] : "";
        for (size_t i = 0; i < img.size();) {
            size_t j = i;
            while (j < img.size() && img[j] >= 0x20 && img[j] < 0x7f) j++;
            if (j - i >= 5) {
                std::string str((const char *)img.data() + i, j - i);
                if (str.find(f) != std::string::npos) std::printf("%08zx %s\n", i, str.c_str());
            }
            i = j + 1;
        }
    } else if (cmd == "zaevprobe") {  // zaevprobe: (research) Z-A's main.blua and event_ik.blua run in the editor's Lua 5.4 with stand-ins
        Bytes mb, eb;
        int mi = g.find(fnv1a64("script/lua/bin/release/main/main.blua")), ei = g.find(fnv1a64("script/lua/bin/release/event_ik/event_ik.blua"));
        if (mi < 0 || ei < 0 || !g.read(g.files()[(size_t)mi], mb, err) || !g.read(g.files()[(size_t)ei], eb, err)) { std::fprintf(stderr, "no scripts\n"); return 1; }
        std::fputs(za_ev_probe(mb, eb).c_str(), stdout);
    } else if (cmd == "grepm" && argc - a > 2) {  // grepm <text | #hex bytes>...: one pass over every file for each of them (the file, which one, where)
        std::vector<std::pair<std::string, std::vector<uint8_t>>> want;
        for (int k = a + 2; k < argc; k++) {
            std::string text = argv[k];
            if (text.size() > 1 && text[0] == '#') {
                std::string bytes;
                for (size_t i = 1; i + 1 < text.size(); i += 2) bytes += (char)std::strtoul(text.substr(i, 2).c_str(), nullptr, 16);
                text = bytes;
            }
            want.push_back({argv[k], std::vector<uint8_t>(text.begin(), text.end())});
        }
        g.names().load_list(names_default());
        g.refresh_names();
        size_t nread = 0, nfail = 0;
        std::string first_err;
        for (int i : g.read_order()) {
            const FileRef &f = g.files()[i];
            Bytes b;
            if (!g.read(f, b, err)) { if (!nfail++) first_err = err + " at " + g.display_name(f) + " pack " + std::to_string(f.pack); continue; }
            nread++;
            for (auto &[label, w] : want) {
                auto it = std::search(b.begin(), b.end(), w.begin(), w.end());
                if (it != b.end()) std::printf("%s  %s  at %zu of %zu\n", label.c_str(), g.display_name(f).c_str(), (size_t)(it - b.begin()), b.size());
            }
        }
        std::fprintf(stderr, "%zu files read, %zu not (%s)\n", nread, nfail, first_err.c_str());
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
                    fb::Node n = fb::inspect(b.data() + e.data, e.size, std::getenv("LS_DEPTH") ? std::atoi(std::getenv("LS_DEPTH")) : 3, 4);  // (LS_DEPTH: deeper)
                    if (const char *eo = std::getenv("LS_ENTRY_OUT"); eo && hex64(e.id).find(eo) != std::string::npos)  // ("<id hex>": that entry's bytes saved)
                        write_file(std::string("entry_") + eo + ".bin", b.data() + e.data, e.size);
                    for (const fb::Node &k : n.kids) node(k, d + 2);
                }
                for (const SceneEntry &k : e.kids) out(b, k, d + 1, shown, maxn);
            }
        };
        for (const SceneEntry &e : sc.entries) P::out(b, e, 1, shown, maxn);
    } else if (cmd == "level" && argc - a > 2) {  // level <scene.trscn | Arceus area> [name part]: its objects, models read, and what can move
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
        if (const char *near = std::getenv("LS_NPCS_NEAR")) {  // ("x z r": the NPC variants within r of x z - where, when)
            float x = 0, z = 0, r = 30;
            std::sscanf(near, "%f %f %f", &x, &z, &r);
            for (const LevelObject &o : lv.objects) {
                if (o.type != "npc") continue;
                float dx = o.world[12] - x, dz = o.world[14] - z;
                if (dx * dx + dz * dz <= r * r) std::printf("  npc %-34s at %.1f %.1f %.1f  (%s)\n", o.name.c_str(), o.world[12], o.world[13], o.world[14], o.note.c_str());
            }
        }
        if (std::getenv("LS_ROT")) {  // objects inside a turned parent (where the rotation order matters), by kind
            std::map<std::string, int> n, turned2;
            for (const LevelObject &o : lv.objects) {
                if (o.parent < 0) continue;
                const LevelObject &p = lv.objects[o.parent];
                float s[3], r[3], t[3];
                mat_to_srt(p.local, s, r, t);
                int axes = (std::fabs(r[0]) > 0.01f) + (std::fabs(r[1]) > 0.01f) + (std::fabs(r[2]) > 0.01f);
                if (axes) n[o.type + " in " + p.type]++;
                if (axes >= 2) turned2[o.type + " in " + p.type]++;
            }
            for (auto &[k, v] : n) std::printf("  turned parent: %-36s %d (%d on 2+ axes)\n", k.c_str(), v, turned2[k]);
        }
        if (std::getenv("LS_INST")) {  // instancers: the parent's place vs its instances'
            std::map<int, int> seen;
            for (const LevelObject &o : lv.objects) {
                if (o.type != "instance" || seen[o.parent]++) continue;
                const LevelObject &p = lv.objects[o.parent];
                std::printf("  %-50s parent world %.1f %.1f %.1f (local %.1f %.1f %.1f, s %.2f)  instance local %.1f %.1f %.1f\n", p.name.c_str(),
                            p.world[12], p.world[13], p.world[14], p.local[12], p.local[13], p.local[14], p.world[0], o.local[12], o.local[13], o.local[14]);
            }
        }
        if (std::getenv("LS_OBJECTS"))
            for (const LevelObject &o : lv.objects)
                std::printf("    %-40s %-50s %.1f %.1f %.1f %s%s\n", o.name.c_str(), o.model.c_str(), o.world[12], o.world[13], o.world[14], o.type.c_str(), lv.can_restructure((int)(&o - lv.objects.data())) ? " (can copy)" : "");
        size_t ok = 0, tris = 0;
        for (const std::string &m : lv.models) {
            Model md;
            if (m[0] == '@') { ok++, tris += lv.inline_models[std::stoi(m.substr(1))].idx.size() / 3; continue; }
            if (load_model(g, m, md, err)) {
                ok++, tris += md.idx.size() / 3;
                if (std::getenv("LS_MATERIALS")) {
                    std::printf("  %s: %.0fx%.0fx%.0f m (%.2f %.2f %.2f .. %.2f %.2f %.2f)\n", m.c_str(), md.hi[0] - md.lo[0], md.hi[1] - md.lo[1], md.hi[2] - md.lo[2],
                                md.lo[0], md.lo[1], md.lo[2], md.hi[0], md.hi[1], md.hi[2]);
                    for (const MeshPart &p : md.parts) std::printf("      %-40s %u tris\n", p.material.c_str(), p.count / 3);
                }
            }
            else if (ok < 3) std::printf("  model %s: %s\n", m.c_str(), err.c_str());
        }
        std::printf("models read: %zu of %zu, %zu triangles\n", ok, lv.models.size(), tris);
        const char *only = argc - a > 3 ? argv[a + 3] : nullptr;  // (level <scene> <name part>: every object like it)
        for (size_t i = 0, shown = 0; i < lv.objects.size() && (only || shown < 8); i++) {
            const LevelObject &o = lv.objects[i];
            if (only && o.name.find(only) == std::string::npos && o.model.find(only) == std::string::npos) continue;
            shown++;
            std::printf("  %-40s %-14s at %8.2f %8.2f %8.2f  %s\n", o.name.c_str(), o.type.c_str(), o.world[12], o.world[13], o.world[14], o.model.c_str());
        }
        for (size_t i = 0; i < lv.warnings.size() && i < 5; i++) std::printf("  warning: %s\n", lv.warnings[i].c_str());
    } else if (cmd == "pakls" && argc - a > 2) {  // pakls <romfs-relative .gfpak path>: every entry - hash, name, size, first bytes
        Gfpak pk;
        if (!pk.open(g.romfs() + "/" + argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (size_t i = 0; i < pk.entries().size(); i++) {
            const GfpakEntry &e = pk.entries()[i];
            Bytes d;
            std::string e2, nm;
            int fi = g.find(e.path_hash);
            if (fi >= 0) nm = g.files()[fi].path;
            char head[64] = {0};
            if (pk.read(i, d, e2))
                for (size_t k = 0; k < 16 && k < d.size(); k++) std::snprintf(head + k * 2, 3, "%02x", d[k]);
            std::printf("%016llx %9u %s %s name %016llx folder %016llx\n", (unsigned long long)e.path_hash, e.size, head, nm.empty() ? "-" : nm.c_str(), (unsigned long long)e.name_hash, (unsigned long long)e.folder_hash);
        }
    } else if (cmd == "packsof" && argc - a > 2) {  // packsof <path>...: (Z-A research) the packs holding each file - its trpfd pack first
        for (int i = a + 2; i < argc; i++) {
            std::printf("%s\n", argv[i]);
            for (uint32_t p : const_cast<TrinityFs &>(g.trinity()).packs_with(fnv1a64(argv[i]), err)) std::printf("  %s  at %llx size %llx\n", g.trinity().packs()[p].c_str(), (unsigned long long)g.trinity().pack_offset(p), (unsigned long long)g.trinity().pack_size(p));
        }
    } else if (cmd == "outfits" && argc - a > 2) {  // outfits bases [slot] | --mod <dir> outfits build <outfits.ini> | outfits roundtrip: the Outfit Builder (formats/outfits.h)
        std::string what = argv[a + 2];
        if (what == "bases") {
            for (const OutfitBase &b : outfit_bases(g, argc - a > 3 ? argv[a + 3] : ""))
                std::printf("%-8s %-40s %-28s %-20s %6d  %d,%d,%d %d,%d,%d %d,%d,%d\n", b.slot.c_str(), b.variant.c_str(), b.name.c_str(), b.color.c_str(), b.price,
                            b.rgb[0][0], b.rgb[0][1], b.rgb[0][2], b.rgb[1][0], b.rgb[1][1], b.rgb[1][2], b.rgb[2][0], b.rgb[2][1], b.rgb[2][2]);
        } else if (what == "build" && argc - a > 3) {
            OutfitSet set;
            OutfitResult r;
            if (!set.load(argv[a + 3], err) || !outfit_build(g, set, r, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s", r.log.c_str());
            for (const std::string &f : r.files) std::printf("wrote %s\n", f.c_str());
            if (g.kind() == GameKind::ZA && !g.update_mod_trpfd(err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        } else if (what == "trmmtcheck" && argc - a > 4) {  // outfits trmmtcheck <game .trmmt> <out file>: (research) rebuilt as the builder would
            Bytes in, out;
            int fi = g.find(fnv1a64(argv[a + 3]));
            if (fi < 0 || !g.read_original(g.files()[(size_t)fi], in, err)) { std::fprintf(stderr, "can't read %s\n", argv[a + 3]); return 1; }
            za_trmmt_roundtrip(in, out);
            write_file(argv[a + 4], out.data(), out.size());
        } else { std::fprintf(stderr, "outfits bases [slot] | build <outfits.ini>\n"); return 2; }
    } else if (cmd == "foliage" && argc - a > 2) {  // --mod <dir> foliage <Arceus area | all> [trees x1.5] [seed] [outskirts 0..1]: more trees (formats/foliage.h)
        FoliageOpts fo;
        if (argc - a > 3) fo.trees = (float)std::atof(argv[a + 3]);
        if (argc - a > 4) fo.seed = (uint32_t)std::atoi(argv[a + 4]);
        if (argc - a > 5) fo.outskirts = (float)std::atof(argv[a + 5]);  // (forest where nobody goes: beyond the playing area, steep banks)
        std::string patch_out = argc - a > 6 ? argv[a + 6] : "";         // (a patch for the recomp's --build-trees: no game data)
        std::vector<FoliageResult::PatchOp> all_ops;
        fo.verbose = std::getenv("LS_VERBOSE") != nullptr;
        if (const char *v = std::getenv("LS_OUTSKIRTS")) fo.outskirts = (float)std::atof(v);  // (0..1: forest beyond the playing area)
        if (const char *v = std::getenv("LS_BANKS")) fo.banks = (float)std::atof(v);          // (0..1: of the steep banks' spots)
        std::vector<std::string> areas;
        if (std::string(argv[a + 2]) == "all") {
            for (int i = 0; i < 10; i++) {
                std::string ar = "ha_area0" + std::to_string(i);
                if (g.find(fnv1a64("bin/field/terrain/" + ar + "/" + ar + "_terrain_table.bin")) >= 0) areas.push_back(ar);
            }
        } else areas.push_back(argv[a + 2]);
        int total = 0;
        for (const std::string &ar : areas) {
            FoliageResult fr;
            if (!foliage_area(g, ar, fo, fr, err)) { std::fprintf(stderr, "%s: %s\n", ar.c_str(), err.c_str()); continue; }
            std::fputs(fr.log.c_str(), stdout);
            all_ops.insert(all_ops.end(), fr.ops.begin(), fr.ops.end());
            if (g.mod().empty()) continue;  // (no --mod: a dry run)
            for (auto &[path, data] : fr.out) {
                int fi = g.find(fnv1a64(path));
                if (fi < 0 || !g.write_mod(g.files()[fi], data, err)) { std::fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str()); return 1; }
            }
            if (!fr.new_files.empty() && !g.add_mod_files(fr.sibling, fr.new_files, err)) { std::fprintf(stderr, "%s: %s\n", ar.c_str(), err.c_str()); return 1; }
            total += fr.added;
        }
        if (!g.mod().empty()) std::printf("%d trees added, written to %s\n", total, g.mod().c_str());
        if (!patch_out.empty()) {
            if (!foliage_write_patch(patch_out, all_ops, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            size_t trees = 0;
            for (auto &op : all_ops) trees += op.mats.size() / 16;
            std::printf("patch: %zu operations, %zu trees -> %s\n", all_ops.size(), trees, patch_out.c_str());
        }
    } else if (cmd == "spawnset" && argc - a > 4) {  // --mod <dir> spawnset <Z-A spawner object | Arceus area:index> <row> <species> [min max]
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        PokemonData &pd = pokemon_data();
        if (!pd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string who = argv[a + 2], area;
        int index = -1;
        if (g.kind() == GameKind::Arceus) {
            size_t c = who.find(':');
            area = who.substr(0, c), index = std::atoi(who.c_str() + c + 1);
            pd.arceus_area(g, area);
        }
        PokemonSpawn *s = pd.spawn_of(who, area, index);
        size_t row = (size_t)std::atoi(argv[a + 3]);
        if (!s || row >= s->encounters.size()) { std::fprintf(stderr, "no such spawner / row\n"); return 1; }
        std::printf("before: %s\n", s->summary(g).c_str());
        Encounter e = s->encounters[row];
        e.species = std::atoi(argv[a + 4]), e.form = 0;
        if (argc - a > 6) e.min_level = std::atoi(argv[a + 5]), e.max_level = std::atoi(argv[a + 6]);
        if (!pd.set_encounter(*s, row, e)) { std::fprintf(stderr, "%s is not in the game (no model)\n", pd.name(g, e.species).c_str()); return 1; }
        if (!pd.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("after:  %s  (saved; %d spawners share the entry)\n", s->summary(g).c_str(), pd.users(e));
    } else if (cmd == "spawnall" && argc - a > 3) {  // --mod <dir> spawnall <scene part> <species>: every row of every spawner of the matching scenes (tests)
        g.names().load_list(names_default());
        g.refresh_names();
        PokemonData &pd = pokemon_data();
        if (!pd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int sp = std::atoi(argv[a + 3]), rows = 0, spawners = 0;
        for (const FileRef &f : g.files()) {
            if (f.path.find(argv[a + 2]) == std::string::npos || f.path.find("_pokemon_spawner") == std::string::npos) continue;
            Bytes b;
            Scene sc;
            if (!g.read(f, b, err) || !sc.parse(b, err)) continue;
            std::vector<const SceneEntry *> st;
            for (const SceneEntry &e : sc.entries) st.push_back(&e);
            while (!st.empty()) {
                const SceneEntry *e = st.back();
                st.pop_back();
                for (const SceneEntry &k : e->kids) st.push_back(&k);
                if (e->data + e->size > b.size()) continue;
                fb::Table t = fb::Table::root(fb::Buf{b.data() + e->data, e->size});
                PokemonSpawn *s = pd.spawn_of(std::string(t.string(0)), "", -1);
                if (!s) continue;
                spawners++;
                if (spawners <= 5) std::printf("  %s: %s\n", std::string(t.string(0)).c_str(), s->summary(g).c_str());
                for (size_t i = 0; i < s->encounters.size(); i++) {
                    Encounter x = s->encounters[i];
                    x.species = sp, x.form = 0;
                    rows += pd.set_encounter(*s, i, x);
                }
            }
        }
        if (!pd.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%d spawners, %d rows -> %s (saved)\n", spawners, rows, pd.name(g, sp).c_str());
    } else if (cmd == "scenetypes" && argc - a > 2) {  // scenetypes <type part> [path part]: scene entries of a component type, with their object
        g.names().load_list(names_default());
        g.refresh_names();
        g.follow_scenes();
        std::string want = argv[a + 2], pf = argc - a > 3 ? argv[a + 3] : "";
        std::map<std::string, int> counts;
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 6 || (f.path.compare(f.path.size() - 6, 6, ".trscn") != 0 && f.path.compare(f.path.size() - 6, 6, ".trsot") != 0)) continue;
            if (!pf.empty() && f.path.find(pf) == std::string::npos) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            Scene sc;
            if (!sc.parse(b, err)) continue;
            std::function<void(const std::vector<SceneEntry> &, const std::string &)> walk = [&](const std::vector<SceneEntry> &es, const std::string &obj) {
                for (const SceneEntry &e : es) {
                    std::string nm = obj;
                    if (e.size) {
                        fb::Table t = fb::Table::root(fb::Buf{b.data() + e.data, e.size});
                        if (t.ok && (e.type == "trinity_SceneObject" || e.type == "trinity_ObjectTemplate")) nm = std::string(t.string(0));
                    }
                    counts[e.type]++;
                    if (e.type.find(want) != std::string::npos) { std::printf("%s\t%s\t%s\n", f.path.c_str(), e.type.c_str(), nm.c_str()); std::fflush(stdout); }
                    walk(e.kids, nm);
                }
            };
            walk(sc.entries, "");
        }
        for (const auto &[t, n] : counts) std::fprintf(stderr, "%8d %s\n", n, t.c_str());
    } else if (cmd == "scenestats") {  // scenestats: every .trscn's root and entry fields (their layout, for the scene writer)
        g.names().load_list(names_default());
        g.refresh_names();
        std::map<std::string, int> seen;
        size_t files = 0, entries = 0;
        std::function<void(const fb::Vec &, int)> walk = [&](const fb::Vec &v, int depth) {
            for (uint32_t i = 0; v && i < v.count; i++) {
                fb::Table t = v.table(i);
                entries++;
                std::string k = "entry fields " + std::to_string(t.nfields()) + ":";
                for (int f = 0; f < t.nfields(); f++) if (t.has(f)) k += " " + std::to_string(f);
                seen[k]++;
                fb::Vec d = t.vec(1);
                if (d) seen["data align " + std::to_string(d.pos % 16) + " len%4 " + std::to_string(d.count % 4)]++;
                walk(t.vec(2), depth + 1);
            }
        };
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 6 || f.path.compare(f.path.size() - 6, 6, ".trscn") != 0) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            files++;
            fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
            std::string k = "root fields " + std::to_string(r.nfields()) + ":";
            for (int i = 0; i < r.nfields(); i++) if (r.has(i)) k += " " + std::to_string(i);
            seen[k]++;
            for (int i : {2, 3, 5, 6})
                if (r.has(i)) seen["root " + std::to_string(i) + " size~ " + std::to_string(r.field_off(i + 1) ? (int)r.field_off(i + 1) - (int)r.field_off(i) : -1) + " u32 " + std::to_string(r.scalar<uint32_t>(i))]++;
            walk(r.vec(4), 0);
        }
        std::printf("%zu scenes, %zu entries\n", files, entries);
        for (const auto &[k, n] : seen) std::printf("%8d  %s\n", n, k.c_str());
    } else if (cmd == "scenetest") {  // scenetest: every .trscn read as a tree, written again and compared (the scene writer)
        g.names().load_list(names_default());
        g.refresh_names();
        size_t files = 0, same = 0, grew = 0;
        std::function<bool(const std::vector<SceneNode> &, const std::vector<SceneNode> &)> eq = [&](const auto &a, const auto &b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); i++)
                if (a[i].type != b[i].type || a[i].data != b[i].data || a[i].id != b[i].id || a[i].has_id != b[i].has_id ||
                    a[i].has_kids != b[i].has_kids || !eq(a[i].kids, b[i].kids)) return false;
            return true;
        };
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 6 || f.path.compare(f.path.size() - 6, 6, ".trscn") != 0) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            files++;
            SceneTree t, u;
            if (!t.read(b, err)) { std::printf("  %s: %s\n", f.path.c_str(), err.c_str()); continue; }
            Bytes w = t.write();
            Scene sc;
            if (!u.read(w, err) || (!t.entries.empty() && !sc.parse(w, err))) {  // (an empty scene: nothing for Scene to parse)
                std::printf("  %s: written, doesn't read: %s\n", f.path.c_str(), err.c_str());
                continue;
            }
            bool ok = eq(t.entries, u.entries) && t.name == u.name && t.label == u.label && t.refs == u.refs && t.flag == u.flag &&
                      t.has_label == u.has_label && t.has_refs == u.has_refs && t.has_flag == u.has_flag;
            if (!ok) { std::printf("  %s: differs after writing\n", f.path.c_str()); continue; }
            same++;
            grew += w.size() > b.size();
        }
        std::printf("%zu scenes, %zu the same after writing (%zu larger)\n", files, same, grew);
    } else if (cmd == "arctest") {  // arctest: every Arceus area's bg_parts.bin read by the editor's schema, written again, compared
        g.names().load_list(names_default_pla());
        g.refresh_names();
        size_t files = 0, same = 0;
        for (const Place &pl : game_places(g)) {
            std::string path = "bin/field/param/placement/" + pl.id + "/bg_parts/bg_parts.bin";
            int fi = g.find(fnv1a64(path));
            const fb::Schema *sc = arceus_schema(path);
            Bytes b;
            if (fi < 0 || !sc || !g.read(g.files()[fi], b, err)) continue;
            files++;
            fb::Doc d, e;
            if (!d.read(*sc, b.data(), b.size(), err)) { std::printf("  %s: %s\n", pl.id.c_str(), err.c_str()); continue; }
            d.reshaped = true;  // (the builder, as a copy or a removal would)
            Bytes w = d.write();
            if (!e.read(*sc, w.data(), w.size(), err)) { std::printf("  %s: written, doesn't read\n", pl.id.c_str()); continue; }
            struct P {
                static void out(const fb::Value &v, std::string &s) {
                    s += v.name + "=" + v.text + "\n";
                    for (const fb::Value &k : v.kids) out(k, s);
                }
            };
            std::string a1, a2;
            P::out(fb::decode(*sc, b.data(), b.size()), a1);
            P::out(fb::decode(*sc, w.data(), w.size()), a2);
            if (d.unknown) std::printf("  %s: %d fields the schema doesn't name\n", pl.id.c_str(), d.unknown);
            else if (a1 != a2) std::printf("  %s: differs after writing\n", pl.id.c_str());
            else same++;
        }
        std::printf("%zu files, %zu the same after writing\n", files, same);
    } else if (cmd == "where" && argc - a > 2) {  // where <path>: every copy of the file (Arceus: the packs holding it), and its size
        uint64_t h = fnv1a64(argv[a + 2]);
        for (const FileRef &f : g.files()) {
            if (f.hash != h) continue;
            Bytes b;
            bool ok = g.read(f, b, err);
            std::printf("  %s  %zu bytes%s\n", f.container >= 0 ? g.display_name(f).c_str() : "(loose)", ok ? b.size() : 0, ok ? "" : "  (unreadable)");
        }
    } else if (cmd == "lua54" && argc - a > 2) {  // lua54 <path.blua | local file> [totals | locals | dis [i/j..] | fn i/j.. | write <out>]: Z-A's Lua 5.4 chunks
        Bytes b;
        std::string p = argv[a + 2], what = argc - a > 3 ? argv[a + 3] : "";
        int fi = g.find(fnv1a64(p));
        if (!(fi >= 0 ? g.read(g.files()[fi], b, err) : read_file(p, b))) { std::fprintf(stderr, "can't read %s\n", p.c_str()); return 1; }
        Lua54Proto f;
        if (!lua54_read(b, f, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::vector<int> path;  // (an inner function: its indices from the chunk's, "735" or "735/0")
        if (argc - a > 4 && what != "write") for (const char *s = argv[a + 4]; *s; s++) if (std::isdigit((unsigned char)*s)) { path.push_back(std::atoi(s)); while (std::isdigit((unsigned char)s[1])) s++; }
        const Lua54Proto *q = lua54_proto(f, path);
        if (!q) { std::fprintf(stderr, "no such function\n"); return 1; }
        if (what == "totals") {
            Lua54Totals t = lua54_totals(f);
            std::printf("main: %zu instructions, %zu constants, %zu functions, %zu upvalues\n", f.code.size(), f.k.size(), f.protos.size(), f.upvals.size());
            std::printf("all: %zu functions, %zu instructions, %zu constants (%zu strings), %zu upvalues\n", t.functions, t.instructions, t.constants, t.strings, t.upvalues);
        } else if (what == "write" && argc - a > 4) {  // (write <out>: read and written back - the same bytes, for checking the writer)
            Bytes o = lua54_write(f);
            if (!write_file(argv[a + 4], o.data(), o.size())) { std::fprintf(stderr, "can't write %s\n", argv[a + 4]); return 1; }
            std::printf("%zu bytes in, %zu written: %s\n", b.size(), o.size(), o == b ? "the same" : "DIFFERENT");
            return o == b ? 0 : 1;
        } else if (what == "dis") {
            for (size_t k = 0; k < q->k.size(); k++) std::printf("   K%zu = %s\n", k, lua54_const_text(q->k[k]).c_str());
            std::fputs(lua54_disassemble(*q).c_str(), stdout);
        } else if (what == "fn") {
            std::vector<std::string> ups;
            for (size_t u = 0; u < q->upvals.size(); u++) ups.push_back(q->upvals[u].instack ? "r" + std::to_string(q->upvals[u].idx) : u == 0 && path.size() == 1 ? "_ENV" : "U" + std::to_string(u));
            std::fputs(lua54_decompile(*q, ups).c_str(), stdout);
        } else std::fputs(lua54_decompile_chunk(f, {}, what == "locals").c_str(), stdout);  // (locals: Lua that runs)
    } else if (cmd == "zalua" && argc - a > 2) {  // zalua <event> [all | ks] | setk <event> <statement> <value #> <value> | kcheck [n] | list | stats | names | check [dir] | chunk main|events: Z-A's event scripts, names recovered
        ZaLua &z = za_lua();
        if (!z.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string w = argv[a + 2];
        auto pct = [](size_t n, size_t of) { return of ? 100.0 * (double)n / (double)of : 0.0; };
        if (w == "stats") {
            ZaLuaStats s = z.stats();
            std::printf("events: %zu in the factory, %zu with their class in event_ik\n", s.events, s.events_found);
            std::printf("classes: %zu of %zu named (%.1f%%; %zu by their hash, the rest by the factory); uses %zu of %zu (%.1f%%)\n", s.classes_named,
                        s.classes, pct(s.classes_named, s.classes), s.classes_hashed, s.class_refs_named, s.class_refs, pct(s.class_refs_named, s.class_refs));
            std::printf("members: %zu of %zu named (%.1f%%); uses %zu of %zu (%.1f%%)\n", s.members_named, s.members, pct(s.members_named, s.members),
                        s.member_refs_named, s.member_refs, pct(s.member_refs_named, s.member_refs));
            std::printf("natives: %zu of %zu named (%.1f%%); uses %zu of %zu (%.1f%%)\n", s.natives_named, s.natives, pct(s.natives_named, s.natives),
                        s.native_refs_named, s.native_refs, pct(s.native_refs_named, s.native_refs));
        } else if (w == "cmds") {  // (the framework functions the events call, by how often)
            for (auto &[c, n] : z.commands()) std::printf("%6d %s\n", n, c.c_str());
        } else if (w == "list") {
            for (const ZaLuaEvent &e : z.events()) {
                std::string full = z.full_name(e.cls);
                std::printf("%-32s %s  %-10s %zu functions\n", e.name.c_str(), e.cls.c_str(), full.empty() || full[0] == '?' ? "(factory)" : "(hash)", z.members_of(e.cls).size());
            }
            std::printf("%zu events\n", z.events().size());
        } else if (w == "check") {  // (every event decompiled: how much structure was found; check <dir>: each one's text saved too)
            size_t fns = 0, lines = 0, gotos = 0, unknown = 0, ids = 0;
            for (const ZaLuaEvent &e : z.events()) {
                std::string t = z.script(e.name, true);
                if (argc - a > 3) write_file(std::string(argv[a + 3]) + "/" + e.name + ".lua", (const uint8_t *)t.data(), t.size());
                for (size_t p = 0; p < t.size();) {
                    size_t q = t.find('\n', p);
                    if (q == std::string::npos) q = t.size();
                    std::string l = t.substr(p, q - p);
                    p = q + 1, lines++;
                    size_t s = l.find_first_not_of(' ');
                    if (s == std::string::npos) continue;
                    fns += l.compare(s, 9, "function ") == 0;
                    gotos += l.find("goto L") != std::string::npos;
                    unknown += s > 0 && l.compare(s, 3, "-- ") == 0;
                    for (size_t k = 0; k + 17 <= l.size(); k++)
                        if ((l[k] == 'C' || l[k] == 'S' || l[k] == 'F') && (k == 0 || !std::isalnum((unsigned char)l[k - 1])) &&
                            std::all_of(l.begin() + (long)k + 1, l.begin() + (long)k + 17, [](char c) { return std::isdigit((unsigned char)c) || (c >= 'A' && c <= 'F'); }))
                            ids++, k += 16;
                }
            }
            std::printf("%zu events: %zu lines, %zu methods, %zu lines with a goto, %zu instructions not decompiled, %zu ids left unnamed\n",
                        z.events().size(), lines, fns, gotos, unknown, ids);
        } else if (w == "names") {  // (every id named: id, name)
            for (auto &[id, nm] : z.names()) std::printf("%s %s\n", id.c_str(), nm.c_str());
        } else if (w == "chunk" && argc - a > 3) {  // (chunk main | events: the whole chunk decompiled, names resolved)
            bool ev = std::string(argv[a + 3]) == "events";
            std::fputs(lua54_decompile_chunk(ev ? z.events_chunk() : z.main_chunk(), [&](const std::string &id) { return z.name(id); }).c_str(), stdout);
        } else if (w == "newevent" && argc - a > 4) {  // (--mod <dir> newevent <template event> <new name>: a copy of it, its own event; saved)
            if (!z.new_event(argv[a + 3], argv[a + 4], err) || !z.save(g, err)) { std::fprintf(stderr, "not made: %s\n", err.c_str()); return 1; }
            const ZaLuaEvent *e = z.event(argv[a + 4]);
            std::printf("%s: class %s, %zu functions - saved (event_ik.blua, main.blua)\n%s", e->name.c_str(), e->cls.c_str(), z.members_of(e->cls).size(), z.script(e->name).c_str());
        } else if (w == "factory") {  // (main.blua's function naming the events - the one comparing the most event names: where, a part of it)
            std::vector<int> best;
            int most = 0;
            std::function<void(const Lua54Proto &, std::vector<int> &)> go = [&](const Lua54Proto &f, std::vector<int> &path) {
                int n = 0;
                for (uint32_t c : f.code) {
                    Lua54Ins i = lua54_decode(c);
                    if (i.op == lua54_op("EQK") && i.b < (int)f.k.size() && f.k[(size_t)i.b].kind == LuaConst::Str && z.event(f.k[(size_t)i.b].s)) n++;
                    if (i.op == lua54_op("LOADK") && i.bx < (int)f.k.size() && f.k[(size_t)i.bx].kind == LuaConst::Str && z.event(f.k[(size_t)i.bx].s)) n++;
                }
                if (n > most) most = n, best = path;
                for (size_t k = 0; k < f.protos.size(); k++) { path.push_back((int)k); go(f.protos[k], path); path.pop_back(); }
            };
            std::vector<int> path;
            go(z.main_chunk(), path);
            const Lua54Proto *f = lua54_proto(z.main_chunk(), best);
            std::string ps;
            for (int i : best) ps += "/" + std::to_string(i);
            std::printf("main.blua function %s: %d event names, %zu instructions, %zu constants, %u params, %zu upvalues\n", ps.c_str(), most, f->code.size(), f->k.size(), f->params, f->upvals.size());
            std::vector<std::string> ups;
            for (size_t i = 0; i < f->upvals.size(); i++) ups.push_back("U" + std::to_string(i) + (f->upvals[i].instack ? "s" : "") + std::to_string(f->upvals[i].idx));
            std::string text = lua54_decompile(*f, ups, 0, {}, [&](const std::string &id) { return z.name(id); });
            std::fputs(text.substr(0, argc - a > 3 ? (size_t)std::atol(argv[a + 3]) : 3000).c_str(), stdout);
            if (argc - a > 4) std::fputs(("\n...\n" + text.substr(text.size() > 1500 ? text.size() - 1500 : 0)).c_str(), stdout);
        } else if (w == "code" && argc - a > 4) {  // (code <event> <method>: the method's body as Lua to edit)
            std::string head, c = z.method_code(argv[a + 3], argv[a + 4], &head);
            if (c.empty()) { std::fprintf(stderr, "no method %s in %s\n", argv[a + 4], argv[a + 3]); return 1; }
            std::printf("-- %s\n%s", head.c_str(), c.c_str());
        } else if (w == "setcode" && argc - a > 5) {  // (--mod <dir> setcode <event> <method> <file.lua>: the body replaced, saved)
            Bytes src;
            if (!read_file(argv[a + 5], src)) { std::fprintf(stderr, "can't read %s\n", argv[a + 5]); return 1; }
            if (!z.set_method_code(argv[a + 3], argv[a + 4], std::string(src.begin(), src.end()), err) || !z.save(g, err)) {
                std::fprintf(stderr, "not set: %s\n", err.c_str());
                return 1;
            }
            std::printf("%s:%s compiled and saved into the mod; now:\n%s", argv[a + 3], argv[a + 4], z.method_code(argv[a + 3], argv[a + 4]).c_str());
        } else if (w == "codecheck") {  // (every event's methods: their code compiled back in their place - how many, how alike)
            // alike: the same functions called in the same order (each call: the name its function was read by), and
            // the same fields set
            auto keys = [](const Lua54Proto &f) {
                std::string o;
                std::function<void(const Lua54Proto &)> go = [&](const Lua54Proto &p) {
                    std::map<int, std::string> fn;  // (a register: the name of what was read into it)
                    for (uint32_t ins : p.code) {
                        Lua54Ins d = lua54_decode(ins);
                        const char *op = lua54_op_name(d.op);
                        if (!op) continue;
                        auto kstr = [&](int k) { return k >= 0 && k < (int)p.k.size() && p.k[(size_t)k].kind == LuaConst::Str ? p.k[(size_t)k].s : std::string("?"); };
                        if (!std::strcmp(op, "GETFIELD") || !std::strcmp(op, "GETTABUP")) fn[d.a] = kstr(d.c);
                        else if (!std::strcmp(op, "SELF")) fn[d.a] = d.k ? kstr(d.c) : "?";
                        else if (!std::strcmp(op, "MOVE")) fn[d.a] = fn.count(d.b) ? fn[d.b] : "?";
                        else if (!std::strcmp(op, "SETFIELD") || !std::strcmp(op, "SETTABUP")) o += "=" + kstr(d.b) + " ";
                        else if (!std::strcmp(op, "CALL") || !std::strcmp(op, "TAILCALL")) o += (fn.count(d.a) ? fn[d.a] : "?") + "() ", fn.erase(d.a);
                        else fn.erase(d.a);
                    }
                    for (const Lua54Proto &c : p.protos) go(c);
                };
                go(f);
                return o;
            };
            size_t n = 0, compiled = 0, alike = 0;
            std::map<std::string, size_t> why;
            std::string show = argc - a > 3 ? argv[a + 3] : "";
            for (const ZaLuaEvent &e : z.events()) {
                std::string cls = e.cls;
                for (const Lua54Member &m : z.members_of(cls)) {
                    if (m.fn < 0) continue;
                    std::string mn = z.name(m.key).empty() ? m.key : z.name(m.key);
                    std::string code = z.method_code(e.name, mn);
                    if (code.empty()) continue;
                    n++;
                    std::string before = keys(*z.function(m.fn));
                    std::string e2;
                    if (!z.set_method_code(e.name, mn, code, e2)) {
                        std::string k = e2.substr(e2.find(':') == std::string::npos ? 0 : e2.find(':', e2.find(':') + 1) + 1);
                        why[k.substr(0, 60)]++;
                        if (show == "fail" && why[k.substr(0, 60)] == 1) std::printf("%s:%s: %s\n", e.name.c_str(), mn.c_str(), e2.c_str());
                        continue;
                    }
                    compiled++;
                    if (keys(*z.function(m.fn)) == before) alike++;
                    else if (show == "diff") {
                        std::printf("%s:%s differs\n", e.name.c_str(), mn.c_str());
                        if (argc - a > 4 && e.name == argv[a + 4]) std::printf("  before: %s\n  after:  %s\n", before.c_str(), keys(*z.function(m.fn)).c_str());
                    }
                }
            }
            std::printf("%zu methods: %zu compiled back (%.1f%%), %zu alike (%.1f%%)\n", n, compiled, 100.0 * compiled / std::max<size_t>(n, 1), alike, 100.0 * alike / std::max<size_t>(n, 1));
            std::vector<std::pair<size_t, std::string>> w2;
            for (auto &[k, c] : why) w2.push_back({c, k});
            std::sort(w2.rbegin(), w2.rend());
            for (size_t i = 0; i < w2.size() && i < 12; i++) std::printf("  %5zu  %s\n", w2[i].first, w2[i].second.c_str());
        } else if (w == "setk" && argc - a > 6) {
            // --mod <dir> zalua setk <event> <statement #> <value #> <value>: a value of the event's script changed (the
            // numbers: zalua <event> ks), saved into the mod; checked: every other event's text the same, the chunk read back
            std::string ev = argv[a + 3], val = argv[a + 6];
            size_t si = (size_t)std::atol(argv[a + 4]), ki = (size_t)std::atol(argv[a + 5]);
            ZaScriptListing L = z.listing(ev, true);
            std::vector<const LuaStmt *> sts;
            for (const auto &r : L.rows()) if (r.st) sts.push_back(r.st);
            if (si >= sts.size() || ki >= sts[si]->ks.size()) { std::fprintf(stderr, "no statement %zu / value %zu in %s (zalua %s ks)\n", si, ki, ev.c_str(), ev.c_str()); return 1; }
            LuaKRef r = sts[si]->ks[ki];
            std::string was_stmt = sts[si]->text.substr(0, sts[si]->text.find('\n'));
            LuaConst cur, nv;
            if (!z.value(r, cur) || !za_parse_value(cur, val, nv, err)) { std::fprintf(stderr, "%s\n", err.empty() ? "no such value" : err.c_str()); return 1; }
            std::map<std::string, std::string> before;
            for (const ZaLuaEvent &e : z.events()) before[e.name] = z.script(e.name, true);
            Bytes chunk_before = lua54_write(z.events_chunk());
            if (!z.set_value(r, nv, err)) { std::fprintf(stderr, "not changed: %s\n", err.c_str()); return 1; }
            size_t same = 0, changed = 0;
            std::string which;
            for (const ZaLuaEvent &e : z.events()) {
                if (z.script(e.name, true) == before[e.name]) { same++; continue; }
                changed++;
                if (e.name != ev) which += " " + e.name;
            }
            ZaScriptListing L2 = z.listing(ev, true);
            std::vector<const LuaStmt *> sts2;
            for (const auto &rw : L2.rows()) if (rw.st) sts2.push_back(rw.st);
            Bytes out = lua54_write(z.events_chunk());
            std::printf("%s #%zu [%zu]: %s -> %s\n  before: %s\n  after:  %s\n", ev.c_str(), si, ki, za_value_text(cur).c_str(), za_value_text(nv).c_str(),
                        was_stmt.c_str(), si < sts2.size() ? sts2[si]->text.substr(0, sts2[si]->text.find('\n')).c_str() : "?");
            std::printf("  events decompiled before and after: %zu the same, %zu changed%s%s\n", same, changed, which.empty() ? "" : " - also:", which.c_str());
            std::printf("  chunk: %zu bytes before, %zu after\n", chunk_before.size(), out.size());
            if (!z.save(g, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
            // (read back from the mod: the reader takes it, writing it again gives the same bytes, the event shows the value)
            Bytes back;
            Lua54Proto rp;
            int fi = g.find(fnv1a64("script/lua/bin/release/event_ik/event_ik.blua"));
            bool ok = fi >= 0 && g.read(g.files()[(size_t)fi], back, err) && back == out && lua54_read(back, rp, err) && lua54_write(rp) == back;
            std::string after_text = z.script(ev, true);
            z.reset();
            ok = ok && z.load(g, err) && z.script(ev, true) == after_text;
            std::printf("  saved into the mod (%s); read back from it: %s\n", g.mod_path(g.files()[(size_t)fi]).c_str(), ok ? "the same chunk and script" : ("FAILED " + err).c_str());
            return ok && changed >= 1 ? 0 : 1;
        } else if (w == "kcheck") {  // (every event's values read; every n-th changed alone, the others checked unchanged - tests)
            size_t step = argc - a > 3 ? (size_t)std::atol(argv[a + 3]) : 50, refs = 0, bad = 0, tried = 0, done = 0, refused = 0, leaks = 0;
            std::map<std::string, size_t> why;
            for (const ZaLuaEvent &e : z.events()) {
                ZaScriptListing L = z.listing(e.name, true);
                std::vector<LuaKRef> all;
                for (auto &[p, sts] : L.stmts) for (const LuaStmt &st : sts) for (const LuaKRef &r : st.ks) all.push_back(r);
                std::vector<LuaConst> vals(all.size());
                for (size_t k = 0; k < all.size(); k++) refs++, bad += !z.value(all[k], vals[k]);
                for (size_t k = 0; k < all.size(); k++) {
                    if ((refs - all.size() + k) % step) continue;
                    LuaConst nv = vals[k];
                    if (nv.kind == LuaConst::Str) nv.s += "_x";
                    else if (nv.kind == LuaConst::Int) nv.i += 1;
                    else if (nv.kind == LuaConst::Num) nv.n += 0.5;
                    else if (nv.kind == LuaConst::Bool) nv.b = !nv.b;
                    else continue;
                    tried++;
                    const Lua54Proto *fp = z.function(all[k].path[0]);
                    Lua54Proto keep = *fp;
                    std::string e2;
                    if (!z.set_value(all[k], nv, e2)) { refused++, why[std::string(all[k].key ? "(a key) " : "(a value) ") + e2]++; continue; }
                    done++;
                    LuaConst got;
                    for (size_t q = 0; q < all.size(); q++) {
                        bool same_use = all[q].path == all[k].path && all[q].pc == all[k].pc && all[q].field == all[k].field;
                        if (!z.value(all[q], got)) { leaks++; continue; }
                        std::string want = lua54_const_text(same_use ? nv : vals[q]);
                        if (lua54_const_text(got) != want) leaks++;
                    }
                    z.restore_function(all[k].path[0], keep);
                }
            }
            std::printf("%zu values, %zu unreadable; %zu changed one at a time: %zu done, %zu refused, %zu other values that changed too\n", refs, bad, tried, done, refused, leaks);
            for (auto &[m, n] : why) std::printf("  refused %zu: %s\n", n, m.c_str());
            return bad || leaks ? 1 : 0;
        } else if (argc - a > 3 && std::string(argv[a + 3]) == "ks") {  // (zalua <event> ks: its statements, each value numbered for setk)
            ZaScriptListing L = z.listing(w, true);
            if (L.fns.empty()) { std::fprintf(stderr, "no event %s\n", w.c_str()); return 1; }
            size_t n = 0;
            for (const auto &r : L.rows()) {
                if (!r.st) { std::printf("%*s-- %s\n", r.depth * 2, "", r.head.c_str()); continue; }
                std::printf("%5zu %*s%s\n", n++, r.depth * 2, "", r.st->text.substr(0, r.st->text.find('\n')).substr(0, 160).c_str());
                for (size_t k = 0; k < r.st->ks.size(); k++) {
                    const LuaKRef &q = r.st->ks[k];
                    LuaConst c;
                    std::string t = z.value(q, c) ? za_value_text(c) : "?";
                    if (c.kind == LuaConst::Str) {  // (an id: its name too)
                        std::string nm = za_script_aliases(lua54_rename(c.s, [&](const std::string &id) { return z.name(id); }));
                        if (nm != c.s) t += " (" + nm + ")";
                    }
                    std::printf("        [%zu] %s%s  (fn %d pc %d %c%s)\n", k, t.c_str(), q.key ? " key" : "", q.path.back(), q.pc, q.field, q.k >= 0 ? (" K" + std::to_string(q.k)).c_str() : "");
                }
            }
        } else std::fputs(z.script(w, argc - a > 3 && std::string(argv[a + 3]) == "all").c_str(), stdout);
    } else if (cmd == "luac53" && argc - a > 3) {  // luac53 <source.lua> <out.blua>: compiled by the editor's Lua 5.3 (decompiler tests)
        Bytes src;
        LuaProto pr;
        if (!read_file(argv[a + 2], src) || !lua_compile(std::string(src.begin(), src.end()), pr, err) || !write_file(argv[a + 3], lua_write(pr).data(), lua_write(pr).size())) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        std::printf("compiled into %s\n", argv[a + 3]);
    } else if (cmd == "luac54" && argc - a > 3) {  // luac54 <source.lua> <out.blua>: compiled by the editor's Lua 5.4 (stripped)
        Bytes src, out;
        if (!read_file(argv[a + 2], src) || !lua54_compile(std::string(src.begin(), src.end()), argv[a + 2], out, err) || !write_file(argv[a + 3], out.data(), out.size())) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        std::printf("compiled into %s (%zu bytes)\n", argv[a + 3], out.size());
    } else if (cmd == "lua" && argc - a > 2) {  // lua <path.blua | local file> [dis]: an event script decompiled (dis: each function's instructions)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        Bytes b;
        std::string p = argv[a + 2];
        int fi = g.find(fnv1a64(p));
        if (!(fi >= 0 ? g.read(g.files()[fi], b, err) : read_file(p, b))) { std::fprintf(stderr, "can't read %s\n", p.c_str()); return 1; }
        LuaProto f;
        if (!lua_read(b, f, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (argc - a > 3) {
            std::function<void(const LuaProto &, std::string)> dis = [&](const LuaProto &q, std::string nm) {
                std::printf("-- function %s (%zu instructions, %zu constants, %zu locals named)\n", nm.c_str(), q.code.size(), q.k.size(), q.locals.size());
                for (size_t k = 0; k < q.k.size(); k++) std::printf("   K%zu = %s\n", k, lua_const_text(q.k[k]).c_str());
                std::fputs(lua_disassemble(q).c_str(), stdout);
                for (size_t i = 0; i < q.protos.size(); i++) dis(q.protos[i], nm + "/" + std::to_string(i));
            };
            dis(f, "main");
        } else std::fputs(lua_decompile(f).c_str(), stdout);
    } else if (cmd == "editable" && argc - a > 3) {  // editable <path.blua | local file> <method>: the method as Lua the editor can compile (lua_editable)
        Bytes b;
        std::string p = argv[a + 2], want = argv[a + 3];
        int fi = g.find(fnv1a64(p));
        if (!(fi >= 0 ? g.read(g.files()[fi], b, err) : read_file(p, b))) { std::fprintf(stderr, "can't read %s\n", p.c_str()); return 1; }
        LuaProto f;
        if (!lua_read(b, f, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string base = p.substr(p.rfind('/') + 1), cls = lower_copy(script_class(base.substr(0, base.find('.'))));  // (the script's own class first)
        LuaListing L = lua_listing(f);
        const LuaMethod *m = nullptr;
        for (const LuaMethod &x : L.methods) if (x.name == want && (!m || lower_copy(x.cls) == cls)) m = &x;
        if (!m) { std::fprintf(stderr, "no method %s (methods: ", want.c_str()); for (const LuaMethod &x : L.methods) std::fprintf(stderr, "%s.%s ", x.cls.c_str(), x.name.c_str()); std::fprintf(stderr, ")\n"); return 1; }
        std::string notes, src = lua_editable(f, m->path, &notes);
        std::fputs(src.c_str(), stdout);
        if (!notes.empty()) std::fprintf(stderr, "-- notes (%s.%s):\n%s", m->cls.c_str(), m->name.c_str(), notes.c_str());
        if (argc - a > 4 && !std::strcmp(argv[a + 4], "check")) {  // (check: compiled as the editor would, decompiled again)
            LuaProto chunk;
            if (!lua_compile(lua_method_chunk(src), chunk, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("-- compiled back:\n%s", lua_decompile(chunk).c_str());
        }
    } else if (cmd == "roundtrip") {  // roundtrip [max scripts]: every event script's methods through lua_editable, compiled as the editor would, their command calls compared
        g.names().load_list(names_default_pla());
        g.refresh_names();
        int max = argc - a > 2 ? std::atoi(argv[a + 2]) : 0;
        // the command calls of a function's statements, in order: rN.<Class>.<Name>( (N: the package's register in that chunk)
        auto calls_of = [](const std::vector<LuaStmt> &st) {
            std::vector<std::string> v;
            for (const LuaStmt &s : st)
                for (size_t i = s.text.find("r"); i != std::string::npos; i = s.text.find("r", i + 1)) {
                    if (i > 0 && (std::isalnum((unsigned char)s.text[i - 1]) || s.text[i - 1] == '_')) continue;
                    size_t d = i + 1;
                    while (d < s.text.size() && std::isdigit((unsigned char)s.text[d])) d++;
                    if (d == i + 1 || d >= s.text.size() || s.text[d] != '.') continue;
                    size_t e0 = d + 1;
                    while (e0 < s.text.size() && (std::isalnum((unsigned char)s.text[e0]) || s.text[e0] == '_' || s.text[e0] == '.')) e0++;
                    if (e0 < s.text.size() && s.text[e0] == '(' && std::count(s.text.begin() + (long)d, s.text.begin() + (long)e0, '.') == 2) v.push_back(s.text.substr(d + 1, e0 - d - 1));
                }
            return v;
        };
        size_t scripts = 0, methods = 0, compiled = 0, same = 0, noted = 0, bodies = 0, bodies_same = 0;  // (bodies: Body / PreBody, what the editor edits)
        std::map<std::string, int> fails, notes_by;
        for (const FileRef &f : g.files()) {
            if (f.path.rfind("bin/haxe/release/event/", 0) != 0 || f.path.size() < 5 || f.path.compare(f.path.size() - 5, 5, ".blua") != 0) continue;
            if (max && (int)scripts >= max) break;
            Bytes b;
            LuaProto lp;
            if (!g.read(f, b, err) || !lua_read(b, lp, err)) continue;
            scripts++;
            std::string base = f.path.substr(f.path.rfind('/') + 1), cls = lower_copy(script_class(base.substr(0, base.find('.'))));
            LuaListing L = lua_listing(lp);
            std::string verdict;
            size_t own = 0;  // (its class's methods found - none: nothing was checked)
            for (const LuaMethod &m : L.methods) {
                if (lower_copy(m.cls) != cls) continue;
                methods++, own++;
                bool body = m.name == "Body" || m.name == "PreBody";
                bodies += body;
                std::string notes, src = lua_editable(lp, m.path, &notes);
                if (!notes.empty()) { noted++; for (size_t i = 0, e0; i < notes.size(); i = e0 + 1) { e0 = notes.find('\n', i); if (e0 == std::string::npos) e0 = notes.size(); std::string n = notes.substr(i, e0 - i); notes_by[n.substr(0, n.find(" (") == std::string::npos ? n.size() : n.find(" ("))]++; } }
                LuaProto chunk;
                std::string cerr;
                if (!lua_compile(lua_method_chunk(src), chunk, cerr) || chunk.protos.empty()) {
                    if (cerr.rfind("[string", 0) == 0 || cerr.rfind("legends_studio:", 0) == 0) cerr = cerr.substr(cerr.find(':') + 1);
                    fails[cerr.substr(cerr.find(": ") == std::string::npos ? 0 : cerr.find(": ") + 2).substr(0, 40)]++;
                    if (verdict.empty()) verdict = "COMPILE-FAIL " + m.name + ": " + cerr;
                    continue;
                }
                compiled++;
                bool ups_ok = true;  // (as the editor's replace: r20, _ENV, and the chunk locals rN its methods capture)
                std::set<std::string> cap;
                if (m.path.size() == 1)
                    for (const LuaProto &c : lp.protos) for (auto [st, ix] : c.upvals) if (st) cap.insert("r" + std::to_string(ix));
                for (const std::string &un : chunk.protos[0].upnames) if (un != "r20" && un != "_ENV" && !cap.count(un)) ups_ok = false;
                std::vector<std::string> c1 = calls_of(L.stmts[m.path]), c2 = calls_of(lua_listing(chunk).stmts[{0}]);
                size_t d = 0;
                while (d < c1.size() && d < c2.size() && c1[d] == c2[d]) d++;
                if (!ups_ok) { fails["an upvalue the wrapper lacks"]++; if (verdict.empty()) verdict = "DIFFERENT " + m.name + ": an upvalue the wrapper lacks"; continue; }
                if (d < c1.size() || d < c2.size()) {
                    fails["call sequence differs"]++;
                    if (verdict.empty()) verdict = "DIFFERENT " + m.name + ": call " + std::to_string(d + 1) + " " + (d < c1.size() ? c1[d] : "(none)") + " -> " + (d < c2.size() ? c2[d] : "(none)");
                    continue;
                }
                if (!notes.empty()) { fails["notes: " + notes.substr(0, notes.find('\n')).substr(0, 50)]++; if (verdict.empty()) verdict = "DIFFERENT " + m.name + ": " + notes.substr(0, notes.find('\n')); continue; }
                same++, bodies_same += body;
            }
            if (!own) { fails["no method of its class found"]++; verdict = "NO-METHODS"; }
            std::printf("%-28s %s\n", base.c_str(), verdict.empty() ? "OK" : verdict.c_str());
        }
        std::printf("%zu scripts, %zu methods: %zu compiled (%.1f%%), %zu same calls and nothing unexpressed (%.1f%%), %zu with notes; Body / PreBody: %zu, %zu same (%.1f%%)\n",
                    scripts, methods, compiled, methods ? 100.0 * compiled / methods : 0, same, methods ? 100.0 * same / methods : 0, noted, bodies, bodies_same,
                    bodies ? 100.0 * bodies_same / bodies : 0);
        std::vector<std::pair<int, std::string>> v;
        for (auto &[k, n] : fails) v.push_back({n, k});
        std::sort(v.rbegin(), v.rend());
        for (size_t i = 0; i < v.size() && i < 12; i++) std::printf("%5d  %s\n", v[i].first, v[i].second.c_str());
        std::printf("notes:\n");
        v.clear();
        for (auto &[k, n] : notes_by) v.push_back({n, k});
        std::sort(v.rbegin(), v.rend());
        for (size_t i = 0; i < v.size() && i < 12; i++) std::printf("%5d  %s\n", v[i].first, v[i].second.c_str());
    } else if (cmd == "luastats") {  // luastats [out dir]: every event script decompiled; the commands they call, by use (out dir: each one's .lua)
        g.names().load_list(names_default_pla());
        g.refresh_names();
        std::map<std::string, int> calls;
        size_t files = 0, bad = 0, same_back = 0;
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 5 || f.path.compare(f.path.size() - 5, 5, ".blua") != 0) continue;
            Bytes b;
            LuaProto lp;
            if (!g.read(f, b, err) || !lua_read(b, lp, err)) { bad++; continue; }
            files++;
            same_back += lua_write(lp) == b;  // (the writer: the same bytes back)
            std::string src = lua_decompile(lp);
            if (argc - a > 2) {
                std::string o = std::string(argv[a + 2]) + "/" + f.path.substr(f.path.rfind('/') + 1) + ".lua";
                write_file(o, (const uint8_t *)src.data(), src.size());
            }
            std::set<std::string> here;
            for (size_t i = 0; i + 8 < src.size(); i++) {  // ("<Name>Command.<Method>(" and PlannerCommandUtility.<plc_...>(")
                size_t c = src.find('.', i);
                if (c == std::string::npos) break;
                size_t s0 = c;
                while (s0 > 0 && (std::isalnum((unsigned char)src[s0 - 1]) || src[s0 - 1] == '_')) s0--;
                size_t e0 = c + 1;
                while (e0 < src.size() && (std::isalnum((unsigned char)src[e0]) || src[e0] == '_')) e0++;
                std::string cls = src.substr(s0, c - s0), m = src.substr(c + 1, e0 - c - 1);
                if (e0 < src.size() && src[e0] == '(' && (cls.size() > 7 && cls.compare(cls.size() - 7, 7, "Command") == 0 || cls == "PlannerCommandUtility"))
                    here.insert(cls + "." + m);
                i = c;
            }
            for (const std::string &h : here) calls[h]++;
        }
        std::vector<std::pair<int, std::string>> v;
        for (auto &[k, n] : calls) v.push_back({n, k});
        std::sort(v.rbegin(), v.rend());
        std::printf("%zu scripts (%zu unreadable), %zu commands, %zu written back identical\n", files, bad, v.size(), same_back);
        for (auto &[n, k] : v) std::printf("%5d  %s\n", n, k.c_str());
    } else if (cmd == "events" || (cmd == "event" && argc - a > 2) || (cmd == "zones" && argc - a > 2)) {
        // events: Arceus's event scripts with their triggers; event <name>: its code and triggers; zones <area>: its pos zones and paths
        g.names().load_list(names_default_pla());
        g.refresh_names();
        EventData &ed = event_data();
        if (!ed.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        auto trig = [](const EvTrigger &t) {
            std::string s = t.file + ": at " + (t.where.empty() ? "?" : t.where);
            for (const EvCond &c : t.conds) s += " | " + c.text();
            for (const EvAction &a : t.actions) { s += " ->"; for (const std::string &x : a.args) s += " " + x; }
            return s;
        };
        if (cmd == "events" && argc - a > 2 && std::string(argv[a + 2]) == "describe") {  // (events describe [filter]: every trigger in words)
            std::string f = argc - a > 3 ? argv[a + 3] : "";
            for (const EvTrigger &t : ed.triggers()) {
                std::string d = ed.describe(t);
                if (f.empty() || d.find(f) != std::string::npos) std::printf("[%s] %s\n", t.file.c_str(), d.c_str());
            }
            return 0;
        }
        if (cmd == "events" && argc - a > 3 && std::string(argv[a + 2]) == "users") {  // (events users <name>: the scripts naming it)
            for (const std::string &u : ed.users(argv[a + 3])) {
                std::printf("%s\n", u.c_str());
                for (const EvTrigger *t : ed.triggers_of(u)) std::printf("    %s\n", ed.describe(*t).c_str());
            }
            for (const EvTrigger *t : ed.triggers_at(argv[a + 3])) std::printf("trigger at it: %s\n", ed.describe(*t).c_str());
        } else if (cmd == "events" && argc - a > 6 && std::string(argv[a + 2]) == "near") {  // (events near <area> x z r: NPCs there, when they stand, what talking runs)
            Level lv;
            if (!lv.load_area(g, argv[a + 3], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            float x = (float)std::atof(argv[a + 4]), z = (float)std::atof(argv[a + 5]), r = (float)std::atof(argv[a + 6]);
            for (const LevelObject &o : lv.objects) {
                if (o.type != "npc") continue;
                float dx = o.world[12] - x, dz = o.world[14] - z;
                if (dx * dx + dz * dz > r * r) continue;
                std::string runs;
                for (const EvTrigger *t : ed.triggers_at(o.name)) runs += " | " + ed.describe(*t).substr(0, 140);
                std::printf("%-28s at %.1f %.1f %.1f  [%s]%s\n", o.name.c_str(), o.world[12], o.world[13], o.world[14], o.note.c_str(), runs.c_str());
            }
        } else if (cmd == "events" && argc - a > 6 && std::string(argv[a + 2]) == "setat") {
            // --mod <dir> events setat <where> <n> <from | to> <value>: the n-th trigger at that zone / NPC
            auto ts = ed.triggers_at(argv[a + 3]);
            size_t n = (size_t)std::atol(argv[a + 4]);
            if (n >= ts.size()) { std::fprintf(stderr, "only %zu triggers there\n", ts.size()); return 1; }
            EvTrigger &t = *ed.trigger_mut(ts[n]);
            std::string what = argv[a + 5], val = argv[a + 6];
            bool ok = false;
            if (what == "where") ok = ed.set_trigger_string(t, t.at_where, t.where, val);
            if (what == "kind") {  // (kind zone | talk: what starts it)
                uint64_t k = val == "zone" ? 0xbd5314ec693575d4ull : val == "talk" ? 0xab00e1a6f5d27687ull : kind_by_id(val);
                if ((ok = ed.set_u64(t.path, t.at_where_kind, k))) t.where_kind = k;
            }
            if (what == "akind") {  // (akind <n>=<game id>: the n-th action's kind: akind 0=flag_set)
                size_t eq = val.find('=');
                size_t n2 = (size_t)std::atol(val.substr(0, eq).c_str());
                uint64_t k = kind_by_id(eq == std::string::npos ? "" : val.substr(eq + 1));
                if (k && n2 < t.actions.size() && (ok = ed.set_u64(t.path, t.actions[n2].at_kind, k))) t.actions[n2].kind = k;
            }
            if (what == "arg" && val.find(':') != std::string::npos) {  // (arg <n>:<k>=<value>: the n-th action's)
                size_t c2 = val.find(':'), eq = val.find('=');
                size_t n2 = (size_t)std::atol(val.c_str()), k = (size_t)std::atol(val.substr(c2 + 1).c_str());
                std::string v2 = eq == std::string::npos ? "" : val.substr(eq + 1);
                if (n2 < t.actions.size() && k < t.actions[n2].args.size()) ok = ed.set_trigger_string(t, t.actions[n2].at_args[k], t.actions[n2].args[k], v2);
            } else             if (what == "arg") {  // (arg <k>=<value>: the first action's k-th argument)
                size_t eq = val.find('=');
                size_t k = (size_t)std::atol(val.substr(0, eq).c_str());
                std::string v2 = eq == std::string::npos ? "" : val.substr(eq + 1);
                if (!t.actions.empty() && k < t.actions[0].args.size()) ok = ed.set_trigger_string(t, t.actions[0].at_args[k], t.actions[0].args[k], v2);
            }
            for (EvCond &c : t.conds)
                if (!ok && !c.work.empty() && what != "arg" && what != "where" && what != "kind" && what != "akind") ok = what == "from" ? ed.set_trigger_string(t, c.at_from, c.from, val) : ed.set_trigger_string(t, c.at_to, c.to, val);
            if (!ok || !ed.save(g, err)) { std::fprintf(stderr, "not set %s\n", err.c_str()); return 1; }
            std::printf("%s (%s) - saved\n", ed.describe(t).c_str(), t.path.c_str());
        } else if (cmd == "events" && argc - a > 5 && std::string(argv[a + 2]) == "set") {
            // --mod <dir> events set <script> <where | from | to | run> <value>: its first trigger changed, saved into the mod
            auto ts = ed.triggers_of(argv[a + 3]);
            if (ts.empty()) { std::fprintf(stderr, "no trigger runs %s\n", argv[a + 3]); return 1; }
            EvTrigger &t = *ed.trigger_mut(ts[0]);
            std::string what = argv[a + 4], val = argv[a + 5] == std::string("-") ? "" : argv[a + 5];
            bool ok = false;
            if (what == "where") ok = ed.set_trigger_string(t, t.at_where, t.where, val);
            for (EvCond &c : t.conds) {
                if (ok || c.work.empty()) continue;
                if (what == "from") ok = ed.set_trigger_string(t, c.at_from, c.from, val);
                if (what == "to") ok = ed.set_trigger_string(t, c.at_to, c.to, val);
            }
            for (EvAction &ac : t.actions)
                for (size_t k = 0; k < ac.args.size() && !ok && what == "run"; k++)
                    if (ac.args[k] == ac.script() && k < ac.at_args.size()) ok = ed.set_trigger_string(t, ac.at_args[k], ac.args[k], val);
            if (!ok) { std::fprintf(stderr, "nothing to set there\n"); return 1; }
            if (!ed.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s (%s) - saved\n", ed.describe(t).c_str(), t.path.c_str());
        } else if (cmd == "events" && argc - a > 6 && std::string(argv[a + 2]) == "zone") {
            // --mod <dir> events zone <area> <zone> <work | from | to> <value>: its first variant's condition, saved
            EvZone *z = ed.zone_mut(g, argv[a + 3], argv[a + 4]);
            if (!z || z->variants.empty()) { std::fprintf(stderr, "no zone %s\n", argv[a + 4]); return 1; }
            EvCond &c = z->variants[0].when;
            std::string what = argv[a + 5], val = argv[a + 6] == std::string("-") ? "" : argv[a + 6];
            bool ok = what == "work" ? ed.set_string(z->path, c.at_work, c.work, val) : what == "from" ? ed.set_string(z->path, c.at_from, c.from, val)
                                                                                  : ed.set_string(z->path, c.at_to, c.to, val);
            if (!ok || !ed.save(g, err)) { std::fprintf(stderr, "not set %s\n", err.c_str()); return 1; }
            std::printf("zone %s now: %s - saved\n", z->name.c_str(), c.text().c_str());
        } else if (cmd == "events" && argc - a > 2 && std::string(argv[a + 2]) == "phases") {  // (the story's phases, in order)
            for (const EvPhase &p : ed.phases(g)) std::printf("%6d  %s\n", p.phase, ed.describe(p).c_str());
        } else if (cmd == "events" && argc - a > 7 && std::string(argv[a + 2]) == "addzone") {
            // --mod <dir> events addzone <area> x y z <text>: a new trigger zone there saying text when you walk in
            float p[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
            std::string zone = ed.add_zone(g, argv[a + 3], p, err), label;
            if (zone.empty()) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            if (std::getenv("LS_NOMSG")) {  // (tests: the zone only)
                if (!ed.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
                std::printf("zone %s - saved\n", zone.c_str());
                return 0;
            }
            int k = ed.add_message_trigger(g, argv[a + 3], false, zone, "", argv[a + 7], label, err);
            if (k < 0 || !ed.save(g, err) || !messages().save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("zone %s: %s (%s) - saved\n", zone.c_str(), ed.describe(ed.triggers()[(size_t)k]).c_str(), ed.triggers()[(size_t)k].file.c_str());
        } else if (cmd == "events" && argc - a > 5 && std::string(argv[a + 2]) == "owntalk") {
            // --mod <dir> events owntalk <area> <npc> <text> [work value]: in the editor's own trigger file, talking to
            // the NPC says text (when work = value, if given)
            std::string area = argv[a + 3], npc = argv[a + 4], dat = "script/z_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + ".dat";
            std::string label = "msg_own_" + npc + "_" + std::to_string(ed.triggers().size());
            if (!messages().add_line(g, "bin/message/English/" + dat, label, std::string("[VAR BD06 0000]") + argv[a + 5])) { std::fprintf(stderr, "no %s\n", dat.c_str()); return 1; }
            EvTriggerDef d;
            d.where_kind = 0xab00e1a6f5d27687ull, d.where = npc;
            if (argc - a > 7) d.conds.push_back({0x2041c674206fe0a7ull, 0xb763cbe88b6f844full, argv[a + 6], argv[a + 7], ""});
            d.actions.push_back({0xea08f03627ca535full, {label, dat, npc}});
            int k = ed.add_own_trigger(g, d, err);
            if (k < 0 || !ed.save(g, err) || !messages().save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s - saved\n", ed.describe(ed.triggers()[(size_t)k]).c_str());
        } else if (cmd == "events" && argc - a > 3 && (std::string(argv[a + 2]) == "rmtrigger" || std::string(argv[a + 2]) == "rmzone" ||
                                                       std::string(argv[a + 2]) == "rmphase")) {
            // --mod <dir> events rmtrigger <where> [n]: the n-th (0) trigger starting at that zone / NPC out of its file;
            // events rmzone <area> <zone>: the zone (its triggers stay); events rmphase <number>: that story phase
            std::string what = argv[a + 2];
            bool ok = false;
            if (what == "rmtrigger") {
                auto ts = ed.triggers_at(argv[a + 3]);
                size_t n = argc - a > 4 ? (size_t)std::atoi(argv[a + 4]) : 0;
                if (n >= ts.size()) { std::fprintf(stderr, "%zu triggers start at %s\n", ts.size(), argv[a + 3]); return 1; }
                std::string d = ed.describe(*ts[n]);
                ok = ed.remove_trigger(*ts[n], err);
                if (ok) std::printf("removed: %s\n", d.c_str());
            } else if (what == "rmzone" && argc - a > 4) {
                ok = ed.remove_zone(g, argv[a + 3], argv[a + 4], err);
                if (ok) std::printf("removed zone %s (%zu zones left in %s)\n", argv[a + 4], ed.zones(g, argv[a + 3]).size(), argv[a + 3]);
            } else if (what == "rmphase") {
                std::vector<EvPhase> &ps = ed.phases(g);
                int k = -1;
                for (size_t i = 0; i < ps.size(); i++) if (ps[i].phase == std::atoi(argv[a + 3])) k = (int)i;
                ok = k >= 0 && ed.remove_phase(g, k, err);
                if (ok) std::printf("removed phase %s (%zu left)\n", argv[a + 3], ed.phases(g).size());
                else if (k < 0) err = "no phase " + std::string(argv[a + 3]);
            }
            if (!ok || !ed.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        } else if (cmd == "events" && argc - a > 5 && std::string(argv[a + 2]) == "addtalk") {
            // --mod <dir> events addtalk <area> <npc> <text>: talking to the NPC has them say text
            std::string label;
            int k = ed.add_message_trigger(g, argv[a + 3], true, argv[a + 4], argv[a + 4], argv[a + 5], label, err, npc_speaker(g, argv[a + 4]));
            if (k < 0 || !ed.save(g, err) || !messages().save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s (%s) - saved\n", ed.describe(ed.triggers()[(size_t)k]).c_str(), ed.triggers()[(size_t)k].file.c_str());
        } else if (cmd == "events" && argc - a > 2 && std::string(argv[a + 2]) == "movescan") {
            // (the scripts moving one character the most: FObjMove per object, and their camera / message counts)
            for (const EvScript &sc : ed.scripts()) {
                EvScriptEdit *e = ed.script_edit(g, sc.name);
                if (!e) continue;
                std::map<std::string, int> moves;
                int cams = 0, msgs = 0, stmts = 0;
                for (const LuaMethod &m : e->methods)
                    for (const LuaStmt &st : e->listing.stmts[m.path]) {
                        stmts++;
                        const std::string &t = st.text;
                        cams += t.find("Camera") != std::string::npos;
                        msgs += t.find("Msg") != std::string::npos;
                        size_t k = t.find("FObjMove(");
                        if (k == std::string::npos) continue;
                        size_t q1 = t.find('"', k), q2 = q1 == std::string::npos ? q1 : t.find('"', q1 + 1);
                        if (q2 != std::string::npos) moves[t.substr(q1 + 1, q2 - q1 - 1)]++;
                    }
                for (auto &[o, n] : moves)
                    if (n >= 4) std::printf("%3d moves %-28s %-24s stmts %3d cams %2d msgs %2d\n", n, o.c_str(), sc.name.c_str(), stmts, cams, msgs);
            }
        } else if (cmd == "events" && argc - a > 8 && std::string(argv[a + 2]) == "walkroute") {
            // --mod <dir> events walkroute <npc> <script name> <run 0|1> x y z [x y z...]: talking to the NPC has them walk
            // through the points (a new event, its Body compiled)
            std::string npc = argv[a + 3], name = argv[a + 4];
            std::vector<std::array<float, 3>> pts;
            for (int i = a + 6; i + 2 < argc; i += 3) pts.push_back({(float)std::atof(argv[i]), (float)std::atof(argv[i + 1]), (float)std::atof(argv[i + 2])});
            bool rt = std::getenv("LS_REALTIME") != nullptr;  // (a real-time event: the player keeps control and follows)
            EvWalkOptions wo;  // (LS_LINES="a|b|": lines per point; LS_WARN=0|1|<text>: no come-back lines, Laventon's, that one)
            wo.run = std::atoi(argv[a + 5]) != 0, wo.realtime = rt, wo.speaker = npc_speaker(g, npc);
            std::printf("speaker %016llx %s\n", (unsigned long long)wo.speaker, speaker_tag(g, wo.speaker).c_str());
            if (const char *ls = std::getenv("LS_LINES")) {
                std::string x = ls, cur;
                for (char ch : x + "|") { if (ch == '|') wo.lines.push_back(cur), cur.clear(); else cur += ch; }
            }
            if (const char *st = std::getenv("LS_STYLE")) wo.style = std::atoi(st);
            if (const char *w = std::getenv("LS_WARN")) {
                std::string x = w;
                if (x == "0") wo.warn = 0;
                else if (x != "1") wo.warn = 2, wo.warn_text[0] = x;
            }
            if (!ed.new_walk_event(g, name, npc, pts, wo, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            EvTriggerDef d;
            d.where_kind = 0xab00e1a6f5d27687ull, d.where = npc;
            if (const char *z = std::getenv("LS_ZONE")) d.where_kind = 0xbd5314ec693575d4ull, d.where = z;  // (tests: entering that zone starts it)
            if (rt) d.actions.push_back({0x1608695374913ba9ull, {script_class(name), "TRUE"}}), d.actions.push_back({0x6c0a8d2940d8f34aull, {}});  // (call_ / finish_real_time_event)
            else d.actions.push_back({0x466c5dfffa6047deull, {script_class(name)}});  // (call_event)
            int k = ed.add_own_trigger(g, d, err);
            if (k < 0 || !ed.save(g, err) || !messages().save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s - saved\n%s", ed.describe(ed.triggers()[(size_t)k]).c_str(), ed.script_text(g, name).c_str());
        } else if (cmd == "events" && argc - a > 4 && std::string(argv[a + 2]) == "newscript") {
            // --mod <dir> events newscript <from> <name>: a new event script, a copy of from's (its class renamed)
            if (!ed.new_script(g, argv[a + 3], argv[a + 4], err) || !ed.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s made from %s - saved\n", argv[a + 4], argv[a + 3]);
        } else if (cmd == "events" && argc - a > 5 && std::string(argv[a + 2]) == "setcode") {
            // --mod <dir> events setcode <script> <method> <file.lua>: the method's code compiled from the file's Lua (the
            // script editor's: self / a0 the event, H("name") a name hash, r20.<Class>.<Command>(...); Body ends return 0)
            Bytes src;
            if (!read_file(argv[a + 5], src)) { std::fprintf(stderr, "can't read %s\n", argv[a + 5]); return 1; }
            if (!ed.set_method_source(g, argv[a + 3], argv[a + 4], std::string(src.begin(), src.end()), err) || !ed.save(g, err)) {
                std::fprintf(stderr, "%s\n", err.c_str());
                return 1;
            }
            std::printf("%s.%s compiled - saved\n%s", argv[a + 3], argv[a + 4], ed.script_text(g, argv[a + 3]).c_str());
        } else if (cmd == "events" && argc - a > 3 && std::string(argv[a + 2]) == "commands") {
            // events commands <script>: the commands its chunk defines (all its code can call), with their parameter counts
            if (!ed.script_edit(g, argv[a + 3])) { std::fprintf(stderr, "no script %s\n", argv[a + 3]); return 1; }
            std::vector<EvCommandInfo> cs = ed.script_commands(g, argv[a + 3]);
            for (const EvCommandInfo &c : cs) std::printf("%s.%s  %d%s\n", c.cls.c_str(), c.name.c_str(), c.nparams, c.varargs ? " + ..." : "");
            std::printf("%zu commands\n", cs.size());
        } else if (cmd == "events" && argc - a > 4 && std::string(argv[a + 2]) == "addtrigger") {
            // --mod <dir> events addtrigger <where> <n>: a copy of the n-th trigger there, added to its file
            auto ts = ed.triggers_at(argv[a + 3]);
            size_t n = (size_t)std::atol(argv[a + 4]);
            if (n >= ts.size()) { std::fprintf(stderr, "only %zu triggers there\n", ts.size()); return 1; }
            int k = ed.add_trigger(*ts[n], err);
            if (k < 0 || !ed.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("added: %s (%s) - saved\n", ed.describe(ed.triggers()[(size_t)k]).c_str(), ed.triggers()[(size_t)k].file.c_str());
        } else if (cmd == "events" && argc - a > 3 && std::string(argv[a + 2]) == "addphase") {
            // --mod <dir> events addphase <phase>: a copy of that phase, numbered just after it
            int like = -1, i = 0;
            for (const EvPhase &p : ed.phases(g)) { if (p.phase == std::atoi(argv[a + 3])) like = i; i++; }
            int k = ed.add_phase(g, like, err);
            if (k < 0 || !ed.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("added phase %d: %s - saved\n", ed.phases(g)[(size_t)k].phase, ed.describe(ed.phases(g)[(size_t)k]).c_str());
        } else if (cmd == "events" && argc - a > 4 && std::string(argv[a + 2]) == "phasenum") {
            // --mod <dir> events phasenum <phase> <new number>: that entry renumbered (the story jumps to it from the one before)
            int from = std::atoi(argv[a + 3]), to = std::atoi(argv[a + 4]), n = 0;
            for (EvPhase &p : ed.phases(g))
                if (p.phase == from && ed.set_phase_number(p, to)) { n++; break; }
            if (!n || !ed.save(g, err)) { std::fprintf(stderr, "not set %s\n", err.c_str()); return 1; }
            std::printf("phase %d is now %d - saved\n", from, to);
        } else if (cmd == "events" && argc - a > 5 && std::string(argv[a + 2]) == "phaseset") {
            // --mod <dir> events phaseset <from>-<to> <cond> <value>: those phases' first condition (its flag) set to value
            // (events phaseset 12000-12600 cond FEVE_EV000040_END: the story moves on through them at once)
            int lo = 0, hi = 0;
            if (std::sscanf(argv[a + 3], "%d-%d", &lo, &hi) < 2) hi = lo = std::atoi(argv[a + 3]);
            std::string val = argv[a + 5];
            int n = 0;
            for (EvPhase &p : ed.phases(g)) {
                if (p.phase < lo || p.phase > hi || p.conds.empty()) continue;
                EvCond &c = p.conds[0];
                if (ed.set_string(EventData::phase_path(), c.at_work, c.work, val)) n++;
                std::printf("%6d  %s\n", p.phase, ed.describe(p).c_str());
            }
            if (!n || !ed.save(g, err)) { std::fprintf(stderr, "not set %s\n", err.c_str()); return 1; }
            std::printf("%d phase(s) changed - saved\n", n);
        } else if (cmd == "events" && argc - a > 2 && std::string(argv[a + 2]) == "kinds") {  // (the kind hashes, each with an example)
            std::map<std::string, std::pair<int, std::string>> k;
            for (const EvTrigger &t : ed.triggers()) {
                auto note = [&](const char *what, uint64_t h, const std::string &ex) {
                    auto &e = k[std::string(what) + " " + hex64(h)];
                    if (!e.first++) e.second = ex;
                };
                note("where", t.where_kind, t.where);
                for (const EvCond &c : t.conds) note("cond", c.kind, c.text()), note("value", c.value, hex64(c.kind) + " " + c.text());
                for (const EvAction &a : t.actions) { std::string x; for (auto &s2 : a.args) x += s2 + " "; note("action", a.kind, x); }
            }
            for (auto &[n, e] : k) std::printf("%-24s %5d  %s\n", n.c_str(), e.first, e.second.c_str());
            if (const char *want = std::getenv("LS_KIND")) {  // (that kind's triggers, described)
                int shown = 0;
                for (const EvTrigger &t : ed.triggers()) {
                    bool has = hex64(t.where_kind) == want;
                    for (const EvCond &c : t.conds) has |= hex64(c.kind) == want;
                    for (const EvAction &x : t.actions) has |= hex64(x.kind) == want;
                    if (has && shown++ < 4) std::printf("  [%s] %s\n", t.file.c_str(), ed.describe(t).c_str());
                }
            }
        } else if (cmd == "events") {
            std::printf("%zu scripts, %zu triggers\n", ed.scripts().size(), ed.triggers().size());
            for (const EvScript &s : ed.scripts()) {
                auto ts = ed.triggers_of(s.name);
                std::printf("  %-10s %-34s %-14s %zu trigger(s)%s\n", s.group.c_str(), s.name.c_str(), ed.area_of(s.name).c_str(), ts.size(),
                            ts.empty() ? "" : ("  " + trig(*ts[0])).c_str());
            }
        } else if (cmd == "event") {
            for (const EvTrigger *t : ed.triggers_of(argv[a + 2])) std::printf("-- %s\n--   (%s)\n", ed.describe(*t).c_str(), t->file.c_str());
            std::fputs(ed.script_text(g, argv[a + 2]).c_str(), stdout);
        } else {
            for (const EvZone &z : ed.zones(g, argv[a + 2])) {
                std::printf("zone %s  size %.1f %.1f %.1f\n", z.name.c_str(), z.size[0], z.size[1], z.size[2]);
                for (const auto &v : z.variants) std::printf("    at %.1f %.1f %.1f  yaw %.1f  %s\n", v.pos[0], v.pos[1], v.pos[2], v.rot[1], v.when.text().c_str());
                for (const EvTrigger *t : ed.triggers_at(z.name)) std::printf("    trigger %s\n", trig(*t).c_str());
            }
            for (const EvPath &p : ed.paths(g, argv[a + 2])) std::printf("path %s  %zu points from %.1f %.1f %.1f\n", p.name.c_str(), p.points.size(), p.points.empty() ? 0 : p.points[0][0], p.points.empty() ? 0 : p.points[0][1], p.points.empty() ? 0 : p.points[0][2]);
        }
    } else if (cmd == "evplay" && argc - a > 2) {  // evplay <event script> [frames]: the event run (the editor's player, its commands printed)
        g.names().load_list(names_default_pla());
        g.refresh_names();
        EventData &ed = event_data();
        ed.load(g, err);
        struct Print : EvHost {
            EventData *ed; Game *g; long *fr; std::map<std::string, int> notes;
            void out(const std::string &s) { std::printf("[%5ld] %s\n", *fr, s.c_str()); }
            static std::string v3(const float p[3]) { char b[64]; std::snprintf(b, sizeof b, "%.2f %.2f %.2f", p[0], p[1], p[2]); return b; }
            void place(const std::string &o, const float p[3], float y, bool hy) override { out("place " + o + " at " + v3(p) + (hy ? " yaw " + std::to_string((int)y) : "")); }
            void move(const std::string &o, const float p[3], bool run) override { out(std::string(run ? "run " : "walk ") + o + " to " + v3(p)); }
            bool moving(const std::string &) override { return false; }
            void turn(const std::string &o, float y) override { out("turn " + o + " " + std::to_string((int)y)); }
            void look_at(const std::string &o, const std::string &t) override { out(o + " looks at " + t); }
            void visible(const std::string &o, bool on) override { out((on ? "show " : "hide ") + o); }
            void create(const std::string &o, bool pk, const std::string &m, const float p[3], float y) override { out(std::string("create ") + (pk ? "Pokemon " : "NPC ") + o + " (" + m + ") at " + v3(p) + " yaw " + std::to_string((int)y)); }
            void remove(const std::string &o) override { out("remove " + o); }
            void camera(int f, const float e[3], const float t[3]) override { out("camera over " + std::to_string(f) + " frames: eye " + v3(e) + " -> " + v3(t)); }
            bool camera_moving() override { return false; }
            void camera_end() override { out("camera end"); }
            void say(const std::string &w, const std::string &l) override { out(w + " says " + l + ": " + ed->line_text(*g, l)); }
            bool waiting_for_key() override { return false; }
            void close_message() override {}
            void fade(bool o, int f) override { out(std::string(o ? "fade out " : "fade in ") + std::to_string(f)); }
            bool fading() override { return false; }
            void note(const std::string &w) override { if (!notes[w]++ && std::getenv("LS_EV_TRACE")) out("(" + w + ")"); }
        } pr;
        long fr = 0;
        pr.ed = &ed, pr.g = &g, pr.fr = &fr;
        std::string path = "bin/haxe/release/event/" + std::string(argv[a + 2]) + ".blua";
        int fi = g.find(fnv1a64(path));
        Bytes b;
        if (fi < 0 || !g.read(g.files()[fi], b, err)) { std::fprintf(stderr, "no script %s\n", path.c_str()); return 1; }
        EventRun run;
        if (!run.start(b, argv[a + 2], &pr, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        long maxf = argc - a > 3 ? std::atol(argv[a + 3]) : 100000;
        while (fr < maxf && run.frame()) fr++;
        std::printf("%s after %ld frames%s%s\n", run.done() ? "ended" : "stopped", fr, run.error().empty() ? "" : ": ", run.error().c_str());
        std::printf("other commands (not shown):");
        for (auto &[k, n] : pr.notes) std::printf(" %s x%d", k.c_str(), n);
        std::printf("\n");
    } else if (cmd == "evreplace" && argc - a > 4) {  // --mod <dir> evreplace <event> <value> <new value>: every use of that value in its class
        g.names().load_list(names_default_pla());
        g.refresh_names();
        std::string path = "bin/haxe/release/event/" + std::string(argv[a + 2]) + ".blua";
        int fi = g.find(fnv1a64(path));
        Bytes b;
        LuaProto lp;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !lua_read(b, lp, err)) { std::fprintf(stderr, "no script %s\n", path.c_str()); return 1; }
        LuaListing L = lua_listing(lp);
        std::string cls = lower_copy(script_class(argv[a + 2])), from = argv[a + 3], to = argv[a + 4];
        int n = 0;
        for (const LuaMethod &m : L.methods) {
            if (lower_copy(m.cls) != cls) continue;
            for (auto &[pth, st] : L.stmts) {  // (the method and the functions inside it)
                if (pth.size() < m.path.size() || !std::equal(m.path.begin(), m.path.end(), pth.begin())) continue;
                for (const LuaStmt &x : st)
                    for (const LuaKRef &r : x.ks) {
                        LuaConst c = lua_proto(lp, r.path)->k[r.k];
                        std::string t = c.kind == LuaConst::Str ? c.s : lua_const_text(c);
                        if (t != from) continue;
                        if (c.kind == LuaConst::Str) c.s = to;
                        else if (c.kind == LuaConst::Int) c.i = std::atoll(to.c_str());
                        else if (c.kind == LuaConst::Num) c.n = std::atof(to.c_str());
                        bool shared;
                        if (lua_set_const(lp, r, c, shared, err)) n++;
                    }
            }
        }
        if (!n) { std::fprintf(stderr, "no %s in %s\n", from.c_str(), argv[a + 2]); return 1; }
        g.names().add(path), g.refresh_names();
        if (!g.write_mod(g.files()[fi], lua_write(lp), err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%d use(s) of %s -> %s in %s (saved)\n", n, from.c_str(), to.c_str(), argv[a + 2]);
    } else if ((cmd == "evlist" && argc - a > 2) || (cmd == "evset" && argc - a > 6)) {
        // evlist <event>: its methods' statements and the values in them; --mod <dir> evset <event> <method> <statement> <value #> <new value>
        g.names().load_list(names_default_pla());
        g.refresh_names();
        std::string path = "bin/haxe/release/event/" + std::string(argv[a + 2]) + ".blua";
        int fi = g.find(fnv1a64(path));
        Bytes b;
        LuaProto lp;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !lua_read(b, lp, err)) { std::fprintf(stderr, "no script %s %s\n", path.c_str(), err.c_str()); return 1; }
        LuaListing L = lua_listing(lp);
        std::string cls = script_class(argv[a + 2]);
        if (cmd == "evlist") {
            if (std::getenv("LS_ALLM")) for (const LuaMethod &m : L.methods) std::printf("class %s method %s\n", m.cls.c_str(), m.name.c_str());
            for (const LuaMethod &m : L.methods) {
                if (lower_copy(m.cls) != lower_copy(cls)) continue;
                const auto &st = L.stmts[m.path];
                std::printf("== %s.%s: %zu statements\n", m.cls.c_str(), m.name.c_str(), st.size());
                for (size_t i = 0; i < st.size() && i < 60; i++) {
                    std::string t = st[i].text.substr(0, st[i].text.find('\n'));
                    std::printf("  %3zu %s\n", i, t.substr(0, 140).c_str());
                    for (size_t k = 0; k < st[i].ks.size(); k++) {
                        const LuaProto *p = lua_proto(lp, st[i].ks[k].path);
                        std::printf("        [%zu] %s (pc %d %c K%d)\n", k, p ? lua_const_text(p->k[st[i].ks[k].k]).c_str() : "?", st[i].ks[k].pc, st[i].ks[k].field, st[i].ks[k].k);
                    }
                }
            }
        } else {
            std::string meth = argv[a + 3];
            size_t si = (size_t)std::atol(argv[a + 4]), ki = (size_t)std::atol(argv[a + 5]);
            std::string val = argv[a + 6];
            for (const LuaMethod &m : L.methods) {
                if (lower_copy(m.cls) != lower_copy(cls) || m.name != meth) continue;
                const auto &st = L.stmts[m.path];
                if (si >= st.size() || ki >= st[si].ks.size()) { std::fprintf(stderr, "no such statement / value\n"); return 1; }
                const LuaKRef &r = st[si].ks[ki];
                LuaConst c = lua_proto(lp, r.path)->k[r.k];
                if (c.kind == LuaConst::Str) c.s = val;
                else if (c.kind == LuaConst::Int) c.i = std::atoll(val.c_str());
                else if (c.kind == LuaConst::Num) c.n = std::atof(val.c_str());
                else if (c.kind == LuaConst::Bool) c.b = val == "true";
                bool shared;
                if (!lua_set_const(lp, r, c, shared, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
                Bytes out = lua_write(lp);
                g.names().add(path), g.refresh_names();
                if (!g.write_mod(g.files()[fi], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
                std::printf("set %s.%s #%zu [%zu] = %s%s (saved, %zu bytes)\n", cls.c_str(), meth.c_str(), si, ki, lua_const_text(c).c_str(), shared ? " - every use: the function has too many constants" : "", out.size());
                return 0;
            }
            std::fprintf(stderr, "no method %s\n", meth.c_str());
            return 1;
        }
    } else if (cmd == "places") {  // places: the levels with their names and groups
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::string last;
        for (const Place &p : game_places(g)) {
            if (p.group != last) std::printf("%s\n", (last = p.group).c_str());
            std::printf("  %-48s %-26s %s\n", p.name.c_str(), p.id.c_str(), p.open.c_str());
        }
    } else if (cmd == "pokemon") {  // pokemon [area]: the spawners and what they spawn (Arceus: every area / that one; Z-A: all)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        PokemonData &pd = pokemon_data();
        if (!pd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int spawners = 0, modelled = 0, idles = 0;
        std::map<int, int> species;
        auto count = [&](const PokemonSpawn &s) {
            spawners++;
            NpcPart p;
            const Encounter *best = nullptr;
            for (const Encounter &e : s.encounters) { species[e.species]++; if (!best || e.weight > best->weight) best = &e; }
            bool ok = best && pd.part(g, best->species, best->form, p);
            modelled += ok;
            idles += ok && !p.idle.empty();
            if (!ok && best && std::getenv("LS_MISSING")) std::printf("  no model: species %d form %d\n", best->species, best->form);
        };
        if (g.kind() == GameKind::Arceus) {
            std::vector<std::string> areas;
            for (const FileRef &f : g.files()) {
                const std::string &q = f.path;
                size_t k = q.find("/spawner/spawner_data.bin");
                if (q.rfind("bin/field/param/placement/", 0) == 0 && k != std::string::npos) areas.push_back(q.substr(26, k - 26));
            }
            std::sort(areas.begin(), areas.end());
            areas.erase(std::unique(areas.begin(), areas.end()), areas.end());
            for (const std::string &ar : areas) {
                if (argc - a > 2 && ar != argv[a + 2]) continue;
                std::vector<PokemonSpawn> v = pd.arceus_area(g, ar);
                for (const PokemonSpawn &s : v) {
                    count(s);
                    if (std::getenv("LS_LIST"))  // (each spawner: its file index, place, what it spawns)
                        std::printf("  #%s at %.0f %.0f %.0f  %s Lv %d-%d (%zu kinds)\n", s.id.c_str(), s.pos[0], s.pos[1], s.pos[2],
                                    pd.name(g, s.encounters[0].species).c_str(), s.encounters[0].min_level, s.encounters[0].max_level, s.encounters.size());
                }
                std::printf("%s: %zu spawners%s%s\n", ar.c_str(), v.size(), v.empty() ? "" : ", e.g. ", v.empty() ? "" : v[0].summary(g).c_str());
            }
        } else {
            std::vector<std::string> names;
            for (const FileRef &f : g.files())
                if (f.path.find("_pokemon_spawner") != std::string::npos && f.path.size() > 8 && f.path.compare(f.path.size() - 8, 8, "_0.trscn") == 0) {
                    Bytes b;
                    Scene sc;
                    if (!g.read(f, b, err) || !sc.parse(b, err)) continue;
                    for (const SceneEntry &e : sc.entries) {
                        if (e.data + e.size > b.size()) continue;
                        fb::Table t = fb::Table::root(fb::Buf{b.data() + e.data, e.size});
                        std::string nm(t.string(0));
                        if (const PokemonSpawn *s = pd.by_object(nm)) {
                            count(*s);
                            if (names.size() < 3) names.push_back(nm + ": " + s->summary(g));
                            if (const char *fl = std::getenv("LS_LIST"); fl && nm.find(fl) != std::string::npos)  // (LS_LIST=<name part>: those, and when)
                                std::printf("  %s [%s]: %s\n", nm.c_str(), s->when_text.c_str(), s->summary(g).c_str());
                        }
                    }
                }
            for (const std::string &n : names) std::printf("  %s\n", n.c_str());
        }
        std::printf("%d spawners, %d with a model shown (%d with an idle), %zu species\n", spawners, modelled, idles, species.size());
    } else if (cmd == "navmesh" && argc - a > 2) {  // navmesh <file.trnm | "all">: its navmeshes (all: every .trnm of the game)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::vector<std::string> files;
        if (std::string(argv[a + 2]) == "all") files = navmesh_files(g, "");
        else files.push_back(argv[a + 2]);
        int bad = 0;
        for (const std::string &p : files) {
            Bytes d;
            std::vector<NavMesh> ms;
            int fi = g.find(fnv1a64(p));
            if (fi < 0 || !g.read(g.files()[fi], d, err) || !parse_navmeshes(d, ms, err)) { std::printf("%s: %s\n", p.c_str(), err.c_str()); bad++; continue; }
            std::printf("%s:", p.c_str());
            for (const NavMesh &m : ms) std::printf(" [%zu faces, %zu verts, %.0f..%.0f x %.0f..%.0f z]", m.faces(), m.pos.size() / 3, m.lo[0], m.hi[0], m.lo[2], m.hi[2]);
            std::printf("\n");
        }
        std::printf("%zu files, %d unreadable\n", files.size(), bad);
    } else if (cmd == "navbuild" && argc - a > 3) {  // [--mod <dir>] navbuild <in> <out> [radius= height= climb= slope= cell= scale=
        // seed=x,y,z... clip=x0,y0,z0,x1,y1,z1 obj=<file> local=<file>]: a navmesh generated from collision (formats/navgen.h) - in: .glb /
        // .gltf / .obj / .trcol, or a .json list of solid boxes [{"min": [x,y,z], "max": [x,y,z]}] (several inputs: in1+in2). out: a game
        // path (into the mod) or, without --mod, a local file
        NavGenInput ni;
        NavAgent ag;
        float scale = 1;
        std::string objf, local;
        for (int k = a + 4; k < argc; k++) {
            std::string o = argv[k];
            auto val = [&](const char *key) { return o.rfind(key, 0) == 0 ? o.c_str() + std::strlen(key) : nullptr; };
            float v[6];
            if (auto x = val("radius=")) ag.radius = (float)std::atof(x);
            else if (auto x2 = val("height=")) ag.height = (float)std::atof(x2);
            else if (auto x3 = val("climb=")) ag.climb = (float)std::atof(x3);
            else if (auto x4 = val("slope=")) ag.slope = (float)std::atof(x4);
            else if (auto x5 = val("cell=")) ag.cell = (float)std::atof(x5);
            else if (auto xe = val("edge=")) ag.max_edge = (float)std::atof(xe);
            else if (auto x6 = val("scale=")) scale = (float)std::atof(x6);
            else if (auto x7 = val("obj=")) objf = x7;
            else if (auto x8 = val("local=")) local = x8;
            else if (auto x9 = val("seed="); x9 && std::sscanf(x9, "%f,%f,%f", &v[0], &v[1], &v[2]) == 3) ni.seeds.push_back({v[0], v[1], v[2]});
            else if (auto xa = val("clip="); xa && std::sscanf(xa, "%f,%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6) {
                ni.clip = true;
                for (int q = 0; q < 3; q++) ni.lo[q] = v[q], ni.hi[q] = v[3 + q];
            } else { std::fprintf(stderr, "navbuild: what is %s?\n", o.c_str()); return 2; }
        }
        std::string ins = argv[a + 2];
        for (size_t at = 0; at <= ins.size();) {
            size_t e = ins.find('+', at);
            if (e == std::string::npos) e = ins.size();
            std::string in = ins.substr(at, e - at);
            at = e + 1;
            if (in.size() > 5 && in.compare(in.size() - 5, 5, ".json") == 0) {
                Bytes jb;
                Json j;
                if (!read_file(in, jb) || !Json::parse(std::string(jb.begin(), jb.end()), j, err)) { std::fprintf(stderr, "%s: %s\n", in.c_str(), err.c_str()); return 1; }
                for (size_t i = 0; i < j.size(); i++) {
                    std::array<float, 6> b;
                    for (int q = 0; q < 3; q++) b[(size_t)q] = (float)j[i]["min"][(size_t)q].number() * scale, b[(size_t)q + 3] = (float)j[i]["max"][(size_t)q].number() * scale;
                    navgen_box(b, ni.tris);
                }
            } else if (!navgen_load(in, scale, ni.tris, err)) { std::fprintf(stderr, "%s: %s\n", in.c_str(), err.c_str()); return 1; }
        }
        HkNavMesh m;
        std::string log;
        Bytes file;
        if (!navgen_build(ni, ag, g.kind() == GameKind::ZA, m, log, err)) { std::fprintf(stderr, "%s%s\n", log.c_str(), err.c_str()); return 1; }
        std::printf("%s", log.c_str());
        if (!objf.empty()) navgen_obj(m, objf);
        if (!navgen_file(g, m, file, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%zu bytes\n", file.size());
        std::string out = argv[a + 3];
        if (!local.empty() && !write_file(local, file.data(), file.size())) { std::fprintf(stderr, "can't write %s\n", local.c_str()); return 1; }
        if (g.mod().empty()) { if (!write_file(out, file.data(), file.size())) { std::fprintf(stderr, "can't write %s\n", out.c_str()); return 1; } }
        else {
            g.names().add(out), g.refresh_names();
            const char *sib = g.kind() == GameKind::ZA ? "field/navmesh/navmesh/t1_i003_navmesh.trnm" : "bin/field/terrain/ha_area00_s09/navmesh/navmesh.trnm";
            if (!g.put_mod_file(sib, out, file, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s into the mod\n", out.c_str());
        }
    } else if (cmd == "navexport" && argc - a > 3) {  // navexport <.trnm: a local file or a game / mod path> <out.obj> [mesh #]: its faces as an OBJ
        Bytes d;
        HkNavFile nf;
        int fi = g.find(fnv1a64(argv[a + 2]));
        if (!(fi >= 0 ? g.read(g.files()[(size_t)fi], d, err) : read_file(argv[a + 2], d)) || !hknav_read(d, nf, err)) { std::fprintf(stderr, "%s: %s\n", argv[a + 2], err.c_str()); return 1; }
        size_t mi = argc - a > 4 ? (size_t)std::atoi(argv[a + 4]) : 0;
        if (mi >= nf.meshes.size() || !navgen_obj(nf.meshes[mi], argv[a + 3])) { std::fprintf(stderr, "no mesh %zu / can't write\n", mi); return 1; }
        std::string c = hknav_check(nf.meshes[mi]);
        std::printf("%zu faces, %zu vertices; check: %s\n", nf.meshes[mi].faces.size(), nf.meshes[mi].verts.size(), c.empty() ? "fine" : c.c_str());
    } else if (cmd == "navtest" && argc - a > 2) {  // navtest <all | path part>: every such game .trnm read and written again (the same bytes?),
        // checked (faces convex and wound as the game's, edges paired, the face tree holding every face), its tree and cluster graph
        // made again by the editor (checked, and every face found again through the new tree)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::string part = argv[a + 2] == std::string("all") ? "" : argv[a + 2];
        int files = 0, same = 0, skipped = 0, bad = 0, checked = 0, rebuilt = 0, found = 0, lost = 0;
        for (const std::string &p : navmesh_files(g, "")) {
            if (!part.empty() && p.find(part) == std::string::npos) continue;
            Bytes d, w;
            HkNavFile nf;
            files++;
            int fi = g.find(fnv1a64(p));
            if (fi < 0 || !g.read(g.files()[(size_t)fi], d, err)) { std::printf("%s: %s\n", p.c_str(), err.c_str()); bad++; continue; }
            if (!hknav_read(d, nf, err)) { std::printf("%s: not kept: %s\n", p.c_str(), err.c_str()); skipped++; continue; }
            if (!hknav_write(nf, d, w, err)) { std::printf("%s: write: %s\n", p.c_str(), err.c_str()); bad++; continue; }
            if (w == d) same++;
            else {
                size_t k = 0;
                while (k < w.size() && k < d.size() && w[k] == d[k]) k++;
                std::printf("%s: written again, %zu -> %zu bytes, first difference at %zu\n", p.c_str(), d.size(), w.size(), k);
                if (getenv("NAVTEST_DUMP")) write_file(getenv("NAVTEST_DUMP"), w.data(), w.size());
            }
            bool ok = true;
            for (size_t mi = 0; mi < nf.meshes.size(); mi++) {
                std::string c = hknav_check(nf.meshes[mi]);
                if (!c.empty()) { std::printf("%s mesh %zu: %s\n", p.c_str(), mi, c.c_str()); ok = false; }
                HkNavMesh m = nf.meshes[mi];
                HkNavGraph gr;
                hknav_build_tree(m, nf.za);
                hknav_build_graph(m, gr, nf.za);
                c = hknav_check(m);
                if (!c.empty()) { std::printf("%s mesh %zu rebuilt: %s\n", p.c_str(), mi, c.c_str()); ok = false; continue; }
                for (size_t f = 0; f < m.faces.size(); f += std::max<size_t>(1, m.faces.size() / 200)) {
                    float s[3] = {0, 0, 0};
                    const HkNavFace &F = m.faces[f];
                    for (int k = 0; k < F.n; k++) for (int q = 0; q < 3; q++) s[q] += m.verts[(size_t)m.edges[(size_t)(F.edge + k)].a][q] / F.n;
                    int got = hknav_find_face(m, s[0], s[1] + 0.05f, s[2]);
                    if (got == (int)f) found++;
                    else if (got < 0) lost++;
                    else found++;  // (an overlapping face above / below at that spot)
                }
                if (mi == 0) rebuilt++;
            }
            checked += ok;
        }
        std::printf("%d files: %d unreadable, %d with parts not kept, %d written again byte for byte, %d checked fine, %d trees + graphs rebuilt; "
                    "faces found through the new trees %d, missed %d\n", files, bad, skipped, same, checked, rebuilt, found, lost);
    } else if ((cmd == "colinfo" || cmd == "colexport") && argc - a > 2) {  // colinfo <.trcol>, colexport <.trcol> <out.obj>: a mesh
        // collision (formats/havokcol.h; a game path, or a local file): its sections, triangles, materials / as an OBJ (a group per material)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        Bytes d;
        int fi = g.find(fnv1a64(argv[a + 2]));
        if (fi >= 0) { if (!g.read(g.files()[fi], d, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; } }
        else if (!read_file(argv[a + 2], d)) { std::fprintf(stderr, "no such file\n"); return 1; }
        HkCol c;
        if (!hkcol_read(d, c, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::vector<ColTri> ts = hkcol_triangles(c);
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (auto &t : ts) for (auto &p : t.p) for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], p[k]), hi[k] = std::max(hi[k], p[k]);
        size_t quads = 0;
        for (auto &s : c.sections) for (auto &p : s.prims) quads += p[2] != p[3];
        std::printf("%s: Havok %s, %zu sections, %zu triangles (%zu quads), %.2f %.2f %.2f .. %.2f %.2f %.2f, key bits %d%s\n", argv[a + 2],
                    c.za ? "2022 (Z-A)" : "2020 (Arceus)", c.sections.size(), ts.size(), quads, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], c.key_bits,
                    c.za ? "" : (", data size " + std::to_string(c.mesh_data_size)).c_str());
        std::vector<size_t> per(c.mats.size() + 1, 0);
        for (auto &t : ts) per[std::min<size_t>(t.mat, c.mats.size())]++;
        for (size_t i = 0; i < c.mats.size(); i++) std::printf("  material %zu %s: %zu triangles\n", i, c.mats[i].c_str(), per[i]);
        if (cmd == "colexport") {
            std::string o = "# " + std::string(argv[a + 2]) + "\n";
            char ln[160];
            for (auto &t : ts) for (auto &p : t.p) { std::snprintf(ln, sizeof ln, "v %.5f %.5f %.5f\n", p[0], p[1], p[2]); o += ln; }
            for (size_t m = 0; m <= c.mats.size(); m++) {
                bool any = false;
                for (size_t i = 0; i < ts.size(); i++) {
                    if (std::min<size_t>(ts[i].mat, c.mats.size()) != m) continue;
                    if (!any) o += "g " + (m < c.mats.size() ? c.mats[m] : std::string("none")) + "\nusemtl " + (m < c.mats.size() ? c.mats[m] : std::string("none")) + "\n", any = true;
                    std::snprintf(ln, sizeof ln, "f %zu %zu %zu\n", 3 * i + 1, 3 * i + 2, 3 * i + 3);
                    o += ln;
                }
            }
            if (!write_file(argv[a + 3], (const uint8_t *)o.data(), o.size())) { std::fprintf(stderr, "can't write %s\n", argv[a + 3]); return 1; }
            std::printf("%s written\n", argv[a + 3]);
        }
    } else if (cmd == "colbuild" && argc - a > 3) {  // [--mod <dir>] colbuild <in.glb|gltf|obj> <game path .trcol> [scale=<s>] [mat=<name>]
        // [local=<file>] [beside=<file>]: a mesh collision made from the file's triangles (formats/havokcol.h). A glTF material named as a
        // surface ("attr_shiba", Arceus "attribute_soil"...) gives its triangles that surface, the rest get mat= (Z-A attr_dairiseki,
        // Arceus attribute_wood). Into the mod (Arceus: into the .gfpak of beside=, default the room collisions' collision.gfpak),
        // and/or a local file
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        ImportScene sc;
        if (!load_import(argv[a + 2], sc, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string out = argv[a + 3], local, beside, defmat = g.kind() == GameKind::ZA ? "attr_dairiseki" : "attribute_wood";
        float scale = 1;
        for (int k = a + 4; k < argc; k++) {
            std::string o = argv[k];
            if (o.rfind("scale=", 0) == 0) scale = (float)std::atof(o.c_str() + 6);
            else if (o.rfind("mat=", 0) == 0) defmat = o.substr(4);
            else if (o.rfind("local=", 0) == 0) local = o.substr(6);
            else if (o.rfind("beside=", 0) == 0) beside = o.substr(7);
        }
        std::vector<std::string> mats = {defmat};
        std::vector<ColTri> tris;
        for (const ImportPrim &p : sc.prims) {
            uint16_t mi = 0;
            if (p.material.rfind("attr", 0) == 0) {
                auto it = std::find(mats.begin(), mats.end(), p.material);
                mi = (uint16_t)(it - mats.begin());
                if (it == mats.end()) mats.push_back(p.material);
            }
            for (size_t i = 0; i + 2 < p.idx.size(); i += 3) {
                ColTri t;
                for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) t.p[j][k] = p.pos[3 * p.idx[i + j] + k] * scale;
                t.mat = mi;
                tris.push_back(t);
            }
        }
        HkCol c;
        Bytes tpl, file;
        if (!hkcol_build(tris, mats, g.kind() == GameKind::ZA, c, err) || !hkcol_template(g, tpl, err) || !hkcol_write(c, tpl, file, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        size_t n = hkcol_triangles(c).size();
        std::printf("%zu triangles in, %zu kept, %zu sections, %zu bytes\n", tris.size(), n, c.sections.size(), file.size());
        for (size_t i = 0; i < mats.size(); i++) std::printf("  material %zu: %s\n", i, mats[i].c_str());
        if (!local.empty() && !write_file(local, file.data(), file.size())) { std::fprintf(stderr, "can't write %s\n", local.c_str()); return 1; }
        if (!g.mod().empty()) {
            if (beside.empty()) beside = g.kind() == GameKind::Arceus ? "bin/field/model/pack/room_area00_s09_col.trcol" : out;
            g.names().add(out), g.refresh_names();
            if (!g.put_mod_file(beside, out, file, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("%s into the mod\n", out.c_str());
        }
    } else if (cmd == "coltest" && argc - a > 2) {  // coltest <all | path part> [rays]: every such game .trcol read and written again (the
        // same bytes?), and rebuilt from its triangles: the same triangles, ray casts through the new trees = brute force
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::string part = argv[a + 2] == std::string("all") ? "" : argv[a + 2];
        int rays = argc - a > 3 ? std::atoi(argv[a + 3]) : 20;
        Bytes tpl;
        if (!hkcol_template(g, tpl, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::set<std::string> seen;
        int files = 0, same = 0, bad = 0, rebuilt = 0, raybad = 0, rayn = 0;
        uint32_t rnd = 12345;
        auto rf = [&] { rnd = rnd * 1664525u + 1013904223u; return (rnd >> 8) / 16777216.f; };
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 6 || f.path.compare(f.path.size() - 6, 6, ".trcol") || (!part.empty() && f.path.find(part) == std::string::npos) || !seen.insert(f.path).second) continue;
            Bytes d, w;
            HkCol c, c2;
            files++;
            if (!g.read(f, d, err) || !hkcol_read(d, c, err)) { std::printf("%s: %s\n", f.path.c_str(), err.c_str()); bad++; continue; }
            if (hkcol_write(c, tpl, w, err) && w == d) same++;
            else std::printf("%s: written again, %zu -> %zu bytes (not the same)\n", f.path.c_str(), d.size(), w.size());
            std::vector<ColTri> ts = hkcol_triangles(c);
            if (ts.empty()) continue;
            if (!hkcol_build(ts, c.mats, c.za, c2, err) || !hkcol_write(c2, tpl, w, err) || !hkcol_read(w, c2, err)) { std::printf("%s: rebuild: %s\n", f.path.c_str(), err.c_str()); bad++; continue; }
            std::vector<ColTri> t2 = hkcol_triangles(c2);
            auto key = [](const ColTri &t) {
                std::array<std::array<long, 3>, 3> k;
                for (int j = 0; j < 3; j++) for (int q = 0; q < 3; q++) k[j][q] = std::lround(t.p[j][q] * 512);
                std::sort(k.begin(), k.end());
                return std::make_pair(k, t.mat);
            };
            std::vector<decltype(key(ts[0]))> k1, k2;
            for (auto &t : ts) k1.push_back(key(t));
            for (auto &t : t2) k2.push_back(key(t));
            std::sort(k1.begin(), k1.end()), std::sort(k2.begin(), k2.end());
            k1.erase(std::unique(k1.begin(), k1.end()), k1.end()), k2.erase(std::unique(k2.begin(), k2.end()), k2.end());
            if (k1 == k2) rebuilt++;
            else std::printf("%s: rebuilt triangles differ (%zu / %zu)\n", f.path.c_str(), k1.size(), k2.size());
            for (int r = 0; r < rays; r++) {  // (a ray from around the mesh at one of its triangles; the trees vs every triangle)
                const ColTri &t = ts[(size_t)(rf() * ts.size()) % ts.size()];
                float tg[3], o[3], dir[3], len = 0;
                for (int k = 0; k < 3; k++) tg[k] = (t.p[0][k] + t.p[1][k] + t.p[2][k]) / 3, o[k] = tg[k] + (rf() - 0.5f) * 20, dir[k] = tg[k] - o[k], len += dir[k] * dir[k];
                len = std::sqrt(len);
                if (len < 1e-3f) continue;
                for (float &x : dir) x /= len;
                float h = hkcol_raycast(c2, o, dir), b = -1;
                for (const ColTri &u : t2) {  // (brute force: a one-section shape per triangle would be slow; Moller-Trumbore inline)
                    double e1[3], e2[3], p[3], s0[3], q[3];
                    for (int k = 0; k < 3; k++) e1[k] = u.p[1][k] - u.p[0][k], e2[k] = u.p[2][k] - u.p[0][k], s0[k] = o[k] - u.p[0][k];
                    p[0] = dir[1] * e2[2] - dir[2] * e2[1], p[1] = dir[2] * e2[0] - dir[0] * e2[2], p[2] = dir[0] * e2[1] - dir[1] * e2[0];
                    double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
                    if (std::fabs(det) < 1e-12) continue;
                    double iv = 1 / det, uu = (s0[0] * p[0] + s0[1] * p[1] + s0[2] * p[2]) * iv;
                    if (uu < -1e-9 || uu > 1 + 1e-9) continue;
                    q[0] = s0[1] * e1[2] - s0[2] * e1[1], q[1] = s0[2] * e1[0] - s0[0] * e1[2], q[2] = s0[0] * e1[1] - s0[1] * e1[0];
                    double vv = (dir[0] * q[0] + dir[1] * q[1] + dir[2] * q[2]) * iv;
                    if (vv < -1e-9 || uu + vv > 1 + 1e-9) continue;
                    double tt = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * iv;
                    if (tt >= 0 && (b < 0 || tt < b)) b = (float)tt;
                }
                rayn++;
                if ((h < 0) != (b < 0) || (h >= 0 && std::fabs(h - b) > 1e-3f)) raybad++;
            }
        }
        std::printf("%d files: %d unreadable, %d written again byte for byte, %d rebuilt with the same triangles; %d / %d ray casts differ\n", files, bad, same,
                    rebuilt, raybad, rayn);
    } else if ((cmd == "pladoors" || cmd == "plaareas") && argc - a > 1) {  // pladoors [part] / plaareas [part]: Arceus's door / area rows
        std::vector<PlaRow> rows;
        if (!pla_list(g, cmd == "pladoors", rows, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string part = argc - a > 2 ? argv[a + 2] : "";
        for (const PlaRow &r : rows) {
            if (!part.empty() && (r.name + " " + r.area + " " + r.exit).find(part) == std::string::npos) continue;
            if (cmd == "pladoors") std::printf("%-36s in %-18s -> %-36s at %.2f %.2f %.2f\n", r.name.c_str(), r.area.c_str(), r.exit.c_str(), r.pos[0], r.pos[1], r.pos[2]);
            else std::printf("%-32s %s\n", r.name.c_str(), r.area.c_str());
        }
        std::printf("%zu rows\n", rows.size());
    } else if (cmd == "pladooradd" && argc - a > 5) {  // --mod <dir> pladooradd <id> <copy of> <area> <exit door> [x y z yaw] [; <id> ...]:
        // Arceus doors added (formats/pla_areas.h): standing in <area> (moved to x y z facing yaw), leading to the exit door's area
        std::vector<PlaDoorSpec> ds;
        for (int k = a + 2; k < argc;) {
            if (std::string(argv[k]) == ";") { k++; continue; }
            if (argc - k < 4) { std::fprintf(stderr, "a door needs <id> <copy of> <area> <exit>\n"); return 1; }
            PlaDoorSpec d;
            d.id = argv[k], d.copy_of = argv[k + 1], d.area = argv[k + 2], d.exit = argv[k + 3];
            k += 4;
            if (argc - k >= 4 && std::string(argv[k]) != ";") {
                for (int q = 0; q < 3; q++) d.pos[q] = (float)std::atof(argv[k + q]);
                d.yaw = (float)std::atof(argv[k + 3]), d.place = true;
                k += 4;
            }
            ds.push_back(d);
        }
        Bytes out;
        std::string log;
        if (!pla_door_add(g, ds, out, log, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s", log.c_str());
        int fi = g.find(kPlaDoorTable);
        if (!g.mod().empty() && (fi < 0 || !g.write_mod(g.files()[(size_t)fi], out, err))) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("door table %zu bytes%s\n", out.size(), g.mod().empty() ? " (no --mod: not saved)" : ", into the mod");
    } else if (cmd == "plabgparts" && argc - a > 10) {  // --mod <dir> plabgparts <new bg_parts.bin path> <copy of> <entry> <model> <name> x y z yaw:
        // an Arceus placement file of one model (an entry of copy_of, its others left out), into the mod beside copy_of (its .gfpak)
        float pos[3] = {(float)std::atof(argv[a + 7]), (float)std::atof(argv[a + 8]), (float)std::atof(argv[a + 9])};
        Bytes out;
        if (!pla_bg_parts_one(g, argv[a + 3], std::atoi(argv[a + 4]), argv[a + 5], argv[a + 6], pos, (float)std::atof(argv[a + 10]), out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        g.names().add(argv[a + 2]), g.refresh_names();
        if (!g.mod().empty() && !g.put_mod_file(argv[a + 3], argv[a + 2], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s: %s (model %s, hash %s) at %s %s %s, %zu bytes\n", argv[a + 2], argv[a + 6], argv[a + 5], hex64(pla_hash(argv[a + 5])).c_str(), argv[a + 7], argv[a + 8], argv[a + 9], out.size());
    } else if (cmd == "plamodeladd" && argc - a > 3) {  // --mod <dir> plamodeladd <model name> <copy of>: an Arceus bg_parts model's row
        // (formats/pla_areas.h kPlaModelTable: its .trmdl and collision paths), a copy of another model's, renamed
        Bytes out;
        std::string log;
        if (!pla_model_add(g, argv[a + 2], argv[a + 3], out, log, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s", log.c_str());
        int fi = g.find(kPlaModelTable);
        if (!g.mod().empty() && (fi < 0 || !g.write_mod(g.files()[(size_t)fi], out, err))) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("model table %zu bytes%s\n", out.size(), g.mod().empty() ? " (no --mod: not saved)" : ", into the mod");
    } else if (cmd == "plalocation" && argc - a > 11) {  // --mod <dir> plalocation <new location.bin> <copy of> <entry> <label> x y z sx sy sz:
        // an Arceus place name box (formats/pla_areas.h pla_location_one), into the mod beside copy_of
        float pos[3], size[3];
        for (int k = 0; k < 3; k++) pos[k] = (float)std::atof(argv[a + 6 + k]), size[k] = (float)std::atof(argv[a + 9 + k]);
        Bytes out;
        if (!pla_location_one(g, argv[a + 3], std::atoi(argv[a + 4]), argv[a + 5], pos, size, out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        g.names().add(argv[a + 2]), g.refresh_names();
        if (!g.mod().empty() && !g.put_mod_file(argv[a + 3], argv[a + 2], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s: %s, a %s x %s x %s box at %s %s %s\n", argv[a + 2], argv[a + 5], argv[a + 9], argv[a + 10], argv[a + 11], argv[a + 6], argv[a + 7], argv[a + 8]);
    } else if (cmd == "plainterior" && argc - a > 7) {  // --mod <dir> plainterior <area> <model.glb> <collision.glb | -> <outside x y z yaw>
        // [exit=<x,y,z>] [outside=ha_area00] [name=<place name>] [tag=<model tag>]: a whole new Arceus interior (formats/pla_areas.h,
        // havokcol.h) as the photo studio's copy (ha_area00_s09): its room model (the glTF imported over room_area00_s09, materials
        // named room_area00_s09_01 / _04 get their pictures), a generated Havok collision (of the collision file, else the model's),
        // the model's row, a placement file of it, the area row (its terrain pack copied), a place name box and text, and two
        // doors: a way in standing in the outside area at x y z facing yaw, and the way out standing where the studio's own does
        // (its navmesh places the player: the room is moved so that its exit point - exit=, in the glTF's frame, the player
        // coming out facing +x - lands there). The area's navmesh is generated from the collision (walls and obstacles cut out,
        // slopes and steps followed; navagent=radius,height,climb,slope), nav=rect: the old one rectangle. Stairs get ramps laid on
        // their step edges in the collision (the player doesn't step up 0.25 m risers; ramps=0: none)
        if (g.kind() != GameKind::Arceus) { std::fprintf(stderr, "plainterior: Arceus only (Z-A: interior)\n"); return 1; }
        if (g.mod().empty()) { std::fprintf(stderr, "plainterior needs --mod\n"); return 1; }
        g.names().load_list(names_default_pla());
        g.refresh_names();
        const std::string area = argv[a + 2], glb = argv[a + 3], colglb = argv[a + 4];
        float in[4] = {(float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6]), (float)std::atof(argv[a + 7]), (float)std::atof(argv[a + 8])};
        std::string outside = "ha_area00", place, tag = area.rfind("ha_", 0) == 0 ? area.substr(3) : area;
        float ex[3] = {0, 0, 0};
        struct PlaMover { std::string file; float pos[3] = {0, 0, 0}; MoverMotion mm; };
        std::vector<PlaMover> movers;
        std::vector<LightPut> lputs, wmuls, tsets;
        bool own_env = false;
        PlaBeam beam;  // (glTF materials lz_beam...: light beams - pla_beam_prepare)
        float tile_size = 0;
        std::string bake_file;
        bool navrect_only = false, stair_ramps = true;
        NavAgent ag;
        std::string navobj;
        for (int k = a + 9; k < argc; k++) {
            std::string o = argv[k];
            if (o.rfind("exit=", 0) == 0) std::sscanf(o.c_str() + 5, "%f,%f,%f", &ex[0], &ex[1], &ex[2]);
            else if (o.rfind("outside=", 0) == 0) outside = o.substr(8);
            else if (o.rfind("name=", 0) == 0) place = o.substr(5);
            else if (o.rfind("tag=", 0) == 0) tag = o.substr(4);
            else if (o == "nav=rect") navrect_only = true;  // (the old one-rectangle navmesh)
            else if (o == "ramps=0") stair_ramps = false;   // (no ramps over stairs in the collision)
            else if (o.rfind("navobj=", 0) == 0) navobj = o.substr(7);  // (an OBJ of the navmesh, to look at)
            else if (o.rfind("navagent=", 0) == 0) std::sscanf(o.c_str() + 9, "%f,%f,%f,%f", &ag.radius, &ag.height, &ag.climb, &ag.slope);
            else if (o.rfind("fog=", 0) == 0) {  // fog=near,far[,r,g,b]: the area's own light (its env set's area.trlgt) - Gradation
                // (the env set's light_time_table.bin: its values at each time of day - the fog's distances and colour there)
                float f[5] = {0, 0, -1, -1, -1};
                if (std::sscanf(o.c_str() + 4, "%f,%f,%f,%f,%f", &f[0], &f[1], &f[2], &f[3], &f[4]) < 2) { std::fprintf(stderr, "fog=near,far[,r,g,b]\n"); return 1; }
                tsets.push_back({"Gradation", "", "DepthGradNear", {f[0]}}), tsets.push_back({"Gradation", "", "DepthGradFar", {f[1]}});
                if (f[2] >= 0) tsets.push_back({"Gradation", "", "DepthGradColor", {f[2], f[3], f[4], 1}});
                own_env = true;
            }
            else if (o.rfind("light=", 0) == 0) {  // light=Group/Param=v[,v,v,v]: any value put into the area's own area.trlgt
                std::string kv = o.substr(6);
                size_t sl = kv.find('/'), eq = kv.find('=');
                if (sl == std::string::npos || eq == std::string::npos || eq < sl) { std::fprintf(stderr, "light=Group/Param=v[,v...]\n"); return 1; }
                LightPut lp{kv.substr(0, sl), kv.substr(0, sl), kv.substr(sl + 1, eq - sl - 1), {}};
                for (std::string v = kv.substr(eq + 1); !v.empty();) {
                    size_t c = v.find(',');
                    lp.v.push_back((float)std::atof(v.substr(0, c).c_str()));
                    v = c == std::string::npos ? "" : v.substr(c + 1);
                }
                lputs.push_back(lp);
                own_env = true;
            }
            else if (o.rfind("sky=", 0) == 0) {  // sky=r,g,b: an overcast sky - the time table's sky colours (every time of day) and clouds
                float c[3] = {0.5f, 0.5f, 0.5f};
                if (std::sscanf(o.c_str() + 4, "%f,%f,%f", &c[0], &c[1], &c[2]) < 3) { std::fprintf(stderr, "sky=r,g,b\n"); return 1; }
                for (const char *n : {"SkyColor0", "SkyColor1", "SkyColor2", "SkyColor3", "CloudColor"}) tsets.push_back({"Sky", "", n, {c[0], c[1], c[2], 1}});
                own_env = true;
            }
            else if (o.rfind("time=", 0) == 0) {  // time=Group/Param=v[,v,v,v]: the env set's light_time_table - the value at every time of day
                std::string kv = o.substr(5);
                size_t sl = kv.find('/'), eq = kv.find('=');
                if (sl == std::string::npos || eq == std::string::npos) { std::fprintf(stderr, "time=Group/Param=v[,v,v,v]\n"); return 1; }
                LightPut lp{kv.substr(0, sl), "", kv.substr(sl + 1, eq - sl - 1), {}};
                for (std::string v = kv.substr(eq + 1); !v.empty();) {
                    size_t c = v.find(',');
                    lp.v.push_back((float)std::atof(v.substr(0, c).c_str()));
                    v = c == std::string::npos ? "" : v.substr(c + 1);
                }
                tsets.push_back(lp);
                own_env = true;
            }
            else if (o.rfind("weather=", 0) == 0) {  // weather=Group/Param=m[,m,m,m]: the env set's weather table - every weather's multiplier
                std::string kv = o.substr(8);
                size_t sl = kv.find('/'), eq = kv.find('=');
                if (sl == std::string::npos || eq == std::string::npos) { std::fprintf(stderr, "weather=Group/Param=m[,m,m,m]\n"); return 1; }
                LightPut lp{kv.substr(0, sl), "", kv.substr(sl + 1, eq - sl - 1), {}};
                for (std::string v = kv.substr(eq + 1); !v.empty();) {
                    size_t c = v.find(',');
                    lp.v.push_back((float)std::atof(v.substr(0, c).c_str()));
                    v = c == std::string::npos ? "" : v.substr(c + 1);
                }
                wmuls.push_back(lp);
                own_env = true;
            }
            else if (o == "env") own_env = true;  // (an env set of its own, unchanged)
            else if (o.rfind("beam=", 0) == 0) {  // beam=r,g,b[,glow[,opacity]]: the lz_beam... materials' colour, glow, see-through
                if (std::sscanf(o.c_str() + 5, "%f,%f,%f,%f,%f", &beam.color[0], &beam.color[1], &beam.color[2], &beam.glow, &beam.opacity) < 3) {
                    std::fprintf(stderr, "beam=r,g,b[,glow[,opacity]]\n");
                    return 1;
                }
            }
            else if (o.rfind("tiles=", 0) == 0) tile_size = (float)std::atof(o.c_str() + 6);  // (a big map: tiles of that many metres)
            else if (o.rfind("bake=", 0) == 0) bake_file = o.substr(5);  // (bake=<bake.json>: light baked into the AO map - pla_bake_room)
            else if (o.rfind("mover=", 0) == 0) {  // mover=<model.glb>@x,y,z[,axis x|y|z,degrees a second]: a part turning round its pivot
                PlaMover mv;
                size_t at = o.find('@');
                if (at == std::string::npos) { std::fprintf(stderr, "mover=<model.glb>@x,y,z[,axis,speed]\n"); return 1; }
                mv.file = o.substr(6, at - 6);
                char axc = 'y';
                int n = std::sscanf(o.c_str() + at + 1, "%f,%f,%f,%c,%f", &mv.pos[0], &mv.pos[1], &mv.pos[2], &axc, &mv.mm.speed);
                if (n < 3) { std::fprintf(stderr, "mover=<model.glb>@x,y,z[,axis,speed]\n"); return 1; }
                mv.mm.axis[0] = axc == 'x', mv.mm.axis[1] = axc == 'y', mv.mm.axis[2] = axc == 'z';
                movers.push_back(mv);
            }
            else { std::fprintf(stderr, "what is %s?\n", o.c_str()); return 1; }
        }
        const std::string copy = "ha_area00_s09", base = "bin/field/model/pack/room_area00_s09.trmdl";
        const float door[3] = {9.763f, 1.974f, 9.93f};  // (the studio's way out; the player comes out 2.2 m along +x)
        const float T[3] = {door[0] - ex[0], door[1] - ex[1], door[2] - ex[2]};
        auto fail = [&](const std::string &what) { std::fprintf(stderr, "%s: %s\n", what.c_str(), err.c_str()); return 1; };
        // 1. the room model (its water - glTF materials "water" / "water_<kind>" - a model of its own: 5.)
        ImportScene msc, wsc;
        std::vector<std::string> wkinds;
        if (!load_fbx_or_import(glb, msc, err)) return fail("model");
        {
            std::vector<ImportPrim> rest;
            for (ImportPrim &pr : msc.prims) {
                std::string k;
                if (water_material(pr.material, k)) wkinds.push_back(k), wsc.prims.push_back(pr);
                else rest.push_back(std::move(pr));
            }
            msc.prims = std::move(rest);
        }
        InteriorModel im;
        InteriorTextures itx;
        if (!bake_file.empty()) {  // (the room's light baked: one material on the light map atlas, the light in its AO map)
            Bytes jb;
            Json bj;
            BakeSettings bs;
            std::string blog;
            if (!read_file(bake_file, jb) || !Json::parse(std::string(jb.begin(), jb.end()), bj, err)) { if (err.empty()) err = "can't read " + bake_file; return fail("bake"); }
            const Json &bk = bj.has("bake") ? bj["bake"] : bj;
            if (!bake_settings_from_json(bk, bs, err) ||
                !pla_bake_room(msc, bs, itx, blog, err, (float)bk["ao_floor"].number(0.08), bk["into"].string() == "colour"))
                return fail("bake");
            std::printf("%s", blog.c_str());
        }
        if (size_t nb = pla_beam_prepare(msc, itx, beam)) std::printf("  %zu light beam material%s (copies of room_area00_s09_03, blended, glowing)\n", nb, nb == 1 ? "" : "s");
        if (tile_size > 0) {  // (a big map: its triangles cut into tiles, each a model of its own - the game leaves out what's off screen)
            size_t nt = split_tiles(msc, tile_size, false);
            itx.group_by_mesh = true;
            std::printf("  tiles: %.0f m, %zu tiles\n", tile_size, nt);
        }
        if (!za_interior_model(g, base, &msc, tag, im, err, nullptr, nullptr, 64, itx)) return fail("model");
        pla_beam_finish(im.files, beam);
        std::printf("%s", im.log.c_str());
        for (auto &[path, data] : im.files)
            if (!g.put_mod_file(base, path, data, err)) return fail(path);
        std::vector<std::string> mnames;  // (the room's models: one, or one per tile / per 64 materials)
        {
            std::vector<std::string> paths;
            if (!im.groups.empty()) for (auto &[mesh, tp] : im.groups) paths.push_back(tp);
            else { paths.push_back(im.trmdl); paths.insert(paths.end(), im.more_trmdl.begin(), im.more_trmdl.end()); }
            for (const std::string &tp : paths) {
                std::string nm = tp.substr(tp.rfind('/') + 1);
                mnames.push_back(nm.substr(0, nm.size() - 6));
            }
        }
        if (mnames.empty()) { err = "no model made"; return fail("model"); }
        const std::string model = mnames[0];
        // 2. its collision (water surfaces - "water..." / attribute_water / attribute_pond - a collision of the water model's own)
        ImportScene sc;
        if (!load_import(colglb == "-" ? glb : colglb, sc, err)) return fail("collision");
        std::vector<std::string> mats = {"attribute_wood"}, wsurf;
        std::vector<ColTri> tris, wtris;
        auto add_w = [&](const ImportPrim &pr, const std::string &surface) {
            uint16_t mi = (uint16_t)(std::find(wsurf.begin(), wsurf.end(), surface) - wsurf.begin());
            if (mi == wsurf.size()) wsurf.push_back(surface);
            for (size_t i = 0; i + 2 < pr.idx.size(); i += 3) {
                ColTri t;
                for (int j = 0; j < 3; j++) for (int q = 0; q < 3; q++) t.p[j][q] = pr.pos[3 * pr.idx[i + j] + q];
                t.mat = mi;
                wtris.push_back(t);
            }
        };
        for (const ImportPrim &pr : sc.prims) {
            std::string wk;
            if (pr.material.rfind("attribute_water", 0) == 0 || pr.material.rfind("attribute_pond", 0) == 0) { add_w(pr, pr.material); continue; }
            if (water_material(pr.material, wk)) {
                WaterKind k;
                if (!water_kind(g, wk, k, err)) return fail("water");
                add_w(pr, k.surface);
                continue;
            }
            uint16_t mi = 0;
            if (pr.material.rfind("attr", 0) == 0) {
                auto it = std::find(mats.begin(), mats.end(), pr.material);
                mi = (uint16_t)(it - mats.begin());
                if (it == mats.end()) mats.push_back(pr.material);
            }
            for (size_t i = 0; i + 2 < pr.idx.size(); i += 3) {
                ColTri t;
                for (int j = 0; j < 3; j++) for (int q = 0; q < 3; q++) t.p[j][q] = pr.pos[3 * pr.idx[i + j] + q];
                t.mat = mi;
                tris.push_back(t);
            }
        }
        if (stair_ramps) {  // (the player doesn't step up stairs in Arceus: ramps laid on their step edges, in the collision only)
            std::vector<float> flat, rp;
            for (auto &t : tris) for (auto &v : t.p) flat.insert(flat.end(), v, v + 3);
            int cells = 0;
            navgen_step_ramps(flat, ag.climb, 30.f, 0.1f, rp, cells);
            for (size_t i = 0; i + 8 < rp.size(); i += 9) {
                ColTri t;
                for (int j = 0; j < 3; j++) for (int q = 0; q < 3; q++) t.p[j][q] = rp[i + 3 * j + q];
                tris.push_back(t);
            }
            if (cells) std::printf("  stair ramps: %d grid cells lifted (%zu triangles added to the collision)\n", cells, rp.size() / 9);
        }
        HkCol hc;
        Bytes tpl, colfile;
        if (!hkcol_build(tris, mats, false, hc, err) || !hkcol_template(g, tpl, err) || !hkcol_write(hc, tpl, colfile, err)) return fail("collision");
        // (a model whose row needs a collision but the room's is elsewhere: a small triangle far below - it stops no one)
        auto pla_stand_in_col = [&](const std::string &mname) {
            std::vector<ColTri> ct(1);
            float lo[3] = {-0.1f, -60.f, -0.1f};
            for (int j = 0; j < 3; j++) for (int q = 0; q < 3; q++) ct[0].p[j][q] = lo[q] + (q == 0 && j == 1 ? 0.2f : 0) + (q == 2 && j == 2 ? 0.2f : 0);
            HkCol mc;
            Bytes mcol;
            std::string cp = "bin/field/model/pack/" + mname + "_col.trcol";
            if (!hkcol_build(ct, {"attribute_wood"}, false, mc, err) || !hkcol_write(mc, tpl, mcol, err)) return false;
            g.names().add(cp), g.refresh_names();
            return g.put_mod_file("bin/field/model/pack/room_area00_s09_col.trcol", cp, mcol, err);
        };
        std::string colpath = "bin/field/model/pack/" + model + "_col.trcol";
        g.names().add(colpath), g.refresh_names();
        if (!g.put_mod_file("bin/field/model/pack/room_area00_s09_col.trcol", colpath, colfile, err)) return fail(colpath);
        std::printf("  %s: %zu triangles, %zu sections\n", colpath.c_str(), hkcol_triangles(hc).size(), hc.sections.size());
        // 3. the model's row, a placement of it, a place name box
        Bytes tab;
        std::string log;
        int fi = g.find(kPlaModelTable);
        for (size_t mi = 0; mi < mnames.size(); mi++) {  // (a row each; the room's collision is the first's, the others get a stand-in)
            log.clear();
            fi = g.find(kPlaModelTable);
            if (!pla_model_add(g, mnames[mi], "room_area00_s09", tab, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], tab, err)) return fail("model row");
            if (mi == 0 || mnames.size() < 4) std::printf("%s", log.c_str());
            if (mi && !pla_stand_in_col(mnames[mi])) return fail("tile collision");
        }
        if (mnames.size() > 1) std::printf("  %zu models (rows, placements; collision on the first)\n", mnames.size());
        std::string pdir = "bin/field/param/placement/" + area + "/", sdir = "bin/field/param/placement/" + copy + "/";
        // 5. the water: a model of its own over a game water model (water_model: its Water material, the textures copied into the
        // studio's pack), its row (a copy of that model's), its collision (attribute_water) and a second bg_parts entry
        std::string wname;
        if (!wsc.prims.empty()) {
            if (wtris.empty())
                for (size_t i = 0; i < wsc.prims.size(); i++) {
                    WaterKind k;
                    if (!water_kind(g, wkinds[i], k, err)) return fail("water");
                    add_w(wsc.prims[i], k.surface);
                }
            InteriorModel wm;
            if (!water_model(g, wsc, wkinds, WaterOptions(), tag, wm, err)) return fail("water");
            std::printf("%s", wm.log.c_str());
            int bfi = g.find(fnv1a64(base));
            for (auto &[path, data] : wm.files) {
                int f = g.find(fnv1a64(path));
                bool here = f >= 0 && bfi >= 0 && g.files()[(size_t)f].container == g.files()[(size_t)bfi].container;
                if (f >= 0 && !here) {  // (a texture of another area's pack: a copy in the studio's)
                    if (!g.add_mod_files(base, {{path, data}}, err)) return fail(path);
                } else if (!g.put_mod_file(base, path, data, err)) return fail(path);
            }
            wname = wm.trmdl.substr(wm.trmdl.rfind('/') + 1);
            wname = wname.substr(0, wname.size() - 6);
        }
        if (!wtris.empty()) {
            if (wname.empty()) { err = "water surfaces in the collision but no water in the model"; return fail("water"); }
            HkCol wc;
            Bytes wfile;
            if (!hkcol_build(wtris, wsurf, false, wc, err) || !hkcol_write(wc, tpl, wfile, err)) return fail("water collision");
            std::string wpath = "bin/field/model/pack/" + wname + "_col.trcol";
            g.names().add(wpath), g.refresh_names();
            if (!g.put_mod_file("bin/field/model/pack/room_area00_s09_col.trcol", wpath, wfile, err)) return fail(wpath);
            std::printf("  %s: %zu water surface triangles (%s)\n", wpath.c_str(), wtris.size(), wsurf[0].c_str());
        }
        if (!wname.empty()) {
            log.clear();
            fi = g.find(kPlaModelTable);
            if (!pla_model_add(g, wname, "ground_area01_s01_water01", tab, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], tab, err))
                return fail("water model row");
            std::printf("%s", log.c_str());
        }
        Bytes bp;
        std::vector<PlaBgPart> parts(1);
        parts[0].keep = 0, parts[0].model = model, std::memcpy(parts[0].pos, T, 12);
        for (size_t mi = 1; mi < mnames.size(); mi++) { PlaBgPart tp = parts[0]; tp.model = mnames[mi]; parts.push_back(tp); }
        if (!wname.empty()) {
            parts.push_back(parts[0]);  // (a copy of the room's entry: the studio's others are its photo screens and chair, made
            // only with their events)
            parts[1].model = wname, parts[1].water = true;
        }
        // 6. moving parts: a model each imported over Jubilife's water wheel (objects_area00_riverside04: skinned, every vertex on its
        // "jointroot"), its skeleton beside it, a motion set of its own (the wheel's .tracn / .tracp / .tracr / .tracs / .tracl copied,
        // pointed at a generated .tranm turning jointroot), its model row (a copy of the wheel's: the row's .tracn names the set - the
        // game plays it, as the wheel's) and a bg_parts entry at its pivot
        for (size_t i = 0; i < movers.size(); i++) {
            const std::string wheel = "bin/field/model/pack/objects_area00_riverside04.trmdl";
            ImportScene mvs;
            if (!load_fbx_or_import(movers[i].file, mvs, err)) return fail("mover");
            for (ImportPrim &pr : mvs.prims) {
                size_t nv = pr.verts();
                pr.joints.assign(nv * 4, 0), pr.weights.assign(nv * 4, 0.f);
                for (size_t v = 0; v < nv; v++) pr.weights[v * 4] = 1;
                pr.skin_joints = {"jointroot"};
            }
            InteriorModel mvm;
            InteriorTextures mvt;
            pla_beam_prepare(mvs, mvt, beam);  // (a beam on a mover: a turning light)
            std::string mtag = tag + "_mv" + std::to_string(i + 1);
            if (!za_interior_model(g, wheel, &mvs, mtag, mvm, err, nullptr, nullptr, 64, mvt)) return fail("mover");
            pla_beam_finish(mvm.files, beam);
            for (auto &[path, data] : mvm.files)  // (into the area's own model pack, the studio's)
                if (!g.put_mod_file(base, path, data, err)) return fail(path);
            std::string mname = mvm.trmdl.substr(mvm.trmdl.rfind('/') + 1);
            mname = mname.substr(0, mname.size() - 6);
            {
                Bytes sk;
                int sfi = g.find(fnv1a64("bin/field/model/pack/objects_area00_riverside04.trskl"));
                if (sfi < 0 || !g.read_original(g.files()[(size_t)sfi], sk, err) ||
                    !g.put_mod_file(base, "bin/field/model/pack/objects_area00_riverside04.trskl", sk, err)) return fail("mover skeleton");
            }
            std::vector<std::pair<std::string, Bytes>> af;
            if (!za_mover_files(g, "bin/field/model/pack/", mname, movers[i].mm, af, err, &kPlaMoverBase)) return fail("mover");
            for (auto &[path, data] : af) {
                g.names().add(path), g.refresh_names();
                if (!g.put_mod_file("bin/field/model/pack/objects_area00_riverside04.tracn", path, data, err)) return fail(path);
            }
            if (!pla_stand_in_col(mname)) return fail("mover collision");  // (it doesn't stop anyone; the room's collision stays as it is)
            log.clear();
            fi = g.find(kPlaModelTable);
            if (!pla_model_add(g, mname, "objects_area00_riverside04", tab, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], tab, err))
                return fail("mover model row");
            std::printf("%s", log.c_str());
            PlaBgPart mp = parts[0];
            mp.model = mname, mp.water = false;
            for (int q = 0; q < 3; q++) mp.pos[q] = T[q] + movers[i].pos[q];
            parts.push_back(mp);
            std::printf("  mover %s: turning %.1f degrees a second round its pivot at %.2f %.2f %.2f\n", mname.c_str(), movers[i].mm.speed,
                        mp.pos[0], mp.pos[1], mp.pos[2]);
        }
        if (!pla_bg_parts(g, sdir + "bg_parts/bg_parts.bin", parts, bp, err)) return fail("bg_parts");
        g.names().add(pdir + "bg_parts/bg_parts.bin"), g.refresh_names();
        if (!g.put_mod_file(sdir + "bg_parts/bg_parts.bin", pdir + "bg_parts/bg_parts.bin", bp, err)) return fail("bg_parts");
        std::printf("  %s: %s%s at %.2f %.2f %.2f\n", (pdir + "bg_parts/bg_parts.bin").c_str(), model.c_str(), wname.empty() ? "" : (" + " + wname).c_str(), T[0], T[1], T[2]);
        std::map<int, std::string> fields = {{11, pdir + "bg_parts/bg_parts.bin"}, {19, "bin/field/terrain/" + area + "/navmesh/navmesh.trnm"}};
        // 7. its own light (an env set: bin/field/env/<set>/ area.trlgt, light_time_table.bin, light_weather_table.bin, probes - in
        // light.gfpak: every one of them, a set missing light_time_table.bin crashed the area's loading - named by the
        // area row's field 21; the game lays area.trlgt over env/common/common.trlgt, the time of day's): the studio's set copied,
        // values put into its area.trlgt (fog=, light=), its weather table's multipliers set for every weather (weather=)
        if (own_env) {
            std::string from = "bin/field/env/" + copy + "/", to = "bin/field/env/" + area + "/";
            for (const char *f : {"area.trlgt", "light_time_table.bin", "light_weather_table.bin", "probemain_diffuse.bntx", "probemain_specular.bntx"}) {
                Bytes eb;
                int efi = g.find(fnv1a64(from + f));
                if (efi < 0 || !g.read_original(g.files()[(size_t)efi], eb, err)) { if (err.empty()) err = "no " + from + f; return fail("env set"); }
                if (!std::strcmp(f, "area.trlgt") && !lputs.empty() && !za_light_put(eb, lputs, err)) return fail("env set light");
                if (!std::strcmp(f, "light_time_table.bin"))
                    for (const LightPut &w : tsets) {
                        int n = pla_weather_mul(eb, w.group, w.param, w.v);
                        if (n <= 0) { err = w.group + "/" + w.param + ": not in the time table"; return fail("env set time"); }
                        std::printf("  time table %s/%s: %d values\n", w.group.c_str(), w.param.c_str(), n);
                    }
                if (!std::strcmp(f, "light_weather_table.bin"))
                    for (const LightPut &w : wmuls) {
                        int n = pla_weather_mul(eb, w.group, w.param, w.v);
                        if (n <= 0) { err = w.group + "/" + w.param + ": not in the weather table"; return fail("env set weather"); }
                        std::printf("  weather table %s/%s: %d values\n", w.group.c_str(), w.param.c_str(), n);
                    }
                g.names().add(to + f), g.refresh_names();
                if (!g.put_mod_file(from + f, to + f, eb, err)) return fail(to + f);
            }
            fields[21] = area;
            std::printf("  env set %s (a copy of %s's)%s\n", to.c_str(), copy.c_str(), lputs.empty() ? "" : (", " + std::to_string(lputs.size()) + " values put").c_str());
        }
        // (the studio's own people, photo spots, events, cameras and limit walls left out: empty files of the area's own)
        for (auto &[f, rel] : kPlaEmptied) {
            Bytes eb;
            if (!pla_placement_empty(g, sdir + rel, eb, err)) return fail(sdir + rel);
            g.names().add(pdir + rel), g.refresh_names();
            if (!g.put_mod_file(sdir + rel, pdir + rel, eb, err)) return fail(pdir + rel);
            fields[f] = pdir + rel;
        }
        std::printf("  %zu placement files of its own, empty (npc, pos, events, area walls...)\n", kPlaEmptied.size());
        if (!place.empty()) {
            float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
            for (auto &t : tris) for (auto &v : t.p) for (int q = 0; q < 3; q++) lo[q] = std::min(lo[q], v[q] + T[q]), hi[q] = std::max(hi[q], v[q] + T[q]);
            float c[3], sz[3];
            for (int q = 0; q < 3; q++) c[q] = (lo[q] + hi[q]) / 2, sz[q] = hi[q] - lo[q] + 2;
            std::string label = "PLACENAME_LZ_" + tag;
            for (char &ch : label) ch = (char)std::toupper((unsigned char)ch);
            Bytes lb;
            if (!pla_location_one(g, sdir + "location/location.bin", 1, label, c, sz, lb, err)) return fail("location");
            g.names().add(pdir + "location/location.bin"), g.refresh_names();
            if (!g.put_mod_file(sdir + "location/location.bin", pdir + "location/location.bin", lb, err)) return fail("location");
            fields[27] = pdir + "location/location.bin";
            for (const char *lang : {"English", "French", "German", "Italian", "Spanish", "JPN", "JPN_KANJI", "Korean", "Simp_Chinese", "Trad_Chinese"}) {
                std::string f1 = std::string("bin/message/") + lang + "/script/place_name.dat", f2 = std::string("bin/message/") + lang + "/common/place_name_indirect.dat";
                if (g.find(fnv1a64(f1)) < 0) continue;
                g.names().add(f1), g.names().add(f2), g.refresh_names();
                if (!messages().add_line(g, f1, label, place, 0) || !messages().add_line(g, f2, label, "at the " + place, 0)) { err = lang; return fail("place name"); }
            }
            if (!messages().save(g, err)) return fail("place name");
            std::printf("  place name %s: \"%s\" over %.0f x %.0f x %.0f m\n", label.c_str(), place.c_str(), sz[0], sz[1], sz[2]);
        }
        // 4. the area row (+ its terrain pack: navmesh), the doors
        PlaAreaSpec as;
        as.name = area, as.copy_of = copy, as.strings = fields;
        {   // (its bounds - the player is kept inside them: the room's, 1 m bigger)
            float blo[3] = {1e30f, 1e30f, 1e30f}, bhi[3] = {-1e30f, -1e30f, -1e30f};
            for (auto &t : tris) for (auto &v : t.p) for (int q = 0; q < 3; q++) blo[q] = std::min(blo[q], v[q] + T[q]), bhi[q] = std::max(bhi[q], v[q] + T[q]);
            as.box = true;
            for (int q = 0; q < 3; q++) as.box_pos[q] = blo[q] - 1, as.box_size[q] = bhi[q] + 1;
            std::printf("  bounds %.1f %.1f %.1f .. %.1f %.1f %.1f\n", as.box_pos[0], as.box_pos[1], as.box_pos[2], as.box_size[0], as.box_size[1], as.box_size[2]);
        }
        Bytes at;
        log.clear();
        fi = g.find(kPlaAreaTable);
        if (!pla_area_add(g, as, at, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], at, err)) return fail("area row");
        std::printf("%s", log.c_str());
        // its terrain pack (the game opens bin/archive/field/terrain/<area>.gfpak): a navmesh of its own, one rectangle over the room
        // at the floor - Arceus keeps the player on the area's navmesh (the studio's would wall them in where its room ends)
        Bytes tb, navtpl, nav, pack;
        std::string tp = "bin/archive/field/terrain/" + copy + ".gfpak", tn = "bin/archive/field/terrain/" + area + ".gfpak";
        std::string nvdir = "bin/field/terrain/" + area + "/navmesh/", nvsrc = "bin/field/terrain/" + copy + "/navmesh/navmesh.trnm";
        int nfi = g.find(fnv1a64(nvsrc));
        float flo[3] = {1e30f, 1e30f, 1e30f}, fhi[3] = {-1e30f, -1e30f, -1e30f};
        for (auto &t : tris) for (auto &v : t.p) for (int q = 0; q < 3; q++) flo[q] = std::min(flo[q], v[q] + T[q]), fhi[q] = std::max(fhi[q], v[q] + T[q]);
        std::string navlog;
        if (!navrect_only) {  // generated from the collision (formats/navgen.h): walls and obstacles cut out, slopes and steps followed
            NavGenInput ni;
            for (auto &t : tris) for (auto &v : t.p) for (int q = 0; q < 3; q++) ni.tris.push_back(v[q] + T[q]);
            ni.seeds.push_back({door[0] + 2.2f, door[1], door[2]});  // (where the player comes in: the floor reached from there)
            HkNavMesh nm;
            std::string e2;
            if (!navgen_build(ni, ag, false, nm, navlog, err)) {
                ni.seeds.clear(), navlog.clear();
                if (!navgen_build(ni, ag, false, nm, navlog, e2)) return fail("navmesh");
            }
            if (!navobj.empty()) navgen_obj(nm, navobj);
            if (!navgen_file(g, std::move(nm), nav, err)) return fail("navmesh");
            std::printf("  %s", navlog.c_str());
        }
        if (!read_file(g.romfs() + "/" + tp, tb) || nfi < 0 || !g.read(g.files()[(size_t)nfi], navtpl, err) ||
            (navrect_only && !hknav_rect(navtpl, flo[0] + 0.3f, flo[2] + 0.3f, fhi[0] - 0.3f, fhi[2] - 0.3f, door[1] + 0.12f, nav, err)) ||
            !Gfpak::build(tb, fnv1a64(nvdir), {Gfpak::NewEntry{fnv1a64(nvdir + "navmesh.trnm"), fnv1a64("navmesh.trnm"), nav}}, pack, err) ||
            !write_file(g.mod() + "/" + tn, pack.data(), pack.size())) { if (err.empty()) err = tp; return fail("terrain pack"); }
        std::string up = tag;
        for (char &ch : up) ch = (char)std::toupper((unsigned char)ch);
        PlaDoorSpec din, dout;
        din.id = "DOOR_LZ_" + up + "_IN", din.copy_of = "DOOR_AREA00_S09_TO_AREA00", din.area = outside, din.exit = "DOOR_LZ_" + up + "_OUT";
        din.place = true, din.pos[0] = in[0], din.pos[1] = in[1], din.pos[2] = in[2], din.yaw = in[3];
        dout.id = din.exit, dout.copy_of = "DOOR_AREA00_TO_AREA00_S09", dout.area = area, dout.exit = din.id;
        dout.place = true, dout.pos[0] = door[0], dout.pos[1] = door[1], dout.pos[2] = door[2], dout.yaw = 90;
        Bytes dt;
        log.clear();
        fi = g.find(kPlaDoorTable);
        if (!pla_door_add(g, {din, dout}, dt, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], dt, err)) return fail("doors");
        std::printf("%s  %s: its navmesh (%s), %.1f..%.1f x %.1f..%.1f z\ninterior %s done\n", log.c_str(), tn.c_str(), navrect_only ? "one rectangle" : "generated",
                    flo[0], fhi[0], flo[2], fhi[2], area.c_str());
    } else if ((cmd == "plaplace" && argc - a > 7) || (cmd == "plaitem" && argc - a > 3)) {
        // --mod <dir> plaplace <area> <kind> <copy of | -> <new name> x y z [yaw] [from=<area>] [item=<n>]: an Arceus placement of any
        // kind the editor knows (formats/pla_areas.h pla_place_kind: item, search_item, landmark_item, mkrg, unnn, balloon,
        // ai_target, emitter, bg_parts, wormhole) - a copy of one of the area's own entries ("-": its first), renamed and moved.
        // --mod <dir> plaitem <area> <item>@x,y,z[,yaw]... [copy=<entry>] [from=<area>] [tag=<name>]: item spots giving those items
        // (an item object row for the item: the game's, or one of its own)
        if (g.kind() != GameKind::Arceus) { std::fprintf(stderr, "%s: Arceus only (Z-A: itemadd)\n", cmd.c_str()); return 1; }
        g.names().load_list(names_default_pla());
        g.refresh_names();
        const std::string area = argv[a + 2];
        std::vector<PlaPlaceSpec> specs;
        std::string from, copy, tag = "lz";
        bool new_items = false;
        auto opt = [&](const std::string &o) {
            if (o.rfind("from=", 0) == 0) return from = o.substr(5), true;
            if (o.rfind("copy=", 0) == 0) return copy = o.substr(5), true;
            if (o.rfind("tag=", 0) == 0) return tag = o.substr(4), true;
            if (o == "new_items=1") return new_items = true, true;
            return false;
        };
        Bytes itab;
        std::string log;
        int item = 0;
        if (cmd == "plaplace") {
            PlaPlaceSpec p;
            p.kind = argv[a + 3], p.copy_of = std::string(argv[a + 4]) == "-" ? "" : argv[a + 4], p.name = argv[a + 5];
            for (int k = 0; k < 3; k++) p.pos[k] = (float)std::atof(argv[a + 6 + k]);
            for (int k = a + 9; k < argc; k++) {
                std::string o = argv[k];
                if (opt(o)) continue;
                if (o.rfind("item=", 0) == 0) { item = std::atoi(o.c_str() + 5); continue; }
                p.yaw = (float)std::atof(o.c_str()), p.has_yaw = true;
            }
            p.from = from;
            specs.push_back(p);
        } else {
            for (int k = a + 3; k < argc; k++) {
                std::string o = argv[k];
                if (opt(o)) continue;
                PlaPlaceSpec p;
                p.kind = "item";
                int it;
                int n = std::sscanf(o.c_str(), "%d@%f,%f,%f,%f", &it, &p.pos[0], &p.pos[1], &p.pos[2], &p.yaw);
                if (n < 4) { std::fprintf(stderr, "what is %s? (<item>@x,y,z[,yaw])\n", o.c_str()); return 1; }
                p.has_yaw = n == 5, p.item_object = (uint64_t)it;  // (the item for now: its object below)
                specs.push_back(p);
            }
            for (size_t i = 0; i < specs.size(); i++) specs[i].copy_of = copy, specs[i].from = from, specs[i].name = tag + "_" + std::to_string(i + 1);
        }
        if (cmd == "plaplace" && item) specs[0].item_object = (uint64_t)item;
        for (PlaPlaceSpec &p : specs)
            if (p.item_object) {  // (an item: the item object row that gives it)
                uint64_t key;
                Bytes t2, t3;
                if (!pla_item_object(g, (int)p.item_object, key, t2, log, err, new_items, &t3)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
                if (!t2.empty()) {
                    int fi = g.find(kPlaItemObjects);
                    if (fi < 0 || !g.write_mod(g.files()[(size_t)fi], t2, err)) { std::fprintf(stderr, "item objects: %s\n", err.c_str()); return 1; }
                }
                if (!t3.empty()) {
                    int fi = g.find(kPlaItemRegistry);
                    if (fi < 0 || !g.write_mod(g.files()[(size_t)fi], t3, err)) { std::fprintf(stderr, "item object registry: %s\n", err.c_str()); return 1; }
                }
                p.item_object = key;
            }
        Bytes out;
        std::string path = "bin/field/param/placement/" + area + "/" + specs[0].kind + "/" + specs[0].kind + ".bin";
        g.names().add(path), g.refresh_names();
        if (!pla_place_add(g, area, specs, out, log, err) || !g.put_mod_file(path, path, out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s  %s (%zu bytes)\n", log.c_str(), path.c_str(), out.size());
    } else if (cmd == "plaempty" && argc - a > 3) {  // --mod <dir> plaempty <new path> <copy of>: an empty placement file (copy_of's
        // list left empty), into the mod beside copy_of
        Bytes out;
        if (!pla_placement_empty(g, argv[a + 3], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        g.names().add(argv[a + 2]), g.refresh_names();
        if (!g.mod().empty() && !g.put_mod_file(argv[a + 3], argv[a + 2], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s: empty (%zu bytes)\n", argv[a + 2], out.size());
    } else if (cmd == "navrect" && argc - a > 7) {  // navrect <out.trnm> x0 z0 x1 z1 y [template .trnm]: a one-rectangle navmesh
        // (formats/havokcol.h hknav_rect) over the photo studio's (or the template's); "same" as out: the template rewritten unchanged
        std::string tp = argc - a > 8 ? argv[a + 8] : "bin/field/terrain/ha_area00_s09/navmesh/navmesh.trnm";
        Bytes tpl, out;
        int fi = g.find(fnv1a64(tp));
        if (fi < 0 || !g.read(g.files()[(size_t)fi], tpl, err)) { std::fprintf(stderr, "no %s\n", tp.c_str()); return 1; }
        if (!hktag_rewrite(tpl, {}, out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("template rewritten unchanged: %s\n", out == tpl ? "the same bytes" : "DIFFERENT");
        if (!hknav_rect(tpl, (float)std::atof(argv[a + 3]), (float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6]),
                        (float)std::atof(argv[a + 7]), out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::vector<NavMesh> ms;
        if (!parse_navmeshes(out, ms, err)) { std::fprintf(stderr, "read back: %s\n", err.c_str()); return 1; }
        std::printf("%zu bytes, %zu faces, %zu verts, %.1f..%.1f x %.1f..%.1f z\n", out.size(), ms[0].faces(), ms[0].pos.size() / 3, ms[0].lo[0], ms[0].hi[0], ms[0].lo[2], ms[0].hi[2]);
        if (!write_file(argv[a + 2], out.data(), out.size())) return 1;
    } else if (cmd == "plaareaadd" && argc - a > 3) {  // --mod <dir> plaareaadd <area> <copy of> [own] [start=x,y,z] [<field>=<value>...]: an Arceus
        // area added (formats/pla_areas.h); own = its placement / navmesh / model pack paths named after it (else the copy's files)
        PlaAreaSpec sp;
        sp.name = argv[a + 2], sp.copy_of = argv[a + 3];
        for (int k = a + 4; k < argc; k++) {
            std::string o = argv[k];
            size_t eq = o.find('=');
            if (o == "own") sp.own_paths = true;
            else if (o.rfind("start=", 0) == 0) { sp.start = std::sscanf(o.c_str() + 6, "%f,%f,%f", &sp.start_pos[0], &sp.start_pos[1], &sp.start_pos[2]) == 3; }
            else if (o.rfind("bounds=", 0) == 0)  // (min x,y,z, max x,y,z: where the player can be)
                sp.box = std::sscanf(o.c_str() + 7, "%f,%f,%f,%f,%f,%f", &sp.box_pos[0], &sp.box_pos[1], &sp.box_pos[2], &sp.box_size[0], &sp.box_size[1], &sp.box_size[2]) == 6;
            else if (eq != std::string::npos && std::isdigit((unsigned char)o[0])) sp.strings[std::atoi(o.c_str())] = o.substr(eq + 1);
            else { std::fprintf(stderr, "what is %s?\n", o.c_str()); return 1; }
        }
        Bytes out;
        std::string log;
        if (!pla_area_add(g, sp, out, log, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s", log.c_str());
        int fi = g.find(kPlaAreaTable);
        if (!g.mod().empty() && (fi < 0 || !g.write_mod(g.files()[(size_t)fi], out, err))) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("area table %zu bytes%s\n", out.size(), g.mod().empty() ? " (no --mod: not saved)" : ", into the mod");
        // the area's terrain pack (the game opens bin/archive/field/terrain/<area>.gfpak for every area; an interior's holds its
        // navmesh - without one the map change crashes in Havok's loader): the copied area's, under the new name
        std::string tp = "bin/archive/field/terrain/" + sp.copy_of + ".gfpak", tn = "bin/archive/field/terrain/" + sp.name + ".gfpak";
        Bytes tb;
        if (!read_file(g.romfs() + "/" + tp, tb)) std::printf("  (no %s: none copied)\n", tp.c_str());
        else if (!g.mod().empty()) {
            if (!write_file(g.mod() + "/" + tn, tb.data(), tb.size())) { std::fprintf(stderr, "can't write %s\n", tn.c_str()); return 1; }
            std::printf("  %s (a copy of %s's terrain pack: its navmesh)\n", tn.c_str(), sp.copy_of.c_str());
        }
    } else if (cmd == "groundcheck" && argc - a > 2) {  // groundcheck <Arceus area>: placed things' heights vs the terrain under them
        g.names().load_list(names_default_pla());
        g.refresh_names();
        Level lv;
        if (!lv.load_area(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        struct Hf { float ox, oz, cx, cy, cz; uint32_t nx, nz; std::vector<float> h; };
        std::vector<Hf> hfs;
        for (const LevelObject &o : lv.objects) {
            if (o.type != "terrain") continue;
            Bytes b;
            int fi = g.find(fnv1a64(o.model));
            if (fi < 0 || !g.read(g.files()[fi], b, err)) continue;
            fb::Table h = fb::Table::root(fb::Buf{b.data(), b.size()});
            Hf f;
            f.ox = o.world[12], f.oz = o.world[14];
            f.cx = h.table(1).scalar<float>(0, 1), f.cy = h.table(1).scalar<float>(1, 1), f.cz = h.table(1).scalar<float>(2, 1);
            f.nx = h.scalar<uint32_t>(3), f.nz = h.scalar<uint32_t>(4);
            fb::Vec hv = h.vec(5);
            for (uint32_t i = 0; i < hv.count; i++) f.h.push_back(hv.scalar<float>(i) * f.cy);
            std::printf("terrain %s at %.0f %.0f, %u x %u\n", o.model.c_str(), f.ox, f.oz, f.nx, f.nz);
            hfs.push_back(std::move(f));
        }
        auto height = [&](float x, float z, float &y) {
            for (const Hf &f : hfs) {
                float fx = (x - f.ox) / f.cx, fz = (z - f.oz) / f.cz;
                if (fx < 0 || fz < 0 || fx >= f.nx - 1 || fz >= f.nz - 1) continue;
                uint32_t ix = (uint32_t)fx, iz = (uint32_t)fz;
                float tx = fx - ix, tz = fz - iz;
                auto H = [&](uint32_t a2, uint32_t b2) { return f.h[b2 * f.nx + a2]; };
                y = (H(ix, iz) * (1 - tx) + H(ix + 1, iz) * tx) * (1 - tz) + (H(ix, iz + 1) * (1 - tx) + H(ix + 1, iz + 1) * tx) * tz;
                return true;
            }
            return false;
        };
        for (const char *kind : {"instance", "object"}) {
            int n = 0, out = 0, bins[6] = {};  // below >10, below 2..10, |d| < 2, above 2..10, above > 10
            for (const LevelObject &o : lv.objects) {
                if (o.type != kind || o.model_id < 0) continue;
                float y;
                if (!height(o.world[12], o.world[14], y)) { out++; continue; }
                float d = o.world[13] - y;
                n++;
                bins[d < -10 ? 0 : d < -2 ? 1 : d < 2 ? 2 : d < 10 ? 3 : 4]++;
                if (std::getenv("LS_GROUND") && std::fabs(d) > 2) std::printf("    %-24s %-60s %.1f %.1f %.1f  ground %.1f\n", o.name.c_str(), o.model.c_str(), o.world[12], o.world[13], o.world[14], y);
            }
            std::printf("%ss: %d over the terrain (%d outside it): below >10 m %d, below 2-10 m %d, within 2 m %d, above 2-10 m %d, above >10 m %d\n",
                        kind, n, out, bins[0], bins[1], bins[2], bins[3], bins[4]);
        }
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
    } else if (cmd == "zanpcnew" && argc - a > 7) {  // --mod <dir> zanpcnew <scene> <object> <new name, same length> dx dy dz [asset]: a new Z-A NPC
        // (research: a copy of a spawner object under a name of its own in that scene, with a spawner entry of its own)
        std::string src = argv[a + 3], nn = argv[a + 4];
        if (nn.size() != src.size()) { std::fprintf(stderr, "the new name must be as long as the old (%zu)\n", src.size()); return 1; }
        float d[3] = {(float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6]), (float)std::atof(argv[a + 7])};
        Level lv;
        if (!lv.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int k = -1;
        for (size_t i = 0; i < lv.objects.size() && k < 0; i++)
            if (lv.objects[i].owner == (int)i && lv.objects[i].name == src) k = (int)i;
        if (k < 0) { std::fprintf(stderr, "no %s in %s\n", src.c_str(), argv[a + 2]); return 1; }
        int file = -1;
        std::vector<uint32_t> entry;
        if (!lv.duplicate(k, d, err, &file, &entry)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        LevelFile &f = lv.files[(size_t)file];
        // the copy's name, in place (the copy is the second entry naming src)
        size_t at = 0, hits = 0;
        for (size_t p = 0; (p = std::string((const char *)f.data.data(), f.data.size()).find(src, p)) != std::string::npos; p += src.size())
            if (++hits == 2) { at = p; break; }
        if (hits < 2) { std::fprintf(stderr, "the copy's name wasn't found\n"); return 1; }
        std::memcpy(f.data.data() + at, nn.data(), nn.size());
        g.names().add(f.path), g.refresh_names();
        int fi = g.find(fnv1a64(f.path));
        if (fi < 0 || !g.write_mod(g.files()[fi], f.data, err)) { std::fprintf(stderr, "%s: %s\n", f.path.c_str(), err.c_str()); return 1; }
        // its spawner entry: the original's copied, its id and object name the new name (its look: asset when given)
        NpcData &nd = npc_data();
        if (!nd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        NpcInfo *ni = nd.by_object(src);
        if (!ni) { std::fprintf(stderr, "%s has no spawner entry\n", src.c_str()); return 1; }
        NpcTable &t = *nd.tables[(size_t)ni->table];
        size_t slash = ni->path.rfind('/');
        std::string vec = ni->path.substr(0, slash), np = vec + "/" + std::to_string(std::atoi(ni->path.c_str() + slash + 1) + 1);
        if (!t.doc.duplicate(vec, (size_t)std::atoi(ni->path.c_str() + slash + 1))) { std::fprintf(stderr, "can't copy its entry\n"); return 1; }
        t.doc.set_string(np + "/id", nn);
        if (argc - a > 8) t.doc.set_string(np + "/assetId", argv[a + 8]);
        int named = 0;
        for (int c = 0; t.doc.at(np + "/appearingConditionList/" + std::to_string(c)); c++)
            for (int o = 0; t.doc.at(np + "/appearingConditionList/" + std::to_string(c) + "/spawnerObjectInfoList/" + std::to_string(o)); o++) {
                std::string op = np + "/appearingConditionList/" + std::to_string(c) + "/spawnerObjectInfoList/" + std::to_string(o) + "/objectName";
                if (fb::DVal *v = t.doc.at(op); v && v->str == src) named += t.doc.set_string(op, nn);
            }
        t.dirty = true;
        if (!nd.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s copied as %s in %s (moved %.1f %.1f %.1f), its spawner entry %s (%d object names) into %s\n", src.c_str(), nn.c_str(),
                    f.path.c_str(), d[0], d[1], d[2], np.c_str(), named, g.mod().c_str());
    } else if (cmd == "spawnadd" && argc - a > 6) {  // --mod <dir> spawnadd <Arceus area> <spawner #> x y z: a copy of that spawner there
        PokemonData &pd = pokemon_data();
        float p[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
        int k = pd.add_arceus_spawner(g, argv[a + 2], std::atoi(argv[a + 3]), p, err);
        if (k < 0 || !pd.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        const PokemonSpawn &s = pd.arceus_area(g, argv[a + 2])[(size_t)k];
        std::printf("spawner %s at %.1f %.1f %.1f: %s - saved\n", s.id.c_str(), s.pos[0], s.pos[1], s.pos[2], pd.name(g, s.encounters[0].species).c_str());
    } else if (cmd == "quests" || cmd == "questadd" || cmd == "questwire" || cmd == "questrm") {
        // quests: the requests; --mod <dir> questadd <like> <name> <title>: a new one; --mod <dir> questwire <name> <npc>
        // <area> <line 1> <line 2>: talking to the NPC starts it (saying line 1), talking again completes it (line 2)
        g.names().load_list(names_default_pla());
        g.refresh_names();
        QuestData &qd = quest_data();
        if (!qd.load(g, err)) { std::fprintf(stderr, "no requests %s\n", err.c_str()); return 1; }
        auto find = [&](const std::string &n) { for (size_t i = 0; i < qd.quests().size(); i++) if (qd.quests()[i].name == n) return (int)i; return -1; };
        if (cmd == "questrm" && argc - a > 2) {  // (--mod <dir> questrm <name>: out of the request list)
            int k = find(argv[a + 2]);
            size_t before = qd.quests().size();
            if (k < 0 || !qd.remove(g, qd.quests()[(size_t)k], err) || !qd.save(g, err)) { std::fprintf(stderr, "not removed: %s\n", k < 0 ? "no such request" : err.c_str()); return 1; }
            std::printf("%s removed (%zu -> %zu requests)\n", argv[a + 2], before, qd.quests().size());
            return 0;
        }
        if (cmd == "quests") {
            for (const Quest &q : qd.quests()) {
                bool all = argc - a > 2 && std::string(argv[a + 2]) == "all";  // (quests all: every one in full)
                if (argc - a > 2 && !all && q.name != argv[a + 2]) continue;
                std::printf("%-10s #%-4u %-40s client %s\n", q.name.c_str(), q.number, qd.text(g, q, q.title).c_str(), qd.text(g, q, q.client, true).c_str());
                if (argc - a <= 2) continue;
                std::printf("  %s\n", qd.description(g, q).c_str());
                for (const QuestStage &st : q.stages)
                    std::printf("  stage %3u: %s | outline: %.60s | marker %s in %s\n", st.value, qd.text(g, q, st.objective).c_str(), qd.text(g, q, st.outline).c_str(),
                                event_data().name(st.marker).c_str(), event_data().name(st.marker_area).c_str());
                for (const QuestStage &st : q.stages)
                    for (const EvAction &r : st.rewards) {
                        const char *kn = EventData::action_kind(r.kind);
                        std::printf("  stage %3u then %s", st.value, *kn ? kn : ("#" + hex64(r.kind)).c_str());
                        for (const std::string &x : r.args) std::printf(" %s", x.c_str());
                        std::printf("\n");
                    }
                for (const EvTrigger *t : qd.triggers(g, q)) std::printf("  trigger: %s\n", event_data().describe(*t).c_str());
            }
        } else if (cmd == "questadd" && argc - a > 4) {
            uint32_t num = 0;
            for (const Quest &q : qd.quests()) if (!q.main() && q.number >= num) num = q.number + 1;
            int k = qd.add(g, find(argv[a + 2]), argv[a + 3], num, argv[a + 4], err);
            if (k < 0 || !qd.save(g, err) || !messages().save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("request %s #%u \"%s\" - saved\n", argv[a + 3], num, qd.text(g, qd.quests()[(size_t)k], qd.quests()[(size_t)k].title).c_str());
        } else if (cmd == "questwire" && argc - a > 6) {
            EventData &ed = event_data();
            std::string name = argv[a + 2], npc = argv[a + 3], area = argv[a + 4];
            std::string dat = "script/z_" + (area.rfind("ha_", 0) == 0 ? area.substr(3) : area) + ".dat";
            for (int i = 0; i < 2; i++) {
                std::string label = "msg_" + name + "_talk_" + std::to_string(i + 1);
                if (!messages().add_line(g, "bin/message/English/" + dat, label, std::string("[VAR BD06 0000]") + argv[a + 5 + i])) { std::fprintf(stderr, "no %s\n", dat.c_str()); return 1; }
                EvTriggerDef d;
                d.where_kind = 0xab00e1a6f5d27687ull, d.where = npc;  // (npc_talk)
                // (quest_progress_condition: <= 1 - not yet started, opened or not - then = 10)
                d.conds.push_back({0x2041c674206fe0a7ull, i == 0 ? 0x488b1f9fbc949365ull : 0xb763cbe88b6f844full, name, i == 0 ? "1" : "10", ""});
                if (i == 0 && std::getenv("LS_QUEST_UNLOCK")) d.actions.push_back({0x861ac906050fbc07ull, {"FSYS_QUEST_MENU_DISABLE"}});  // (tests: requests on early)
                d.actions.push_back({0xea08f03627ca535full, {label, dat, npc}});  // (simple_message_chara)
                if (i == 0) d.actions.push_back({0xacdcfb9b749a3d26ull, {name, "TRUE"}});  // (quest_start)
                else d.actions.push_back({0x7f22b0cafa5dfd63ull, {name, "TRUE"}});        // (quest_end)
                if (ed.add_own_trigger(g, d, err) < 0) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            }
            int qi = find(name);  // (its stages point at the NPC; its first step's objective: talk to them again)
            if (qi >= 0) {
                Quest &q = qd.quests()[(size_t)qi];
                for (size_t k = 0; k < q.stages.size(); k++) qd.set_marker(q, k, npc, area);
                for (const QuestStage &st : q.stages)
                    if (st.value == 10) qd.set_text(g, q, st.objective, "Talk to the new NPC by the village gate again.");
            }
            if (!ed.save(g, err) || !messages().save(g, err) || !qd.save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            for (const EvTrigger &t : ed.triggers()) if (t.path == EventData::own_trigger_path()) std::printf("%s\n", ed.describe(t).c_str());
        }
    } else if (cmd == "questnative" && argc - a > 3) {  // --mod <dir> questnative <quest.json> <mod lua dir>: Arceus, the game's own request
        // for it (questnative.h: stages, texts, rewards, marker zones, banner events) made into the mod, the quest saved
        std::ifstream f(argv[a + 2], std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        QuestDef q;
        if (!f || !quest_from_json(ss.str(), q, err)) { std::fprintf(stderr, "%s\n", err.empty() ? "can't read it" : err.c_str()); return 1; }
        g.names().load_list(names_default_pla());
        g.refresh_names();
        std::string rep;
        if (!quest_make_native(g, q, err, &rep)) { std::fprintf(stderr, "not made: %s\n%s", err.c_str(), rep.c_str()); return 1; }
        if (!quest_save(argv[a + 3], q, false, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%ssaved %s/quests/%s.lua (+ .json)\n", rep.c_str(), argv[a + 3], q.id.c_str());
    } else if (cmd == "questgen" && argc - a > 2) {  // questgen <quest.json> [za|pla] [<mod lua dir>]: the Lua the Quest Builder writes for it (with a lua dir: saved there)
        std::string text;
        std::ifstream f(argv[a + 2], std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        QuestDef q;
        if (!f || !quest_from_json(ss.str(), q, err)) { std::fprintf(stderr, "%s\n", err.empty() ? "can't read it" : err.c_str()); return 1; }
        bool za = argc - a > 3 ? std::string(argv[a + 3]) == "za" : g.kind() == GameKind::ZA;
        std::string chk = quest_check(q, za);
        if (!chk.empty()) std::fprintf(stderr, "%s", chk.c_str());
        if (argc - a > 4) {
            if (za && !q.native.empty()) {  // (Z-A native: the side mission entry and its texts, into --mod)
                if (!za_native_save(g, q, err)) { std::fprintf(stderr, "native: %s\n", err.c_str()); return 1; }
                std::printf("native side mission %s (SYS_WORK_QUEST_%d) written into %s\n", q.native.c_str(), q.native_work, g.mod().c_str());
            } else if (!za && !q.native.empty()) {  // (Arceus native: the game's own request, into --mod - as questnative)
                g.names().load_list(names_default_pla());
                g.refresh_names();
                std::string rep;
                if (!quest_make_native(g, q, err, &rep)) { std::fprintf(stderr, "native: %s\n%s", err.c_str(), rep.c_str()); return 1; }
                std::printf("%snative request %s written into %s\n", rep.c_str(), q.native.c_str(), g.mod().c_str());
            }
            if (!quest_save(argv[a + 4], q, za, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("saved %s/quests/%s.lua (+ .json, quests.lua)\n", argv[a + 4], q.id.c_str());
        } else std::printf("%s", quest_to_lua(q, za).c_str());
    } else if (cmd == "zaquestbin" && argc - a > 2) {  // zaquestbin <quest list path>: read and written again (za_questbin), compared
        g.names().add(argv[a + 2]);
        g.refresh_names();
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b;
        std::vector<ZqQuest> qs, again;
        if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err) || !zq_decode(b, qs, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Bytes w = zq_encode(qs);
        if (!zq_decode(w, again, err)) { std::fprintf(stderr, "written: %s\n", err.c_str()); return 1; }
        Bytes w2 = zq_encode(again);
        std::printf("%zu quests, %zu -> %zu bytes, written again %s\n", qs.size(), b.size(), w.size(), w == w2 ? "identically" : "DIFFERENTLY");
        for (const ZqQuest &z : qs)
            if (argc - a > 3) std::printf("  %s %s %s stages %zu\n", z.id ? z.id->c_str() : "-", z.work ? z.work->c_str() : "-", z.title ? z.title->c_str() : "-", z.stages ? z.stages->size() : 0);
    } else if (cmd == "packtex" && argc - a > 2) {  // packtex <gfpak (romfs path)>: its textures - their names, formats and sizes
        Gfpak pk;
        if (!pk.open(g.romfs() + "/" + argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::map<std::string, int> fmts;
        for (size_t i = 0; i < pk.entries().size(); i++) {
            Bytes b;
            Bntx t;
            std::string e2;
            if (!pk.read(i, b, e2) || !t.parse(b, e2) || t.tex.empty()) continue;
            const TexInfo &ti = t.tex[0];
            std::string f = tex_format(ti.format).name;
            fmts[f]++;
            if (argc - a > 3 && f != argv[a + 3]) continue;
            std::printf("%-40s %-8s %ux%u mips %u\n", ti.name.c_str(), f.c_str(), ti.width, ti.height, ti.mips);
        }
        for (auto &[f, n] : fmts) std::printf("  %s: %d\n", f.c_str(), n);
    } else if (cmd == "bc7test" && argc - a > 2) {  // bc7test <file.bntx> [layer]: every block re-encoded (bc7_encode_block), the error
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b, lin;
        Bntx t;
        uint32_t w, h;
        int layer = argc - a > 3 ? std::atoi(argv[a + 3]) : 0;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !t.parse(b, err) || !t.mip_linear(0, 0, layer, lin, w, h, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        TexFormat f = tex_format(t.tex[0].format);
        std::vector<uint8_t> px, px2;
        if (!decode_blocks(f, lin.data(), lin.size(), w, h, px, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Bytes enc(lin.size());
        uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
        for (uint32_t by = 0; by < bh; by++)
            for (uint32_t bx = 0; bx < bw; bx++) {
                uint8_t blk[64];
                for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) std::memcpy(blk + (y * 4 + x) * 4, &px[((size_t)(by * 4 + y) * w + bx * 4 + x) * 4], 4);
                bc7_encode_block(blk, &enc[((size_t)by * bw + bx) * 16]);
            }
        if (!decode_blocks(f, enc.data(), enc.size(), w, h, px2, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        double se = 0;
        int worst = 0;
        for (size_t i = 0; i < px.size(); i++) { int d = std::abs((int)px[i] - (int)px2[i]); se += d * d; worst = std::max(worst, d); }
        size_t bad = 0;  // (blocks off by more than 24 somewhere)
        for (uint32_t by = 0; by < bh; by++)
            for (uint32_t bx = 0; bx < bw; bx++) {
                int m = 0;
                for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) for (int c = 0; c < 4; c++) {
                    size_t i = ((size_t)(by * 4 + y) * w + bx * 4 + x) * 4 + c;
                    m = std::max(m, std::abs((int)px[i] - (int)px2[i]));
                }
                bad += m > 24;
            }
        std::printf("%zu of %u blocks off by more than 24\n", bad, bw * bh);
        double rmse = std::sqrt(se / px.size());
        std::printf("%ux%u layer %d: re-encoded, RMSE %.2f, PSNR %.1f dB, worst %d\n", w, h, layer, rmse, 20 * std::log10(255.0 / std::max(rmse, 1e-9)), worst);
    } else if (cmd == "terrainpaint" && argc - a > 6) {  // --mod <dir> terrainpaint <area> x z radius <layer #|name> [strength 0..1]: painted, saved
        TerrainEdit &te = terrain_edit();
        if (!te.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        float x = (float)std::atof(argv[a + 3]), z = (float)std::atof(argv[a + 4]), r = (float)std::atof(argv[a + 5]);
        std::string ln = argv[a + 6];
        int layer = std::isdigit((unsigned char)ln[0]) ? std::atoi(ln.c_str()) : -1;
        for (size_t i = 0; i < te.layers().size() && layer < 0; i++) if (te.layers()[i].find(ln) != std::string::npos) layer = (int)i;
        float st = argc - a > 7 ? (float)std::atof(argv[a + 7]) : 1;
        int before = te.layer_at(x, z);
        auto ch = te.paint(x, z, r, st, layer);
        if (ch.empty() || !te.save(g, err)) { std::fprintf(stderr, "not painted: %s\n", ch.empty() ? "nothing there (or no such layer)" : err.c_str()); return 1; }
        std::printf("painted %s at %.1f %.1f (r %.0f m, %zu chunk(s)): the heaviest layer there %s -> %s; saved\n", te.layers()[(size_t)layer].c_str(), x, z, r, ch.size(),
                    before >= 0 ? te.layers()[(size_t)before].c_str() : "-", te.layers()[(size_t)te.layer_at(x, z)].c_str());
    } else if (cmd == "bseq" && argc - a > 2) {  // bseq <bin/demo/sequence/dNNN.bseq | all>: an Arceus cutscene's commands (all: every one named, read)
        std::vector<std::string> paths;
        if (std::string(argv[a + 2]) == "all") { for (const FileRef &f : g.files()) if (f.path.rfind("bin/demo/sequence/", 0) == 0) paths.push_back(f.path); }
        else paths.push_back(argv[a + 2]);
        for (const std::string &p : paths) {
            int fi = g.find(fnv1a64(p));
            Bytes b;
            Bseq q;
            if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err) || !q.parse(b, err)) { std::printf("%s: %s\n", p.c_str(), fi < 0 ? "no such file" : err.c_str()); continue; }
            size_t named = 0;
            for (const BseqCmd &c : q.cmds) named += *bseq_type_name(c.type) != 0;
            std::printf("%s: %u frames, %zu commands (%zu of a named type), %zu types\n", p.c_str(), q.frames, q.cmds.size(), named, q.types.size());
            if (paths.size() > 1) continue;
            for (const BseqCmd &c : q.cmds) {
                const char *n = bseq_type_name(c.type);
                char id[24];
                std::snprintf(id, sizeof id, "%016llx", (unsigned long long)c.type);
                std::printf("  %5u-%-5u track %-4u %-12s %s\n", c.start, c.end, c.track, *n ? n : id, bseq_summary(b.data() + c.at_data, c.size).c_str());
            }
        }
    } else if (cmd == "bseqset" && argc - a > 4) {  // --mod <dir> bseqset <bseq> <command #> <part #> <value> | frames <start> <end> | dup [track] | rm | track [new #]: saved
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b;
        Bseq q;
        if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err) || !q.parse(b, err)) { std::fprintf(stderr, "%s\n", fi < 0 ? "no such file" : err.c_str()); return 1; }
        size_t ci = (size_t)std::atol(argv[a + 3]);
        if (ci >= q.cmds.size()) { std::fprintf(stderr, "no command %zu\n", ci); return 1; }
        const BseqCmd &c = q.cmds[ci];
        std::string op = argv[a + 4];
        if (op == "dup") { int k = bseq_duplicate(b, (int)ci, argc - a > 5 ? std::atoi(argv[a + 5]) : -1); ci = (size_t)std::max(k, 0); }  // (dup [track]: a copy after it)
        else if (op == "rm") { bseq_remove(b, (int)ci); ci = ci ? ci - 1 : 0; }
        else if (op == "track") std::printf("track %u copied as track %d\n", c.track, bseq_duplicate_track(b, c.track, argc - a > 5 ? std::atoi(argv[a + 5]) : -1));
        else if (op == "frames" && argc - a > 6) bseq_set_frames(b, c, (uint32_t)std::atol(argv[a + 5]), (uint32_t)std::atol(argv[a + 6]));
        else {
            std::vector<BseqPart> ps = bseq_parts(b.data() + c.at_data, c.size);
            size_t pi = (size_t)std::atol(argv[a + 4]);
            if (pi >= ps.size() || !bseq_set(b, c, ps[pi], argv[a + 5], err)) { std::fprintf(stderr, "not set: %s\n", pi >= ps.size() ? "no such part" : err.c_str()); return 1; }
        }
        g.names().add(argv[a + 2]), g.refresh_names();
        if (!g.write_mod(g.files()[(size_t)fi], b, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Bseq back;
        back.parse(b, err);
        std::printf("command %zu now %u-%u %s - saved\n", ci, back.cmds[ci].start, back.cmds[ci].end, bseq_summary(b.data() + back.cmds[ci].at_data, back.cmds[ci].size).c_str());
    } else if (cmd == "timeline" && argc - a > 2) {  // timeline <.trtml>: a Z-A cutscene's tracks and clips (track/lane/clip numbers for tlset)
        g.names().add(argv[a + 2]), g.refresh_names();  // (named: with --mod, the mod's copy is the one read)
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b;
        Timeline tl;
        if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err) || !tl.parse(b)) { std::fprintf(stderr, "%s\n", fi < 0 ? "no such file" : err.c_str()); return 1; }
        std::printf("%u frames, %zu tracks\n", tl.length, tl.tracks.size());
        for (size_t t = 0; t < tl.tracks.size(); t++) {
            std::printf("track %zu %s (kind %u)\n", t, tl.tracks[t].name.c_str(), tl.tracks[t].kind);
            for (const TlClip &c : tl.tracks[t].clips)
                std::printf("  %zu/%d/%d  %5u-%-5u %-40s %s\n", t, c.lane, c.index, c.start, c.end, c.command.c_str(), c.target.c_str());
        }
    } else if (cmd == "tlset" && argc - a > 4) {  // --mod <dir> tlset <.trtml> copyclip|rmclip <track> <lane> <clip> | copytrack|rmtrack <track>: saved
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b;
        if (fi < 0 || !g.read(g.files()[(size_t)fi], b, err)) { std::fprintf(stderr, "%s\n", fi < 0 ? "no such file" : err.c_str()); return 1; }
        std::string op = argv[a + 3];
        int t = std::atoi(argv[a + 4]), l = argc - a > 5 ? std::atoi(argv[a + 5]) : 0, c = argc - a > 6 ? std::atoi(argv[a + 6]) : 0;
        bool ok = op == "copyclip" && argc - a > 6 ? timeline_copy_clip(b, t, l, c, err)
                : op == "rmclip" && argc - a > 6   ? timeline_remove_clip(b, t, l, c, err)
                : op == "copytrack"                ? timeline_copy_track(b, t, err)
                : op == "rmtrack"                  ? timeline_remove_track(b, t, err)
                                                   : (err = "copyclip|rmclip <track> <lane> <clip> | copytrack|rmtrack <track>", false);
        if (!ok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        g.names().add(argv[a + 2]), g.refresh_names();
        if (!g.write_mod(g.files()[(size_t)fi], b, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Timeline back;
        back.parse(b);
        size_t clips = 0;
        for (const TlTrack &tr : back.tracks) clips += tr.clips.size();
        std::printf("%s: now %zu tracks, %zu clips - saved\n", op.c_str(), back.tracks.size(), clips);
    } else if (cmd == "tltest") {  // tltest: every timeline's edits checked - a clip copied / removed, a track copied / removed, a copy's frames apart
        g.names().load_list(names_default());
        g.refresh_names();
        auto same = [](const TlClip &x, const TlClip &y) {
            return x.target == y.target && x.command == y.command && x.start == y.start && x.end == y.end && x.params == y.params;
        };
        auto same_track = [&](const TlTrack &x, const TlTrack &y) {
            if (x.name != y.name || x.kind != y.kind || x.clips.size() != y.clips.size()) return false;
            for (size_t i = 0; i < x.clips.size(); i++) if (!same(x.clips[i], y.clips[i]) || x.clips[i].lane != y.clips[i].lane) return false;
            return true;
        };
        size_t files = 0, tests = 0, bad = 0;
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 6 || f.path.compare(f.path.size() - 6, 6, ".trtml")) continue;
            Bytes b;
            Timeline tl;
            if (!g.read(f, b, err) || !tl.parse(b) || tl.tracks.empty()) continue;
            files++;
            auto fail = [&](const char *what, size_t t) { bad++; std::printf("FAIL %s: %s (track %zu) %s\n", f.path.c_str(), what, t, err.c_str()); };
            for (size_t t = 0; t < tl.tracks.size(); t++) {
                const TlTrack &tr = tl.tracks[t];
                if (tr.clips.empty()) continue;
                // the track's last clip copied: one more in its lane, right after it, the same; the rest as they were
                const TlClip &c = tr.clips.back();
                Bytes e = b;
                Timeline x;
                tests++;
                if (!timeline_copy_clip(e, (int)t, c.lane, c.index, err) || !x.parse(e) || x.tracks.size() != tl.tracks.size()) { fail("copyclip", t); continue; }
                bool ok = x.tracks[t].clips.size() == tr.clips.size() + 1;
                for (size_t u = 0; u < tl.tracks.size() && ok; u++) if (u != t) ok = same_track(x.tracks[u], tl.tracks[u]);
                const TlClip *nc = nullptr;
                for (const TlClip &k : x.tracks[t].clips) if (k.lane == c.lane && k.index == c.index + 1) nc = &k;
                ok = ok && nc && same(*nc, c);
                if (ok && nc->at_start) {  // its frames apart: the copy's start changed, the original's kept
                    uint32_t v = c.start + 7;
                    std::memcpy(e.data() + nc->at_start, &v, 4);
                    Timeline y;
                    y.parse(e);
                    const TlClip *orig = nullptr, *copy = nullptr;
                    for (const TlClip &k : y.tracks[t].clips) {
                        if (k.lane == c.lane && k.index == c.index) orig = &k;
                        if (k.lane == c.lane && k.index == c.index + 1) copy = &k;
                    }
                    ok = orig && copy && orig->start == c.start && copy->start == v;
                }
                if (!ok) { fail("copyclip result", t); continue; }
                // ... and removed again: as it was
                tests++;
                if (!timeline_remove_clip(e, (int)t, c.lane, c.index + 1, err) || !x.parse(e)) { fail("rmclip", t); continue; }
                ok = x.tracks.size() == tl.tracks.size();
                for (size_t u = 0; u < tl.tracks.size() && ok; u++) ok = u == t ? x.tracks[u].clips.size() == tr.clips.size() : same_track(x.tracks[u], tl.tracks[u]);
                if (!ok) fail("rmclip result", t);
                // the original removed: one clip fewer, the rest the same
                Bytes r = b;
                tests++;
                if (!timeline_remove_clip(r, (int)t, c.lane, c.index, err) || !x.parse(r) || x.tracks[t].clips.size() + 1 != tr.clips.size()) fail("rmclip original", t);
            }
            {  // the first track copied (its own clips: one edited, the original's kept) and the first removed
                Bytes e = b;
                Timeline x;
                tests++;
                bool ok = timeline_copy_track(e, 0, err) && x.parse(e) && x.tracks.size() == tl.tracks.size() + 1 && same_track(x.tracks.back(), tl.tracks[0]);
                for (size_t u = 0; u < tl.tracks.size() && ok; u++) ok = same_track(x.tracks[u], tl.tracks[u]);
                if (ok && !x.tracks.back().clips.empty() && x.tracks.back().clips[0].at_start) {
                    uint32_t v = tl.tracks[0].clips[0].start + 5;
                    std::memcpy(e.data() + x.tracks.back().clips[0].at_start, &v, 4);
                    Timeline y;
                    y.parse(e);
                    ok = y.tracks[0].clips[0].start == tl.tracks[0].clips[0].start && y.tracks.back().clips[0].start == v;
                }
                if (!ok) fail("copytrack", 0);
                Bytes r = b;
                tests++;
                ok = timeline_remove_track(r, 0, err) && x.parse(r) && x.tracks.size() + 1 == tl.tracks.size();
                for (size_t u = 1; u < tl.tracks.size() && ok; u++) ok = same_track(x.tracks[u - 1], tl.tracks[u]);
                if (!ok) fail("rmtrack", 0);
            }
        }
        std::printf("%zu timelines, %zu edits checked, %zu failed\n", files, tests, bad);
    } else if (cmd == "terraininfo" && argc - a > 2) {  // terraininfo <Arceus area>: its chunks, the first one's material (its layers)
        TerrainEdit &te = terrain_edit();
        if (!te.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const TerrainChunk &c : te.chunks()) std::printf("%s  %ux%u at %.0f %.0f, cell %.3f x %.1f\n", c.base.c_str(), c.nx, c.nz, c.ox, c.oz, c.cx, c.cy);
        {  // (the splat map's rows: which way they run - its cliff weight against the slope, rows as z or as 1 - z)
            const TerrainChunk &c = te.chunks()[0];
            for (int flip = 0; flip < 4 && c.sw; flip++) {
                double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
                int n = 0;
                for (uint32_t r = 8; r + 8 < c.sh; r += 7)
                    for (uint32_t col = 8; col + 8 < c.sw; col += 7) {
                        float u = (col + 0.5f) / c.sw, v = (r + 0.5f) / c.sh;
                        if (flip & 1) v = 1 - v;
                        if (flip & 2) u = 1 - u;
                        uint32_t x = (uint32_t)(u * (c.nx - 1)), z = (uint32_t)(v * (c.nz - 1));
                        float dx = (c.height(x + 1, z) - c.height(x - 1, z)) / (2 * c.cx), dz = (c.height(x, z + 1) - c.height(x, z - 1)) / (2 * c.cz);
                        double slope = std::sqrt(dx * dx + dz * dz), cl = c.sp[0][((size_t)r * c.sw + col) * 4];
                        sx += slope, sy += cl, sxx += slope * slope, syy += cl * cl, sxy += slope * cl, n++;
                    }
                double cov = sxy / n - sx / n * sy / n, vx = sxx / n - sx / n * sx / n, vy = syy / n - sy / n * sy / n;
                std::printf("splat rows as %s, columns as %s: the cliff weight's correlation with the slope %.3f\n", flip & 1 ? "1 - z" : "z", flip & 2 ? "1 - x" : "x", cov / std::sqrt(vx * vy));
            }
        }
        std::string mp = te.chunks()[0].base + ".trmtr";
        int mi = g.find(fnv1a64(mp));
        Bytes mb;
        std::vector<Material> ms;
        if (mi < 0 || !g.read(g.files()[(size_t)mi], mb, err) || !parse_materials(mb, mp, ms, err)) { std::fprintf(stderr, "%s: %s\n", mp.c_str(), err.c_str()); return 1; }
        for (const Material &m : ms) {
            std::printf("%s: %s\n", m.name.c_str(), m.shader.c_str());
            for (auto &[k, v] : m.options) std::printf("  opt %s = %s\n", k.c_str(), v.c_str());
            for (auto &[k, v] : m.textures) std::printf("  tex %s = %s\n", k.c_str(), v.c_str());
            for (auto &[k, v] : m.ints) std::printf("  int %s = %d\n", k.c_str(), v);
            for (auto &[k, v] : m.floats) std::printf("  float %s = %g\n", k.c_str(), v);
            for (auto &[k, v] : m.vec4s) std::printf("  vec4 %s = %g %g %g %g\n", k.c_str(), v[0], v[1], v[2], v[3]);
        }
    } else if (cmd == "terraincheck" && argc - a > 2) {  // terraincheck <chunk base>: its heightfield against its heightmap and normal map
        std::string base = argv[a + 2];
        Bytes hf, hm, nm;
        auto rd = [&](const std::string &p, Bytes &b) { int i = g.find(fnv1a64(p)); return i >= 0 && g.read(g.files()[i], b, err); };
        if (!rd(base + ".trhf", hf) || !rd(base + "_heightmap.bntx", hm) || !rd(base + "_normalmap.bntx", nm)) { std::fprintf(stderr, "missing: %s\n", err.c_str()); return 1; }
        fb::Table h = fb::Table::root(fb::Buf{hf.data(), hf.size()});
        fb::Table cell = h.table(1);
        float cx = cell.scalar<float>(0, 1), cy = cell.scalar<float>(1, 1), cz = cell.scalar<float>(2, 1);
        uint32_t nx = h.scalar<uint32_t>(3);
        fb::Vec hv = h.vec(5);
        Bntx bh, bn;
        Bytes lh, ln;
        uint32_t w, hh;
        if (!bh.parse(hm, err) || !bh.mip_linear(0, 0, 0, lh, w, hh, err) || !bn.parse(nm, err) || !bn.mip_linear(0, 0, 0, ln, w, hh, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        auto H = [&](uint32_t x, uint32_t z) { return hv.scalar<float>(z * nx + x); };
        std::vector<uint32_t> zs = {200u, 512u, 700u}, xs = {300u, 512u, 800u};
        if (argc - a > 4) xs = {(uint32_t)std::atoi(argv[a + 3])}, zs = {(uint32_t)std::atoi(argv[a + 4])};  // (one sample: x z)
        for (uint32_t z : zs)
            for (uint32_t x : xs) {
                uint16_t t;
                std::memcpy(&t, &lh[(z * w + x) * 2], 2);
                uint32_t v;
                std::memcpy(&v, &ln[(z * w + x) * 4], 4);
                float n0 = (v & 1023) / 1023.0f * 2 - 1, n1 = ((v >> 10) & 1023) / 1023.0f * 2 - 1, n2 = ((v >> 20) & 1023) / 1023.0f * 2 - 1;
                float dx = (H(x + 1, z) - H(x - 1, z)) * cy / (2 * cx), dz = (H(x, z + 1) - H(x, z - 1)) * cy / (2 * cz), l = std::sqrt(dx * dx + 1 + dz * dz);
                std::printf("(%u,%u) hf %.5f map %.5f | normal stored %.3f %.3f %.3f a%u, from heights %.3f %.3f %.3f\n", x, z, H(x, z), half_to_float(t), n0, n1, n2, v >> 30,
                            -dx / l, 1 / l, -dz / l);
            }
    } else if (cmd == "terrainbump" && argc - a > 6) {
        // --mod <dir> terrainbump <Arceus area> x z radius metres [raise|lower|smooth|flatten]: the terrain sculpted (its
        // heightfield, heightmap and normal map)
        TerrainEdit &te = terrain_edit();
        if (!te.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        float px = (float)std::atof(argv[a + 3]), pz = (float)std::atof(argv[a + 4]), rad = (float)std::atof(argv[a + 5]), st = (float)std::atof(argv[a + 6]);
        std::string m = argc - a > 7 ? argv[a + 7] : "raise";
        TerrainEdit::Mode mode = m == "lower" ? TerrainEdit::Lower : m == "smooth" ? TerrainEdit::Smooth : m == "flatten" ? TerrainEdit::Flatten : TerrainEdit::Raise;
        float before = te.height_at(px, pz);
        auto ch = te.brush(px, pz, rad, st, mode, before);
        if (ch.empty()) { std::fprintf(stderr, "no terrain there\n"); return 1; }
        std::printf("height at %.1f %.1f: %.2f -> %.2f (%zu chunk(s))\n", px, pz, before, te.height_at(px, pz), ch.size());
        if (!te.save(g, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        std::printf("saved into the mod\n");
    } else if (cmd == "npcrm" && argc - a > 3) {  // --mod <dir> npcrm <Arceus area> <npc>: the NPC out of its npc.bin
        Level lv;
        if (!lv.load_area(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int k = -1;
        size_t before = 0;
        for (size_t i = 0; i < lv.objects.size(); i++) if (lv.objects[i].type == "npc") { before++; if (lv.objects[i].name == argv[a + 3] && k < 0) k = (int)i; }
        if (k < 0 || !lv.remove(k, err)) { std::fprintf(stderr, "not removed: %s\n", k < 0 ? "no such NPC" : err.c_str()); return 1; }
        LevelFile &f = lv.files[lv.objects[k].scene_file];
        int fi = g.find(fnv1a64(f.path));
        if (fi < 0 || !g.write_mod(g.files()[fi], f.data, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        Level again;
        size_t after = 0;
        if (again.load_area(g, argv[a + 2], err)) for (const LevelObject &o : again.objects) after += o.type == "npc";
        std::printf("%s removed (NPC placements %zu -> %zu)\n", argv[a + 3], before, after);
    } else if (cmd == "npcname" && argc - a > 4) {  // --mod <dir> npcname <Arceus area> <npc> <namelist label>: its name (the name box)
        Level lv;
        if (!lv.load_area(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int k = -1;
        for (size_t i = 0; i < lv.objects.size(); i++) if (lv.objects[i].type == "npc" && lv.objects[i].name == argv[a + 3]) k = (int)i;
        if (k < 0 || !lv.set_npc_name(k, fnv1a64(argv[a + 4]), err)) { std::fprintf(stderr, "not set: %s\n", k < 0 ? "no such NPC" : err.c_str()); return 1; }
        LevelFile &f = lv.files[lv.objects[k].scene_file];
        int fi = g.find(fnv1a64(f.path));
        if (fi < 0 || !g.write_mod(g.files()[fi], f.data, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        std::printf("%s is %s now\n", argv[a + 3], argv[a + 4]);
    } else if (cmd == "npcadd" && argc - a > 5) {  // --mod <dir> npcadd <Arceus area> x y z [chara hex]: a new NPC standing there, always
        g.names().load_list(names_default_pla());
        g.refresh_names();
        Level lv;
        if (!lv.load_area(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        float p[3] = {(float)std::atof(argv[a + 3]), (float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5])};
        uint64_t chara = argc - a > 6 ? std::strtoull(argv[a + 6], nullptr, 16) : 0;
        int nf = -1;
        std::vector<uint32_t> ne;
        if (!lv.add_npc(p, chara, err, &nf, &ne)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Level again;
        LevelFile &f = lv.files[nf];
        int fi = g.find(fnv1a64(f.path));
        if (fi < 0 || !g.write_mod(g.files()[fi], f.data, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        if (!again.load_area(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const LevelObject &o : again.objects)
            if (o.type == "npc" && o.name.find("_npc_new_") != std::string::npos)
                std::printf("%s at %.2f %.2f %.2f [%s] chara %016llx\n", o.name.c_str(), o.world[12], o.world[13], o.world[14], o.note.c_str(), (unsigned long long)o.chara);
    } else if ((cmd == "objdup" && argc - a > 6) || (cmd == "objdel" && argc - a > 3) || (cmd == "objadd" && argc - a > 7)) {
        // --mod <dir> objdup <scene | Arceus area> <name part> dx dy dz | objdel <scene> <name part> | objadd <scene> <like: name part> <model.trmdl> x y z (its bottom's middle)
        bool arceus = g.kind() == GameKind::Arceus;
        g.names().load_list(arceus ? names_default_pla() : names_default());
        g.refresh_names();
        Level lv;
        if (!(arceus ? lv.load_area(g, argv[a + 2], err) : lv.load(g, argv[a + 2], err))) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        size_t before = lv.objects.size();
        int k = -1;
        for (size_t i = 0; i < lv.objects.size() && k < 0; i++)
            if (lv.can_restructure((int)i) && (lv.objects[i].name.find(argv[a + 3]) != std::string::npos || lv.objects[i].model.find(argv[a + 3]) != std::string::npos)) k = (int)i;
        if (k < 0) { std::fprintf(stderr, "no object like %s that can be copied / removed\n", argv[a + 3]); return 1; }
        std::printf("%s: %s [%s] at %.2f %.2f %.2f (%s)\n", cmd.c_str(), lv.objects[k].name.c_str(), lv.objects[k].type.c_str(), lv.objects[k].world[12],
                    lv.objects[k].world[13], lv.objects[k].world[14], lv.files[lv.objects[k].scene_file].path.c_str());
        int nf = -1;
        std::vector<uint32_t> ne;
        bool ok;
        if (cmd == "objdup" && std::getenv("LS_ALL")) {  // (tests: every object like it, last first so the earlier ones' places hold)
            float off[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
            int n = 0;
            ok = true;
            for (int i = (int)lv.objects.size() - 1; i >= 0 && ok; i--)
                if (lv.can_restructure(i) && (lv.objects[i].name.find(argv[a + 3]) != std::string::npos || lv.objects[i].model.find(argv[a + 3]) != std::string::npos))
                    ok = lv.duplicate(i, off, err), n++;
            std::printf("%d copied\n", n);
        } else if (cmd == "objdup") {
            float off[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
            ok = lv.duplicate(k, off, err, &nf, &ne);
        } else if (cmd == "objadd") {
            float pos[3] = {(float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6]), (float)std::atof(argv[a + 7])};
            Model md;  // (its bottom's middle there: the games' props are often modelled where they stood)
            if (!load_model(g, argv[a + 4], md, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            float t[3] = {pos[0] - (md.lo[0] + md.hi[0]) / 2, pos[1] - md.lo[1], pos[2] - (md.lo[2] + md.hi[2]) / 2};
            if (arceus) t[0] = pos[0], t[1] = pos[1], t[2] = pos[2];  // (Arceus's props stand on their origin)
            ok = lv.add_model(k, argv[a + 4], t, err, &nf, &ne);
        } else if (std::getenv("LS_ALL")) {  // (tests: every object like it, last first)
            int n = 0;
            ok = true;
            for (int i = (int)lv.objects.size() - 1; i >= 0 && ok; i--)
                if (lv.can_restructure(i) && (lv.objects[i].name.find(argv[a + 3]) != std::string::npos || lv.objects[i].model.find(argv[a + 3]) != std::string::npos))
                    ok = lv.remove(i, err), n++;
            std::printf("%d removed\n", n);
        } else ok = lv.remove(k, err);
        if (!ok || !lv.reload(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("objects %zu -> %zu\n", before, lv.objects.size());
        int n = lv.find_entry(nf, ne);
        if (n >= 0) std::printf("new: %s [%s] %s at %.2f %.2f %.2f\n", lv.objects[n].name.c_str(), lv.objects[n].type.c_str(), lv.objects[n].model.c_str(),
                                lv.objects[n].world[12], lv.objects[n].world[13], lv.objects[n].world[14]);
        for (LevelFile &f : lv.files) {
            if (!f.dirty) continue;
            int fi = g.find(fnv1a64(f.path));
            if (fi < 0 || !g.write_mod(g.files()[fi], f.data, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("saved %s (%zu bytes)\n", f.path.c_str(), f.data.size());
        }
    } else if (cmd == "turn" && argc - a > 6) {  // --mod <dir> turn <anim.tranm> <bone> rx ry rz: a bone's keys turned (degrees)
        std::string p = argv[a + 2];
        int fi = g.find(fnv1a64(p));
        Bytes b;
        Animation an;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !an.parse(b, err)) { std::fprintf(stderr, "%s: %s\n", p.c_str(), fi < 0 ? "no such file" : err.c_str()); return 1; }
        int t = an.find(argv[a + 3]);
        if (t < 0) { std::fprintf(stderr, "%s doesn't animate %s\n", p.c_str(), argv[a + 3]); return 1; }
        float e[3], dq[4];
        for (int c = 0; c < 3; c++) e[c] = (float)std::atof(argv[a + 4 + c]) * 3.14159265f / 180;
        quat_from_euler_xyz(e, dq);
        int n = an.turn(t, dq);
        g.names().add(p);
        g.refresh_names();
        if (!g.write_mod(g.files()[fi], an.file, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Animation back;  // (read back from the mod)
        Bytes rb;
        if (!g.read(g.files()[fi], rb, err) || !back.parse(rb, err)) { std::fprintf(stderr, "read back: %s\n", err.c_str()); return 1; }
        const float *q0 = back.tracks[t].r.q.data();
        std::printf("%d keys turned, saved into %s; first key now %.3f %.3f %.3f %.3f\n", n, g.mod().c_str(), q0[0], q0[1], q0[2], q0[3]);
    } else if (cmd == "meshstats" && argc - a > 2) {  // meshstats <max files>: vertex formats in use; each mesh rebuilt and compared
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::map<std::string, int> use;
        int n = 0, max = std::atoi(argv[a + 2]), same = 0, bad = 0, msh_same = 0;
        for (int fi : g.read_order()) {
            const FileRef &f = g.files()[fi];
            if (n >= max || f.path.size() < 6 || f.path.compare(f.path.size() - 6, 6, ".trmsh")) continue;
            MeshFile m;
            if (!read_mesh(g, f.path, m, err)) { if (bad++ < 5) std::printf("  %s\n", err.c_str()); continue; }
            n++;
            for (const Shape &s : m.shapes)
                for (const VAttr &va : s.attrs) use["kind " + std::to_string(va.kind) + " layer " + std::to_string(va.layer) + " format " + std::to_string(va.format)]++;
            Bytes msh, mbf;  // (rebuilt unchanged: the same decoded data back?)
            if (!write_mesh(m, msh, mbf, err)) { std::printf("  write %s: %s\n", f.path.c_str(), err.c_str()); continue; }
            Game *gp = &g;
            (void)gp;
            fb::Table r = fb::Table::root(fb::Buf{mbf.data(), mbf.size()});
            fb::Table o = fb::Table::root(fb::Buf{m.mbf.data(), m.mbf.size()});
            bool eq = r.vec(1).count == o.vec(1).count;
            msh_same += msh == m.msh;
            for (uint32_t k = 0; eq && k < r.vec(1).count; k++)
                for (int part = 0; part < 2 && eq; part++) {
                    fb::Vec rv = r.vec(1).table(k).vec(part), ov = o.vec(1).table(k).vec(part);
                    for (uint32_t q = 0; eq && q < ov.count; q++) {
                        fb::Vec rb = rv.table(q).vec(0), ob = ov.table(q).vec(0);
                        eq = rb.count == ob.count && !std::memcmp(rb.bytes(), ob.bytes(), ob.count);
                    }
                }
            same += eq;
            if (!eq && n - same < 4) std::printf("  rebuilt differs: %s\n", f.path.c_str());
        }
        for (auto &[k, c] : use) std::printf("%6d  %s\n", c, k.c_str());
        std::printf("%d meshes, %d buffers rebuilt identically, %d .trmsh unchanged (bounds recomputed), %d unreadable\n", n, same, msh_same, bad);
    } else if (cmd == "mtrstats") {  // mtrstats: the most materials a .trmtr has, the most parts a mesh shape has (engine limits research)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::vector<std::pair<uint32_t, std::string>> mt, pt, st;
        for (int fi : g.read_order()) {
            const FileRef &f = g.files()[fi];
            bool tr = f.path.size() > 6 && !f.path.compare(f.path.size() - 6, 6, ".trmtr"), ms = f.path.size() > 6 && !f.path.compare(f.path.size() - 6, 6, ".trmsh");
            if (!tr && !ms) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            fb::Table r = fb::Table::root({b.data(), b.size()});
            if (!r.ok) continue;
            if (tr) mt.emplace_back(r.vec(1).count, f.path);
            else {
                uint32_t mp = 0, tot = 0;
                fb::Vec sh = r.vec(1);
                for (uint32_t s = 0; s < sh.count && sh.fits(4); s++) mp = std::max(mp, sh.table(s).vec(4).count), tot += sh.table(s).vec(4).count;
                pt.emplace_back(mp, f.path), st.emplace_back(tot, f.path);
            }
        }
        for (auto *v : {&mt, &pt, &st}) {
            std::sort(v->rbegin(), v->rend());
            std::printf("%s (%zu files):\n", v == &mt ? "materials per .trmtr" : v == &pt ? "parts per shape" : "parts per .trmsh", v->size());
            for (size_t i = 0; i < v->size() && i < 6; i++) std::printf("  %5u  %s\n", (*v)[i].first, (*v)[i].second.c_str());
        }
    } else if (cmd == "export" && argc - a > 3) {  // export <model.trmdl> <out.glb | out.gltf>: for Blender and the like
        if (!export_gltf(g, argv[a + 2], argv[a + 3], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s written\n", argv[a + 3]);
    } else if (cmd == "import" && argc - a > 3) {  // --mod <dir> import <model.trmdl> <in.glb|gltf|obj> [scale] [keep] [addbones | custom] [textures] [under=<bone>]: geometry replaced
        // (addbones: the file's joints the skeleton lacks become new bones; custom: its whole skeleton, new bones -
        // formats/importer.h ImportOptions::bones; textures: its PNG base colours into the materials' colour maps)
        ImportScene sc;
        if (!load_import(argv[a + 3], sc, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const std::string &w : sc.warnings) std::printf("  warning: %s\n", w.c_str());
        ImportOptions opt;
        for (int i = a + 4; i < argc; i++) {
            std::string o = argv[i];
            if (o == "keep") opt.keep_unmatched = true;
            else if (o == "addbones") opt.bones = 1;
            else if (o == "custom") opt.bones = 2;
            else if (o == "textures") opt.textures = true;
            else if (o.rfind("under=", 0) == 0) opt.attach = o.substr(6);
            else if (o == "sharedbody") opt.shared_body = true;
            else if (o.rfind("skeleton=", 0) == 0) opt.skeleton = o.substr(9);
            else if (o.rfind("motions=", 0) == 0) opt.motions = o.substr(8);
            else if (std::atof(o.c_str()) > 0) opt.scale = (float)std::atof(o.c_str());
            else { std::fprintf(stderr, "import: what is \"%s\"? (scale, keep, addbones, custom, textures)\n", o.c_str()); return 2; }
        }
        ImportResult r;
        if (!import_model(g, argv[a + 2], sc, opt, r, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const std::string &n : r.notes) std::printf("%s\n", n.c_str());
        for (auto &[path, data] : r.files) {
            g.names().add(path);
            g.refresh_names();
            bool is_new = g.find(fnv1a64(path)) < 0;
            if (!g.put_mod_file(argv[a + 2], path, data, err)) { std::fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str()); return 1; }
            std::printf("  %s (%zu bytes%s)\n", path.c_str(), data.size(), is_new ? ", new" : "");
        }
        std::vector<std::string> fn;
        bool fok = finish_import(g, argv[a + 2], r, fn, err);
        for (const std::string &n : fn) std::printf("  %s\n", n.c_str());
        if (!fok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    } else if (cmd == "sceneareaadd" && argc - a > 3) {  // --mod <dir> sceneareaadd <new area> <copy of> [areaInfo field=value...]: a map (Z-A
        // scene area) registered in world/ik_data/field/area/field_scene_area/field_scene_area_array.bin - a copy of another's row, its
        // name and scene path set (scenePath world/ik_scene/field/area/<name>_/<name>.trscn), then any other areaInfo strings / values
        std::string path = "world/ik_data/field/area/field_scene_area/field_scene_area_array.bin";
        g.names().add(path), g.refresh_names();
        int fi = g.find(fnv1a64(path)), si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        fb::Schema sc;
        Bytes d, sb;
        if (fi < 0 || si < 0 || !g.read(g.files()[fi], d, err) || !g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)) { std::fprintf(stderr, "no table: %s\n", err.c_str()); return 1; }
        fb::Doc doc;
        if (!doc.read(sc, d.data(), d.size(), err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        fb::DVal *vals = doc.at("values");
        std::string nm = argv[a + 2], from = argv[a + 3];
        int src = -1;
        for (size_t i = 0; vals && i < vals->items.size(); i++) {
            std::string n = doc.get_string("values/" + std::to_string(i) + "/areaInfo/areaName");
            if (n == nm) { doc.remove("values", i); vals = doc.at("values"); i--; continue; }  // (made again)
            if (n == from) src = (int)i;
        }
        if (src < 0) { std::fprintf(stderr, "no area %s to copy\n", from.c_str()); return 1; }
        doc.duplicate("values", (size_t)src);
        // (the copy last: moved there so the game's own rows keep their places)
        vals = doc.at("values");
        fb::DVal cp = vals->items[(size_t)src + 1];
        vals->items.erase(vals->items.begin() + src + 1);
        vals->items.push_back(cp);
        doc.reshaped = true;
        std::string at = "values/" + std::to_string(vals->items.size() - 1) + "/areaInfo/";
        bool ok = doc.set_string(at + "areaName", nm) && doc.set_string(at + "scenePath", "world/ik_scene/field/area/" + nm + "_/" + nm + ".trscn");
        for (int i = a + 4; i < argc && ok; i++) {
            std::string kv = argv[i];
            size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
            const fb::DVal *cur = doc.at(at + k);
            ok = cur && cur->kind == fb::DVal::String ? doc.set_string(at + k, v) : doc.set_scalar(at + k, v);
            if (!ok) std::fprintf(stderr, "%s: not set\n", k.c_str());
        }
        if (!ok) { std::fprintf(stderr, "not made\n"); return 1; }
        Bytes out = doc.write();
        if (!g.write_mod(g.files()[fi], out, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        std::printf("%s: a copy of %s's row (%zu rows, %zu -> %zu bytes)\n", nm.c_str(), from.c_str(), vals->items.size(), d.size(), out.size());
    } else if (cmd == "interiorarea" && argc - a > 3) {  // --mod <dir> interiorarea <map> [copy=<map>] key=value...: a map's music,
        // ambience, weather, light / time of day, place name, outdoor or room... (formats/interior.h za_area_settings); interiorarea - list
        // <music|ambience|time|light|weather|field>: the values the game's own maps use
        std::string map = argv[a + 2], copy;
        if (map == "-" && !std::strcmp(argv[a + 3], "list") && argc - a > 4) {
            for (const std::string &l : za_area_values(g, argv[a + 4], err)) std::printf("%s\n", l.c_str());
            if (!err.empty()) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            return 0;
        }
        std::vector<std::pair<std::string, std::string>> kv;
        for (int i = a + 3; i < argc; i++) {
            std::string o = argv[i];
            size_t eq = o.find('=');
            if (eq == std::string::npos) { std::fprintf(stderr, "%s: key=value\n", o.c_str()); return 2; }
            if (o.substr(0, eq) == "copy") copy = o.substr(eq + 1);
            else kv.push_back({o.substr(0, eq), o.substr(eq + 1)});
        }
        std::string log;
        bool ok = za_area_settings(g, map, copy, kv, log, err);
        std::printf("%s", log.c_str());
        if (!ok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    } else if (cmd == "room" && argc - a > 2) {  // --mod <dir> room <room.json>: a whole new room (formats/interior.h za_room_build;
        // docs/interiors.md "Room files")
        Bytes jb;
        Json js;
        std::string jp = argv[a + 2], log;
        if (!read_file(jp, jb) || !Json::parse(std::string(jb.begin(), jb.end()), js, err)) { std::fprintf(stderr, "%s: %s\n", jp.c_str(), err.c_str()); return 1; }
        size_t sl = jp.rfind('/');
        bool ok = za_room_build(g, js, sl == std::string::npos ? "." : jp.substr(0, sl), log, err);
        std::printf("%s", log.c_str());
        if (!ok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    } else if (cmd == "interior" && argc - a > 11) {  // --mod <dir> interior <map> <model.trmdl> <boxes.json> x y z yaw <to map> <to door> <door name> [full]:
        // a new interior's scenes (formats/interior.h): the model, collision boxes ([{"min":[x,y,z],"max":[x,y,z]}] in the map's frame),
        // its way out standing at x y z facing yaw (where the player arrives); register the map with sceneareaadd
        InteriorSpec sp;
        sp.map = argv[a + 2], sp.model = argv[a + 3];
        Bytes jb;
        Json js;
        if (!read_file(argv[a + 4], jb) || !Json::parse(std::string(jb.begin(), jb.end()), js, err)) { std::fprintf(stderr, "boxes: %s\n", err.c_str()); return 1; }
        for (size_t i = 0; i < js.size(); i++) {
            const Json &b = js[i];
            sp.boxes.push_back({(float)b["min"][0].number(), (float)b["min"][1].number(), (float)b["min"][2].number(),
                                (float)b["max"][0].number(), (float)b["max"][1].number(), (float)b["max"][2].number()});
        }
        for (int k = 0; k < 3; k++) sp.exit.pos[k] = (float)std::atof(argv[a + 5 + k]);
        sp.exit.yaw = (float)std::atof(argv[a + 8]);
        sp.exit.to_map = argv[a + 9], sp.exit.to_door = argv[a + 10], sp.exit.name = argv[a + 11];
        for (int k = a + 12; k < argc; k++) {
            std::string o = argv[k];
            if (o == "half") sp.half_extents = true;
            else if (o.rfind("model=", 0) == 0) sp.extra_models.push_back(o.substr(6));
            else if (o.rfind("mesh=", 0) == 0) sp.mesh_col = o.substr(5);
            else if (o.rfind("navmesh=", 0) == 0) {  // (a navmesh file made already - navbuild ... local=<file>)
                if (!read_file(o.substr(8), sp.navmesh_file)) { std::fprintf(stderr, "can't read %s\n", o.c_str() + 8); return 1; }
                sp.navmesh = true;
            }
        }
        std::vector<std::pair<std::string, Bytes>> files;
        std::string log;
        if (!za_interior_scenes(g, sp, files, log, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s", log.c_str());
        for (auto &[path, data] : files) {
            if (!g.put_mod_file(path, path, data, err)) { std::fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str()); return 1; }
            std::printf("  %s (%zu bytes)\n", path.c_str(), data.size());
        }
    } else if (cmd == "itemadd" && argc - a > 3) {  // --mod <dir> itemadd <tag> <item>@x,y,z[,yaw]... [scene=<.trscn>]: item balls lying
        // anywhere (Z-A: the open world too; formats/interior.h za_add_items) - by default in Lumiose's map change gimmick scene,
        // always loaded with the city. The same tag again makes that set again.
        if (g.kind() != GameKind::ZA) { std::fprintf(stderr, "itemadd: Z-A (Arceus: plaitem)\n"); return 1; }
        std::string scene = "world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn";
        std::vector<InteriorItem> items;
        for (int k = a + 3; k < argc; k++) {
            std::string o = argv[k];
            if (o.rfind("scene=", 0) == 0) { scene = o.substr(6); continue; }
            InteriorItem it;
            if (std::sscanf(o.c_str(), "%d@%f,%f,%f,%f", &it.item, &it.pos[0], &it.pos[1], &it.pos[2], &it.yaw) < 4) {
                std::fprintf(stderr, "what is %s? (<item>@x,y,z[,yaw])\n", o.c_str());
                return 1;
            }
            items.push_back(it);
        }
        Bytes out;
        std::string log;
        g.names().add(scene), g.refresh_names();
        if (!za_add_items(g, scene, argv[a + 2], items, out, log, err) || !g.put_mod_file(scene, scene, out, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        std::printf("%s  %s (%zu bytes)\n", log.c_str(), scene.c_str(), out.size());
    } else if (cmd == "interiordoor" && argc - a > 10) {  // --mod <dir> interiordoor <door scene> <copy of> <name> x y z yaw <to map> <to door> [open close]:
        // a map change door added to a map's door scene (Lumiose: t1's t1_map_change_gimmick)
        InteriorDoor d;
        d.name = argv[a + 4];
        for (int k = 0; k < 3; k++) d.pos[k] = (float)std::atof(argv[a + 5 + k]);
        d.yaw = (float)std::atof(argv[a + 8]);
        d.to_map = argv[a + 9], d.to_door = argv[a + 10];
        if (argc - a > 12) d.open_cmd = argv[a + 11], d.close_cmd = argv[a + 12];
        Bytes out;
        std::string log;
        g.names().add(argv[a + 2]), g.refresh_names();
        if (!za_add_door(g, argv[a + 2], argv[a + 3], d, out, log, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (!g.put_mod_file(argv[a + 2], argv[a + 2], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s  %s (%zu bytes)\n", log.c_str(), argv[a + 2], out.size());
        if (!mod.empty()) {  // (the mod's maps.ini: where to stand outside this map's door - the runtime's way out of a save made inside
            // the map when the mod is gone)
            std::string at = za_door_map(argv[a + 2]), mi = mod + "/../maps.ini";
            if (!at.empty() && maps_ini_set(mi, d, at, err)) std::printf("  %s: %s\n", mi.c_str(), d.to_map.c_str());
            else if (!at.empty()) std::fprintf(stderr, "%s: %s\n", mi.c_str(), err.c_str());
        }
    } else if (cmd == "colscan") {  // colscan [path part] [max files]: the collision components of every scene / template (research)
        g.names().load_list(names_default());
        g.refresh_names();
        std::string part = argc - a > 2 ? argv[a + 2] : "world/";
        size_t maxf = argc - a > 3 ? (size_t)std::atol(argv[a + 3]) : 100000, nf = 0;
        std::map<std::string, std::pair<int, std::string>> kinds;
        for (int fi : g.read_order()) {
            const FileRef &f = g.files()[fi];
            if (f.path.find(part) == std::string::npos || (f.path.find(".trscn") == std::string::npos && f.path.find(".trsot") == std::string::npos)) continue;
            if (nf++ >= maxf) break;
            Bytes b;
            Scene sc;
            std::string e2;
            if (!g.read(f, b, e2) || !sc.parse(b, e2)) continue;
            std::function<void(const std::vector<SceneEntry> &)> walk = [&](const std::vector<SceneEntry> &v) {
                for (const SceneEntry &e : v) {
                    if (e.type == "trinity_CollisionComponent" && e.size) {
                        fb::Table r = fb::Table::root(fb::Buf{b.data() + e.data, e.size});
                        fb::Table c = r.table(1);
                        char k[200];
                        std::snprintf(k, sizeof k, "shape %u trig %u layer %u name %s", (unsigned)c.scalar<uint8_t>(0), (unsigned)c.scalar<uint8_t>(3),
                                      c.scalar<uint32_t>(6), std::string(c.string(9)).c_str());
                        auto &x = kinds[k];
                        if (!x.first++) x.second = f.path;
                    }
                    walk(e.kids);
                }
            };
            walk(sc.entries);
        }
        for (auto &[k, v] : kinds) std::printf("%6d  %s   (%s)\n", v.first, k.c_str(), v.second.c_str());
        std::printf("%zu files\n", nf);
    } else if (cmd == "interiormodel" && argc - a > 4) {  // --mod <dir> interiormodel <base.trmdl> <in.glb> <tag> [bake.json]: a model of
        // the interior's own beside a static field model (formats/interior.h): glTF materials named as the base's go to their parts
        InteriorModel im;
        BakeSettings bs;
        bool bk = false;
        if (argc - a > 5) {  // ([bake.json]: the light baked - formats/lightbake.h)
            Bytes jb;
            Json js;
            if (!read_file(argv[a + 5], jb) || !Json::parse(std::string(jb.begin(), jb.end()), js, err) || !bake_settings_from_json(js.has("bake") ? js["bake"] : js, bs, err)) {
                std::fprintf(stderr, "%s: %s\n", argv[a + 5], err.c_str());
                return 1;
            }
            bk = true;
        }
        if (!za_interior_model(g, argv[a + 2], argv[a + 3], argv[a + 4], im, err, bk ? &bs : nullptr)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s", im.log.c_str());
        for (auto &[path, data] : im.files) {
            if (!g.put_mod_file(argv[a + 2], path, data, err)) { std::fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str()); return 1; }
            std::printf("  %s (%zu bytes)\n", path.c_str(), data.size());
        }
        std::printf("model %s\n", im.trmdl.c_str());
        for (const std::string &m : im.more_trmdl) std::printf("  and %s (place it with the model: interior ... model=%s)\n", m.c_str(), m.c_str());
    } else if (cmd == "texstats" && argc - a > 2) {  // texstats <max files>: texture formats in use, and how many decode
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        std::map<std::string, int> use;
        int n = 0, max = std::atoi(argv[a + 2]), dec = 0, fail = 0;
        for (int fi : g.read_order()) {
            const FileRef &f = g.files()[fi];
            if (n >= max || f.path.size() < 5 || f.path.compare(f.path.size() - 5, 5, ".bntx")) continue;
            Bytes b;
            Bntx t;
            if (!g.read(f, b, err) || !t.parse(b, err)) { if (fail++ < 5) std::printf("  %s: %s\n", f.path.c_str(), err.c_str()); continue; }
            n++;
            for (size_t k = 0; k < t.tex.size(); k++) {
                const TexInfo &ti = t.tex[k];
                TexFormat tf = tex_format(ti.format);
                char key[96];
                std::snprintf(key, sizeof key, "%04x %s%s tile %u%s%s", ti.format, tf.name, tf.srgb ? " srgb" : "", ti.tile, ti.layers > 1 ? " layers" : "", ti.depth > 1 ? " 3d" : "");
                use[key]++;
                std::vector<uint8_t> px;
                uint32_t w, h;
                if (t.rgba((int)k, 0, px, w, h, err)) dec++;
                else if (fail++ < 12) std::printf("  %s: %s\n", f.path.c_str(), err.c_str());
            }
        }
        for (auto &[k, c] : use) std::printf("%6d  %s\n", c, k.c_str());
        std::printf("%d files, %d textures decoded, %d failures\n", n, dec, fail);
    } else if (cmd == "texexport" && argc - a > 2) {
        // texexport <out dir> [max textures] [name part]: every texture of the game for a texture pack (formats/texpack.h:
        // <out>/textures/<key>.png + manifest.tsv); then tools/texpack_upscale.py <out> <pack> makes the pack
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        TexExportStats st;
        if (!texpack_export(g, argv[a + 2], argc - a > 3 ? std::atol(argv[a + 3]) : 0, argc - a > 4 ? argv[a + 4] : "", st,
                            [](long n) { std::printf("  %ld textures...\n", n), std::fflush(stdout); }, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        std::printf("%ld texture files: %ld textures exported, %ld already exported (same content), %ld skipped, %ld unreadable\n",
                    st.files, st.exported, st.dupes, st.skipped, st.failed);
        for (auto &[k, n] : st.kinds) std::printf("  %s: %ld\n", k.c_str(), n);
    } else if (cmd == "tex" && argc - a > 3) {  // tex <file.bntx> <out.png>: a texture as PNG
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b;
        Bntx t;
        std::vector<uint8_t> px;
        uint32_t w, h;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !t.parse(b, err) || !t.rgba(0, 0, px, w, h, err)) { std::fprintf(stderr, "%s\n", fi < 0 ? "no such file" : err.c_str()); return 1; }
        if (!png_write(argv[a + 3], px.data(), w, h)) { std::fprintf(stderr, "can't write %s\n", argv[a + 3]); return 1; }
        if (const char *raw = std::getenv("LS_RAW")) {  // (the unswizzled top mip, for checking decoders)
            Bytes lin;
            uint32_t lw, lh;
            if (t.mip_linear(0, 0, 0, lin, lw, lh, err)) write_file(raw, lin.data(), lin.size());
        }
        std::printf("%s: %ux%u %s%s, %u mips, %u layers -> %s\n", t.tex[0].name.c_str(), w, h, tex_format(t.tex[0].format).name, tex_format(t.tex[0].format).srgb ? " sRGB" : "", t.tex[0].mips, t.tex[0].layers, argv[a + 3]);
        for (size_t k = 1; k < t.tex.size(); k++) {  // (the file's other textures: beside it, "<out>.<k>.png")
            if (!t.rgba((int)k, 0, px, w, h, err)) continue;
            std::string o = std::string(argv[a + 3]) + "." + std::to_string(k) + ".png";
            png_write(o.c_str(), px.data(), w, h);
            std::printf("%s: %ux%u %s -> %s\n", t.tex[k].name.c_str(), w, h, tex_format(t.tex[k].format).name, o.c_str());
        }
    } else if (cmd == "lightbake" && argc - a > 4) {  // lightbake <model.glb> <bake.json | room.json> <out dir>: a light bake on its own (formats/lightbake.h) -
        // the light map as pictures (<out>/lightmap0.png, lightmap1.png: x / (1 + x)), the game's file (<out>/lightmap.bntx), the bake's previews
        ImportScene sc;
        Bytes jb;
        Json js;
        if (!load_import(argv[a + 2], sc, err) || !read_file(argv[a + 3], jb) || !Json::parse(std::string(jb.begin(), jb.end()), js, err)) {
            std::fprintf(stderr, "%s\n", err.empty() ? "can't read the settings" : err.c_str());
            return 1;
        }
        BakeSettings bs;
        if (!bake_settings_from_json(js.has("bake") ? js["bake"] : js, bs, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        BakeOutput bo;
        std::string last;
        auto t0 = std::chrono::steady_clock::now();
        bool ok = light_bake(sc, [](const std::string &) { return true; }, {}, bs, bo, err, [&](const std::string &st, float f) {
            if (st != last || f >= 1) {
                auto t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                std::printf("  [%6.1f s] %s\n", t, st.c_str()), std::fflush(stdout), last = st;
            }
        });
        if (!ok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s", bo.log.c_str());
        std::string od = argv[a + 4];
        std::filesystem::create_directories(od);
        for (int L = 0; L < 2; L++) {
            const std::vector<float> &src = L ? bo.l1 : bo.l0;
            std::vector<uint8_t> px((size_t)bo.w * bo.h * 4, 255);
            float k = L ? 1 / std::max(1e-6f, bs.layer1) : 1;
            for (size_t i = 0; i < (size_t)bo.w * bo.h; i++)
                for (int c = 0; c < 3; c++) {
                    float v = src[i * 3 + c] * k;
                    px[i * 4 + c] = (uint8_t)std::lround(std::pow(v / (1 + v), 1 / 2.2f) * 255);
                }
            png_write(od + "/lightmap" + std::to_string(L) + ".png", px.data(), bo.w, bo.h);
        }
        for (auto &[n, img] : bo.previews) {
            for (const BakeSettings::Camera &c : bs.previews)
                if (c.name == n) png_write(od + "/" + n + ".png", img.data(), (uint32_t)c.w, (uint32_t)c.h);
        }
        Bytes lmf;
        if (!za_lightmap_file(g, bo, lmf, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        write_file(od + "/lightmap.bntx", lmf.data(), lmf.size());
        Bntx back;  // (read back: the encoded map against the baked one)
        std::vector<float> px;
        uint32_t w, h;
        double e2 = 0, ref = 0;
        if (back.parse(lmf, err) && back.rgb_float(0, 0, 0, px, w, h, err))
            for (size_t i = 0; i < px.size(); i++) e2 += (px[i] - bo.l0[i]) * (px[i] - bo.l0[i]), ref += bo.l0[i] * bo.l0[i];
        auto t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s/lightmap.bntx: %zu bytes, BC6H error %.2f%%; %.1f s in all\n", od.c_str(), lmf.size(), 100 * std::sqrt(e2 / std::max(ref, 1e-30)), t);
    } else if (cmd == "lightset" && argc - a > 3) {  // lightset <in.trlgt> <out.trlgt> Group/Param=v[,v,v,v]...: values of a light file put
        // (constant all day: their time of day keys dropped; a missing group or value added) - formats/interior.h za_light_put
        Bytes lb;
        if (!read_file(argv[a + 2], lb)) { std::fprintf(stderr, "can't read %s\n", argv[a + 2]); return 1; }
        std::vector<LightPut> puts;
        std::vector<LightPoint> points;
        for (int i = a + 4; i < argc; i++) {
            std::string kv = argv[i];
            size_t sl = kv.find('/'), eq = kv.find('=');
            if (sl == std::string::npos || eq == std::string::npos || eq < sl) { std::fprintf(stderr, "%s: Group/Param=value\n", argv[i]); return 1; }
            LightPut p;
            p.group = kv.substr(0, sl), p.param = kv.substr(sl + 1, eq - sl - 1);
            if (p.group == "point") {  // (point/<name>=x,y,z,r,g,b,intensity,range: a real-time point light added)
                LightPoint lp;
                lp.name = p.param;
                float f[8] = {0, 0, 0, 1, 1, 1, 8, 7};
                std::sscanf(kv.c_str() + eq + 1, "%f,%f,%f,%f,%f,%f,%f,%f", &f[0], &f[1], &f[2], &f[3], &f[4], &f[5], &f[6], &f[7]);
                for (int k = 0; k < 3; k++) lp.pos[k] = f[k], lp.color[k] = f[3 + k];
                lp.intensity = f[6], lp.range = f[7];
                points.push_back(lp);
                continue;
            }
            std::string v = kv.substr(eq + 1);
            for (size_t at = 0; at <= v.size();) {
                size_t c = v.find(',', at);
                p.v.push_back(std::strtof(v.substr(at, c == std::string::npos ? std::string::npos : c - at).c_str(), nullptr));
                if (c == std::string::npos) break;
                at = c + 1;
            }
            puts.push_back(p);
        }
        if (!za_light_put(lb, puts, err) || !za_light_points(lb, points, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        write_file(argv[a + 3], lb.data(), lb.size());
        std::printf("%s: %zu values put, %zu point lights\n", argv[a + 3], puts.size(), points.size());
    } else if (cmd == "lightmapinfo" && argc - a > 2) {  // lightmapinfo <file.bntx> [out prefix]: a (BC6H array) light map - each layer's
        // range and mean, written as PNGs (<prefix>_<layer>.png, x / (1 + x)) and as floats (<prefix>_<layer>.pfm); BC6H re-encoded, the error
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b;
        Bntx t;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !t.parse(b, err)) { std::fprintf(stderr, "%s\n", fi < 0 ? "no such file" : err.c_str()); return 1; }
        for (size_t k = 0; k < t.tex.size(); k++) {
            const TexInfo &ti = t.tex[k];
            std::printf("%s: %ux%u %s (0x%04x) tile %u, %u mips, %u layers, depth %u, image %u bytes\n", ti.name.c_str(), ti.width, ti.height,
                        tex_format(ti.format).name, ti.format, ti.tile, ti.mips, ti.layers, ti.depth, ti.image_size);
            for (uint32_t L = 0; L < ti.layers; L++) {
                std::vector<float> px;
                uint32_t w, h;
                if (!t.rgb_float((int)k, 0, (int)L, px, w, h, err)) { std::printf("  layer %u: %s\n", L, err.c_str()); continue; }
                float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
                double sum[3] = {0, 0, 0};
                size_t zero = 0;
                for (size_t i = 0; i < (size_t)w * h; i++) {
                    for (int c = 0; c < 3; c++) mn[c] = std::min(mn[c], px[i * 3 + c]), mx[c] = std::max(mx[c], px[i * 3 + c]), sum[c] += px[i * 3 + c];
                    zero += px[i * 3] == 0 && px[i * 3 + 1] == 0 && px[i * 3 + 2] == 0;
                }
                double n = (double)w * h;
                std::printf("  layer %u: min %.4g %.4g %.4g  max %.4g %.4g %.4g  mean %.4g %.4g %.4g  black %.1f%%\n", L, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2],
                            sum[0] / n, sum[1] / n, sum[2] / n, 100.0 * zero / n);
                if (tex_format(ti.format).kind == TexFormat::BC6H) {  // (our encoder on the decoded pixels: its error)
                    Bytes lin;
                    t.mip_linear((int)k, 0, (int)L, lin, w, h, err);
                    double e2 = 0, ref = 0;
                    for (size_t bk = 0; bk < lin.size() / 16; bk++) {
                        float in[48], back[48];
                        uint8_t enc[16];
                        bc6h_decode_block(lin.data() + bk * 16, in);
                        bc6h_encode_block(in, enc);
                        bc6h_decode_block(enc, back);
                        for (int q = 0; q < 48; q++) e2 += (back[q] - in[q]) * (back[q] - in[q]), ref += in[q] * in[q];
                    }
                    std::printf("           our BC6H re-encode: rms error %.3g%% of the signal\n", 100.0 * std::sqrt(e2 / std::max(ref, 1e-30)));
                }
                if (argc - a > 3) {
                    std::string pre = std::string(argv[a + 3]) + "_" + std::to_string(L);
                    std::vector<uint8_t> rgba((size_t)w * h * 4, 255);
                    for (size_t i = 0; i < (size_t)w * h; i++)
                        for (int c = 0; c < 3; c++) {
                            float v = std::max(0.0f, px[i * 3 + c]);
                            rgba[i * 4 + c] = (uint8_t)std::lround(std::pow(v / (1 + v), 1 / 2.2f) * 255);
                        }
                    png_write(pre + ".png", rgba.data(), w, h);
                    std::string hdr = "PF\n" + std::to_string(w) + " " + std::to_string(h) + "\n-1.0\n";
                    Bytes pf(hdr.begin(), hdr.end());
                    for (uint32_t y = h; y-- > 0;) {
                        const uint8_t *r = (const uint8_t *)&px[(size_t)y * w * 3];
                        pf.insert(pf.end(), r, r + w * 12);
                    }
                    write_file(pre + ".pfm", pf.data(), pf.size());
                }
            }
        }
    } else if (cmd == "texput" && argc - a > 3) {  // --mod <dir> texput <file.bntx> <in.png>: a custom texture in its place
        int fi = g.find(fnv1a64(argv[a + 2]));
        Bytes b, png, out;
        Bntx t;
        std::vector<uint8_t> px;
        uint32_t w, h;
        if (fi < 0 || !g.read(g.files()[fi], b, err) || !t.parse(b, err)) { std::fprintf(stderr, "%s\n", fi < 0 ? "no such file" : err.c_str()); return 1; }
        if (!read_file(argv[a + 3], png) || !png_read(png, px, w, h, err) || !t.replaced(0, px.data(), w, h, out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Bntx back;  // (read back)
        std::vector<uint8_t> px2;
        uint32_t w2, h2;
        if (!back.parse(out, err) || !back.rgba(0, 0, px2, w2, h2, err) || px2 != px) { std::fprintf(stderr, "rebuilt texture doesn't read back: %s\n", err.c_str()); return 1; }
        g.names().add(argv[a + 2]);
        g.refresh_names();
        if (!g.write_mod(g.files()[fi], out, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s: %ux%u RGBA, %u mips, %zu bytes into the mod\n", argv[a + 2], w, h, back.tex[0].mips, out.size());
    } else if (cmd == "sniff" && argc - a > 2) {  // sniff <container path part>: each entry's kind (textures by their own names)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        for (int fi : g.read_order()) {
            const FileRef &f = g.files()[fi];
            if (g.display_name(f).find(argv[a + 2]) == std::string::npos) continue;
            Bytes b;
            if (!g.read(f, b, err)) { std::printf("%s  unreadable\n", g.display_name(f).c_str()); continue; }
            std::string what;
            Bntx t;
            std::string e2;
            if (b.size() > 4 && !std::memcmp(b.data(), "BNTX", 4) && t.parse(b, e2) && !t.tex.empty())
                what = "texture " + t.tex[0].name + " " + std::to_string(t.tex[0].width) + "x" + std::to_string(t.tex[0].height) + " " + tex_format(t.tex[0].format).name;
            else {
                std::function<void(const fb::Node &, int)> walk = [&](const fb::Node &n, int d) {
                    if (what.size() > 160) return;
                    if (n.value.find('"') != std::string::npos) what += n.value.substr(0, 60) + " ";
                    for (const fb::Node &k : n.kids) walk(k, d + 1);
                };
                walk(fb::inspect(b.data(), b.size(), 5, 24), 0);
            }
            std::printf("%s  %zu  %s\n", g.display_name(f).c_str(), b.size(), what.c_str());
        }
    } else if (cmd == "docstats" && argc - a > 2) {  // docstats <max>: every table with a schema rewritten, and compared
        g.names().load_list(names_default());
        g.refresh_names();
        int n = 0, same = 0, bad = 0, max = std::atoi(argv[a + 2]);
        std::function<void(const fb::Value &, std::string &)> flat = [&](const fb::Value &v, std::string &o) {
            o += v.name + "=" + v.text + ";";
            for (const fb::Value &k : v.kids) flat(k, o);
        };
        for (const FileRef &f : g.files()) {
            if (n >= max || f.path.size() < 5 || f.path.compare(f.path.size() - 4, 4, ".bin")) continue;
            int si = g.find(fnv1a64(f.path.substr(0, f.path.size() - 4) + ".bfbs"));
            if (si < 0) continue;
            Bytes b, sb;
            fb::Schema sc;
            if (!g.read(f, b, err) || !g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)) continue;
            n++;
            fb::Doc d;
            if (!d.read(sc, b.data(), b.size(), err)) { if (bad++ < 8) std::printf("  read %s: %s\n", f.path.c_str(), err.c_str()); continue; }
            Bytes w = d.write();
            std::string x, y;
            flat(fb::decode(sc, b.data(), b.size()), x);
            flat(fb::decode(sc, w.data(), w.size()), y);
            if (x == y) same++;
            else if (bad++ < 8) std::printf("  differs: %s (%zu -> %zu bytes)\n", f.path.c_str(), b.size(), w.size());
        }
        std::printf("%d tables, %d rewritten identically, %d not\n", n, same, bad);
    } else if (cmd == "msgstats") {  // msgstats: every message file read and written again, compared byte for byte
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        int n = 0, same = 0, tsame = 0, bad = 0;
        for (const FileRef &f : g.files()) {
            if (f.path.size() < 5 || f.path.compare(f.path.size() - 4, 4, ".dat") || f.path.find("message/") == std::string::npos) continue;
            if (f.path.find("/grammar/") != std::string::npos || f.path.find("/sort_string/") != std::string::npos)
                continue;  // (Arceus's grammar and sort tables: other formats)
            int ti = g.find(fnv1a64(f.path.substr(0, f.path.size() - 4) + ".tbl"));
            Bytes d, t;
            if (!g.read(f, d, err)) continue;
            bool has_t = ti >= 0 && g.read(g.files()[ti], t, err);
            MsgFile m;
            if (!m.parse(d, has_t ? &t : nullptr, err)) { if (bad++ < 5) std::printf("  %s: %s\n", f.path.c_str(), err.c_str()); continue; }
            n++;
            same += m.write_dat() == d;
            if (has_t) tsame += m.write_tbl() == t;
            else tsame++;
            if (m.write_dat() != d && bad++ < 5) std::printf("  differs: %s\n", f.path.c_str());
        }
        std::printf("%d message files: %d .dat and %d .tbl written back identically, %d problems\n", n, same, tsame, bad);
    } else if (cmd == "msgset" && argc - a > 4) {  // --mod <dir> msgset <file.dat> <line> <text>: a line changed, into the mod
        g.names().add(argv[a + 2]);
        g.refresh_names();
        MsgFile *m = messages().get(g, argv[a + 2]);
        if (!m) { std::fprintf(stderr, "no message file %s\n", argv[a + 2]); return 1; }
        if (!messages().set(argv[a + 2], (size_t)std::atoi(argv[a + 3]), argv[a + 4]) || !messages().save(g, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        std::printf("line %s of %s set into %s\n", argv[a + 3], argv[a + 2], g.mod().c_str());
    } else if (cmd == "msgadd" && argc - a > 4) {  // --mod <dir> msgadd <file.dat> <label> <text>: a new line (a new label), into the mod
        g.names().add(argv[a + 2]);
        g.refresh_names();
        uint16_t flags = 0;  // (LS_LIKE=<label>: its flags - the speaker's name box)
        if (const char *like = std::getenv("LS_LIKE")) {
            MsgFile *m = messages().get(g, argv[a + 2]);
            int i = m ? m->find(std::string(like)) : -1;
            if (i >= 0) flags = m->lines[(size_t)i].flags, std::printf("flags %04x like %s\n", flags, like);
        }
        if (!messages().add_line(g, argv[a + 2], argv[a + 3], argv[a + 4], flags) || !messages().save(g, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        std::printf("%s added to %s\n", argv[a + 3], argv[a + 2]);
    } else if (cmd == "msg" && argc - a > 2) {  // msg <file.dat>: its lines
        g.names().add(argv[a + 2]);
        g.names().add(std::string(argv[a + 2]).substr(0, std::strlen(argv[a + 2]) - 4) + ".tbl");  // (named: the mod's copy read, not the game's)
        g.refresh_names();
        std::string p = argv[a + 2];
        int fi = g.find(fnv1a64(p)), ti = g.find(fnv1a64(p.substr(0, p.size() - 4) + ".tbl"));
        Bytes d, t;
        MsgFile m;
        if (fi < 0 || !g.read(g.files()[fi], d, err)) { std::fprintf(stderr, "no such file\n"); return 1; }
        bool has_t = ti >= 0 && g.read(g.files()[ti], t, err);
        if (!m.parse(d, has_t ? &t : nullptr, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (size_t i = 0; i < m.lines.size(); i++)
            if (std::getenv("LS_FLAGS")) std::printf("%3zu %04x %4u %-44s %.50s\n", i, m.lines[i].flags, m.lines[i].length, m.lines[i].label.c_str(), m.lines[i].text.c_str());
            else if (std::getenv("LS_HASH")) std::printf("%3zu %016llx %-44s %s\n", i, (unsigned long long)m.lines[i].hash, m.lines[i].label.c_str(), m.lines[i].text.c_str());
            else std::printf("%3zu %-44s %s\n", i, m.lines[i].label.c_str(), m.lines[i].text.c_str());
    } else if (cmd == "zaevents" && argc - a > 2) {
        // (Z-A) zaevents triggers [filter] | phases | quests [filter] | event <name> | at <target>: the story's data, described
        g.names().load_list(names_default());
        g.refresh_names();
        ZaEvents &ze = za_events();
        if (!ze.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string what = argv[a + 2], f = argc - a > 3 ? argv[a + 3] : "";
        if (what == "triggers") {
            size_t n = 0;
            for (const ZaTrigger &t : ze.triggers()) {
                std::string d = ze.describe(t);
                if (!f.empty() && d.find(f) == std::string::npos && t.file.find(f) == std::string::npos) continue;
                if (n++ < 200) std::printf("[%s #%u] %s\n", t.file.c_str(), t.entry, d.c_str());
            }
            std::printf("%zu of %zu triggers, %zu events run, %zu phases, %zu quests\n", n, ze.triggers().size(), ze.events().size(), ze.phases().size(), ze.quests().size());
        } else if (what == "walkroute" && argc - a > 8) {  // (--mod <dir> zaevents walkroute <npc> <event name> <run 0|1> x y z [x y z...]: talking to it walks it through them)
            std::vector<std::array<float, 3>> pts;
            for (int i = a + 6; i + 2 < argc; i += 3) pts.push_back({(float)std::atof(argv[i]), (float)std::atof(argv[i + 1]), (float)std::atof(argv[i + 2])});
            std::string body;
            if (!za_walk_route(g, f, argv[a + 4], pts, std::atoi(argv[a + 5]) != 0, body, err) || !ze.save(g, err) || !za_lua().save(g, err)) {
                std::fprintf(stderr, "not made: %s\n", err.c_str());
                return 1;
            }
            for (const ZaTrigger *t : ze.triggers_at(f)) std::printf("[%s #%u] %s\n", t->file.c_str(), t->entry, ze.describe(*t).c_str());
            std::printf("%s:mainBody\n%s- saved\n", argv[a + 4], body.c_str());
        } else if (what == "movezone" && argc - a > 6) {  // (--mod <dir> zaevents movezone <zone> x y z: its first place moved)
            float p[3] = {(float)std::atof(argv[a + 4]), (float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6])};
            bool ok = false;
            for (size_t zi = 0; zi < ze.zones(g).size() && !ok; zi++)
                if (ze.zones(g)[zi].name == f) ok = ze.set_zone_pos(g, zi, 0, p);
            if (!ok || !ze.save(g, err)) { std::fprintf(stderr, "not moved: %s\n", ok ? err.c_str() : "no such zone (or it has no place)"); return 1; }
            std::printf("%s moved to %.2f %.2f %.2f - saved\n", f.c_str(), p[0], p[1], p[2]);
        } else if (what == "addzone" && argc - a > 7) {  // (--mod <dir> zaevents addzone <zone> <new name> x y z: a copy, placed)
            float p[3] = {(float)std::atof(argv[a + 5]), (float)std::atof(argv[a + 6]), (float)std::atof(argv[a + 7])};
            int made = -1;
            for (size_t zi = 0; zi < ze.zones(g).size() && made < 0 && err.empty(); zi++)
                if (ze.zones(g)[zi].name == f) made = ze.add_zone(g, zi, argv[a + 4], p, err);
            if (made < 0 || !ze.save(g, err)) { std::fprintf(stderr, "not added: %s\n", err.empty() ? "no such zone" : err.c_str()); return 1; }
            const ZaZone &z = ze.zones(g)[made];
            std::printf("%s (%s, %zu variant(s), places", z.name.c_str(), z.shape.c_str(), z.when.size());
            for (size_t k = 0; k < z.places.size(); k++) std::printf(" %s at %.1f %.1f %.1f", z.places[k].c_str(), z.pos[k][0], z.pos[k][1], z.pos[k][2]);
            std::printf(") - saved\n");
        } else if (what == "zonewhen") {  // (the zones' conditions by form: subject kind, operator, values)
            std::map<std::string, std::pair<int, std::string>> seen;
            for (const ZaZone &z : ze.zones(g))
                for (const ZaCond &c : z.when) {
                    std::string kind = c.name.rfind("flag_", 0) == 0 || c.name.rfind("FLAG_", 0) == 0 ? "flag" : c.name.rfind("SYS_WORK", 0) == 0 ? "work" : c.name;
                    auto &e = seen[kind + " op " + std::to_string(c.op) + " (" + std::to_string(c.params.size()) + " values)"];
                    if (!e.first++) { e.second = c.name; for (auto &p2 : c.params) e.second += " " + p2; }
                }
            for (auto &[k, v] : seen) std::printf("%5d  %-40s e.g. %s\n", v.first, k.c_str(), v.second.c_str());
        } else if (what == "zones") {
            size_t n = 0, placed = 0;
            for (const ZaZone &z : ze.zones(g)) {
                bool at = !z.pos.empty() && !std::isnan(z.pos[0][0]);
                placed += at;
                if ((!f.empty() && z.name.find(f) == std::string::npos) || n++ >= 40) continue;
                std::printf("%-40s %-12s %-24s %zu variant(s)%s", z.name.c_str(), z.map.c_str(), z.shape.c_str(), z.when.size(), at ? "" : "  (no place)\n");
                if (at) std::printf("  at %.1f %.1f %.1f  size %.1f  when %s\n", z.pos[0][0], z.pos[0][1], z.pos[0][2], z.size, ze.describe(std::vector<ZaGroup>{{z.when[0]}}).c_str());
            }
            std::printf("%zu zones, %zu placed\n", ze.zones(g).size(), placed);
        } else if (what == "phases") {
            for (const ZaPhase &p : ze.phases()) {
                std::string cs;
                for (const ZaCmd &c : p.cmds) cs += (cs.empty() ? "" : "; ") + ze.describe(c);
                std::printf("%s%6u  moves on when %s: %s\n", p.dlc ? "DLC " : "    ", p.number, ze.describe(p.groups).c_str(), cs.c_str());
            }
        } else if (what == "quests") {
            for (const ZaQuest &q : ze.quests()) {
                if (!f.empty() && q.id.find(f) == std::string::npos) continue;
                std::printf("%-12s #%-4u %-28s %s  opens when %s\n", q.id.c_str(), q.number, q.work.c_str(), q.title.c_str(), ze.describe(q.opens).c_str());
                if (f.empty()) continue;
                for (const ZaQuestStage &s : q.stages) std::printf("   %3u  %s / %s  done when %s\n", s.progress, s.outline.c_str(), s.purpose.c_str(), ze.describe(s.done).c_str());
                for (const ZaCmd &r : q.rewards) std::printf("   reward %s\n", ze.describe(r).c_str());
            }
        } else if (what == "dup" || what == "rm" || what == "set") {
            // --mod <dir> zaevents dup|rm trigger <file> <entry> | dup|rm phase <number> | dup quest <id> <new id> | rm quest <id>
            //   | set target <file> <entry> <i> <value> | set param <file> <entry> <rule> <command> <i> <value>
            std::string kind = argc - a > 3 ? argv[a + 3] : "";
            auto trig = [&](const char *file, const char *entry) -> const ZaTrigger * {
                for (const ZaTrigger &t : ze.triggers()) if (t.file == file && t.entry == (uint32_t)std::atoi(entry)) return &t;
                return nullptr;
            };
            bool ok = false;
            if (kind == "trigger" && argc - a > 5) {
                const ZaTrigger *t = trig(argv[a + 4], argv[a + 5]);
                if (!t) err = "no such trigger";
                else if (what == "dup") { int k = ze.duplicate_trigger(*t, err); ok = k >= 0; if (ok) std::printf("copy: [%s #%u] %s\n", ze.triggers()[(size_t)k].file.c_str(), ze.triggers()[(size_t)k].entry, ze.describe(ze.triggers()[(size_t)k]).c_str()); }
                else if (what == "rm") ok = ze.remove_trigger(*t, err);
            } else if (kind == "phase" && argc - a > 4) {
                size_t k = ze.phases().size();
                for (size_t i = 0; i < ze.phases().size(); i++) if (!ze.phases()[i].dlc && ze.phases()[i].number == (uint32_t)std::atoi(argv[a + 4])) k = i;
                if (k == ze.phases().size()) err = "no such phase";
                else if (what == "dup") { int n = ze.duplicate_phase(k, err); ok = n >= 0; if (ok) std::printf("copy: phase %u\n", ze.phases()[(size_t)n].number); }
                else if (what == "rm") ok = ze.remove_phase(k, err);
            } else if (kind == "quest" && argc - a > 4) {
                size_t k = ze.quests().size();
                for (size_t i = 0; i < ze.quests().size(); i++) if (ze.quests()[i].id == argv[a + 4]) k = i;
                if (k == ze.quests().size()) err = "no such quest";
                else if (what == "dup" && argc - a > 5) { int n = ze.duplicate_quest(k, argv[a + 5], err); ok = n >= 0; if (ok) std::printf("copy: %s (%zu stages)\n", ze.quests()[(size_t)n].id.c_str(), ze.quests()[(size_t)n].stages.size()); }
                else if (what == "rm") ok = ze.remove_quest(k, err);
            } else if (what == "set" && kind == "target" && argc - a > 7) {
                ZaTrigger *t = const_cast<ZaTrigger *>(trig(argv[a + 4], argv[a + 5]));
                size_t i = (size_t)std::atoi(argv[a + 6]);
                ok = t && i < t->targets.size() && ze.set_string(t->path, t->at_targets[i], t->targets[i], argv[a + 7]);
                if (ok) std::printf("%s\n", ze.describe(*t).c_str());
            } else if (what == "set" && kind == "kind" && argc - a > 6) {  // (set kind <file> <entry> <kind>)
                ZaTrigger *t = const_cast<ZaTrigger *>(trig(argv[a + 4], argv[a + 5]));
                ok = t && ze.set_u32(t->path, t->at_kind, t->kind, (uint32_t)std::atoi(argv[a + 6]));
                if (ok) std::printf("%s\n", ze.describe(*t).c_str());
            } else if (what == "set" && (kind == "condop" || kind == "condparam") && argc - a > 9) {
                // (set condop <file> <entry> <rule> <group> <cond> <op> | set condparam <file> <entry> <rule> <group> <cond> <i> <value>)
                ZaTrigger *t = const_cast<ZaTrigger *>(trig(argv[a + 4], argv[a + 5]));
                size_t r = (size_t)std::atoi(argv[a + 6]), gi = (size_t)std::atoi(argv[a + 7]), ci = (size_t)std::atoi(argv[a + 8]);
                ok = t && r < t->rules.size() && gi < t->rules[r].groups.size() && ci < t->rules[r].groups[gi].size();
                if (ok) {
                    ZaCond &c = t->rules[r].groups[gi][ci];
                    if (kind == "condop") ok = ze.set_u32(t->path, c.at_op, c.op, (uint32_t)std::atoi(argv[a + 9]));
                    else { size_t i = (size_t)std::atoi(argv[a + 9]); ok = argc - a > 10 && i < c.params.size() && ze.set_string(t->path, c.at_params[i], c.params[i], argv[a + 10]); }
                }
                if (ok) std::printf("%s\n", ze.describe(*t).c_str());
            } else if (what == "set" && kind == "cmdid" && argc - a > 8) {  // (set cmdid <file> <entry> <rule> <command> <id>: what it does)
                ZaTrigger *t = const_cast<ZaTrigger *>(trig(argv[a + 4], argv[a + 5]));
                size_t r = (size_t)std::atoi(argv[a + 6]), c = (size_t)std::atoi(argv[a + 7]);
                ok = t && r < t->rules.size() && c < t->rules[r].cmds.size() && t->rules[r].cmds[c].at_id;
                if (ok) { ZaCmd &cm = t->rules[r].cmds[c]; ok = ze.set_u32(t->path, cm.at_id, cm.id, (uint32_t)std::atoi(argv[a + 8])); }
                if (ok) std::printf("%s\n", ze.describe(*t).c_str());
            } else if (what == "set" && kind == "param" && argc - a > 9) {
                ZaTrigger *t = const_cast<ZaTrigger *>(trig(argv[a + 4], argv[a + 5]));
                size_t r = (size_t)std::atoi(argv[a + 6]), c = (size_t)std::atoi(argv[a + 7]), i = (size_t)std::atoi(argv[a + 8]);
                ok = t && r < t->rules.size() && c < t->rules[r].cmds.size() && i < t->rules[r].cmds[c].params.size();
                if (ok) { ZaCmd &cm = t->rules[r].cmds[c]; ok = ze.set_string(t->path, cm.at_params[i], cm.params[i], argv[a + 9]); }
                if (ok) std::printf("%s\n", ze.describe(*t).c_str());
            }
            if (!ok || !ze.save(g, err)) { std::fprintf(stderr, "not done: %s\n", err.c_str()); return 1; }
            std::printf("saved: %zu triggers, %zu phases, %zu quests\n", ze.triggers().size(), ze.phases().size(), ze.quests().size());
        } else if ((what == "event" || what == "at") && !f.empty()) {
            for (const ZaTrigger *t : what == "event" ? ze.triggers_running(f) : ze.triggers_at(f)) std::printf("[%s #%u] %s\n", t->file.c_str(), t->entry, ze.describe(*t).c_str());
        }
    } else if (cmd == "storydiff" && argc - a > 4) {  // storydiff <scene.trscn> <phase a> <phase b> [night]: (Z-A) the NPCs shown at b, not at a
        g.names().load_list(names_default());
        g.refresh_names();
        NpcData &nd = npc_data();
        if (!nd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Level lv;
        if (!lv.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        {   // (its NPC spawner scenes, every chapter's, as the level view adds them)
            const std::string &sp = lv.scene_path;
            size_t p0 = sp.find("/area/"), e = p0 == std::string::npos ? p0 : sp.find('/', p0 + 6);
            if (e != std::string::npos) {
                std::string area = sp.substr(p0 + 6, e - p0 - 6), pre = sp.substr(0, e) + "/sub_scene/" + area + "_gimmick/" + area + "_placement_npc_spawner";
                for (const FileRef &f : g.files())
                    if (f.path.rfind(pre, 0) == 0 && f.path.size() > 8 && f.path.compare(f.path.size() - 8, 8, "_0.trscn") == 0) lv.add_scene(g, f.path, true, err);
            }
        }
        StoryState sa, sb;
        sa.phase = std::atoi(argv[a + 3]), sb.phase = std::atoi(argv[a + 4]);
        sa.day = sb.day = !(argc - a > 5 && std::string(argv[a + 5]) == "night");
        if (const char *nm = std::getenv("LS_NAMED")) {  // (the objects whose names have that in them, any layer)
            size_t n = 0;
            for (const LevelObject &o : lv.objects)
                if (o.name.find(nm) != std::string::npos && n++ < 60) std::printf("%-48s %-10s %8.1f %6.1f %8.1f  %s\n", o.name.c_str(), o.type.c_str(), o.world[12], o.world[13], o.world[14], lv.layers[o.layer].path.c_str());
            std::printf("%zu objects named *%s*\n", n, nm);
            return 0;
        }
        if (const char *near = std::getenv("LS_NEAR")) {  // ("x z r": the NPCs shown at b within r of x z, with their ids)
            float nx = 0, nz = 0, nr = 30;
            std::sscanf(near, "%f %f %f", &nx, &nz, &nr);
            for (const LevelObject &o : lv.objects) {
                const SpawnWhen *w = nd.when_of(o.name);
                NpcInfo *ni = nd.by_object(o.name);
                float dx = o.world[12] - nx, dz = o.world[14] - nz;
                if (w && ni && spawn_visible(*w, sb) && dx * dx + dz * dz < nr * nr)
                    std::printf("%-40s id %-28s %8.1f %6.1f %8.1f\n", o.name.c_str(), ni->id.c_str(), o.world[12], o.world[13], o.world[14]);
            }
            return 0;
        }
        int only_b = 0, only_a = 0, both = 0;
        for (const LevelObject &o : lv.objects) {
            const SpawnWhen *w = nd.when_of(o.name);
            if (!w) continue;
            bool va = spawn_visible(*w, sa), vb = spawn_visible(*w, sb);
            both += va && vb, only_a += va && !vb;
            if (vb && !va && only_b++ < 400) std::printf("%-48s %8.1f %6.1f %8.1f\n", o.name.c_str(), o.world[12], o.world[13], o.world[14]);
        }
        std::printf("only at %d: %d, only at %d: %d, both: %d\n", sb.phase, only_b, sa.phase, only_a, both);
    } else if (cmd == "npcwhen") {  // npcwhen: (Z-A) the conditions NPC spawners use, how often, an example each
        NpcData &nd = npc_data();
        if (!nd.loaded() && !nd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::map<std::string, std::pair<int, std::string>> seen;
        for (auto &[obj, w] : nd.whens())
            for (auto &any : w.elements)
                for (const NpcCond &c : any) {
                    auto &e = seen[c.name + " op " + std::to_string(c.op)];
                    if (!e.first++) for (const std::string &p : c.params) e.second += p + " ";
                }
        for (auto &[k, v] : seen) std::printf("%6d  %-50s e.g. %s\n", v.first, k.c_str(), v.second.c_str());
    } else if (cmd == "npcs" && argc - a > 2) {  // npcs <scene.trscn> [max]: its NPCs, their looks and what they say
        g.names().load_list(names_default());
        g.refresh_names();
        NpcData &nd = npc_data();
        if (!nd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Level lv;
        if (!lv.load(g, argv[a + 2], err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int shown = 0, max = argc - a > 3 ? std::atoi(argv[a + 3]) : 8, found = 0;
        std::map<std::string, MsgFile> msgs;
        for (const LevelObject &o : lv.objects) {
            NpcInfo *n = nd.by_object(o.name);
            if (!n) continue;
            found++;
            if (shown++ >= max) continue;
            std::vector<NpcPart> lk = nd.look(g, n->asset);
            std::vector<std::string> parts;
            for (const NpcPart &p : lk) {
                std::string c;
                for (auto &[m, x] : p.colors) c += " " + m + "=" + std::to_string(x[0]) + "," + std::to_string(x[1]) + "," + std::to_string(x[2]) + "," + std::to_string(x[3]);
                parts.push_back(p.model + "  idle " + (p.idle.empty() ? "-" : p.idle.substr(p.idle.rfind('/') + 1)) + c);
            }
            std::printf("%s  ->  %s  look %s (%zu parts)  when: %s  at %.1f %.1f %.1f\n", o.name.c_str(), n->id.c_str(), n->asset.c_str(), parts.size(),
                        n->when.c_str(), o.world[12], o.world[13], o.world[14]);
            for (size_t i = 0; i < parts.size() && i < 4; i++) std::printf("     part %s\n", parts[i].c_str());
            for (const TalkLine &t : n->talk) {
                MsgFile &m = msgs[t.file];
                if (m.lines.empty()) {
                    Bytes d, tb;
                    int fi = g.find(fnv1a64(t.file)), ti = g.find(fnv1a64(t.file.substr(0, t.file.size() - 4) + ".tbl"));
                    if (fi >= 0 && ti >= 0 && g.read(g.files()[fi], d, err) && g.read(g.files()[ti], tb, err)) m.parse(d, &tb, err);
                }
                int li = m.find(t.label);
                std::printf("     says [%s] %s: %s\n", t.when.c_str(), t.label.c_str(), li >= 0 ? m.lines[li].text.c_str() : "(line not found)");
            }
        }
        std::printf("%d NPCs in the scene\n", found);
    } else if (cmd == "talkstats") {  // talkstats: Z-A's NPC talk data read by the editor's schema and written again, compared
        g.names().load_list(names_default());
        g.refresh_names();
        NpcData &nd = npc_data();
        if (!nd.load(g, err) || !nd.talk()) { std::fprintf(stderr, "talk data not read: %s\n", err.c_str()); return 1; }
        Bytes orig, w = nd.talk()->doc.write();
        int fi = g.find(fnv1a64(nd.talk()->path));
        g.read(g.files()[fi], orig, err);
        auto words = [](const Bytes &b) {  // every string and every 4-byte value that isn't an offset, as a multiset
            std::map<std::string, int> m;
            std::string cur;
            for (uint8_t c : b) {
                if (c >= 0x20 && c < 0x7f) cur += (char)c;
                else { if (cur.size() >= 3) m[cur]++; cur.clear(); }
            }
            return m;
        };
        fb::Doc back;
        bool ok = back.read(nd.talk()->schema, w.data(), w.size(), err);
        std::printf("talk data: %zu -> %zu bytes, read back %s, strings %s\n", orig.size(), w.size(), ok ? "ok" : err.c_str(),
                    words(orig) == words(w) ? "all the same" : "DIFFERENT");
        std::function<void(const fb::DVal &, std::string &)> flat = [&](const fb::DVal &v, std::string &o) {
            o += std::to_string(v.kind) + ":" + v.str;
            for (uint8_t c : v.raw) o += (char)c;
            for (auto &[id, x] : v.fields) o += "f" + std::to_string(id), flat(x, o);
            for (const fb::DVal &x : v.items) flat(x, o);
        };
        std::string x, y;
        flat(nd.talk()->doc.root, x);
        flat(back.root, y);
        std::printf("values %s\n", x == y ? "all the same" : "DIFFERENT");
    } else if (cmd == "talkmark" && argc - a > 2) {  // --mod <dir> talkmark <table name part>: Arceus NPC lines marked "[LS] " (tests)
        g.names().load_list(names_default_pla());
        g.refresh_names();
        int n = 0;
        for (const FileRef &f : g.files()) {
            if (f.path.rfind("bin/event/event_progress/npc_talk_table/", 0) || f.path.find(argv[a + 2]) == std::string::npos) continue;
            Bytes b;
            if (!g.read(f, b, err)) continue;
            fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
            fb::Vec v = r.vec(0);
            for (uint32_t i = 0; i < v.count; i++) {
                fb::Table t = v.table(i);
                std::string file = "bin/message/English/" + std::string(t.string(3));
                fb::Vec ls = t.vec(1);
                for (uint32_t k = 0; k < ls.count; k++) {
                    MsgFile *m = messages().get(g, file);
                    int li = m ? m->find(ls.table(k).scalar<uint64_t>(2)) : -1;
                    if (li < 0 || m->lines[li].text.rfind("[LS] ", 0) == 0) continue;
                    messages().set(file, (size_t)li, "[LS] " + m->lines[li].text);
                    n++;
                }
            }
        }
        if (!messages().save(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%d lines marked\n", n);
    } else if (cmd == "talkadd" && argc - a > 3) {  // --mod <dir> talkadd <npc id> <text>: a new rule (always) saying text
        g.names().load_list(names_default());
        g.refresh_names();
        NpcData &nd = npc_data();
        if (!nd.load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        NpcInfo *n = nd.by_id(argv[a + 2]);
        if (!n) { std::fprintf(stderr, "no NPC %s\n", argv[a + 2]); return 1; }
        if (!nd.add_line(g, *n, -1, argv[a + 3], "ik_message/dat/English/script/npc_event.dat", err) || !nd.save(g, err) || !messages().save(g, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        for (const TalkLine &t : n->talk) std::printf("  [%s] %s (%s)\n", t.when.c_str(), t.label.c_str(), t.file.c_str());
    } else if (cmd == "likepart" && argc - a > 2) {  // likepart <part model>: Arceus - the outfit whose motion set an import would copy for it
        std::printf("%s\n", like_part_model(g, argv[a + 2]).c_str());
    } else if (cmd == "partset" && argc - a > 3) {  // --mod <dir> partset <part model> <like part model>: Arceus - a motion set of its own for a part (rig.h make_part_set)
        std::vector<std::string> notes;
        bool ok = make_part_set(g, argv[a + 2], argv[a + 3], notes, err);
        for (const std::string &n : notes) std::printf("  %s\n", n.c_str());
        if (!ok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    } else if (cmd == "putfile" && argc - a > 3) {  // --mod <dir> putfile <game path> <local file> [sibling]: that file into the mod
        Bytes d;
        if (!read_file(argv[a + 3], d)) { std::fprintf(stderr, "can't read %s\n", argv[a + 3]); return 1; }
        g.names().add(argv[a + 2]);
        g.refresh_names();
        if (!g.put_mod_file(argc - a > 4 ? argv[a + 4] : argv[a + 2], argv[a + 2], d, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%s (%zu bytes) into the mod\n", argv[a + 2], d.size());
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
    } else if (cmd == "mtrfind" && argc - a > 2) {  // mtrfind <text>: every material whose name, shader or a texture has <text>
        // (any case; "-" = all): file, material, shader, render state, textures - finding a game material to copy (research)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        auto low = [](std::string s) { for (char &c : s) c = (char)std::tolower((unsigned char)c); return s; };
        const std::string want = low(argv[a + 2]);
        size_t files = 0, hits = 0;
        for (int fi : g.read_order()) {
            const FileRef &f = g.files()[fi];
            if (f.path.size() < 7 || f.path.compare(f.path.size() - 6, 6, ".trmtr")) continue;
            Bytes b;
            std::vector<Material> ms;
            std::string e2;
            if (!g.read(f, b, e2) || !parse_materials(b, f.path, ms, e2)) continue;
            files++;
            for (const Material &m : ms) {
                std::string all = low(m.name + " " + m.shader);
                for (auto &[k, v] : m.textures) all += " " + low(v);
                if (want != "-" && all.find(want) == std::string::npos) continue;
                hits++;
                std::printf("%s | %s | %s | %s |", f.path.c_str(), m.name.c_str(), m.shader.c_str(), m.render.c_str());
                for (auto &[k, v] : m.textures) std::printf(" %s=%s", k.c_str(), v.c_str());
                std::printf("\n");
            }
        }
        std::fprintf(stderr, "%zu material files, %zu materials matched\n", files, hits);
    } else if (cmd == "mats" && argc - a > 2) {  // mats <model.trmdl>: its materials (shader, options, textures, values)
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        std::map<std::string, Material> ms;
        if (!load_materials(g, argv[a + 2], ms, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (auto &[n, m] : ms) {
            std::printf("%s: %s\n", n.c_str(), m.shader.c_str());
            for (auto &[k, v] : m.options) std::printf("  opt %s = %s\n", k.c_str(), v.c_str());
            for (auto &[k, v] : m.textures) std::printf("  tex %s = %s\n", k.c_str(), v.c_str());
            for (auto &[k, v] : m.ints) std::printf("  int %s = %d\n", k.c_str(), v);
            for (auto &[k, v] : m.floats) std::printf("  float %s = %g\n", k.c_str(), v);
            for (auto &[k, v] : m.vec4s) std::printf("  vec4 %s = %g %g %g %g\n", k.c_str(), v[0], v[1], v[2], v[3]);
        }
    } else if (cmd == "model" && argc - a > 2) {  // model <path.trmdl>: what the level view reads of it
        g.names().load_list(names_default());
        Model md;
        if (!load_model(g, argv[a + 2], md, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::printf("%zu vertices, %zu triangles, %zu parts, %.1f x %.1f x %.1f\n", md.pos.size() / 3, md.idx.size() / 3, md.parts.size(),
                    md.hi[0] - md.lo[0], md.hi[1] - md.lo[1], md.hi[2] - md.lo[2]);
        std::printf("from %.2f %.2f %.2f to %.2f %.2f %.2f\n", md.lo[0], md.lo[1], md.lo[2], md.hi[0], md.hi[1], md.hi[2]);
        for (const MeshPart &p : md.parts) std::printf("  %s: %u triangles\n", p.material.c_str(), p.count / 3);
    } else if (cmd == "animimport" && argc - a > 5) {  // --mod <dir> animimport <model.trmdl> <in.glb|gltf> <animation name | #n> <motion.tranm | motion name part | all> [merge [ownlength]] [all] [fps N] [scale S]: a glTF animation as the model's motion(s)
        // (motion name part: every motion of the model whose file name has it - "defaultwait01_loop" is its idles;
        // merge: the motion keeps its own tracks for the bones the file doesn't animate, and its length - ownlength: the
        // file's length, the motion's tracks looping over it; all: tracks for every bone the file has, moved or not)
        std::string model = argv[a + 2], file = argv[a + 3], which = argv[a + 4], target = argv[a + 5];
        AnimImportOptions ao;
        float scale = 1;
        std::string skel_over, mot_over;
        for (int i = a + 6; i < argc; i++) {
            std::string o = argv[i];
            if (o == "merge") ao.merge = true;
            else if (o == "ownlength") ao.own_length = true;
            else if (o == "all") ao.only_animated = false;
            else if (o == "fps" && i + 1 < argc) ao.fps = (float)std::atof(argv[++i]);
            else if (o == "scale" && i + 1 < argc) scale = (float)std::atof(argv[++i]);
            else if (o == "loop") ao.loops = 1;
            else if (o == "once") ao.loops = 0;
            else if (o.rfind("skeleton=", 0) == 0) skel_over = o.substr(9);
            else if (o.rfind("motions=", 0) == 0) mot_over = o.substr(8);
            else { std::fprintf(stderr, "animimport: what is \"%s\"? (merge, ownlength, all, fps N, loop, once, scale S, skeleton=, motions=)\n", o.c_str()); return 2; }
        }
        GltfRig rig;
        if (!load_gltf_rig(file, rig, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (rig.anims.empty()) { std::fprintf(stderr, "%s has no animations\n", file.c_str()); return 1; }
        if (scale != 1) scale_rig(rig, scale);
        ao.anim = -1;
        for (size_t i = 0; i < rig.anims.size(); i++)
            if (rig.anims[i].name == which || (which[0] == '#' && std::atoi(which.c_str() + 1) == (int)i)) ao.anim = (int)i;
        if (ao.anim < 0) {
            std::fprintf(stderr, "no animation \"%s\" in %s; it has:", which.c_str(), file.c_str());
            for (auto &an : rig.anims) std::fprintf(stderr, " \"%s\" (%.2f s)", an.name.c_str(), an.end - an.start);
            std::fprintf(stderr, "\n");
            return 1;
        }
        RigFiles rf = rig_files(g, model, skel_over, mot_over);
        std::printf("skeleton %s, motions %s\n", rf.skeleton.c_str(), rf.motions.c_str());
        std::vector<std::string> targets = motion_targets(g, rf, target);
        if (targets.empty()) { std::fprintf(stderr, "no motion of %s matches \"%s\"\n", model.c_str(), target.c_str()); return 1; }
        std::vector<std::pair<std::string, Bytes>> files;
        std::vector<std::string> notes;
        if (!import_animation(g, rf, rig, ao, targets, files, notes, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (auto &[tp, out] : files) {
            g.names().add(tp);
            g.refresh_names();
            int fi = g.find(fnv1a64(tp));
            if (fi < 0) {  // (a new motion file: Arceus beside the model's in its pack, Z-A loose)
                if (g.kind() == GameKind::Arceus) {
                    if (!g.add_mod_files(model, {{tp, out}}, err)) { std::fprintf(stderr, "%s: %s\n", tp.c_str(), err.c_str()); return 1; }
                } else {
                    std::string mp = g.mod() + "/" + tp;
                    std::filesystem::create_directories(std::filesystem::path(mp).parent_path());
                    if (!write_file(mp, out.data(), out.size())) { std::fprintf(stderr, "can't write %s\n", mp.c_str()); return 1; }
                }
            } else if (!g.write_mod(g.files()[fi], out, err)) { std::fprintf(stderr, "%s: %s\n", tp.c_str(), err.c_str()); return 1; }
        }
        for (const std::string &n : notes) std::printf("%s\n", n.c_str());
        if (g.kind() == GameKind::ZA && !g.update_mod_trpfd(err)) std::fprintf(stderr, "trpfd: %s\n", err.c_str());
        std::printf("%zu motion(s) saved into %s\n", targets.size(), g.mod().c_str());
    } else if (cmd == "motionstates" && argc - a > 2) {  // motionstates <model.trmdl> [filter]: its motion set's states, their clips and the parameter routes to them
        const char *filt = argc - a > 3 ? argv[a + 3] : nullptr;
        std::string first = argv[a + 2];  // (a model, or a set's .tracr itself)
        RigFiles rf;
        if (first.size() > 6 && !first.compare(first.size() - 6, 6, ".tracr")) rf.motions = first;
        else rf = rig_files(g, first);
        std::string tracs = rf.motions.size() > 6 ? rf.motions.substr(0, rf.motions.size() - 6) + ".tracs" : "";
        g.names().add(tracs);
        g.refresh_names();
        int ti = g.find(fnv1a64(tracs));
        Bytes tb;
        if (ti < 0 || !g.read(g.files()[ti], tb, err)) { std::fprintf(stderr, "%s: %s\n", tracs.c_str(), ti < 0 ? "none" : err.c_str()); return 1; }
        std::printf("%s\n", tracs.c_str());
        for (auto &[st, clip] : tracs_motion_states(tb))
            if (!filt || st.find(filt) != std::string::npos || clip.find(filt) != std::string::npos) std::printf("  state %s -> %s\n", st.c_str(), clip.c_str());
        for (const TracsRoute &r : tracs_routes(tb)) {
            if (filt && r.to.find(filt) == std::string::npos && r.from.find(filt) == std::string::npos) continue;
            std::printf("  route %s -> %s when", r.from.c_str(), r.to.c_str());
            for (size_t i = 0; i < r.when.size(); i++) std::printf("%s %s", i ? " and" : "", r.when[i].c_str());
            std::printf("\n");
        }
    } else if (cmd == "motionadd" && argc - a > 5) {  // --mod <dir> motionadd <model.trmdl> <new motion name> <in.glb> <animation | #n> [like <motion>] [play <state part>]... [play-any <state part>]... [merge] [scale S]: a NEW motion (formats/rig.h)
        // (like: the motion whose resource entry is copied - its effect / curve files and, with merge, its tracks - default
        // the idle; play: the state machine's states under that path part that play like play the new motion instead -
        // "0_wait_move/#0_defaultwait01#" is a Pokemon's idle on the ground)
        std::string model = argv[a + 2], name = argv[a + 3], file = argv[a + 4], which = argv[a + 5], like;
        std::vector<std::string> plays;  // (play <state part> - more than one: each; "play-any": whatever those states play)
        std::vector<std::string> as_res;  // (as <resource name part>: those resources play the new file under their names)
        std::string mot_set;              // (motions=<set>_base.tracr: another motion set than the one found)
        bool play_any = false;
        AnimImportOptions ao;
        float scale = 1;
        for (int i = a + 6; i < argc; i++) {
            std::string o = argv[i];
            if (o == "like" && i + 1 < argc) like = argv[++i];
            else if (o == "play" && i + 1 < argc) plays.push_back(argv[++i]);
            else if (o == "play-any" && i + 1 < argc) plays.push_back(argv[++i]), play_any = true;
            else if (o == "as" && i + 1 < argc) as_res.push_back(argv[++i]);
            else if (o.rfind("motions=", 0) == 0) mot_set = o.substr(8);
            else if (o == "merge") ao.merge = true, ao.own_length = true;
            else if (o == "scale" && i + 1 < argc) scale = (float)std::atof(argv[++i]);
            else { std::fprintf(stderr, "motionadd: what is \"%s\"?\n", o.c_str()); return 2; }
        }
        GltfRig rig;
        if (!load_gltf_rig(file, rig, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (scale != 1) scale_rig(rig, scale);
        ao.anim = -1;
        for (size_t i = 0; i < rig.anims.size(); i++)
            if (rig.anims[i].name == which || (which[0] == '#' && std::atoi(which.c_str() + 1) == (int)i)) ao.anim = (int)i;
        if (ao.anim < 0) { std::fprintf(stderr, "no animation \"%s\" in %s\n", which.c_str(), file.c_str()); return 1; }
        name_model_files(g, model);
        // (the motion set: a Pokemon's own, a character part's the characters wearing it use - "<set>_base.tracr";
        // its motions are "<set>_<name>.tranm" beside it)
        RigFiles rf = rig_files(g, model, "", mot_set);
        g.names().add(rf.motions);
        g.refresh_names();
        if (rf.motions.size() < 12 || g.find(fnv1a64(rf.motions)) < 0) { std::fprintf(stderr, "no motion set for %s\n", model.c_str()); return 1; }
        std::string anm = path_dir(rf.motions), stem = rf.motions.substr(anm.size());
        // (the set's motions are "<prefix>_<name>.tranm": Pokemon "pm0158_00_00" (<stem>_base.tracr), characters'
        // the set file's first two parts - cc0006_00_base, tr0070_00_job)
        if (stem.size() > 11 && !stem.compare(stem.size() - 11, 11, "_base.tracr") && stem.rfind("pm", 0) == 0) stem.resize(stem.size() - 11);
        else {
            size_t u = stem.find('_');
            u = u == std::string::npos ? u : stem.find('_', u + 1);
            stem.resize(u == std::string::npos ? stem.size() - 6 : u);
        }
        g.names().add(rf.skeleton);
        if (!rf.part.empty()) g.names().add(rf.part);
        g.refresh_names();
        std::vector<std::string> ms = motion_set_motions(g, rf.motions);
        if (like.empty())
            for (const std::string &m : ms)
                if (m.find("defaultwait01_loop") != std::string::npos || m.find("wait01_loop") != std::string::npos) {
                    like = m.substr(anm.size() + stem.size() + 1);
                    like.resize(like.size() - 6);
                    break;
                }
        std::string like_path = anm + stem + "_" + like + ".tranm", new_file = stem + "_" + name + ".tranm", new_path = anm + new_file;
        Skeleton sk;
        Bytes lb, out;
        if (!rig_skeleton(g, rf, sk, nullptr, err)) { std::fprintf(stderr, "skeleton: %s\n", err.c_str()); return 1; }
        Animation base, an;
        int li = g.find(fnv1a64(like_path));
        bool has_base = li >= 0 && g.read_original(g.files()[li], lb, err) && base.parse(lb, err);
        Skeleton osk;
        Bytes ob;
        if (g.read_original(g.files()[g.find(fnv1a64(rf.skeleton))], ob, err) && osk.parse(ob, err))
            for (const Bone &bo : osk.bones) ao.game_bones.push_back(bo.name);
        std::vector<std::string> notes;
        if (!gltf_to_animation(rig, sk, ao, has_base ? &base : nullptr, an, notes, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const std::string &n : notes) std::printf("%s: %s\n", name.c_str(), n.c_str());
        Bytes tranm = write_animation(an);
        // the motion file (new)
        g.names().add(new_path);
        g.refresh_names();
        if (g.find(fnv1a64(new_path)) >= 0 && g.files()[g.find(fnv1a64(new_path))].container < 0 && !g.files()[g.find(fnv1a64(new_path))].extra) {
            std::fprintf(stderr, "%s already exists in the game\n", new_path.c_str());
            return 1;
        }
        if (g.kind() == GameKind::Arceus) {
            if (!g.add_mod_files(model, {{new_path, tranm}}, err)) { std::fprintf(stderr, "%s: %s\n", new_path.c_str(), err.c_str()); return 1; }
        } else {
            std::string mp = g.mod() + "/" + new_path;
            std::filesystem::create_directories(std::filesystem::path(mp).parent_path());
            if (!write_file(mp, tranm.data(), tranm.size())) { std::fprintf(stderr, "can't write %s\n", mp.c_str()); return 1; }
        }
        std::printf("%s (%zu bytes, new)\n", new_path.c_str(), tranm.size());
        // the resource list
        std::string tracr = rf.motions;
        g.names().add(tracr);
        g.refresh_names();
        int ri = g.find(fnv1a64(tracr));
        Bytes rb;
        if (ri < 0 || !g.read(g.files()[ri], rb, err)) { std::fprintf(stderr, "%s: %s\n", tracr.c_str(), ri < 0 ? "none" : err.c_str()); return 1; }
        if (!tracr_add_motion(rb, like, name, new_file, out, err)) { std::fprintf(stderr, "%s: %s\n", tracr.c_str(), err.c_str()); return 1; }
        for (const std::string &r : as_res) {
            int n = tracr_set_file(out, r, new_file);
            std::printf("%s: %d resource(s) named like \"%s\" play %s\n", tracr.c_str(), n, r.c_str(), new_file.c_str());
        }
        if (!g.write_mod(g.files()[ri], out, err)) { std::fprintf(stderr, "%s: %s\n", tracr.c_str(), err.c_str()); return 1; }
        std::printf("%s: motion %s added (a copy of %s's entry)\n", tracr.c_str(), name.c_str(), like.c_str());
        if (!plays.empty()) {  // the state machine
            std::string tracs = anm + stem + "_base.tracs";
            g.names().add(tracs);
            g.refresh_names();
            int si2 = g.find(fnv1a64(tracs));
            Bytes tb;
            if (si2 < 0 || !g.read(g.files()[si2], tb, err)) { std::fprintf(stderr, "%s: %s\n", tracs.c_str(), si2 < 0 ? "none" : err.c_str()); return 1; }
            for (const std::string &play : plays) {
                int n = tracs_set_clip(tb, play, play_any ? "" : like, name);
                if (!n) {
                    std::fprintf(stderr, "no state under \"%s\" plays %s; the motion states:\n", play.c_str(), play_any ? "a motion" : like.c_str());
                    for (auto &[st, clip] : tracs_motion_states(tb)) std::fprintf(stderr, "  %s -> %s\n", st.c_str(), clip.c_str());
                    return 1;
                }
                std::printf("%s: %d state(s) under \"%s\" play %s now\n", tracs.c_str(), n, play.c_str(), name.c_str());
            }
            if (!g.write_mod(g.files()[si2], tb, err)) { std::fprintf(stderr, "%s: %s\n", tracs.c_str(), err.c_str()); return 1; }
        }
        if (g.kind() == GameKind::ZA && !g.update_mod_trpfd(err)) std::fprintf(stderr, "trpfd: %s\n", err.c_str());
    } else if (cmd == "npclook" && g.kind() == GameKind::ZA && argc - a > 2) {  // npclook <look>: Z-A - its part models, idle, body
        g.names().load_list(names_default());
        g.refresh_names();
        if (!npc_data().loaded() && !npc_data().load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const NpcPart &p : npc_data().look(g, argv[a + 2])) std::printf("  model %s\n    idle %s\n    body %s\n", p.model.c_str(), p.idle.c_str(), p.body.c_str());
    } else if (cmd == "npclook" && argc - a > 3) {  // npclook <Arceus area> <npc>: its models (body skeleton, parts, idle) - for imports onto characters
        if (!npc_data().loaded() && !npc_data().load(g, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::string npc = argv[a + 3], area = argv[a + 2];
        Bytes d;
        int fi = g.find(fnv1a64("bin/field/param/placement/" + area + "/npc/npc.bin"));
        if (fi < 0 || !g.read(g.files()[fi], d, err)) { std::fprintf(stderr, "no npc.bin for %s\n", area.c_str()); return 1; }
        fb::Vec v = fb::Table::root(fb::Buf{d.data(), d.size()}).vec(0);
        std::map<std::string, int> worn;  // ("all": every NPC's models, then the models most of them wear)
        for (uint32_t i = 0; i < v.count && v.fits(4); i++) {
            fb::Table t = v.table(i);
            if (npc != "all" && std::string(t.string(0)) != npc) continue;
            uint64_t ch = t.scalar<uint64_t>(2);
            std::printf("%s: character %016llx\n", std::string(t.string(0)).c_str(), (unsigned long long)ch);
            for (const NpcPart &p : npc_data().arceus_look(ch)) {
                worn[p.model]++;
                std::printf("  model %s\n    idle %s\n    body %s\n", p.model.c_str(), p.idle.c_str(), p.body.c_str());
            }
            if (npc != "all") break;
        }
        if (npc == "all") {
            std::vector<std::pair<int, std::string>> top;
            for (auto &[m, n] : worn) top.push_back({n, m});
            std::sort(top.rbegin(), top.rend());
            for (size_t i = 0; i < top.size() && i < 15; i++) std::printf("%3d x %s\n", top[i].first, top[i].second.c_str());
        }
    } else if (cmd == "rigtest") {  // rigtest [max]: every model's skeleton / meshes / idle written again by the rig writers and compared
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        int max = argc - a > 2 ? std::atoi(argv[a + 2]) : 1 << 30;
        std::vector<std::pair<std::string, std::string>> todo;
        PokemonData &pd = pokemon_data();
        for (int sp : pd.species(g)) {
            NpcPart p;
            if (pd.part(g, sp, 0, p)) todo.emplace_back(p.model, p.idle);
        }
        for (const FileRef &f : g.files())
            if (f.path.size() > 6 && !f.path.compare(f.path.size() - 6, 6, ".trmdl")) todo.emplace_back(f.path, "");
        int n = 0, skl_ok = 0, skl_bad = 0, msh_ok = 0, msh_bad = 0, anm_ok = 0, anm_bad = 0, added_ok = 0;
        // (two raw trees the same: every field's kind, inline bytes, strings and children)
        std::function<bool(const fb::WNode &, const fb::WNode &)> same_tree = [&](const fb::WNode &x, const fb::WNode &y) {
            if (x.fields.size() != y.fields.size()) return false;
            for (const fb::Field &f : x.fields) {
                const fb::Field *o = nullptr;
                for (const fb::Field &k : y.fields) if (k.id == f.id) o = &k;
                if (!o || o->kind != f.kind || o->str != f.str || o->strs != f.strs || o->tables.size() != f.tables.size()) return false;
                const std::vector<uint8_t> &ra = f.raw.size() <= o->raw.size() ? f.raw : o->raw, &rb = f.raw.size() <= o->raw.size() ? o->raw : f.raw;
                if (f.kind == fb::Field::Scalar ? !std::equal(ra.begin(), ra.end(), rb.begin()) || std::any_of(rb.begin() + (long)ra.size(), rb.end(), [](uint8_t c) { return c != 0; })
                                                : f.raw != o->raw)
                    return false;  // (inline values: the same bytes, the longer one's padding zero)
                if (f.table && (!o->table || !same_tree(*f.table, *o->table))) return false;
                for (size_t i = 0; i < f.tables.size(); i++) if (!same_tree(*f.tables[i], *o->tables[i])) return false;
            }
            return true;
        };
        auto same_file = [&](const Bytes &a, const Bytes &b, const fb::RawShape &sh) {
            fb::NodeP x = fb::raw_read(fb::Table::root(fb::Buf{a.data(), a.size()}), sh), y = fb::raw_read(fb::Table::root(fb::Buf{b.data(), b.size()}), sh);
            return same_tree(*x, *y);
        };
        for (auto &[mp, idle] : todo) {
            if (n >= max) break;
            ModelFile mf;
            if (!read_model_file(g, mp, mf, err) || mf.skeleton.empty()) continue;
            Bytes sb;
            int si = g.find(fnv1a64(mf.skeleton));
            Skeleton sk;
            if (si < 0 || !g.read(g.files()[si], sb, err) || !sk.parse(sb, err)) continue;
            n++;
            Bytes out;
            Skeleton back;
            bool ok = write_skeleton(sk, out, err) && back.parse(out, err) && back.bones.size() == sk.bones.size() &&
                      back.inverse_bind == sk.inverse_bind && same_file(sb, out, trskl_shape());
            for (size_t i = 0; ok && i < sk.bones.size(); i++) {
                const Bone &x = sk.bones[i], &y = back.bones[i];
                ok = x.name == y.name && x.parent == y.parent && x.joint == y.joint && x.parent_name == y.parent_name &&
                     !std::memcmp(x.s, y.s, 12) && !std::memcmp(x.r, y.r, 12) && !std::memcmp(x.t, y.t, 12);
            }
            if (ok) skl_ok++;
            else if (skl_bad++ < 5) std::printf("  skeleton differs: %s\n", mf.skeleton.c_str());
            {  // a new bone under the last joint's bone: it reads back where it was put, its skin matrix identity at rest
                Skeleton s2 = sk;
                std::vector<float> rw;
                rest_world(s2, rw);
                int pb = s2.joint_bone.empty() ? 0 : s2.joint_bone.back();
                float w[16];
                std::memcpy(w, &rw[(size_t)std::max(pb, 0) * 16], 64);
                w[13] += 0.1f;
                int nbi = add_bone(s2, "ls_test_bone", pb, w);
                Bytes o2;
                Skeleton b2;
                bool ok2 = write_skeleton(s2, o2, err) && b2.parse(o2, err) && b2.bones.size() == s2.bones.size() && b2.find("ls_test_bone") >= 0;
                if (ok2) {  // (read back: the new bone where it was put, its joint the last, every bone's parent the same by name)
                    int fb2 = b2.find("ls_test_bone");
                    std::vector<float> w2, sm;
                    evaluate_pose(b2, nullptr, 0, w2);
                    skin_matrices(b2, w2, sm);
                    ok2 = b2.bones[(size_t)fb2].joint == (int)s2.inverse_bind.size() - 1;
                    const float *M = &sm[(size_t)b2.bones[(size_t)fb2].joint * 16];
                    for (int k = 0; k < 16; k++) ok2 &= std::fabs(M[k] - (k % 5 == 0 ? 1.0f : 0.0f)) < 1e-3f;
                    for (int c = 12; c < 15; c++) ok2 &= std::fabs(w2[(size_t)fb2 * 16 + c] - w[c]) < 1e-4f;
                    for (size_t q = 0; ok2 && q < s2.bones.size(); q++) {
                        int qb = b2.find(s2.bones[q].name), qp = s2.bones[q].parent;
                        ok2 = qb >= 0 && b2.bones[(size_t)qb].joint == s2.bones[q].joint &&
                              (qp < 0 ? b2.bones[(size_t)qb].parent < 0 : b2.bones[(size_t)qb].parent >= 0 && b2.bones[(size_t)b2.bones[(size_t)qb].parent].name == s2.bones[(size_t)qp].name);
                    }
                    for (size_t j = 0; ok2 && j < s2.inverse_bind.size(); j++) ok2 = b2.inverse_bind[j] == s2.inverse_bind[j] || j + 1 == s2.inverse_bind.size();
                }
                if (ok2) added_ok++;
                else if (n - added_ok < 4) std::printf("  new bone check failed: %s (%s)\n", mf.skeleton.c_str(), err.c_str());
            }
            for (const std::string &mesh : mf.meshes) {  // the .trmsh through the raw copier unchanged
                Bytes mb;
                int mi = g.find(fnv1a64(mesh));
                if (mi < 0 || !g.read(g.files()[mi], mb, err)) continue;
                fb::NodeP r = fb::raw_read(fb::Table::root(fb::Buf{mb.data(), mb.size()}), trmsh_shape());
                Bytes o = fb::build(*r);
                if (same_file(mb, o, trmsh_shape())) msh_ok++;
                else if (msh_bad++ < 5) std::printf("  mesh differs: %s\n", mesh.c_str());
            }
            Bytes ab;
            Animation an, an2;
            int ai = idle.empty() ? -1 : g.find(fnv1a64(idle));
            if (ai >= 0 && g.read(g.files()[ai], ab, err) && an.parse(ab, err)) {
                Bytes o = write_animation(an);
                bool same = an2.parse(o, err) && an2.frames == an.frames && an2.fps == an.fps && an2.loops == an.loops && an2.tracks.size() == an.tracks.size();
                for (size_t t = 0; same && t < an.tracks.size(); t++) {
                    const BoneTrack &x = an.tracks[t], &y = an2.tracks[t];
                    same = x.bone == y.bone && x.s.v == y.s.v && x.t.v == y.t.v && x.r.q.size() == y.r.q.size() && x.s.frames == y.s.frames &&
                           x.r.frames == y.r.frames && x.t.frames == y.t.frames;
                    for (size_t k = 0; same && k + 3 < x.r.q.size(); k += 4) {  // (repacked: the same rotation within the packing's step)
                        float d = 0;
                        for (int c = 0; c < 4; c++) d += x.r.q[k + c] * y.r.q[k + c];
                        same = std::fabs(d) > 0.99999f;
                    }
                }
                if (same) anm_ok++;
                else if (anm_bad++ < 5) std::printf("  motion differs: %s\n", idle.c_str());
            }
        }
        std::printf("%d models: skeletons %d same / %d differ, new bone %d ok; meshes %d same / %d differ; idles %d same / %d differ\n", n, skl_ok,
                    skl_bad, added_ok, msh_ok, msh_bad, anm_ok, anm_bad);
    } else if (cmd == "rigfiles" && argc - a > 2) {  // rigfiles <model.trmdl> [skeleton=] [motions=]: where its bones and motions are
        std::string so, mo;
        for (int i = a + 3; i < argc; i++) {
            std::string o = argv[i];
            if (o.rfind("skeleton=", 0) == 0) so = o.substr(9);
            else if (o.rfind("motions=", 0) == 0) mo = o.substr(8);
        }
        RigFiles rf = rig_files(g, argv[a + 2], so, mo);
        Skeleton sk, part;
        std::string e2;
        bool ok = !rf.skeleton.empty() && rig_skeleton(g, rf, sk, rf.part.empty() ? nullptr : &part, e2);
        std::printf("skeleton %s\npart     %s", rf.skeleton.c_str(), rf.part.c_str());
        if (!rf.part.empty()) std::printf(" (palette %d, %zu joints)", part.palette_offset, part.inverse_bind.size());
        std::printf("\nmotions  %s\n", rf.motions.c_str());
        if (!rf.part_motions.empty()) std::printf("part set %s\n", rf.part_motions.c_str());
        for (size_t i = 1; i < rf.sets.size(); i++) std::printf("         %s\n", rf.sets[i].c_str());
        if (ok) std::printf("%zu bones, %zu palette slots\n", sk.bones.size(), sk.inverse_bind.size());
        else std::printf("no skeleton: %s\n", e2.c_str());
    } else if (cmd == "readpacks" && argc - a > 2) {  // readpacks <LARECOMP_LOG_READS file> [from frame] [filter]: Z-A - the packs the game read (research)
        const TrinityFs &tf = g.trinity();
        std::vector<std::pair<uint64_t, uint32_t>> offs;
        for (uint32_t i = 0; i < tf.packs().size(); i++) offs.push_back({tf.pack_offset(i), i});
        std::sort(offs.begin(), offs.end());
        unsigned long long from = argc - a > 3 ? std::strtoull(argv[a + 3], nullptr, 10) : 0;
        const char *filt = argc - a > 4 ? argv[a + 4] : nullptr;
        if (std::string(argv[a + 2]) == "all") {  // (every pack's name)
            for (const std::string &pn : tf.packs()) if (!filt || pn.find(filt) != std::string::npos) std::printf("%s\n", pn.c_str());
            return 0;
        }
        std::FILE *f = std::fopen(argv[a + 2], "r");
        if (!f) { std::fprintf(stderr, "can't read %s\n", argv[a + 2]); return 1; }
        std::map<uint32_t, unsigned long long> first;
        unsigned long long off, size, frame, ms;
        while (std::fscanf(f, "%llx %llx %llu %llu", &off, &size, &frame, &ms) == 4) {
            if (frame < from) continue;
            auto it = std::upper_bound(offs.begin(), offs.end(), std::make_pair((uint64_t)off, UINT32_MAX));
            if (it == offs.begin()) continue;
            --it;
            if (off < it->first + tf.pack_size(it->second) && !first.count(it->second)) first[it->second] = frame;
        }
        std::fclose(f);
        g.names().load_list(names_default());
        g.refresh_names();
        std::vector<std::pair<unsigned long long, uint32_t>> order;
        for (auto &[p, fr] : first) order.push_back({fr, p});
        std::sort(order.begin(), order.end());
        for (auto &[fr, p] : order) {
            if (filt && tf.packs()[p].find(filt) == std::string::npos) continue;
            size_t n = 0;
            for (const TrinityEntryInfo &e : tf.files()) n += e.pack == p;
            std::printf("frame %6llu  %s (%zu files)\n", fr, tf.packs()[p].c_str(), n);
        }
    } else if (cmd == "palettes") {  // palettes [filter]: every skeleton's skinning palette offset (field 4) and joint count (research)
        const char *filt = argc - a > 2 ? argv[a + 2] : nullptr;
        std::map<int, std::set<int>> field_ids;
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        if (g.kind() == GameKind::ZA) g.follow_scenes();
        for (const FileRef &f : g.files()) {
            std::string n = g.display_name(f);
            if (n.size() < 6 || n.compare(n.size() - 6, 6, ".trskl") || (filt && n.find(filt) == std::string::npos)) continue;
            Bytes b;
            std::string e2;
            if (!g.read(f, b, e2)) continue;
            fb::Table t = fb::Table::root(fb::Buf{b.data(), b.size()});
            std::printf("%4u +%3u  %3u nodes  %s\n", t.scalar<uint32_t>(4), t.vec(2).count, t.vec(1).count, n.c_str());
            for (int vf : {1, 2, 3}) {  // (which fields the lists' tables use: shapes for the rig writers)
                fb::Vec v = t.vec((uint16_t)vf);
                for (uint32_t i = 0; v && i < v.count && v.fits(4); i++) {
                    fb::Table e = v.table(i);
                    for (uint16_t k = 0; k < 24; k++)
                        if (e.field_off(k)) field_ids[vf].insert(k);
                }
            }
        }
        for (auto &[vf, ids] : field_ids) {
            std::printf("list %d tables use fields:", vf);
            for (int k : ids) std::printf(" %d", k);
            std::printf("\n");
        }
    } else if (cmd == "lodjoints" && argc - a > 2) {  // lodjoints <model.trmdl>: each LOD's shapes - blend index range, influence list (research)
        ModelFile mf;
        if (!read_model_file(g, argv[a + 2], mf, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        for (const std::string &mp : mf.meshes) {
            MeshFile m;
            if (!read_mesh(g, mp, m, err)) { std::printf("%s: %s\n", mp.c_str(), err.c_str()); continue; }
            for (const Shape &s : m.shapes) {
                int lo = 1 << 30, hi = -1;
                if (const std::vector<float> *ji = s.find(7))
                    for (size_t v = 0; v < s.nverts; v++) for (int c = 0; c < 4; c++) if (s.find(8) && (*s.find(8))[v * 4 + c] > 0) lo = std::min(lo, (int)(*ji)[v * 4 + c]), hi = std::max(hi, (int)(*ji)[v * 4 + c]);
                std::string inf;
                for (size_t k = 0; k < s.influences.size() && k < 12; k++) inf += " " + std::to_string(s.influences[k].joint);
                std::printf("%s %s: %u verts, blend %d..%d, %zu influences:%s\n", mp.substr(mp.rfind('/') + 1).c_str(), s.name.c_str(), s.nverts, lo, hi, s.influences.size(), inf.c_str());
            }
        }
    } else if (cmd == "rigstats") {  // rigstats [max]: every Pokemon model's (and named model's) skeleton, joints, blend index formats
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        g.refresh_names();
        int max = argc - a > 2 ? std::atoi(argv[a + 2]) : 1 << 30;
        std::vector<std::pair<std::string, std::string>> todo;  // model, idle
        PokemonData &pd = pokemon_data();
        for (int sp : pd.species(g)) {
            NpcPart p;
            if (pd.part(g, sp, 0, p)) todo.emplace_back(p.model, p.idle);
        }
        for (const FileRef &f : g.files())
            if (f.path.size() > 6 && !f.path.compare(f.path.size() - 6, 6, ".trmdl")) todo.emplace_back(f.path, "");
        std::map<std::string, int> fmt_use, root_fields, node_fields, joint_fields, anim_root, track_fields;
        int n = 0, max_joints = 0, max_nodes = 0, max_index = 0, iks = 0;
        std::string max_joints_of, max_index_of;
        for (auto &[mp, idle] : todo) {
            if (n >= max) break;
            ModelFile mf;
            if (!read_model_file(g, mp, mf, err) || mf.skeleton.empty()) continue;
            Bytes sb;
            int si = g.find(fnv1a64(mf.skeleton));
            if (si < 0 || !g.read(g.files()[si], sb, err)) continue;
            n++;
            fb::Table r = fb::Table::root(fb::Buf{sb.data(), sb.size()});
            for (int k = 0; k < 8; k++) if (r.has(k)) root_fields[std::to_string(k)]++;
            if (r.vec(3).count && iks++ < 3) std::printf("field 3 entries: %s (%u)\n", mf.skeleton.c_str(), r.vec(3).count);
            fb::Vec nodes = r.vec(1), joints = r.vec(2);
            for (uint32_t i = 0; i < nodes.count; i++)
                for (int k = 0; k < 10; k++) if (nodes.table(i).has(k)) node_fields[std::to_string(k)]++;
            for (uint32_t i = 0; i < joints.count; i++)
                for (int k = 0; k < 6; k++) if (joints.table(i).has(k)) joint_fields[std::to_string(k)]++;
            if ((int)joints.count > max_joints) max_joints = (int)joints.count, max_joints_of = mp;
            max_nodes = std::max(max_nodes, (int)nodes.count);
            MeshFile m;
            if (read_mesh(g, mf.meshes[0], m, err))
                for (const Shape &s : m.shapes) {
                    for (const VAttr &va : s.attrs) if (va.kind == 7 || va.kind == 8) fmt_use[(va.kind == 7 ? "index fmt " : "weight fmt ") + std::to_string(va.format)]++;
                    if (const std::vector<float> *ji = s.find(7))
                        for (float x : *ji) if ((int)x > max_index) max_index = (int)x, max_index_of = mp;
                    fmt_use["influences " + std::string(s.influences.empty() ? "none" : "some")]++;
                }
            if (!m.msh.empty()) {
                fb::Table mr = fb::Table::root(fb::Buf{m.msh.data(), m.msh.size()});
                for (int k = 0; k < 8; k++) if (mr.has(k)) node_fields["msh root " + std::to_string(k)]++;
                fb::Vec shs = mr.vec(1);
                for (uint32_t i = 0; i < shs.count; i++) {
                    fb::Table sh = shs.table(i);
                    for (int k = 0; k < 20; k++) if (sh.has(k)) node_fields["shape " + std::to_string(k)]++;
                    for (int k : {5, 6, 7, 8, 11, 13, 14, 15, 16})
                        if (sh.has(k) && sh.vec(k).count) fmt_use["shape field " + std::to_string(k) + " non-empty"]++;
                    fb::Vec pts = sh.vec(4);
                    for (uint32_t q = 0; q < pts.count; q++) for (int k = 0; k < 8; k++) if (pts.table(q).has(k)) node_fields["part " + std::to_string(k)]++;
                    fb::Vec lays = sh.vec(3);
                    for (uint32_t q = 0; q < lays.count; q++) {
                        for (int k = 0; k < 6; k++) if (lays.table(q).has(k)) node_fields["layout " + std::to_string(k)]++;
                        fb::Vec at = lays.table(q).vec(0);
                        for (uint32_t z = 0; z < at.count; z++) for (int k = 0; k < 8; k++) if (at.table(z).has(k)) node_fields["attr " + std::to_string(k)]++;
                    }
                    fb::Vec inf = sh.vec(10);
                    for (uint32_t q = 0; q < inf.count; q++) for (int k = 0; k < 4; k++) if (inf.table(q).has(k)) node_fields["infl " + std::to_string(k)]++;
                }
            }
            Bytes ab;
            int ai = idle.empty() ? -1 : g.find(fnv1a64(idle));
            if (ai >= 0 && g.read(g.files()[ai], ab, err)) {
                fb::Table ar = fb::Table::root(fb::Buf{ab.data(), ab.size()});
                for (int k = 0; k < 8; k++) if (ar.has(k)) anim_root[std::to_string(k)]++;
                fb::Vec tr = ar.table(1).vec(0);
                for (uint32_t i = 0; i < tr.count; i++)
                    for (int k = 0; k < 10; k++) if (tr.table(i).has(k)) track_fields[std::to_string(k)]++;
                for (int k = 1; k < 6; k++) if (ar.table(1).has(k)) anim_root["anim." + std::to_string(k)]++;
                for (uint32_t i = 0; i < tr.count; i++)  // (channel kinds: s / r / t type)
                    for (int k : {1, 3, 5}) track_fields[std::string(k == 1 ? "s" : k == 3 ? "r" : "t") + "type" + std::to_string(tr.table(i).scalar<uint8_t>(k))]++;
            }
        }
        auto show = [](const char *what, const std::map<std::string, int> &m) {
            std::printf("%s:", what);
            for (auto &[k, c] : m) std::printf(" %s=%d", k.c_str(), c);
            std::printf("\n");
        };
        std::printf("%d skeletons, most joints %d (%s), most nodes %d, highest blend index %d (%s), %d with field 3 entries\n", n, max_joints,
                    max_joints_of.c_str(), max_nodes, max_index, max_index_of.c_str(), iks);
        show("root fields", root_fields), show("node fields", node_fields), show("joint fields", joint_fields);
        show("formats", fmt_use), show("idle root fields", anim_root), show("track fields", track_fields);
    } else if (cmd == "rig" && argc - a > 2) {  // rig <model.trmdl> [anim.tranm]: skeleton, skinning and a pose check
        g.names().load_list(g.kind() == GameKind::Arceus ? names_default_pla() : names_default());
        Model md;
        if (!load_model(g, argv[a + 2], md, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        Bytes sb;
        name_model_files(g, argv[a + 2]);
        if (argc - a > 3) g.names().add(argv[a + 3]), g.refresh_names();
        if (!load_model(g, argv[a + 2], md, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        int si = g.find(fnv1a64(md.skeleton));
        if (si < 0 || !g.read(g.files()[si], sb, err)) { std::fprintf(stderr, "no skeleton %s\n", md.skeleton.c_str()); return 1; }
        Skeleton sk;
        if (!sk.parse(sb, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::vector<float> world, skin;
        evaluate_pose(sk, nullptr, 0, world);
        skin_matrices(sk, world, skin);
        float worst = 0;
        for (size_t j = 0; j < sk.inverse_bind.size(); j++)
            for (int k = 0; k < 16; k++) worst = std::max(worst, std::fabs(skin[j * 16 + k] - (k % 5 == 0 ? 1.0f : 0.0f)));
        std::printf("%zu bones, %zu joints, %zu vertices (%s), rest pose vs bind matrices: max error %g\n", sk.bones.size(),
                    sk.inverse_bind.size(), md.pos.size() / 3, md.joints.empty() ? "not skinned" : "skinned", worst);
        {
            int jlo = 1 << 30, jhi = -1;
            for (size_t v = 0; v < md.joints.size(); v++)
                if (md.weights[v] > 0) jlo = std::min(jlo, (int)md.joints[v]), jhi = std::max(jhi, (int)md.joints[v]);
            if (jhi >= 0) std::printf("blend indices %d..%d\n", jlo, jhi);
            for (int j = std::max(jhi - 1, 0); j <= jhi; j++) {  // (the last joints' vertices: where they are - new bones)
                float lo[3] = {1e9, 1e9, 1e9}, hi[3] = {-1e9, -1e9, -1e9};
                int nv = 0;
                for (size_t v = 0; v < md.joints.size() / 4; v++)
                    if (md.joints[v * 4] == j && md.weights[v * 4] > 0.5f) {
                        nv++;
                        for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], md.pos[v * 3 + c]), hi[c] = std::max(hi[c], md.pos[v * 3 + c]);
                    }
                if (nv) std::printf("  joint %d (%s): %d vertices from %.3f %.3f %.3f to %.3f %.3f %.3f\n", j,
                                    j < (int)sk.joint_bone.size() && sk.joint_bone[j] >= 0 ? sk.bones[sk.joint_bone[j]].name.c_str() : "?", nv, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
            }
        }
        if (argc - a > 3) {
            Bytes ab;
            int ai = g.find(fnv1a64(argv[a + 3]));
            Animation an;
            if (ai < 0 || !g.read(g.files()[ai], ab, err) || !an.parse(ab, err)) { std::fprintf(stderr, "animation: %s\n", err.c_str()); return 1; }
            int matched = 0;
            for (const BoneTrack &t : an.tracks) matched += sk.find(t.bone) >= 0;
            std::printf("animation: %u frames at %u fps%s, %zu tracks (%d bones matched)\n", an.frames, an.fps, an.loops ? ", loops" : "",
                        an.tracks.size(), matched);
            std::vector<float> posed;  // (bones the first frame moves far from their rest place)
            float fr0 = getenv("RIG_FRAME") ? (float)atof(getenv("RIG_FRAME")) : 0;
            evaluate_pose(sk, &an, fr0, posed);
            std::vector<float> pskin;  // (the skinned vertex that moves furthest)
            skin_matrices(sk, posed, pskin);
            float far = 0;
            size_t farv = 0;
            for (size_t v = 0; v < md.joints.size() / 4; v++) {
                float P[3] = {0, 0, 0};
                for (int k = 0; k < 4; k++) {
                    float wt = md.weights[v * 4 + k];
                    const float *M = &pskin[md.joints[v * 4 + k] * 16], *p = &md.pos[v * 3];
                    for (int r = 0; r < 3; r++) P[r] += wt * (M[r] * p[0] + M[4 + r] * p[1] + M[8 + r] * p[2] + M[12 + r]);
                }
                float d = std::sqrt((P[0] - md.pos[v * 3]) * (P[0] - md.pos[v * 3]) + (P[1] - md.pos[v * 3 + 1]) * (P[1] - md.pos[v * 3 + 1]) +
                                    (P[2] - md.pos[v * 3 + 2]) * (P[2] - md.pos[v * 3 + 2]));
                if (d > far) far = d, farv = v;
            }
            if (!md.joints.empty())
                std::printf("furthest vertex %zu moved %.3f: joints %d %d %d %d weights %.3f %.3f %.3f %.3f\n", farv, far, md.joints[farv * 4],
                            md.joints[farv * 4 + 1], md.joints[farv * 4 + 2], md.joints[farv * 4 + 3], md.weights[farv * 4],
                            md.weights[farv * 4 + 1], md.weights[farv * 4 + 2], md.weights[farv * 4 + 3]);
            for (size_t b = 0; b < sk.bones.size(); b++) {
                float d = 0;
                for (int c = 12; c < 15; c++) d += (posed[b * 16 + c] - world[b * 16 + c]) * (posed[b * 16 + c] - world[b * 16 + c]);
                if (std::sqrt(d) > 0.05f)
                    std::printf("  %s moved %.3f: rest %.3f %.3f %.3f, frame 0 %.3f %.3f %.3f\n", sk.bones[b].name.c_str(), std::sqrt(d),
                                world[b * 16 + 12], world[b * 16 + 13], world[b * 16 + 14], posed[b * 16 + 12], posed[b * 16 + 13], posed[b * 16 + 14]);
            }
        }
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
        g.names().add(path), g.names().add(path.substr(0, path.rfind('.')) + ".bfbs");  // (named: a mod's copy is read)
        g.refresh_names();
        int fi = g.find(fnv1a64(path)), si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        const fb::Schema *own = si < 0 ? arceus_schema(path) : nullptr;  // (Arceus ships none: the editor's own)
        if (fi < 0 || (si < 0 && !own)) { std::fprintf(stderr, "no such file, or no schema for it\n"); return 1; }
        Bytes d, sb;
        fb::Schema sc;
        if (own) sc = *own;
        if (!g.read(g.files()[fi], d, err) || (!own && (!g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)))) {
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
    } else if (cmd == "docset" && argc - a > 4) {  // --mod <dir> docset <table> <path/in/it> <value>: by fb::Doc (made when absent: a rebuild)
        std::string path = argv[a + 2];
        g.names().add(path), g.refresh_names();
        int fi = g.find(fnv1a64(path)), si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        const fb::Schema *own = si < 0 ? arceus_schema(path) : nullptr;
        fb::Schema sc;
        Bytes d, sb;
        if (own) sc = *own;
        if (fi < 0 || (!own && si < 0) || !g.read(g.files()[fi], d, err) || (!own && (!g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)))) { std::fprintf(stderr, "no table: %s\n", err.c_str()); return 1; }
        fb::Doc doc;
        if (!doc.read(sc, d.data(), d.size(), err) || !doc.set_scalar(argv[a + 3], argv[a + 4])) { std::fprintf(stderr, "not set: %s\n", err.c_str()); return 1; }
        Bytes out = doc.write();
        if (!g.write_mod(g.files()[fi], out, err)) { std::fprintf(stderr, "not saved: %s\n", err.c_str()); return 1; }
        std::printf("%s = %s (%s: %zu -> %zu bytes)\n", argv[a + 3], argv[a + 4], doc.reshaped ? "rebuilt" : "in place", d.size(), out.size());
    } else if (cmd == "set" && argc - a > 4) {
        std::string path = argv[a + 2], field = argv[a + 3], value = argv[a + 4];
        g.names().add(path);
        g.refresh_names();
        int fi = g.find(fnv1a64(path)), si = g.find(fnv1a64(path.substr(0, path.rfind('.')) + ".bfbs"));
        const fb::Schema *own = si < 0 ? arceus_schema(path) : nullptr;  // (Arceus ships none: the editor's own)
        if (fi < 0 || (si < 0 && !own)) { std::fprintf(stderr, "no such file, or no schema for it\n"); return 1; }
        Bytes d, sb;
        fb::Schema sc;
        if (own) sc = *own;
        if (!g.read(g.files()[fi], d, err) || (!own && (!g.read(g.files()[si], sb, err) || !sc.parse(sb.data(), sb.size(), err)))) {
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
