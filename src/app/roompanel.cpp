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

struct Room {
    std::string map = "t1_lzroom", model, name = "My Room", copy = "t1_i003", music, ambience, weather, time;
    bool outdoor = false, navmesh = true, minimap = true, sky = false, light = false, bake = false;
    RBake bk;
    float brightness = 1, tint[3] = {1, 1, 1};
    std::vector<RBox> boxes;
    RDoor exit;
    std::vector<RDoor> doors, entrances;
    std::vector<RProp> props;
    std::vector<RNpc> npcs;
    std::vector<RItem> items;
    std::vector<RPoke> pokemon;
};

const char *kDoor = "field/model/t1/t1_i/t1_i001/t1_i001_elevatordoor.trmdl";
const char *kLumioseDoors = "world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn";

std::string q(const std::string &s) { return json_escape(s); }  // (quoted)
std::string f3(const float *v) { char b[96]; std::snprintf(b, sizeof b, "[%.3f, %.3f, %.3f]", v[0], v[1], v[2]); return b; }
std::string fl(float v) { char b[32]; std::snprintf(b, sizeof b, "%.3f", v); return b; }
void rd3(const Json &j, float *v) { for (size_t k = 0; k < 3 && k < j.size(); k++) v[k] = (float)j[k].number(); }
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
    return s + "]\n}\n";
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
        ImGui::SameLine();
        if (ImGui::Checkbox("Navigation mesh", &r.navmesh)) g_r.dirty = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where people and Pokemon walk: made from the room's collision (walls, solid props cut out)");
        ImGui::SameLine();
        if (ImGui::Checkbox("Minimap", &r.minimap)) g_r.dirty = true;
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
        if (r.bake) {
            RBake &b = r.bk;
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

}  // namespace

void rooms_window(Game &g, bool *open) {
    if (!*open) return;
    ImGui::SetNextWindowSize(ImVec2(1180, 820), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Room Builder", open)) { ImGui::End(); return; }
    if (g.kind() != GameKind::ZA) { ImGui::TextWrapped("The Room Builder makes new maps for Legends: Z-A (open its game folder)."); ImGui::End(); return; }
    if (g.mod().empty()) { ImGui::TextWrapped("Open or make a mod first (File > New mod): the rooms are built into it."); ImGui::End(); return; }
    if (g_r.mod != g.mod()) g_r.mod = g.mod(), list_files(g), g_r.file.clear(), g_r.room = Room(), g_r.preview_of.clear();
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
            for (const char *k : {"model", "collision"})
                if (j[k].type == Json::Str && !j[k].string().empty() && j[k].string().find(".trmdl") == std::string::npos && j[k].string()[0] != '/')
                    fs::copy_file(fs::path(src).parent_path() / j[k].string(), rooms_dir(g) + "/" + j[k].string(), fs::copy_options::overwrite_existing, ec);
    }
    list_files(g);
    g_r.mod = g.mod();
    load_file(g, name);
    if (s.find("|build") != std::string::npos) build(g);
    std::fprintf(stderr, "LS_TEST_ROOM: %s - %zu boxes, %zu props, %zu people, %zu items, %zu wild; %s\n", g_r.room.map.c_str(), g_r.room.boxes.size(),
                 g_r.room.props.size(), g_r.room.npcs.size(), g_r.room.items.size(), g_r.room.pokemon.size(), g_r.status.c_str());
    if (s.find("|pick") != std::string::npos && !g_r.room.npcs.empty()) g_r.pick = {3, 0};
}

}  // namespace ls
