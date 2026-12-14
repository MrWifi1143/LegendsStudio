#include "roompanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "../core/json.h"
#include "../formats/gltf.h"
#include "../formats/interior.h"
#include "../formats/model.h"
#include "../formats/npc.h"
#include "../formats/message.h"
#include "../formats/pla_areas.h"
#include "../formats/pla_room.h"
#include "../formats/skybox.h"
#include "gl.h"
#include "imgui.h"

namespace fs = std::filesystem;

namespace ls {

namespace {

struct RDoor { std::string name, to_map, to_door, model, scene, copy_of; float pos[3] = {0, 0, 0}, yaw = 0; };
struct RBox { float lo[3] = {0, 0, 0}, hi[3] = {1, 1, 1}; };
struct RProp { std::string model; float pos[3] = {0, 0, 0}, yaw = 0, scale = 1; bool solid = true; };
struct RNpc { float pos[3] = {0, 0, 0}, yaw = 0; std::string look = "npc_main_t1_i003_001", lines; };
struct RItem { float pos[3] = {0, 0, 0}; int item = 17; };
struct RPoke { float pos[3] = {0, 0, 0}, yaw = 0; int species = 25, level = 5, count = 1; };

struct RLight { int type = 0; float pos[3] = {0, 3.5f, 0}, dir[3] = {0, -1, 0}, color[3] = {1, 0.9f, 0.75f}, intensity = 9, radius = 0.15f; };  // (0 point, 1 spot, 2 sun)
struct RBake {
    std::vector<RLight> lights;
    float sky[3] = {0, 0, 0}, density = 12, exposure = 1;
    int bounces = 3, samples = 256;
    Json rest;  // (the room file's other bake keys, kept as they are: emissive_materials, focus, previews...)
};

// a sky of the map's own (the room file's "skybox", formats/skybox.h): a panorama or six faces, unlit on a box round the map
struct RSky {
    bool on = false;
    int kind = 0;                 // 0 a panorama (one picture), 1 six faces
    std::string image, faces[6];  // (files beside the room file, or absolute)
    int layout = 0;               // six faces: 0 Source / GMod (rt lf bk ft up dn), 1 cubemap (px nx py ny pz nz)
    float brightness = 1, yaw = 0, distance = 0, exposure = 1, saturation = 1;
    bool game_sky = false;
    int fog = 0;                  // 0 auto (the game's fog off unless the room has its own), 1 keep, 2 off
    // the time of day ("change"): 0 one picture all day, 1 lit by the game's light (the night picture glowing through), 2 Z-A: day and
    // night pictures swapped by the game's clock (the room's script)
    int change = 0;
    std::string night;            // (the night picture: a panorama)
    float night_brightness = 1;
    Json rest;                    // (other keys of the file's "skybox", kept)
};
const char *kSkySides[2][6] = {{"rt", "lf", "ft", "bk", "up", "dn"}, {"px", "nx", "nz", "pz", "py", "ny"}};
const char *kSkySideNames[6] = {"east (+x)", "west (-x)", "south (+z)", "north (-z)", "up", "down"};

// an item ball out in the game's own maps (Lumiose by default: za_add_items, the CLI's itemadd)
struct ROpenItem {
    int item = 17;
    float pos[3] = {0, 0, 0}, yaw = 0;
    std::string scene;  // (empty: Lumiose's map change gimmick scene)
};

struct Room {
    std::string map = "t1_lzroom", model, name = "My Room", copy = "t1_i003", music, ambience, weather, time;
    bool outdoor = false, navmesh = true, minimap = true, sky = false, light = false, bake = false;
    RSky skybox;
    RBake bk;
    float brightness = 1, tint[3] = {1, 1, 1};
    std::vector<RBox> boxes;
    RDoor exit;
    std::vector<RDoor> doors, entrances;
    std::vector<RProp> props;
    std::vector<RNpc> npcs;
    std::vector<RItem> items;
    std::vector<RPoke> pokemon;
    std::vector<ROpenItem> open_items;  // (item balls in the game's own maps: the room file's "open_items")
};

const char *kDoor = "field/model/t1/t1_i/t1_i001/t1_i001_elevatordoor.trmdl";
const char *kLumioseDoors = "world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn";

std::string q(const std::string &s) { return json_escape(s); }  // (quoted)
std::string f3(const float *v) { char b[96]; std::snprintf(b, sizeof b, "[%.3f, %.3f, %.3f]", v[0], v[1], v[2]); return b; }
std::string fl(float v) { char b[32]; std::snprintf(b, sizeof b, "%.3f", v); return b; }
void rd3(const Json &j, float *v) { for (size_t k = 0; k < 3 && k < j.size(); k++) v[k] = (float)j[k].number(); }
std::string json_text(const Json &j);
std::string sky_json(const RSky &k) {
    std::string s = "{";
    if (k.kind == 0) s += "\"image\": " + json_escape(k.image);
    else {
        s += "\"faces\": {";
        for (int i = 0; i < 6; i++) s += std::string(i ? ", " : "") + json_escape(kSkySides[k.layout][i]) + ": " + json_escape(k.faces[i]);
        s += "}";
    }
    s += ", \"brightness\": " + fl(k.brightness);
    if (k.yaw != 0) s += ", \"yaw\": " + fl(k.yaw);
    if (k.distance > 0) s += ", \"distance\": " + fl(k.distance);
    if (k.exposure != 1) s += ", \"exposure\": " + fl(k.exposure);
    if (k.saturation != 1) s += ", \"saturation\": " + fl(k.saturation);
    if (k.game_sky) s += ", \"game_sky\": true";
    if (k.fog) s += std::string(", \"fog\": ") + (k.fog == 1 ? "\"keep\"" : "\"off\"");
    if (k.change || !k.night.empty()) s += std::string(", \"change\": ") + (k.change == 1 ? "\"light\"" : k.change == 2 ? "\"script\"" : "\"none\"");
    if (!k.night.empty()) {
        s += ", \"night\": {\"image\": " + json_escape(k.night);
        if (k.night_brightness != 1) s += ", \"brightness\": " + fl(k.night_brightness);
        s += "}";
    }
    for (auto &[key, v] : k.rest.obj) s += ", " + json_escape(key) + ": " + json_text(v);
    return s + "}";
}
RSky sky_of(const Json &j, bool za) {
    RSky k;
    if (j.type != Json::Obj) return k;
    k.on = true;
    if (j["image"].type == Json::Str) k.kind = 0, k.image = j["image"].string();
    else if (j["faces"].type == Json::Obj || j["faces"].type == Json::Arr) {
        k.kind = 1;
        const Json &f = j["faces"];
        static const int from_list[6] = {0, 1, 4, 5, 3, 2};  // (a list: px nx py ny pz nz)
        if (f.type == Json::Arr) { k.layout = 1; for (size_t i = 0; i < 6 && i < f.size(); i++) k.faces[from_list[i]] = f[i].string(); }
        else {
            k.layout = f.has("px") || f.has("nx") || f.has("pz") || f.has("right") ? 1 : 0;
            static const char *alias[6] = {"right", "left", "back", "front", "top", "bottom"};
            for (int i = 0; i < 6; i++) k.faces[i] = f.has(kSkySides[k.layout][i]) ? f[kSkySides[k.layout][i]].string() : k.layout ? f[alias[i]].string() : "";
        }
    }
    k.brightness = (float)j["brightness"].number(1), k.yaw = (float)j["yaw"].number(0), k.distance = (float)j["distance"].number(0);
    k.exposure = (float)j["exposure"].number(1), k.saturation = (float)j["saturation"].number(1), k.game_sky = j["game_sky"].b;
    k.fog = j["fog"].string() == "keep" ? 1 : j["fog"].string() == "off" ? 2 : 0;
    // (a night panorama is edited here; a night of six faces - or any other night - is kept as it is)
    const Json &nj = j["night"];
    const bool night_here = nj.type == Json::Obj && nj["image"].type == Json::Str && nj.size() <= 2 && (nj.size() == 1 || nj.has("brightness"));
    if (night_here) k.night = nj["image"].string(), k.night_brightness = (float)nj["brightness"].number(1);
    const std::string ch = j["change"].string();
    k.change = ch == "light" ? 1 : ch == "script" ? 2 : ch == "none" ? 0 : nj.type == Json::Obj ? (za ? 2 : 1) : 0;  // (as the builder: Z-A swapped)
    k.rest.type = Json::Obj;
    for (auto &[key, v] : j.obj)
        if (key != "image" && key != "faces" && key != "brightness" && key != "yaw" && key != "distance" && key != "exposure" && key != "game_sky" &&
            key != "saturation" && key != "fog" && key != "change" && !(key == "night" && night_here))
            k.rest.obj.emplace_back(key, v);
    return k;
}
std::string json_text(const Json &j) {  // (a value written back as JSON)
    switch (j.type) {
    case Json::Bool: return j.b ? "true" : "false";
    case Json::Num: { char b[40]; std::snprintf(b, sizeof b, "%.6g", j.num); return b; }
    case Json::Str: return q(j.str);
    case Json::Arr: { std::string s = "["; for (size_t i = 0; i < j.arr.size(); i++) s += (i ? ", " : "") + json_text(j.arr[i]); return s + "]"; }
    case Json::Obj: { std::string s = "{"; for (size_t i = 0; i < j.obj.size(); i++) s += (i ? ", " : "") + q(j.obj[i].first) + ": " + json_text(j.obj[i].second); return s + "}"; }
    default: return "null";
    }
}
std::string bake_json(const RBake &b) {
    static const char *types[] = {"point", "spot", "sun"};
    std::string s = "{\"lights\": [";
    for (size_t i = 0; i < b.lights.size(); i++) {
        const RLight &l = b.lights[i];
        s += std::string(i ? ",\n    " : "\n    ") + "{\"type\": \"" + types[l.type] + "\"";
        if (l.type != 2) s += ", \"pos\": " + f3(l.pos);
        if (l.type != 0) s += ", \"dir\": " + f3(l.dir);
        s += ", \"color\": " + f3(l.color) + ", \"intensity\": " + fl(l.intensity) + ", \"radius\": " + fl(l.radius) + "}";
    }
    s += "],\n    \"sky\": " + f3(b.sky) + ", \"density\": " + fl(b.density) + ", \"exposure\": " + fl(b.exposure) +
         ", \"bounces\": " + std::to_string(b.bounces) + ", \"samples\": " + std::to_string(b.samples);
    for (const auto &[k, v] : b.rest.obj) s += ", " + q(k) + ": " + json_text(v);
    return s + "}";
}
RBake bake_of(const Json &j) {
    RBake b;
    for (size_t i = 0; i < j["lights"].size(); i++) {
        const Json &l = j["lights"][i];
        RLight x;
        std::string t = l["type"].string();
        x.type = t == "spot" ? 1 : t == "sun" ? 2 : 0;
        rd3(l["pos"], x.pos), rd3(l["dir"], x.dir);
        if (l.has("color")) rd3(l["color"], x.color);
        x.intensity = (float)l["intensity"].number(x.type == 2 ? 1 : 9), x.radius = (float)l["radius"].number(x.type == 2 ? 0.5f : 0.15f);
        b.lights.push_back(x);
    }
    rd3(j["sky"], b.sky);
    b.density = (float)j["density"].number(12), b.exposure = (float)j["exposure"].number(1);
    b.bounces = j["bounces"].integer(3), b.samples = j["samples"].integer(256);
    b.rest.type = Json::Obj;
    for (const auto &[k, v] : j.obj)
        if (k != "lights" && k != "sky" && k != "density" && k != "exposure" && k != "bounces" && k != "samples") b.rest.obj.emplace_back(k, v);
    return b;
}

std::string door_json(const RDoor &d, bool entrance) {
    std::string s = "{\"name\": " + q(d.name) + ", \"pos\": " + f3(d.pos) + ", \"yaw\": " + fl(d.yaw);
    if (entrance) s += ", \"scene\": " + q(d.scene) + (d.copy_of.empty() ? "" : ", \"copy_of\": " + q(d.copy_of));
    else s += ", \"to_map\": " + q(d.to_map) + ", \"to_door\": " + q(d.to_door);
    if (!d.model.empty()) s += ", \"model\": " + q(d.model);
    return s + "}";
}
RDoor door_of(const Json &j) {
    RDoor d;
    d.name = j["name"].string(), d.to_map = j["to_map"].string(), d.to_door = j["to_door"].string(), d.model = j["model"].string();
    d.scene = j["scene"].string(), d.copy_of = j["copy_of"].string(), d.yaw = (float)j["yaw"].number();
    rd3(j["pos"], d.pos);
    return d;
}

std::string to_json(const Room &r) {
    std::string s = "{\n  \"map\": " + q(r.map) + ",\n  \"model\": " + q(r.model) + ",\n  \"settings\": {\"copy\": " + q(r.copy) + ", \"name\": " + q(r.name);
    if (r.outdoor) s += ", \"outdoor\": 1";
    if (!r.music.empty()) s += ", \"music\": " + q(r.music);
    if (!r.ambience.empty()) s += ", \"ambience\": " + q(r.ambience);
    if (!r.weather.empty()) s += ", \"weather\": " + q(r.weather);
    if (!r.time.empty()) s += ", \"time\": " + q(r.time);
    s += "},\n";
    if (r.light) s += "  \"light\": {\"brightness\": " + fl(r.brightness) + ", \"tint\": " + f3(r.tint) + "},\n";
    s += "  \"navmesh\": " + std::string(r.navmesh ? "\"auto\"" : "false") + ",\n  \"minimap\": " + (r.minimap ? "true" : "false") + ",\n";
    if (r.sky) s += "  \"sky\": true,\n";
    if (r.skybox.on) s += "  \"skybox\": " + sky_json(r.skybox) + ",\n";
    if (r.bake) s += "  \"bake\": " + bake_json(r.bk) + ",\n";
    s += "  \"collision\": [";
    for (size_t i = 0; i < r.boxes.size(); i++) s += std::string(i ? ",\n    " : "\n    ") + "{\"min\": " + f3(r.boxes[i].lo) + ", \"max\": " + f3(r.boxes[i].hi) + "}";
    s += "],\n  \"exit\": " + door_json(r.exit, false) + ",\n  \"doors\": [";
    for (size_t i = 0; i < r.doors.size(); i++) s += std::string(i ? ", " : "") + door_json(r.doors[i], false);
    s += "],\n  \"entrances\": [";
    for (size_t i = 0; i < r.entrances.size(); i++) s += std::string(i ? ", " : "") + door_json(r.entrances[i], true);
    s += "],\n  \"props\": [";
    for (size_t i = 0; i < r.props.size(); i++)
        s += std::string(i ? ", " : "") + "{\"model\": " + q(r.props[i].model) + ", \"pos\": " + f3(r.props[i].pos) + ", \"yaw\": " + fl(r.props[i].yaw) +
             ", \"scale\": " + fl(r.props[i].scale) + ", \"solid\": " + (r.props[i].solid ? "true" : "false") + "}";
    s += "],\n  \"npcs\": [";
    for (size_t i = 0; i < r.npcs.size(); i++) {
        s += std::string(i ? ", " : "") + "{\"pos\": " + f3(r.npcs[i].pos) + ", \"yaw\": " + fl(r.npcs[i].yaw) + ", \"look\": " + q(r.npcs[i].look) + ", \"lines\": [";
        size_t a = 0, n = 0;
        for (size_t b; a <= r.npcs[i].lines.size(); a = b + 1) {  // (one line of the box per window)
            b = r.npcs[i].lines.find('\n', a);
            if (b == std::string::npos) b = r.npcs[i].lines.size();
            std::string ln = r.npcs[i].lines.substr(a, b - a);
            if (!ln.empty()) s += std::string(n++ ? ", " : "") + q(ln);
        }
        s += "]}";
    }
    s += "],\n  \"items\": [";
    for (size_t i = 0; i < r.items.size(); i++) s += std::string(i ? ", " : "") + "{\"pos\": " + f3(r.items[i].pos) + ", \"item\": " + std::to_string(r.items[i].item) + "}";
    s += "],\n  \"pokemon\": [";
    for (size_t i = 0; i < r.pokemon.size(); i++)
        s += std::string(i ? ", " : "") + "{\"pos\": " + f3(r.pokemon[i].pos) + ", \"yaw\": " + fl(r.pokemon[i].yaw) + ", \"species\": " +
             std::to_string(r.pokemon[i].species) + ", \"level\": " + std::to_string(r.pokemon[i].level) + ", \"count\": " + std::to_string(r.pokemon[i].count) + "}";
    s += "]";
    if (!r.open_items.empty()) {
        s += ",\n  \"open_items\": [";
        for (size_t i = 0; i < r.open_items.size(); i++) {
            const ROpenItem &o = r.open_items[i];
            s += std::string(i ? ", " : "") + "{\"item\": " + std::to_string(o.item) + ", \"pos\": " + f3(o.pos) + ", \"yaw\": " + fl(o.yaw);
            if (!o.scene.empty()) s += ", \"scene\": " + q(o.scene);
            s += "}";
        }
        s += "]";
    }
    return s + "\n}\n";
}

bool from_json(const Json &j, const std::string &dir, Room &r, std::string &err) {
    r = Room();
    r.map = j["map"].string(), r.model = j["model"].string();
    const Json &st = j["settings"];
    r.copy = st.has("copy") ? st["copy"].string() : "t1_i003", r.name = st["name"].string(), r.music = st["music"].string();
    r.ambience = st["ambience"].string(), r.weather = st["weather"].string(), r.time = st["time"].string();
    r.outdoor = st["outdoor"].type == Json::Num ? st["outdoor"].num != 0 : st["outdoor"].b;
    if (j["light"].type == Json::Obj) r.light = true, r.brightness = (float)j["light"]["brightness"].number(1), rd3(j["light"]["tint"], r.tint);
    r.navmesh = j["navmesh"].type == Json::Null || j["navmesh"].b || j["navmesh"].type == Json::Obj || j["navmesh"].string() == "auto";
    r.minimap = j["minimap"].type == Json::Null || j["minimap"].b;
    r.sky = j["sky"].b;
    r.skybox = sky_of(j["skybox"], true);
    if (j["bake"].type == Json::Obj) r.bake = true, r.bk = bake_of(j["bake"]);
    Json cj;
    const Json *col = &j["collision"];
    if (j["collision"].type == Json::Str) {
        Bytes b;
        std::string p = j["collision"].string();
        if (!p.empty() && p[0] != '/') p = dir + "/" + p;
        if (!read_file(p, b) || !Json::parse(std::string(b.begin(), b.end()), cj, err)) { err = "collision: " + err; return false; }
        col = &cj;
    }
    for (size_t i = 0; i < col->size(); i++) { RBox b; rd3((*col)[i]["min"], b.lo), rd3((*col)[i]["max"], b.hi); r.boxes.push_back(b); }
    r.exit = door_of(j["exit"]);
    for (size_t i = 0; i < j["doors"].size(); i++) r.doors.push_back(door_of(j["doors"][i]));
    for (size_t i = 0; i < j["entrances"].size(); i++) r.entrances.push_back(door_of(j["entrances"][i]));
    for (size_t i = 0; i < j["props"].size(); i++) {
        const Json &p = j["props"][i];
        RProp x;
        x.model = p["model"].string(), x.yaw = (float)p["yaw"].number(), x.scale = (float)p["scale"].number(1), x.solid = p["solid"].b;
        rd3(p["pos"], x.pos);
        r.props.push_back(x);
    }
    for (size_t i = 0; i < j["npcs"].size(); i++) {
        const Json &p = j["npcs"][i];
        RNpc x;
        rd3(p["pos"], x.pos), x.yaw = (float)p["yaw"].number();
        if (p.has("look")) x.look = p["look"].string();
        for (size_t k = 0; k < p["lines"].size(); k++) x.lines += (k ? "\n" : "") + p["lines"][k].string();
        if (p["say"].type == Json::Str) x.lines += (x.lines.empty() ? "" : "\n") + p["say"].string();
        r.npcs.push_back(x);
    }
    for (size_t i = 0; i < j["items"].size(); i++) { RItem x; rd3(j["items"][i]["pos"], x.pos), x.item = j["items"][i]["item"].integer(17); r.items.push_back(x); }
    for (size_t i = 0; i < j["pokemon"].size(); i++) {
        const Json &p = j["pokemon"][i];
        RPoke x;
        rd3(p["pos"], x.pos), x.yaw = (float)p["yaw"].number(), x.species = p["species"].integer(25), x.level = p["level"].integer(5), x.count = p["count"].integer(1);
        r.pokemon.push_back(x);
    }
    for (size_t i = 0; i < j["open_items"].size(); i++) {
        const Json &p = j["open_items"][i];
        ROpenItem x;
        x.item = p["item"].integer(17), rd3(p["pos"], x.pos), x.yaw = (float)p["yaw"].number(), x.scene = p["scene"].string();
        r.open_items.push_back(x);
    }
    return true;
}

// ---- the window's state
struct Pick { int kind = -1, index = 0; };  // (kind: 0 exit, 1 door, 2 prop, 3 person, 4 item, 5 Pokemon, 6 box)
struct State {
    std::string mod, file, status;
    Room room;
    bool dirty = false;
    std::vector<std::string> files;
    GLuint tex = 0;
    float lo[2] = {-8, -8}, hi[2] = {8, 8};
    bool preview_ok = false;
    std::string preview_of;  // (the model the picture is of)
    Pick pick;
    std::vector<std::string> music, ambience, times, looks;
} g_r;

std::string rooms_dir(const Game &g) { return fs::path(g.mod()).parent_path().string() + "/rooms"; }

void list_files(const Game &g) {
    g_r.files.clear();
    std::error_code ec;
    for (auto it = fs::directory_iterator(rooms_dir(g), ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (it->path().extension() == ".json") g_r.files.push_back(it->path().filename().string());
    std::sort(g_r.files.begin(), g_r.files.end());
}

bool load_file(Game &g, const std::string &name) {
    Bytes b;
    Json j;
    std::string err, p = rooms_dir(g) + "/" + name;
    if (!read_file(p, b) || !Json::parse(std::string(b.begin(), b.end()), j, err) || !from_json(j, rooms_dir(g), g_r.room, err)) {
        g_r.status = p + ": " + (err.empty() ? "can't read" : err);
        return false;
    }
    g_r.file = name, g_r.dirty = false, g_r.preview_of.clear(), g_r.pick = Pick();
    g_r.status = "Loaded " + p;
    return true;
}

bool save_file(Game &g) {
    std::error_code ec;
    fs::create_directories(rooms_dir(g), ec);
    if (g_r.file.empty()) g_r.file = g_r.room.map + ".json";
    std::ofstream o(rooms_dir(g) + "/" + g_r.file, std::ios::trunc);
    o << to_json(g_r.room);
    if (!o) { g_r.status = "Can't write " + rooms_dir(g) + "/" + g_r.file; return false; }
    g_r.dirty = false;
    list_files(g);
    return true;
}

bool build(Game &g) {
    if (!save_file(g)) return false;
    Json j;
    std::string err, log;
    if (!Json::parse(to_json(g_r.room), j, err)) { g_r.status = "Not built: " + err; return false; }
    bool ok = za_room_build(g, j, rooms_dir(g), log, err);
    if (ok && !g.update_mod_trpfd(err)) ok = false;
    g_r.status = log + (ok ? "Built into the mod. Turn it on in the recomp's start screen (Mods) and walk through the door."
                           : "Not built: " + err);
    return ok;
}

// the model's triangles (a .glb / .obj / .fbx file, or a .trmdl the game has) for the picture from above
bool model_of(Game &g, const std::string &file, Model &md, std::string &err) {
    if (file.size() > 6 && file.compare(file.size() - 6, 6, ".trmdl") == 0) return load_model(g, file, md, err);
    ImportScene sc;
    std::string p = file.empty() || file[0] == '/' ? file : rooms_dir(g) + "/" + file;
    if (!load_fbx_or_import(p, sc, err)) return false;
    md = Model();
    for (int k = 0; k < 3; k++) md.lo[k] = 1e9f, md.hi[k] = -1e9f;
    for (const ImportPrim &pr : sc.prims) {
        uint32_t base = (uint32_t)(md.pos.size() / 3);
        md.pos.insert(md.pos.end(), pr.pos.begin(), pr.pos.end());
        for (uint32_t x : pr.idx) md.idx.push_back(base + x);
        for (size_t v = 0; v + 2 < pr.pos.size(); v += 3)
            for (int k = 0; k < 3; k++) md.lo[k] = std::min(md.lo[k], pr.pos[v + k]), md.hi[k] = std::max(md.hi[k], pr.pos[v + k]);
    }
    return !md.idx.empty() || (err = "no triangles", false);
}

void refresh_preview(Game &g, bool force = false) {
    std::string key = g_r.room.model + "|" + std::to_string(g_r.room.boxes.size());
    if (!force && key == g_r.preview_of) return;
    g_r.preview_of = key, g_r.preview_ok = false;
    Model md;
    std::string err;
    if (g_r.room.model.empty() || !model_of(g, g_r.room.model, md, err)) { if (!g_r.room.model.empty()) g_r.status = "Preview: " + err; return; }
    std::vector<std::array<float, 6>> boxes;
    for (const RBox &b : g_r.room.boxes) boxes.push_back({b.lo[0], b.lo[1], b.lo[2], b.hi[0], b.hi[1], b.hi[2]});
    std::vector<uint8_t> px;
    za_minimap_of(md, boxes, {}, 512, 2.2f, px, g_r.lo, g_r.hi);
    if (!g_r.tex) glGenTextures(1, &g_r.tex);
    glBindTexture(GL_TEXTURE_2D, g_r.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    g_r.preview_ok = true;
}

// boxes from the model's bounds: a floor slab under it, four walls around it, a ceiling over it (a closed room)
void boxes_from_model(Game &g) {
    Model md;
    std::string err;
    if (!model_of(g, g_r.room.model, md, err)) { g_r.status = "Boxes: " + err; return; }
    const float t = 0.5f, *lo = md.lo, *hi = md.hi;
    float h = hi[1] - lo[1];
    auto add = [&](float a, float b, float c, float d, float e, float f) { RBox x; x.lo[0] = a, x.lo[1] = b, x.lo[2] = c, x.hi[0] = d, x.hi[1] = e, x.hi[2] = f; g_r.room.boxes.push_back(x); };
    g_r.room.boxes.clear();
    add(lo[0] - t, lo[1] - 1, lo[2] - t, hi[0] + t, lo[1], hi[2] + t);
    add(lo[0] - t, lo[1], lo[2] - t, lo[0], hi[1], hi[2] + t), add(hi[0], lo[1], lo[2] - t, hi[0] + t, hi[1], hi[2] + t);
    add(lo[0], lo[1], lo[2] - t, hi[0], hi[1], lo[2]), add(lo[0], lo[1], hi[2], hi[0], hi[1], hi[2] + t);
    if (h > 2.5f) add(lo[0] - t, hi[1], lo[2] - t, hi[0] + t, hi[1] + t, hi[2] + t);
    g_r.dirty = true, g_r.preview_of.clear();
    g_r.status = "Boxes made from the model's bounds (floor, 4 walls" + std::string(h > 2.5f ? ", ceiling" : "") + "): add more for furniture.";
}

// a new room: the way out on the south wall, an entrance next to Hotel Z's front door in Lumiose
void new_room(Game &g, const std::string &map) {
    g_r.room = Room();
    g_r.room.map = map, g_r.file = map + ".json";
    std::string tag = map.substr(map.find('_') + 1);
    g_r.room.exit.name = "mj_" + tag + "_out", g_r.room.exit.to_map = "t1", g_r.room.exit.to_door = "mj_t1_" + tag, g_r.room.exit.model = kDoor;
    g_r.room.exit.pos[2] = -3.95f;
    RDoor in;
    in.name = "mj_t1_" + tag, in.scene = kLumioseDoors, in.copy_of = "mj_t1_1a", in.model = kDoor;
    in.pos[0] = -671.64f, in.pos[1] = 0.01f, in.pos[2] = -891.92f, in.yaw = 10;
    g_r.room.entrances.push_back(in);
    g_r.dirty = true, g_r.preview_of.clear(), g_r.pick = Pick();
    (void)g;
}

float *pick_pos(Pick p) {
    Room &r = g_r.room;
    switch (p.kind) {
    case 0: return r.exit.pos;
    case 1: return p.index < (int)r.doors.size() ? r.doors[p.index].pos : nullptr;
    case 2: return p.index < (int)r.props.size() ? r.props[p.index].pos : nullptr;
    case 3: return p.index < (int)r.npcs.size() ? r.npcs[p.index].pos : nullptr;
    case 4: return p.index < (int)r.items.size() ? r.items[p.index].pos : nullptr;
    case 5: return p.index < (int)r.pokemon.size() ? r.pokemon[p.index].pos : nullptr;
    default: return nullptr;
    }
}

void pos_row(const char *id, float *pos, float *yaw = nullptr) {
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(200);
    if (ImGui::DragFloat3("##pos", pos, 0.05f, -2000, 2000, "%.2f")) g_r.dirty = true;
    if (yaw) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70);
        if (ImGui::DragFloat("yaw##y", yaw, 1, -360, 360, "%.0f")) g_r.dirty = true;
    }
    ImGui::PopID();
}

bool text(const char *label, std::string &v, float w = 260, const char *hint = "") {
    char b[512];
    std::snprintf(b, sizeof b, "%s", v.c_str());
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextWithHint(label, hint, b, sizeof b) && v != b) { v = b; g_r.dirty = true; return true; }
    return false;
}

bool combo(const char *label, std::string &v, const std::vector<std::string> &opts, float w = 260) {
    bool ch = false;
    ImGui::SetNextItemWidth(w);
    if (ImGui::BeginCombo(label, v.empty() ? "(the copied room's)" : v.c_str())) {
        if (ImGui::Selectable("(the copied room's)", v.empty())) v.clear(), ch = true;
        for (const std::string &o : opts)
            if (ImGui::Selectable(o.c_str(), o == v)) v = o, ch = true;
        ImGui::EndCombo();
    }
    if (ch) g_r.dirty = true;
    return ch;
}

void door_model_combo(const char *id, std::string &m) {
    ImGui::SetNextItemWidth(260);
    const auto &dm = za_door_models();
    std::string cur = m.empty() ? "(none: only the trigger)" : m.substr(m.rfind('/') + 1);
    if (ImGui::BeginCombo(id, cur.c_str())) {
        if (ImGui::Selectable("(none: only the trigger)", m.empty())) m.clear(), g_r.dirty = true;
        for (const auto &[p, what] : dm)
            if (ImGui::Selectable(what.c_str(), p == m)) m = p, g_r.dirty = true;
        ImGui::EndCombo();
    }
}

template <class T> bool list_header(const char *title, std::vector<T> &v, int kind, T proto) {
    bool open = ImGui::CollapsingHeader((std::string(title) + " (" + std::to_string(v.size()) + ")###" + title).c_str());
    if (!open) return false;
    ImGui::PushID(title);
    if (ImGui::SmallButton("Add")) {
        v.push_back(proto);
        g_r.pick = {kind, (int)v.size() - 1}, g_r.dirty = true;
    }
    ImGui::PopID();
    return true;
}

void values(Game &g) {
    if (!g_r.music.empty()) return;
    std::string err;
    auto take = [&](const char *what, std::vector<std::string> &out) {
        for (const std::string &l : za_area_values(g, what, err)) {
            std::string v = l.substr(0, l.find(' '));
            if (v != "\"\"") out.push_back(v);
        }
    };
    take("music", g_r.music), take("ambience", g_r.ambience);
    g_r.times = {"clock", "interior", "night"};
    take("time", g_r.times);
    NpcData &nd = npc_data();
    if (nd.load(g, err)) g_r.looks = nd.assets();
}

// the baked light's settings and lamps (both games' rooms)
void bake_editor(RBake &b) {
    ImGui::Indent();
    ImGui::SetNextItemWidth(120);
    if (ImGui::SliderFloat("Texels per metre", &b.density, 2, 40, "%.0f")) g_r.dirty = true;
    ImGui::SameLine(), ImGui::SetNextItemWidth(100);
    if (ImGui::SliderInt("Bounces", &b.bounces, 0, 6)) g_r.dirty = true;
    ImGui::SameLine(), ImGui::SetNextItemWidth(120);
    if (ImGui::SliderInt("Rays", &b.samples, 16, 1024)) g_r.dirty = true;
    ImGui::SameLine(), ImGui::SetNextItemWidth(120);
    if (ImGui::SliderFloat("Exposure", &b.exposure, 0.1f, 4)) g_r.dirty = true;
    ImGui::SameLine(), ImGui::SetNextItemWidth(160);
    if (ImGui::ColorEdit3("Sky", b.sky, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float)) g_r.dirty = true;
    for (size_t i = 0; i < b.lights.size(); i++) {
        RLight &l = b.lights[i];
        ImGui::PushID((int)(5000 + i));
        ImGui::SetNextItemWidth(70);
        if (ImGui::Combo("##t", &l.type, "point\0spot\0sun\0")) g_r.dirty = true;
        ImGui::SameLine(), ImGui::SetNextItemWidth(190);
        if (l.type != 2 && ImGui::DragFloat3("pos", l.pos, 0.05f)) g_r.dirty = true;
        if (l.type != 0) {
            ImGui::SameLine(), ImGui::SetNextItemWidth(150);
            if (ImGui::DragFloat3("dir", l.dir, 0.01f, -1, 1)) g_r.dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::ColorEdit3("##c", l.color, ImGuiColorEditFlags_NoInputs)) g_r.dirty = true;
        ImGui::SameLine(), ImGui::SetNextItemWidth(90);
        if (ImGui::DragFloat("intensity", &l.intensity, 0.1f, 0, 1000)) g_r.dirty = true;
        ImGui::SameLine(), ImGui::SetNextItemWidth(70);
        if (ImGui::DragFloat("size", &l.radius, 0.01f, 0, 5)) g_r.dirty = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) b.lights.erase(b.lights.begin() + (long)i), g_r.dirty = true;
        ImGui::PopID();
    }
    if (ImGui::SmallButton("Add lamp")) b.lights.push_back(RLight()), g_r.dirty = true;
    ImGui::SameLine(), ImGui::TextDisabled("lamp intensity 9 = a ceiling lamp 2.5 m up lights the floor as the game's rooms are lit; sun: intensity = the light on a face turned to it");
    ImGui::Unindent();
}

// the sky's editor (both games' Room Builders): its pictures, brightness, turn, distance, and a panorama preview (north in the middle)
void sky_editor(RSky &k, const std::string &dir, bool za) {
    static GLuint tex = 0;
    static std::string shown, msg;
    ImGui::PushID("sky");
    if (ImGui::Checkbox("Own sky (a picture)", &k.on)) g_r.dirty = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The map's sky from pictures - a panorama or six cube faces (PNG or Radiance .hdr) on a sphere round the map.\n"
                          "The game's fog and sun light stay.%s", za ? " By the time of day: a day and a night picture swapped by the game's clock\n"
                          "(or the day one dimmed at night)." : " Arceus: one picture all day (a new area's light doesn't follow the clock).");
    if (!k.on) { ImGui::PopID(); return; }
    ImGui::Indent();
    if (ImGui::RadioButton("Panorama", k.kind == 0)) k.kind = 0, g_r.dirty = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("Six faces", k.kind == 1)) k.kind = 1, g_r.dirty = true;
    if (k.kind == 0) {
        text("Picture", k.image, 380, "panorama.png / .hdr (2:1, the middle looks north)");
    } else {
        ImGui::SameLine(), ImGui::SetNextItemWidth(240);
        const char *lay[] = {"GMod / Source (rt lf ft bk up dn)", "Cubemap (px nx pz nz py ny)"};
        if (ImGui::Combo("##layout", &k.layout, lay, 2)) g_r.dirty = true;
        for (int i = 0; i < 6; i++) {
            char lb[64];
            std::snprintf(lb, sizeof lb, "%s - %s", kSkySides[k.layout][i], kSkySideNames[i]);
            text(lb, k.faces[i], 300, "face.png");
        }
        ImGui::TextDisabled("A face is the view from the middle looking that way (not mirrored); a face left empty is black.");
    }
    ImGui::SetNextItemWidth(140);
    if (ImGui::SliderFloat("Brightness", &k.brightness, 0.1f, 2)) g_r.dirty = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("1 = the picture as it is, on screen (calibrated against the game's tone curve)");
    ImGui::SameLine(), ImGui::SetNextItemWidth(140);
    if (ImGui::SliderFloat("Saturation", &k.saturation, 0, 2)) g_r.dirty = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("1 = the picture's colours on screen (the game's tone curve pales bright skies: made up for)");
    ImGui::SetNextItemWidth(140);
    if (ImGui::SliderFloat("Turn", &k.yaw, 0, 360, "%.0f deg")) g_r.dirty = true;
    ImGui::SameLine(), ImGui::SetNextItemWidth(140);
    if (ImGui::SliderFloat("HDR exposure", &k.exposure, 0.05f, 4, "%.2f", ImGuiSliderFlags_Logarithmic)) g_r.dirty = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scales a .hdr picture's light before it's stored (what reaches 1.0 is white)");
    ImGui::SetNextItemWidth(140);
    if (ImGui::InputFloat("Distance (m)", &k.distance, 0, 0, "%.0f")) g_r.dirty = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The box's half size; 0 = past the map's farthest point, at least 1500 m");
    ImGui::SameLine();
    if (ImGui::Checkbox("Game's sky behind it", &k.game_sky)) g_r.dirty = true;
    ImGui::SetNextItemWidth(300);
    const char *fogs[] = {"Game's fog: off unless the room has fog", "Game's fog: keep (the sky in it)", "Game's fog: off"};
    if (ImGui::Combo("##skyfog", &k.fog, fogs, 3)) g_r.dirty = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The sky box stands in the fog like the map: the game's default haze leaves it mostly fog colour");
    if (!za) ImGui::TextDisabled("Arceus: a new area's light doesn't follow the clock - one picture all day");
    if (za) ImGui::SetNextItemWidth(300);
    const char *chs[] = {"Same picture day and night", za ? "Lit by the game's light (dims little in Z-A)" : "Lit by the game's light (darker at night)",
                         "Day / night pictures swapped by the clock"};
    if (za && ImGui::Combo("Time of day##skychange", &k.change, chs, 3)) g_r.dirty = true;
    if (za && ImGui::IsItemHovered())
        ImGui::SetTooltip("Same picture: drawn unlit, as bright at night as by day.\n"
                          "Lit: the picture takes the game's light like an open floor - full by day, warm at dusk, dim at night;\n"
                          "  a night picture (stars, moon) glows through it, seen once the day picture has dimmed.%s",
                          za ? "\nSwapped (best in Z-A): both pictures unlit, the room's script shows the night one at night and the day one\n"
                               "  by day (the game's IsDayTime; needs Legends Lua on). No night picture: the day one dimmed." : "");
    if (za && k.change) {
        text("Night picture", k.night, 380, k.change == 1 ? "night.png / .hdr panorama (optional)" : "night.png / .hdr panorama (optional: the day one dimmed)");
        if (!k.night.empty()) {
            ImGui::SetNextItemWidth(140);
            if (ImGui::SliderFloat("Night brightness", &k.night_brightness, 0.1f, 2)) g_r.dirty = true;
        }
    }
    // the preview: a 512 x 256 panorama of what the box will show (redone when the pictures, turn or exposure change)
    RSky pk = k;
    pk.brightness = 1, pk.distance = 0, pk.game_sky = false;
    std::string key = dir + "|" + sky_json(pk);
    if (key != shown) {
        shown = key, msg.clear();
        Json j;
        std::string err, log;
        SkyCube c;
        if (Json::parse(sky_json(pk), j, err) && sky_cube_load(j, dir, c, log, err)) {
            const int W = 512, H = 256;
            std::vector<uint8_t> px((size_t)W * H * 4, 255);
            const float ya = -k.yaw * 3.14159265f / 180.f, cy = std::cos(ya), sy = std::sin(ya);
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    float ph = ((x + 0.5f) / W - 0.5f) * 6.2831853f, th = (0.5f - (y + 0.5f) / H) * 3.14159265f;
                    float d[3] = {std::sin(ph) * std::cos(th), std::sin(th), -std::cos(ph) * std::cos(th)}, col[3];
                    float r[3] = {d[0] * cy - d[2] * sy, d[1], d[0] * sy + d[2] * cy};
                    c.sample(r, col);
                    const float L = 0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2];
                    for (int q = 0; q < 3; q++) {
                        float v = std::clamp((L + k.saturation * (col[q] - L)) * k.exposure, 0.f, 1.f);
                        px[((size_t)y * W + x) * 4 + q] = (uint8_t)std::lround((v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f) * 255);
                    }
                }
            if (!tex) glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        } else msg = err;
    }
    if (!msg.empty()) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", msg.c_str());
    else if (tex) {
        float w = std::min(ImGui::GetContentRegionAvail().x, 512.f);
        ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Image((ImTextureID)(intptr_t)tex, ImVec2(w, w / 2));
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddLine(ImVec2(at.x, at.y + w / 4), ImVec2(at.x + w, at.y + w / 4), IM_COL32(255, 255, 255, 90));
        const char *lab[] = {"S", "W", "N", "E"};
        for (int i = 0; i < 4; i++) dl->AddText(ImVec2(at.x + w * i / 4 + 3, at.y + w / 4 + 2), IM_COL32(255, 255, 255, 220), lab[i]);
    }
    ImGui::Unindent();
    ImGui::PopID();
}

void editor(Game &g) {
    Room &r = g_r.room;
    values(g);
    if (ImGui::CollapsingHeader("Map", ImGuiTreeNodeFlags_DefaultOpen)) {
        text("Map name", r.map, 200, "t1_<yourprefix>");
        ImGui::SameLine(), ImGui::TextDisabled("(unique: a prefix of your own)");
        text("Place name", r.name);
        text("Model", r.model, 420, ".glb / .gltf / .obj / .fbx beside the room file, or a .trmdl");
        if (ImGui::IsItemDeactivatedAfterEdit()) g_r.preview_of.clear();
        ImGui::SameLine();
        if (ImGui::SmallButton("Boxes from the model")) boxes_from_model(g);
        ImGui::TextDisabled("Up to 8 materials (each gets the base interior's slot and its own picture; glTF base colour textures, PNG).");
        if (ImGui::Checkbox("Outdoor (sun and sky)", &r.outdoor)) g_r.dirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Sky model", &r.sky)) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's own sky (clouds, sun and moon by the time of day)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Navigation mesh", &r.navmesh)) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where people and Pokemon walk: made from the room's collision (walls, solid props cut out)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Minimap", &r.minimap)) g_r.dirty = true;
        sky_editor(r.skybox, rooms_dir(g), true);
        combo("Music", r.music, g_r.music), combo("Ambience", r.ambience, g_r.ambience);
        combo("Weather", r.weather, {"main", "room", "snowy", "desert"}), combo("Light / time of day", r.time, g_r.times);
        if (ImGui::Checkbox("Own light", &r.light)) g_r.dirty = true;
        if (r.light) {
            ImGui::SameLine(), ImGui::SetNextItemWidth(140);
            if (ImGui::SliderFloat("Brightness", &r.brightness, 0.2f, 3)) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(160);
            if (ImGui::ColorEdit3("Tint", r.tint, ImGuiColorEditFlags_NoInputs)) g_r.dirty = true;
        }
        if (ImGui::Checkbox("Baked light (light maps)", &r.bake)) {
            g_r.dirty = true;
            if (r.bake && r.bk.lights.empty() && !r.boxes.empty()) {  // (a start: a lamp every ~4 m under the ceiling)
                float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
                for (const RBox &b : r.boxes)
                    for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], b.lo[k]), hi[k] = std::max(hi[k], b.hi[k]);
                float top = hi[1];
                for (const RBox &b : r.boxes)  // (the ceiling: the lowest box bottom above head height)
                    if (b.lo[1] > lo[1] + 2.2f) top = std::min(top, b.lo[1]);
                int nx = std::max(1, (int)std::lround((hi[0] - lo[0]) / 4)), nz = std::max(1, (int)std::lround((hi[2] - lo[2]) / 4));
                for (int x = 0; x < nx; x++)
                    for (int z = 0; z < nz; z++) {
                        RLight l;
                        l.pos[0] = lo[0] + (hi[0] - lo[0]) * (x + 0.5f) / nx, l.pos[1] = top - 0.4f, l.pos[2] = lo[2] + (hi[2] - lo[2]) * (z + 0.5f) / nz;
                        r.bk.lights.push_back(l);
                    }
            }
        }
        ImGui::SameLine(), ImGui::TextDisabled("(our own baker: shadows and bounce light, baked into the room's light map when it's built)");
        if (r.bake) bake_editor(r.bk);
    }
    if (ImGui::CollapsingHeader("Doors", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID("exit");
        bool sel = g_r.pick.kind == 0;
        if (ImGui::RadioButton("The way out (the player arrives here)", sel)) g_r.pick = {0, 0};
        text("Name", r.exit.name, 160), ImGui::SameLine(), text("To map", r.exit.to_map, 120), ImGui::SameLine(), text("To door", r.exit.to_door, 160);
        pos_row("p", r.exit.pos, &r.exit.yaw);
        ImGui::SameLine(), door_model_combo("Door model", r.exit.model);
        ImGui::PopID();
        for (size_t i = 0; i < r.doors.size(); i++) {
            ImGui::PushID((int)(100 + i));
            ImGui::Separator();
            if (ImGui::RadioButton(("Door " + std::to_string(i + 1)).c_str(), g_r.pick.kind == 1 && g_r.pick.index == (int)i)) g_r.pick = {1, (int)i};
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) { r.doors.erase(r.doors.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            text("Name", r.doors[i].name, 160), ImGui::SameLine(), text("To map", r.doors[i].to_map, 120), ImGui::SameLine(), text("To door", r.doors[i].to_door, 160);
            pos_row("p", r.doors[i].pos, &r.doors[i].yaw);
            ImGui::SameLine(), door_model_combo("Door model", r.doors[i].model);
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add a door (to another map)")) {
            RDoor d;
            d.name = "mj_" + r.map.substr(r.map.find('_') + 1) + "_" + std::to_string(r.doors.size() + 2), d.model = kDoor, d.yaw = 180;
            r.doors.push_back(d), g_r.pick = {1, (int)r.doors.size() - 1}, g_r.dirty = true;
        }
        ImGui::SeparatorText("Doors in from other maps");
        for (size_t i = 0; i < r.entrances.size(); i++) {
            ImGui::PushID((int)(200 + i));
            text("Door scene", r.entrances[i].scene, 520, "world/ik_scene/field/area/<map>/sub_scene/<map>_gimmick/..._map_change_gimmick_0.trscn");
            text("Name", r.entrances[i].name, 160), ImGui::SameLine(), text("Copy of", r.entrances[i].copy_of, 120, "its first door");
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) { r.entrances.erase(r.entrances.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            pos_row("p", r.entrances[i].pos, &r.entrances[i].yaw);
            ImGui::SameLine(), door_model_combo("Door model", r.entrances[i].model);
            ImGui::TextDisabled("(its place is in that map: stand there in the game, Lua player.pos(), or the level view)");
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add an entrance")) {
            RDoor d;
            d.name = "mj_t1_" + r.map.substr(r.map.find('_') + 1) + "_" + std::to_string(r.entrances.size() + 1), d.scene = kLumioseDoors, d.copy_of = "mj_t1_1a", d.model = kDoor;
            r.entrances.push_back(d), g_r.dirty = true;
        }
    }
    if (ImGui::CollapsingHeader(("Collision boxes (" + std::to_string(r.boxes.size()) + ")###boxes").c_str())) {
        for (size_t i = 0; i < r.boxes.size(); i++) {
            ImGui::PushID((int)(300 + i));
            ImGui::SetNextItemWidth(200);
            if (ImGui::DragFloat3("min", r.boxes[i].lo, 0.05f, -2000, 2000, "%.2f")) g_r.dirty = true, g_r.preview_of.clear();
            ImGui::SameLine(), ImGui::SetNextItemWidth(200);
            if (ImGui::DragFloat3("max", r.boxes[i].hi, 0.05f, -2000, 2000, "%.2f")) g_r.dirty = true, g_r.preview_of.clear();
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.boxes.erase(r.boxes.begin() + (long)i); g_r.dirty = true, g_r.preview_of.clear(); ImGui::PopID(); break; }
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add a box")) r.boxes.push_back(RBox()), g_r.dirty = true, g_r.preview_of.clear();
    }
    RProp pp;
    pp.model = "field/model/t1/t1_i/t1_i001/t1_i001_deurochairdefault.trmdl";
    if (list_header("Props", r.props, 2, pp))
        for (size_t i = 0; i < r.props.size(); i++) {
            ImGui::PushID((int)(400 + i));
            if (ImGui::RadioButton("##sel", g_r.pick.kind == 2 && g_r.pick.index == (int)i)) g_r.pick = {2, (int)i};
            ImGui::SameLine(), text("##m", r.props[i].model, 360, "field/model/...trmdl");
            pos_row("p", r.props[i].pos, &r.props[i].yaw);
            ImGui::SameLine(), ImGui::SetNextItemWidth(60);
            if (ImGui::DragFloat("scale", &r.props[i].scale, 0.01f, 0.05f, 20)) g_r.dirty = true;
            ImGui::SameLine();
            if (ImGui::Checkbox("solid", &r.props[i].solid)) g_r.dirty = true;
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.props.erase(r.props.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            ImGui::PopID();
        }
    if (list_header("People", r.npcs, 3, RNpc()))
        for (size_t i = 0; i < r.npcs.size(); i++) {
            ImGui::PushID((int)(500 + i));
            if (ImGui::RadioButton("##sel", g_r.pick.kind == 3 && g_r.pick.index == (int)i)) g_r.pick = {3, (int)i};
            ImGui::SameLine(), combo("Look", r.npcs[i].look, g_r.looks, 240);
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.npcs.erase(r.npcs.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            pos_row("p", r.npcs[i].pos, &r.npcs[i].yaw);
            char b[1024];
            std::snprintf(b, sizeof b, "%s", r.npcs[i].lines.c_str());
            if (ImGui::InputTextMultiline("Says (a window per line)", b, sizeof b, ImVec2(420, 54)) && r.npcs[i].lines != b) r.npcs[i].lines = b, g_r.dirty = true;
            ImGui::PopID();
        }
    if (list_header("Item balls", r.items, 4, RItem()))
        for (size_t i = 0; i < r.items.size(); i++) {
            ImGui::PushID((int)(600 + i));
            if (ImGui::RadioButton("##sel", g_r.pick.kind == 4 && g_r.pick.index == (int)i)) g_r.pick = {4, (int)i};
            ImGui::SameLine(), ImGui::SetNextItemWidth(90);
            if (ImGui::InputInt("item no.", &r.items[i].item)) g_r.dirty = true;
            ImGui::SameLine();
            pos_row("p", r.items[i].pos);
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.items.erase(r.items.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            ImGui::PopID();
        }
    if (list_header("Wild Pokemon", r.pokemon, 5, RPoke()))
        for (size_t i = 0; i < r.pokemon.size(); i++) {
            ImGui::PushID((int)(700 + i));
            if (ImGui::RadioButton("##sel", g_r.pick.kind == 5 && g_r.pick.index == (int)i)) g_r.pick = {5, (int)i};
            ImGui::SameLine(), ImGui::SetNextItemWidth(80);
            if (ImGui::InputInt("species", &r.pokemon[i].species)) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(70);
            if (ImGui::InputInt("level", &r.pokemon[i].level)) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(70);
            if (ImGui::InputInt("count", &r.pokemon[i].count)) g_r.dirty = true;
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.pokemon.erase(r.pokemon.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            pos_row("p", r.pokemon[i].pos, &r.pokemon[i].yaw);
            ImGui::PopID();
        }
    // item balls out in the game's own maps (formats/interior.h za_add_items - the CLI's itemadd): world positions, not the room's
    if (ImGui::CollapsingHeader(("In the open world (" + std::to_string(r.open_items.size()) + ")###openitems").c_str())) {
        ImGui::TextDisabled("Item balls in the game's own maps: positions in that map (stand there: Lua player.pos(), or the level view).\n"
                            "Lumiose (t1) by default - its map change gimmick scene, always loaded with the city; another map: its scene.");
        for (size_t i = 0; i < r.open_items.size(); i++) {
            ROpenItem &o = r.open_items[i];
            ImGui::PushID((int)(900 + i));
            ImGui::SetNextItemWidth(90);
            if (ImGui::InputInt("item no.", &o.item)) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(260);
            if (ImGui::DragFloat3("##pos", o.pos, 0.05f, -5000, 5000, "%.2f")) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(70);
            if (ImGui::DragFloat("yaw", &o.yaw, 1, -360, 360, "%.0f")) g_r.dirty = true;
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.open_items.erase(r.open_items.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            text("scene", o.scene, 520, "(Lumiose) world/ik_scene/field/area/<map>/...trscn");
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add an item ball out there")) {
            ROpenItem o;
            if (!r.open_items.empty()) o = r.open_items.back(), o.pos[0] += 1.5f;
            r.open_items.push_back(o), g_r.dirty = true;
        }
    }
}

// the room from above: its picture, marks for every placed thing; a click puts the picked thing there
void preview(Game &g) {
    refresh_preview(g);
    float side = std::min(ImGui::GetContentRegionAvail().x, 520.f);
    if (!g_r.preview_ok) { ImGui::TextDisabled("(no picture yet: set the model)"); return; }
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)(intptr_t)g_r.tex, ImVec2(side, side));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    auto sc = [&](const float *p) { return ImVec2(at.x + (p[0] - g_r.lo[0]) / (g_r.hi[0] - g_r.lo[0]) * side, at.y + (p[2] - g_r.lo[1]) / (g_r.hi[1] - g_r.lo[1]) * side); };
    auto mark = [&](const float *p, float yaw, ImU32 col, const char *tag, bool picked) {
        ImVec2 c = sc(p);
        dl->AddCircleFilled(c, picked ? 8.f : 6.f, col);
        if (picked) dl->AddCircle(c, 11, IM_COL32(255, 255, 255, 255), 0, 2);
        float a = yaw * 3.14159265f / 180.f;
        dl->AddLine(c, ImVec2(c.x + std::sin(a) * 14, c.y + std::cos(a) * 14), col, 2);
        dl->AddText(ImVec2(c.x + 8, c.y - 8), IM_COL32(20, 20, 20, 255), tag);
    };
    Room &r = g_r.room;
    mark(r.exit.pos, r.exit.yaw, IM_COL32(40, 150, 255, 255), "exit", g_r.pick.kind == 0);
    for (size_t i = 0; i < r.doors.size(); i++) mark(r.doors[i].pos, r.doors[i].yaw, IM_COL32(40, 150, 255, 255), "door", g_r.pick.kind == 1 && g_r.pick.index == (int)i);
    for (size_t i = 0; i < r.props.size(); i++) mark(r.props[i].pos, r.props[i].yaw, IM_COL32(150, 110, 60, 255), "prop", g_r.pick.kind == 2 && g_r.pick.index == (int)i);
    for (size_t i = 0; i < r.npcs.size(); i++) mark(r.npcs[i].pos, r.npcs[i].yaw, IM_COL32(60, 170, 60, 255), "person", g_r.pick.kind == 3 && g_r.pick.index == (int)i);
    for (size_t i = 0; i < r.items.size(); i++) mark(r.items[i].pos, 0, IM_COL32(220, 40, 40, 255), "item", g_r.pick.kind == 4 && g_r.pick.index == (int)i);
    for (size_t i = 0; i < r.pokemon.size(); i++) mark(r.pokemon[i].pos, r.pokemon[i].yaw, IM_COL32(230, 190, 20, 255), "wild", g_r.pick.kind == 5 && g_r.pick.index == (int)i);
    if (ImGui::IsItemHovered()) {
        ImVec2 m = ImGui::GetMousePos();
        float x = g_r.lo[0] + (m.x - at.x) / side * (g_r.hi[0] - g_r.lo[0]), z = g_r.lo[1] + (m.y - at.y) / side * (g_r.hi[1] - g_r.lo[1]);
        ImGui::SetTooltip("x %.2f  z %.2f%s", x, z, pick_pos(g_r.pick) ? "\nclick: put the picked one here" : "\n(pick one in the list to place it)");
        if (ImGui::IsMouseClicked(0))
            if (float *p = pick_pos(g_r.pick)) p[0] = std::round(x * 20) / 20, p[2] = std::round(z * 20) / 20, g_r.dirty = true;
    }
    ImGui::TextDisabled("North (-z) up. Blue: doors, green: people, red: item balls, yellow: wild Pokemon, brown: props.");
}

// ---- Arceus (formats/pla_room.h): a new area entered through a door in one of the game's areas (a copy of Jubilife's photo
// studio), its atmosphere (the env set's fog and sky), tiles, moving parts, light beams, baked light, item spots in it, and
// placements of any kind in the game's own areas (the open world: item spots, ore / Apricorn trees, wisps, Unown, balloons,
// emitters, bg_parts, wormholes)
struct PMover { std::string model; float pos[3] = {0, 3, 0}; int axis = 1; float speed = 30; };
struct PItem { int item = 1613; float pos[3] = {0, 0, 0}, yaw = 0; };
struct PPlace { std::string area = "ha_area01", kind = "landmark_item", copy_of, from; float pos[3] = {0, 0, 0}, yaw = 0; int item = 0; };
struct PRoom {
    std::string area = "ha_lzroom", name = "My Room", model, collision, outside = "ha_area00";
    float in[3] = {536.8f, 60.7f, 452.5f}, in_yaw = 177.82f, exit[3] = {0, 0, 0};
    float tiles = 0;
    bool fog = false, sky = false, env = false;
    float fog_near = 4, fog_far = 45, fog_col[3] = {0.55f, 0.56f, 0.58f}, sky_col[3] = {0.45f, 0.46f, 0.48f};
    float beam_col[3] = {1.f, 0.93f, 0.75f}, beam_glow = 3, beam_opacity = 0.3f;
    bool bake = false, into_colour = true;
    float ao_floor = 0.08f;
    RBake bk;
    bool navrect = false, ramps = true, new_items = false;
    RSky skybox;
    std::vector<PMover> movers;
    std::vector<PItem> items;
    std::vector<PPlace> places;
};
struct PState {
    PRoom room;
    std::vector<std::string> areas;
    std::vector<int> obj_items;
    bool loaded = false, open_all = false;  // (open_all: tests - every section shown open)
} g_p;
const char *kPlaKinds[] = {"item", "search_item", "landmark_item", "mkrg", "unnn", "balloon", "ai_target", "emitter", "bg_parts", "wormhole"};
const char *kPlaKindWhat[] = {"item spots (picked up)", "search spots", "ore rocks / Apricorn trees (landmark items)", "Spiritomb's wisps",
                              "Unown", "balloons", "Pokemon targets", "particle effects (torches, smoke...)", "the area's props", "space-time distortions"};

std::string pla_to_json(const PRoom &r) {
    static const char *ax[] = {"x", "y", "z"};
    std::string s = "{\n  \"game\": \"arceus\",\n  \"area\": " + q(r.area) + ",\n  \"name\": " + q(r.name) + ",\n  \"model\": " + q(r.model) + ",\n";
    if (!r.collision.empty()) s += "  \"collision\": " + q(r.collision) + ",\n";
    s += "  \"door\": {\"outside\": " + q(r.outside) + ", \"pos\": " + f3(r.in) + ", \"yaw\": " + fl(r.in_yaw) + "},\n  \"exit\": " + f3(r.exit) + ",\n";
    if (r.tiles > 0) s += "  \"tiles\": " + fl(r.tiles) + ",\n";
    if (r.env) s += "  \"env\": true,\n";
    if (r.fog) s += "  \"fog\": {\"near\": " + fl(r.fog_near) + ", \"far\": " + fl(r.fog_far) + ", \"color\": " + f3(r.fog_col) + "},\n";
    if (r.sky) s += "  \"sky\": " + f3(r.sky_col) + ",\n";
    if (r.skybox.on) s += "  \"skybox\": " + sky_json(r.skybox) + ",\n";
    s += "  \"beam\": {\"color\": " + f3(r.beam_col) + ", \"glow\": " + fl(r.beam_glow) + ", \"opacity\": " + fl(r.beam_opacity) + "},\n";
    if (r.bake) {
        std::string b = bake_json(r.bk);
        b.pop_back();  // (its "}": the Arceus keys go in)
        s += "  \"bake\": " + b + ", \"ao_floor\": " + fl(r.ao_floor) + (r.into_colour ? ", \"into\": \"colour\"" : "") + "},\n";
    }
    s += "  \"navmesh\": " + std::string(r.navrect ? "\"rect\"" : "\"auto\"") + ",\n  \"ramps\": " + (r.ramps ? "true" : "false") + ",\n";
    s += "  \"new_items\": " + std::string(r.new_items ? "true" : "false") + ",\n  \"movers\": [";
    for (size_t i = 0; i < r.movers.size(); i++)
        s += std::string(i ? ",\n    " : "\n    ") + "{\"model\": " + q(r.movers[i].model) + ", \"pos\": " + f3(r.movers[i].pos) + ", \"axis\": \"" +
             ax[std::clamp(r.movers[i].axis, 0, 2)] + "\", \"speed\": " + fl(r.movers[i].speed) + "}";
    s += "],\n  \"items\": [";
    for (size_t i = 0; i < r.items.size(); i++)
        s += std::string(i ? ",\n    " : "\n    ") + "{\"item\": " + std::to_string(r.items[i].item) + ", \"pos\": " + f3(r.items[i].pos) + ", \"yaw\": " + fl(r.items[i].yaw) + "}";
    s += "],\n  \"placements\": [";
    for (size_t i = 0; i < r.places.size(); i++) {
        const PPlace &p = r.places[i];
        s += std::string(i ? ",\n    " : "\n    ") + "{\"area\": " + q(p.area) + ", \"kind\": " + q(p.kind) + ", \"copy_of\": " + q(p.copy_of) +
             ", \"from\": " + q(p.from) + ", \"pos\": " + f3(p.pos) + ", \"yaw\": " + fl(p.yaw) + (p.item ? ", \"item\": " + std::to_string(p.item) : std::string()) + "}";
    }
    return s + "]\n}\n";
}

bool pla_from_json(const Json &j, PRoom &r, std::string &err) {
    r = PRoom();
    if (!j.has("area")) { err = "not an Arceus room file (no \"area\")"; return false; }
    r.area = j["area"].string(), r.name = j["name"].string(), r.model = j["model"].string(), r.collision = j["collision"].string();
    if (r.collision == "-") r.collision.clear();
    const Json &d = j["door"];
    if (d.has("outside")) r.outside = d["outside"].string();
    if (d.has("pos")) rd3(d["pos"], r.in);
    if (d.has("yaw")) r.in_yaw = (float)d["yaw"].number();
    rd3(j["exit"], r.exit);
    r.tiles = (float)j["tiles"].number(0), r.env = j["env"].b;
    if (j["fog"].type == Json::Obj) r.fog = true, r.fog_near = (float)j["fog"]["near"].number(4), r.fog_far = (float)j["fog"]["far"].number(45), rd3(j["fog"]["color"], r.fog_col);
    if (j["sky"].size() >= 3) r.sky = true, rd3(j["sky"], r.sky_col);
    r.skybox = sky_of(j["skybox"], false);
    if (j["beam"].type == Json::Obj) {
        if (j["beam"]["color"].size() >= 3) rd3(j["beam"]["color"], r.beam_col);
        r.beam_glow = (float)j["beam"]["glow"].number(3), r.beam_opacity = (float)j["beam"]["opacity"].number(0.3);
    }
    if (j["bake"].type == Json::Obj) {
        r.bake = true, r.bk = bake_of(j["bake"]);
        r.ao_floor = (float)j["bake"]["ao_floor"].number(0.08), r.into_colour = j["bake"]["into"].string() == "colour";
        Json rest;
        rest.type = Json::Obj;
        for (const auto &[k, v] : r.bk.rest.obj) if (k != "ao_floor" && k != "into") rest.obj.emplace_back(k, v);
        r.bk.rest = rest;
    }
    r.navrect = j["navmesh"].string() == "rect", r.ramps = !j.has("ramps") || j["ramps"].b, r.new_items = j["new_items"].b;
    for (size_t i = 0; i < j["movers"].size(); i++) {
        const Json &m = j["movers"][i];
        PMover x;
        x.model = m["model"].string(), rd3(m["pos"], x.pos), x.speed = (float)m["speed"].number(30);
        std::string a = m["axis"].string();
        x.axis = a == "x" ? 0 : a == "z" ? 2 : 1;
        r.movers.push_back(x);
    }
    for (size_t i = 0; i < j["items"].size(); i++) {
        PItem x;
        x.item = j["items"][i]["item"].integer(1613), rd3(j["items"][i]["pos"], x.pos), x.yaw = (float)j["items"][i]["yaw"].number();
        r.items.push_back(x);
    }
    for (size_t i = 0; i < j["placements"].size(); i++) {
        const Json &p = j["placements"][i];
        PPlace x;
        x.area = p["area"].string(), x.kind = p["kind"].string(), x.copy_of = p["copy_of"].string(), x.from = p["from"].string();
        rd3(p["pos"], x.pos), x.yaw = (float)p["yaw"].number(), x.item = p["item"].integer(0);
        r.places.push_back(x);
    }
    return true;
}

void pla_values(Game &g) {
    if (g_p.loaded) return;
    g_p.loaded = true;
    std::vector<PlaRow> rows;
    std::string err;
    if (pla_list(g, false, rows, err))
        for (const PlaRow &r : rows) g_p.areas.push_back(r.name);
    g_p.obj_items = pla_item_object_items(g);
}

std::string item_name(Game &g, int item) {
    const std::string dat = "bin/message/English/common/itemname.dat";
    if (!messages().get(g, dat)) return "";
    return messages().text(dat, (size_t)item);
}

bool area_combo(const char *label, std::string &v, float w = 200) {
    bool ch = false;
    ImGui::SetNextItemWidth(w);
    if (ImGui::BeginCombo(label, v.c_str())) {
        for (const std::string &a : g_p.areas)
            if (ImGui::Selectable(a.c_str(), a == v)) v = a, ch = true;
        ImGui::EndCombo();
    }
    if (ch) g_r.dirty = true;
    return ch;
}

bool item_input(Game &g, const char *label, int &item) {
    ImGui::SetNextItemWidth(90);
    bool ch = ImGui::InputInt(label, &item, 0);
    if (ch) g_r.dirty = true;
    ImGui::SameLine();
    std::string nm = item_name(g, item);
    bool known = std::find(g_p.obj_items.begin(), g_p.obj_items.end(), item) != g_p.obj_items.end();
    ImGui::TextDisabled("%s%s", nm.empty() ? "?" : nm.c_str(), known ? "" : " (an item object of its own - tick New item objects)");
    if (ImGui::IsItemHovered()) {
        std::string t = "Items the game's item spots give (no new object needed):\n";
        int k = 0;
        for (int it : g_p.obj_items) t += std::to_string(it) + " " + item_name(g, it) + (++k % 4 ? "   " : "\n");
        ImGui::SetTooltip("%s", t.c_str());
    }
    return ch;
}

void pla_editor(Game &g) {
    PRoom &r = g_p.room;
    pla_values(g);
    if (g_r.room.model != r.model || !g_r.room.boxes.empty()) g_r.room.model = r.model, g_r.room.boxes.clear();  // (the preview's model)
    if (g_p.open_all) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader("Map", ImGuiTreeNodeFlags_DefaultOpen)) {
        text("Area name", r.area, 200, "ha_<yourprefix>");
        ImGui::SameLine(), ImGui::TextDisabled("(unique: a prefix of your own)");
        text("Place name", r.name);
        text("Model", r.model, 420, ".glb / .gltf / .obj / .fbx beside the room file");
        if (ImGui::IsItemDeactivatedAfterEdit()) g_r.preview_of.clear();
        text("Collision model", r.collision, 420, "(empty: the model's own triangles) - materials attribute_* give surfaces");
        ImGui::TextDisabled("Materials: any number; lz_beam... = light beams, water / water_<kind> = water (wade in it).");
        ImGui::SeparatorText("The way in (a door in one of the game's areas)");
        area_combo("Outside area", r.outside);
        ImGui::SameLine(), ImGui::SetNextItemWidth(200);
        if (ImGui::DragFloat3("##in", r.in, 0.05f, -5000, 5000, "%.2f")) g_r.dirty = true;
        ImGui::SameLine(), ImGui::SetNextItemWidth(70);
        if (ImGui::DragFloat("yaw##iny", &r.in_yaw, 1, -360, 360, "%.1f")) g_r.dirty = true;
        ImGui::TextDisabled("(stand there in the game: Lua player.pos(); the default is beside Jubilife's photo studio)");
        if (ImGui::RadioButton("The way out (where you arrive; in the model's frame, you come out facing +x)", g_r.pick.kind == 0)) g_r.pick = {0, 0};
        pos_row("exit", r.exit);
        bool gen = !r.navrect;
        if (ImGui::Checkbox("Generated navmesh", &gen)) r.navrect = !gen, g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Made from the collision (walls cut out, slopes followed); off: one rectangle over the room");
        ImGui::SameLine();
        if (ImGui::Checkbox("Stair ramps", &r.ramps)) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Arceus's player doesn't step up 0.25 m risers: ramps laid on the step edges in the collision");
        ImGui::SameLine(), ImGui::SetNextItemWidth(100);
        if (ImGui::DragFloat("Tiles (m, 0 = off)", &r.tiles, 1, 0, 512, "%.0f")) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A big map cut into square tiles, each a model of its own (the game leaves out what's off screen)");
    }
    if (g_p.open_all) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader("Atmosphere and light")) {
        if (ImGui::Checkbox("Fog", &r.fog)) g_r.dirty = true;
        if (r.fog) {
            ImGui::SameLine(), ImGui::SetNextItemWidth(80);
            if (ImGui::DragFloat("from (m)", &r.fog_near, 0.5f, 0, 2000, "%.0f")) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(80);
            if (ImGui::DragFloat("full at (m)", &r.fog_far, 0.5f, 1, 5000, "%.0f")) g_r.dirty = true;
            ImGui::SameLine();
            if (ImGui::ColorEdit3("##fogc", r.fog_col, ImGuiColorEditFlags_NoInputs)) g_r.dirty = true;
        }
        if (ImGui::Checkbox("Overcast sky", &r.sky)) g_r.dirty = true;
        if (r.sky) {
            ImGui::SameLine();
            if (ImGui::ColorEdit3("##skyc", r.sky_col, ImGuiColorEditFlags_NoInputs)) g_r.dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Checkbox("Own light set", &r.env)) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("An env set of the area's own (fog and sky give it one anyway): the photo studio's light, copied");
        sky_editor(r.skybox, rooms_dir(g), false);
        ImGui::SeparatorText("Light beams (materials named lz_beam...)");
        if (ImGui::ColorEdit3("Beam colour", r.beam_col, ImGuiColorEditFlags_NoInputs)) g_r.dirty = true;
        ImGui::SameLine(), ImGui::SetNextItemWidth(90);
        if (ImGui::DragFloat("Glow", &r.beam_glow, 0.05f, 0, 50)) g_r.dirty = true;
        ImGui::SameLine(), ImGui::SetNextItemWidth(90);
        if (ImGui::SliderFloat("Opacity", &r.beam_opacity, 0, 1)) g_r.dirty = true;
        ImGui::SameLine(), ImGui::TextDisabled("(a picture of their own: its alpha fades them)");
        if (ImGui::Checkbox("Baked light", &r.bake)) g_r.dirty = true;
        ImGui::SameLine(), ImGui::TextDisabled("(Arceus rooms have no light maps: baked into the AO map, and the colour)");
        if (r.bake) {
            ImGui::Indent();
            if (ImGui::Checkbox("Into the colour too", &r.into_colour)) g_r.dirty = true;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's AO shades only the ambient light (~7%%): into the colour the bake shows whole");
            ImGui::SameLine(), ImGui::SetNextItemWidth(100);
            if (ImGui::SliderFloat("Darkest", &r.ao_floor, 0, 0.5f)) g_r.dirty = true;
            ImGui::Unindent();
            bake_editor(r.bk);
        }
    }
    if (g_p.open_all) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader(("Moving parts (" + std::to_string(r.movers.size()) + ")###movers").c_str())) {
        for (size_t i = 0; i < r.movers.size(); i++) {
            PMover &m = r.movers[i];
            ImGui::PushID((int)(800 + i));
            if (ImGui::RadioButton("##sel", g_r.pick.kind == 2 && g_r.pick.index == (int)i)) g_r.pick = {2, (int)i};
            ImGui::SameLine(), text("##m", m.model, 260, "model .glb, modelled round its pivot");
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.movers.erase(r.movers.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            pos_row("p", m.pos);
            ImGui::SameLine(), ImGui::SetNextItemWidth(60);
            if (ImGui::Combo("axis", &m.axis, "x\0y\0z\0")) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(80);
            if (ImGui::DragFloat("deg/s", &m.speed, 0.5f, -720, 720, "%.0f")) g_r.dirty = true;
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add a moving part")) r.movers.push_back(PMover()), g_r.pick = {2, (int)r.movers.size() - 1}, g_r.dirty = true;
        ImGui::SameLine(), ImGui::TextDisabled("(turning round its pivot - on Jubilife's water wheel's skeleton)");
    }
    if (g_p.open_all) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader(("Item spots in the room (" + std::to_string(r.items.size()) + ")###items").c_str())) {
        for (size_t i = 0; i < r.items.size(); i++) {
            ImGui::PushID((int)(900 + i));
            if (ImGui::RadioButton("##sel", g_r.pick.kind == 4 && g_r.pick.index == (int)i)) g_r.pick = {4, (int)i};
            ImGui::SameLine(), item_input(g, "item", r.items[i].item);
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.items.erase(r.items.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            pos_row("p", r.items[i].pos, &r.items[i].yaw);
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add an item spot")) r.items.push_back(PItem()), g_r.pick = {4, (int)r.items.size() - 1}, g_r.dirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("New item objects", &r.new_items)) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Items no game item spot gives get an item object of their own (and its row in the game's registry)");
    }
    if (g_p.open_all) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader(("In the open world (" + std::to_string(r.places.size()) + ")###places").c_str())) {
        ImGui::TextDisabled("Copies of an area's own entries, moved: positions in that area (stand there: Lua player.pos()).");
        for (size_t i = 0; i < r.places.size(); i++) {
            PPlace &p = r.places[i];
            ImGui::PushID((int)(1000 + i));
            ImGui::Separator();
            area_combo("##area", p.area, 160);
            ImGui::SameLine(), ImGui::SetNextItemWidth(170);
            if (ImGui::BeginCombo("##kind", p.kind.c_str())) {
                for (size_t k = 0; k < sizeof kPlaKinds / sizeof *kPlaKinds; k++)
                    if (ImGui::Selectable((std::string(kPlaKinds[k]) + "  - " + kPlaKindWhat[k]).c_str(), p.kind == kPlaKinds[k])) p.kind = kPlaKinds[k], g_r.dirty = true;
                ImGui::EndCombo();
            }
            ImGui::SameLine(), text("copy of", p.copy_of, 90, "first");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The entry copied: its name, or #<n> by place (many are named \"none\"); empty: the first");
            ImGui::SameLine(), text("from", p.from, 90, "this area");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Another area whose entry is copied - when this area has none of that kind");
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) { r.places.erase(r.places.begin() + (long)i); g_r.dirty = true; ImGui::PopID(); break; }
            ImGui::SetNextItemWidth(260);
            if (ImGui::DragFloat3("##pos", p.pos, 0.05f, -5000, 5000, "%.2f")) g_r.dirty = true;
            ImGui::SameLine(), ImGui::SetNextItemWidth(70);
            if (ImGui::DragFloat("yaw", &p.yaw, 1, -360, 360, "%.0f")) g_r.dirty = true;
            if (p.kind == "item") ImGui::SameLine(), item_input(g, "item##it", p.item);
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add a placement")) {
            PPlace p;
            if (!r.places.empty()) p = r.places.back(), p.pos[0] += 2;
            r.places.push_back(p), g_r.dirty = true;
        }
    }
}

void pla_preview(Game &g) {
    refresh_preview(g);
    float side = std::min(ImGui::GetContentRegionAvail().x, 520.f);
    if (!g_r.preview_ok) { ImGui::TextDisabled("(no picture yet: set the model)"); return; }
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)(intptr_t)g_r.tex, ImVec2(side, side));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    auto sc = [&](const float *p) { return ImVec2(at.x + (p[0] - g_r.lo[0]) / (g_r.hi[0] - g_r.lo[0]) * side, at.y + (p[2] - g_r.lo[1]) / (g_r.hi[1] - g_r.lo[1]) * side); };
    auto mark = [&](const float *p, ImU32 col, const char *tag, bool picked) {
        ImVec2 c = sc(p);
        dl->AddCircleFilled(c, picked ? 8.f : 6.f, col);
        if (picked) dl->AddCircle(c, 11, IM_COL32(255, 255, 255, 255), 0, 2);
        dl->AddText(ImVec2(c.x + 8, c.y - 8), IM_COL32(20, 20, 20, 255), tag);
    };
    PRoom &r = g_p.room;
    mark(r.exit, IM_COL32(40, 150, 255, 255), "exit", g_r.pick.kind == 0);
    { ImVec2 c = sc(r.exit); dl->AddLine(c, ImVec2(c.x + 16, c.y), IM_COL32(40, 150, 255, 255), 2); }  // (you come out facing +x)
    for (size_t i = 0; i < r.movers.size(); i++) mark(r.movers[i].pos, IM_COL32(150, 110, 60, 255), "mover", g_r.pick.kind == 2 && g_r.pick.index == (int)i);
    for (size_t i = 0; i < r.items.size(); i++) mark(r.items[i].pos, IM_COL32(220, 40, 40, 255), "item", g_r.pick.kind == 4 && g_r.pick.index == (int)i);
    float *pp = g_r.pick.kind == 0 ? r.exit : g_r.pick.kind == 2 && g_r.pick.index < (int)r.movers.size() ? r.movers[g_r.pick.index].pos
              : g_r.pick.kind == 4 && g_r.pick.index < (int)r.items.size() ? r.items[g_r.pick.index].pos : nullptr;
    if (ImGui::IsItemHovered()) {
        ImVec2 m = ImGui::GetMousePos();
        float x = g_r.lo[0] + (m.x - at.x) / side * (g_r.hi[0] - g_r.lo[0]), z = g_r.lo[1] + (m.y - at.y) / side * (g_r.hi[1] - g_r.lo[1]);
        ImGui::SetTooltip("x %.2f  z %.2f%s", x, z, pp ? "\nclick: put the picked one here" : "\n(pick one in the list to place it)");
        if (ImGui::IsMouseClicked(0) && pp) pp[0] = std::round(x * 20) / 20, pp[2] = std::round(z * 20) / 20, g_r.dirty = true;
    }
    ImGui::TextDisabled("North (-z) up, the model's frame. Blue: the way out, red: item spots, brown: moving parts.");
}

bool pla_load_file(Game &g, const std::string &name) {
    Bytes b;
    Json j;
    std::string err, p = rooms_dir(g) + "/" + name;
    if (!read_file(p, b) || !Json::parse(std::string(b.begin(), b.end()), j, err) || !pla_from_json(j, g_p.room, err)) {
        g_r.status = p + ": " + (err.empty() ? "can't read" : err);
        return false;
    }
    g_r.file = name, g_r.dirty = false, g_r.preview_of.clear(), g_r.pick = Pick();
    g_r.room.model = g_p.room.model;  // (the preview's model)
    g_r.status = "Loaded " + p;
    return true;
}

bool pla_save_file(Game &g) {
    std::error_code ec;
    fs::create_directories(rooms_dir(g), ec);
    if (g_r.file.empty()) g_r.file = g_p.room.area + ".json";
    std::ofstream o(rooms_dir(g) + "/" + g_r.file, std::ios::trunc);
    o << pla_to_json(g_p.room);
    if (!o) { g_r.status = "Can't write " + rooms_dir(g) + "/" + g_r.file; return false; }
    g_r.dirty = false;
    list_files(g);
    return true;
}

bool pla_build(Game &g) {
    if (!pla_save_file(g)) return false;
    Json j;
    std::string err, log;
    if (!Json::parse(pla_to_json(g_p.room), j, err)) { g_r.status = "Not built: " + err; return false; }
    bool ok = pla_room_build(g, j, rooms_dir(g), log, err);
    g_r.status = log + (ok ? "Built into the mod. Turn it on in the recomp's start screen (Mods) and walk through the door (a save past the opening story)."
                           : "Not built: " + err);
    return ok;
}

void pla_new_room(const std::string &area) {
    g_p.room = PRoom();
    g_p.room.area = area;
    g_r.file = area + ".json", g_r.room.model.clear();
    g_r.dirty = true, g_r.preview_of.clear(), g_r.pick = Pick();
}

}  // namespace

void rooms_window(Game &g, bool *open) {
    if (!*open) return;
    ImGui::SetNextWindowSize(ImVec2(1180, 820), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Room Builder", open)) { ImGui::End(); return; }
    const bool pla = g.kind() == GameKind::Arceus;
    if (g.kind() != GameKind::ZA && !pla) { ImGui::TextWrapped("The Room Builder makes new maps for Legends: Z-A and Legends: Arceus (open a game folder)."); ImGui::End(); return; }
    if (g.mod().empty()) { ImGui::TextWrapped("Open or make a mod first (File > New mod): the rooms are built into it."); ImGui::End(); return; }
    if (g_r.mod != g.mod()) g_r.mod = g.mod(), list_files(g), g_r.file.clear(), g_r.room = Room(), g_p.room = PRoom(), g_r.preview_of.clear();
    if (pla) {  // (Arceus: formats/pla_room.h - a new area through a door, and placements in the game's own areas)
        ImGui::TextDisabled("%s  (Legends: Arceus)", rooms_dir(g).c_str());
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("Room", g_r.file.empty() ? "(new)" : g_r.file.c_str())) {
            for (const std::string &f : g_r.files)
                if (ImGui::Selectable(f.c_str(), f == g_r.file)) pla_load_file(g, f);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        static char pnm[64] = "ha_lzroom";
        ImGui::SetNextItemWidth(140);
        ImGui::InputText("##pnew", pnm, sizeof pnm);
        ImGui::SameLine();
        if (ImGui::Button("New room")) pla_new_room(pnm);
        ImGui::SameLine();
        if (ImGui::Button(g_r.dirty ? "Save*" : "Save")) pla_save_file(g) && (g_r.status = "Saved " + rooms_dir(g) + "/" + g_r.file, true);
        ImGui::SameLine();
        if (ImGui::Button("Build into the mod")) pla_build(g);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The area (a copy of Jubilife's photo studio): its model, collision, navmesh, doors, place name, light and fog,\n"
                              "moving parts, light beams, item spots - and the placements in the game's own areas - into the open mod.");
        if (ImGui::BeginTable("rb", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
            ImGui::TableNextColumn();
            ImGui::BeginChild("ed", ImVec2(0, -110));
            pla_editor(g);
            ImGui::EndChild();
            ImGui::TableNextColumn();
            pla_preview(g);
            ImGui::EndTable();
        }
        ImGui::BeginChild("status", ImVec2(0, 0), ImGuiChildFlags_Borders);
        ImGui::TextWrapped("%s", g_r.status.c_str());
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%s", rooms_dir(g).c_str());
    ImGui::SetNextItemWidth(220);
    if (ImGui::BeginCombo("Room", g_r.file.empty() ? "(new)" : g_r.file.c_str())) {
        for (const std::string &f : g_r.files)
            if (ImGui::Selectable(f.c_str(), f == g_r.file)) load_file(g, f);
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    static char nm[64] = "t1_lzroom";
    ImGui::SetNextItemWidth(140);
    ImGui::InputText("##new", nm, sizeof nm);
    ImGui::SameLine();
    if (ImGui::Button("New room")) new_room(g, nm);
    ImGui::SameLine();
    if (ImGui::Button(g_r.dirty ? "Save*" : "Save")) save_file(g) && (g_r.status = "Saved " + rooms_dir(g) + "/" + g_r.file, true);
    ImGui::SameLine();
    if (ImGui::Button("Build into the mod")) build(g);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Its model, scenes, collision, doors (and the doors in, in their maps), place name, light, people,\n"
                          "item balls, wild Pokemon, navmesh and minimap - into the open mod. Saves made inside it stay safe\n"
                          "if the mod is taken out (the recomp puts the player outside its door).");
    if (ImGui::BeginTable("rb", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableNextColumn();
        ImGui::BeginChild("ed", ImVec2(0, -110));
        editor(g);
        ImGui::EndChild();
        ImGui::TableNextColumn();
        preview(g);
        ImGui::EndTable();
    }
    ImGui::BeginChild("status", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::TextWrapped("%s", g_r.status.c_str());
    ImGui::EndChild();
    ImGui::End();
}

void rooms_test(Game &g) {
    const char *t = std::getenv("LS_TEST_ROOM");
    if (!t || g.mod().empty()) return;
    std::string s = t, src = s.substr(0, s.find('|'));
    std::error_code ec;
    fs::create_directories(rooms_dir(g), ec);
    std::string name = fs::path(src).filename().string();
    if (!src.empty()) {  // (the file and what it names beside it: the model, the collision file)
        fs::copy_file(src, rooms_dir(g) + "/" + name, fs::copy_options::overwrite_existing, ec);
        Bytes b;
        Json j;
        std::string err;
        if (read_file(src, b) && Json::parse(std::string(b.begin(), b.end()), j, err))
            for (const char *k : {"model", "collision"})  // (and an Arceus room's movers' models, below)
                if (j[k].type == Json::Str && !j[k].string().empty() && j[k].string().find(".trmdl") == std::string::npos && j[k].string()[0] != '/')
                    fs::copy_file(fs::path(src).parent_path() / j[k].string(), rooms_dir(g) + "/" + j[k].string(), fs::copy_options::overwrite_existing, ec);
        for (size_t i = 0; i < j["movers"].size(); i++) {
            std::string m = j["movers"][i]["model"].string();
            if (!m.empty() && m[0] != '/') fs::copy_file(fs::path(src).parent_path() / m, rooms_dir(g) + "/" + m, fs::copy_options::overwrite_existing, ec);
        }
    }
    list_files(g);
    g_r.mod = g.mod();
    if (g.kind() == GameKind::Arceus) {  // (an Arceus room file: the window's own load, save and build - formats/pla_room.h)
        bool ok = pla_load_file(g, name);
        if (ok) g_r.dirty = true;
        g_p.open_all = s.find("|open") != std::string::npos;
        if (ok && s.find("|build") != std::string::npos) ok = pla_build(g);
        std::fprintf(stderr, "LS_TEST_ROOM (Arceus): %s - %zu movers, %zu item spots, %zu placements; %s\n", g_p.room.area.c_str(), g_p.room.movers.size(),
                     g_p.room.items.size(), g_p.room.places.size(), g_r.status.c_str());
        return;
    }
    load_file(g, name);
    if (s.find("|build") != std::string::npos) build(g);
    std::fprintf(stderr, "LS_TEST_ROOM: %s - %zu boxes, %zu props, %zu people, %zu items, %zu wild; %s\n", g_r.room.map.c_str(), g_r.room.boxes.size(),
                 g_r.room.props.size(), g_r.room.npcs.size(), g_r.room.items.size(), g_r.room.pokemon.size(), g_r.status.c_str());
    if (s.find("|pick") != std::string::npos && !g_r.room.npcs.empty()) g_r.pick = {3, 0};
}

}  // namespace ls
