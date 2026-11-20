// The level editor's 3D view: a level's models drawn into a texture shown in an ImGui window, an orbit / fly camera,
// click to select (a ray against each object's box in its own space), and a gizmo that moves, turns or scales the
// selection (Level::set_world writes the game's own placement bytes).
#pragma once
#include <functional>
#include <array>
#include <map>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "../formats/events.h"
#include "../formats/level.h"
#include "../formats/navmesh.h"
#include "../formats/skeleton.h"
#include "../formats/model.h"
#include "texcache.h"
#include "../formats/npc.h"

namespace ls {

class EvPlayer;

class LevelView {
    friend class EvPlayer;  // (app/evplay: an event played in the view moves its characters and camera)
public:
    LevelView();
    ~LevelView();
    bool open(Game &g, const std::string &scene, std::string &err);  // (loads the level; models upload over the next frames)
    bool is_open() const { return level_ != nullptr; }
    bool dirty() const {
        if (level_) for (const LevelFile &f : level_->files) if (f.dirty) return true;
        return false;
    }
    Level *level() { return level_.get(); }
    // Arceus's events over the level (formats/events): trigger zones as boxes, paths as lines; a zone can be selected
    void show_events(bool on) { ev_on_ = on, ev_built_ = false; }
    bool play_event(Game &g, const std::string &script, std::string &err);  // (Arceus: the event played in the view)
    bool playing() const;
    void stop_event();
    bool events_on() const { return ev_on_; }
    const std::string &selected_zone() const { return ev_sel_; }
    void select_zone(const std::string &name) { ev_sel_ = name, ev_built_ = false; }
    bool zone_center(Game &g, const std::string &name, float out[3]);  // (its first placement)
    void focus_on(const float p[3], float dist) { for (int c = 0; c < 3; c++) target_[c] = p[c]; dist_ = dist; }
    void show_navmesh(Game &g, bool on) { nav_on_ = on; if (on && level_ && nav_files_.empty()) nav_files_ = navmesh_files(g, level_->scene_path); }
    int selected() const { return sel_; }
    void select(int obj);
    void frame_selection();
    void set_camera(const float target[3], float yaw, float pitch, float dist) {
        for (int c = 0; c < 3; c++) target_[c] = target[c];
        yaw_ = yaw, pitch_ = pitch, dist_ = dist;
    }
    int find_object(const std::string &part) const;
    void note_change(const char *what);  // (before the selection's placement changes: for undo)
    void sync_models();
    bool hidden(int obj) const;  // (the story / distance filter; an event playing may show or hide it)
    // (what decides which objects show - the level, its layers' checkboxes, the story filter, the NPC distance (by the
    // metre) - as one number: lists of the shown objects are rebuilt only when it changes; an event playing changes it
    // every frame)
    uint64_t shown_key() const;
    uint64_t hidden_key() const { return hidden_key_; }  // (changes when the story / distance filter was redone)
    void shown_changed() { hidden_key_ = obj_key_ = 0, shown_rev_++; }  // (something else it depends on changed: spawns, types)
    bool has_npcs() const { return has_npcs_; }
    // the story point everything's shown at (NPCs, Pokemon, trigger zones, the Events panel's "at the story point"):
    // nullptr when Story point is off
    const StoryState *story_point(Game &g) { if (!story_on_) return nullptr; story_state(g); return &story_; }
    void set_dlc(int dlc) { story_.dlc = dlc; }
    void set_story(bool on, int phase, bool day, float radius) { story_on_ = on, story_.phase = phase, story_.day = day, npc_radius_ = radius; }
    int story_point() const { return story_on_ ? story_.phase : -1; }
    // (Z-A) the flags and works the story filter's point has set - SYS_WORK_PHASE / SYS_WORK_DLC_PHASE too: Play here
    // at a story point writes them into the save copy
    void story_values(Game &g, std::map<std::string, int> &flags, std::map<std::string, int> &works);  // (the story filter's phase while it's on: Play here plays there; -1 off)
    void add_npcs(Game &g, Level &lv);
    void refresh_spawners(Game &g);  // (their spawns changed: every Pokemon spawner's model and note again)
    // the selection copied (a metre along x) / deleted; a game model added with its bottom's middle at pos (Z-A)
    void duplicate_selected(Game &g);
    struct StoryPoint { int value = 0; std::string label, search; int dlc = 0; };  // (a point of the story to show the level at; dlc: Z-A's DLC phase)
    void copy_selected();                        // (Ctrl+C: remembered for paste)
    void paste(Game &g, const float at[3]);      // (Ctrl+V: a copy of what was copied, placed at `at`)
    bool can_paste() const { return clip_.ok; }
    void delete_selected(Game &g);
    void add_model(Game &g, const std::string &model, const float pos[3]);
    // the Add menu's items (a submenu or the menu bar's): new things at at (the spot clicked, or where the camera looks)
    void add_menu_items(Game &g, const float at[3]);
    void add_npc(Game &g, const float at[3]);                    // (Arceus: a villager standing there, always; Z-A: a copy of the nearest NPC)
    void add_zone(Game &g, const float at[3]);                   // (Arceus: a trigger zone there saying a new line)
    void add_talk(Game &g, int npc);                             // (Arceus: talking to that NPC says a new line)
    void add_spawner(Game &g, const float at[3]);                // (a copy of the nearest Pokemon spawner, there)
    bool set_npc_character(Game &g, int npc, uint64_t chara);    // (Arceus: its look)
    // (Arceus: its name - a namelist label hash, 0 its character's - and its lines' name boxes: the lines its talk
    // triggers say and its walk events' lines)
    bool set_npc_name(Game &g, int npc, uint64_t name_label);
    std::string add_status;  // (the last addition: what was made)
    // a walk route for an NPC (Arceus): points clicked in the view (on the navmesh when it's shown), then made an event
    // that walks it through them, run when you talk to it
    void start_route(int npc) { route_npc_ = npc, route_pts_.clear(), route_lines_.clear(); }
    bool route_active() const { return route_npc_ >= 0; }
    bool route_add(float p[3]) { if (route_npc_ < 0) return false; bool on = snap_to_nav(p); route_pts_.push_back({p[0], p[1], p[2]}); return on; }  // (tests)
    void route_done(Game &g) { finish_route(g); }  // (tests)
    void navmesh_now(Game &g) { if (nav_on_ && (nav_loaded_ != nav_file_ || nav_loaded_mesh_ != nav_mesh_)) load_navmesh(g); }  // (loaded at once, not next frame)
    // draws the "Level" window (viewport + toolbar); returns true when the placement changed this frame
    bool window(Game &g);
    void objects_window();
    void properties_window(Game &g);
    std::string status;
    bool want_controls = false;  // ("?" pressed)
    std::string want_model;  // ("Edit model" pressed: main opens it in the animation editor)
    bool zone_clicked = false;  // (an event zone was clicked: main brings the Events panel forward)
    // the right-click menu's requests, carried out by main (file dialogs, the other editors)
    // (LuaNpc: Z-A's Add > NPC - a new townsperson written into the mod's Lua, ask_point, ask_path the NPC data it looks like)
    enum class Ask { None, Materials, ExportModel, ImportModel, ExportTexture, ReplaceTexture, ShowFile, PlayHere, LuaNpc };
    Ask ask = Ask::None;
    std::string ask_path;
    float ask_point[3] = {0, 0, 0};  // (PlayHere: the spot right-clicked)
    // marks drawn over the level: the mod's Lua townspeople (scriptpanel.cpp), their routes as lines
    // (col: 0 the townspeople's blue, else ABGR; ring: a circle of that many metres around it - a quest's place)
    struct Mark { float p[3] = {0, 0, 0}; std::string text; std::vector<std::array<float, 3>> route; uint32_t col = 0; float ring = 0; };
    void set_marks(std::vector<Mark> m) { marks_ = std::move(m); }
    void set_quest_marks(std::vector<Mark> m) { quest_marks_ = std::move(m); }  // (the Quest Builder's: the quest open)
    const float *camera_target() const { return target_; }
    bool focus = false;  // (bring the Level window to the front next frame)

private:
    struct GpuPart { int first, count; DrawMaterial mat; };
    // a model that plays its idle (an NPC's part, a Pokemon): the unposed mesh, its skeleton and animation, posed again
    // each frame while one of its objects is near the camera (all its objects share the pose)
    struct Posed {
        Skeleton sk;
        Animation an;
        std::vector<float> pos, nrm, uv;
        std::vector<uint8_t> joints;
        std::vector<float> weights;
        float nearest = 1e30f;  // (this frame: its nearest drawn object's distance; not "near": a Windows macro)
        float phase = 0;        // (seconds: models start at different points of their loops)
    };
    struct GpuModel {
        std::shared_ptr<Posed> posed;
        unsigned vao = 0, vbo = 0, ibo = 0;
        int count = 0;
        std::vector<GpuPart> parts;
        float lo[3], hi[3];
        bool tried = false, ok = false;
        int8_t glows = -1;          // (has additive parts: -1 not looked yet)
        std::vector<float> pos;     // (kept for picking: the triangles under the mouse)
        std::vector<uint32_t> idx;
    };
    void ensure_gl();
    void ensure_target(int w, int h);
    void upload_some(Game &g, int budget);
    void render(int w, int h);
    int pick(float mx, float my, int w, int h, float *point = nullptr);  // (point: where the ray hit it, in the world)
    // objects added, copied, removed: the scene file changed (one undo step: the file as it was, the level loaded
    // again), then the level loaded again with the unsaved files kept and the new object selected
    void restructure(Game &g, const std::string &label, int file, const std::function<bool(Level &, std::string &, int &, std::vector<uint32_t> &)> &op);
    void reload(Game &g);
    void adopt();  // (after a level is loaded: its layers' chapters, the NPC filter)
    void model_picker(Game &g);
    float menu_point_[3] = {0, 0, 0};
    void story_picker(Game &g);
    bool menu_point_ok_ = false, picker_open_ = false;
    struct Clip { bool ok = false; int scene = -1; std::string title; float pos[3] = {0, 0, 0}; } clip_;  // (the object copied: found again by these)
    char picker_filter_[128] = "";
    std::vector<std::string> picker_models_;
    bool hit_model(const GpuModel &gm, const float a[3], const float b[3], float &t) const;  // segment a-b against its triangles
    void view_proj(int w, int h, float view[16], float proj[16]);
    bool shown(int layer) const;
    void context_menu(Game &g);
    std::map<std::string, std::map<std::string, Material>> menu_mats_;  // (materials of the models a menu showed)
    std::unique_ptr<Level> level_;
    std::vector<GpuModel> gpu_;
    int sel_ = -1;
    MatShader shader_;
    unsigned fbo_ = 0, tex_ = 0, depth_ = 0;
    unsigned inst_vbo_ = 0;            // (each frame's visible copies' world matrices, by model: instanced draws)
    std::vector<float> inst_;
    std::vector<int> inst_order_, inst_start_;
    struct DrawRec { int model, layer, owner; };  // (each object's, packed: a city's 142,000 objects are 768 bytes each)
    std::vector<DrawRec> recs_;
    uint64_t recs_key_ = 0;
    int drawn_ = 0, culled_ = 0;       // (last frame: objects drawn, outside the view)
    int tw_ = 0, th_ = 0;
    bool textured_ = true;  // the game's textures (else a colour per material)
    // which NPCs show: by the story (a phase, day / night) and near the camera
    void update_hidden(Game &g);
    bool story_on_ = false, has_npcs_ = false;
    StoryState story_;
    std::map<std::string, int> story_flags_, story_works_;  // (story_.flags / works: the story's at story_.phase)
    long long story_state_of_ = -1;
    void story_state(Game &g);
    int ev_story_ = -2;  // (the story point the event overlay was built for: -1 off)
    float npc_radius_ = 0;  // (metres; 0: all)
    std::vector<char> hidden_;
    uint64_t hidden_key_ = 0, shown_rev_ = 0;
    std::vector<int> obj_list_;        // (the Objects panel's rows, for obj_key_)
    uint64_t obj_key_ = 0;
    std::vector<int> layer_chapter_;
    float target_[3] = {0, 0, 0}, yaw_ = 0.7f, pitch_ = 0.5f, dist_ = 60;
    int op_ = 0;            // 0 move, 1 rotate, 2 scale
    bool local_ = false;    // gizmo in the object's own axes
    bool helpers_ = false;  // also draw shadow / occluder / dither meshes
    bool fog_ = true;       // distance haze
    bool see_in_ = true;    // back faces culled: walls facing away vanish, rooms are seen into
    bool animate_ = !std::getenv("LS_NO_ANIMATE");  // characters and Pokemon play their idles (near the camera)
    double anim_time_ = 0;
    void animate(float dt);
    // the navmesh overlay (formats/navmesh.h): where characters can walk, translucent over the level; its outer
    // edges (no walkable face beyond) drawn darker
    bool nav_on_ = false;
    std::vector<float> nav_cpu_;  // (the navmesh shown: its triangles, 9 floats each, for snapping points onto it)
    bool snap_to_nav(float p[3]) const;
    int route_npc_ = -1;
    // Arceus's terrain sculpted (formats/terrain): the brush, a stroke's chunks as they were (one undo step a stroke)
    bool sculpt_ = false, stroking_ = false;
    int sculpt_mode_ = 0;
    float sculpt_radius_ = 8, sculpt_strength_ = 3, sculpt_level_ = 0;
    struct ChunkState { int chunk; Bytes hf, lh, ln, sl0, sl1; std::vector<uint8_t> sp0, sp1; };
    int paint_layer_ = 1;  // (Paint: the ground layer brushed in)
    void paint_refresh(int chunk, uint32_t bx0, uint32_t by0, uint32_t bx1, uint32_t by1);  // (its splat map's textures there)
    std::vector<ChunkState> stroke_before_;
    void sculpt_ui(Game &g);
public:
    // (tests: one stroke of the brush at x z - raise by metres)
    void paint_test(Game &g, float x, float z, int layer, float radius) {  // (tests: one full-strength stroke)
        sculpt_ = true, sculpt_mode_ = 4, paint_layer_ = layer, sculpt_radius_ = radius;
        float p[3] = {x, 0, z}, keep = sculpt_strength_;
        sculpt_strength_ = 4;
        sculpt_at(g, p, 1.0f);
        sculpt_end();
        sculpt_strength_ = keep;
    }
    void sculpt_test(Game &g, float x, float z, float metres) { sculpt_ = true; float p[3] = {x, 0, z}; sculpt_at(g, p, metres / sculpt_strength_); sculpt_end(); }
private:
    void sculpt_at(Game &g, const float p[3], float dt);
    void sculpt_refresh(int chunk, uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1);  // (the terrain mesh's vertices there)
    void sculpt_end();
    std::vector<std::array<float, 3>> route_pts_;
    bool route_run_ = false, route_follow_ = true;  // (follow: a real-time event, the player keeping control)
    std::vector<std::string> route_lines_;           // (per point: said as the NPC sets off for it)
    int route_warn_ = 0, route_style_ = 1;           // (come-back lines: none, the intro's, own; the lines' window)
    char route_back_[160] = "Hey, wait up! Follow me!";
    void route_ui(Game &g, float at_x, float at_y, int w, int h);
    void finish_route(Game &g);
    std::vector<std::string> nav_files_;  // (this level's first)
    int nav_file_ = 0, nav_mesh_ = 0, nav_meshes_ = 0, nav_loaded_ = -1, nav_loaded_mesh_ = -1;
    unsigned nav_vao_ = 0, nav_vbo_ = 0, nav_lvao_ = 0, nav_lvbo_ = 0;
    int nav_tris_ = 0, nav_lines_ = 0;
    std::string nav_status_;
    void load_navmesh(Game &g);
    bool ev_on_ = false, ev_built_ = false;
    std::string ev_sel_;
    unsigned ev_vao_ = 0, ev_vbo_ = 0, ev_lvao_ = 0, ev_lvbo_ = 0;
    int ev_tris_ = 0, ev_lines_ = 0;
    struct EvBox { std::string name; float c[3], half[3], yaw; bool story; };
    std::vector<EvBox> ev_boxes_;  // (this level's zones, for picking and labels)
    struct EvLabel { float p[3]; std::string text; };
    std::vector<EvLabel> ev_labels_;
    std::vector<Mark> marks_;
    std::vector<Mark> quest_marks_;
    void build_events(Game &g);
    std::string pick_zone(float mx, float my, int w, int h);
    std::unique_ptr<EvPlayer> play_;
    char filter_[128] = "";
};

}  // namespace ls
