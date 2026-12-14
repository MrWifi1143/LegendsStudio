// Legends Studio: an editor for the Pokemon Legends recomps (Arceus, Z-A). The window: a menu, then docked panels -
// Files (every file of the open game, searchable, the active mod's copies marked), Inspector (the selected file: hex,
// FlatBuffer tree, text), Log. Game files are only read; everything made goes into a mod folder (mods/<name>/romfs).
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <functional>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../fb/doc.h"
#include "../fb/inspect.h"
#include "../fb/reflection.h"
#include "../vfs/nso.h"
#include "../vfs/game.h"
#include "imgui.h"
#include "imgui_internal.h"  // (DockBuilder: the first start's layout)
// (after imgui.h)
#include "ImGuizmo.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "gl.h"
#include "animview.h"
#include "formats/za_save.h"
#include "formats/gltf.h"
#include "formats/texpack.h"
#include "formats/texture.h"
#include "texcache.h"
#include "formats/arceus_items.h"
#include "formats/terrain.h"
#include "formats/bseq.h"
#include "formats/trtml.h"
#include "formats/arceus_tables.h"
#include "formats/za_events.h"
#include "formats/za_lua.h"
#include "formats/importer.h"
#include "formats/rig.h"
#include "levelview.h"
#include "npcpanel.h"
#include "eventpanel.h"
#include "zaeventpanel.h"
#include "questpanel.h"
#include "scriptpanel.h"
#include "questbuilder.h"
#include "outfitpanel.h"
#include "roompanel.h"
#include "gameuipanel.h"
#include "play.h"
#include "formats/events.h"
#include "formats/message.h"
#include "formats/npc.h"
#include "formats/places.h"
#include "formats/pokemon.h"
#include "formats/quests.h"
#include "settings.h"
#include "setupguide.h"
#include "ui.h"
#include "undo.h"

namespace fs = std::filesystem;
using namespace ls;

namespace {

struct App {
    Settings set;
    std::unique_ptr<Game> game;
    std::vector<std::string> log;
    char filter[256] = "";
    std::vector<int> shown;  // files() indices passing the filter
    bool shown_dirty = true;
    int selected = -1;
    Bytes sel_data;
    std::string sel_err;
    fb::Node sel_tree;
    bool sel_is_fb = false;
    // the table view: the file decoded with its .bfbs schema (Z-A: <table>.bin beside <table>.bfbs); edits go to sel_edit
    bool sel_has_schema = false;
    fb::Schema sel_schema;
    fb::Value sel_value;
    Bytes sel_edit;
    bool sel_dirty = false;
    std::string schema_note;
    std::vector<std::string> mods;
    std::string pending_folder;  // (folder dialog results, from SDL's callback thread)
    int pending_kind = 0;        // 1 Z-A romfs, 2 Arceus romfs, 3 / 6 Z-A / Arceus mods folder, 4 / 5 Z-A / Arceus recomp folder
    SDL_Mutex *pending_lock = nullptr;
    SDL_Window *win = nullptr;
    std::string model_target;       // the .trmdl being exported / imported over
    std::string tex_target;         // the .bntx being exported / replaced
    std::string import_file;        // (the import window: a file chosen)
    float import_scale = 1;
    bool import_keep = false, show_import = false;
    int import_bones = 0;           // (ImportOptions::bones: 0 the game's, 1 add new bones, 2 its own skeleton)
    bool import_textures = false;
    // the animation import window: a glTF's animations made into the model's motions (formats/rig.h)
    bool show_anim_import = false;
    std::string anim_file, anim_model;
    GltfRig anim_rig;
    int anim_pick = 0, anim_target = 0;
    std::vector<std::string> anim_targets;  // (the picker: groups by motion name, "every motion", then each motion)
    bool anim_merge = true, anim_own_length = false;
    float anim_fps = 0;
    bool show_settings = false, show_new_mod = false;
    char new_mod[128] = "";
    std::atomic<bool> busy{false};  // (a background job owns the game: the panels wait)
    LevelView lv;                   // the level editor
    AnimView av;                    // the animation editor
    bool show_open_scene = false;
    char scene_filter[256] = "";
    std::vector<int> scenes;        // files() indices of the named scenes
    UiFonts fonts;
    bool fonts_dirty = true;        // (the atlas rebuilt before the next frame: the scale changed)
    int type_filter = 0;            // Files: 0 all, else one FileKind
    bool show_home = true;
    bool show_controls = false;
    bool show_outfits = false;  // (Tools > Outfit Builder)
    bool show_rooms = false;    // (Tools > Room Builder)
    std::string focus_window;  // (--focus: a panel brought to the front once the layout is up)
    int focus_frames = 0;
};

// what a file is, by its extension (the Files panel's filters and tags)
enum FileKind { FkAll, FkScene, FkModel, FkTexture, FkAnim, FkTable, FkOther };
FileKind kind_of(const std::string &p) {
    auto ends = [&](const char *e) { size_t n = std::strlen(e); return p.size() > n && p.compare(p.size() - n, n, e) == 0; };
    if (ends(".trscn")) return FkScene;
    if (ends(".trmdl")) return FkModel;
    if (ends(".bntx")) return FkTexture;
    if (ends(".tranm")) return FkAnim;
    if (ends(".bin") || ends(".bfbs")) return FkTable;
    return FkOther;
}
const char *kind_tag(FileKind k) {
    static const char *t[] = {"", "SCN", "MDL", "TEX", "ANM", "TBL", ""};
    return t[k];
}
ImVec4 kind_color(FileKind k) {
    switch (k) {
    case FkScene: return ImVec4(0.45f, 0.8f, 0.95f, 1);
    case FkModel: return ImVec4(0.95f, 0.72f, 0.35f, 1);
    case FkTexture: return ImVec4(0.75f, 0.55f, 0.95f, 1);
    case FkAnim: return ImVec4(0.5f, 0.9f, 0.55f, 1);
    case FkTable: return ImVec4(0.9f, 0.85f, 0.5f, 1);
    default: return ImVec4(0.6f, 0.6f, 0.65f, 1);
    }
}

App g;
void use_mod(const std::string &name);
void save_all();
bool anything_unsaved();
void play_game(const float *at, int story = -1);  // (at: a spot in the level, or nullptr; story: the point to play at, -1 the save's)
void save_table();
void do_undo();
void do_redo();

std::mutex g_log_lock;
void logf(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lk(g_log_lock);
    g.log.emplace_back(b);
    SDL_Log("%s", b);
}

std::string &mods_dir() { return g.game && g.game->kind() == GameKind::Arceus ? g.set.mods_pla : g.set.mods_za; }

static const char *kVersion = "0.50.0-alpha";

std::string names_file(GameKind k) { return Settings::dir() + (k == GameKind::ZA ? "/names_za.txt" : "/names_pla.txt"); }

void scan_mods() {
    g.mods.clear();
    std::error_code ec;
    if (mods_dir().empty() || !fs::is_directory(mods_dir(), ec)) return;
    for (auto &e : fs::directory_iterator(mods_dir(), ec))
        if (e.is_directory(ec) && fs::is_directory(e.path() / "romfs", ec)) g.mods.push_back(e.path().filename().string());
    std::sort(g.mods.begin(), g.mods.end());
}

void open_game(GameKind k) {
    const std::string &root = k == GameKind::ZA ? g.set.romfs_za : g.set.romfs_pla;
    if (root.empty()) { logf("Set the %s RomFS folder first (File > Settings)", game_title(k)); g.show_settings = true; return; }
    auto ng = std::make_unique<Game>();
    std::string err;
    const std::string &rc = k == GameKind::ZA ? g.set.recomp_za : g.set.recomp_pla;
    if (!rc.empty()) {  // (Oodle: this game's recomp decodes with its code)
        if (oodle_server_start(rc, err, k == GameKind::ZA ? g.set.recomp_exe_za : g.set.recomp_exe_pla)) logf("%s recomp's Oodle decoder running (%s)", k == GameKind::ZA ? "Z-A" : "Arceus", rc.c_str());
        else logf("%s", err.c_str());
        err.clear();
    }
    if (!ng->open(root, err)) { logf("Could not open %s: %s", root.c_str(), err.c_str()); return; }
    size_t learnt = ng->names().load_list(names_file(ng->kind()));
    ng->refresh_names();
    size_t named = 0;
    for (const FileRef &f : ng->files()) named += !f.path.empty();
    logf("Opened %s: %zu files, %zu named (%zu names remembered)", game_title(ng->kind()), ng->files().size(), named, learnt);
    g.game = std::move(ng);
    undo_stack().clear();
    npc_data() = NpcData();
    pokemon_data() = PokemonData();
    event_data() = EventData();  // (the mod's own triggers and scripts read again)
    quest_data() = QuestData();
    places_reset();
    messages().clear();
    textures().clear();
    scan_mods();
    g.set.last_game = k == GameKind::ZA ? "za" : "pla";
    g.set.save();
    g.selected = -1;
    g.shown_dirty = true;
}

void select_file(int i) {
    if (g.selected != i) undo_stack().drop(UndoOwner::Table);  // (the table edits were of the file shown)
    g.selected = i;
    g.sel_data.clear();
    g.sel_err.clear();
    g.sel_tree = fb::Node{};
    g.sel_is_fb = false;
    g.sel_has_schema = false;
    g.sel_schema = fb::Schema{};
    g.sel_value = fb::Value{};
    g.sel_edit.clear();
    g.sel_dirty = false;
    g.schema_note.clear();
    if (!g.game || i < 0) return;
    const FileRef &f = g.game->files()[i];
    if (!g.game->read(f, g.sel_data, g.sel_err)) return;
    if (f.path.size() > 4 && f.path.compare(f.path.size() - 4, 4, ".bin") == 0) {  // its schema, when the game has one
        std::string sp = f.path.substr(0, f.path.size() - 4) + ".bfbs";
        int si = g.game->find(fnv1a64(sp));
        if (si >= 0) {
            const FileRef &x = g.game->files()[si];
            {
                Bytes sb;
                std::string e;
                if (g.game->read(x, sb, e) && g.sel_schema.parse(sb.data(), sb.size(), e)) {
                    g.sel_edit = g.sel_data;
                    g.sel_value = fb::decode(g.sel_schema, g.sel_edit.data(), g.sel_edit.size());
                    g.sel_has_schema = true;
                } else g.schema_note = sp + ": " + e;
            }
        }
    }
    if (!g.sel_has_schema && g.game->kind() == GameKind::Arceus)  // (Arceus ships none: the editor's own, where it has one)
        if (const fb::Schema *as = arceus_schema(f.path)) {
            g.sel_schema = *as;
            g.sel_edit = g.sel_data;
            g.sel_value = fb::decode(g.sel_schema, g.sel_edit.data(), g.sel_edit.size());
            g.sel_has_schema = true;
            g.schema_note = "the editor's own schema for this table (Arceus ships none): fields named from the data";
        }
    if (g.game->kind() == GameKind::Arceus && f.path == "bin/pml/item/item.dat") g.sel_edit = g.sel_data;  // (the Items tab edits it)
    if (f.path.size() > 6 && f.path.compare(f.path.size() - 6, 6, ".trtml") == 0) g.sel_edit = g.sel_data;  // (the Timeline tab's)
    if (f.path.size() > 5 && f.path.compare(f.path.size() - 5, 5, ".bseq") == 0) g.sel_edit = g.sel_data;  // (the Cutscene tab's)
    g.sel_tree = fb::inspect(g.sel_data.data(), g.sel_data.size());
    g.sel_is_fb = g.sel_tree.label == "root" && g.sel_tree.value.rfind("table", 0) == 0;
    // the file may name others: learn them
    size_t n = g.game->names().discover(g.sel_data.data(), g.sel_data.size(), [&](uint64_t h) { return g.game->has_hash(h); });
    if (n) {
        g.game->refresh_names();
        g.game->names().save(names_file(g.game->kind()));
        g.shown_dirty = true;
        logf("Learnt %zu file names from this file", n);
    }
}

// Every file read once for the paths it names (Tools > Discover names); runs on a thread, results applied after
void discover_all() {
    if (!g.game) return;
    Game *gm = g.game.get();
    size_t found = 0, read = 0, failed = 0;
    for (int i : gm->read_order()) {
        const FileRef &f = gm->files()[i];
        Bytes b;
        std::string err;
        if (!gm->read(f, b, err)) { failed++; continue; }
        read++;
        found += gm->names().discover(b.data(), b.size(), [&](uint64_t h) { return gm->has_hash(h); });
    }
    {   // the game's code names tables (without their extension): exefs/main beside romfs/
        Bytes img;
        std::string err;
        if (nso_image(gm->exefs() + "/main", img, err))
            found += gm->names().discover(img.data(), img.size(), [&](uint64_t h) { return gm->has_hash(h); });
        else logf("(the game's code: %s)", err.c_str());
    }
    found += gm->names().expand([&](uint64_t h) { return gm->has_hash(h); });
    gm->refresh_names();
    found += gm->follow_scenes();
    gm->names().save(names_file(gm->kind()));
    g.shown_dirty = true;
    logf("Name discovery: %zu files read, %zu unreadable, %zu new names", read, failed, found);
    g.busy = false;
}

void open_level(const std::string &path) {
    if (!g.game) return;
    std::string err;
    if (g.lv.open(*g.game, path, err)) {
        std::string name = place_name(*g.game, path);
        logf("Level %s%s: %s", name.empty() ? "" : (name + " - ").c_str(), path.c_str(), g.lv.status.c_str());
        for (size_t i = 0; i < g.lv.level()->warnings.size() && i < 5; i++) logf("  %s", g.lv.level()->warnings[i].c_str());
    } else logf("Could not open %s: %s", path.c_str(), err.c_str());
}

void save_level() {
    Level *lv = g.lv.level();
    if (!lv || !g.game) return;
    int saved = 0;
    for (LevelFile &f : lv->files) {
        if (!f.dirty) continue;
        int fi = g.game->find(fnv1a64(f.path));
        if (fi < 0) continue;
        g.game->names().add(f.path);
        g.game->refresh_names();
        std::string err;
        if (g.game->write_mod(g.game->files()[fi], f.data, err)) f.dirty = false, saved++;
        else { logf("Not saved: %s", err.c_str()); return; }
    }
    g.shown_dirty = true;
    logf(saved ? "Saved %d level file(s) into the mod" : "Nothing changed in the level", saved);
}

void open_anim(const std::string &path) {
    if (!g.game) return;
    std::string err;
    if (g.av.hint_names.empty()) {  // (the other game's animation names: Arceus's packs share Z-A's naming)
        Names other;
        other.load_list(names_file(g.game->kind() == GameKind::ZA ? GameKind::Arceus : GameKind::ZA));
        for (const auto &[h, n] : other.all())
            if (n.size() > 6 && n.compare(n.size() - 6, 6, ".tranm") == 0) g.av.hint_names.push_back(n);
        if (g.av.hint_names.empty()) g.av.hint_names.push_back("");
    }
    if (g.av.open(*g.game, path, err)) {
        logf("Animation editor %s: %s", path.c_str(), g.av.status.c_str());
        if (g.av.names_learnt) {
            g.game->names().save(names_file(g.game->kind()));
            g.shown_dirty = true;
            logf("  %zu animation names found in its pack", g.av.names_learnt);
        }
    } else logf("Could not open %s: %s", path.c_str(), err.c_str());
}

void save_anim() {
    if (!g.game || !g.av.is_open()) return;
    std::string err;
    if (g.av.save(*g.game, err)) logf("%s", g.av.status.c_str()), g.shown_dirty = true;
    else logf("Not saved: %s", err.c_str());
}

bool contains_ci(const std::string &h, const char *n);  // (below)

// the levels with their names (formats/places), grouped; search over the name, the id and the path. sel: the row
// double-clicked / clicked opens it (in the Files panel a double-click, in the dialog a click)
bool places_list(const char *filter, bool dclick) {
    bool opened = false;
    std::string last;
    bool open_group = true;
    for (const Place &p : game_places(*g.game)) {
        if (filter[0] && !contains_ci(p.name, filter) && !contains_ci(p.id, filter) && !contains_ci(p.open, filter) && !contains_ci(p.group, filter)) continue;
        if (p.group != last) {
            last = p.group;
            ImGui::SetNextItemOpen(true, filter[0] ? ImGuiCond_Always : ImGuiCond_Once);
            open_group = ImGui::CollapsingHeader(p.group.c_str());
        }
        if (!open_group) continue;
        ImGui::PushID(p.open.c_str());
        bool hit = ImGui::Selectable(p.name.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", p.open.c_str());
        ImGui::SameLine(0, 10);
        ImGui::TextDisabled("%s", p.id.c_str());
        ImGui::PopID();
        if (hit && (!dclick || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) open_level(p.open), opened = true;
    }
    return opened;
}

void open_scene_window() {
    if (!g.show_open_scene || !g.game) return;
    bool pla = g.game->kind() == GameKind::Arceus;
    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(pla ? "Open area###openscene" : "Open scene###openscene", &g.show_open_scene)) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##sf", "search names, ids and paths (Hotel, Wild Zone 5, Fieldlands, ha_area01, t1_i004...)", g.scene_filter, sizeof g.scene_filter);
        ImGui::BeginChild("sl");
        if (places_list(g.scene_filter, false)) g.show_open_scene = false;
        if (!pla) {  // (every scene file too: sub-scenes, streaming blocks...)
            if (g.scenes.empty())
                for (int i = 0; i < (int)g.game->files().size(); i++) {
                    const std::string &p = g.game->files()[i].path;
                    if (p.size() > 6 && p.compare(p.size() - 6, 6, ".trscn") == 0) g.scenes.push_back(i);
                }
            ImGui::SetNextItemOpen(g.scene_filter[0] != 0, ImGuiCond_Always);
            if (ImGui::CollapsingHeader(("Every scene file (" + std::to_string(g.scenes.size()) + ")").c_str()))
                for (int i : g.scenes) {
                    const std::string &p = g.game->files()[i].path;
                    if (g.scene_filter[0] && !contains_ci(p, g.scene_filter)) continue;
                    if (ImGui::Selectable(p.c_str())) { open_level(p); g.show_open_scene = false; }
                }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

void list_cb(void *, const char *const *list, int) {
    if (!list || !list[0] || !g.game) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = 7;  // (a hash list to load)
    SDL_UnlockMutex(g.pending_lock);
}

void folder_cb(void *kind, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = (int)(intptr_t)kind;
    SDL_UnlockMutex(g.pending_lock);
}

void export_cb(void *, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = 8;  // (glTF to write)
    SDL_UnlockMutex(g.pending_lock);
}

void anim_import_cb(void *, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = 14;  // (a glTF whose animations to import)
    SDL_UnlockMutex(g.pending_lock);
}

void import_cb(void *, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = 9;  // (a model file to import)
    SDL_UnlockMutex(g.pending_lock);
}

// The mod's own files (on disk) before and after something wrote them straight into the mod (a custom texture, an
// imported model): undo puts the earlier ones back (or removes them), redo the later ones.
using ModFiles = std::map<std::string, std::optional<Bytes>>;  // disk path -> contents (none: not in the mod)
ModFiles mod_files(const std::vector<std::string> &game_paths) {
    ModFiles m;
    for (const std::string &p : game_paths) {
        int fi = g.game ? g.game->find(fnv1a64(p)) : -1;
        if (fi < 0) continue;
        std::string d = g.game->mod_path(g.game->files()[fi]);
        if (d.empty() || m.count(d)) continue;
        Bytes b;
        if (read_file(d, b)) m[d] = std::move(b);
        else m[d] = std::nullopt;
    }
    return m;
}

void put_mod_files(const ModFiles &m, const std::vector<std::string> &game_paths, const std::string &mod, const std::string &reopen) {
    if (!g.game || g.game->mod() != mod) { logf("(that was in another mod: not undone)"); return; }
    std::error_code ec;
    for (auto &[d, b] : m) {
        if (b) write_file(d, b->data(), b->size());
        else fs::remove(d, ec);
    }
    std::string err;
    if (g.game->kind() == GameKind::ZA && !g.game->update_mod_trpfd(err)) logf("%s", err.c_str());
    g.game->refresh_names();
    for (const std::string &p : game_paths) textures().forget(p);
    g.shown_dirty = true;
    if (!reopen.empty() && g.av.is_open() && g.av.model_path() == reopen) open_anim(reopen);
}

void push_mod_files_step(const std::string &label, const ModFiles &before, const std::vector<std::string> &paths, const std::string &reopen) {
    ModFiles after = mod_files(paths);
    std::string mod = g.game->mod();
    undo_stack().push({label, UndoOwner::ModFiles, [before, paths, mod, reopen] { put_mod_files(before, paths, mod, reopen); },
                       [after, paths, mod, reopen] { put_mod_files(after, paths, mod, reopen); }});
    undo_stack().trim(UndoOwner::ModFiles, 8);  // (whole packs can be big: the last few are kept)
}

void texexport_cb(void *, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = 10;  // (a texture to write as PNG)
    SDL_UnlockMutex(g.pending_lock);
}

void texreplace_cb(void *, const char *const *list, int) {
    if (!list || !list[0]) return;
    SDL_LockMutex(g.pending_lock);
    g.pending_folder = list[0];
    g.pending_kind = 11;  // (a PNG to put in a texture's place)
    SDL_UnlockMutex(g.pending_lock);
}

void ask_texture_export(const std::string &path) {
    static const SDL_DialogFileFilter flt[] = {{"PNG image", "png"}};
    g.tex_target = path;
    SDL_ShowSaveFileDialog(texexport_cb, nullptr, g.win, flt, 1, nullptr);
}

void ask_texture_replace(const std::string &path) {
    static const SDL_DialogFileFilter flt[] = {{"PNG image", "png"}};
    g.tex_target = path;
    SDL_ShowOpenFileDialog(texreplace_cb, nullptr, g.win, flt, 1, nullptr, false);
}

bool read_texture(const std::string &path, Bntx &t, std::string &err) {
    int fi = g.game ? g.game->find(fnv1a64(path)) : -1;
    Bytes b;
    if (fi < 0) { err = "no file " + path; return false; }
    return g.game->read(g.game->files()[fi], b, err) && t.parse(b, err);
}

void export_texture(const std::string &path, const std::string &png) {
    Bntx t;
    std::string err;
    std::vector<uint8_t> px;
    uint32_t w, h;
    if (!read_texture(path, t, err) || !t.rgba(0, 0, px, w, h, err)) { logf("Texture export: %s", err.c_str()); return; }
    if (!png_write(png, px.data(), w, h)) { logf("Texture export: can't write %s", png.c_str()); return; }
    logf("Exported %s (%ux%u) to %s", path.c_str(), w, h, png.c_str());
}

void replace_texture(const std::string &path, const std::string &png) {
    if (!g.game || g.game->mod().empty()) { logf("Open or make a mod first (File > New mod)"); return; }
    Bntx t;
    std::string err;
    Bytes pb, out;
    std::vector<uint8_t> px;
    uint32_t w, h;
    if (!read_texture(path, t, err) || !read_file(png, pb) || !png_read(pb, px, w, h, err) || !t.replaced(0, px.data(), w, h, out, err)) {
        logf("Custom texture: %s", err.empty() ? ("can't read " + png).c_str() : err.c_str());
        return;
    }
    int fi = g.game->find(fnv1a64(path));
    g.game->names().add(path);
    g.game->refresh_names();
    ModFiles before = mod_files({path});
    if (!g.game->write_mod(g.game->files()[fi], out, err)) { logf("Custom texture: %s", err.c_str()); return; }
    push_mod_files_step("custom texture " + path.substr(path.rfind('/') + 1), before, {path}, "");
    textures().forget(path);
    g.shown_dirty = true;
    logf("Custom texture %s (%ux%u) saved into the mod as %s", png.c_str(), w, h, path.c_str());
}

void open_anim_import(const std::string &model, const std::string &file);

void run_import() {
    if (!g.game || g.model_target.empty() || g.import_file.empty()) return;
    std::string err;
    ImportScene sc;
    if (!load_import(g.import_file, sc, err)) { logf("Import: %s", err.c_str()); return; }
    for (const std::string &w : sc.warnings) logf("  %s", w.c_str());
    ImportOptions opt;
    opt.scale = g.import_scale, opt.keep_unmatched = g.import_keep, opt.bones = g.import_bones, opt.textures = g.import_textures;
    ImportResult r;
    if (!import_model(*g.game, g.model_target, sc, opt, r, err)) { logf("Import: %s", err.c_str()); return; }
    std::vector<std::string> paths;
    for (auto &[path, data] : r.files) paths.push_back(path), g.game->names().add(path);
    g.game->refresh_names();
    ModFiles before = mod_files(paths);
    for (auto &[path, data] : r.files) {
        g.game->names().add(path);
        g.game->refresh_names();
        if (!g.game->put_mod_file(g.model_target, path, data, err)) { logf("Import: not saved (%s): %s", path.c_str(), err.c_str()); return; }
    }
    for (const std::string &n : r.notes) logf("Import: %s", n.c_str());
    logf("Import: %zu files saved into the mod", r.files.size());
    {
        std::vector<std::string> fn;
        bool fok = finish_import(*g.game, g.model_target, r, fn, err);
        for (const std::string &n : fn) logf("Import: %s", n.c_str());
        if (!fok) logf("Import: %s", err.c_str());
    }
    push_mod_files_step("import over " + g.model_target.substr(g.model_target.rfind('/') + 1), before, paths, g.model_target);
    g.shown_dirty = true;
    g.show_import = false;
    if (!sc.rig.anims.empty()) open_anim_import(g.model_target, g.import_file);  // (its animations next)
    open_anim(g.model_target);  // (to look at it)
}

// the animation import window, on a model and a glTF file
void open_anim_import(const std::string &model, const std::string &file) {
    if (!g.game) return;
    std::string err;
    GltfRig rig;
    if (!load_gltf_rig(file, rig, err)) { logf("Import animation: %s", err.c_str()); return; }
    if (rig.anims.empty()) { logf("Import animation: %s has no animations", file.c_str()); return; }
    g.anim_rig = std::move(rig);
    g.anim_file = file, g.anim_model = model;
    g.anim_pick = 0, g.anim_target = 0;
    g.anim_targets.clear();
    std::vector<std::string> ms = model_motions(*g.game, model);
    std::map<std::string, int> groups;  // (motion names without their number: the idles "defaultwait01_loop" ...)
    for (const std::string &m : ms) {
        std::string n = m.substr(m.rfind('/') + 1);
        n.resize(n.size() - 6);
        size_t k = n.find('_', n.find('_', n.find('_') + 1) + 1);  // ("pm0158_00_00_10000_defaultwait01_loop": after the number)
        if (k != std::string::npos && (k = n.find('_', k + 1)) != std::string::npos) groups[n.substr(k + 1)]++;
    }
    for (const char *pref : {"defaultwait01_loop", "walk01_loop", "run01_loop"})  // (the common ones first)
        if (groups.count(pref)) g.anim_targets.push_back(pref);
    for (auto &[n, c] : groups)
        if (c > 1 && std::find(g.anim_targets.begin(), g.anim_targets.end(), n) == g.anim_targets.end()) g.anim_targets.push_back(n);
    g.anim_targets.push_back("all");
    for (const std::string &m : ms) g.anim_targets.push_back(m);
    g.show_anim_import = true;
}

void run_anim_import() {
    if (!g.game || g.anim_targets.empty()) return;
    std::string err;
    AnimImportOptions ao;
    ao.anim = g.anim_pick, ao.merge = g.anim_merge, ao.own_length = g.anim_own_length, ao.fps = g.anim_fps;
    GltfRig rig = g.anim_rig;
    if (g.import_scale != 1) scale_rig(rig, g.import_scale);
    RigFiles rf = rig_files(*g.game, g.anim_model);
    std::vector<std::string> targets = motion_targets(*g.game, rf, g.anim_targets[(size_t)g.anim_target]);
    if (targets.empty()) { logf("Import animation: no motion matches"); return; }
    std::vector<std::pair<std::string, Bytes>> files;
    std::vector<std::string> notes;
    if (!import_animation(*g.game, rf, rig, ao, targets, files, notes, err)) { logf("Import animation: %s", err.c_str()); return; }
    std::vector<std::string> paths;
    for (auto &[p, d] : files) paths.push_back(p), g.game->names().add(p);
    g.game->refresh_names();
    ModFiles before = mod_files(paths);
    for (auto &[p, d] : files) {
        int fi = g.game->find(fnv1a64(p));
        if (fi < 0 || !g.game->write_mod(g.game->files()[(size_t)fi], d, err)) { logf("Import animation: not saved (%s): %s", p.c_str(), err.c_str()); return; }
    }
    for (size_t i = 0; i < notes.size() && i < 12; i++) logf("Import animation: %s", notes[i].c_str());
    logf("Import animation: \"%s\" saved into the mod as %zu motion(s)", g.anim_rig.anims[(size_t)g.anim_pick].name.c_str(), files.size());
    push_mod_files_step("animation into " + g.anim_model.substr(g.anim_model.rfind('/') + 1), before, paths, g.anim_model);
    g.shown_dirty = true;
    g.show_anim_import = false;
    open_anim(g.anim_model);
}

void anim_import_window() {
    if (!g.show_anim_import || !g.game) return;
    ImGui::SetNextWindowSize(ImVec2(640, 330), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Import animation", &g.show_anim_import)) {
        ImGui::TextWrapped("An animation of %s as motions of %s", g.anim_file.c_str(), g.anim_model.c_str());
        auto anim_name = [](int i) {
            const GltfAnimation &a = g.anim_rig.anims[(size_t)i];
            char b[256];
            std::snprintf(b, sizeof b, "%s (%.2f s, %zu channels)", a.name.c_str(), a.end - a.start, a.channels.size());
            return std::string(b);
        };
        if (ImGui::BeginCombo("Animation", anim_name(g.anim_pick).c_str())) {
            for (int i = 0; i < (int)g.anim_rig.anims.size(); i++)
                if (ImGui::Selectable(anim_name(i).c_str(), i == g.anim_pick)) g.anim_pick = i;
            ImGui::EndCombo();
        }
        auto target_name = [](int i) {
            const std::string &t = g.anim_targets[(size_t)i];
            if (t == "all") return std::string("every motion of the model");
            if (t.find('/') == std::string::npos) return "every \"" + t + "\" (" + std::to_string(motion_targets(*g.game, rig_files(*g.game, g.anim_model), t).size()) + ")";
            return t.substr(t.rfind('/') + 1);
        };
        if (!g.anim_targets.empty() && ImGui::BeginCombo("Replaces", target_name(g.anim_target).c_str())) {
            for (int i = 0; i < (int)g.anim_targets.size(); i++)
                if (ImGui::Selectable(target_name(i).c_str(), i == g.anim_target)) g.anim_target = i;
            ImGui::EndCombo();
        }
        ui_tip("The model's motions (its .tracr list). The idles are \"defaultwait01_loop\": the game plays them when it stands");
        ImGui::Checkbox("Keep the motion's other bones", &g.anim_merge);
        ui_tip("Bones the file doesn't move keep the motion's own animation (a new tail wagging over the game's idle).\n"
               "Off: only the file's bones are animated, the others stand at rest");
        if (g.anim_merge) {
            ImGui::SameLine();
            ImGui::Checkbox("The file's length", &g.anim_own_length);
            ui_tip("On: the motion lasts as long as the file's animation (the game's tracks loop under it).\n"
                   "Off: the motion keeps its own length (walks keep their stride) and the file's animation loops over it");
        }
        ImGui::SetNextItemWidth(120);
        ImGui::InputFloat("Frames per second (0: the motion's)", &g.anim_fps, 0, 0, "%.0f");
        ImGui::TextDisabled("Bones are matched by name (a custom model's \"_cm\" bones first); Blender's bone axes don't matter.");
        if (g.game->mod().empty()) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "Open or make a mod first (File > New mod).");
        else if (ImGui::Button("Import into the mod")) run_anim_import();
    }
    ImGui::End();
}

void import_window() {
    if (!g.show_import || !g.game) return;
    ImGui::SetNextWindowSize(ImVec2(660, 330), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Import model", &g.show_import)) {
        ImGui::TextWrapped("Replaces the geometry of %s with the meshes of", g.model_target.c_str());
        ImGui::TextColored(ImVec4(.6f, .85f, 1, 1), "%s", g.import_file.c_str());
        ImGui::TextDisabled("Meshes named like the model's shapes (as exported) replace those shapes; others go to its biggest one.");
        ImGui::TextDisabled("Materials and joints are matched by name; the textures stay the game's own unless you tick below.");
        ImGui::SetNextItemWidth(120);
        ImGui::InputFloat("Scale", &g.import_scale, 0.1f, 1, "%.3f");
        ImGui::Checkbox("Keep shapes the file doesn't replace", &g.import_keep);
        ImGui::SeparatorText("Bones");
        ImGui::RadioButton("The game's skeleton", &g.import_bones, 0);
        ui_tip("Joints are matched to the game's bones by name; weights on joints it doesn't have go to the nearest one");
        ImGui::SameLine();
        ImGui::RadioButton("Add new bones", &g.import_bones, 1);
        ui_tip("Joints the game's skeleton doesn't have (a tail, a cape...) are added to it as new bones, under their parent\n"
               "in the file. The game's own motions leave them at rest; give them motion with Import animation");
        ImGui::SameLine();
        ImGui::RadioButton("Its own skeleton", &g.import_bones, 2);
        ui_tip("A fully custom model: every joint of the file becomes a new bone (under \"origin\", so it moves with the model).\n"
               "The game's bones stay (unused) for what the game looks up by name; one with a name the game has gets \"_cm\"");
        ImGui::Checkbox("Use the file's textures", &g.import_textures);
        ui_tip("The file's base colour pictures (PNG) become the materials' colour maps; their layer masks are cleared,\n"
               "normal maps made flat and occlusion white (those were painted for the game's own UVs)");
        if (g.game->mod().empty()) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "Open or make a mod first (File > New mod).");
        else if (ImGui::Button("Import into the mod")) run_import();
    }
    ImGui::End();
}

void apply_pending_folder() {
    SDL_LockMutex(g.pending_lock);
    std::string f = g.pending_folder;
    int k = g.pending_kind;
    g.pending_folder.clear();
    g.pending_kind = 0;
    SDL_UnlockMutex(g.pending_lock);
    if (!k) return;
    if (k == 8) {  // export
        std::string err;
        if (g.game && export_gltf(*g.game, g.model_target, f, err)) logf("Exported %s to %s", g.model_target.c_str(), f.c_str());
        else logf("Export: %s", err.c_str());
        return;
    }
    if (k == 10) { export_texture(g.tex_target, f); return; }
    if (k == 13) {  // a texture pack's PNGs compressed (formats/texpack.h texpack_build)
        g.busy = true;
        logf("Compressing the texture pack %s (BC7 / BC5 / BC4 with mips, all cores)...", f.c_str());
        std::thread([f] {
            TexBuildStats st;
            std::string err;
            bool ok = texpack_build(f, 0, st, [](long d, long n) { logf("  %ld / %ld", d, n); }, err);
            if (!ok) logf("Texture pack: %s", err.c_str());
            else logf("Texture pack: %ld compressed, %ld up to date, %ld failed - copy its textures/ into <mods>/<name>/texpack/",
                      st.done, st.kept, st.failed);
            g.busy = false;
        }).detach();
        return;
    }
    if (k == 12) {  // every texture, for a texture pack (formats/texpack.h)
        if (!g.game) return;
        g.busy = true;
        logf("Exporting every texture to %s (tens of thousands of PNGs: a while)...", f.c_str());
        std::thread([f] {
            TexExportStats st;
            std::string err;
            bool ok = texpack_export(*g.game, f, 0, "", st, [](long n) { logf("  %ld textures...", n); }, err);
            if (!ok) logf("Texture export: %s", err.c_str());
            else {
                logf("Texture export: %ld textures (%ld colour, %ld normal, %ld mask, %ld data), %ld already there, %ld skipped -> %s",
                     st.exported, st.kinds["color"], st.kinds["normal"], st.kinds["mask"], st.kinds["data"], st.dupes, st.skipped, f.c_str());
                logf("Next: python tools/texpack_upscale.py \"%s\" <pack folder>, then the pack's textures/ into <mods>/<name>/texpack/", f.c_str());
            }
            g.busy = false;
        }).detach();
        return;
    }
    if (k == 11) { replace_texture(g.tex_target, f); return; }
    if (k == 14) { open_anim_import(g.model_target, f); return; }
    if (k == 9) {  // import: options first
        g.import_file = f;
        g.show_import = true;
        return;
    }
    if (k == 7) {  // a hash list
        if (!g.game) return;
        size_t n = g.game->names().load_list(f);
        n += g.game->names().expand([&](uint64_t h) { return g.game->has_hash(h); });
        g.game->refresh_names();
        g.game->names().save(names_file(g.game->kind()));
        g.scenes.clear();
        g.shown_dirty = true;
        logf("%zu names from %s", n, f.c_str());
        return;
    }
    if (k == 1) g.set.romfs_za = f;
    else if (k == 2) g.set.romfs_pla = f;
    else if (k == 3) g.set.mods_za = f, scan_mods();
    else if (k == 6) g.set.mods_pla = f, scan_mods();
    else if (k == 4) g.set.recomp_za = f;
    else if (k == 5) g.set.recomp_pla = f;
    g.set.save();
}

void menu_bar(SDL_Window *win) {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open Legends: Z-A", nullptr, false, !g.busy)) open_game(GameKind::ZA);
        if (ImGui::MenuItem("Open Legends: Arceus", nullptr, false, !g.busy)) open_game(GameKind::Arceus);
        ImGui::Separator();
        if (ImGui::MenuItem("New mod...", nullptr, false, g.game != nullptr)) g.show_new_mod = true;
        if (ImGui::BeginMenu("Open mod", g.game != nullptr && !g.mods.empty())) {
            for (const std::string &m : g.mods)
                if (ImGui::MenuItem(m.c_str())) use_mod(m);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save all into the mod", "Ctrl+S", false, g.game != nullptr)) save_all();
        if (ImGui::MenuItem("Home")) g.show_home = true;
        if (ImGui::MenuItem("Setup guide...")) setup_guide_open(g.set);
        if (ImGui::MenuItem("Settings...")) g.show_settings = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        std::string u = undo_stack().can_undo() ? "Undo " + undo_stack().undo_label() : "Undo";
        std::string rd = undo_stack().can_redo() ? "Redo " + undo_stack().redo_label() : "Redo";
        if (ImGui::MenuItem(u.c_str(), "Ctrl+Z", false, undo_stack().can_undo())) do_undo();
        if (ImGui::MenuItem(rd.c_str(), "Ctrl+Y", false, undo_stack().can_redo())) do_redo();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Level", g.game != nullptr && !g.busy)) {
        if (ImGui::MenuItem(g.game && g.game->kind() == GameKind::Arceus ? "Open area..." : "Open scene...")) g.show_open_scene = true;
        if (ImGui::MenuItem("Save level into the mod", nullptr, false, g.lv.is_open())) save_level();
        ImGui::Separator();
        if (ImGui::MenuItem("Play")) play_game(nullptr);
        int sp = g.lv.story_point();  // (the level view's story filter on: Play here at that story point)
        std::string here = sp < 0 ? "Play here (where the camera looks)"
                                  : "Play here at " + std::string(g.game->kind() == GameKind::ZA ? "phase " : "story ") + std::to_string(sp) + " (where the camera looks)";
        if (ImGui::MenuItem(here.c_str(), nullptr, false, g.lv.is_open())) play_game(g.lv.camera_target(), sp);
        ImGui::Separator();
        if (ImGui::MenuItem("Quest Builder")) quest_builder_open();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Add", g.game != nullptr && !g.busy)) {  // (new things where the level view's camera looks)
        float at[3] = {0, 0, 0};
        if (g.lv.is_open()) std::memcpy(at, g.lv.camera_target(), 12);
        g.lv.add_menu_items(*g.game, at);
        ImGui::Separator();
        ImGui::TextDisabled("Right-click a spot in the level: Add here");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Model", g.game != nullptr && !g.busy)) {
        ImGui::TextDisabled("Select a .trmdl in Files: Inspector opens it, exports it or imports over it.");
        if (ImGui::MenuItem("Save skeleton / animations into the mod", nullptr, false, g.av.is_open())) save_anim();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Controls", "F1")) g.show_controls = true;
        if (ImGui::MenuItem("Home")) g.show_home = true;
        if (ImGui::MenuItem("Setup guide...")) setup_guide_open(g.set);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Tools", g.game != nullptr && !g.busy)) {
        if (ImGui::MenuItem("Outfit Builder...")) g.show_outfits = true;
        if (ImGui::MenuItem("Room Builder...")) g.show_rooms = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("New player clothes for the mod: recoloured game items or your own models, in the wardrobe and the shops.");
        if (ImGui::MenuItem("Load hash list...")) {
            static const SDL_DialogFileFilter flt[] = {{"Hash lists", "txt"}, {"All files", "*"}};
            SDL_ShowOpenFileDialog(list_cb, nullptr, win, flt, 2, nullptr, false);
        }
        if (ImGui::MenuItem("Export all textures (for a texture pack)...")) SDL_ShowOpenFolderDialog(folder_cb, (void *)(intptr_t)12, win, nullptr, false);
        if (ImGui::MenuItem("Compress a texture pack...")) SDL_ShowOpenFolderDialog(folder_cb, (void *)(intptr_t)13, win, nullptr, false);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A pack folder's textures/*.png made GPU-ready (.dds: BC7 / BC5 / BC4 with mips) - the recomp\n"
                              "uploads those as they are: no decoding, a quarter of the video memory.");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every texture of the game as a PNG named by its key, with manifest.tsv (kind: colour / normal / mask).\n"
                              "Edit or upscale them (tools/texpack_upscale.py), then put the results in <mods>/<name>/texpack/:\n"
                              "the recomp swaps them in when that mod is on.");
        if (ImGui::MenuItem("Discover file names", nullptr, false, !g.busy)) {
            g.busy = true;
            logf("Reading every file for the names they mention...");
            std::thread(discover_all).detach();
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
    (void)win;
}

void settings_window(SDL_Window *win) {
    if (!g.show_settings) return;
    ImGui::SetNextWindowSize(ImVec2(640, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Settings", &g.show_settings)) {
        ImGui::TextWrapped("Point these at your own extracted game files (the romfs folder). The editor only reads them; "
                           "mods are written to the mods folder, which the recomps load (mods/<name>/romfs).");
        auto row = [&](const char *label, std::string &v, int kind) {
            ImGui::Text("%s", label);
            ImGui::SameLine(170);
            ImGui::TextDisabled("%s", v.empty() ? "(not set)" : v.c_str());
            ImGui::SameLine();
            ImGui::PushID(kind);
            if (ImGui::Button("Choose...")) SDL_ShowOpenFolderDialog(folder_cb, (void *)(intptr_t)kind, win, v.empty() ? nullptr : v.c_str(), false);
            ImGui::PopID();
        };
        row("Z-A romfs", g.set.romfs_za, 1);
        row("Arceus romfs", g.set.romfs_pla, 2);
        row("Z-A mods folder", g.set.mods_za, 3);
        row("Arceus mods folder", g.set.mods_pla, 6);
        ImGui::Separator();
        ImGui::TextWrapped("Oodle: most Z-A files are Oodle-compressed, and Oodle can't be shipped with the editor. Point it at "
                           "your recomps' folders (the ones with extracted/ and build/): the recomp decodes them with your "
                           "own copy of the game when that game is open. Or give it an Oodle library of your own.");
        row("Z-A recomp folder", g.set.recomp_za, 4);
        row("Arceus recomp folder", g.set.recomp_pla, 5);
        static char lib[512];
        if (!lib[0] && !g.set.oodle_lib.empty()) std::snprintf(lib, sizeof lib, "%s", g.set.oodle_lib.c_str());
        ImGui::InputText("Oodle library", lib, sizeof lib);
        ImGui::SameLine();
        if (ImGui::Button("Load")) {
            std::string err;
            if (oodle_load(lib, err)) { g.set.oodle_lib = lib; g.set.save(); logf("Oodle loaded from %s", lib); }
            else logf("%s", err.c_str());
        }
        ImGui::TextDisabled("Oodle: %s", oodle_available() ? "available" : "not loaded");
        ImGui::SeparatorText("Interface");
        static float scale = 0;
        if (scale == 0) scale = g.set.ui_scale;
        ImGui::SetNextItemWidth(200);
        ImGui::SliderFloat("Size", &scale, 0.75f, 2.0f, "%.2fx");
        if (ImGui::IsItemDeactivatedAfterEdit()) g.set.ui_scale = scale, g.set.save(), g.fonts_dirty = true;
        static const char *themes[] = {"dark", "light", "classic"};
        for (const char *t : themes) {
            ImGui::SameLine();
            if (ImGui::RadioButton(t, g.set.theme == t)) g.set.theme = t, g.set.save(), g.fonts_dirty = true;
        }
    }
    ImGui::End();
}

void new_mod_window() {
    if (!g.show_new_mod) return;
    if (ImGui::Begin("New mod", &g.show_new_mod, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (mods_dir().empty()) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "Set the mods folder first (File > Settings).");
        ImGui::InputText("Name", g.new_mod, sizeof g.new_mod);
        if (ImGui::Button("Create") && g.new_mod[0] && !mods_dir().empty()) {
            std::string d = mods_dir() + "/" + g.new_mod + "/romfs";
            std::error_code ec;
            fs::create_directories(d, ec);
            if (ec) logf("Could not make %s", d.c_str());
            else {
                g.game->set_mod(d);
                scan_mods();
                g.shown_dirty = true;
                logf("Mod %s made: %s", g.new_mod, d.c_str());
                g.show_new_mod = false;
            }
        }
    }
    ImGui::End();
}

bool contains_ci(const std::string &h, const char *n) {
    if (!*n) return true;
    auto it = std::search(h.begin(), h.end(), n, n + std::strlen(n),
                          [](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); });
    return it != h.end();
}

void files_panel() {
    ImGui::Begin("Files");
    if (g.busy) { ImGui::TextDisabled("Working... (see Log)"); ImGui::End(); return; }
    if (!g.game) {
        ImGui::TextWrapped("File > Open a game. Set the folders of your extracted game files in File > Settings first.");
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##filter", "search paths or #hash", g.filter, sizeof g.filter)) g.shown_dirty = true;
    static const char *kinds[] = {"All", "Levels", "Models", "Textures", "Anims", "Tables"};
    for (int k = 0; k < 6; k++) {
        if (k) ImGui::SameLine(0, 4);
        if (ui_toggle(kinds[k], g.type_filter == k)) g.type_filter = k, g.shown_dirty = true;
        if (k == 1 && ImGui::IsItemHovered()) ImGui::SetTooltip("The game's levels by name (double-click opens one); Z-A: its scene files below");
    }
    if (g.type_filter == 1) {  // the levels by name; then (Z-A) the scene files
        ImGui::TextDisabled("%s  (double-click opens)", g.game->kind() == GameKind::Arceus ? "areas" : "levels");
        ImGui::BeginChild("levels");
        places_list(g.filter, true);
        if (g.game->kind() == GameKind::ZA) {
            if (g.shown_dirty) {
                g.shown.clear();
                const auto &files = g.game->files();
                for (int i = 0; i < (int)files.size(); i++)
                    if (kind_of(files[i].path) == FkScene && contains_ci(g.game->display_name(files[i]), g.filter)) g.shown.push_back(i);
                std::sort(g.shown.begin(), g.shown.end(), [&](int a, int b) { return files[a].path < files[b].path; });
                g.shown_dirty = false;
            }
            if (ImGui::CollapsingHeader(("Scene files (" + std::to_string(g.shown.size()) + ")").c_str()))
                for (int i : g.shown) {
                    const FileRef &f = g.game->files()[i];
                    ImGui::PushID(i);
                    if (ImGui::Selectable(f.path.c_str(), g.selected == i, ImGuiSelectableFlags_AllowDoubleClick)) {
                        if (g.selected != i) select_file(i);
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) open_level(f.path);
                    }
                    ImGui::PopID();
                }
        }
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    if (g.shown_dirty) {
        g.shown.clear();
        const auto &files = g.game->files();
        for (int i = 0; i < (int)files.size(); i++)
            if ((!g.type_filter || kind_of(files[i].path) == g.type_filter) && contains_ci(g.game->display_name(files[i]), g.filter)) g.shown.push_back(i);
        std::sort(g.shown.begin(), g.shown.end(), [&](int a, int b) {  // (named files by path, then the unnamed by hash)
            const FileRef &x = files[a], &y = files[b];
            if (x.path.empty() != y.path.empty()) return y.path.empty();
            if (x.path.empty()) return x.hash < y.hash;
            if (x.container != y.container) return x.container < y.container;
            return x.path < y.path;
        });
        g.shown_dirty = false;
    }
    ImGui::TextDisabled("%zu files  (double-click opens scenes and models)", g.shown.size());
    ImGui::BeginChild("list");
    ImGuiListClipper clip;
    clip.Begin((int)g.shown.size());
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
            int i = g.shown[r];
            const FileRef &f = g.game->files()[i];
            std::string n = g.game->display_name(f);
            FileKind fk = kind_of(f.path);
            ImGui::PushID(i);
            {
                ImGui::PushFont(g.fonts.mono);
                float x0 = ImGui::GetCursorPosX(), tw = ImGui::CalcTextSize("TEX").x + 8;
                if (fk != FkOther) ui_tag(kind_tag(fk), kind_color(fk));
                else ImGui::Dummy(ImVec2(tw, ImGui::GetTextLineHeight()));
                ImGui::PopFont();
                ImGui::SameLine(x0 + tw + 6);
            }
            if (f.modded) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.5f, .9f, .5f, 1));
            if (ImGui::Selectable(n.c_str(), g.selected == i, ImGuiSelectableFlags_AllowDoubleClick)) {
                if (g.selected != i) select_file(i);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if (fk == FkScene) open_level(f.path);
                    else if (fk == FkModel) open_anim(f.path);
                }
            }
            if (f.modded) ImGui::PopStyleColor();
            if (f.modded && ImGui::IsItemHovered()) ImGui::SetTooltip("the mod has its own copy");
            ImGui::PopID();
        }
    ImGui::EndChild();
    ImGui::End();
}

void tree(const fb::Node &n) {
    std::string label = n.label + (n.value.empty() ? "" : ":  " + n.value);
    if (n.kids.empty()) { ImGui::BulletText("%s", label.c_str()); return; }
    if (ImGui::TreeNode((void *)&n, "%s", label.c_str())) {
        for (const fb::Node &k : n.kids) tree(k);
        ImGui::TreePop();
    }
}

// the schema view: a property grid; scalars the file holds are editable (Enter applies), the rest is shown
// (Arceus tables: what an id field names - a species, a move, an item, an ability, a type - from the game's message files)
std::string id_name(const std::string &field, const std::string &value) {
    if (!g.game || g.game->kind() != GameKind::Arceus || value.empty() || !std::isdigit((unsigned char)value[0])) return "";
    const char *file = nullptr;
    auto is = [&](std::initializer_list<const char *> l) { for (const char *x : l) if (field == x) return true; return false; };
    if (is({"species", "hatch_species"})) file = "monsname";
    else if (is({"move", "move_id", "move1", "move2", "move3", "move4"})) file = "wazaname";
    else if (is({"item", "item_common", "item_rare", "held_item"})) file = "itemname";
    else if (is({"ability1", "ability2", "ability_hidden"})) file = "tokusei";
    else if (is({"type", "type1", "type2"})) file = "typename";
    if (!file) return "";
    MsgFile *m = messages().get(*g.game, std::string("bin/message/English/common/") + file + ".dat");
    size_t i = (size_t)std::atol(value.c_str());
    return m && i < m->lines.size() ? m->lines[i].text : "";
}

// a cutscene timeline (.trtml): its tracks as bars over a frame ruler, each clip's command and frames (edited in place)
void timeline_tab() {
    Timeline tl;
    if (!tl.parse(g.sel_edit)) { ImGui::TextDisabled("not a timeline this editor reads"); return; }
    if (ImGui::Button("Save to mod") && g.sel_dirty) save_table();
    ImGui::SameLine();
    if (ImGui::Button("Revert")) { g.sel_edit = g.sel_data; g.sel_dirty = false; }
    ImGui::SameLine();
    ImGui::TextDisabled("%u frames (%.1f s at 30), %zu tracks%s", tl.length, tl.length / 30.0f, tl.tracks.size(), g.sel_dirty ? " - changed (not saved)" : "");
    for (const std::string &s : tl.scenes) ImGui::TextDisabled("scene %s", s.c_str());
    static int open_clip = -1;
    static int of = -2;
    if (of != g.selected) of = g.selected, open_clip = -1;  // (another file: nothing picked)
    float w = ImGui::GetContentRegionAvail().x, label_w = std::min(220.0f, w * 0.35f), bar_w = std::max(50.0f, w - label_w - 8);
    float row = ImGui::GetTextLineHeight() + 4, scale = tl.length ? bar_w / (float)tl.length : 1;
    ImGui::BeginChild("##tl", ImVec2(0, std::min(420.0f, (tl.tracks.size() + 1) * row + 12)), ImGuiChildFlags_Borders);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    int ci = 0;
    for (size_t t = 0; t < tl.tracks.size(); t++) {
        const TlTrack &tr = tl.tracks[t];
        ImGui::TextUnformatted(tr.name.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s (kind %u, %zu clips)", tr.name.c_str(), tr.kind, tr.clips.size());
        ImGui::SameLine(label_w);
        ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(p, ImVec2(p.x + bar_w, p.y + row - 3), IM_COL32(255, 255, 255, 14));
        for (const TlClip &c : tr.clips) {
            float x0 = p.x + c.start * scale, x1 = std::max(x0 + 2, p.x + c.end * scale);
            ImU32 col = c.command.rfind("Camera", 0) == 0 ? IM_COL32(90, 170, 255, 200) : c.command.rfind("Animation", 0) == 0 ? IM_COL32(120, 210, 120, 200)
                      : c.command.rfind("Fade", 0) == 0 ? IM_COL32(220, 220, 220, 200) : IM_COL32(230, 160, 70, 200);
            dl->AddRectFilled(ImVec2(x0, p.y + 1), ImVec2(x1, p.y + row - 4), col, 2);
            ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
            ImGui::PushID(ci);
            if (ImGui::InvisibleButton("##c", ImVec2(x1 - x0, row - 3))) open_clip = ci;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s\nframes %u - %u", c.command.c_str(), c.target.c_str(), c.start, c.end);
            ImGui::PopID();
            ci++;
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x - label_w, p.y + row));
        ImGui::Dummy(ImVec2(1, 0));
    }
    ImGui::EndChild();
    // a structural edit (a clip or track copied / removed): the whole file before and after on the undo stack; the
    // clip picked afterwards (-1: none)
    auto restructure = [](const char *what, const std::function<bool(Bytes &, std::string &)> &fn, const std::function<int(const Timeline &)> &pick) {
        Bytes before = g.sel_edit, after = g.sel_edit;
        std::string err;
        if (!fn(after, err)) { logf("Timeline: %s failed: %s", what, err.c_str()); return; }
        g.sel_edit = after, g.sel_dirty = true;
        Timeline n;
        n.parse(g.sel_edit);
        open_clip = pick(n);
        int s = g.selected;
        undo_stack().push({what, UndoOwner::Table, [s, before] { if (g.selected == s) g.sel_edit = before, g.sel_dirty = true, open_clip = -1; },
                           [s, after] { if (g.selected == s) g.sel_edit = after, g.sel_dirty = true, open_clip = -1; }});
    };
    // the clip clicked: its frames (Enter applies), its parameters' names; copy / delete it or its track
    ci = 0;
    for (size_t t = 0; t < tl.tracks.size(); t++)
        for (const TlClip &c : tl.tracks[t].clips) {
            const TlTrack &tr = tl.tracks[t];
            if (ci++ != open_clip) continue;
            ImGui::SeparatorText((c.command + "  " + c.target).c_str());
            const int ti = (int)t, lane = c.lane, idx = c.index;
            if (ImGui::Button("Copy clip")) {  // (the copy: at the end of its lane, picked)
                int lane_n = 0;
                for (const TlClip &k : tr.clips) lane_n += k.lane == lane;
                restructure("copy clip", [&](Bytes &b, std::string &e) { return timeline_copy_clip(b, ti, lane, idx, e); }, [&](const Timeline &n) {
                    int k = 0;
                    for (size_t u = 0; u < n.tracks.size(); u++)
                        for (const TlClip &x : n.tracks[u].clips) {
                            if ((int)u == ti && x.lane == lane && x.index == lane_n) return k;
                            k++;
                        }
                    return -1;
                });
                return;
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete clip")) {
                restructure("delete clip", [&](Bytes &b, std::string &e) { return timeline_remove_clip(b, ti, lane, idx, e); }, [](const Timeline &) { return -1; });
                return;
            }
            ImGui::SameLine();
            if (ImGui::Button("Copy track")) {  // (the copy: the last track, its first clip picked)
                restructure("copy track", [&](Bytes &b, std::string &e) { return timeline_copy_track(b, ti, e); }, [](const Timeline &n) {
                    int k = 0;
                    for (size_t u = 0; u + 1 < n.tracks.size(); u++) k += (int)n.tracks[u].clips.size();
                    return n.tracks.empty() || n.tracks.back().clips.empty() ? -1 : k;
                });
                return;
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete track")) {
                restructure("delete track", [&](Bytes &b, std::string &e) { return timeline_remove_track(b, ti, e); }, [](const Timeline &) { return -1; });
                return;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, with its %zu clips", tr.name.c_str(), tr.clips.size());
            for (int k = 0; k < 2; k++) {
                size_t at = k ? c.at_end : c.at_start;
                int v = (int)(k ? c.end : c.start);
                ImGui::SetNextItemWidth(120);
                ImGui::BeginDisabled(!at);
                if (ImGui::InputInt(k ? "end frame" : "start frame", &v, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) && v >= 0 && at) {
                    Bytes before = g.sel_edit;
                    uint32_t u = (uint32_t)v;
                    std::memcpy(g.sel_edit.data() + at, &u, 4);
                    g.sel_dirty = true;
                    int s = g.selected;
                    Bytes after = g.sel_edit;
                    undo_stack().push({"clip frames", UndoOwner::Table, [s, before] { if (g.selected == s) g.sel_edit = before, g.sel_dirty = true; },
                                       [s, after] { if (g.selected == s) g.sel_edit = after, g.sel_dirty = true; }});
                }
                ImGui::EndDisabled();
            }
            std::string ps;
            for (const std::string &p : c.params) ps += (ps.empty() ? "" : ", ") + p;
            if (!ps.empty()) ImGui::TextDisabled("parameters: %s", ps.c_str());
        }
}

// an Arceus cutscene sequence (.bseq): its tracks as rows over a frame ruler, every command listed; a command's frames
// and values (strings, numbers) edited in place (formats/bseq)
void sequence_tab() {
    Bseq q;
    std::string err;
    if (!q.parse(g.sel_edit, err)) { ImGui::TextDisabled("%s", err.c_str()); return; }
    if (ImGui::Button("Save to mod") && g.sel_dirty) save_table();
    ImGui::SameLine();
    if (ImGui::Button("Revert")) { g.sel_edit = g.sel_data; g.sel_dirty = false; }
    ImGui::SameLine();
    ImGui::TextDisabled("%u frames (%.1f s at 30), %zu commands%s", q.frames, q.frames / 30.0f, q.cmds.size(), g.sel_dirty ? " - changed (not saved)" : "");
    static int open_cmd = -1;
    static int of = -2;
    if (of != g.selected) of = g.selected, open_cmd = -1;  // (another file: nothing picked)
    auto kind_of = [](const BseqCmd &c) {
        const char *n = bseq_type_name(c.type);
        if (*n) return std::string(n);
        char b[24];
        std::snprintf(b, sizeof b, "#%016llx", (unsigned long long)c.type);
        return std::string(b);
    };
    auto colour = [](const std::string &k) {
        if (k == "camera") return IM_COL32(90, 170, 255, 210);
        if (k == "model" || k == "animation" || k == "character" || k == "item") return IM_COL32(120, 210, 120, 210);
        if (k == "effect") return IM_COL32(240, 150, 60, 210);
        if (k == "sound" || k == "stop sound" || k == "sound mode") return IM_COL32(190, 140, 240, 210);
        return IM_COL32(200, 200, 200, 170);
    };
    // the tracks: each one's name from its first command that spans frames (what it is: a model's path...)
    std::map<uint32_t, std::vector<int>> tracks;
    for (size_t i = 0; i < q.cmds.size(); i++) tracks[q.cmds[i].track].push_back((int)i);
    float w = ImGui::GetContentRegionAvail().x, label_w = std::min(260.0f, w * 0.38f), bar_w = std::max(50.0f, w - label_w - 8);
    float row = ImGui::GetTextLineHeight() + 4, scale = q.frames ? bar_w / (float)q.frames : 1;
    ImGui::BeginChild("##seq", ImVec2(0, std::min(360.0f, (tracks.size() + 1) * row + 12)), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    for (auto &[t, ids] : tracks) {
        std::string name;
        for (int i : ids) {
            const BseqCmd &c = q.cmds[(size_t)i];
            if (c.end > c.start || name.empty()) {
                std::string sm = bseq_summary(g.sel_edit.data() + c.at_data, c.size);
                std::string nm = kind_of(c) + (sm.empty() ? "" : " " + sm);
                if (c.end > c.start) { name = nm; break; }
                if (name.empty()) name = nm;
            }
        }
        ImGui::PushID((int)t);
        ImGui::TextUnformatted(("track " + std::to_string(t) + "  " + name).substr(0, 48).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("track %u: %s (%zu commands)", t, name.c_str(), ids.size());
        ImGui::SameLine(label_w);
        ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(p, ImVec2(p.x + bar_w, p.y + row - 3), IM_COL32(255, 255, 255, 14));
        for (int i : ids) {
            const BseqCmd &c = q.cmds[(size_t)i];
            float x0 = p.x + c.start * scale, x1 = std::max(x0 + 3, p.x + std::max(c.end, c.start) * scale);
            dl->AddRectFilled(ImVec2(x0, p.y + 1), ImVec2(x1, p.y + row - 4), i == open_cmd ? IM_COL32(255, 240, 120, 255) : colour(kind_of(c)), 2);
            ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##c", ImVec2(x1 - x0, row - 3))) open_cmd = i;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s\nframes %u - %u", kind_of(c).c_str(), bseq_summary(g.sel_edit.data() + c.at_data, c.size).c_str(), c.start, c.end);
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x - label_w, p.y + row));
        ImGui::Dummy(ImVec2(1, 0));
        ImGui::PopID();
    }
    ImGui::EndChild();
    // every command, in frame order
    ImGui::BeginChild("##seql", ImVec2(0, 180), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
    for (size_t i = 0; i < q.cmds.size(); i++) {
        const BseqCmd &c = q.cmds[i];
        char l[320];
        std::snprintf(l, sizeof l, "%5u-%-5u  track %-4u %-12s %s##%zu", c.start, c.end, c.track, kind_of(c).c_str(), bseq_summary(g.sel_edit.data() + c.at_data, c.size).c_str(), i);
        if (ImGui::Selectable(l, open_cmd == (int)i)) open_cmd = (int)i;
    }
    ImGui::EndChild();
    if (open_cmd < 0 || open_cmd >= (int)q.cmds.size()) { ImGui::TextDisabled("Pick a command (a bar, or one in the list)."); return; }
    // the command picked: its frames and values (Enter applies), each change an undo step
    const BseqCmd &c = q.cmds[(size_t)open_cmd];
    ImGui::SeparatorText(("command " + std::to_string(open_cmd) + ": " + kind_of(c) + ", track " + std::to_string(c.track)).c_str());
    auto step = [&](const std::string &what, const Bytes &before) {
        g.sel_dirty = true;
        int s = g.selected;
        Bytes after = g.sel_edit;
        undo_stack().push({what, UndoOwner::Table, [s, before] { if (g.selected == s) g.sel_edit = before, g.sel_dirty = true; },
                           [s, after] { if (g.selected == s) g.sel_edit = after, g.sel_dirty = true; }});
    };
    // copies and removals: the command's bytes spliced in or out (undoable as the rest)
    if (ImGui::SmallButton("Copy it")) {
        Bytes before = g.sel_edit;
        int k = bseq_duplicate(g.sel_edit, open_cmd);
        if (k >= 0) step("copy a command", before), open_cmd = k;
        return;
    }
    ImGui::SetItemTooltip("A copy just after it, on the same track: then change its frames and values (another sound, effect, camera cut...)");
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy its track")) {
        Bytes before = g.sel_edit;
        int t = bseq_duplicate_track(g.sel_edit, c.track);
        if (t >= 0) step("copy track " + std::to_string(c.track), before), logf("Track %u copied as track %d: change its model / effect and its position", c.track, t);
        return;
    }
    ImGui::SetItemTooltip("Every command of track %u copied as a new track (a second model, character or effect like this one): then change what it shows and where", c.track);
    ImGui::SameLine();
    if (ImGui::SmallButton("Delete it")) {
        Bytes before = g.sel_edit;
        if (bseq_remove(g.sel_edit, open_cmd)) step("delete a command", before), open_cmd = -1;
        return;
    }
    ImGui::SetItemTooltip("Out of the cutscene (a track's first command: what it is - its others then act on nothing)");
    int fr[2] = {(int)c.start, (int)c.end};
    ImGui::SetNextItemWidth(160);
    if (ImGui::InputInt2("start / end frame", fr, ImGuiInputTextFlags_EnterReturnsTrue) && fr[0] >= 0 && fr[1] >= 0) {
        Bytes before = g.sel_edit;
        bseq_set_frames(g.sel_edit, c, (uint32_t)fr[0], (uint32_t)std::max(fr[0], fr[1]));
        step("command frames", before);
    }
    ImGui::SetItemTooltip("When it happens (frames at 30 a second; end = start: an instant)");
    std::vector<BseqPart> ps = bseq_parts(g.sel_edit.data() + c.at_data, c.size);
    for (size_t k = 0; k < ps.size(); k++) {
        const BseqPart &p = ps[k];
        ImGui::PushID((int)k);
        const uint8_t *d = g.sel_edit.data() + c.at_data + p.at;
        std::string nv;
        bool set = false;
        if (p.kind == BseqPart::Text) {
            char b[300];
            std::snprintf(b, sizeof b, "%s", bseq_text(g.sel_edit.data() + c.at_data, p).c_str());
            ImGui::SetNextItemWidth(-60);
            if (ImGui::InputText("text", b, std::min(sizeof b, p.len), ImGuiInputTextFlags_EnterReturnsTrue)) nv = b, set = true;
            ImGui::SetItemTooltip("%zu characters at most", p.len - 1);
        } else if (p.kind == BseqPart::Float && p.len == 4) {
            float f;
            std::memcpy(&f, d, 4);
            ImGui::SetNextItemWidth(140);
            if (ImGui::InputFloat("number", &f, 0, 0, "%.4g", ImGuiInputTextFlags_EnterReturnsTrue)) nv = std::to_string(f), set = true;
        } else if (p.len == 4) {
            int v;
            std::memcpy(&v, d, 4);
            ImGui::SetNextItemWidth(140);
            if (ImGui::InputInt("whole number", &v, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) nv = std::to_string(v), set = true;
        }
        if (set) {
            Bytes before = g.sel_edit;
            if (bseq_set(g.sel_edit, c, p, nv, err)) step(kind_of(c) + " value", before);
            else logf("Not set: %s", err.c_str());
        }
        ImGui::PopID();
    }
    if (ps.empty()) ImGui::TextDisabled("(no values)");
}

// Arceus's item.dat: every item by name, its record's numbers edited in place (formats/arceus_items)
void items_tab() {
    ItemTable it;
    if (!it.parse(g.sel_edit)) { ImGui::TextDisabled("not the item table this editor knows"); return; }
    MsgFile *names = messages().get(*g.game, "bin/message/English/common/itemname.dat");
    static char filter[64] = "";
    static int sel = -1;
    if (ImGui::Button("Save to mod") && g.sel_dirty) save_table();
    ImGui::SameLine();
    if (ImGui::Button("Revert")) { g.sel_edit = g.sel_data; g.sel_dirty = false; }
    ImGui::SameLine();
    ImGui::TextDisabled(g.sel_dirty ? "changed (not saved)" : "%zu items, %zu records", it.items, it.records);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##if", "find an item", filter, sizeof filter);
    ImGui::BeginChild("##il", ImVec2(0, 200), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY);
    for (size_t i = 1; i < it.items; i++) {
        if (it.record(g.sel_edit, i) < 0) continue;
        std::string n = names && i < names->lines.size() ? names->lines[i].text : "";
        if (n.empty() || n.find("[VAR") != std::string::npos) continue;  // (unused ids)
        std::string low = n, f = filter;
        for (char &c : low) c = (char)std::tolower((unsigned char)c);
        for (char &c : f) c = (char)std::tolower((unsigned char)c);
        if (!f.empty() && low.find(f) == std::string::npos) continue;
        if (ImGui::Selectable((n + "##" + std::to_string(i)).c_str(), sel == (int)i)) sel = (int)i;
    }
    ImGui::EndChild();
    long rec = sel > 0 ? it.record(g.sel_edit, (size_t)sel) : -1;
    if (rec < 0) { ImGui::TextDisabled("Pick an item."); return; }
    size_t shared = 0;
    for (size_t i = 0; i < it.items; i++) shared += it.record(g.sel_edit, i) == rec;
    ImGui::Text("#%d %s", sel, names && (size_t)sel < names->lines.size() ? names->lines[(size_t)sel].text.c_str() : "");
    if (shared > 1) ImGui::TextColored(ImVec4(1, .7f, .35f, 1), "its record is shared by %zu items: a change applies to all of them", shared);
    if (ImGui::BeginTable("##ifs", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        for (const ItemField &f : item_fields()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(f.name);
            ImGui::TableSetColumnIndex(1);
            int v = (int)item_get(g.sel_edit, rec, f);
            ImGui::SetNextItemWidth(110);
            ImGui::PushID(f.off);
            if (ImGui::InputInt("##v", &v, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue) && v >= 0) {
                Bytes before = g.sel_edit;
                item_set(g.sel_edit, rec, f, (uint32_t)v);
                g.sel_dirty = true;
                int s = g.selected;
                Bytes after = g.sel_edit;
                undo_stack().push({std::string("item ") + f.name, UndoOwner::Table, [s, before] { if (g.selected == s) g.sel_edit = before, g.sel_dirty = true; },
                                   [s, after] { if (g.selected == s) g.sel_edit = after, g.sel_dirty = true; }});
            }
            ImGui::PopID();
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", f.note);
        }
        ImGui::EndTable();
    }
}

bool g_redecode = false;  // (the table rebuilt: its tree decoded again once drawn)

// a field the file leaves at its default, set: the table rebuilt by fb::Doc (Arceus's game loads rebuilt tables:
// checked with personal and a move). path: Doc's ("entries/25/type2")
void set_absent(const std::string &path, const std::string &text) {
    fb::Doc d;
    std::string err;
    if (!d.read(g.sel_schema, g.sel_edit.data(), g.sel_edit.size(), err)) { logf("Not set: %s", err.c_str()); return; }
    if (d.unknown) { logf("Not set: the file has fields the schema doesn't name (a rebuild would lose them)"); return; }
    if (!d.set_scalar(path, text)) { logf("Not set: \"%s\" for %s", text.c_str(), path.c_str()); return; }
    Bytes before = g.sel_edit, after = d.write();
    g.sel_edit = after, g.sel_dirty = true, g_redecode = true;
    int s = g.selected;
    undo_stack().push({"set " + path, UndoOwner::Table, [s, before] { if (g.selected == s) g.sel_edit = before, g.sel_dirty = true, g_redecode = true; },
                       [s, after] { if (g.selected == s) g.sel_edit = after, g.sel_dirty = true, g_redecode = true; }});
    logf("%s set to %s: the table is rebuilt (%zu -> %zu bytes)", path.c_str(), text.c_str(), before.size(), after.size());
}

void value_rows(const fb::Value &v, int depth, const std::string &path = "") {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    bool open = false;
    ImGui::PushID(&v);
    if (!v.kids.empty()) open = ImGui::TreeNodeEx("##n", depth < 1 ? ImGuiTreeNodeFlags_DefaultOpen : 0, "%s", v.name.c_str());
    else ImGui::TreeNodeEx("##n", ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", v.name.c_str());
    ImGui::TableSetColumnIndex(1);
    ImGui::TextDisabled("%s", v.type.c_str());
    ImGui::TableSetColumnIndex(2);
    if (v.pos >= 0 && fb::scalar_size(v.scalar)) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%s", fb::scalar_text(v.scalar, g.sel_edit.data() + v.pos).c_str());
        std::string named = id_name(v.name, buf);
        ImGui::SetNextItemWidth(named.empty() ? -1 : 110);
        if (ImGui::InputText("##v", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue)) {
            Bytes before = g.sel_edit;
            if (fb::scalar_parse(v.scalar, buf, g.sel_edit.data() + v.pos)) {
                g.sel_dirty = true;
                int sel = g.selected;
                undo_stack().change(UndoOwner::Table, "table " + std::to_string(v.pos), "edit " + v.name,
                    [sel, before] { if (g.selected == sel) g.sel_edit = before, g.sel_dirty = true; },
                    [sel] { Bytes after = g.sel_edit; return std::function<void()>([sel, after] { if (g.selected == sel) g.sel_edit = after, g.sel_dirty = true; }); });
            } else logf("\"%s\" is not a %s", buf, fb::base_type_name(v.scalar));
        }
        size_t en = v.text.find("  (");
        if (en != std::string::npos && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", v.text.c_str() + en + 2);
        if (!named.empty()) ImGui::SameLine(), ImGui::TextDisabled("%s", named.c_str());
    } else if (v.pos < 0 && fb::scalar_size(v.scalar) && g.game && g.game->kind() == GameKind::Arceus && !path.empty()) {
        // (left at its default: setting it rebuilds the file)
        char buf[64] = "";
        ImGui::SetNextItemWidth(-1);
        std::string hint = v.text.substr(0, v.text.find("  (")) + " (default)";
        if (ImGui::InputTextWithHint("##d", hint.c_str(), buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue) && buf[0]) set_absent(path, buf);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Left at its default by the file: a value rebuilds the table (the game loads rebuilt tables)");
    } else ImGui::TextUnformatted(v.text.c_str());
    if (open) {
        for (const fb::Value &k : v.kids) {
            std::string part = k.name.size() > 2 && k.name[0] == '[' ? k.name.substr(1, k.name.size() - 2) : k.name;
            value_rows(k, depth + 1, depth == 0 && path.empty() ? part : path + "/" + part);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void inspector_panel() {
    ImGui::Begin("Inspector", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (g.busy) { ImGui::End(); return; }
    if (!g.game || g.selected < 0) { ImGui::TextDisabled("Select a file."); ImGui::End(); return; }
    const FileRef &f = g.game->files()[g.selected];
    ImGui::Text("%s", g.game->display_name(f).c_str());
    ImGui::TextDisabled("hash %s%s", hex64(f.hash).c_str(), f.modded ? "   (the mod's copy)" : "");
    if (f.modded) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Back to the game's file")) {
            std::string err;
            if (g.game->revert_mod(f, err)) {
                logf("%s: the mod's copy removed (the game's own file again)", f.path.c_str());
                select_file(g.selected);
                g.shown_dirty = true;
            } else logf("Not reverted: %s", err.c_str());
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this file from the mod: the game uses its original again.\nThe game's own files are never changed.");
    }
    if (!g.sel_err.empty()) { ImGui::TextColored(ImVec4(1, .5f, .4f, 1), "%s", g.sel_err.c_str()); ImGui::End(); return; }
    ImGui::TextDisabled("%zu bytes", g.sel_data.size());
    if (!g.schema_note.empty()) ImGui::TextDisabled("schema: %s", g.schema_note.c_str());
    if (f.path.size() > 6 && f.path.compare(f.path.size() - 6, 6, ".trscn") == 0 && ImGui::Button("Open in level editor")) open_level(f.path);
    if (f.path.size() > 6 && f.path.compare(f.path.size() - 6, 6, ".trmdl") == 0 && ImGui::Button("Open in animation editor")) open_anim(f.path);
    if (f.path.size() > 6 && f.path.compare(f.path.size() - 6, 6, ".trmdl") == 0) {
        ImGui::SameLine();
        if (ImGui::Button("Export to glTF...")) {
            static const SDL_DialogFileFilter flt[] = {{"glTF binary", "glb"}, {"glTF", "gltf"}};
            g.model_target = f.path;
            SDL_ShowSaveFileDialog(export_cb, nullptr, g.win, flt, 2, nullptr);
        }
        ImGui::SameLine();
        if (ImGui::Button("Import model...")) {
            static const SDL_DialogFileFilter flt[] = {{"3D models", "glb;gltf;obj"}, {"All files", "*"}};
            g.model_target = f.path;
            SDL_ShowOpenFileDialog(import_cb, nullptr, g.win, flt, 2, nullptr, false);
        }
        ImGui::SameLine();
        if (ImGui::Button("Import animation...")) {
            static const SDL_DialogFileFilter flt[] = {{"glTF", "glb;gltf"}, {"All files", "*"}};
            g.model_target = f.path;
            SDL_ShowOpenFileDialog(anim_import_cb, nullptr, g.win, flt, 2, nullptr, false);
        }
        ui_tip("A glTF animation (from Blender...) as one of the model's motions - or all its idles, or every motion");
    }
    if (f.path.size() > 5 && f.path.compare(f.path.size() - 5, 5, ".bntx") == 0) {  // a texture: its picture
        if (ImGui::Button("Export PNG...")) ask_texture_export(f.path);
        ImGui::SameLine();
        if (ImGui::Button("Replace with PNG...")) ask_texture_replace(f.path);
        ui_tip("Your own picture in its place: it goes into the mod (any size; mipmaps are made)");
        textures().get(f.path);
        textures().pump(*g.game, 30);
        const TexCache::Entry *e = textures().entry(f.path);
        if (e && e->id) {
            ImGui::TextDisabled("%ux%u %s, %u mips", e->w, e->h, e->format.c_str(), e->mips);
            float sz = std::min(ImGui::GetContentRegionAvail().x, 256.0f), ar = (float)e->h / (float)std::max(1u, e->w);
            ImGui::Image((ImTextureID)(intptr_t)e->id, ImVec2(sz, sz * ar));
        } else if (e && !e->err.empty()) ImGui::TextColored(ImVec4(1, .55f, .4f, 1), "%s", e->err.c_str());
    }
    if (ImGui::BeginTabBar("views")) {
        if (f.path.size() > 6 && f.path.compare(f.path.size() - 6, 6, ".trtml") == 0 && ImGui::BeginTabItem("Timeline")) {
            timeline_tab();
            ImGui::EndTabItem();
        }
        if (f.path.size() > 5 && f.path.compare(f.path.size() - 5, 5, ".bseq") == 0 && ImGui::BeginTabItem("Cutscene")) {
            sequence_tab();
            ImGui::EndTabItem();
        }
        if (g.game->kind() == GameKind::Arceus && f.path == "bin/pml/item/item.dat" && ImGui::BeginTabItem("Items")) {
            items_tab();
            ImGui::EndTabItem();
        }
        if (g.sel_has_schema && ImGui::BeginTabItem("Table")) {
            if (ImGui::Button("Save to mod") && g.sel_dirty) save_table();
            ImGui::SameLine();
            if (ImGui::Button("Revert")) { g.sel_edit = g.sel_data; g.sel_dirty = false; g_redecode = true; }
            ImGui::SameLine();
            bool arc = g.game->kind() == GameKind::Arceus;
            ImGui::TextDisabled(g.sel_dirty ? "changed (not saved)" : arc ? "a value the file leaves at its default: typed in, the table is rebuilt"
                                                                             : "values the file leaves at their defaults can't be changed yet");
            if (ImGui::BeginTable("tbl", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV)) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Field", ImGuiTableColumnFlags_WidthStretch, 0.4f);
                ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 0.25f);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.35f);
                ImGui::TableHeadersRow();
                value_rows(g.sel_value, 0);
                ImGui::EndTable();
            }
            if (g_redecode) g.sel_value = fb::decode(g.sel_schema, g.sel_edit.data(), g.sel_edit.size()), g_redecode = false;
            ImGui::EndTabItem();
        }
        if (f.path.size() > 4 && f.path.compare(f.path.size() - 4, 4, ".dat") == 0 && f.path.find("message/") != std::string::npos &&
            ImGui::BeginTabItem("Text")) {
            message_editor(*g.game, f.path);
            ImGui::EndTabItem();
        }
        if (g.sel_is_fb && ImGui::BeginTabItem("FlatBuffer")) {
            ImGui::BeginChild("fb");
            tree(g.sel_tree);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Hex")) {
            ImGui::BeginChild("hex");
            ImGui::PushFont(g.fonts.mono);
            ImGuiListClipper clip;
            clip.Begin((int)((g.sel_data.size() + 15) / 16));
            while (clip.Step())
                for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
                    char line[128];
                    int o = std::snprintf(line, sizeof line, "%08x  ", r * 16);
                    for (int k = 0; k < 16; k++) {
                        size_t i = (size_t)r * 16 + k;
                        o += i < g.sel_data.size() ? std::snprintf(line + o, sizeof line - o, "%02x ", g.sel_data[i])
                                                   : std::snprintf(line + o, sizeof line - o, "   ");
                    }
                    o += std::snprintf(line + o, sizeof line - o, " ");
                    for (int k = 0; k < 16 && (size_t)r * 16 + k < g.sel_data.size(); k++) {
                        uint8_t c = g.sel_data[(size_t)r * 16 + k];
                        line[o++] = c >= 0x20 && c < 0x7f ? (char)c : '.';
                    }
                    line[o] = 0;
                    ImGui::TextUnformatted(line);
                }
            ImGui::PopFont();
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void save_table() {
    if (!g.game || g.selected < 0 || !g.sel_dirty) return;
    const FileRef &f = g.game->files()[g.selected];
    std::string err;
    if (g.game->write_mod(f, g.sel_edit, err)) {
        logf("Saved %s into the mod", f.path.c_str());
        g.sel_dirty = false;
        g.game->refresh_names();
    } else logf("Not saved: %s", err.c_str());
}

void do_undo() {
    if (!undo_stack().can_undo()) { logf("Nothing to undo"); return; }
    logf("Undid: %s", undo_stack().undo().c_str());
}

void do_redo() {
    if (!undo_stack().can_redo()) { logf("Nothing to redo"); return; }
    logf("Redid: %s", undo_stack().redo().c_str());
}

// Z-A: the level id a save names for a scene (its place: "t1" Lumiose - its wild zones are inside it -, "t1_i001" Hotel
// Z ...), "" when the scene isn't a level the game can start in
static std::string za_level_id(Game &gm, const std::string &scene) {
    for (const Place &p : game_places(gm)) {
        if (p.open != scene) continue;
        if (p.group == "Wild Zones" || p.id.rfind("t1_wild", 0) == 0) return "t1";
        return p.id;
    }
    size_t a = scene.find("/area/");  // (a scene not listed: <...>/area/<id>_/<id>_0.trscn)
    if (a == std::string::npos) return "";
    size_t b = scene.find('/', a + 6);
    std::string id = scene.substr(a + 6, b == std::string::npos ? std::string::npos : b - a - 6);
    if (!id.empty() && id.back() == '_') id.pop_back();
    return id.size() < 32 && id.find('/') == std::string::npos ? id : "";
}

// Z-A: the Play save copy (both files of save_0) edited: its place set to that level and spot (level "": left), so the
// game starts there; the story's flags and works (flags / works null: left) - the save as if played to that point.
// set / missing: how many story values were written / aren't the save's
static bool za_save_edit(const std::string &dir, const std::string &level, const float at[3], const std::map<std::string, int> *flags,
                         const std::map<std::string, int> *works, int &set, int &missing, std::string &err) {
    bool any = false;
    for (const char *f : {"main", "backup"}) {
        std::string path = dir + "/save_0/" + f;
        Bytes b;
        ZaSave sv;
        if (!read_file(path, b)) continue;
        if (!sv.load(b, err)) return false;
        if (!level.empty() && !sv.set_place(level, at, 0)) { err = "the save has no place to set"; return false; }
        set = missing = 0;
        for (const std::map<std::string, int> *m : {flags, works})
            if (m)
                for (auto &[n, v] : *m) (sv.set_named(n, (uint64_t)(int64_t)v) ? set : missing)++;
        Bytes out = sv.write();
        if (!write_file(path, out.data(), out.size())) { err = "could not write " + path; return false; }
        any = true;
    }
    if (!any) err = "no save_0/main in the save copy";
    return any;
}

// Play / Play here (app/play): the game from its recomp's folder, with the open mod, everything saved into it first
void play_game(const float *at, int story) {
    if (!g.game) return;
    bool za = g.game->kind() == GameKind::ZA;
    const std::string &root = za ? g.set.recomp_za : g.set.recomp_pla;
    if (root.empty()) { logf("Set the %s recomp folder in File > Settings: Play starts the game from there", za ? "Z-A" : "Arceus"); g.show_settings = true; return; }
    std::string mod;
    if (!g.game->mod().empty()) {
        fs::path m = fs::path(g.game->mod()).parent_path();  // (<mods folder>/<name>/romfs)
        std::error_code ec;
        if (!fs::equivalent(m.parent_path(), fs::path(root) / "mods", ec)) {
            logf("Not started: the mod is in %s, not in this recomp's mods folder (%s/mods), so the game wouldn't load it. "
                 "Set the mods folder to that one in File > Settings.", m.parent_path().string().c_str(), root.c_str());
            return;
        }
        mod = m.filename().string();
        if (anything_unsaved()) save_all();
    }
    std::string err;
    PlayOpts o;
    o.mod = mod, o.at = at, o.story = story;
    o.exe = za ? g.set.recomp_exe_za : g.set.recomp_exe_pla;
    // Arceus: the open area, gone to first (the game's own map change), so the save can be anywhere (a story is set at that change: always with the area)
    if (!za && (at || story >= 0) && g.lv.is_open() && g.lv.level()->scene_path.rfind("ha_area", 0) == 0) o.area = g.lv.level()->scene_path;
    if (!za && story >= 0) {  // (the flags the story's phases have set and cleared by then: as if played that far)
        std::string e0;
        event_data().load(*g.game, e0);
        std::map<std::string, int> fl = event_data().story_flags(*g.game, story);
        std::string txt;
        for (auto &[n, v] : fl) txt += n + "=" + std::to_string(v) + "\n";
        o.flags_file = Settings::dir() + "/play-story-flags.txt";
        if (!write_file(o.flags_file, (const uint8_t *)txt.data(), txt.size())) o.flags_file.clear();
        else logf("Story %d: %zu flags the phases before it set or clear go with it", story, fl.size());
    }
    // a copy of the save, made again each time: what's done in the game isn't kept, and the player's own save is safe
    std::string copy = Settings::dir() + (za ? "/play-save-za" : "/play-save-pla");
    bool have_save = play_save_copy(root, copy, err);
    if (have_save) o.save_dir = copy;
    else logf("No save to start from (%s): the game starts a new one, its prologue first. Play once yourself past it and save.", err.c_str()), o.save_dir = copy;
    err.clear();
    // Z-A: the save copy starts in the open level, at the spot (the save's own level can be another one), and at a story
    // point it has that point's flags and works (the story phase, what the phases before it set, the quests' progress)
    std::string za_level;
    if (za && have_save && g.lv.is_open() && (at || story >= 0)) {
        if (at) za_level = za_level_id(*g.game, g.lv.level()->scene_path);
        if (at && za_level.empty()) logf("This scene isn't a level the game starts in: the player is put at the spot only if your save is in it");
        std::map<std::string, int> fl, wk;
        if (story >= 0) g.lv.story_values(*g.game, fl, wk);
        int set = 0, missing = 0;
        if (!za_save_edit(copy, za_level, at, story >= 0 ? &fl : nullptr, story >= 0 ? &wk : nullptr, set, missing, err))
            logf("Couldn't edit the save copy (%s): it plays as saved", err.c_str()), za_level.clear();
        else if (story >= 0) logf("Story phase %d: %d flags and works set in the save copy (%d the save doesn't have)", story, set, missing);
        err.clear();
    }
    if (!play_recomp(root, o, err)) { logf("Not started: %s", err.c_str()); return; }
    std::string with = mod.empty() ? "no mod" : "the mod " + mod;
    if (story >= 0) with += (za ? " at phase " : " at story ") + std::to_string(story);
    if (at && !o.area.empty())
        logf("Starting the game with %s, on a copy of your save (nothing is kept). Once it has loaded it goes to %s, at %.1f %.1f %.1f",
             with.c_str(), o.area.c_str(), at[0], at[1], at[2]);
    else if (at && !za_level.empty())
        logf("Starting the game with %s, on a copy of your save (nothing is kept), in %s at %.1f %.1f %.1f", with.c_str(), za_level.c_str(), at[0], at[1], at[2]);
    else if (at) logf("Starting the game with %s, on a copy of your save. Once the level has loaded you'll be put at %.1f %.1f %.1f",
                      with.c_str(), at[0], at[1], at[2]);
    else logf("Starting the game with %s, on a copy of your save (nothing is kept)", with.c_str());
}

bool anything_unsaved() { return g.lv.dirty() || (g.av.is_open() && g.av.dirty()) || g.sel_dirty || npc_data().dirty() || messages().dirty() || pokemon_data().dirty() || event_data().dirty() || quest_data().dirty() || za_events().dirty() || terrain_edit().dirty() || za_lua().dirty(); }

void save_all() {  // (Ctrl+S)
    if (!g.game) return;
    if (g.game->mod().empty()) { logf("Open or make a mod first (File > New mod): saves go into a mod"); g.show_new_mod = true; return; }
    bool any = false;
    if (g.lv.dirty()) save_level(), any = true;
    if (g.av.is_open() && g.av.dirty()) save_anim(), any = true;
    if (g.sel_dirty) save_table(), any = true;
    std::string err;
    if (npc_data().dirty()) {
        any = true;
        if (npc_data().save(*g.game, err)) logf("Saved the NPCs' looks into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (messages().dirty()) {
        any = true;
        if (messages().save(*g.game, err)) logf("Saved the edited text into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (pokemon_data().dirty()) {
        any = true;
        if (pokemon_data().save(*g.game, err)) logf("Saved the Pokemon spawns into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (quest_data().dirty()) {
        any = true;
        if (quest_data().save(*g.game, err)) logf("Saved the requests into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (event_data().dirty()) {
        any = true;
        if (event_data().save(*g.game, err)) logf("Saved the event edits (triggers, scripts) into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (terrain_edit().dirty()) {
        any = true;
        if (terrain_edit().save(*g.game, err)) logf("Saved the terrain (its heights, heightmap and normal map) into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (za_events().dirty()) {
        any = true;
        if (za_events().save(*g.game, err)) logf("Saved the story edits (triggers, phases, quests) into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    if (za_lua().dirty()) {
        any = true;
        if (za_lua().save(*g.game, err)) logf("Saved the event scripts (event_ik.blua; main.blua too when there are new events) into the mod");
        else logf("Not saved: %s", err.c_str());
    }
    g.shown_dirty = true;
    if (!any) logf("Nothing to save");
}

void use_mod(const std::string &name) {
    if (!g.game) return;
    g.game->set_mod(name.empty() ? "" : mods_dir() + "/" + name + "/romfs");
    textures().clear();  // (the mod may have its own textures, text and NPC tables)
    messages().clear();
    npc_data() = NpcData();
    pokemon_data() = PokemonData();
    za_lua().reset();  // (the event scripts: the new mod's copy read on next use)
    places_reset();
    g.shown_dirty = true;
    logf(name.empty() ? "No mod open: changes can't be saved until one is" : "Mod %s open", name.c_str());
}

std::string mod_name();
// the open mod's scripts folder: <mods>/<mod>/lua ("" no mod open)
std::string lua_dir_of_mod() {
    std::string m = mod_name();
    return m.empty() ? "" : mods_dir() + "/" + m + "/lua";
}

std::string mod_name() {
    if (!g.game || g.game->mod().empty()) return "";
    std::string m = g.game->mod();
    if (m.size() > 6 && m.compare(m.size() - 6, 6, "/romfs") == 0) m.resize(m.size() - 6);
    return m.substr(m.find_last_of("/\\") + 1);
}

// under the menu: the game, the mod, saving, the editors
void toolbar() {
    ImGuiViewport *vp = ImGui::GetMainViewport();
    static int rows = 1;  // (last frame's: the bar grows when a narrow window wraps it)
    float h = rows * ImGui::GetFrameHeight() + (rows - 1) * ImGui::GetStyle().ItemSpacing.y + ImGui::GetStyle().WindowPadding.y * 1.2f;
    int wraps = 0;
    // (an item goes on the line before it only when it fits, else it starts the next line)
    auto flow = [&wraps](float w, float gap = -1) {
        float sp = gap >= 0 ? gap : ImGui::GetStyle().ItemSpacing.x;
        if (ImGui::GetItemRectMax().x + sp + w <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine(0, sp);
        else wraps++;
    };
    auto bw = [](const char *l) { return ImGui::CalcTextSize(l, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2; };
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 4));
    if (ImGui::BeginViewportSideBar("##toolbar", vp, ImGuiDir_Up, h, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar * 0)) {
        bool za = g.game && g.game->kind() == GameKind::ZA, pla = g.game && g.game->kind() == GameKind::Arceus;
        ImGui::BeginDisabled(g.busy);
        if (ui_toggle("Legends: Z-A", za, "Open Pokemon Legends: Z-A (its romfs folder is set in Settings)") && !za) open_game(GameKind::ZA);
        flow(bw("Legends: Arceus"), 2);
        if (ui_toggle("Legends: Arceus", pla, "Open Pokemon Legends: Arceus") && !pla) open_game(GameKind::Arceus);
        flow(ImGui::CalcTextSize("Mod").x + 8 + 190, 18);
        ImGui::BeginDisabled(!g.game);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Mod");
        ImGui::SameLine();
        std::string cur = mod_name();
        ImGui::SetNextItemWidth(190);
        if (ImGui::BeginCombo("##mod", cur.empty() ? "(none: read only)" : cur.c_str())) {
            if (ImGui::Selectable("(none)", cur.empty())) use_mod("");
            for (const std::string &m : g.mods)
                if (ImGui::Selectable(m.c_str(), m == cur)) use_mod(m);
            ImGui::Separator();
            if (ImGui::Selectable("New mod...")) g.show_new_mod = true;
            ImGui::EndCombo();
        }
        bool unsaved = anything_unsaved();
        flow(bw("Save *"));
        if (ui_toggle(unsaved ? "Save *" : "Save", unsaved, "Save every change into the mod (Ctrl+S)")) save_all();
        flow(bw("Undo"), 2);
        ImGui::BeginDisabled(!undo_stack().can_undo());
        if (ImGui::Button("Undo")) do_undo();
        ImGui::EndDisabled();
        ui_tip(undo_stack().can_undo() ? ("Undo " + undo_stack().undo_label() + " (Ctrl+Z)").c_str() : "Undo (Ctrl+Z)");
        flow(bw("Redo"), 2);
        ImGui::BeginDisabled(!undo_stack().can_redo());
        if (ImGui::Button("Redo")) do_redo();
        ImGui::EndDisabled();
        ui_tip(undo_stack().can_redo() ? ("Redo " + undo_stack().redo_label() + " (Ctrl+Y)").c_str() : "Redo (Ctrl+Y)");
        flow(bw("Play"), 18);
        if (ImGui::Button("Play")) play_game(nullptr);
        ui_tip("Start the game with this mod (everything saved into it first), from the recomp folder in Settings.\n"
               "Right-click a spot in the level for Play here: the player is put there once the level has loaded.");
        flow(bw("Open scene..."));
        if (ImGui::Button(pla ? "Open area..." : "Open scene...")) g.show_open_scene = true;
        ui_tip("The level editor: a scene (Z-A) or an area (Arceus)");
        flow(bw("Models"));
        if (ImGui::Button("Models")) {
            g.type_filter = FkModel, g.shown_dirty = true;
            std::snprintf(g.filter, sizeof g.filter, "%s", za ? "ik_pokemon/data/" : "bin/pokemon/");
        }
        ui_tip("List the Pokemon models (double-click one for the animation editor)");
        flow(bw("Textures"));
        if (ImGui::Button("Textures")) g.type_filter = FkTexture, g.shown_dirty = true;
        ui_tip("List the textures (select one to see it, export it or replace it)");
        flow(bw("Home"));
        if (ImGui::Button("Home")) g.show_home = true, ImGui::SetWindowFocus("Home");
        flow(bw("Controls"));
        if (ImGui::Button("Controls")) g.show_controls = true, ImGui::SetWindowFocus("Controls");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        flow(ImGui::CalcTextSize("no Oodle decoder").x, 18);
        ImGui::AlignTextToFramePadding();
        bool oodle = oodle_available() || (g.game && !(za ? g.set.recomp_za : g.set.recomp_pla).empty());
        ImGui::TextColored(oodle ? ImVec4(.45f, .85f, .5f, 1) : ImVec4(1, .6f, .3f, 1), oodle ? "Oodle ready" : "no Oodle decoder");
        ui_tip(oodle ? "Compressed game files are decoded by your own recomp (or Oodle library)"
                     : "Set the recomp folder in Settings: most Z-A files can't be read without it");
    }
    ImGui::End();
    ImGui::PopStyleVar();
    rows = 1 + wraps;
}

void status_bar() {
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 3));
    if (ImGui::BeginViewportSideBar("##status", vp, ImGuiDir_Down, ImGui::GetTextLineHeight() + 8, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings)) {
        if (g.game) {
            ImGui::TextDisabled("%s  |  %zu files", game_title(g.game->kind()), g.game->files().size());
            ImGui::SameLine();
            std::string m = mod_name();
            if (m.empty()) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "|  no mod (read only)");
            else ImGui::TextDisabled("|  mod: %s", m.c_str());
            if (anything_unsaved()) ImGui::SameLine(), ImGui::TextColored(ImVec4(1, .8f, .35f, 1), "|  unsaved changes (Ctrl+S)");
            if (textures().pending()) ImGui::SameLine(), ImGui::TextDisabled("|  textures loading: %zu", textures().pending());
        } else ImGui::TextDisabled("No game open: pick one in the toolbar (folders in File > Settings)");
        {
            std::lock_guard<std::mutex> lk(g_log_lock);
            if (!g.log.empty()) {
                // (the last log line at the right, after what's left of it: cut short with "..." when it doesn't fit)
                std::string l = g.log.back();
                float left = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + 20, room = ImGui::GetWindowWidth() - left - 12;
                float w = ImGui::CalcTextSize(l.c_str()).x;
                if (w > room) {
                    float dots = ImGui::CalcTextSize("...").x;
                    while (!l.empty() && ImGui::CalcTextSize(l.c_str()).x + dots > room) l.resize(l.size() > 8 ? l.size() - 4 : 0);
                    if (!l.empty()) l += "...";
                    w = ImGui::CalcTextSize(l.c_str()).x;
                }
                if (!l.empty()) {
                    ImGui::SameLine(std::max(left, ImGui::GetWindowWidth() - w - 12));
                    ImGui::TextDisabled("%s", l.c_str());
                }
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// the start page: what's set up, and where to begin
void home_window() {
    if (!g.show_home) return;
    static int raise = 3;  // (to the front at start, over the editors' tabs)
    if (raise > 0 && !g.lv.is_open() && !g.av.is_open()) raise--, ImGui::SetNextWindowFocus();
    if (ImGui::Begin("Home", &g.show_home)) {
        ImGui::PushFont(g.fonts.title);
        ImGui::TextColored(ui_accent(), "Legends Studio");
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s  -  a mod editor for Pokemon Legends: Arceus and Z-A (the LZ&A recomps)", kVersion);
        ImGui::Spacing();
        ImGui::SeparatorText("Setup");
        bool rz = !g.set.romfs_za.empty(), rp = !g.set.romfs_pla.empty();
        ui_check(rz || rp, rz && rp ? "Both games' romfs folders are set" : rz ? "Z-A romfs set (Arceus not set)" : rp ? "Arceus romfs set (Z-A not set)" : "Set your extracted romfs folders");
        ui_check(oodle_available() || !g.set.recomp_za.empty() || !g.set.recomp_pla.empty(), "Oodle: a recomp folder (or an Oodle library) to read compressed files");
        ui_check(!g.set.mods_za.empty() || !g.set.mods_pla.empty(), "A mods folder (each recomp's mods/ folder)");
        ui_check(g.game != nullptr, g.game ? (std::string("Open: ") + game_title(g.game->kind())).c_str() : "Open a game (the toolbar's buttons)");
        ui_check(g.game && !g.game->mod().empty(), "A mod to save into (toolbar > Mod > New mod...)");
        if (ImGui::Button("Setup guide...")) setup_guide_open(g.set);
        ImGui::SameLine();
        if (ImGui::Button("Settings...")) g.show_settings = true;
        ImGui::SameLine();
        if (ImGui::Button("New mod...") && g.game) g.show_new_mod = true;
        ImGui::Spacing();
        ImGui::SeparatorText("Start");
        if (ImGui::BeginTable("start", 2, ImGuiTableFlags_SizingStretchSame)) {
            auto card = [](const char *title, const char *text) {
                ImGui::TableNextColumn();
                ImGui::PushFont(g.fonts.title);
                ImGui::TextUnformatted(title);
                ImGui::PopFont();
                ImGui::TextWrapped("%s", text);
            };
            card("Levels", "Toolbar > Open scene / area. Click objects, move them with the gizmo (W / E / R), and save. Z-A's "
                           "field_0 scene is all of Lumiose; Arceus's ha_area00 is Jubilife Village.");
            card("Characters", "Toolbar > Models, double-click one: its skinned mesh, bones and animations. Edit poses and "
                               "keys, and the material colours (Materials panel).");
            ImGui::TableNextRow();
            card("Models", "Inspector > Export to glTF... opens in Blender with the rig and textures' names; Import model... "
                           "puts your mesh in place of the game's.");
            card("Textures", "Toolbar > Textures, or the Materials panel: every texture can be exported as PNG and replaced "
                             "with your own (it goes into the mod and shows in the views at once).");
            ImGui::TableNextRow();
            card("NPCs & dialogue", "Open a level: its NPCs are listed in the NPCs panel. Move them, change their look, and edit "
                                    "what they say and when - rules of conditions and lines, in every language.");
            ImGui::TableNextRow();
            card("Data", "Tables open as a property grid in the Inspector: Z-A's by the schemas it ships (encounters, items, "
                         "Pokemon...), Arceus's by the editor's own (species, moves, evolutions, learnsets, shops, trainers), "
                         "ids shown with their names.");
            card("Playing a mod", "Pick the mod on the recomp's start screen. The game files are never changed: everything "
                                  "goes into mods/<name>/romfs.");
            ImGui::EndTable();
        }
        ImGui::Spacing();
        if (ImGui::Button("Controls (F1)")) g.show_controls = true;
        ImGui::SameLine();
        bool sh = g.set.show_home;
        if (ImGui::Checkbox("Show this page at start", &sh)) g.set.show_home = sh, g.set.save();
    }
    ImGui::End();
}

// Help > Controls (also the "?" in each view)
void controls_window() {
    if (!g.show_controls) return;
    ImGui::SetNextWindowSize(ImVec2(560, 640), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Controls", &g.show_controls)) {
        auto table = [](const char *title, std::initializer_list<std::pair<const char *, const char *>> rows) {
            ImGui::PushFont(g.fonts.title);
            ImGui::TextUnformatted(title);
            ImGui::PopFont();
            if (ImGui::BeginTable(title, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Do this", ImGuiTableColumnFlags_WidthStretch, 0.45f);
                ImGui::TableSetupColumn("To", ImGuiTableColumnFlags_WidthStretch, 0.55f);
                for (auto &[k, v] : rows) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(ui_accent(), "%s", k);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextWrapped("%s", v);
                }
                ImGui::EndTable();
            }
            ImGui::Spacing();
        };
        table("Level editor", {{"Left click", "Select an object (empty sky: select nothing)"},
                               {"Right-drag", "Look around"},
                               {"Hold right + W A S D", "Fly forward / left / back / right"},
                               {"Hold right + Q / E", "Fly down / up"},
                               {"Shift while flying", "Fly faster"},
                               {"Middle-drag", "Pan"},
                               {"Mouse wheel", "Zoom"},
                               {"Right click (no drag)", "The object's menu: copy, paste here, delete, add a model, textures, edit, export, import"},
                               {"W / E / R", "Gizmo: move / rotate / scale (right button not held)"},
                               {"F", "Frame the selection"},
                               {"Ctrl+C / Ctrl+V", "Copy the selected object / paste a copy where the mouse points (also in the right-click menu)"},
                               {"Del", "Delete the selected object (also in its right-click menu)"},
                               {"Right click > Play here", "Start the game with the mod; the player is put there once the level has loaded (NPCs by story on: at that story point too)"},
                               {"Right click > Add a model here", "Pick a game model: it goes where you clicked"},
                               {"Drag the gizmo", "Move, turn or scale the selected object"},
                               {"NPCs by story (toolbar)", "Only the NPCs the story shows at that phase / time of day; arrows jump to the phases the game names"},
                               {"NPCs within X m (toolbar)", "Only the NPCs near the camera (drag to 0 for any distance)"},
                               {"Haze (toolbar)", "Distance haze on / off"},
                               {"Animate (toolbar)", "Characters and Pokemon within 60 m play their idle animations"},
                               {"Navmesh (toolbar)", "The navigation mesh: where characters and Pokemon can walk (pick the file and mesh beside it)"},
                               {"NPCs panel: NPCs / Pokemon", "List the NPCs or the Pokemon spawners; click one to go to it"}});
        table("Animation editor", {{"Left- or right-drag", "Orbit around the model"},
                                   {"Middle-drag", "Move the view up / down"},
                                   {"Mouse wheel", "Zoom"},
                                   {"Left click a bone's dot", "Select the bone (its weights show in red)"},
                                   {"Play / Pause, speed", "Playback"},
                                   {"Drag the frame bar", "Scrub (pauses)"}});
        table("Everywhere", {{"Ctrl+S", "Save everything into the mod"},
                             {"Ctrl+Z", "Undo (moves, poses, keys, colours, table values, custom textures, imports)"},
                             {"Ctrl+Y / Ctrl+Shift+Z", "Redo"},
                             {"Double-click in Files", "Open a scene (level editor) or a model (animation editor)"},
                             {"Drag a number box", "Change the value"},
                             {"Ctrl+click / double-click a number", "Type a value"},
                             {"Drag a panel's tab", "Move or dock the panel"}});
    }
    ImGui::End();
}

void log_panel() {
    ImGui::Begin("Log");
    {
        std::lock_guard<std::mutex> lk(g_log_lock);
        ImGui::PushFont(g.fonts.mono);
        for (const std::string &l : g.log) {
            bool bad = contains_ci(l, "could not") || contains_ci(l, "not saved") || contains_ci(l, "can't") || contains_ci(l, ": no ") ||
                       contains_ci(l, "error") || contains_ci(l, "failed");
            bool good = !bad && (contains_ci(l, "saved") || contains_ci(l, "exported") || contains_ci(l, "opened"));
            if (bad) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, .6f, .45f, 1));
            else if (good) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.55f, .9f, .6f, 1));
            ImGui::TextWrapped("%s", l.c_str());
            if (bad || good) ImGui::PopStyleColor();
        }
        ImGui::PopFont();
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    ImGui::End();
}

}  // namespace

namespace ls {
ImFont *ui_mono_font() { return g.fonts.mono; }  // (ui.h)
}

int main(int argc, char **argv) {
    if (!SDL_Init(SDL_INIT_VIDEO)) { SDL_Log("SDL_Init: %s", SDL_GetError()); return 1; }
    g.pending_lock = SDL_CreateMutex();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    int ww = 1600, wh = 900;
    if (const char *ws = std::getenv("LS_WINDOW")) std::sscanf(ws, "%dx%d", &ww, &wh);  // (tests: another size)
    SDL_Window *win = SDL_CreateWindow((std::string("Legends Studio ") + kVersion).c_str(), ww, wh, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    g.win = win;
    if (!win) {  // (said in a box too: a Windows double-click has no console to read)
        std::string e = std::string("Couldn't open an OpenGL 3.3 window: ") + SDL_GetError() +
                        "\n\nUnder Wine on Linux, try Wine's Wayland driver: env -u DISPLAY wine legends-studio.exe "
                        "(or run the native Linux build).";
        SDL_Log("%s", e.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Legends Studio", e.c_str(), nullptr);
        return 1;
    }
    SDL_GLContext gl = SDL_GL_CreateContext(win);
    SDL_GL_MakeCurrent(win, gl);
    SDL_GL_SetSwapInterval(1);
    if (!gl_load()) SDL_Log("some OpenGL 3.3 functions are missing: the level view may not work");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    static std::string ini = Settings::dir() + "/layout11.ini";  // (11: Home, the editors' windows, Materials, NPCs, NPC, Events, Quests, Quest Builder)
    io.IniFilename = ini.c_str();
    bool first_layout = !fs::exists(ini);
    ImGui_ImplSDL3_InitForOpenGL(win, gl);
    ImGui_ImplOpenGL3_Init("#version 330");

    g.set.load();
    g.show_home = g.set.show_home;
    // the first start (no settings yet, or nothing set up and the guide never finished): the setup guide
    if (!g.set.loaded || (!g.set.setup_done && g.set.romfs_za.empty() && g.set.romfs_pla.empty()) || std::getenv("LS_TEST_SETUP")) setup_guide_open(g.set);
    if (!g.set.oodle_lib.empty()) {
        std::string err;
        if (oodle_load(g.set.oodle_lib, err)) logf("Oodle loaded from %s", g.set.oodle_lib.c_str());
    }
    scan_mods();
    logf("Legends Studio %s. Settings: %s", kVersion, Settings::dir().c_str());
    if (g.set.last_game == "za" && !g.set.romfs_za.empty()) open_game(GameKind::ZA);
    else if (g.set.last_game == "pla" && !g.set.romfs_pla.empty()) open_game(GameKind::Arceus);
    for (int i = 1; i + 1 < argc; i++)  // --mod <name>: that mod open
        if (!std::strcmp(argv[i], "--mod") && g.game) {
            g.game->set_mod(mods_dir() + "/" + argv[i + 1] + "/romfs");
            logf("Mod %s open", argv[i + 1]);
        }
    for (int i = 1; i + 1 < argc; i++)  // --area <name>: open an Arceus area in the level editor
        if (!std::strcmp(argv[i], "--area") && g.game) open_level(argv[i + 1]);
    for (int i = 1; i + 1 < argc; i++)  // --select <game path>: open that file (and show it in the list)
        if (!std::strcmp(argv[i], "--select") && g.game) {
            int fi = g.game->find(fnv1a64(argv[i + 1]));
            if (fi < 0) { logf("%s: no such file", argv[i + 1]); continue; }
            g.game->names().add(argv[i + 1]);  // (a path given here is a name learnt)
            g.game->refresh_names();
            std::snprintf(g.filter, sizeof g.filter, "%s", argv[i + 1]);
            g.shown_dirty = true;
            select_file(fi);
            std::string p = argv[i + 1];
            if (p.size() > 6 && p.compare(p.size() - 6, 6, ".trscn") == 0) open_level(p);
            if (p.size() > 6 && p.compare(p.size() - 6, 6, ".trmdl") == 0) open_anim(p);
        }
    for (int i = 1; i + 1 < argc; i++)  // --play-event <script>: played in the open level (tests)
        if (!std::strcmp(argv[i], "--play-event") && g.lv.is_open()) {
            std::string err;
            if (!g.lv.play_event(*g.game, argv[i + 1], err)) logf("Can't play %s: %s", argv[i + 1], err.c_str());
        }
    for (int i = 1; i + 1 < argc; i++) {  // --events: the level's event overlay; --event <script>: that event in the Events panel
        if (!std::strcmp(argv[i], "--events") && g.lv.is_open()) g.lv.show_events(true);
        if (!std::strcmp(argv[i], "--event")) {
            if (g.game && g.game->kind() == GameKind::ZA) za_events_select(argv[i + 1]);
            else events_select(argv[i + 1]);
        }
        if (!std::strcmp(argv[i], "--event-phase")) events_show_phases(std::atoi(argv[i + 1]));  // (the i-th story phase)
    }
    if (const char *ti = std::getenv("LS_TEST_IMPORT"); ti && g.game) {  // (tests: "<model>|<file>|<bones 0-2>|<textures 0/1>[|show]" - Import model)
        std::vector<std::string> a;
        for (std::string t = ti; !t.empty();) { size_t b = t.find('|'); a.push_back(t.substr(0, b)); t = b == std::string::npos ? "" : t.substr(b + 1); }
        if (a.size() >= 4) {
            g.model_target = a[0], g.import_file = a[1], g.import_bones = std::atoi(a[2].c_str()), g.import_textures = a[3] == "1";
            if (a.size() > 4 && a[4] == "show") g.show_import = true;  // (|show: the window open, nothing imported)
            else run_import();
        }
    }
    if (const char *ta = std::getenv("LS_TEST_ANIMIMPORT"); ta && g.game) {  // (tests: "<model>|<file>|<anim #>|<target>|<merge 0/1>|<own length 0/1>[|go]")
        std::vector<std::string> a;
        for (std::string t = ta; !t.empty();) { size_t b = t.find('|'); a.push_back(t.substr(0, b)); t = b == std::string::npos ? "" : t.substr(b + 1); }
        if (a.size() >= 6) {
            open_anim_import(a[0], a[1]);
            g.anim_pick = std::atoi(a[2].c_str());
            for (size_t i = 0; i < g.anim_targets.size(); i++) if (g.anim_targets[i] == a[3]) g.anim_target = (int)i;
            g.anim_merge = a[4] == "1", g.anim_own_length = a[5] == "1";
            if (a.size() > 6 && a[6] == "go") run_anim_import();
        }
    }
    if (std::getenv("LS_TEST_EVEDIT") && g.game) events_test_edit(*g.game);
    if (std::getenv("LS_TEST_SCRIPTEDIT") && g.game) events_test_scriptedit(*g.game);  // ("<script>|<method>|<lua file>")
    if (std::getenv("LS_TEST_EVADD") && g.game) events_test_add(*g.game);
    if (std::getenv("LS_TEST_QUEST") && g.game) quests_test(*g.game, g.lv);
    if (std::getenv("LS_TEST_OUTFITS") && g.game) outfits_test(*g.game), g.show_outfits = true;
    if (std::getenv("LS_TEST_ROOM") && g.game) rooms_test(*g.game), g.show_rooms = true;
    if (std::getenv("LS_TEST_ZAVALUE") && g.game) za_events_test_value(*g.game);  // ("<event>|<statement>|<value #>|<value>")
    if (std::getenv("LS_TEST_ZACODE") && g.game) za_events_test_code(*g.game);
    if (std::getenv("LS_TEST_ZANEW") && g.game) za_events_test_new(*g.game);
    if (std::getenv("LS_TEST_EVSAVE") && g.game) save_all();
    for (int i = 1; i + 1 < argc; i++)  // --object <name part>: select (and frame) a level object
        if (!std::strcmp(argv[i], "--object") && g.lv.is_open()) {
            int o = g.lv.find_object(argv[i + 1]);
            if (o < 0 && std::string(argv[i + 1]).rfind("type:", 0) == 0)  // (tests: "type:pokemon" - the first of that type)
                for (size_t k = 0; k < g.lv.level()->objects.size() && o < 0; k++)
                    if (g.lv.level()->objects[k].type == argv[i + 1] + 5) o = (int)k;
            if (o >= 0) g.lv.select(o), g.lv.frame_selection();
            else logf("%s: no such object", argv[i + 1]);
        }
    for (int i = 1; i + 6 < argc; i++)  // --cam x y z yaw pitch distance: the level view's camera
        if (!std::strcmp(argv[i], "--cam") && g.lv.is_open()) {
            float t[3] = {(float)std::atof(argv[i + 1]), (float)std::atof(argv[i + 2]), (float)std::atof(argv[i + 3])};
            g.lv.set_camera(t, (float)std::atof(argv[i + 4]), (float)std::atof(argv[i + 5]), (float)std::atof(argv[i + 6]));
        }
    for (int i = 1; i + 3 < argc; i++)  // --story <phase> <day 1/0> <radius>: the NPC filter on (before LS_TEST_PLAY: Play here plays there)
        if (!std::strcmp(argv[i], "--story")) g.lv.set_story(true, std::atoi(argv[i + 1]), std::atoi(argv[i + 2]) != 0, (float)std::atof(argv[i + 3]));
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], "--dlc")) g.lv.set_dlc(std::atoi(argv[i + 1]));  // (tests: Z-A's DLC phase, after --story)
    if (const char *tp = std::getenv("LS_TEST_PLAY")) {  // (tests: "x y z" - Play here at that spot (at the story filter's point when on), "-" Play)
        float at[3];
        if (std::sscanf(tp, "%f %f %f", &at[0], &at[1], &at[2]) == 3) play_game(at, g.lv.story_point());
        else play_game(nullptr);
    }
    if (const char *tsc = std::getenv("LS_TEST_SCULPT"); tsc && g.lv.is_open()) {  // (tests: "x z metres": one brush stroke, then saved)
        float x = 0, z = 0, m = 2;
        std::sscanf(tsc, "%f %f %f", &x, &z, &m);
        float before = terrain_edit().loaded() ? terrain_edit().height_at(x, z) : NAN;
        g.lv.sculpt_test(*g.game, x, z, m);
        logf("sculpt test: %.2f -> %.2f at %.1f %.1f (dirty %d)", before, terrain_edit().height_at(x, z), x, z, terrain_edit().dirty());
        if (std::getenv("LS_TEST_SCULPT_SAVE")) save_all();
    }
    if (const char *ts = std::getenv("LS_TEST_TABLESET"); ts && g.sel_has_schema) {  // (tests: "<doc path>=<value>" on the selected table)
        std::string a = ts;
        size_t eq = a.find('=');
        if (eq != std::string::npos) set_absent(a.substr(0, eq), a.substr(eq + 1));
        if (g_redecode) g.sel_value = fb::decode(g.sel_schema, g.sel_edit.data(), g.sel_edit.size()), g_redecode = false;
        for (const fb::Value &k : g.sel_value.kids) if (k.name == a.substr(0, eq)) logf("table test: %s now %s", k.name.c_str(), k.text.c_str());
    }
    if (const char *tr = std::getenv("LS_TEST_ROUTE"); tr && g.lv.is_open()) {  // (tests: "x y z x y z...": an NPC at the first, a walk route through the rest)
        std::vector<float> v;
        for (const char *p = tr; *p;) { char *e; float f = std::strtof(p, &e); if (e == p) break; v.push_back(f), p = e; }
        if (v.size() >= 6) {
            g.lv.show_navmesh(*g.game, true);
            g.lv.navmesh_now(*g.game);
            g.lv.add_npc(*g.game, v.data());
            int npc = g.lv.selected();
            g.lv.start_route(npc);
            for (size_t i = 3; i + 2 < v.size(); i += 3) {
                float p[3] = {v[i], v[i + 1] + 2.0f, v[i + 2]};  // (2 m up: snapping brings it down onto the navmesh)
                bool on = g.lv.route_add(p);
                logf("route test: point %.1f %.1f %.1f (onto the navmesh: %d)", p[0], p[1], p[2], on);
            }
            if (!std::getenv("LS_TEST_ROUTE_KEEP")) {
                size_t t0 = event_data().triggers().size();
                g.lv.route_done(*g.game);
                logf("  done: %s (%zu -> %zu triggers)", g.lv.add_status.c_str(), t0, event_data().triggers().size());
            }
        }
    }
    if (const char *ta = std::getenv("LS_TEST_ADD"); ta && g.lv.is_open()) {  // (tests: "x y z" - the Add menu's things there, then undone)
        float at[3] = {0, 0, 0};
        std::sscanf(ta, "%f %f %f", &at[0], &at[1], &at[2]);
        size_t n0 = g.lv.level()->objects.size(), t0 = event_data().triggers().size();
        g.lv.add_npc(*g.game, at);
        logf("add test: npc: %zu -> %zu objects, selected %d: %s", n0, g.lv.level()->objects.size(), g.lv.selected(), g.lv.add_status.c_str());
        int npc = g.lv.selected();
        if (npc >= 0) g.lv.add_talk(*g.game, npc);
        logf("  talk: %zu -> %zu triggers: %s", t0, event_data().triggers().size(), g.lv.add_status.c_str());
        float z[3] = {at[0] - 2, at[1], at[2] - 3};
        g.lv.add_zone(*g.game, z);
        logf("  zone: %zu triggers: %s", event_data().triggers().size(), g.lv.add_status.c_str());
        g.lv.add_spawner(*g.game, at);
        logf("  spawner: %zu objects: %s", g.lv.level()->objects.size(), g.lv.add_status.c_str());
        if (npc >= 0) {
            uint64_t other = 0;
            for (const LevelObject &o : g.lv.level()->objects) if (o.type == "npc" && o.chara && o.chara != g.lv.level()->objects[npc].chara) { other = o.chara; break; }
            g.lv.set_npc_character(*g.game, npc, other);
            logf("  character -> %016llx: now %016llx", (unsigned long long)other, (unsigned long long)g.lv.level()->objects[g.lv.selected() >= 0 ? g.lv.selected() : npc].chara);
            if (const char *nm = std::getenv("LS_TEST_NAME"); nm && g.lv.selected() >= 0) {  // (a namelist label: its name)
                g.lv.set_npc_name(*g.game, g.lv.selected(), fnv1a64(nm));
                logf("  name -> %s: %s (now %016llx)", nm, g.lv.status.c_str(), (unsigned long long)g.lv.level()->objects[g.lv.selected()].name_label);
            }
        }
        if (std::getenv("LS_TEST_ADD_SAVE")) save_all();
        if (!std::getenv("LS_TEST_ADD_KEEP"))
            for (int k = 0; k < 5; k++) {
                std::string what = undo_stack().undo();
                logf("  undo %s: %zu objects, %zu triggers", what.c_str(), g.lv.level()->objects.size(), event_data().triggers().size());
            }
    }
    if (const char *tm = std::getenv("LS_TEST_ADDMODEL"); tm && g.lv.is_open()) {  // (tests: "<model> x y z" - Add a model here, saved)
        char model[512] = "";
        float at[3] = {0, 0, 0};
        if (std::sscanf(tm, "%511s %f %f %f", model, &at[0], &at[1], &at[2]) == 4) {
            size_t before = g.lv.level()->objects.size();
            g.lv.add_model(*g.game, model, at);
            logf("add model test: %zu -> %zu objects (%s)", before, g.lv.level()->objects.size(), g.lv.status.c_str());
            save_all();
        }
    }
    if (std::getenv("LS_TEST_PASTE") && g.lv.is_open() && g.lv.selected() >= 0) {  // (tests: the selection copied, pasted 6 m along x twice)
        size_t before = g.lv.level()->objects.size();
        const float *w = g.lv.level()->objects[(size_t)g.lv.selected()].world;
        float p[3] = {w[12] + 6, w[13], w[14]};
        g.lv.copy_selected();
        g.lv.paste(*g.game, p);
        p[0] += 6;
        g.lv.paste(*g.game, p);
        const float *n = g.lv.level()->objects[(size_t)g.lv.selected()].world;
        logf("paste test: %zu -> %zu objects, the selection at %.2f %.2f %.2f (%s)", before, g.lv.level()->objects.size(), n[12], n[13], n[14], g.lv.status.c_str());
    }
    if (std::getenv("LS_TEST_RESTRUCT") && g.lv.is_open() && g.lv.selected() >= 0) {  // (tests: duplicate, add, delete, undone, redone)
        auto n = [] { return g.lv.level()->objects.size(); };
        logf("restructure test: %zu objects, selected %s", n(), g.lv.level()->objects[g.lv.selected()].model.c_str());
        g.lv.duplicate_selected(*g.game);
        logf("  duplicate: %zu objects, selected %d (%s)", n(), g.lv.selected(), g.lv.status.c_str());
        float at[3] = {2.0f, 0, 2.2f};
        g.lv.add_model(*g.game, "field/model/t1/t1_i/t1_i001/t1_i001_deurochairdefault.trmdl", at);
        logf("  add: %zu objects, selected %d (%s)", n(), g.lv.selected(), g.lv.status.c_str());
        g.lv.delete_selected(*g.game);
        logf("  delete it: %zu objects (%s)", n(), g.lv.status.c_str());
        for (int k = 0; k < 3; k++) {  // (undo, undo, redo)
            std::string what = k < 2 ? undo_stack().undo() : undo_stack().redo();
            logf("  %s %s: %zu objects", k < 2 ? "undo" : "redo", what.c_str(), n());
        }
        int dirty = 0;
        for (const LevelFile &f : g.lv.level()->files) dirty += f.dirty;
        logf("  %d file(s) to save", dirty);
    }
    if (std::getenv("LS_TEST_UNDO") && g.lv.is_open() && g.lv.selected() >= 0) {  // (tests: a move, undone and redone)
        Level *lv = g.lv.level();
        int o = g.lv.selected();
        Level::Placement p0 = lv->placement(o);
        float m[16];
        std::memcpy(m, lv->objects[o].world, 64);
        m[13] += 5;
        g.lv.note_change("move");
        lv->set_world(o, m);
        m[13] += 5;  // (the same drag going on: still one step)
        g.lv.note_change("move");
        lv->set_world(o, m);
        undo_stack().settle(true);
        Level::Placement p1 = lv->placement(o);
        auto same = [](const Level::Placement &a, const Level::Placement &b) {
            if (a.bytes.size() != b.bytes.size()) return false;
            for (size_t i = 0; i < a.bytes.size(); i++) if (a.bytes[i] != b.bytes[i]) return false;
            return true;
        };
        logf("undo test: moved %s, y %.2f", same(p0, p1) ? "NOT" : "ok", lv->objects[o].world[13]);
        do_undo();
        logf("undo test: undone %s, y %.2f", same(p0, lv->placement(o)) ? "ok (bytes as before)" : "WRONG", lv->objects[o].world[13]);
        do_redo();
        logf("undo test: redone %s, y %.2f", same(p1, lv->placement(o)) ? "ok (bytes as moved)" : "WRONG", lv->objects[o].world[13]);
        do_undo();
        logf("undo test: undone again %s; can redo %d, can undo %d", same(p0, lv->placement(o)) ? "ok" : "WRONG", undo_stack().can_redo(), undo_stack().can_undo());
    }
    for (int i = 1; i + 1 < argc; i++)  // --files-kind <0-5>: the Files panel's filter (1: Levels)
        if (!std::strcmp(argv[i], "--files-kind")) g.type_filter = std::atoi(argv[i + 1]), g.shown_dirty = true;
    for (int i = 1; i < argc; i++)  // --open-dialog: the Open scene / area dialog shown
        if (!std::strcmp(argv[i], "--open-dialog")) g.show_open_scene = true;
    for (int i = 1; i < argc; i++)  // --navmesh: the navmesh overlay on
        if (!std::strcmp(argv[i], "--navmesh") && g.game && g.lv.is_open()) g.lv.show_navmesh(*g.game, true);
    for (int i = 1; i + 1 < argc; i++)  // --focus <panel>: that panel to the front
        if (!std::strcmp(argv[i], "--focus")) g.focus_window = argv[i + 1], g.focus_frames = 12;
    for (int i = 1; i < argc; i++)  // --controls: the Controls panel open
        if (!std::strcmp(argv[i], "--controls")) g.show_controls = true;
    for (int i = 1; i < argc; i++)  // --materials: the Materials panel to the front
        if (!std::strcmp(argv[i], "--materials")) g.av.focus_materials = 10;
    for (int i = 1; i + 1 < argc; i++)  // --bone <name>: select a bone in the animation editor
        if (!std::strcmp(argv[i], "--bone") && !g.av.select_bone(argv[i + 1])) logf("%s: no such bone", argv[i + 1]);

    for (bool run = true; run;) {
        for (SDL_Event e; SDL_PollEvent(&e);) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(win))) run = false;
        }
        apply_pending_folder();
        if (g.fonts_dirty) {  // (the interface's size or theme changed)
            float sc = g.set.ui_scale * SDL_GetWindowDisplayScale(win);
            g.fonts = ui_fonts(sc);
            ui_theme(g.set.theme, sc);
            ImGui_ImplOpenGL3_DestroyFontsTexture();
            ImGui_ImplOpenGL3_CreateFontsTexture();
            g.fonts_dirty = false;
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
        ImGuiID dock = ImHashStr("LegendsStudioDock");
        if (first_layout) {  // (before the dockspace is submitted) Files left, Inspector right, Log along the bottom
            first_layout = false;
            ImGui::DockBuilderRemoveNode(dock);
            ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dock, ImGui::GetMainViewport()->WorkSize);
            ImGuiID bottom, rest, right, center;
            ImGuiID top = ImGui::DockBuilderSplitNode(dock, ImGuiDir_Up, 0.8f, nullptr, &bottom);
            ImGuiID left = ImGui::DockBuilderSplitNode(top, ImGuiDir_Left, 0.22f, nullptr, &rest);
            ImGuiID rcol = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.3f, nullptr, &center);
            ImGuiID rtop = ImGui::DockBuilderSplitNode(rcol, ImGuiDir_Up, 0.5f, nullptr, &right);
            ImGui::DockBuilderDockWindow("Files", left);
            ImGui::DockBuilderDockWindow("Home", center);
            ImGui::DockBuilderDockWindow("Level", center);
            ImGui::DockBuilderDockWindow("Events", center);
            ImGui::DockBuilderDockWindow("Quests", center);
            ImGui::DockBuilderDockWindow("Scripts", center);
            ImGui::DockBuilderDockWindow("Quest Builder", center);
            ImGui::DockBuilderDockWindow("Game UI", center);
            ImGui::DockBuilderDockWindow("Animation", center);
            ImGui::DockBuilderDockWindow("Bones", rtop);
            ImGui::DockBuilderDockWindow("Bone", right);
            ImGui::DockBuilderDockWindow("Materials", right);
            ImGui::DockBuilderDockWindow("Objects", rtop);
            ImGui::DockBuilderDockWindow("NPCs", rtop);
            ImGui::DockBuilderDockWindow("NPC", right);
            ImGui::DockBuilderDockWindow("Inspector", rtop);
            ImGui::DockBuilderDockWindow("Properties", right);
            ImGui::DockBuilderDockWindow("Log", bottom);
            ImGui::DockBuilderFinish(dock);
        }
        menu_bar(win);
        toolbar();
        status_bar();
        ImGui::DockSpaceOverViewport(dock, ImGui::GetMainViewport());
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) save_all();
        if (!ImGui::GetIO().WantTextInput) {  // (a text field has its own Ctrl+Z)
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_Repeat)) do_undo();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_Repeat) ||
                ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_Repeat))
                do_redo();
        }
        files_panel();
        inspector_panel();
        if (g.game && !g.busy) {
            g.lv.window(*g.game);
            g.lv.objects_window();
            g.lv.properties_window(*g.game);
            npc_window(*g.game, g.lv);
            {
                EventsAsk ea;
                events_window(*g.game, g.lv, ea);
                quests_window(*g.game, g.lv);
                scripts_window(*g.game, g.lv, lua_dir_of_mod());
                gameui_window(*g.game);
                static bool scripts_tested;
                if (!scripts_tested && std::getenv("LS_TEST_SCRIPTS")) scripts_tested = true, scripts_test(*g.game, g.lv, lua_dir_of_mod());
                quest_builder_window(*g.game, g.lv, lua_dir_of_mod(), [](const float *at) { play_game(at); });
                static bool quests_tested;
                if (!quests_tested && std::getenv("LS_TEST_QUESTS")) quests_tested = true, quest_builder_test(*g.game, g.lv, lua_dir_of_mod());
                outfits_window(*g.game, &g.show_outfits);
                rooms_window(*g.game, &g.show_rooms);
                if (!ea.open_area.empty()) {
                    if (!g.lv.is_open() || g.lv.level()->scene_path != ea.open_area) open_level(ea.open_area);
                    g.lv.show_events(true);
                    if (ea.look && g.lv.is_open()) g.lv.focus_on(ea.at, 30);
                    ImGui::SetWindowFocus("Level");
                }
                if (!ea.open_file.empty()) {  // (a cutscene: its sequence in the Inspector)
                    int fi = g.game->find(fnv1a64(ea.open_file));
                    if (fi < 0) logf("%s: not in the game", ea.open_file.c_str());
                    else {
                        g.game->names().add(ea.open_file), g.game->refresh_names();
                        std::snprintf(g.filter, sizeof g.filter, "%s", ea.open_file.c_str());
                        g.shown_dirty = true;
                        select_file(fi), ImGui::SetWindowFocus("Inspector");
                    }
                }
                if (g.lv.zone_clicked) g.lv.zone_clicked = false, ImGui::SetWindowFocus("Events");
                static int test_focus = std::getenv("LS_TEST_ZAVALUE") || std::getenv("LS_TEST_ZACODE") ? 5 : 0;  // (tests: the Events window shown)
                if (test_focus && !--test_focus) ImGui::SetWindowFocus("Events");
                static int shot_focus = std::getenv("LS_FOCUS") ? 30 : 0;  // (screenshots: LS_FOCUS=<window> - that tab in front)
                if (shot_focus && !--shot_focus) ImGui::SetWindowFocus(std::getenv("LS_FOCUS"));
                if (!ea.play.empty() && g.lv.is_open()) {
                    std::string err;
                    if (g.lv.play_event(*g.game, ea.play, err)) logf("Playing %s in the level", ea.play.c_str()), ImGui::SetWindowFocus("Level");
                    else logf("Can't play %s: %s", ea.play.c_str(), err.c_str());
                }
            }
            if (!g.lv.want_model.empty()) open_anim(g.lv.want_model), g.lv.want_model.clear();
            if (g.lv.ask != LevelView::Ask::None) {  // (the level view's right-click menu)
                const std::string p = g.lv.ask_path;
                switch (g.lv.ask) {
                case LevelView::Ask::Materials: open_anim(p), g.av.focus_materials = 10; break;
                case LevelView::Ask::PlayHere: play_game(g.lv.ask_point, g.lv.story_point()); break;
                case LevelView::Ask::LuaNpc: {  // (Z-A's Add > NPC: a new townsperson in the mod's Lua)
                    std::string err, dir = lua_dir_of_mod(), name = studio_npc_add(dir, g.lv.ask_point, 0, p, err);
                    if (name.empty()) logf("Add NPC: %s", err.c_str()), g.lv.status = "Add NPC: " + err;
                    else {
                        studio_npcs_mark(g.lv, dir);
                        g.lv.status = "New townsperson " + name + (p.empty() ? "" : " (looks like " + p + ")") + ": the Scripts panel names it, turns it, gives it a route";
                        logf("%s added to %s/studio_npcs.lua", name.c_str(), dir.c_str());
                    }
                    break;
                }
                case LevelView::Ask::ExportTexture: ask_texture_export(p); break;
                case LevelView::Ask::ReplaceTexture: ask_texture_replace(p); break;
                case LevelView::Ask::ExportModel: {
                    static const SDL_DialogFileFilter flt[] = {{"glTF binary", "glb"}, {"glTF", "gltf"}};
                    g.model_target = p;
                    SDL_ShowSaveFileDialog(export_cb, nullptr, g.win, flt, 2, nullptr);
                    break;
                }
                case LevelView::Ask::ImportModel: {
                    static const SDL_DialogFileFilter flt[] = {{"3D models", "glb;gltf;obj"}, {"All files", "*"}};
                    g.model_target = p;
                    SDL_ShowOpenFileDialog(import_cb, nullptr, g.win, flt, 2, nullptr, false);
                    break;
                }
                case LevelView::Ask::ShowFile: {
                    int fi = g.game->find(fnv1a64(p));
                    if (fi >= 0) {
                        std::snprintf(g.filter, sizeof g.filter, "%s", p.c_str());
                        g.type_filter = 0, g.shown_dirty = true;
                        select_file(fi);
                        ImGui::SetWindowFocus("Inspector");
                    }
                    break;
                }
                default: break;
                }
                g.lv.ask = LevelView::Ask::None;
            }
            if (g.av.is_open()) {
                g.av.windows(*g.game);
                g.av.textures_window();
                if (!g.av.want_export.empty()) ask_texture_export(g.av.want_export), g.av.want_export.clear();
                if (!g.av.want_replace.empty()) ask_texture_replace(g.av.want_replace), g.av.want_replace.clear();
            }
        }
        open_scene_window();
        home_window();
        if (g.lv.want_controls || g.av.want_controls || ImGui::IsKeyPressed(ImGuiKey_F1, false))
            g.show_controls = true, g.lv.want_controls = g.av.want_controls = false, ImGui::SetWindowFocus("Controls");
        controls_window();
        if (g.focus_frames > 0 && --g.focus_frames == 0) ImGui::SetWindowFocus(g.focus_window.c_str());
        log_panel();
        settings_window(win);
        if (setup_guide_window(g.set, win)) {  // (Finish: the settings written)
            scan_mods();
            logf("Setup done. Settings: %s", Settings::dir().c_str());
            if (!g.game && !g.busy) {
                if (g.set.last_game == "pla" && !g.set.romfs_pla.empty()) open_game(GameKind::Arceus);
                else if (!g.set.romfs_za.empty()) open_game(GameKind::ZA);
                else if (!g.set.romfs_pla.empty()) open_game(GameKind::Arceus);
                size_t named = 0;
                if (g.game) for (const FileRef &f : g.game->files()) named += !f.path.empty();
                if (g.game && g.game->kind() == GameKind::ZA && named < 1000 && !g.busy && !std::getenv("LS_TEST_SETUP_FINISH")) {
                    g.busy = true;  // (Z-A's files are known by hash only: their names are read out of the files once)
                    logf("Reading every file for the names they mention (Tools > Discover file names), once...");
                    std::thread(discover_all).detach();
                }
            }
        }
        new_mod_window();
        import_window();
        anim_import_window();
        undo_stack().settle(!ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right));
        ImGui::Render();
        if (const char *tp = std::getenv("LS_TEST_PAINT"); tp && g.lv.is_open()) {  // (tests: "frame x z layer radius": painted then, textures loaded)
            static int pf = 0;
            int at = 0, layer = 0;
            float x = 0, z = 0, r = 10;
            std::sscanf(tp, "%d %f %f %d %f", &at, &x, &z, &layer, &r);
            if (++pf == at) {
                if (x == 0 && z == 0) x = g.lv.camera_target()[0], z = g.lv.camera_target()[2];  // ("0 0": where the camera looks)
                g.lv.paint_test(*g.game, x, z, layer, r);
                logf("paint test: the layer at %.1f %.1f now %d (dirty %d)", x, z, terrain_edit().layer_at(x, z), terrain_edit().dirty());
            }
        }
        if (const char *shot = std::getenv("LS_SHOT")) {  // (tests: "<frame>:<file.png>" saves the window then quits)
            static int frame = 0;
            int at = std::atoi(shot);
            const char *file = std::strchr(shot, ':');
            if (++frame == at && file) {
                int sw, sh;
                SDL_GetWindowSizeInPixels(win, &sw, &sh);
                glViewport(0, 0, sw, sh);
                glClearColor(0.08f, 0.08f, 0.09f, 1);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                std::vector<uint8_t> px((size_t)sw * sh * 4), flip(px.size());
                glReadPixels(0, 0, sw, sh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                for (int y = 0; y < sh; y++) std::memcpy(&flip[(size_t)y * sw * 4], &px[(size_t)(sh - 1 - y) * sw * 4], (size_t)sw * 4);
                for (size_t i = 3; i < flip.size(); i += 4) flip[i] = 255;
                png_write(file + 1, flip.data(), (uint32_t)sw, (uint32_t)sh);
                logf("shot at frame %d: %.1f fps", frame, ImGui::GetIO().Framerate);
                run = false;
            }
        }
        int w, h;
        SDL_GetWindowSizeInPixels(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.08f, 0.08f, 0.09f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(win);
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
