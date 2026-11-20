#include "levelview.h"

#include "../formats/events.h"
#include "../formats/message.h"
#include "../formats/npc.h"
#include "../formats/quests.h"
#include "../formats/terrain.h"
#include "../formats/za_events.h"
#include "../formats/za_lua.h"

#include "evplay.h"

#include <algorithm>
#include "../formats/material.h"
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <map>

#include <SDL3/SDL.h>

#include "imgui.h"
#include "imgui_internal.h"
// (after imgui.h)
#include "ImGuizmo.h"
#include "gl.h"
#include "undo.h"
#include "../formats/navmesh.h"
#include "../formats/message.h"
#include "../formats/npc.h"
#include "../formats/pokemon.h"
#include "../formats/skeleton.h"

namespace ls {

LevelView::LevelView() = default;

LevelView::~LevelView() {
    for (GpuModel &m : gpu_) if (m.ok) ls_glDeleteBuffers(1, &m.vbo), ls_glDeleteBuffers(1, &m.ibo), ls_glDeleteVertexArrays(1, &m.vao);
}

void LevelView::ensure_gl() {
    shader_.ensure();
    if (!shader_.log.empty()) status = "shader: " + shader_.log, shader_.log.clear();
}

// Z-A: an area's NPC spawner scenes as layers (<area>_gimmick/<area>_placement_npc_spawner..._0.trscn beside its
// field_ scene), and every spawner's NPC drawn with its parts (a marker when its look has none)
// a Pokemon spawner object: its likeliest species' model (with its idle) as its part, what it spawns as its note
static void dress_spawner(Game &g, Level &lv, int obj, const PokemonSpawn &s) {
    LevelObject &o = lv.objects[obj];
    o.type = "pokemon";
    o.note = s.summary(g);
    if (!s.when_text.empty()) o.note += "  [" + s.when_text + "]";
    const Encounter *best = nullptr;
    for (const Encounter &e : s.encounters) if (!best || e.weight > best->weight) best = &e;
    NpcPart p;
    if (best && pokemon_data().part(g, best->species, best->form, p)) lv.add_part(obj, p.key());
    else lv.add_part(obj, lv.models[lv.marker_model()]);
}

void LevelView::add_npcs(Game &g, Level &lv) {
    std::string err;
    if (!npc_data().loaded()) npc_data().load(g, err);
    pokemon_data().load(g, err);
    if (g.kind() == GameKind::Arceus) {  // (the area's wild spawners: a Pokemon each, at the spawner)
        std::vector<PokemonSpawn> &spawns = pokemon_data().arceus_area(g, lv.scene_path);
        for (size_t si = 0; si < spawns.size(); si++) {
            const PokemonSpawn &s = spawns[si];
            LevelObject o;
            o.spawn = (int)si;
            o.name = "spawner " + pokemon_data().name(g, s.encounters[0].species);
            mat_identity(o.local);
            std::memcpy(o.local + 12, s.pos, 12);
            std::memcpy(o.world, o.local, 64);
            o.owner = (int)lv.objects.size();
            o.layer = 0;
            lv.objects.push_back(o);
            dress_spawner(g, lv, o.owner, s);
        }
    }
    if (g.kind() == GameKind::Arceus) {  // (each NPC variant: its character's parts in place of the marker)
        size_t n = lv.objects.size();
        for (size_t i = 0; i < n; i++) {
            if (lv.objects[i].type != "npc" || !lv.objects[i].chara) continue;
            std::vector<NpcPart> parts = npc_data().arceus_look(lv.objects[i].chara);
            if (parts.empty()) continue;
            lv.objects[i].model_id = -1;
            for (const NpcPart &p : parts) lv.add_part((int)i, p.key());
        }
        return;
    }
    if (g.kind() != GameKind::ZA) return;
    const std::string &sp = lv.scene_path;
    size_t a = sp.find("/area/"), e = a == std::string::npos ? a : sp.find('/', a + 6);
    if (e != std::string::npos && sp.find("/sub_scene/field_/") != std::string::npos) {
        std::string area = sp.substr(a + 6, e - a - 6);
        std::string pre = sp.substr(0, e) + "/sub_scene/" + area + "_gimmick/" + area + "_placement_npc_spawner";
        std::vector<std::string> scenes;
        for (const FileRef &f : g.files())
            if (f.path.rfind(pre, 0) == 0 && f.path.size() > 8 && f.path.compare(f.path.size() - 8, 8, "_0.trscn") == 0) scenes.push_back(f.path);
        std::sort(scenes.begin(), scenes.end());
        for (const std::string &p : scenes) {
            std::string tail = p.substr(pre.size());
            bool on = tail.find("chapter") == std::string::npos || tail.find("chapter_00") != std::string::npos;  // (the first chapter's, and the ones always there)
            if (!lv.add_scene(g, p, on, err)) lv.warnings.push_back(err);
        }
        // the area's Pokemon spawner scenes (its wild zones, its gimmicks)
        std::string sub = sp.substr(0, e) + "/sub_scene/";
        std::vector<std::string> ps;
        for (const FileRef &f : g.files())
            if (f.path.rfind(sub, 0) == 0 && f.path.find("_pokemon_spawner") != std::string::npos && f.path.size() > 8 &&
                f.path.compare(f.path.size() - 8, 8, "_0.trscn") == 0)
                ps.push_back(f.path);
        std::sort(ps.begin(), ps.end());
        ps.erase(std::unique(ps.begin(), ps.end()), ps.end());
        for (const std::string &p : ps)
            if (!lv.add_scene(g, p, true, err)) lv.warnings.push_back(err);
    }
    size_t n = lv.objects.size();
    for (size_t i = 0; i < n; i++) {
        LevelObject &o = lv.objects[i];
        if (o.owner != (int)i) continue;
        if (const PokemonSpawn *s = pokemon_data().by_object(o.name)) {
            dress_spawner(g, lv, (int)i, *s);
            continue;
        }
        NpcInfo *ni = npc_data().by_object(o.name);
        if (!ni) continue;
        lv.objects[i].type = "npc";
        lv.objects[i].note = ni->id;
        std::vector<NpcPart> parts = npc_data().look(g, ni->asset);
        if (parts.empty()) lv.add_part((int)i, lv.models[lv.marker_model()]);
        for (const NpcPart &p : parts) lv.add_part((int)i, p.key());
    }
}

void LevelView::refresh_spawners(Game &g) {
    if (!level_) return;
    Level &L = *level_;
    size_t n = L.objects.size();
    for (size_t i = 0; i < n; i++) {
        if (L.objects[i].type != "pokemon") continue;
        bool pla = g.kind() == GameKind::Arceus;
        const PokemonSpawn *s = pokemon_data().spawn_of(L.objects[i].name, pla ? L.scene_path : "", L.objects[i].spawn);
        if (!s) continue;
        L.clear_parts((int)i);
        dress_spawner(g, L, (int)i, *s);
    }
    sync_models();
    hidden_.resize(L.objects.size(), 0);
    shown_changed();
}

uint64_t LevelView::shown_key() const {
    if (!level_) return 0;
    uint64_t h = 0xcbf29ce484222645ull;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 0x100000001b3ull; h ^= h >> 29; };
    mix((uint64_t)(uintptr_t)level_.get()), mix((uint64_t)(uintptr_t)level_->objects.data()), mix(level_->objects.size());
    for (const LevelLayer &l : level_->layers) mix(l.visible);
    mix(story_on_), mix((uint64_t)story_.phase), mix((uint64_t)story_.dlc), mix(story_.day), mix(shown_rev_);
    uint32_t r;
    std::memcpy(&r, &npc_radius_, 4);
    mix(r);
    if (npc_radius_ > 0) {  // (the camera, by the metre: NPCs come and go with it)
        float eye[3] = {target_[0] + dist_ * std::cos(pitch_) * std::sin(yaw_), target_[1] + dist_ * std::sin(pitch_),
                        target_[2] + dist_ * std::cos(pitch_) * std::cos(yaw_)};
        for (float e : eye) mix((uint64_t)(int64_t)std::floor(e));
    }
    static uint64_t playing;
    if (play_) mix(++playing);
    return h;
}

void LevelView::story_values(Game &g, std::map<std::string, int> &flags, std::map<std::string, int> &works) {
    story_state(g);
    flags = story_flags_, works = story_works_;
    works["SYS_WORK_PHASE"] = story_.phase;
    works["SYS_WORK_DLC_PHASE"] = story_.dlc;
}

// the flags and works the story has set by story_.phase, for the ones its data times: Arceus the phases' flag_set /
// flag_reset; Z-A the event-end flags its phases wait on (set once passed) and the flags and works their commands
// set. The rest aren't in the maps (unknown: conditions on them count as met)
void LevelView::story_state(Game &g) {
    long long key = (long long)story_.phase * 1000003 + story_.dlc;
    if (story_state_of_ == key && story_.flags) return;
    story_state_of_ = key;
    story_flags_.clear(), story_works_.clear();
    std::string err;
    if (g.kind() == GameKind::ZA) {
        ZaEvents &ze = za_events();
        if (ze.load(g, err)) {
            // (the main story's phases up to story_.phase, then the DLC's up to story_.dlc - its own count)
            for (int dlc = 0; dlc < 2; dlc++) {
                std::vector<const ZaPhase *> ps;
                for (const ZaPhase &p : ze.phases()) if (p.dlc == (dlc == 1)) ps.push_back(&p);
                std::stable_sort(ps.begin(), ps.end(), [](const ZaPhase *a, const ZaPhase *b) { return a->number < b->number; });
                for (const ZaPhase *p : ps) {  // (every one the story knows of: off to begin with)
                    for (const ZaGroup &grp : p->groups) for (const ZaCond &c : grp) for (const std::string &x : c.params)
                        if (x.rfind("flag_", 0) == 0 && !story_flags_.count(x)) story_flags_[x] = 0;
                    for (const ZaCmd &c : p->cmds)
                        if (c.params.size() > 1 && (c.id == 8 || c.id == 9) && !(c.id == 8 ? story_flags_ : story_works_).count(c.params[0]))
                            (c.id == 8 ? story_flags_ : story_works_)[c.params[0]] = 0;
                }
                int upto = dlc ? story_.dlc : story_.phase;
                for (const ZaPhase *p : ps) {
                    if ((int)p->number >= upto) break;
                    for (const ZaGroup &grp : p->groups) for (const ZaCond &c : grp) for (const std::string &x : c.params) if (x.rfind("flag_", 0) == 0) story_flags_[x] = 1;
                    for (const ZaCmd &c : p->cmds) {
                        if (c.params.size() < 2) continue;
                        if (c.id == 8) story_flags_[c.params[0]] = c.params[1] == "TRUE" || c.params[1] == "true" || c.params[1] == "1";
                        if (c.id == 9) story_works_[c.params[0]] = std::atoi(c.params[1].c_str());
                    }
                }
            }
            story_works_["SYS_WORK_DLC_PHASE"] = story_.dlc;
            // the quests' progress works: the main ones - and any whose steps wait on flags the story sets (the DLC's)
            // - followed through their steps (a step is done once the event-end flags it waits for are set), the
            // others not taken yet (0): the story as a new player has it
            story_.flags = &story_flags_, story_.works = &story_works_;
            for (const ZaQuest &q : ze.quests()) {
                if (q.work.empty()) continue;
                int v = 0;
                bool timed = false;  // (a quest whose steps the story finishes - the main ones, the DLC's: followed too)
                for (const ZaQuestStage &st : q.stages)
                    for (const ZaGroup &grp : st.done) for (const ZaCond &c : grp) for (const std::string &x : c.params) timed |= story_flags_.count(x) > 0;
                if (q.id.rfind("main", 0) == 0 || timed) {
                    bool open = true;
                    for (const ZaGroup &grp : q.opens) {
                        bool any = grp.empty();
                        for (const ZaCond &c : grp) any |= cond_holds(NpcCond{c.name, (int)c.op, c.params}, story_);
                        open &= any;
                    }
                    if (open) {
                        v = 255;
                        for (const ZaQuestStage &st : q.stages) {
                            bool done = !st.done.empty();
                            for (const ZaGroup &grp : st.done) for (const ZaCond &c : grp) for (const std::string &x : c.params)
                                if (x.rfind("flag_", 0) == 0) { auto it = story_flags_.find(x); done &= it != story_flags_.end() && it->second; }
                            if (!done) { v = (int)st.progress; break; }
                        }
                    }
                }
                story_works_[q.work] = v;
            }
        }
    } else {
        EventData &ed = event_data();
        if (ed.load(g, err)) {
            for (auto &[f, v] : ed.story_flags(g, 1 << 30)) story_flags_[f] = 0;
            for (auto &[f, v] : ed.story_flags(g, story_.phase)) story_flags_[f] = v;
        }
    }
    story_.flags = &story_flags_, story_.works = &story_works_;
}

// (an Arceus NPC variant: whether it stands there at the story point - its story value by its comparison, or its flag)
static bool arceus_variant_in(const LevelObject &o, const StoryState &s) {
    const char *op = EventData::compare_op(o.cond_op);
    int v = s.phase, a = o.story_from, b = o.story_to;
    if (o.cond_name.empty() || o.cond_name == "WPHA_STORY") {
        if (!std::strcmp(op, "=")) return v == a;
        if (!std::strcmp(op, "!=")) return v != a;
        if (!std::strcmp(op, ">=")) return v >= a;
        if (!std::strcmp(op, "<=")) return v <= a;
        return v >= a && (b < 0 || v <= b);  // (between, or none given)
    }
    if (o.cond_name.rfind("sub_", 0) == 0) {  // (a request's progress: side requests not taken yet - 0)
        int w = 0;
        if (!std::strcmp(op, "=")) return w == a;
        if (!std::strcmp(op, "!=")) return w != a;
        if (!std::strcmp(op, ">=")) return w >= a;
        if (!std::strcmp(op, "<=")) return w <= a;
        if (!std::strcmp(op, "between")) return w >= a && (b < 0 || w <= b);
        return true;
    }
    if (!s.flags) return true;
    auto it = s.flags->find(o.cond_name);
    if (it == s.flags->end()) return true;  // (a flag the story doesn't time)
    bool want = !(o.cond_value == "FALSE" || o.cond_value == "false" || o.cond_value == "0");
    bool set = it->second != 0;
    return !std::strcmp(op, "!=") ? set != want : set == want;
}

void LevelView::update_hidden(Game &g) {
    Level &L = *level_;
    uint64_t key = shown_key();
    if (key == hidden_key_ && hidden_.size() == L.objects.size()) return;  // (nothing it depends on changed)
    hidden_key_ = key;
    hidden_.assign(L.objects.size(), 0);
    if (story_on_) story_state(g);
    float eye[3] = {target_[0] + dist_ * std::cos(pitch_) * std::sin(yaw_), target_[1] + dist_ * std::sin(pitch_),
                    target_[2] + dist_ * std::cos(pitch_) * std::cos(yaw_)};
    float r2 = npc_radius_ * npc_radius_;
    std::map<std::string, int> best;  // (Arceus: per NPC, the variant with the latest start the story has reached)
    for (size_t i = 0; i < L.objects.size(); i++) {
        const LevelObject &o = L.objects[i];
        if (o.type != "npc" && o.type != "pokemon") continue;
        bool hide = false;
        if (npc_radius_ > 0) {
            float d = 0;
            for (int c = 0; c < 3; c++) d += (o.world[12 + c] - eye[c]) * (o.world[12 + c] - eye[c]);
            hide = d > r2;
        }
        if (story_on_ && !hide) {
            if (g.kind() == GameKind::ZA) {
                const SpawnWhen *w = npc_data().when_of(o.name);
                if (o.type == "pokemon") w = pokemon_data().by_object(o.name) ? &pokemon_data().by_object(o.name)->when : nullptr;
                hide = w && !spawn_visible(*w, story_);
            } else if (o.story_from >= 0) {
                if (!arceus_variant_in(o, story_)) hide = true;
                else {
                    auto it = best.find(o.name);
                    if (it == best.end() || L.objects[it->second].story_from < o.story_from) {
                        if (it != best.end()) hidden_[it->second] = 1;
                        best[o.name] = (int)i;
                    } else hide = true;
                }
            }
        }
        hidden_[i] = hide;
    }
    if (std::getenv("LS_TEST_STORYCOUNT") && story_on_) {  // (tests: how many NPCs show at this story point)
        size_t n = 0, shown = 0;
        for (size_t i = 0; i < L.objects.size(); i++) if (L.objects[i].type == "npc") n++, shown += !hidden_[i];
        std::printf("story %d: %zu of %zu NPCs shown (%zu story flags, %zu works known)\n", story_.phase, shown, n, story_flags_.size(), story_works_.size());
    }
}

void LevelView::sync_models() {  // (models the level gained: an NPC's new look)
    if (level_ && gpu_.size() < level_->models.size()) gpu_.resize(level_->models.size());
}

void LevelView::ensure_target(int w, int h) {
    if (fbo_ && w == tw_ && h == th_) return;
    if (!fbo_) {
        ls_glGenFramebuffers(1, &fbo_);
        glGenTextures(1, &tex_);
        ls_glGenRenderbuffers(1, &depth_);
    }
    tw_ = w, th_ = h;
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    ls_glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    ls_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    ls_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_, 0);
    ls_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool LevelView::open(Game &g, const std::string &scene, std::string &err) {
    auto lv = std::make_unique<Level>();
    if (g.kind() == GameKind::Arceus ? !lv->load_area(g, scene, err) : !lv->load(g, scene, err)) return false;
    add_npcs(g, *lv);
    for (GpuModel &m : gpu_) if (m.ok) ls_glDeleteBuffers(1, &m.vbo), ls_glDeleteBuffers(1, &m.ibo), ls_glDeleteVertexArrays(1, &m.vao);
    gpu_.assign(lv->models.size(), GpuModel{});
    nav_files_.clear(), nav_file_ = 0, nav_mesh_ = 0, nav_loaded_ = -1, nav_tris_ = nav_lines_ = 0;  // (another level's)
    ev_built_ = false, ev_sel_.clear();
    play_.reset();  // (an event playing in the level before)
    if (nav_on_) nav_files_ = navmesh_files(g, lv->scene_path);
    undo_stack().drop(UndoOwner::Level);
    level_ = std::move(lv);
    picker_models_.clear();  // (Arceus: the area's own models)
    adopt();
    sel_ = -1;
    // the camera on the middle of what's placed
    float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (const LevelObject &o : level_->objects)
        for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], o.world[12 + c]), hi[c] = std::max(hi[c], o.world[12 + c]);
    for (int c = 0; c < 3; c++) target_[c] = (lo[c] + hi[c]) / 2;
    float ext = std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2], 10.0f});
    dist_ = ext * 1.2f;
    status = std::to_string(level_->objects.size()) + " objects, " + std::to_string(level_->models.size()) + " models";
    focus = true;
    return true;
}

// an NPC's part (an "npc:" model key): its model standing in the first frame of its idle (skinned here, once), and
// its colour layers' palette columns
// the vertices of m (bind pose: bp, bn) posed by skin matrices into its pos / nrm (and its bounds)
static void skin_into(const std::vector<float> &bp, const std::vector<float> &bn, const std::vector<uint8_t> &joints,
                      const std::vector<float> &weights, const std::vector<float> &skin, float *pos, float *nrm, size_t stride,
                      float lo[3], float hi[3]) {
    size_t nv = bp.size() / 3;
    for (int c = 0; c < 3; c++) lo[c] = INFINITY, hi[c] = -INFINITY;
    for (size_t i = 0; i < nv; i++) {
        const float *v = &bp[i * 3], *n = &bn[i * 3];
        float P[3] = {0, 0, 0}, N[3] = {0, 0, 0}, ws = 0;
        for (int k = 0; k < 4; k++) {
            float w = weights[i * 4 + k];
            int j = joints[i * 4 + k];
            if (w <= 0 || (size_t)j * 16 + 15 >= skin.size()) continue;
            const float *M = &skin[j * 16];
            for (int c = 0; c < 3; c++) {
                P[c] += w * (M[c] * v[0] + M[4 + c] * v[1] + M[8 + c] * v[2] + M[12 + c]);
                N[c] += w * (M[c] * n[0] + M[4 + c] * n[1] + M[8 + c] * n[2]);
            }
            ws += w;
        }
        float *op = pos + i * stride, *on = nrm + i * stride;
        if (ws > 0) for (int c = 0; c < 3; c++) op[c] = P[c] / ws, on[c] = N[c];
        else for (int c = 0; c < 3; c++) op[c] = v[c], on[c] = n[c];
        for (int c = 0; c < 3; c++) lo[c] = std::min(lo[c], op[c]), hi[c] = std::max(hi[c], op[c]);
    }
}

static bool load_npc_part(Game &g, const NpcPart &p, Model &m, std::string &err, std::shared_ptr<void> *posed_out) {
    if (!load_model(g, p.model, m, err)) return false;
    if (p.idle.empty() || m.joints.empty() || (m.skeleton.empty() && p.body.empty())) return true;
    auto read = [&](const std::string &path, Bytes &b) {
        int i = g.find(fnv1a64(path));
        std::string e;
        return i >= 0 && g.read(g.files()[i], b, e);
    };
    Bytes sb, ab;
    Skeleton sk;
    Animation an;
    std::string e;
    if (!p.body.empty()) {  // (a customisable part: the body's skeleton with the part's own bones hung on it)
        Skeleton own;
        Bytes ob;
        if (!read(p.body, sb) || !sk.parse(sb, e)) return true;
        if (!m.skeleton.empty() && read(m.skeleton, ob) && own.parse(ob, e)) sk.attach(own);
    } else if (!read(m.skeleton, sb) || !sk.parse(sb, e)) return true;
    if (!read(p.idle, ab) || !an.parse(ab, e)) return true;  // (as modelled)
    std::vector<float> world, skin;
    evaluate_pose(sk, &an, 0, world);
    skin_matrices(sk, world, skin);
    std::vector<float> bp = m.pos, bn = m.nrm;
    if (!bp.empty()) skin_into(bp, bn, m.joints, m.weights, skin, m.pos.data(), m.nrm.data(), 3, m.lo, m.hi);
    if (posed_out && an.frames > 1) {  // (kept: posed again each frame, LevelView::animate)
        auto *ps = new std::tuple<Skeleton, Animation, std::vector<float>, std::vector<float>>(std::move(sk), std::move(an), std::move(bp), std::move(bn));
        *posed_out = std::shared_ptr<void>(ps, [](void *q) { delete (std::tuple<Skeleton, Animation, std::vector<float>, std::vector<float>> *)q; });
    }
    return true;
}

// the chosen navmesh to the GPU: its faces as triangle fans (9 floats a vertex: position lifted a little off the
// ground, normal, colour by height), its edges as lines (outer edges dark red, the others faint)
bool LevelView::hidden(int obj) const {
    bool is;
    if (play_ && play_->hidden(obj, is)) return is;
    return obj >= 0 && obj < (int)hidden_.size() && hidden_[obj];
}

bool LevelView::play_event(Game &g, const std::string &script, std::string &err) {
    play_ = std::make_unique<EvPlayer>(*this, g);
    if (!play_->start(script, err)) { play_.reset(); return false; }
    sel_ = -1;
    return true;
}

bool LevelView::playing() const { return play_ != nullptr; }
void LevelView::stop_event() { play_.reset(); }

void LevelView::adopt() {
    shown_changed();
    has_npcs_ = false;
    for (const LevelObject &o : level_->objects) has_npcs_ |= o.type == "npc" || o.type == "pokemon";
    layer_chapter_.clear();  // (Z-A's NPC spawner layers: their chapter, -1 for the ones always loaded; -2 not one)
    for (const LevelLayer &L : level_->layers) {
        int c = -2;
        if (L.path.find("_placement_npc_spawner") != std::string::npos) {
            size_t k = L.path.find("chapter_");
            c = k == std::string::npos ? -1 : std::atoi(L.path.c_str() + k + 8);
        }
        layer_chapter_.push_back(c);
    }
    hidden_.assign(level_->objects.size(), 0);
}

void LevelView::reload(Game &g) {
    std::vector<std::string> old_models = level_->models;
    std::map<std::string, bool> shown_layers;  // (the layers shown, kept by path)
    for (const LevelLayer &L : level_->layers) shown_layers[L.path] = L.visible;
    std::string err;
    if (!level_->reload(g, err)) { status = "reload failed: " + err; return; }
    add_npcs(g, *level_);
    for (LevelLayer &L : level_->layers) {
        auto it = shown_layers.find(L.path);
        if (it != shown_layers.end()) L.visible = it->second;
    }
    std::map<std::string, size_t> was;  // (models already on the GPU stay there)
    for (size_t i = 0; i < old_models.size() && i < gpu_.size(); i++) was.emplace(old_models[i], i);
    std::vector<GpuModel> next(level_->models.size());
    std::vector<bool> taken(gpu_.size(), false);
    for (size_t i = 0; i < next.size(); i++) {
        auto it = was.find(level_->models[i]);
        if (it != was.end() && !taken[it->second]) next[i] = std::move(gpu_[it->second]), taken[it->second] = true;
    }
    for (size_t i = 0; i < gpu_.size(); i++)
        if (!taken[i] && gpu_[i].ok) ls_glDeleteBuffers(1, &gpu_[i].vbo), ls_glDeleteBuffers(1, &gpu_[i].ibo), ls_glDeleteVertexArrays(1, &gpu_[i].vao);
    gpu_ = std::move(next);
    adopt();
    sel_ = -1;
    status = std::to_string(level_->objects.size()) + " objects, " + std::to_string(level_->models.size()) + " models";
}

void LevelView::restructure(Game &g, const std::string &label, int file, const std::function<bool(Level &, std::string &, int &, std::vector<uint32_t> &)> &op) {
    Level *lv = level_.get();
    if (!lv || file < 0 || file >= (int)lv->files.size()) return;
    std::string path = lv->files[file].path, err;
    Bytes before = lv->files[file].data;
    int nf = -1;
    std::vector<uint32_t> ne;
    if (!op(*lv, err, nf, ne)) { status = err; return; }
    Bytes after = lv->files[file].data;
    reload(g);
    sel_ = lv->find_entry(nf, ne);
    Game *gp = &g;
    auto put = [this, lv, gp, path](const Bytes &data, int f, std::vector<uint32_t> e) {
        if (level_.get() != lv) return;
        for (LevelFile &x : lv->files) if (x.path == path) x.data = data, x.dirty = true;  // (dirty either way: the mod may hold the other)
        reload(*gp);
        sel_ = lv->find_entry(f, e);
    };
    undo_stack().settle(true);
    undo_stack().push(UndoStep{label, UndoOwner::Level, [put, before] { put(before, -1, {}); }, [put, after, nf, ne] { put(after, nf, ne); }});
    status = label + " (" + std::to_string(lv->objects.size()) + " objects)";
}

static std::string object_title(const LevelObject &o) {
    return o.name.empty() || o.name == "none" || o.name == "SceneObject" ? o.model.substr(o.model.rfind('/') + 1) : o.name;
}

void LevelView::duplicate_selected(Game &g) {
    if (!level_ || !level_->can_restructure(sel_)) { status = "this can't be copied (a part of a template, an instance, or not in a scene)"; return; }
    int k = sel_;
    float off[3] = {1, 0, 0};  // (beside it, a metre along x: then move it with the gizmo)
    restructure(g, "duplicate " + object_title(level_->objects[k]), level_->objects[k].scene_file,
                [k, off](Level &lv, std::string &err, int &nf, std::vector<uint32_t> &ne) { return lv.duplicate(k, off, err, &nf, &ne); });
}

static std::string plain_text(std::string t) {  // (a line without its [VAR ...] tags and line breaks)
    for (size_t a = t.find('['); a != std::string::npos; a = t.find('[', a)) {
        size_t b = t.find(']', a);
        if (b == std::string::npos) break;
        t.erase(a, b - a + 1);
    }
    for (char &c : t) if (c == '\n' || c == '\r') c = ' ';
    while (t.find("  ") != std::string::npos) t.erase(t.find("  "), 1);
    return t;
}

// the story's points to pick from: each phase the game goes through (Z-A's main story, Arceus's WPHA_STORY values), named
// by the event it waits for ("10350  until Ev_m01_0150"), with what it waits for and does as words to search
static const std::vector<LevelView::StoryPoint> &story_points(Game &g) {
    static std::vector<LevelView::StoryPoint> pts;
    static const Game *of = nullptr;
    if (of == &g && !pts.empty()) return pts;
    of = &g, pts.clear();
    std::string err;
    auto lower = [](std::string x) { for (char &c : x) c = (char)std::tolower((unsigned char)c); return x; };
    if (g.kind() == GameKind::ZA) {
        ZaEvents &ze = za_events();
        if (!ze.load(g, err)) return pts;
        // what the player is doing while the story waits for an event: the quest step its flag finishes
        std::map<std::string, std::string> step;  // ("flag_Ev_m01_0150" -> "Escape from the Battle Zone!: Head to the safe spot...")
        auto line = [&](const std::string &label) {
            for (const char *f : {"common/questlist_main", "common/questlist_sub", "common/questlist_mj", "sk/questlist_dlc"}) {
                std::string path = std::string("ik_message/dat/English/") + f + ".dat";
                if (MsgFile *mf = messages().get(g, path))
                    for (size_t i = 0; i < mf->lines.size(); i++) if (mf->lines[i].label == label) return plain_text(messages().text(path, i));
            }
            return std::string();
        };
        for (const ZaQuest &q : ze.quests())
            for (const ZaQuestStage &st : q.stages)
                for (const ZaGroup &grp : st.done)
                    for (const ZaCond &c : grp)
                        for (const std::string &x : c.params)
                            if (x.rfind("flag_Ev_", 0) == 0 && !step.count(x)) {
                                std::string t = line(q.title), pu = line(st.purpose);
                                if (!t.empty() || !pu.empty()) step[x] = t + (t.empty() || pu.empty() ? "" : ": ") + pu;
                            }
        int last = 0;  // (the main story's end: where the DLC's points stand)
        for (const ZaPhase &p : ze.phases()) if (!p.dlc) last = std::max(last, (int)p.number);
        for (const ZaPhase &p : ze.phases()) {
            std::string until, doing;
            for (const ZaGroup &grp : p.groups)
                for (const ZaCond &c : grp)
                    for (const std::string &x : c.params)
                        if (x.rfind("flag_Ev_", 0) == 0) {
                            until += (until.empty() ? "" : ", ") + x.substr(5);
                            if (doing.empty() && step.count(x)) doing = step[x];
                        }
            std::string does;
            for (const ZaCmd &c : p.cmds) does += (does.empty() ? "" : "; ") + ze.describe(c);
            LevelView::StoryPoint sp{p.dlc ? last : (int)p.number, (p.dlc ? "DLC " : "") + std::to_string(p.number) + (doing.empty() ? "" : "  " + doing) + (until.empty() ? "" : "  (until " + until + ")"), "", p.dlc ? (int)p.number : 0};
            sp.search = lower(sp.label + " " + ze.describe(p.groups) + " " + does + (p.dlc ? " dlc mega dimension" : ""));
            pts.push_back(std::move(sp));
        }
    } else {
        EventData &ed = event_data();
        if (!ed.load(g, err)) return pts;
        // Arceus moves a request on from triggers the story gates ("When you enter ... (WPHA_STORY 10000): ... advances
        // the request main1-1") and from a phase's actions as it moves on (they count from the next phase): followed
        // in story order, the objective open at each story value - of the main request moved on last
        std::map<int, std::string> at_story;
        QuestData &qd = quest_data();
        std::vector<int> values;
        for (const EvPhase &p : ed.phases(g)) values.push_back(p.phase);
        std::sort(values.begin(), values.end());
        if (qd.load(g, err)) {
            struct Move { int v, prio; std::string op; };  // (prio 0: a phase's actions - before the triggers at v)
            std::map<int, std::pair<int, std::string>> best;  // (story value -> the latest move's value, the objective)
            auto moves_in = [](const std::string &d, const std::string &name, int v, int prio, std::vector<Move> &out) {
                for (const char *op : {"starts the request ", "advances the request ", "sets the request's progress ", "completes the request "})
                    for (size_t at = d.find(op + name); at != std::string::npos; at = d.find(op + name, at + 1)) {
                        size_t e = at + std::strlen(op) + name.size();
                        if (e < d.size() && (std::isalnum((unsigned char)d[e]) || d[e] == '-')) continue;
                        out.push_back({v, prio, std::string(op) + d.substr(e, 6)});
                    }
            };
            std::vector<EvPhase> &phs = ed.phases(g);
            for (const Quest &q : qd.quests()) {
                if (!q.main() || q.stages.empty()) continue;
                std::vector<Move> moves;
                for (const EvTrigger *t : qd.triggers(g, q)) {
                    std::string d = ed.describe(*t);
                    size_t w = d.find("(WPHA_STORY ");
                    if (w != std::string::npos) moves_in(d, q.name, std::atoi(d.c_str() + w + 12), 1, moves);
                }
                for (size_t i = 0; i + 1 < phs.size(); i++) {
                    std::string d = ed.describe(phs[i]);
                    moves_in(d.substr(std::min(d.find(':'), d.size())), q.name, phs[i + 1].phase, 0, moves);
                }
                std::stable_sort(moves.begin(), moves.end(), [](const Move &x, const Move &y) { return x.v != y.v ? x.v < y.v : x.prio < y.prio; });
                int stage = -1, last = -1;
                size_t mi = 0;
                std::string title = plain_text(qd.text(g, q, q.title));
                auto apply = [&](const Move &m) {
                    const std::string &o = m.op;
                    if (o.rfind("starts", 0) == 0) stage = 0;
                    else if (o.rfind("advances", 0) == 0) stage = std::min(stage + 1, (int)q.stages.size() - 1);
                    else if (o.rfind("completes", 0) == 0) stage = (int)q.stages.size() - 1;
                    else {
                        int val = std::atoi(o.c_str() + std::strlen("sets the request's progress "));
                        for (size_t k = 0; k < q.stages.size(); k++) if ((int)q.stages[k].value == val) stage = (int)k;
                    }
                    last = m.v;
                };
                for (int V : values) {
                    while (mi < moves.size() && (moves[mi].v < V || (moves[mi].v == V && moves[mi].prio == 0))) apply(moves[mi++]);
                    if (stage < 0 || q.stages[(size_t)stage].value == 255) continue;
                    if (best.count(V) && best[V].first > last) continue;
                    std::string ob = plain_text(qd.text(g, q, q.stages[(size_t)stage].objective));
                    best[V] = {last, title + (ob.empty() ? "" : ": " + ob)};
                }
            }
            for (auto &[v, x] : best) at_story[v] = x.second;
        }
        for (const EvPhase &p : ed.phases(g)) {
            std::string d = ed.describe(p), until, doing;
            for (size_t at = d.find("FEVE_EV"); at != std::string::npos && at < d.find(':'); at = d.find("FEVE_EV", at + 7)) {
                size_t e = d.find("_END", at);
                if (e == std::string::npos) continue;
                until += (until.empty() ? "" : ", ") + lower("ev" + d.substr(at + 7, e - at - 7));
            }
            if (at_story.count(p.phase)) doing = at_story[p.phase];
            std::string extra;  // (what it starts: a request)
            size_t rq = d.find("starts the request ");
            if (rq != std::string::npos) extra = "  -  starts " + d.substr(rq + 19, d.find_first_of(" ;", rq + 19) - rq - 19);
            LevelView::StoryPoint sp{p.phase, std::to_string(p.phase) + (doing.empty() ? "" : "  " + doing) + (until.empty() ? "" : "  (until " + until + ")") + extra, ""};
            sp.search = lower(sp.label + " " + d);
            pts.push_back(std::move(sp));
        }
    }
    std::stable_sort(pts.begin(), pts.end(), [](const LevelView::StoryPoint &x, const LevelView::StoryPoint &y) { return x.value != y.value ? x.value < y.value : x.dlc < y.dlc; });
    if (std::getenv("LS_TEST_STORYPOINTS"))  // (tests: the list printed)
        for (size_t i = 0; i < pts.size(); i++) if (i < 12 || i % 40 == 0 || i + 4 > pts.size() || (pts[i].dlc && (i == 0 || !pts[i - 1].dlc))) std::printf("story point %zu/%zu: %s\n", i, pts.size(), pts[i].label.c_str());
    return pts;
}

// the story point: a list of the game's (searchable: an event, a flag, a request), arrows to step through it, the
// number itself to type
void LevelView::story_picker(Game &g) {
    auto flow = [](float w) {  // (as the toolbar's: on the line before when it fits)
        float right = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w;
        if (right <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
    };
    const std::vector<StoryPoint> &pts = story_points(g);
    // (points ordered by the main story, then - at its end - the DLC's own: (value, dlc))
    auto before = [](int v, int d, const StoryPoint &p) { return v != p.value ? v < p.value : d < p.dlc; };
    auto at = std::upper_bound(pts.begin(), pts.end(), 0, [&](int, const StoryPoint &p) { return before(story_.phase, story_.dlc, p); });
    const StoryPoint *cur = at == pts.begin() ? nullptr : &*(at - 1);  // (the point it's in: the last one at or below)
    auto go = [&](const StoryPoint &p) { story_.phase = p.value, story_.dlc = p.dlc; };
    flow(ImGui::GetFrameHeight() + 2);
    if (ImGui::ArrowButton("##sp", ImGuiDir_Left) && cur) {
        if (cur->value != story_.phase || cur->dlc != story_.dlc) go(*cur);
        else if (cur != &pts.front()) go(*(cur - 1));
    }
    ImGui::SetItemTooltip("The story point before");
    bool exact = cur && cur->value == story_.phase && cur->dlc == story_.dlc;
    std::string here = story_.dlc ? "DLC " + std::to_string(story_.dlc) : std::to_string(story_.phase);
    std::string shown = cur ? (exact ? cur->label : here + "  (in " + cur->label + ")") : "story " + here;
    flow(360);
    ImGui::SetNextItemWidth(360);
    ImGui::SetNextWindowSizeConstraints(ImVec2(520, 0), ImVec2(900, 520));
    if (const char *t = std::getenv("LS_TEST_STORYOPEN")) {  // (tests: the list shown, searched for t, from frame 120)
        static int f = 0;
        if (++f == 120) ImGui::OpenPopupEx(ImHashStr("##ComboPopup", 0, ImGui::GetID("##story")));
        (void)t;
    }
    if (ImGui::BeginCombo("##story", shown.c_str(), ImGuiComboFlags_HeightLargest)) {
        static char filter[96];
        if (const char *t = std::getenv("LS_TEST_STORYOPEN"); t && ImGui::IsWindowAppearing()) std::snprintf(filter, sizeof filter, "%s", t);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##spf", "search: an event (m01_0150, ev012810), a flag, a request...", filter, sizeof filter);
        std::string want = filter;
        for (char &c : want) c = (char)std::tolower((unsigned char)c);
        ImGui::BeginChild("##spl", ImVec2(0, 440));
        for (const StoryPoint &p : pts) {
            if (!want.empty() && p.search.find(want) == std::string::npos && std::to_string(p.value).find(want) == std::string::npos) continue;
            bool sel = cur == &p;
            if (ImGui::Selectable(p.label.c_str(), sel)) go(p), ImGui::CloseCurrentPopup();
            if (sel && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(0.4f);
        }
        if (pts.empty()) ImGui::TextDisabled("The story's phases couldn't be read.");
        ImGui::EndChild();
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip(g.kind() == GameKind::ZA ? "Z-A's story phase: the level as it is while the story waits for that event (pick one, or search)"
                                                   : "Arceus's story value (WPHA_STORY): the level as it is while the story waits for that event (pick one, or search)");
    flow(ImGui::GetFrameHeight() + 2);
    if (ImGui::ArrowButton("##sn", ImGuiDir_Right)) {
        auto nx = std::upper_bound(pts.begin(), pts.end(), 0, [&](int, const StoryPoint &p) { return before(story_.phase, story_.dlc, p); });
        if (nx != pts.end()) go(*nx);
    }
    ImGui::SetItemTooltip("The next story point");
    flow(90);
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt("##spn", story_.dlc ? &story_.dlc : &story_.phase, 0, 0);
    ImGui::SetItemTooltip(story_.dlc ? "The DLC's phase itself (SYS_WORK_DLC_PHASE; 0: back to the main story)" : "The number itself");
    story_.phase = std::max(0, story_.phase), story_.dlc = std::max(0, story_.dlc);
}

void LevelView::copy_selected() {
    if (!level_ || sel_ < 0 || !level_->can_restructure(sel_)) { status = "this can't be copied (a part of a template, an instance, or not in a scene)"; return; }
    const LevelObject &o = level_->objects[(size_t)sel_];
    clip_.ok = true, clip_.scene = o.scene_file, clip_.title = object_title(o);
    for (int c = 0; c < 3; c++) clip_.pos[c] = o.world[12 + c];
    status = "Copied " + clip_.title + " - Ctrl+V pastes it where the mouse points";
}

void LevelView::paste(Game &g, const float at[3]) {
    if (!level_ || !clip_.ok) { status = "nothing copied (Ctrl+C an object first)"; return; }
    int k = -1;  // (the copied object: the one with its scene, name and place - indices move as objects come and go)
    float best = 0.05f;
    for (size_t i = 0; i < level_->objects.size(); i++) {
        const LevelObject &o = level_->objects[i];
        if (o.scene_file != clip_.scene || object_title(o) != clip_.title) continue;
        float d = std::fabs(o.world[12] - clip_.pos[0]) + std::fabs(o.world[13] - clip_.pos[1]) + std::fabs(o.world[14] - clip_.pos[2]);
        if (d < best) best = d, k = (int)i;
    }
    if (k < 0 || !level_->can_restructure(k)) { status = "the copied " + clip_.title + " isn't in this level any more"; clip_.ok = false; return; }
    float off[3] = {at[0] - clip_.pos[0], at[1] - clip_.pos[1], at[2] - clip_.pos[2]};
    restructure(g, "paste " + clip_.title, level_->objects[(size_t)k].scene_file,
                [k, off](Level &lv, std::string &err, int &nf, std::vector<uint32_t> &ne) { return lv.duplicate(k, off, err, &nf, &ne); });
}

void LevelView::delete_selected(Game &g) {
    if (!level_ || !level_->can_restructure(sel_)) { status = "this can't be deleted (a part of a template, an instance, or not in a scene)"; return; }
    int k = sel_;
    restructure(g, "delete " + object_title(level_->objects[k]), level_->objects[k].scene_file,
                [k](Level &lv, std::string &err, int &, std::vector<uint32_t> &) { return lv.remove(k, err); });
}

void LevelView::add_model(Game &g, const std::string &model, const float pos[3]) {
    if (!level_) return;
    // the object copied: the selection when it is a plain object with a model, else the level's first one
    int like = level_->can_restructure(sel_) && level_->objects[sel_].type == "object" ? sel_ : -1;
    for (size_t i = 0; i < level_->objects.size() && like < 0; i++)
        if (level_->can_restructure((int)i) && level_->objects[i].type == "object" && level_->objects[i].layer == 0) like = (int)i;
    if (like < 0) { status = "this level has no object with a model to copy a new one from"; return; }
    Model md;  // (its bottom's middle at pos: the games' props are often modelled where they first stood)
    std::string err;
    if (!load_model(g, model, md, err)) { status = model + ": " + err; return; }
    float t[3] = {pos[0] - (md.lo[0] + md.hi[0]) / 2, pos[1] - md.lo[1], pos[2] - (md.lo[2] + md.hi[2]) / 2};
    if (g.kind() == GameKind::Arceus) t[0] = pos[0], t[1] = pos[1], t[2] = pos[2];  // (Arceus's props stand on their origin)
    std::string m = model;
    restructure(g, "add " + model.substr(model.rfind('/') + 1), level_->objects[like].scene_file,
                [like, m, t](Level &lv, std::string &err, int &nf, std::vector<uint32_t> &ne) { return lv.add_model(like, m, t, err, &nf, &ne); });
}

// ---- the Add menu

static int nearest_of(const Level &lv, const char *type, const float at[3]) {
    int best = -1;
    float bd = 1e30f;
    for (size_t i = 0; i < lv.objects.size(); i++) {
        const LevelObject &o = lv.objects[i];
        if (o.type != type || !lv.can_restructure((int)i)) continue;
        float dx = o.world[12] - at[0], dy = o.world[13] - at[1], dz = o.world[14] - at[2], d = dx * dx + dy * dy + dz * dz;
        if (d < bd) bd = d, best = (int)i;
    }
    return best;
}

void LevelView::add_menu_items(Game &g, const float at[3]) {
    if (!level_) { ImGui::TextDisabled("Open a level first."); return; }
    bool pla = g.kind() == GameKind::Arceus;
    ImGui::TextDisabled("at %.1f %.1f %.1f", at[0], at[1], at[2]);
    if (ImGui::MenuItem(pla ? "NPC (a villager, always standing here)" : "NPC (a new townsperson - Lua)")) add_npc(g, at);
    ImGui::SetItemTooltip(pla ? "A new NPC with a name of its own, here at every story stage. Change its look (Character) in the NPC panel,\n"
                                "move it with the gizmo, and give it something to say (Add > Talk event)."
                              : "A new townsperson here, looking like the nearest NPC: the game makes it when the player comes near\n"
                                "(Legends Lua - the mod's lua/studio_npcs.lua). Its name, look, facing and a walk route: the Scripts panel.");
    if (pla) {
        bool npc = sel_ >= 0 && level_->objects[sel_].type == "npc";
        std::string lbl = npc ? "Talk event for " + level_->objects[sel_].name : "Talk event (select an NPC)";
        if (ImGui::MenuItem(lbl.c_str(), nullptr, false, npc)) add_talk(g, sel_);
        ImGui::SetItemTooltip("Talking to the NPC has it say a new line (change it in the NPC panel's Talk events, or the Events panel)");
        std::string wl = npc ? "Walk route for " + level_->objects[sel_].name + "..." : "Walk route (select an NPC)";
        if (ImGui::MenuItem(wl.c_str(), nullptr, false, npc)) start_route(sel_);
        ImGui::SetItemTooltip("Click points in the level, then Done: talking to the NPC has it walk through them");
        if (ImGui::MenuItem("Trigger zone (shows a message)")) add_zone(g, at);
        ImGui::SetItemTooltip("A new zone here (3 m), and a trigger: walking in shows a new line. Edit both in the Events panel\n"
                              "(turn on the level view's Events to see it): run an event instead, change when...");
    }
    if (!pla) {  // (Z-A: a selected NPC spawner's walk route)
        bool npc = sel_ >= 0 && level_->objects[sel_].type == "npc";
        std::string wl = npc ? "Walk route for " + level_->objects[sel_].name + "..." : "Walk route (select an NPC)";
        if (ImGui::MenuItem(wl.c_str(), nullptr, false, npc)) start_route(sel_);
        ImGui::SetItemTooltip("Click points in the level, then Done: talking to the NPC has it walk through them");
    }
    if (ImGui::MenuItem("Pokemon spawner (a copy of the nearest)")) add_spawner(g, at);
    ImGui::SetItemTooltip("A copy of the nearest wild spawner, moved here: the same Pokemon (change them in its panel)");
    if (ImGui::MenuItem("Model...")) std::memcpy(menu_point_, at, 12), menu_point_ok_ = true, picker_open_ = true;
    ImGui::SetItemTooltip(pla ? "A prop or building (a copy of one this area places, with another model)" : "A model, placed as a scene object");
    if (pla) ImGui::TextDisabled("New events, phases: the Events panel (Duplicate, New event from this one)");
}

void LevelView::add_npc(Game &g, const float at[3]) {
    if (!level_) return;
    float p[3] = {at[0], at[1], at[2]};
    if (g.kind() == GameKind::Arceus) {
        int nf = -1;
        for (size_t i = 0; i < level_->files.size(); i++) if (level_->files[i].path.find("/npc/npc.bin") != std::string::npos) nf = (int)i;
        if (nf < 0) { status = add_status = "this area has no NPC file to add to"; return; }
        restructure(g, "add an NPC", nf, [p](Level &lv, std::string &err, int &f, std::vector<uint32_t> &e) { return lv.add_npc(p, 0, err, &f, &e); });
    } else {
        // (Z-A: a scene copy of a spawner never spawns under a new name - docs/za-events-research.md section 8; a new
        // townsperson is made by the game at run time instead, from the mod's Lua: main writes it - Ask::LuaNpc)
        // (its look: the nearest townsperson's - a station NPC of the city, npc_A<area>_...; a quest's or the story's
        // NPCs are made only at their point of the story, so the game may not have one to copy. None near: the game
        // takes the nearest townsperson it has)
        std::string model;
        float bd = 80.0f * 80.0f;
        for (const LevelObject &o : level_->objects) {
            if (o.type != "npc") continue;
            NpcInfo *n = npc_data().by_object(o.name);
            if (!n || n->id.size() < 6 || n->id.compare(0, 5, "npc_A") || !std::isdigit((unsigned char)n->id[5])) continue;
            float dx = o.world[12] - at[0], dz = o.world[14] - at[2], d = dx * dx + dz * dz;
            if (d < bd) bd = d, model = n->id;
        }
        ask = Ask::LuaNpc, ask_path = model;
        std::memcpy(ask_point, at, 12);
        return;
    }
    if (sel_ >= 0) add_status = "New NPC " + level_->objects[sel_].name + ": its look in the NPC panel (Character), what it says: Add > Talk event";
    status = add_status;
}

bool LevelView::set_npc_character(Game &g, int k, uint64_t chara) {
    if (!level_ || k < 0 || k >= (int)level_->objects.size() || level_->objects[k].type != "npc") return false;
    std::vector<uint32_t> entry = level_->objects[k].entry;
    int file = level_->objects[k].scene_file;
    restructure(g, "NPC look", file, [k, chara, entry, file](Level &lv, std::string &err, int &f, std::vector<uint32_t> &e) {
        f = file, e = entry;
        return lv.set_npc_chara(k, chara, err);
    });
    return true;
}

bool LevelView::set_npc_name(Game &g, int k, uint64_t name_label) {
    if (!level_ || k < 0 || k >= (int)level_->objects.size() || level_->objects[k].type != "npc") return false;
    std::vector<uint32_t> entry = level_->objects[k].entry;
    int file = level_->objects[k].scene_file;
    std::string npc = level_->objects[k].name, err;
    uint64_t chara = level_->objects[k].chara;
    restructure(g, "NPC name", file, [k, name_label, entry, file](Level &lv, std::string &err, int &f, std::vector<uint32_t> &e) {
        f = file, e = entry;
        return lv.set_npc_name(k, name_label, err);
    });
    if (sel_ < 0 || level_->objects[sel_].name_label != name_label) return false;  // (not set: restructure said why)
    // its lines: those its talk triggers say, and its walk events' (msg_<script>_..., in chap_01)
    std::vector<std::pair<std::string, size_t>> lines;
    EventData &ed = event_data();
    ed.load(g, err);
    auto add = [&](const std::string &dat, int i) {
        if (i >= 0 && std::find(lines.begin(), lines.end(), std::make_pair(dat, (size_t)i)) == lines.end()) lines.push_back({dat, (size_t)i});
    };
    for (const EvTrigger *t : ed.triggers_at(npc))
        for (const EvAction &a : t->actions) {
            if (a.args.size() >= 2 && a.args[0].rfind("msg_", 0) == 0)
                if (MsgFile *m = messages().get(g, "bin/message/English/" + a.args[1])) add("bin/message/English/" + a.args[1], m->find(a.args[0]));
            std::string sc = a.script(), dat = "bin/message/English/script/chap_01.dat";
            for (char &c : sc) c = (char)std::tolower((unsigned char)c);
            if (MsgFile *m = sc.empty() ? nullptr : messages().get(g, dat))
                for (size_t i = 0; i < m->lines.size(); i++) if (m->lines[i].label.rfind("msg_" + sc + "_", 0) == 0) add(dat, (int)i);
        }
    std::string tag = speaker_tag(g, npc_data().arceus_speaker(name_label, chara));
    std::vector<std::tuple<std::string, size_t, std::string, std::string>> changed;  // (file, line, before, after)
    for (auto &[dat, i] : lines) {
        std::string t = messages().text(dat, i), now = t;
        size_t p = now.rfind("[VAR 0114 ");
        if (p != std::string::npos && now.find(']', p) != std::string::npos) now.erase(p, now.find(']', p) - p + 1);
        else if (p == std::string::npos && now.find("[VAR BD06") == std::string::npos) continue;  // (not a spoken line)
        now.insert(p != std::string::npos ? p : now.size(), tag);
        if (now != t) messages().set(dat, i, now), changed.push_back({dat, i, t, now});
    }
    if (!changed.empty())
        undo_stack().push({"its lines' name box", UndoOwner::Messages,
                           [changed] { for (auto &[d, i, b, a] : changed) messages().set(d, i, b); },
                           [changed] { for (auto &[d, i, b, a] : changed) messages().set(d, i, a); }});
    status = "Name set" + (changed.empty() ? std::string() : ": " + std::to_string(changed.size()) + " of its lines' name boxes too");
    return true;
}

// ---- terrain sculpting (Arceus)
void LevelView::sculpt_ui(Game &g) {
    if (!level_ || g.kind() != GameKind::Arceus) return;
    if (ImGui::Checkbox("Sculpt", &sculpt_) && sculpt_) {
        std::string err;
        if (terrain_edit().area() != level_->scene_path && !terrain_edit().load(g, level_->scene_path, err)) sculpt_ = false, status = "Can't sculpt: " + err;
        else status = "Sculpt: hold the left button on the terrain (its heights, as drawn and as walked on, and its normal map)";
    }
    ImGui::SetItemTooltip("Raise, lower, smooth or flatten the terrain with the mouse, or paint what covers it (Ctrl+S saves it into the mod)");
    if (!sculpt_) return;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::Combo("##sm", &sculpt_mode_, "Raise\0Lower\0Smooth\0Flatten\0Paint\0");
    ImGui::SetItemTooltip("Paint: brush a ground layer (grass, sand, gravel, cliff...) over the terrain; Alt+click picks the one under the mouse");
    if (sculpt_mode_ == 4) {
        const std::vector<std::string> &ls = terrain_edit().layers();
        if (paint_layer_ >= (int)ls.size()) paint_layer_ = 0;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(170);
        if (ImGui::BeginCombo("##pl", ls.empty() ? "(no layers)" : ls[(size_t)paint_layer_].c_str())) {
            for (size_t i = 0; i < ls.size(); i++)
                if (ImGui::Selectable((ls[i] + (i == 0 ? "  (cliff: on slopes)" : "")).c_str(), (int)i == paint_layer_)) paint_layer_ = (int)i;
            ImGui::EndCombo();
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::SliderFloat("##sr", &sculpt_radius_, 1, 60, "radius %.0f m");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    if (sculpt_mode_ == 4) ImGui::SliderFloat("##sp", &sculpt_strength_, 0.2f, 20, "strength %.1f");
    else ImGui::SliderFloat("##ss", &sculpt_strength_, 0.2f, 20, sculpt_mode_ >= 2 ? "strength %.1f" : "%.1f m/s");
}

void LevelView::sculpt_at(Game &g, const float p[3], float dt) {
    TerrainEdit &te = terrain_edit();
    std::string err;
    if (te.area() != level_->scene_path && !te.load(g, level_->scene_path, err)) { status = err; sculpt_ = false; return; }
    if (!stroking_) {
        stroking_ = true;
        stroke_before_.clear();
        sculpt_level_ = te.height_at(p[0], p[2]);  // (flatten: to where the stroke began)
    }
    auto mode = (TerrainEdit::Mode)sculpt_mode_;
    float st = mode == TerrainEdit::Raise || mode == TerrainEdit::Lower ? sculpt_strength_ * dt : std::min(1.0f, sculpt_strength_ * dt);
    // (the chunks it will touch, as they were, kept once a stroke)
    for (size_t k = 0; k < te.chunks().size(); k++) {
        const TerrainChunk &c = te.chunks()[k];
        if (p[0] + sculpt_radius_ < c.ox || p[2] + sculpt_radius_ < c.oz || p[0] - sculpt_radius_ > c.ox + (c.nx - 1) * c.cx ||
            p[2] - sculpt_radius_ > c.oz + (c.nz - 1) * c.cz) continue;
        if (std::none_of(stroke_before_.begin(), stroke_before_.end(), [&](const ChunkState &s) { return s.chunk == (int)k; }))
            stroke_before_.push_back(ChunkState{(int)k, c.hf, c.lh, c.ln, c.sl[0], c.sl[1], c.sp[0], c.sp[1]});
    }
    if (sculpt_mode_ == 4) {  // (painting: strength a second, as weight)
        if (ImGui::GetIO().KeyAlt) {  // (Alt: the layer under the mouse picked)
            int l = te.layer_at(p[0], p[2]);
            if (l >= 0) paint_layer_ = l, status = "Paint layer: " + te.layers()[(size_t)l];
            return;
        }
        for (const TerrainEdit::Painted &pa : te.paint(p[0], p[2], sculpt_radius_, std::min(1.0f, sculpt_strength_ * dt * 0.25f), paint_layer_))
            paint_refresh(pa.chunk, pa.bx0, pa.by0, pa.bx1, pa.by1);
        return;
    }
    for (const TerrainEdit::Changed &ch : te.brush(p[0], p[2], sculpt_radius_, st, mode, sculpt_level_)) sculpt_refresh(ch.chunk, ch.x0, ch.z0, ch.x1, ch.z1);
}

void LevelView::paint_refresh(int chunk, uint32_t bx0, uint32_t by0, uint32_t bx1, uint32_t by1) {
    TerrainEdit &te = terrain_edit();
    if (chunk < 0 || chunk >= (int)te.chunks().size()) return;
    const TerrainChunk &c = te.chunks()[(size_t)chunk];
    if (!c.sw) return;
    uint32_t bw = bx1 - bx0 + 1, bh = by1 - by0 + 1, cols = c.sw / 4;
    std::vector<uint8_t> blocks((size_t)bw * bh * 16), px((size_t)bw * bh * 64);
    for (int L = 0; L < 2; L++) {
        for (uint32_t by = 0; by < bh; by++) {
            std::memcpy(&blocks[(size_t)by * bw * 16], &c.sl[L][((size_t)(by0 + by) * cols + bx0) * 16], (size_t)bw * 16);
            for (int r = 0; r < 4; r++)
                std::memcpy(&px[((size_t)(by * 4 + r) * bw * 4) * 4], &c.sp[L][((size_t)((by0 + by) * 4 + r) * c.sw + bx0 * 4) * 4], (size_t)bw * 16);
        }
        textures().update_bc7(c.base + "_splat_alpha.bntx#" + std::to_string(L), bx0, by0, bw, bh, blocks.data(), px.data());
    }
}

void LevelView::sculpt_refresh(int chunk, uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1) {
    TerrainEdit &te = terrain_edit();
    if (chunk < 0 || chunk >= (int)te.chunks().size() || !level_) return;
    const TerrainChunk &c = te.chunks()[(size_t)chunk];
    for (const LevelObject &o : level_->objects) {
        if (o.type != "terrain" || o.model != c.base + ".trhf" || o.model_id < 0 || o.model_id >= (int)gpu_.size()) continue;
        GpuModel &gm = gpu_[(size_t)o.model_id];
        if (!gm.ok || gm.pos.size() != (size_t)c.nx * c.nz * 3) continue;  // (a mesh of every sample: rows map one to one)
        ls_glBindBuffer(GL_ARRAY_BUFFER, gm.vbo);
        std::vector<float> row((size_t)(x1 - x0 + 1) * 8);
        for (uint32_t z = z0; z <= z1; z++) {
            for (uint32_t x = x0; x <= x1; x++) {
                float y = c.height(x, z), *v = &row[(size_t)(x - x0) * 8];
                float dx = (c.height(std::min(x + 1, c.nx - 1), z) - c.height(x ? x - 1 : 0, z)) / (2 * c.cx);
                float dz = (c.height(x, std::min(z + 1, c.nz - 1)) - c.height(x, z ? z - 1 : 0)) / (2 * c.cz);
                float l = std::sqrt(dx * dx + 1 + dz * dz);
                v[0] = x * c.cx, v[1] = y, v[2] = z * c.cz, v[3] = -dx / l, v[4] = 1 / l, v[5] = -dz / l;
                v[6] = (float)x / (float)(c.nx - 1), v[7] = (float)z / (float)(c.nz - 1);
                gm.pos[((size_t)z * c.nx + x) * 3 + 1] = y;  // (picking sees it too)
            }
            ls_glBufferSubData(GL_ARRAY_BUFFER, (long)(((size_t)z * c.nx + x0) * 32), (long)(row.size() * 4), row.data());
        }
    }
}

void LevelView::sculpt_end() {
    stroking_ = false;
    TerrainEdit &te = terrain_edit();
    std::vector<ChunkState> before = std::move(stroke_before_), after;
    for (const ChunkState &s : before) {
        const TerrainChunk &c = te.chunks()[(size_t)s.chunk];
        after.push_back(ChunkState{s.chunk, c.hf, c.lh, c.ln, c.sl[0], c.sl[1], c.sp[0], c.sp[1]});
    }
    if (before.empty()) return;
    bool painted = sculpt_mode_ == 4;
    auto put = [this, painted](const std::vector<ChunkState> &v) {
        TerrainEdit &t = terrain_edit();
        for (const ChunkState &s : v) {
            if (s.chunk >= (int)t.chunks().size()) continue;
            TerrainChunk &c = t.chunks()[(size_t)s.chunk];
            if (painted) {
                c.sl[0] = s.sl0, c.sl[1] = s.sl1, c.sp[0] = s.sp0, c.sp[1] = s.sp1, c.splat_dirty = true;
                if (c.sw) paint_refresh(s.chunk, 0, 0, c.sw / 4 - 1, c.sh / 4 - 1);
                continue;
            }
            c.hf = s.hf, c.lh = s.lh, c.ln = s.ln, c.dirty = true;
            sculpt_refresh(s.chunk, 0, 0, c.nx - 1, c.nz - 1);
        }
    };
    undo_stack().push({painted ? "paint the terrain" : "sculpt the terrain", UndoOwner::Level, [put, before] { put(before); }, [put, after] { put(after); }});
}

// (an addition to the event files: undone by putting their bytes back)
static void event_files_step(const std::string &label, const std::vector<std::pair<std::string, Bytes>> &before) {
    std::vector<std::pair<std::string, Bytes>> after;
    for (auto &[f, b] : before) if (const Bytes *now = event_data().file_bytes(f)) after.push_back({f, *now});
    auto put = [](const std::vector<std::pair<std::string, Bytes>> &v) {
        for (auto &[f, b] : v) event_data().restore_file(f, b);
        undo_stack().drop(UndoOwner::Events);
    };
    undo_stack().drop(UndoOwner::Events);
    undo_stack().push({label, UndoOwner::Table, [put, before] { put(before); }, [put, after] { put(after); }});
}

void LevelView::add_zone(Game &g, const float at[3]) {
    if (!level_) return;
    EventData &ed = event_data();
    std::string err, area = level_->scene_path, label;
    ed.load(g, err);
    ed.zones(g, area);
    std::vector<std::pair<std::string, Bytes>> before;
    std::string zp = "bin/field/param/placement/" + area + "/pos/pos.bin";
    for (const EvTrigger &t : ed.triggers()) if (std::none_of(before.begin(), before.end(), [&](auto &x) { return x.first == t.path; })) before.push_back({t.path, *ed.file_bytes(t.path)});
    if (const Bytes *b = ed.file_bytes(zp)) before.push_back({zp, *b});
    std::string zone = ed.add_zone(g, area, at, err);
    int k = zone.empty() ? -1 : ed.add_message_trigger(g, area, false, zone, "", "Here's a new zone. (Change this line in the Events panel.)", label, err);
    if (k < 0) { status = add_status = "Not added: " + err; return; }
    std::vector<std::pair<std::string, Bytes>> touched;  // (only the files changed)
    for (auto &x : before) if (*ed.file_bytes(x.first) != x.second) touched.push_back(x);
    event_files_step("add a zone", touched);
    show_events(true);
    select_zone(zone);
    zone_clicked = true;
    status = add_status = "New zone " + zone + ": walking in shows " + label + ". Its trigger is in the Events panel (the zone's events)";
}

void LevelView::add_talk(Game &g, int npc) {
    if (!level_ || npc < 0 || level_->objects[npc].type != "npc") return;
    EventData &ed = event_data();
    std::string err, area = level_->scene_path, label, name = level_->objects[npc].name;
    ed.load(g, err);
    std::vector<std::pair<std::string, Bytes>> before;
    for (const EvTrigger &t : ed.triggers()) if (std::none_of(before.begin(), before.end(), [&](auto &x) { return x.first == t.path; })) before.push_back({t.path, *ed.file_bytes(t.path)});
    const LevelObject &o = level_->objects[npc];
    int k = ed.add_message_trigger(g, area, true, name, name, "Hello! I'm new around here. (Change this line in the NPC panel.)", label, err,
                                   npc_data().arceus_speaker(o.name_label, o.chara));
    if (k < 0) { status = add_status = "Not added: " + err; return; }
    std::vector<std::pair<std::string, Bytes>> touched;
    for (auto &x : before) if (*ed.file_bytes(x.first) != x.second) touched.push_back(x);
    event_files_step("add a talk event", touched);
    status = add_status = "Talking to " + name + " says " + label + ": change it in the NPC panel";
}

void LevelView::add_spawner(Game &g, const float at[3]) {
    if (!level_) return;
    if (g.kind() != GameKind::Arceus) {
        int k = nearest_of(*level_, "pokemon", at);
        if (k < 0) { status = add_status = "this level has no Pokemon spawner to copy"; return; }
        float off[3] = {at[0] - level_->objects[k].world[12], at[1] - level_->objects[k].world[13], at[2] - level_->objects[k].world[14]};
        restructure(g, "add a spawner", level_->objects[k].scene_file,
                    [k, off](Level &lv, std::string &err, int &f, std::vector<uint32_t> &e) { return lv.duplicate(k, off, err, &f, &e); });
        status = add_status = "A copy of the nearest spawner, here";
        return;
    }
    PokemonData &pd = pokemon_data();
    std::string area = level_->scene_path, err;
    std::vector<PokemonSpawn> &sp = pd.arceus_area(g, area);
    int best = -1;
    float bd = 1e30f;
    for (size_t i = 0; i < sp.size(); i++) {
        float dx = sp[i].pos[0] - at[0], dz = sp[i].pos[2] - at[2], d = dx * dx + dz * dz;
        if (d < bd) bd = d, best = (int)i;
    }
    if (best < 0) { status = add_status = "this area has no Pokemon spawner to copy"; return; }
    Bytes before = *pd.arceus_spawner_file(area);
    std::string from = pd.name(g, sp[(size_t)best].encounters[0].species);
    int k = pd.add_arceus_spawner(g, area, std::atoi(sp[(size_t)best].id.c_str()), at, err);
    if (k < 0) { status = add_status = "Not added: " + err; return; }
    Bytes after = *pd.arceus_spawner_file(area);
    Game *gp = &g;
    auto put = [this, gp, area](const Bytes &b) { if (Bytes *f = pokemon_data().arceus_spawner_file(area)) *f = b, pokemon_data().arceus_reread(area); reload(*gp); };
    reload(g);
    undo_stack().push({"add a spawner", UndoOwner::Level, [put, before] { put(before); }, [put, after] { put(after); }});
    status = add_status = "A new spawner here: " + from + " (a copy of the nearest). What it spawns: its panel";
}

// ---- walk routes

bool LevelView::snap_to_nav(float p[3]) const {  // (onto the navmesh's triangle under it - the nearest in height)
    if (!nav_on_ || nav_cpu_.empty()) return false;
    float best = 1e30f, by = p[1];
    for (size_t i = 0; i + 9 <= nav_cpu_.size(); i += 9) {
        const float *a = &nav_cpu_[i], *b = a + 3, *c = a + 6;
        float d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
        if (std::fabs(d) < 1e-9f) continue;
        float u = ((b[2] - c[2]) * (p[0] - c[0]) + (c[0] - b[0]) * (p[2] - c[2])) / d;
        float v = ((c[2] - a[2]) * (p[0] - c[0]) + (a[0] - c[0]) * (p[2] - c[2])) / d;
        if (u < -1e-4f || v < -1e-4f || u + v > 1.0001f) continue;
        float y = u * a[1] + v * b[1] + (1 - u - v) * c[1];
        if (std::fabs(y - p[1]) < best) best = std::fabs(y - p[1]), by = y;
    }
    if (best > 5) return false;  // (none under it within 5 m: kept where it was clicked)
    p[1] = by;
    return true;
}

void LevelView::route_ui(Game &g, float at_x, float at_y, int w, int h) {
    const ImVec2 at(at_x, at_y);
    if (!level_ || route_npc_ >= (int)level_->objects.size()) { route_npc_ = -1; return; }
    const LevelObject &o = level_->objects[route_npc_];
    float view[16], proj[16];
    view_proj(w, h, view, proj);
    auto screen = [&](const float p[3], ImVec2 &out) {
        float v[4] = {p[0], p[1], p[2], 1}, e[4], c[4];
        for (int r = 0; r < 4; r++) e[r] = view[r] * v[0] + view[4 + r] * v[1] + view[8 + r] * v[2] + view[12 + r] * v[3];
        for (int r = 0; r < 4; r++) c[r] = proj[r] * e[0] + proj[4 + r] * e[1] + proj[8 + r] * e[2] + proj[12 + r] * e[3];
        if (c[3] <= 0.01f) return false;
        out = ImVec2(at.x + (c[0] / c[3] * 0.5f + 0.5f) * w, at.y + (0.5f - c[1] / c[3] * 0.5f) * h);
        return true;
    };
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float start[3] = {o.world[12], o.world[13], o.world[14]};
    ImVec2 prev, sp;
    bool have = screen(start, prev);
    if (have) dl->AddCircleFilled(prev, 6, IM_COL32(80, 200, 255, 255));
    for (size_t i = 0; i < route_pts_.size(); i++) {
        if (!screen(route_pts_[i].data(), sp)) { have = false; continue; }
        if (have) dl->AddLine(prev, sp, IM_COL32(255, 210, 80, 255), 3);
        dl->AddCircleFilled(sp, 6, IM_COL32(255, 210, 80, 255));
        dl->AddText(ImVec2(sp.x + 8, sp.y - 8), IM_COL32_WHITE, std::to_string(i + 1).c_str());
        prev = sp, have = true;
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x + 8, at.y + 8));
    ImGui::BeginChild("##route", ImVec2(0, 0), ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    ImGui::Text("Walk route for %s: %zu point(s)", o.name.c_str(), route_pts_.size());
    ImGui::TextDisabled(nav_on_ && !nav_cpu_.empty() ? "Click the ground: points snap onto the navmesh." : "Click the ground (turn on Navmesh to snap onto it).");
    route_lines_.resize(route_pts_.size());
    const bool za = g.kind() == GameKind::ZA;  // (Z-A: the NPC walks the route as a cutscene; no You follow)
    for (size_t i = 0; i < route_pts_.size() && route_follow_ && !za; i++) {  // (what it says setting off for each point)
        ImGui::PushID((int)i);
        char b[256];
        std::snprintf(b, sizeof b, "%s", route_lines_[i].c_str());
        ImGui::SetNextItemWidth(300);
        if (ImGui::InputTextWithHint("##l", ("point " + std::to_string(i + 1) + ": a line on the way (none)").c_str(), b, sizeof b)) route_lines_[i] = b;
        ImGui::PopID();
    }
    if (route_follow_ && !za) {
        const char *warns[] = {"none", "the intro's (Laventon's)", "your own"};
        ImGui::SetNextItemWidth(170);
        ImGui::Combo("come-back lines", &route_warn_, warns, 3);
        ImGui::SetItemTooltip("What it calls when you stray: nothing, the intro's lines, or your own (below)");
        if (route_warn_ == 2) ImGui::SetNextItemWidth(300), ImGui::InputText("##back", route_back_, sizeof route_back_);
        const char *styles[] = {"dark box", "speech bubble", "shout"};
        ImGui::SetNextItemWidth(130);
        ImGui::Combo("lines' look", &route_style_, styles, 3);
    }
    ImGui::Checkbox("Run", &route_run_);
    if (!za) ImGui::SameLine(), ImGui::Checkbox("You follow", &route_follow_);
    if (!za) ImGui::SetItemTooltip("On: a real-time event, as in the intro's walk to Jubilife - you keep control and follow, the NPC waits\n"
                          "for you and calls you back if you stray. Off: a cutscene (you wait while it walks)");
    ImGui::SameLine();
    ImGui::BeginDisabled(route_pts_.empty());
    if (ImGui::Button("Done")) finish_route(g);
    ImGui::SetItemTooltip("A new event walking it through the points (the game finds the way between them over the navmesh),\nrun when you talk to it");
    ImGui::SameLine();
    if (ImGui::Button("Undo point")) route_pts_.pop_back();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) route_npc_ = -1, route_pts_.clear();
    ImGui::EndChild();
}

void LevelView::finish_route(Game &g) {
    if (!level_ || route_npc_ < 0) return;
    if (g.kind() == GameKind::ZA) {  // (a talk trigger for the NPC and a new event walking it: formats/za_events za_walk_route)
        NpcInfo *ni = npc_data().by_object(level_->objects[route_npc_].name);
        if (!ni) { status = add_status = "Not made: this spawner's NPC wasn't found"; return; }
        ZaLua &z = za_lua();
        ZaEvents &ze = za_events();
        std::string err, name, body;
        if (!z.load(g, err) || !ze.load(g, err)) { status = add_status = "Not made: " + err; return; }
        for (int n = 1; name.empty() || z.event(name); n++) {
            char b[32];
            std::snprintf(b, sizeof b, "ev_walk_%04d", n);
            name = b;
        }
        if (!za_walk_route(g, ni->id, name, route_pts_, route_run_, body, err)) { status = add_status = "Not made: " + err; return; }
        status = add_status = "Talking to " + ni->id + " has them walk the route (" + name + ", saved with Save: its code in the Events panel)";
        route_npc_ = -1, route_pts_.clear(), route_lines_.clear();
        return;
    }
    EventData &ed = event_data();
    std::string err, npc = level_->objects[route_npc_].name, name;
    ed.load(g, err);
    for (int n = 1; name.empty() || std::any_of(ed.scripts().begin(), ed.scripts().end(), [&](const EvScript &s) { return s.name == name; }); n++) {
        char b[32];
        std::snprintf(b, sizeof b, "ev_walk_%04d", n);
        name = b;
    }
    const std::string file = EventData::own_trigger_path();
    std::vector<std::pair<std::string, Bytes>> before;
    if (const Bytes *b = ed.file_bytes(file)) before.push_back({file, *b});
    EvWalkOptions wo;
    wo.run = route_run_, wo.realtime = route_follow_, wo.warn = route_warn_, wo.style = route_style_;
    if (route_follow_) wo.lines = route_lines_;
    wo.warn_text[0] = route_back_;
    wo.speaker = npc_data().arceus_speaker(level_->objects[route_npc_].name_label, level_->objects[route_npc_].chara);
    if (!ed.new_walk_event(g, name, npc, route_pts_, wo, err)) { status = add_status = "Not made: " + err; return; }
    EvTriggerDef d;
    d.where_kind = 0xab00e1a6f5d27687ull, d.where = npc;  // (npc_talk)
    if (route_follow_)  // (call_real_time_event, then finish_real_time_event: as the intro's trigger does)
        d.actions.push_back({0x1608695374913ba9ull, {script_class(name), "TRUE"}}), d.actions.push_back({0x6c0a8d2940d8f34aull, {}});
    else d.actions.push_back({0x466c5dfffa6047deull, {script_class(name)}});  // (call_event)
    if (ed.add_own_trigger(g, d, err) < 0) { status = add_status = "Not made: " + err; return; }
    event_files_step("walk route for " + npc, before);
    status = add_status = "Talking to " + npc + (route_follow_ ? " has them lead you along the route (" : " has them walk the route (") + name +
                          ": its points in the Events panel's Edit values)";
    route_npc_ = -1, route_pts_.clear(), route_lines_.clear();
}

// "Add model": a searchable list of the game's models; the one picked goes where the menu was opened
void LevelView::model_picker(Game &g) {
    if (picker_open_) ImGui::OpenPopup("Add model"), picker_open_ = false;
    ImGui::SetNextWindowSize(ImVec2(620, 480), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Add model", nullptr)) return;
    if (picker_models_.empty()) {
        for (const FileRef &f : g.files()) {
            if (f.path.size() <= 6 || f.path.compare(f.path.size() - 6, 6, ".trmdl") != 0) continue;
            if (g.kind() == GameKind::Arceus) continue;  // (below: the models the area places)
            else if (f.path.find("pokemon") != std::string::npos || f.path.find("chara") != std::string::npos) continue;
            picker_models_.push_back(f.path);
        }
        if (g.kind() == GameKind::Arceus)  // (a new one is a copy of a placed one: see Level::add_model)
            for (size_t i = 0; i < level_->objects.size(); i++)
                if (level_->can_restructure((int)i) && !level_->objects[i].model.empty()) picker_models_.push_back(level_->objects[i].model);
    }
    if (ImGui::IsWindowAppearing()) {
        std::sort(picker_models_.begin(), picker_models_.end());
        picker_models_.erase(std::unique(picker_models_.begin(), picker_models_.end()), picker_models_.end());
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##mf", "search the game's models (bench, lamp, tree, t1_i001...)", picker_filter_, sizeof picker_filter_);
    if (g.kind() == GameKind::Arceus) ImGui::TextDisabled("Placed at %.1f %.1f %.1f: a copy of one this area already places (Arceus).", menu_point_[0], menu_point_[1], menu_point_[2]);
    else ImGui::TextDisabled("Placed at %.1f %.1f %.1f (where you right-clicked), with no collision: a model only.", menu_point_[0], menu_point_[1], menu_point_[2]);
    ImGui::BeginChild("##ml", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()));
    int shown = 0;
    for (const std::string &m : picker_models_) {
        if (picker_filter_[0] && m.find(picker_filter_) == std::string::npos) continue;
        if (++shown > 400) { ImGui::TextDisabled("(more: search to narrow them down)"); break; }
        if (ImGui::Selectable(m.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(0)) {
            add_model(g, m, menu_point_);
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("Double-click a model to add it.");
    ImGui::SameLine(ImGui::GetWindowWidth() - 80);
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void LevelView::load_navmesh(Game &g) {
    nav_loaded_ = nav_file_, nav_loaded_mesh_ = nav_mesh_;
    nav_tris_ = nav_lines_ = 0;
    if (nav_file_ < 0 || nav_file_ >= (int)nav_files_.size()) return;
    Bytes d;
    std::string err;
    std::vector<NavMesh> ms;
    int fi = g.find(fnv1a64(nav_files_[nav_file_]));
    if (fi < 0 || !g.read(g.files()[fi], d, err) || !parse_navmeshes(d, ms, err)) { nav_status_ = err; nav_meshes_ = 0; return; }
    nav_meshes_ = (int)ms.size();
    if (nav_mesh_ >= nav_meshes_) nav_mesh_ = nav_loaded_mesh_ = 0;
    std::vector<float> tv, lv;
    size_t faces = 0;
    nav_cpu_.clear();
    for (int mi = 0; mi < nav_meshes_; mi++) {
        if (nav_mesh_ >= 0 && mi != nav_mesh_) continue;  // (-1: all of them)
        const NavMesh &m = ms[mi];
        float span = std::max(m.hi[1] - m.lo[1], 1.0f);
        auto put = [&](std::vector<float> &v, uint32_t i, const float c[3]) {
            v.insert(v.end(), {m.pos[i * 3], m.pos[i * 3 + 1] + 0.06f, m.pos[i * 3 + 2], 0, 1, 0, c[0], c[1], c[2]});
        };
        for (size_t f = 0; f < m.faces(); f++) {
            uint32_t a = m.first[f], n = m.first[f + 1] - a;
            float y = 0;
            for (uint32_t k = 0; k < n; k++) y += m.pos[m.poly[a + k] * 3 + 1];
            float t = std::clamp((y / n - m.lo[1]) / span, 0.0f, 1.0f);  // (low: green, high: blue)
            const float c[3] = {0.15f + 0.2f * t, 0.85f - 0.35f * t, 0.35f + 0.6f * t};
            for (uint32_t k = 1; k + 1 < n; k++) {
                put(tv, m.poly[a], c), put(tv, m.poly[a + k], c), put(tv, m.poly[a + k + 1], c);
                for (uint32_t i : {m.poly[a], m.poly[a + k], m.poly[a + k + 1]}) nav_cpu_.insert(nav_cpu_.end(), {m.pos[i * 3], m.pos[i * 3 + 1], m.pos[i * 3 + 2]});
            }
            for (uint32_t k = 0; k < n; k++) {
                static const float edge_out[3] = {0.55f, 0.05f, 0.05f}, edge_in[3] = {0.1f, 0.25f, 0.15f};
                const float *ec = m.outer[a + k] ? edge_out : edge_in;
                put(lv, m.poly[a + k], ec), put(lv, m.poly[a + (k + 1) % n], ec);
            }
            faces++;
        }
    }
    auto upload = [](unsigned &vao, unsigned &vbo, const std::vector<float> &v) {
        if (!vao) ls_glGenVertexArrays(1, &vao), ls_glGenBuffers(1, &vbo);
        ls_glBindVertexArray(vao);
        ls_glBindBuffer(GL_ARRAY_BUFFER, vbo);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(v.size() * 4), v.data(), GL_STATIC_DRAW);
        const int loc[3] = {0, 1, 3};
        for (int a = 0; a < 3; a++) {
            ls_glEnableVertexAttribArray(loc[a]);
            ls_glVertexAttribPointer(loc[a], 3, GL_FLOAT, GL_FALSE, 36, (void *)(intptr_t)(a * 12));
        }
        ls_glBindVertexArray(0);
    };
    upload(nav_vao_, nav_vbo_, tv);
    upload(nav_lvao_, nav_lvbo_, lv);
    nav_tris_ = (int)(tv.size() / 9), nav_lines_ = (int)(lv.size() / 9);
    nav_status_ = std::to_string(faces) + " faces";
}

// ---- Arceus's events over the level: zones (pos.bin) as translucent boxes turned by their yaw, paths (path.bin) as
// lines; zones some story event starts from orange, the others blue, the selected one bright
void LevelView::build_events(Game &g) {
    ev_built_ = true;
    ev_story_ = story_on_ ? (story_.phase * 2 + story_.day) * 31 + story_.dlc : -1;
    const StoryState *at = story_point(g);  // (Story point on: only the zones there then, and what starts there then)
    ev_boxes_.clear(), ev_labels_.clear();
    std::vector<float> tv, lv;
    std::string err;
    auto put = [](std::vector<float> &v, const float p[3], const float c[3]) { v.insert(v.end(), {p[0], p[1], p[2], 0, 1, 0, c[0], c[1], c[2]}); };
    auto box = [&](const EvBox &b, const float col[3]) {
        float cs = std::cos(b.yaw), sn = std::sin(b.yaw), corner[8][3];
        for (int k = 0; k < 8; k++) {
            float x = (k & 1 ? 1 : -1) * b.half[0], y = (k & 2 ? 1 : -1) * b.half[1], zz = (k & 4 ? 1 : -1) * b.half[2];
            corner[k][0] = b.c[0] + x * cs + zz * sn, corner[k][1] = b.c[1] + y, corner[k][2] = b.c[2] - x * sn + zz * cs;
        }
        static const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto &f : faces) {
            put(tv, corner[f[0]], col), put(tv, corner[f[1]], col), put(tv, corner[f[2]], col);
            put(tv, corner[f[0]], col), put(tv, corner[f[2]], col), put(tv, corner[f[3]], col);
            for (int e = 0; e < 4; e++) put(lv, corner[f[e]], col), put(lv, corner[f[(e + 1) % 4]], col);
        }
    };
    if (g.kind() == GameKind::ZA) {  // (Z-A: its trigger zones - za_events - the ones of this map: Lumiose's field is "t1")
        ZaEvents &ze = za_events();
        ze.load(g, err);
        const std::string &sp = level_->scene_path;
        size_t a0 = sp.find("/area/"), e0 = a0 == std::string::npos ? a0 : sp.find('/', a0 + 6);
        std::string map = e0 == std::string::npos ? "" : sp.substr(a0 + 6, e0 - a0 - 6);
        for (const ZaZone &z : ze.zones(g)) {
            if (z.map != map) continue;
            bool story = false, live = false;
            std::string runs;
            std::vector<const ZaTrigger *> ts = ze.triggers_at(z.name);
            for (const ZaTrigger *t : ts) {
                int only = at ? za_trigger_rule(*t, *at) : -1;  // (at the story point: the rule it takes then)
                if (at && only < 0) continue;
                live = true;
                for (size_t ri = 0; ri < t->rules.size(); ri++) {
                    if (at && (int)ri != only) continue;
                    for (const ZaCmd &c : t->rules[ri].cmds)
                        if (c.id == 22 && !c.params.empty()) { story |= c.params[0].rfind("Ev_m", 0) == 0; if (runs.empty()) runs = c.params[0]; }
                }
            }
            if (at && !ts.empty() && !live) continue;  // (nothing starts here then)
            for (size_t k = 0; k < z.pos.size(); k++) {
                if (std::isnan(z.pos[k][0])) continue;
                if (at && k < z.when.size() && !cond_holds(NpcCond{z.when[k].name, (int)z.when[k].op, z.when[k].params}, *at)) continue;
                EvBox b{z.name, {z.pos[k][0], z.pos[k][1] + z.size / 2, z.pos[k][2]}, {z.size, z.size / 2, z.size}, z.rot[k][1], story};
                ev_boxes_.push_back(b);
                bool sel = z.name == ev_sel_;
                const float col[3] = {sel ? 1.0f : story ? 0.95f : 0.25f, sel ? 0.95f : story ? 0.55f : 0.55f, sel ? 0.3f : story ? 0.15f : 0.95f};
                box(b, col);
                ev_labels_.push_back(EvLabel{{b.c[0], b.c[1] + b.half[1] + 0.3f, b.c[2]}, z.name + (runs.empty() ? "" : "  -> " + runs)});
            }
        }
    } else {
    EventData &ed = event_data();
    ed.load(g, err);
    for (const EvZone &z : ed.zones(g, level_->scene_path)) {
        bool story = false;
        std::vector<const EvTrigger *> ts;  // (the triggers here - at the story point: the ones whose conditions hold then)
        for (const EvTrigger *t : ed.triggers_at(z.name))
            if (!at || std::all_of(t->conds.begin(), t->conds.end(), [&](const EvCond &c) { return ev_cond_holds(c, *at); })) ts.push_back(t);
        if (at && ts.empty() && !ed.triggers_at(z.name).empty()) continue;
        for (const EvTrigger *t : ts)
            for (const EvAction &a : t->actions) story |= a.script().rfind("Ev_main", 0) == 0;
        for (const EvZone::Variant &v : z.variants) {
            if (at && !ev_cond_holds(v.when, *at)) continue;
            EvBox b{z.name, {v.pos[0], v.pos[1] + z.size[1] / 2, v.pos[2]}, {z.size[0] / 2, z.size[1] / 2, z.size[2] / 2}, v.rot[1] * 0.0174533f, story};
            ev_boxes_.push_back(b);
            bool sel = z.name == ev_sel_;
            const float col[3] = {sel ? 1.0f : story ? 0.95f : 0.25f, sel ? 0.95f : story ? 0.55f : 0.55f, sel ? 0.3f : story ? 0.15f : 0.95f};
            float cs = std::cos(b.yaw), sn = std::sin(b.yaw), corner[8][3];
            for (int k = 0; k < 8; k++) {
                float x = (k & 1 ? 1 : -1) * b.half[0], y = (k & 2 ? 1 : -1) * b.half[1], zz = (k & 4 ? 1 : -1) * b.half[2];
                corner[k][0] = b.c[0] + x * cs + zz * sn, corner[k][1] = b.c[1] + y, corner[k][2] = b.c[2] - x * sn + zz * cs;
            }
            static const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
            for (const auto &f : faces) {
                put(tv, corner[f[0]], col), put(tv, corner[f[1]], col), put(tv, corner[f[2]], col);
                put(tv, corner[f[0]], col), put(tv, corner[f[2]], col), put(tv, corner[f[3]], col);
                for (int e = 0; e < 4; e++) put(lv, corner[f[e]], col), put(lv, corner[f[(e + 1) % 4]], col);
            }
            std::string label = z.name;
            for (const EvTrigger *t : ts) {
                for (const EvAction &a : t->actions)
                    if (!a.script().empty()) { label += "  -> " + a.script(); break; }
                if (label != z.name) break;
            }
            ev_labels_.push_back(EvLabel{{b.c[0], b.c[1] + b.half[1] + 0.3f, b.c[2]}, label});
        }
    }
    for (const EvPath &p : ed.paths(g, level_->scene_path)) {
        static const float pc[3] = {0.95f, 0.9f, 0.2f};
        for (size_t k = 0; k < p.points.size(); k++) {
            float a[3] = {p.points[k][0], p.points[k][1] + 0.15f, p.points[k][2]};
            if (k + 1 < p.points.size()) {
                float b[3] = {p.points[k + 1][0], p.points[k + 1][1] + 0.15f, p.points[k + 1][2]};
                put(lv, a, pc), put(lv, b, pc);
            }
            float u[3] = {a[0], a[1] + 1.0f, a[2]};  // (a post at each point)
            put(lv, a, pc), put(lv, u, pc);
        }
        if (!p.points.empty()) ev_labels_.push_back(EvLabel{{p.points[0][0], p.points[0][1] + 1.3f, p.points[0][2]}, p.name});
    }
    }
    auto upload = [](unsigned &vao, unsigned &vbo, const std::vector<float> &v) {
        if (!vao) ls_glGenVertexArrays(1, &vao), ls_glGenBuffers(1, &vbo);
        ls_glBindVertexArray(vao);
        ls_glBindBuffer(GL_ARRAY_BUFFER, vbo);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(v.size() * 4), v.data(), GL_STATIC_DRAW);
        const int loc[3] = {0, 1, 3};
        for (int a = 0; a < 3; a++) {
            ls_glEnableVertexAttribArray(loc[a]);
            ls_glVertexAttribPointer(loc[a], 3, GL_FLOAT, GL_FALSE, 36, (void *)(intptr_t)(a * 12));
        }
        ls_glBindVertexArray(0);
    };
    if (std::getenv("LS_TEST_STORYCOUNT")) {
        std::string dz;  // (the DLC's: shown by name)
        for (const EvBox &b : ev_boxes_) if (b.name.find("_d0") != std::string::npos || b.name.find("dlc") != std::string::npos) dz += " " + b.name;
        std::printf("events overlay: %zu zone boxes (story %s, DLC %d):%s\n", ev_boxes_.size(), at ? std::to_string(story_.phase).c_str() : "off", story_.dlc, dz.c_str());
    }
    upload(ev_vao_, ev_vbo_, tv);
    upload(ev_lvao_, ev_lvbo_, lv);
    ev_tris_ = (int)(tv.size() / 9), ev_lines_ = (int)(lv.size() / 9);
}

bool LevelView::zone_center(Game &g, const std::string &name, float out[3]) {
    if (!level_) return false;
    for (const EvZone &z : event_data().zones(g, level_->scene_path))
        if (z.name == name && !z.variants.empty()) {
            for (int c = 0; c < 3; c++) out[c] = z.variants[0].pos[c];
            out[1] += z.size[1] / 2;
            return true;
        }
    return false;
}

// the zone under the mouse (a ray against each box in its own frame), "" none
std::string LevelView::pick_zone(float mx, float my, int w, int h) {
    float view[16], proj[16], vp[16], inv[16];
    view_proj(w, h, view, proj);
    mat_mul(proj, view, vp);
    if (!mat_invert(vp, inv)) return "";
    float nx = mx / w * 2 - 1, ny = 1 - my / h * 2, p0[4], p1[4];
    for (int k = 0; k < 2; k++) {
        float z = k ? 1.0f : -1.0f, *p = k ? p1 : p0;
        for (int r = 0; r < 4; r++) p[r] = inv[r] * nx + inv[4 + r] * ny + inv[8 + r] * z + inv[12 + r];
        for (int r = 0; r < 3; r++) p[r] /= p[3];
    }
    float best = INFINITY;
    std::string hit;
    for (const EvBox &b : ev_boxes_) {
        float cs = std::cos(b.yaw), sn = std::sin(b.yaw), a[3], d[3];
        float r0[3] = {p0[0] - b.c[0], p0[1] - b.c[1], p0[2] - b.c[2]}, r1[3] = {p1[0] - b.c[0], p1[1] - b.c[1], p1[2] - b.c[2]};
        a[0] = r0[0] * cs - r0[2] * sn, a[1] = r0[1], a[2] = r0[0] * sn + r0[2] * cs;  // (into the box's frame: its yaw undone)
        float e[3] = {r1[0] * cs - r1[2] * sn, r1[1], r1[0] * sn + r1[2] * cs};
        for (int c = 0; c < 3; c++) d[c] = e[c] - a[c];
        float t0 = 0, t1 = 1;
        bool miss = false;
        for (int c = 0; c < 3 && !miss; c++) {
            if (std::fabs(d[c]) < 1e-9f) { if (std::fabs(a[c]) > b.half[c]) miss = true; continue; }
            float u = (-b.half[c] - a[c]) / d[c], v = (b.half[c] - a[c]) / d[c];
            if (u > v) std::swap(u, v);
            t0 = std::max(t0, u), t1 = std::min(t1, v);
            if (t0 > t1) miss = true;
        }
        if (!miss && t0 < best) best = t0, hit = b.name;
    }
    return hit;
}

// the posed models near the camera, at the animation's frame now: each its idle, looping (60 m; at most ~1.5 M
// vertices a frame, the nearest first - Lumiose's crowds stay smooth)
void LevelView::animate(float dt) {
    if (!animate_ || !level_) return;
    anim_time_ += dt;
    std::vector<std::pair<float, int>> due;
    for (size_t i = 0; i < gpu_.size(); i++) {
        GpuModel &gm = gpu_[i];
        if (!gm.ok || !gm.posed) continue;
        if (gm.posed->nearest < 60) due.emplace_back(gm.posed->nearest, (int)i);
        gm.posed->nearest = INFINITY;
    }
    std::sort(due.begin(), due.end());
    size_t budget = 1500000;
    std::vector<float> world, skin, v;
    for (auto &[d, i] : due) {
        GpuModel &gm = gpu_[i];
        Posed &p = *gm.posed;
        size_t nv = p.pos.size() / 3;
        if (nv > budget) break;
        budget -= nv;
        float fps = p.an.fps ? (float)p.an.fps : 30.0f, len = (float)(p.an.frames - 1);
        float f = std::fmod((float)(anim_time_ + p.phase) * fps, std::max(len, 1.0f));
        evaluate_pose(p.sk, &p.an, f, world);
        skin_matrices(p.sk, world, skin);
        v.assign(nv * 8, 0.0f);
        float lo[3], hi[3];
        skin_into(p.pos, p.nrm, p.joints, p.weights, skin, v.data(), v.data() + 3, 8, lo, hi);
        for (size_t k = 0; k < nv; k++) v[k * 8 + 6] = p.uv[k * 2], v[k * 8 + 7] = p.uv[k * 2 + 1];
        ls_glBindBuffer(GL_ARRAY_BUFFER, gm.vbo);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(v.size() * 4), v.data(), GL_DYNAMIC_DRAW);
        for (size_t k = 0; k < nv; k++) std::memcpy(&gm.pos[k * 3], &v[k * 8], 12);  // (picking follows the pose)
    }
    ls_glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void LevelView::upload_some(Game &g, int budget) {
    for (size_t i = 0; i < gpu_.size() && budget > 0; i++) {
        GpuModel &gm = gpu_[i];
        if (gm.tried) continue;
        gm.tried = true;
        budget--;
        Model m;
        std::string err;
        std::string mp = level_->models[i];
        NpcPart npc;
        bool is_npc = NpcPart::parse(mp, npc);
        std::shared_ptr<void> posed;
        if (is_npc) {
            if (!load_npc_part(g, npc, m, err, &posed)) { level_->warnings.push_back(err); continue; }
            mp = npc.model;
        } else if (!mp.empty() && mp[0] == '@') m = level_->inline_models[std::stoi(mp.substr(1))];
        else if (!load_model(g, mp, m, err)) { level_->warnings.push_back(err); continue; }
        std::map<std::string, Material> mats;
        if (is_npc && !npc.materials.empty()) {  // (Z-A: its variation's own material files)
            for (const std::string &f : npc.materials) {
                Bytes mb;
                std::vector<Material> ms;
                std::string e2;
                int mi = g.find(fnv1a64(f));
                if (mi >= 0 && g.read(g.files()[mi], mb, e2) && parse_materials(mb, f, ms, e2))
                    for (Material &x : ms) mats.emplace(x.name, std::move(x));
            }
        }
        if (mats.empty() && mp[0] != '@') load_materials(g, mp, mats, err);
        else if (!m.material_file.empty()) {  // (the terrain's own material file)
            int mi = g.find(fnv1a64(m.material_file));
            Bytes mb;
            std::vector<Material> ms;
            if (mi >= 0 && g.read(g.files()[mi], mb, err) && parse_materials(mb, m.material_file, ms, err))
                for (Material &x : ms) mats.emplace(x.name, std::move(x));
        }
        size_t nv = m.pos.size() / 3;
        std::vector<float> v(nv * 8, 0.0f);
        for (size_t k = 0; k < nv; k++) {
            std::memcpy(&v[k * 8], &m.pos[k * 3], 12);
            std::memcpy(&v[k * 8 + 3], &m.nrm[k * 3], 12);
            if (m.uv.size() == nv * 2) std::memcpy(&v[k * 8 + 6], &m.uv[k * 2], 8);
        }
        ls_glGenVertexArrays(1, &gm.vao);
        ls_glBindVertexArray(gm.vao);
        ls_glGenBuffers(1, &gm.vbo);
        ls_glBindBuffer(GL_ARRAY_BUFFER, gm.vbo);
        ls_glBufferData(GL_ARRAY_BUFFER, (long)(v.size() * 4), v.data(), GL_STATIC_DRAW);
        ls_glGenBuffers(1, &gm.ibo);
        ls_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gm.ibo);
        ls_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (long)(m.idx.size() * 4), m.idx.data(), GL_STATIC_DRAW);
        ls_glEnableVertexAttribArray(0);
        ls_glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void *)0);
        ls_glEnableVertexAttribArray(1);
        ls_glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void *)12);
        ls_glEnableVertexAttribArray(2);
        ls_glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void *)24);
        ls_glBindVertexArray(0);
        if (posed && m.uv.size() == nv * 2) {
            auto *t = (std::tuple<Skeleton, Animation, std::vector<float>, std::vector<float>> *)posed.get();
            auto ps = std::make_shared<Posed>();
            ps->sk = std::move(std::get<0>(*t)), ps->an = std::move(std::get<1>(*t));
            ps->pos = std::move(std::get<2>(*t)), ps->nrm = std::move(std::get<3>(*t));
            ps->uv = m.uv, ps->joints = m.joints, ps->weights = m.weights;
            ps->phase = (float)(fnv1a64(level_->models[i]) % 1000) / 1000.0f * 4.0f;
            gm.posed = ps;
        }
        gm.count = (int)m.idx.size();
        gm.pos = std::move(m.pos);
        gm.idx = std::move(m.idx);
        for (const MeshPart &p : m.parts) {  // each part's material (shadow casters, occluders and the like flagged)
            if (is_npc && npc.hide.count(p.shape)) continue;  // (a mesh its look leaves out: glasses off, another bag)
            auto it = mats.find(p.material);
            const Material *matp = it == mats.end() ? nullptr : &it->second;
            Material own;
            if (is_npc && matp && (!npc.ints.empty() || !npc.vecs.empty())) own = *matp, apply_look(npc, own), matp = &own;  // (Z-A: its options' values)
            DrawMaterial dm = draw_material(matp, p.material);
            if (is_npc) {  // (this character's colours)
                auto c = npc.colors.find(p.material);
                if (c != npc.colors.end() && !dm.color_table.empty())
                    for (int k = 0; k < 4; k++) dm.ct_index[k] = std::clamp(c->second[k], 1, dm.ct_div);
                auto L = npc.colors.find("#layers");  // (Arceus: colours in place of the layers' own)
                if (L != npc.colors.end()) {
                    auto lin = [](int rgb, int sh) { return std::pow(((rgb >> sh) & 255) / 255.0f, 2.2f); };
                    auto set = [&](int k, int rgb) {
                        if (rgb < 0) return;
                        dm.layers[k] = {lin(rgb, 16), lin(rgb, 8), lin(rgb, 0), 1};
                    };
                    bool skin = p.material.find("skin") != std::string::npos;
                    for (int k = 0; k < 3; k++) set(k, skin ? L->second[3] : L->second[k]);
                    if (skin && L->second[3] >= 0 && !dm.layered)
                        for (int q = 0; q < 3; q++) dm.base[q] *= lin(L->second[3], 16 - 8 * q);
                }
            }
            gm.parts.push_back(GpuPart{(int)p.first, (int)p.count, std::move(dm)});
        }
        if (gm.parts.empty()) gm.parts.push_back(GpuPart{0, gm.count, draw_material(nullptr, "")});
        std::memcpy(gm.lo, m.lo, 12);
        std::memcpy(gm.hi, m.hi, 12);
        gm.ok = true;
    }
}

static void look_at(const float eye[3], const float at[3], float m[16]) {
    float f[3] = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float &x : f) x /= fl;
    float up[3] = {0, 1, 0}, s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]};
    float sl = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (float &x : s) x /= sl;
    float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
    mat_identity(m);
    m[0] = s[0], m[4] = s[1], m[8] = s[2];
    m[1] = u[0], m[5] = u[1], m[9] = u[2];
    m[2] = -f[0], m[6] = -f[1], m[10] = -f[2];
    m[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    m[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
}

void LevelView::view_proj(int w, int h, float view[16], float proj[16]) {
    float eye[3] = {target_[0] + dist_ * std::cos(pitch_) * std::sin(yaw_), target_[1] + dist_ * std::sin(pitch_),
                    target_[2] + dist_ * std::cos(pitch_) * std::cos(yaw_)};
    look_at(eye, target_, view);
    float n = std::max(0.05f, dist_ * 0.002f), fr = std::max(5000.0f, dist_ * 20), a = (float)w / (float)std::max(h, 1);
    float t = 1.0f / std::tan(0.5f * 60.0f * 3.14159265f / 180.0f);
    std::memset(proj, 0, 64);
    proj[0] = t / a, proj[5] = t, proj[10] = (fr + n) / (n - fr), proj[11] = -1, proj[14] = 2 * fr * n / (n - fr);
}

[[maybe_unused]] static void color_of(int model, bool sel, float c[3]) {
    if (sel) { c[0] = 1.0f, c[1] = 0.62f, c[2] = 0.2f; return; }
    uint32_t h = (uint32_t)model * 2654435761u;
    c[0] = 0.45f + (h & 255) / 255.0f * 0.35f;
    c[1] = 0.45f + ((h >> 8) & 255) / 255.0f * 0.35f;
    c[2] = 0.5f + ((h >> 16) & 255) / 255.0f * 0.3f;
}

void LevelView::render(int w, int h) {
    ensure_target(w, h);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, w, h);
    glClearColor(0.16f, 0.18f, 0.22f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    shader_.sky();
    glEnable(GL_DEPTH_TEST);
    if (see_in_) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(getenv("LS_CW") ? GL_CW : GL_CCW);
    } else glDisable(GL_CULL_FACE);
    float view[16], proj[16], vp[16];
    view_proj(w, h, view, proj);
    mat_mul(proj, view, vp);
    float eye[3] = {target_[0] + dist_ * std::cos(pitch_) * std::sin(yaw_), target_[1] + dist_ * std::sin(pitch_),
                    target_[2] + dist_ * std::cos(pitch_) * std::cos(yaw_)};
    shader_.use(vp, nullptr);
    shader_.set_view(eye, fog_ ? 0.0009f : 0.0f);  // (a haze over the distance: ~half by 770 m)
    bool glow = false;  // (something has additive parts: their pass after the scene)
    // what's in view: each object's bounding sphere (its model's box) against the view's six planes
    float pl[6][4];
    for (int k = 0; k < 3; k++)
        for (int sgn = 0; sgn < 2; sgn++)
            for (int c = 0; c < 4; c++) pl[k * 2 + sgn][c] = vp[c * 4 + 3] + (sgn ? -vp[c * 4 + k] : vp[c * 4 + k]);
    for (auto &q : pl) {  // (unit normals: distances in metres)
        float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        if (n > 0) for (float &c : q) c /= n;
    }
    // each model's, packed for the loop over objects (a few thousand models, built each frame): drawable, its box's
    // centre and radius, whether it's posed or glows
    struct ModRec { float c[3], r2; bool ok, posed, glows; };
    std::vector<ModRec> mods(gpu_.size());
    for (size_t m = 0; m < gpu_.size(); m++) {
        GpuModel &gm = gpu_[m];
        ModRec &mr = mods[m];
        mr.ok = gm.ok, mr.posed = gm.posed != nullptr, mr.r2 = 0;
        if (!gm.ok) continue;
        for (int c = 0; c < 3; c++) mr.c[c] = (gm.lo[c] + gm.hi[c]) * 0.5f, mr.r2 += (gm.hi[c] - gm.lo[c]) * (gm.hi[c] - gm.lo[c]) * 0.25f;
        if (gm.glows < 0) {
            gm.glows = 0;
            for (const GpuPart &p : gm.parts) gm.glows |= p.mat.additive || p.mat.blend;
        }
        mr.glows = gm.glows;
    }
    auto in_view = [&](const float *m, const ModRec &mr) {
        float wc[3], sc = 0;
        for (int c = 0; c < 3; c++) wc[c] = m[c] * mr.c[0] + m[4 + c] * mr.c[1] + m[8 + c] * mr.c[2] + m[12 + c];
        for (int col = 0; col < 3; col++) sc = std::max(sc, m[col * 4] * m[col * 4] + m[col * 4 + 1] * m[col * 4 + 1] + m[col * 4 + 2] * m[col * 4 + 2]);
        float r = std::sqrt(mr.r2 * sc);
        for (auto &q : pl)
            if (q[0] * wc[0] + q[1] * wc[1] + q[2] * wc[2] + q[3] < -r) return false;
        return true;
    };
    // the visible copies, by model (the selected one's drawn on its own, tinted): one instanced draw per model part
    inst_start_.assign(gpu_.size() + 1, 0);
    inst_order_.clear();
    drawn_ = culled_ = 0;
    std::vector<int> sel_objs, glows;
    std::vector<float> seq;  // (the visible ones' world matrices in object order: read once, in order)
    {   // (the packed records: again when the level, its objects or their models changed)
        uint64_t key = ((uint64_t)(uintptr_t)level_->objects.data() * 31 + level_->objects.size()) * 31 + gpu_.size() + shown_rev_ * 0x9e3779b97f4a7c15ull;
        if (key != recs_key_ || recs_.size() != level_->objects.size()) {
            recs_key_ = key;
            recs_.resize(level_->objects.size());
            for (size_t i = 0; i < recs_.size(); i++) recs_[i] = {level_->objects[i].model_id, level_->objects[i].layer, level_->objects[i].owner};
        }
    }
    std::vector<char> lshown(level_->layers.size());  // (each layer's: once a frame, not per object)
    for (size_t l = 0; l < lshown.size(); l++) lshown[l] = shown((int)l);
    auto layer_shown = [&](int l) { return l < 0 || l >= (int)lshown.size() ? shown(l) : (bool)lshown[(size_t)l]; };
    for (size_t i = 0; i < recs_.size(); i++) {
        const DrawRec &d = recs_[i];
        if (d.model < 0 || d.model >= (int)mods.size() || !mods[(size_t)d.model].ok || !layer_shown(d.layer) || hidden(d.owner)) continue;
        const ModRec &mr = mods[(size_t)d.model];
        const float *w = level_->objects[i].world;
        if (mr.posed) {  // (its distance: whether it plays its idle next frame)
            float d2 = 0;
            for (int c = 0; c < 3; c++) d2 += (w[12 + c] - eye[c]) * (w[12 + c] - eye[c]);
            Posed &ps = *gpu_[(size_t)d.model].posed;
            ps.nearest = std::min(ps.nearest, std::sqrt(d2));
        }
        if (!in_view(w, mr)) { culled_++; continue; }
        drawn_++;
        if (mr.glows) glows.push_back((int)i);
        if (sel_ >= 0 && d.owner == sel_) sel_objs.push_back((int)i);
        else inst_order_.push_back((int)i), inst_start_[(size_t)d.model + 1]++, seq.insert(seq.end(), w, w + 16);
    }
    for (size_t m = 1; m < inst_start_.size(); m++) inst_start_[m] += inst_start_[m - 1];
    inst_.resize(inst_order_.size() * 16);
    {   // (by model: each matrix moved from its place in object order)
        std::vector<int> fill(inst_start_.begin(), inst_start_.end() - 1);
        for (size_t k = 0; k < inst_order_.size(); k++)
            std::memcpy(&inst_[(size_t)fill[(size_t)recs_[(size_t)inst_order_[k]].model]++ * 16], &seq[k * 16], 64);
    }
    if (!inst_vbo_) ls_glGenBuffers(1, &inst_vbo_);
    ls_glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
    ls_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(inst_.size() * 4), nullptr, GL_STREAM_DRAW);  // (orphaned: no wait on last frame's)
    ls_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(inst_.size() * 4), inst_.data(), GL_STREAM_DRAW);
    shader_.use_instanced(vp);
    for (size_t mi = 0; mi + 1 < inst_start_.size(); mi++) {
        int n = inst_start_[mi + 1] - inst_start_[mi];
        if (n <= 0) continue;
        const GpuModel &gm = gpu_[mi];
        ls_glBindVertexArray(gm.vao);
        ls_glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
        for (int c = 0; c < 4; c++) {
            ls_glEnableVertexAttribArray(4 + c);
            ls_glVertexAttribPointer(4 + c, 4, GL_FLOAT, GL_FALSE, 64, (void *)((size_t)inst_start_[mi] * 64 + c * 16));
            ls_glVertexAttribDivisor(4 + c, 1);
        }
        for (const GpuPart &p : gm.parts) {
            if (p.mat.helper && !helpers_) continue;
            if (p.mat.additive || p.mat.blend) { glow = true; continue; }  // (after the scene)
            if (p.mat.helper) {
                const float c[3] = {0.35f, 0.5f, 0.9f};
                shader_.set_flat(c);
            } else shader_.set_material(p.mat, textured_, nullptr);
            ls_glDrawElementsInstanced(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, (void *)((size_t)p.first * 4), n);
        }
        for (int c = 0; c < 4; c++) ls_glDisableVertexAttribArray(4 + c);  // (the VAO's other draws: one matrix uniform)
    }
    for (int i : sel_objs) {  // (the selection, tinted)
        const LevelObject &o = level_->objects[(size_t)i];
        const GpuModel &gm = gpu_[o.model_id];
        float mvp[16];
        mat_mul(vp, o.world, mvp);
        shader_.use(mvp, o.world);
        ls_glBindVertexArray(gm.vao);
        static const float sel_tint[4] = {1.0f, 0.55f, 0.15f, 0.45f};
        for (const GpuPart &p : gm.parts) {
            if (p.mat.helper && !helpers_) continue;
            if (p.mat.additive || p.mat.blend) { glow = true; continue; }
            if (p.mat.helper) {
                const float c[3] = {0.35f, 0.5f, 0.9f};
                shader_.set_flat(c);
            } else shader_.set_material(p.mat, textured_, sel_tint);
            glDrawElements(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, (void *)((size_t)p.first * 4));
        }
    }
    if (glow) {  // the additive parts (fire, glows) and see-through ones: over what's drawn, depth tested, not written
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        for (int i : glows) {  // (the main pass's: shown, in view, with additive parts)
            const LevelObject &o = level_->objects[(size_t)i];
            const GpuModel &gm = gpu_[o.model_id];
            float mvp[16];
            mat_mul(vp, o.world, mvp);
            shader_.use(mvp, o.world);
            ls_glBindVertexArray(gm.vao);
            for (const GpuPart &p : gm.parts) {
                if (!p.mat.additive && !p.mat.blend) continue;
                if (p.mat.blend) glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);  // (see-through: glasses' lenses)
                else glBlendFunc(GL_ONE, GL_ONE);
                shader_.set_material(p.mat, textured_, nullptr);
                glDrawElements(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, (void *)((size_t)p.first * 4));
            }
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    if (ev_on_ && (ev_tris_ || ev_lines_)) {  // (the events: translucent boxes, their edges and the paths on top)
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        shader_.use(vp, nullptr);
        shader_.set_vertex_colors_alpha(0.18f);
        ls_glBindVertexArray(ev_vao_);
        glDrawArrays(GL_TRIANGLES, 0, ev_tris_);
        shader_.set_vertex_colors_alpha(0.95f);
        ls_glBindVertexArray(ev_lvao_);
        glDrawArrays(GL_LINES, 0, ev_lines_);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    if (nav_on_ && nav_tris_) {  // (over the scene: translucent, its edges on top)
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-2, -2);
        shader_.use(vp, nullptr);
        shader_.set_vertex_colors_alpha(0.42f);
        ls_glBindVertexArray(nav_vao_);
        glDrawArrays(GL_TRIANGLES, 0, nav_tris_);
        glDisable(GL_POLYGON_OFFSET_FILL);
        shader_.set_vertex_colors_alpha(0.9f);
        ls_glBindVertexArray(nav_lvao_);
        glDrawArrays(GL_LINES, 0, nav_lines_);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    ls_glBindVertexArray(0);
    ls_glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    ls_glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// the object under the mouse: the segment from the near to the far plane, in each object's own space, against its
// box (to skip it quickly) and then its triangles; the nearest hit wins (its owner is what gets selected)
bool LevelView::hit_model(const GpuModel &gm, const float a[3], const float b[3], float &best) const {
    float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    bool hit = false;
    for (const GpuPart &p : gm.parts) {
        if (p.mat.helper && !helpers_) continue;  // (what isn't drawn can't be clicked)
        for (int k = p.first; k + 2 < p.first + p.count && (size_t)k + 2 < gm.idx.size(); k += 3) {
            const float *v0 = &gm.pos[gm.idx[k] * 3], *v1 = &gm.pos[gm.idx[k + 1] * 3], *v2 = &gm.pos[gm.idx[k + 2] * 3];
            float e1[3] = {v1[0] - v0[0], v1[1] - v0[1], v1[2] - v0[2]}, e2[3] = {v2[0] - v0[0], v2[1] - v0[1], v2[2] - v0[2]};
            float pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
            float det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
            if (std::fabs(det) < 1e-12f) continue;
            float inv = 1 / det, tv[3] = {a[0] - v0[0], a[1] - v0[1], a[2] - v0[2]};
            float u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv;
            if (u < 0 || u > 1) continue;
            float q[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
            float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
            if (v < 0 || u + v > 1) continue;
            float t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
            if (t >= 0 && t < best) best = t, hit = true;
        }
    }
    return hit;
}

int LevelView::pick(float mx, float my, int w, int h, float *point) {
    float view[16], proj[16], vp[16], inv[16];
    view_proj(w, h, view, proj);
    mat_mul(proj, view, vp);
    if (!mat_invert(vp, inv)) return -1;
    float nx = mx / w * 2 - 1, ny = 1 - my / h * 2, p0[4], p1[4];
    for (int k = 0; k < 2; k++) {
        float z = k ? 1.0f : -1.0f, *p = k ? p1 : p0;
        for (int r = 0; r < 4; r++) p[r] = inv[r] * nx + inv[4 + r] * ny + inv[8 + r] * z + inv[12 + r];
        for (int r = 0; r < 3; r++) p[r] /= p[3];
    }
    float best = INFINITY;
    int hit = -1;
    for (size_t i = 0; i < level_->objects.size(); i++) {
        const LevelObject &o = level_->objects[i];
        if (o.model_id < 0 || !gpu_[o.model_id].ok || !shown(o.layer) || hidden(o.owner)) continue;
        float wi[16];
        if (!mat_invert(o.world, wi)) continue;
        float a[3], b[3];
        for (int r = 0; r < 3; r++) {
            a[r] = wi[r] * p0[0] + wi[4 + r] * p0[1] + wi[8 + r] * p0[2] + wi[12 + r];
            b[r] = wi[r] * p1[0] + wi[4 + r] * p1[1] + wi[8 + r] * p1[2] + wi[12 + r];
        }
        const GpuModel &gm = gpu_[o.model_id];
        float t0 = 0, t1 = 1;  // (the box first: most objects are nowhere near the mouse)
        bool miss = false;
        for (int c = 0; c < 3 && !miss; c++) {
            float d = b[c] - a[c];
            if (std::fabs(d) < 1e-12f) { if (a[c] < gm.lo[c] || a[c] > gm.hi[c]) miss = true; continue; }
            float u = (gm.lo[c] - a[c]) / d, v = (gm.hi[c] - a[c]) / d;
            if (u > v) std::swap(u, v);
            t0 = std::max(t0, u), t1 = std::min(t1, v);
            if (t0 > t1) miss = true;
        }
        if (miss || t0 >= best) continue;
        if (hit_model(gm, a, b, best)) hit = o.owner;  // (t along the segment: the same in every object's space)
    }
    if (point && hit >= 0)
        for (int c = 0; c < 3; c++) point[c] = p0[c] + (p1[c] - p0[c]) * best;
    return hit;
}

void LevelView::select(int obj) { sel_ = obj; }

// an edit of the selected object's placement is about to happen: its state now is what undo puts back
void LevelView::note_change(const char *what) {
    Level *lv = level_.get();
    int obj = sel_;
    Level::Placement before = lv->placement(obj);
    std::string name = lv->objects[obj].name.empty() || lv->objects[obj].name == "none" ? lv->objects[obj].model.substr(lv->objects[obj].model.rfind('/') + 1) : lv->objects[obj].name;
    undo_stack().change(UndoOwner::Level, "level " + std::to_string(obj), std::string(what) + " " + name,
        [this, lv, before] { if (level_.get() == lv) level_->restore(before), sel_ = before.obj; },
        [this, lv, obj] {
            Level::Placement after = lv->placement(obj);
            return std::function<void()>([this, lv, after] { if (level_.get() == lv) level_->restore(after), sel_ = after.obj; });
        });
}

int LevelView::find_object(const std::string &part) const {
    if (!level_) return -1;
    for (size_t i = 0; i < level_->objects.size(); i++)
        if (level_->objects[i].owner == (int)i && (level_->objects[i].name.find(part) != std::string::npos || level_->objects[i].model.find(part) != std::string::npos)) return (int)i;
    return -1;
}

bool LevelView::shown(int layer) const {
    for (int l = layer; l >= 0; l = level_->layers[l].parent) {
        if (story_on_ && l < (int)layer_chapter_.size() && layer_chapter_[l] != -2)  // (an NPC chapter layer: the story decides)
            return layer_chapter_[l] == -1 || layer_chapter_[l] == story_.phase / 10000;
        if (!level_->layers[l].visible) return false;
    }
    return true;
}

void LevelView::frame_selection() {
    if (!level_ || sel_ < 0) return;
    const LevelObject &o = level_->objects[sel_];
    for (int c = 0; c < 3; c++) target_[c] = o.world[12 + c];
    float ext = 6;
    for (const LevelObject &x : level_->objects)
        if (x.owner == sel_ && x.model_id >= 0 && gpu_[x.model_id].ok)
            for (int c = 0; c < 3; c++) ext = std::max(ext, gpu_[x.model_id].hi[c] - gpu_[x.model_id].lo[c]);
    dist_ = ext * 2;
}

bool LevelView::window(Game &g) {
    bool changed = false;
    if (focus) ImGui::SetNextWindowFocus(), focus = false;
    ImGui::Begin("Level");
    if (!level_) {
        ImGui::TextWrapped("Open a scene (.trscn) to edit it: select one in Files and press \"Open in level editor\", or Level > Open scene.");
        ImGui::End();
        return false;
    }
    ensure_gl();
    upload_some(g, 4);
    animate(ImGui::GetIO().DeltaTime);
    textures().pump(g, 8);
    // (the toolbar flows: an item goes on the line before it only when it fits, else it starts the next line)
    auto flow = [](float w) {
        float right = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w;
        if (right <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
    };
    auto tick_w = [](const char *l) { return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(l, nullptr, true).x; };
    auto button_w = [](const char *l) { return ImGui::CalcTextSize(l, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2; };
    if (ImGui::RadioButton("Move (W)", op_ == 0)) op_ = 0;
    flow(tick_w("Rotate (E)"));
    if (ImGui::RadioButton("Rotate (E)", op_ == 1)) op_ = 1;
    flow(tick_w("Scale (R)"));
    if (ImGui::RadioButton("Scale (R)", op_ == 2)) op_ = 2;
    flow(tick_w("Local axes"));
    ImGui::Checkbox("Local axes", &local_);
    flow(tick_w("Helper meshes"));
    ImGui::Checkbox("Helper meshes", &helpers_);
    flow(tick_w("See inside"));
    ImGui::Checkbox("See inside", &see_in_);
    flow(tick_w("Textures"));
    ImGui::Checkbox("Textures", &textured_);
    flow(tick_w("Animate"));
    ImGui::Checkbox("Animate", &animate_);
    ImGui::SetItemTooltip("Characters and Pokemon near the camera (60 m) play their idle animations");
    flow(tick_w("Haze"));
    ImGui::Checkbox("Haze", &fog_);
    ImGui::SetItemTooltip("Distance haze (far things fade into the sky colour)");
    flow(tick_w("Events"));
    {   // (both games: Arceus's pos.bin zones, Z-A's placement_data zones)
        if (ImGui::Checkbox("Events", &ev_on_)) ev_built_ = false;
        ImGui::SetItemTooltip("Where events start (trigger zones: orange for the story's) and the paths characters walk.\n"
                              "Click a zone for its events (the Events panel).");
        flow(tick_w("Navmesh"));
    }
    if (ImGui::Checkbox("Navmesh", &nav_on_) && nav_on_ && nav_files_.empty()) nav_files_ = navmesh_files(g, level_->scene_path);
    ImGui::SetItemTooltip("Where characters and Pokemon can walk (the game's navigation mesh): green low, blue high, "
                          "dark red edges where the walkable ground ends");
    if (nav_on_) {
        flow(220);
        ImGui::SetNextItemWidth(220);
        const char *cur = nav_file_ < (int)nav_files_.size() ? nav_files_[nav_file_].c_str() : "(none)";
        const char *base = std::strrchr(cur, '/');
        if (ImGui::BeginCombo("##navfile", base ? base + 1 : cur)) {
            for (int i = 0; i < (int)nav_files_.size(); i++)
                if (ImGui::Selectable(nav_files_[i].c_str(), i == nav_file_)) nav_file_ = i, nav_mesh_ = 0;
            ImGui::EndCombo();
        }
        if (nav_meshes_ > 1) {
            flow(110);
            ImGui::SetNextItemWidth(110);
            std::string lbl = nav_mesh_ < 0 ? "all meshes" : "mesh " + std::to_string(nav_mesh_ + 1) + " / " + std::to_string(nav_meshes_);
            if (ImGui::BeginCombo("##navmesh", lbl.c_str())) {
                if (ImGui::Selectable("all meshes", nav_mesh_ < 0)) nav_mesh_ = -1;
                for (int i = 0; i < nav_meshes_; i++)
                    if (ImGui::Selectable(("mesh " + std::to_string(i + 1)).c_str(), i == nav_mesh_)) nav_mesh_ = i;
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Arceus keeps two: one for people (the first), one for larger agents");
        }
        if (nav_loaded_ != nav_file_ || nav_loaded_mesh_ != nav_mesh_) load_navmesh(g);
        flow(ImGui::CalcTextSize(nav_status_.c_str()).x);
        ImGui::TextDisabled("%s", nav_status_.c_str());
    }
    if (g.kind() == GameKind::Arceus) {
        flow(tick_w("Sculpt"));
        sculpt_ui(g);
    }
    flow(button_w("Frame (F)"));
    if (ImGui::Button("Frame (F)")) frame_selection();
    flow(button_w(" ? "));
    if (ImGui::Button(" ? ")) want_controls = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Controls");
    int loaded = 0;
    for (const GpuModel &m : gpu_) loaded += m.tried;
    {   // (the status line: wrapped, never past the window's edge)
        char info[200];
        std::snprintf(info, sizeof info, "  |  %.0f fps  |  models %d / %zu  |  drawn %d (%d out of view)  |  right-drag: look, hold right + WASD: fly, right-click: menu",
                      ImGui::GetIO().Framerate, loaded, gpu_.size(), drawn_, culled_);
        std::string line = (textures().pending() ? "textures " + std::to_string(textures().pending()) + " loading  |  " : std::string()) + status + info;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", line.c_str());
        ImGui::PopStyleColor();
    }
    if (has_npcs_ || ev_on_) {  // the story point (which NPCs show, which zones)
        ImGui::Checkbox("Story point", &story_on_);
        ImGui::SetItemTooltip("The level as it is at this point of the story: its NPCs and Pokemon, its trigger zones and what they start then\n"
                              "(the Events overlay, and the Events panel's \"at the story point\"), at this time of day.\n"
                              "While it's on, Play here also plays the game at this story point (a recomp with LARECOMP_STORY: LegendsA 0.5.1 on).");
        flow(260);
        ImGui::BeginDisabled(!story_on_);
        story_picker(g);
        if (g.kind() == GameKind::ZA) {
            flow(ImGui::CalcTextSize("chapter 00").x);
            if (story_.dlc) ImGui::TextDisabled("DLC");
            else ImGui::TextDisabled("chapter %d", story_.phase / 10000);
            flow(tick_w("Day"));
            if (ImGui::RadioButton("Day", story_.day)) story_.day = true;
            flow(tick_w("Night"));
            if (ImGui::RadioButton("Night", !story_.day)) story_.day = false;
        }
        ImGui::EndDisabled();
        flow(150);
        ImGui::SetNextItemWidth(150);
        ImGui::SliderFloat("##near", &npc_radius_, 0, 300, npc_radius_ <= 0 ? "NPCs: any distance" : "NPCs within %.0f m");
        ImGui::SetItemTooltip("Only the NPCs this close to the camera (0: all)");
        update_hidden(g);
    }
    ImVec2 avail = ImGui::GetContentRegionAvail();
    int w = std::max(16, (int)avail.x), h = std::max(16, (int)avail.y);
    if (play_) play_->update(ImGui::GetIO().DeltaTime);
    render(w, h);
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)(intptr_t)tex_, ImVec2((float)w, (float)h), ImVec2(0, 1), ImVec2(1, 0));
    bool hovered = ImGui::IsItemHovered();
    if (play_) {  // (the event playing: its bar, the line said, the fade - over the view)
        ImVec2 keep = ImGui::GetCursorScreenPos();
        play_->overlay(at.x, at.y, (float)w, (float)h);
        ImGui::SetCursorScreenPos(keep);
        if (!play_->want_next.empty()) {  // (its bar's Next: the following event, here when it's in this level)
            std::string next = play_->want_next, err;
            play_->want_next.clear();
            if (!play_event(g, next, err)) status = "can't play " + next + ": " + err;
        } else if (!play_->has_run()) play_.reset();
    }
    if (ev_on_) {  // (the zones' and paths' names, near the camera)
        if (ev_story_ != (story_on_ ? (story_.phase * 2 + story_.day) * 31 + story_.dlc : -1)) ev_built_ = false;  // (the story point moved: its zones again)
        if (!ev_built_) build_events(g);
        float view[16], proj[16], vp[16];
        view_proj(w, h, view, proj);
        mat_mul(proj, view, vp);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        for (const EvLabel &l : ev_labels_) {
            float c[4];
            for (int r = 0; r < 4; r++) c[r] = vp[r] * l.p[0] + vp[4 + r] * l.p[1] + vp[8 + r] * l.p[2] + vp[12 + r];
            if (c[3] <= 0.1f || c[3] > 120) continue;
            float sx = at.x + (c[0] / c[3] * 0.5f + 0.5f) * w, sy = at.y + (0.5f - c[1] / c[3] * 0.5f) * h;
            if (sx < at.x || sy < at.y || sx > at.x + w || sy > at.y + h) continue;
            ImVec2 ts = ImGui::CalcTextSize(l.text.c_str());
            dl->AddRectFilled(ImVec2(sx - 3, sy - 2), ImVec2(sx + ts.x + 3, sy + ts.y + 2), IM_COL32(0, 0, 0, 150), 3);
            dl->AddText(ImVec2(sx, sy), IM_COL32(255, 230, 160, 255), l.text.c_str());
        }
    }
    if (!marks_.empty() || !quest_marks_.empty()) {  // (the mod's Lua townspeople: a dot, their name, their route; the quest's places)
        float view[16], proj[16], vp[16];
        view_proj(w, h, view, proj);
        mat_mul(proj, view, vp);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        auto scr = [&](const float *p, ImVec2 &o) {
            float c[4];
            for (int r = 0; r < 4; r++) c[r] = vp[r] * p[0] + vp[4 + r] * p[1] + vp[8 + r] * p[2] + vp[12 + r];
            if (c[3] <= 0.1f || c[3] > 300) return false;
            o = ImVec2(at.x + (c[0] / c[3] * 0.5f + 0.5f) * w, at.y + (0.5f - c[1] / c[3] * 0.5f) * h);
            return true;
        };
        dl->PushClipRect(at, ImVec2(at.x + w, at.y + h), true);
        for (const std::vector<Mark> *set : {&marks_, &quest_marks_})
        for (const Mark &m : *set) {
            ImVec2 a, b;
            ImU32 col = m.col ? m.col : IM_COL32(120, 220, 255, 255);
            for (size_t i = 0; i < m.route.size(); i++)
                if (scr(m.route[i].data(), a) && scr(m.route[(i + 1) % m.route.size()].data(), b)) dl->AddLine(a, b, IM_COL32(120, 220, 255, 200), 2.0f);
            if (m.ring > 0) {  // (its radius on the ground: 24 points round)
                ImVec2 prev;
                bool have = false;
                for (int k = 0; k <= 24; k++) {
                    float t = (float)k / 24 * 6.2831853f, q[3] = {m.p[0] + std::cos(t) * m.ring, m.p[1], m.p[2] + std::sin(t) * m.ring};
                    ImVec2 c;
                    bool ok = scr(q, c);
                    if (ok && have) dl->AddLine(prev, c, (col & 0x00ffffffu) | 0xb0000000u, 2.0f);
                    prev = c, have = ok;
                }
            }
            if (!scr(m.p, a)) continue;
            dl->AddCircleFilled(a, 6, col);
            dl->AddCircle(a, 6, IM_COL32(0, 0, 0, 255));
            ImVec2 ts = ImGui::CalcTextSize(m.text.c_str());
            dl->AddRectFilled(ImVec2(a.x + 8, a.y - 10), ImVec2(a.x + 14 + ts.x, a.y - 6 + ts.y), IM_COL32(0, 0, 0, 160), 3);
            dl->AddText(ImVec2(a.x + 11, a.y - 8), m.col ? m.col : IM_COL32(160, 230, 255, 255), m.text.c_str());
        }
        dl->PopClipRect();
    }
    ImGuiIO &io = ImGui::GetIO();
    // camera
    if (hovered && io.MouseWheel != 0) dist_ *= std::pow(0.88f, io.MouseWheel);
    if (hovered || ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0)) {
            yaw_ -= io.MouseDelta.x * 0.006f;
            pitch_ = std::clamp(pitch_ + io.MouseDelta.y * 0.006f, -1.5f, 1.5f);
        }
        float fwd[3] = {-std::sin(yaw_), 0, -std::cos(yaw_)}, right[3] = {std::cos(yaw_), 0, -std::sin(yaw_)};
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) {
            float k = dist_ * 0.0016f;
            for (int c = 0; c < 3; c++) target_[c] -= right[c] * io.MouseDelta.x * k;
            target_[1] += io.MouseDelta.y * k;
        }
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            float k = dist_ * 0.9f * io.DeltaTime * (ImGui::IsKeyDown(ImGuiKey_LeftShift) ? 4.0f : 1.0f);
            for (int c = 0; c < 3; c++) {
                if (ImGui::IsKeyDown(ImGuiKey_W)) target_[c] += fwd[c] * k;
                if (ImGui::IsKeyDown(ImGuiKey_S)) target_[c] -= fwd[c] * k;
                if (ImGui::IsKeyDown(ImGuiKey_D)) target_[c] += right[c] * k;
                if (ImGui::IsKeyDown(ImGuiKey_A)) target_[c] -= right[c] * k;
            }
            if (ImGui::IsKeyDown(ImGuiKey_E)) target_[1] += k;
            if (ImGui::IsKeyDown(ImGuiKey_Q)) target_[1] -= k;
        } else if (ImGui::IsWindowFocused()) {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) op_ = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_E, false)) op_ = 1;
            if (ImGui::IsKeyPressed(ImGuiKey_R, false)) op_ = 2;
            if (ImGui::IsKeyPressed(ImGuiKey_F, false)) frame_selection();
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && sel_ >= 0) delete_selected(g);
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false) && sel_ >= 0) copy_selected();
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) {  // (where the mouse points; else where the camera looks)
                float p[3] = {target_[0], target_[1], target_[2]};
                if (hovered) pick(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h, p);
                paste(g, p);
            }
        }
    }
    // the gizmo
    float view[16], proj[16];
    view_proj(w, h, view, proj);
    bool on_gizmo = false;
    if (sel_ >= 0 && level_->objects[sel_].kind != PlaceKind::None) {
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(at.x, at.y, (float)w, (float)h);
        float m[16];
        std::memcpy(m, level_->objects[sel_].world, 64);
        ImGuizmo::OPERATION op = op_ == 0 ? ImGuizmo::TRANSLATE : op_ == 1 ? ImGuizmo::ROTATE : ImGuizmo::SCALE;
        if (ImGuizmo::Manipulate(view, proj, op, local_ || op_ == 2 ? ImGuizmo::LOCAL : ImGuizmo::WORLD, m)) {
            note_change(op_ == 0 ? "move" : op_ == 1 ? "rotate" : "scale");
            level_->set_world(sel_, m);
            changed = true;
        }
        on_gizmo = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
    }
    if (route_npc_ >= 0) route_ui(g, at.x, at.y, w, h);
    if (sculpt_ && g.kind() == GameKind::Arceus) {  // (sculpting: the left button paints the brush; its circle on the ground)
        float p[3];
        bool on = hovered && pick(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h, p) >= 0;
        if (on) {
            float view[16], proj[16], vp[16];
            view_proj(w, h, view, proj);
            mat_mul(proj, view, vp);
            ImDrawList *dl = ImGui::GetWindowDrawList();
            ImVec2 pts[48];
            int n = 0;
            for (int k = 0; k < 48; k++) {
                float a = k / 48.0f * 6.2831853f, q[3] = {p[0] + std::cos(a) * sculpt_radius_, 0, p[2] + std::sin(a) * sculpt_radius_};
                float hh = terrain_edit().loaded() ? terrain_edit().height_at(q[0], q[2]) : NAN;
                q[1] = std::isnan(hh) ? p[1] : hh + 0.2f;
                float c[4];
                for (int r = 0; r < 4; r++) c[r] = vp[r] * q[0] + vp[4 + r] * q[1] + vp[8 + r] * q[2] + vp[12 + r];
                if (c[3] > 0.05f) pts[n++] = ImVec2(at.x + (c[0] / c[3] * 0.5f + 0.5f) * w, at.y + (0.5f - c[1] / c[3] * 0.5f) * h);
            }
            if (n > 2) dl->AddPolyline(pts, n, IM_COL32(255, 220, 90, 230), ImDrawFlags_Closed, 2.0f);
        }
        if (on && !on_gizmo && ImGui::IsMouseDown(ImGuiMouseButton_Left)) sculpt_at(g, p, io.DeltaTime);
        if (stroking_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) sculpt_end();
    } else if (hovered && !on_gizmo && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && route_npc_ >= 0) {  // (a route's next point)
        float p[3];
        if (pick(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h, p) >= 0) {
            snap_to_nav(p);
            route_pts_.push_back({p[0], p[1], p[2]});
        }
    } else if (hovered && !on_gizmo && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        std::string z = ev_on_ ? pick_zone(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h) : "";
        if (!z.empty()) ev_sel_ = z, ev_built_ = false, zone_clicked = true;  // (a zone: the Events panel shows it)
        else sel_ = pick(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h);
    }
    // a right click that didn't turn the camera: the menu of the object under the mouse
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        ImVec2 d = io.MouseClickedPos[ImGuiMouseButton_Right];
        if (std::fabs(io.MousePos.x - d.x) < 4 && std::fabs(io.MousePos.y - d.y) < 4) {
            int hit = pick(io.MousePos.x - at.x, io.MousePos.y - at.y, w, h, menu_point_);
            menu_point_ok_ = hit >= 0;
            if (hit >= 0) sel_ = hit, ImGui::OpenPopup("##object");
        }
    }
    context_menu(g);
    model_picker(g);
    if (const char *tp = std::getenv("LS_TEST_PICK")) {  // (tests: what a click at these points of the view would select)
        static int frames = 0;
        if (++frames == std::atoi(tp)) {
            const float pts[3][2] = {{0.5f, 0.5f}, {0.5f, 0.92f}, {0.15f, 0.3f}};
            for (auto &pt : pts) {
                int o = pick(pt[0] * w, pt[1] * h, w, h);
                SDL_Log("pick %.2f %.2f -> %s", pt[0], pt[1], o < 0 ? "(nothing)" : (level_->objects[o].model + " / " + level_->objects[o].type).c_str());
            }
        }
    }
    ImGui::End();
    return changed;
}

void LevelView::context_menu(Game &g) {
    static const bool test = std::getenv("LS_TEST_MENU") != nullptr;  // (screenshots: the menu opens by itself)
    static int frames = 0;
    if (test && sel_ >= 0 && ++frames == 120) ImGui::OpenPopup("##object");
    if (test) ImGui::SetNextWindowPos(ImVec2(ImGui::GetMainViewport()->Pos.x + 700, ImGui::GetMainViewport()->Pos.y + 260), ImGuiCond_Appearing);
    if (!ImGui::BeginPopup("##object")) return;
    if (sel_ < 0 || !level_) { ImGui::EndPopup(); return; }
    const LevelObject &o = level_->objects[sel_];
    std::string title = o.name.empty() || o.name == "none" ? o.model.substr(o.model.rfind('/') + 1) : o.name;
    ImGui::TextDisabled("%s", title.c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Frame", "F")) frame_selection();
    if (o.kind != PlaceKind::None) {
        if (ImGui::MenuItem("Move", "W", op_ == 0)) op_ = 0;
        if (ImGui::MenuItem("Rotate", "E", op_ == 1)) op_ = 1;
        if (ImGui::MenuItem("Scale", "R", op_ == 2)) op_ = 2;
    } else ImGui::TextDisabled("(its placement can't be changed)");
    ImGui::Separator();
    bool can = level_->can_restructure(sel_), did = false;
    if (ImGui::MenuItem("Copy", "Ctrl+C", false, can)) copy_selected(), did = true;
    if (ImGui::MenuItem("Paste here", "Ctrl+V", false, clip_.ok && menu_point_ok_)) paste(g, menu_point_), did = true;
    if (ImGui::MenuItem("Delete", "Del", false, can)) delete_selected(g), did = true;
    if (ImGui::BeginMenu("Add here", menu_point_ok_)) {
        float at[3];
        std::memcpy(at, menu_point_, 12);
        int before = (int)level_->objects.size();
        add_menu_items(g, at);
        did = (int)level_->objects.size() != before;
        ImGui::EndMenu();
    }
    char play[48] = "Play here", at_story[160] = "";  // (the story filter on: at its story point too)
    if (int sp = story_point(); sp >= 0) {
        const char *word = g.kind() == GameKind::ZA ? "phase" : "story";
        std::snprintf(play, sizeof play, "Play here (%s %d)", word, sp);
        std::snprintf(at_story, sizeof at_story, "\nThe game's story is set to %s %d first (Story point is on; needs a recomp with LARECOMP_STORY: LegendsA 0.5.1 on)%s.", word, sp,
                      story_.dlc ? " - the DLC's phase isn't: only the main story is set" : "");
    }
    if (ImGui::MenuItem(play, nullptr, false, menu_point_ok_)) ask = Ask::PlayHere, std::memcpy(ask_point, menu_point_, 12);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Start the game with the mod (saved first) and put the player here once the level has loaded.\nYour save has to be in this level: the game starts where you last saved.%s", at_story);
    if (!can) ImGui::TextDisabled(o.owner != sel_ ? "(a part of a template: copy or delete the template)" : "(can't be copied or deleted here)");
    if (did) { ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }  // (the level was loaded again: o is gone)
    std::vector<std::string> models;  // (its own model and its parts')
    for (const LevelObject &x : level_->objects)
        if ((&x == &o || x.owner == sel_) && !x.model.empty() && x.model[0] != '@' && x.model[0] != '#' &&
            std::find(models.begin(), models.end(), x.model) == models.end())
            models.push_back(x.model);
    for (const std::string &m : models) {
        ImGui::Separator();
        ImGui::PushID(m.c_str());
        std::string label = m.substr(m.rfind('/') + 1);
        if (models.size() > 1) {
            if (!ImGui::BeginMenu(label.c_str())) { ImGui::PopID(); continue; }
        } else if (label != title) ImGui::TextDisabled("%s", label.c_str());
        auto it = menu_mats_.find(m);
        if (it == menu_mats_.end()) {
            std::string err;
            it = menu_mats_.emplace(m, std::map<std::string, Material>{}).first;
            load_materials(g, m, it->second, err);
        }
        if (test && frames > 125 && !ImGui::IsPopupOpen("Textures")) ImGui::OpenPopup("Textures");
        if (ImGui::BeginMenu("Textures", !it->second.empty())) {
            bool first = true;
            int with_tex = 0;
            for (auto &[mn, mat] : it->second) with_tex += !mat.textures.empty();
            bool grouped = with_tex > 2;  // (many materials: one submenu each)
            for (auto &[mn, mat] : it->second) {
                if (mat.textures.empty()) continue;
                if (grouped) {
                    if (test && first && frames > 128 && !ImGui::IsPopupOpen(mn.c_str())) ImGui::OpenPopup(mn.c_str());
                    if (!ImGui::BeginMenu(mn.c_str())) continue;
                } else ImGui::SeparatorText(mn.c_str());
                std::vector<std::pair<std::string, std::string>> slots(mat.textures.begin(), mat.textures.end());
                std::stable_partition(slots.begin(), slots.end(), [](auto &x) { return x.first == "BaseColorMap"; });  // (the colour map first)
                for (auto &[slot, path] : slots) {
                    std::string file = path.substr(path.rfind('/') + 1), lbl = slot + "   " + file;
                    if (test && first && frames > 130 && !ImGui::IsPopupOpen(lbl.c_str())) ImGui::OpenPopup(lbl.c_str());
                    first = false;
                    if (ImGui::BeginMenu(lbl.c_str())) {
                        unsigned id = textures().get(path);
                        textures().pump(g, 20);
                        const TexCache::Entry *e = textures().entry(path);
                        if (id) ImGui::Image((ImTextureID)(intptr_t)id, ImVec2(128, 128 * (float)e->h / (float)std::max(1u, e->w)));
                        if (e && e->id) ImGui::TextDisabled("%ux%u %s", e->w, e->h, e->format.c_str());
                        else if (e && !e->err.empty()) ImGui::TextDisabled("%s", e->err.c_str());
                        if (ImGui::MenuItem("Export PNG...")) ask = Ask::ExportTexture, ask_path = path;
                        if (ImGui::MenuItem("Replace with PNG...")) ask = Ask::ReplaceTexture, ask_path = path;
                        if (ImGui::MenuItem("Show in Files")) ask = Ask::ShowFile, ask_path = path;
                        ImGui::EndMenu();
                    }
                }
                if (grouped) ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("All in the Materials panel")) ask = Ask::Materials, ask_path = m;
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Edit model (rig, materials, animations)")) want_model = m;
        if (ImGui::MenuItem("Export to glTF...")) ask = Ask::ExportModel, ask_path = m;
        if (ImGui::MenuItem("Import model over it...")) ask = Ask::ImportModel, ask_path = m;
        if (ImGui::MenuItem("Show in Files")) ask = Ask::ShowFile, ask_path = m;
        if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(m.c_str());
        if (models.size() > 1) ImGui::EndMenu();
        ImGui::PopID();
    }
    ImGui::EndPopup();
}

void LevelView::objects_window() {
    ImGui::Begin("Objects", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (!level_) { ImGui::End(); return; }
    if (level_->layers.size() > 1 && ImGui::CollapsingHeader("Layers (sub-scenes)")) {
        for (size_t i = 0; i < level_->layers.size(); i++) {
            LevelLayer &L = level_->layers[i];
            if (!L.objects) continue;
            size_t sl = L.path.rfind('/');
            std::string nm = sl == std::string::npos ? L.path : L.path.substr(sl + 1);
            ImGui::PushID((int)i);
            ImGui::Checkbox("##v", &L.visible);
            ImGui::SameLine();
            ImGui::Text("%s  (%d)", nm.c_str(), L.objects);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", L.path.c_str());
            ImGui::PopID();
        }
    }
    ImGui::InputTextWithHint("##f", "filter", filter_, sizeof filter_);
    uint64_t key = shown_key();
    for (const char *c = filter_; *c; c++) key = (key ^ (unsigned char)*c) * 0x100000001b3ull;
    if (key != obj_key_) {  // (the rows: rebuilt when the filter or what's shown changed)
        obj_key_ = key;
        obj_list_.clear();
        for (size_t i = 0; i < level_->objects.size(); i++) {
            const LevelObject &o = level_->objects[i];
            if (o.owner != (int)i || !shown(o.layer)) continue;  // (parts of a template are listed with it)
            if (filter_[0] && o.name.find(filter_) == std::string::npos && o.model.find(filter_) == std::string::npos) continue;
            obj_list_.push_back((int)i);
        }
    }
    ImGui::BeginChild("objs");
    ImGuiListClipper clip;  // (only the rows on screen: a city has 100,000 and more)
    clip.Begin((int)obj_list_.size());
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
            int i = obj_list_[(size_t)r];
            const LevelObject &o = level_->objects[(size_t)i];
            char label[256];
            std::snprintf(label, sizeof label, "%s  [%s]##%d", o.name.c_str(), o.type.c_str(), i);
            if (ImGui::Selectable(label, sel_ == i)) sel_ = i, frame_selection();
        }
    ImGui::EndChild();
    ImGui::End();
}

void LevelView::properties_window(Game &) {
    ImGui::Begin("Properties", nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    if (!level_ || sel_ < 0) { ImGui::TextDisabled("Click an object in the level."); ImGui::End(); return; }
    LevelObject &o = level_->objects[sel_];
    ImGui::Text("%s", o.name.c_str());
    ImGui::TextDisabled("%s%s%s", o.type.c_str(), o.model.empty() ? "" : "  -  ", o.model.c_str());
    auto model_row = [&](const std::string &m) {  // (a game model: open it for its materials and textures)
        if (m.empty() || m[0] == '@' || m[0] == '#') return;
        ImGui::PushID(m.c_str());
        if (ImGui::SmallButton("Edit model")) want_model = m;
        ImGui::PopID();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open %s in the animation editor: its textures, colours and rig", m.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", m.c_str());
    };
    model_row(o.model);
    for (const LevelObject &x : level_->objects)
        if (x.owner == sel_ && &x != &o && !x.model.empty()) model_row(x.model);
    if (o.file >= 0) ImGui::TextDisabled("stored in %s", level_->files[o.file].path.c_str());
    if (o.kind == PlaceKind::None) { ImGui::TextDisabled("(this placement isn't stored where it can be changed)"); ImGui::End(); return; }
    float s[3], r[3], t[3];
    mat_to_srt(o.world, s, r, t);
    float deg[3] = {r[0] * 57.29578f, r[1] * 57.29578f, r[2] * 57.29578f};
    bool ch = ImGui::DragFloat3("Position", t, 0.05f);
    ch |= ImGui::DragFloat3("Rotation", deg, 0.5f);
    ch |= ImGui::DragFloat3("Scale", s, 0.01f);
    if (ch) {
        note_change("change placement");
        for (int c = 0; c < 3; c++) r[c] = deg[c] / 57.29578f;
        float m[16];
        mat_from_srt(s, r, t, m);
        level_->set_world(sel_, m);
    }
    ImGui::End();
}

}  // namespace ls
