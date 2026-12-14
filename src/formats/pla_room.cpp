#include "pla_room.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>

#include "../vfs/game.h"
#include "../vfs/gfpak.h"
#include "gltf.h"
#include "havokcol.h"
#include "hknav.h"
#include "importer.h"
#include "lightbake.h"
#include "message.h"

namespace ls {

static const float kPlaStudioDoor[3] = {9.763f, 1.974f, 9.93f};  // (the photo studio's way out; the player comes out 2.2 m along +x)

void pla_interior_offset(const PlaInteriorSpec &sp, float T[3]) {
    for (int q = 0; q < 3; q++) T[q] = kPlaStudioDoor[q] - sp.exit[q];
}

bool pla_interior_build(Game &g, const PlaInteriorSpec &sp, std::string &out_log, std::string &err) {
    auto P = [&](const char *fmt, ...) {
        va_list ap, ap2;
        va_start(ap, fmt);
        va_copy(ap2, ap);
        int n = std::vsnprintf(nullptr, 0, fmt, ap);
        va_end(ap);
        if (n > 0) {
            std::string b((size_t)n + 1, '\0');
            std::vsnprintf(b.data(), b.size(), fmt, ap2);
            b.resize((size_t)n);
            out_log += b;
        }
        va_end(ap2);
    };
    const std::string &area = sp.area, &glb = sp.model, colglb = sp.collision.empty() ? std::string("-") : sp.collision;
    const float *in = sp.in, *ex = sp.exit;
    const std::string &outside = sp.outside, &place = sp.place;
    const std::string tag = !sp.tag.empty() ? sp.tag : area.rfind("ha_", 0) == 0 ? area.substr(3) : area;
    const auto &movers = sp.movers;
    const auto &lputs = sp.lputs, &wmuls = sp.wmuls, &tsets = sp.tsets;
    const bool own_env = sp.own_env || !lputs.empty() || !wmuls.empty() || !tsets.empty();
    const float tile_size = sp.tiles;
    const std::string &bake_file = sp.bake_file;
    const bool navrect_only = sp.navrect, stair_ramps = sp.ramps;
    const NavAgent &ag = sp.agent;
    const std::string &navobj = sp.navobj;
    const PlaBeam &beam = sp.beam;
    const std::string copy = "ha_area00_s09", base = "bin/field/model/pack/room_area00_s09.trmdl";
    const float *door = kPlaStudioDoor;
    const float T[3] = {door[0] - ex[0], door[1] - ex[1], door[2] - ex[2]};
    auto fail = [&](const std::string &what) { err = what + ": " + err; return false; };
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
    float mlo[3] = {1e30f, 1e30f, 1e30f}, mhi[3] = {-1e30f, -1e30f, -1e30f};  // (the model's bounds, before the import takes its prims: the sky's)
    for (const ImportPrim &pr : msc.prims)
        for (size_t v = 0; v + 2 < pr.pos.size(); v += 3)
            for (int q = 0; q < 3; q++) mlo[q] = std::min(mlo[q], pr.pos[v + q]), mhi[q] = std::max(mhi[q], pr.pos[v + q]);
    InteriorModel im;
    InteriorTextures itx;
    if (!bake_file.empty() || sp.bake.type == Json::Obj) {  // (the room's light baked: one material on the light map atlas, the light in its AO map)
        Bytes jb;
        Json bj = sp.bake;
        BakeSettings bs;
        std::string blog;
        if (!bake_file.empty() && (!read_file(bake_file, jb) || !Json::parse(std::string(jb.begin(), jb.end()), bj, err))) { if (err.empty()) err = "can't read " + bake_file; return fail("bake"); }
        const Json &bk = bj.has("bake") ? bj["bake"] : bj;
        // (light beams - lz_beam* materials - out of the bake: see-through glowing cones neither get light baked into them nor
        // cast its shadows; back afterwards with their own materials for pla_beam_prepare)
        std::vector<ImportPrim> beams, rest;
        for (ImportPrim &pr : msc.prims) (pr.material.rfind("lz_beam", 0) == 0 ? beams : rest).push_back(std::move(pr));
        msc.prims = std::move(rest);
        if (!bake_settings_from_json(bk, bs, err) ||
            !pla_bake_room(msc, bs, itx, blog, err, (float)bk["ao_floor"].number(0.08), bk["into"].string() == "colour"))
            return fail("bake");
        if (!beams.empty()) blog += "  " + std::to_string(beams.size()) + " light beam part" + (beams.size() == 1 ? "" : "s") + " left out of the bake\n";
        for (ImportPrim &pr : beams) msc.prims.push_back(std::move(pr));
        P("%s", blog.c_str());
    }
    if (size_t nb = pla_beam_prepare(msc, itx, beam)) P("  %zu light beam material%s (copies of room_area00_s09_03, blended, glowing)\n", nb, nb == 1 ? "" : "s");
    if (tile_size > 0) {  // (a big map: its triangles cut into tiles, each a model of its own - the game leaves out what's off screen)
        size_t nt = split_tiles(msc, tile_size, false);
        itx.group_by_mesh = true;
        P("  tiles: %.0f m, %zu tiles\n", tile_size, nt);
    }
    if (!za_interior_model(g, base, &msc, tag, im, err, nullptr, nullptr, 64, itx)) return fail("model");
    pla_beam_finish(im.files, beam);
    P("%s", im.log.c_str());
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
        if (cells) P("  stair ramps: %d grid cells lifted (%zu triangles added to the collision)\n", cells, rp.size() / 9);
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
    P("  %s: %zu triangles, %zu sections\n", colpath.c_str(), hkcol_triangles(hc).size(), hc.sections.size());
    // 3. the model's row, a placement of it, a place name box
    Bytes tab;
    std::string log;
    int fi = g.find(kPlaModelTable);
    for (size_t mi = 0; mi < mnames.size(); mi++) {  // (a row each; the room's collision is the first's, the others get a stand-in)
        log.clear();
        fi = g.find(kPlaModelTable);
        if (!pla_model_add(g, mnames[mi], "room_area00_s09", tab, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], tab, err)) return fail("model row");
        if (mi == 0 || mnames.size() < 4) P("%s", log.c_str());
        if (mi && !pla_stand_in_col(mnames[mi])) return fail("tile collision");
    }
    if (mnames.size() > 1) P("  %zu models (rows, placements; collision on the first)\n", mnames.size());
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
        P("%s", wm.log.c_str());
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
        P("  %s: %zu water surface triangles (%s)\n", wpath.c_str(), wtris.size(), wsurf[0].c_str());
    }
    if (!wname.empty()) {
        log.clear();
        fi = g.find(kPlaModelTable);
        if (!pla_model_add(g, wname, "ground_area01_s01_water01", tab, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], tab, err))
            return fail("water model row");
        P("%s", log.c_str());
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
        P("%s", log.c_str());
        PlaBgPart mp = parts[0];
        mp.model = mname, mp.water = false;
        for (int q = 0; q < 3; q++) mp.pos[q] = T[q] + movers[i].pos[q];
        parts.push_back(mp);
        P("  mover %s: turning %.1f degrees a second round its pivot at %.2f %.2f %.2f\n", mname.c_str(), movers[i].mm.speed,
                    mp.pos[0], mp.pos[1], mp.pos[2]);
    }
    // 6b. a sky of its own (formats/skybox.h): a box round the room (the model's bounds, its frame) with an unlit copy of a Pokemon
    // material, its model row a copy of the room's, a stand-in collision, a bg_parts entry where the room stands
    if (sp.skybox.type == Json::Obj) {
        std::vector<InteriorModel> skms;
        std::string slog, change;
        if (!za_sky_models(g, sp.skybox, sp.sky_dir, base, tag, "", mlo, mhi, ex[1], skms, change, slog, err) || skms.size() != 1) return fail("skybox");
        InteriorModel &skm = skms[0];
        P("%s", slog.c_str());
        for (auto &[path, data] : skm.files)
            if (!g.put_mod_file(base, path, data, err)) return fail(path);
        std::string sname = skm.trmdl.substr(skm.trmdl.rfind('/') + 1);
        sname = sname.substr(0, sname.size() - 6);
        if (!pla_stand_in_col(sname)) return fail("sky collision");
        log.clear();
        fi = g.find(kPlaModelTable);
        if (!pla_model_add(g, sname, "room_area00_s09", tab, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], tab, err)) return fail("sky model row");
        P("%s", log.c_str());
        PlaBgPart kp = parts[0];
        kp.model = sname, kp.water = false;
        parts.push_back(kp);
    }
    if (!pla_bg_parts(g, sdir + "bg_parts/bg_parts.bin", parts, bp, err)) return fail("bg_parts");
    g.names().add(pdir + "bg_parts/bg_parts.bin"), g.refresh_names();
    if (!g.put_mod_file(sdir + "bg_parts/bg_parts.bin", pdir + "bg_parts/bg_parts.bin", bp, err)) return fail("bg_parts");
    P("  %s: %s%s at %.2f %.2f %.2f\n", (pdir + "bg_parts/bg_parts.bin").c_str(), model.c_str(), wname.empty() ? "" : (" + " + wname).c_str(), T[0], T[1], T[2]);
    std::map<int, std::string> fields = {{11, pdir + "bg_parts/bg_parts.bin"}, {19, "bin/field/terrain/" + area + "/navmesh/navmesh.trnm"}};
    // 7. its own light (an env set: bin/field/env/<set>/ area.trlgt, light_time_table.bin, light_weather_table.bin, probes - in
    // light.gfpak: every one of them, a set missing light_time_table.bin crashed the area's loading - named by the
    // area row's field 21; the game lays area.trlgt over env/common/common.trlgt, the time of day's): the studio's set copied,
    // values put into its area.trlgt (fog=, light=), its weather table's multipliers set for every weather (weather=)
    if (own_env) {
        std::string from = "bin/field/env/" + (sp.env_from.empty() ? copy : sp.env_from) + "/", to = "bin/field/env/" + area + "/";
        for (const char *f : {"area.trlgt", "light_time_table.bin", "light_weather_table.bin", "probemain_diffuse.bntx", "probemain_specular.bntx"}) {
            Bytes eb;
            int efi = g.find(fnv1a64(from + f));
            if (efi < 0 || !g.read_original(g.files()[(size_t)efi], eb, err)) { if (err.empty()) err = "no " + from + f; return fail("env set"); }
            if (!std::strcmp(f, "area.trlgt") && !lputs.empty() && !za_light_put(eb, lputs, err)) return fail("env set light");
            if (!std::strcmp(f, "light_time_table.bin"))
                for (const LightPut &w : tsets) {
                    int n = pla_weather_mul(eb, w.group, w.param, w.v);
                    if (n <= 0) { err = w.group + "/" + w.param + ": not in the time table"; return fail("env set time"); }
                    P("  time table %s/%s: %d values\n", w.group.c_str(), w.param.c_str(), n);
                }
            if (!std::strcmp(f, "light_weather_table.bin"))
                for (const LightPut &w : wmuls) {
                    int n = pla_weather_mul(eb, w.group, w.param, w.v);
                    if (n <= 0) { err = w.group + "/" + w.param + ": not in the weather table"; return fail("env set weather"); }
                    P("  weather table %s/%s: %d values\n", w.group.c_str(), w.param.c_str(), n);
                }
            g.names().add(to + f), g.refresh_names();
            if (!g.put_mod_file(from + f, to + f, eb, err)) return fail(to + f);
        }
        fields[21] = area;
        P("  env set %s (a copy of %s's)%s\n", to.c_str(), (sp.env_from.empty() ? copy : sp.env_from).c_str(), lputs.empty() ? "" : (", " + std::to_string(lputs.size()) + " values put").c_str());
    }
    // (the studio's own people, photo spots, events, cameras and limit walls left out: empty files of the area's own)
    for (auto &[f, rel] : kPlaEmptied) {
        Bytes eb;
        if (!pla_placement_empty(g, sdir + rel, eb, err)) return fail(sdir + rel);
        g.names().add(pdir + rel), g.refresh_names();
        if (!g.put_mod_file(sdir + rel, pdir + rel, eb, err)) return fail(pdir + rel);
        fields[f] = pdir + rel;
    }
    P("  %zu placement files of its own, empty (npc, pos, events, area walls...)\n", kPlaEmptied.size());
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
        P("  place name %s: \"%s\" over %.0f x %.0f x %.0f m\n", label.c_str(), place.c_str(), sz[0], sz[1], sz[2]);
    }
    // 4. the area row (+ its terrain pack: navmesh), the doors
    PlaAreaSpec as;
    as.name = area, as.copy_of = copy, as.strings = fields;
    {   // (its bounds - the player is kept inside them: the room's, 1 m bigger)
        float blo[3] = {1e30f, 1e30f, 1e30f}, bhi[3] = {-1e30f, -1e30f, -1e30f};
        for (auto &t : tris) for (auto &v : t.p) for (int q = 0; q < 3; q++) blo[q] = std::min(blo[q], v[q] + T[q]), bhi[q] = std::max(bhi[q], v[q] + T[q]);
        as.box = true;
        for (int q = 0; q < 3; q++) as.box_pos[q] = blo[q] - 1, as.box_size[q] = bhi[q] + 1;
        P("  bounds %.1f %.1f %.1f .. %.1f %.1f %.1f\n", as.box_pos[0], as.box_pos[1], as.box_pos[2], as.box_size[0], as.box_size[1], as.box_size[2]);
    }
    Bytes at;
    log.clear();
    fi = g.find(kPlaAreaTable);
    if (!pla_area_add(g, as, at, log, err) || fi < 0 || !g.write_mod(g.files()[(size_t)fi], at, err)) return fail("area row");
    P("%s", log.c_str());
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
        P("  %s", navlog.c_str());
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
    if (!g.mod().empty()) {  // (maps.ini: where to stand outside its door - the recomp's runtime/savefix.c moves a save made inside
        // the area there when the mod is gone; 2.2 m in front of the door, as the game puts you coming out, facing away from it)
        InteriorDoor md;
        md.to_map = area, md.pos[0] = in[0], md.pos[1] = in[1], md.pos[2] = in[2], md.yaw = in[3] + 180.f;
        md.exit_point[0] = 0, md.exit_point[1] = 0, md.exit_point[2] = 2.2f;
        if (md.yaw > 180.f) md.yaw -= 360.f;
        if (!maps_ini_set(g.mod() + "/../maps.ini", md, outside, err)) return fail("maps.ini");
        log += "  maps.ini: " + area + " = " + outside + " (outside its door)\n";
    }
    P("%s  %s: its navmesh (%s), %.1f..%.1f x %.1f..%.1f z\ninterior %s done\n", log.c_str(), tn.c_str(), navrect_only ? "one rectangle" : "generated",
                flo[0], fhi[0], flo[2], fhi[2], area.c_str());
    return true;
}

}  // namespace ls

namespace ls {

bool pla_place_build(Game &g, const std::string &area, std::vector<PlaPlaceSpec> specs, bool new_items, std::string &log, std::string &err) {
    if (specs.empty()) return true;
    for (PlaPlaceSpec &p : specs)
        if (p.item_object) {  // (an item: the item object row that gives it - the game's, or one of its own and its registry row)
            uint64_t key;
            Bytes t2, t3;
            if (!pla_item_object(g, (int)p.item_object, key, t2, log, err, new_items, &t3)) return false;
            if (!t2.empty()) {
                int fi = g.find(kPlaItemObjects);
                if (fi < 0 || !g.write_mod(g.files()[(size_t)fi], t2, err)) { err = "item objects: " + err; return false; }
            }
            if (!t3.empty()) {
                int fi = g.find(kPlaItemRegistry);
                if (fi < 0 || !g.write_mod(g.files()[(size_t)fi], t3, err)) { err = "item object registry: " + err; return false; }
            }
            p.item_object = key;
        }
    Bytes out;
    std::string path = "bin/field/param/placement/" + area + "/" + specs[0].kind + "/" + specs[0].kind + ".bin";
    g.names().add(path), g.refresh_names();
    if (!pla_place_add(g, area, specs, out, log, err) || !g.put_mod_file(path, path, out, err)) return false;
    log += "  " + path + " (" + std::to_string(out.size()) + " bytes)\n";
    return true;
}

namespace {
void rd3(const Json &j, float *v) { for (size_t k = 0; k < 3 && k < j.size(); k++) v[k] = (float)j[k].number(); }
// {"Group/Param": [v...] | v} -> puts (light: group also as its type - za_light_put's area.trlgt groups)
bool puts_of(const Json &j, bool typed, std::vector<LightPut> &out, std::string &err) {
    for (const auto &[k, v] : j.obj) {
        size_t sl = k.find('/');
        if (sl == std::string::npos) { err = "\"" + k + "\": Group/Param"; return false; }
        LightPut lp{k.substr(0, sl), typed ? k.substr(0, sl) : "", k.substr(sl + 1), {}};
        if (v.type == Json::Arr) for (size_t i = 0; i < v.size(); i++) lp.v.push_back((float)v[i].number());
        else lp.v.push_back((float)v.number());
        out.push_back(lp);
    }
    return true;
}
}  // namespace

bool pla_room_build(Game &g, const Json &room, const std::string &dir, std::string &log, std::string &err) {
    auto file = [&](const std::string &f) { return f.empty() || f == "-" || f[0] == '/' ? f : dir + "/" + f; };
    PlaInteriorSpec sp;
    sp.area = room["area"].string();
    if (sp.area.empty()) { err = "the room file has no \"area\""; return false; }
    sp.model = file(room["model"].string());
    if (sp.model.empty()) { err = "the room file has no \"model\""; return false; }
    sp.collision = room.has("collision") && !room["collision"].string().empty() ? file(room["collision"].string()) : "-";
    sp.place = room["name"].string();
    const Json &d = room["door"];
    if (d.has("outside")) sp.outside = d["outside"].string();
    rd3(d["pos"], sp.in), sp.in[3] = (float)d["yaw"].number();
    rd3(room["exit"], sp.exit);
    sp.tiles = (float)room["tiles"].number(0);
    sp.own_env = room["env"].b;
    sp.env_from = room["env_from"].string();
    if (!sp.env_from.empty()) sp.own_env = true;
    if (room["fog"].type == Json::Obj) {  // (the env set's time table: the distance fog at every time of day)
        const Json &f = room["fog"];
        sp.tsets.push_back({"Gradation", "", "DepthGradNear", {(float)f["near"].number(4)}});
        sp.tsets.push_back({"Gradation", "", "DepthGradFar", {(float)f["far"].number(45)}});
        if (f["color"].size() >= 3) {
            float c[3];
            rd3(f["color"], c);
            sp.tsets.push_back({"Gradation", "", "DepthGradColor", {c[0], c[1], c[2], 1}});
        }
    }
    if (room["sky"].size() >= 3) {  // (an overcast sky: the time table's sky and cloud colours)
        float c[3];
        rd3(room["sky"], c);
        for (const char *n : {"SkyColor0", "SkyColor1", "SkyColor2", "SkyColor3", "CloudColor"}) sp.tsets.push_back({"Sky", "", n, {c[0], c[1], c[2], 1}});
    }
    if (!puts_of(room["time"], false, sp.tsets, err) || !puts_of(room["light"], true, sp.lputs, err) || !puts_of(room["weather"], false, sp.wmuls, err))
        return false;
    for (size_t i = 0; i < room["movers"].size(); i++) {
        const Json &m = room["movers"][i];
        PlaMoverSpec mv;
        mv.file = file(m["model"].string());
        rd3(m["pos"], mv.pos);
        std::string ax = m["axis"].string();
        if (m["axis"].size() >= 3) rd3(m["axis"], mv.mm.axis);
        else mv.mm.axis[0] = ax == "x", mv.mm.axis[1] = ax.empty() || ax == "y", mv.mm.axis[2] = ax == "z";
        mv.mm.speed = (float)m["speed"].number(30);
        sp.movers.push_back(mv);
    }
    if (room["skybox"].type == Json::Obj) {
        sp.skybox = room["skybox"], sp.sky_dir = dir;
        // (the sky stands in the area's depth gradation like everything else - the photo studio's set left it a flat teal at any distance
        // (420 m = 1500 m; near / far pushed to 20 / 40 km changed nothing), checked in game: DepthGradColor's alpha is its strength -
        // 0 and the picture shows clean. Without a "fog" of the room's own it's 0 - "fog": "keep" keeps the set's, "off" always)
        const std::string sf = room["skybox"]["fog"].type == Json::Str ? room["skybox"]["fog"].string() : "auto";
        if (sf == "off" || (sf == "auto" && room["fog"].type != Json::Obj))
            sp.tsets.push_back({"Gradation", "", "DepthGradColor", {0.5f, 0.6f, 0.65f, 0}});
    }
    if (room["beam"].type == Json::Obj) {
        const Json &b = room["beam"];
        if (b["color"].size() >= 3) rd3(b["color"], sp.beam.color);
        sp.beam.glow = (float)b["glow"].number(sp.beam.glow), sp.beam.opacity = (float)b["opacity"].number(sp.beam.opacity);
    }
    if (room["bake"].type == Json::Obj) sp.bake = room["bake"];
    sp.navrect = room["navmesh"].string() == "rect";
    if (room.has("ramps")) sp.ramps = room["ramps"].b;
    log += "Arceus room " + sp.area + ":\n";
    if (!pla_interior_build(g, sp, log, err)) return false;
    const bool new_items = room["new_items"].b;
    const std::string tag = sp.area.rfind("ha_", 0) == 0 ? sp.area.substr(3) : sp.area;
    // item spots in the room (its own item file is empty: the first is a copy of the Fieldlands' item spot 001), its frame
    if (room["items"].size()) {
        float T[3];
        pla_interior_offset(sp, T);
        std::vector<PlaPlaceSpec> specs;
        for (size_t i = 0; i < room["items"].size(); i++) {
            const Json &it = room["items"][i];
            PlaPlaceSpec p;
            p.kind = "item", p.name = tag + "_item" + std::to_string(i + 1), p.copy_of = "001", p.from = "ha_area01";
            rd3(it["pos"], p.pos);
            for (int q = 0; q < 3; q++) p.pos[q] += T[q];
            if (it.has("yaw")) p.yaw = (float)it["yaw"].number(), p.has_yaw = true;
            p.item_object = (uint64_t)it["item"].integer(1613);
            specs.push_back(p);
        }
        if (!pla_place_build(g, sp.area, specs, new_items, log, err)) { err = "items: " + err; return false; }
    }
    // placements in the game's own areas (their frame): one file per area and kind
    std::map<std::pair<std::string, std::string>, std::vector<PlaPlaceSpec>> groups;
    for (size_t i = 0; i < room["placements"].size(); i++) {
        const Json &pj = room["placements"][i];
        PlaPlaceSpec p;
        p.kind = pj["kind"].string();
        std::string a = pj["area"].string();
        if (p.kind.empty() || a.empty()) { err = "placement " + std::to_string(i + 1) + ": needs area and kind"; return false; }
        p.copy_of = pj["copy_of"].string() == "-" ? "" : pj["copy_of"].string(), p.from = pj["from"].string();
        p.name = pj.has("name") ? pj["name"].string() : "lz_" + tag + "_" + std::to_string(i + 1);
        rd3(pj["pos"], p.pos);
        if (pj.has("yaw")) p.yaw = (float)pj["yaw"].number(), p.has_yaw = true;
        p.item_object = (uint64_t)pj["item"].integer(0);
        groups[{a, p.kind}].push_back(p);
    }
    for (auto &[k, specs] : groups) {
        // (one copy source a file: pla_place_add copies the others from the first when its file was empty)
        if (!pla_place_build(g, k.first, specs, new_items, log, err)) { err = k.first + " " + k.second + ": " + err; return false; }
    }
    return true;
}

}  // namespace ls
