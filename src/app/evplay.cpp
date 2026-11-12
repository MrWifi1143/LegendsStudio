#include "evplay.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "../formats/events.h"
#include "../formats/npc.h"
#include "../formats/message.h"
#include "../formats/pokemon.h"
#include "../formats/za_evrun.h"
#include "../formats/za_lua.h"
#include "imgui.h"
#include "levelview.h"

namespace ls {

EvPlayer::~EvPlayer() { stop(); }

bool EvPlayer::start(const std::string &script, std::string &err) {
    stop();
    Level *L = lv_.level_.get();
    if (!L) { err = "open the event's area first"; return false; }
    if (g_.kind() == GameKind::ZA) {  // (Z-A: every event in event_ik.blua, the framework in main.blua - the mod's copies when it has them)
        Bytes mb, eb;
        int mi = g_.find(fnv1a64("script/lua/bin/release/main/main.blua")), ei = g_.find(fnv1a64("script/lua/bin/release/event_ik/event_ik.blua"));
        if (mi < 0 || ei < 0 || !g_.read(g_.files()[mi], mb, err) || !g_.read(g_.files()[ei], eb, err)) { err = "no event scripts (main.blua / event_ik.blua)"; return false; }
        ZaLua &z = za_lua();
        if (!z.loaded() && !z.load(g_, err)) return false;
        const ZaLuaEvent *e = z.event(script);
        auto zr = std::make_unique<ZaEventRun>();
        objects_before_ = L->objects.size();
        saved_cam_[0] = lv_.target_[0], saved_cam_[1] = lv_.target_[1], saved_cam_[2] = lv_.target_[2];
        saved_cam_[3] = lv_.yaw_, saved_cam_[4] = lv_.pitch_, saved_cam_[5] = lv_.dist_;
        if (!zr->start(mb, eb, script, e ? e->cls : "", this, err, &z.names())) return false;
        run_ = std::move(zr);
        script_ = script, active_ = true, paused_ = false, acc_ = 0, fade_ = 0, fade_left_ = 0, cam_on_ = false, cam_left_ = 0;
        if (std::getenv("LS_EV_AUTO")) auto_ = true;
        return true;
    }
    std::string path = "bin/haxe/release/event/" + script + ".blua";
    int fi = g_.find(fnv1a64(path));
    Bytes code;
    if (fi < 0 || !g_.read(g_.files()[fi], code, err)) { err = "no script " + path; return false; }
    event_data().load(g_, err);
    auto ar = std::make_unique<EventRun>();
    objects_before_ = L->objects.size();
    saved_cam_[0] = lv_.target_[0], saved_cam_[1] = lv_.target_[1], saved_cam_[2] = lv_.target_[2];
    saved_cam_[3] = lv_.yaw_, saved_cam_[4] = lv_.pitch_, saved_cam_[5] = lv_.dist_;
    if (!ar->start(code, script, this, err)) return false;
    run_ = std::move(ar);
    script_ = script, active_ = true, paused_ = false, acc_ = 0, fade_ = 0, fade_left_ = 0, cam_on_ = false, cam_left_ = 0;
    if (std::getenv("LS_EV_AUTO")) auto_ = true;  // (tests: the lines advance by themselves)
    return true;
}

void EvPlayer::stop() {
    if (!active_ && !run_) return;
    Level *L = lv_.level_.get();
    if (L) {
        for (auto &[k, m] : saved_)
            if (k < (int)L->objects.size()) std::memcpy(L->objects[k].local, m.data(), 64), L->update_world(k);
        if (L->objects.size() > objects_before_) L->objects.resize(objects_before_);  // (the characters it created)
    }
    saved_.clear(), vis_.clear(), actors_.clear(), notes_.clear();
    lv_.target_[0] = saved_cam_[0], lv_.target_[1] = saved_cam_[1], lv_.target_[2] = saved_cam_[2];
    lv_.yaw_ = saved_cam_[3], lv_.pitch_ = saved_cam_[4], lv_.dist_ = saved_cam_[5];
    lv_.hidden_.resize(L ? L->objects.size() : 0);
    run_.reset();
    active_ = false;
    close_message();
}

bool EvPlayer::hidden(int obj, bool &is) const {
    auto it = vis_.find(obj);
    if (it == vis_.end()) return false;
    is = !it->second;
    return true;
}

// the characters by name: the level's (an NPC's variants, an object's name), or the ones it created
EvPlayer::Actor *EvPlayer::actor(const std::string &name) {
    auto it = actors_.find(name);
    if (it != actors_.end()) return &it->second;
    Level *L = lv_.level_.get();
    if (!L || name.empty()) return nullptr;
    Actor a;
    for (size_t i = 0; i < L->objects.size(); i++)
        if (L->objects[i].owner == (int)i && L->objects[i].name == name) a.objs.push_back((int)i);
    if ((name == "PlayerObject" || name == "Player") && a.objs.empty()) a.objs.push_back(add_figure(name, {}));  // (the player: a figure of its own)
    if (a.objs.empty() && g_.kind() == GameKind::ZA) {  // (Z-A: an event's character by its look's id - "npc_main_rival_m" - made for it)
        std::vector<std::string> parts;
        for (const NpcPart &pt : npc_data().look(g_, name)) parts.push_back(pt.key());
        if (!parts.empty()) {
            a.objs.push_back(add_figure(name, parts));
            Actor &made = actors_.emplace(name, a).first->second;
            made.pos[0] = lv_.target_[0], made.pos[1] = lv_.target_[1], made.pos[2] = lv_.target_[2];  // (until it's placed)
            return &made;
        }
    }
    if (a.objs.empty()) return nullptr;
    const LevelObject &o = L->objects[a.objs[0]];
    std::memcpy(a.pos, o.world + 12, 12);
    a.yaw = std::atan2(o.world[8], o.world[10]) * 57.29578f;
    return &actors_.emplace(name, a).first->second;
}

int EvPlayer::add_figure(const std::string &name, const std::vector<std::string> &parts) {
    Level *L = lv_.level_.get();
    LevelObject o;
    o.name = name, o.type = "event";
    mat_identity(o.local), mat_identity(o.world);
    int k = (int)L->objects.size();
    o.owner = k;
    L->objects.push_back(o);
    if (parts.empty()) L->objects[k].model_id = L->marker_model();
    for (const std::string &pk : parts) L->add_part(k, pk);
    lv_.sync_models();
    lv_.hidden_.resize(L->objects.size(), 0);
    return k;
}

void EvPlayer::apply(Actor &a) {
    Level *L = lv_.level_.get();
    float r = a.yaw * 0.0174533f, c = std::cos(r), s = std::sin(r);
    for (int k : a.objs) {
        if (k >= (int)L->objects.size()) continue;
        LevelObject &o = L->objects[k];
        if ((size_t)k < objects_before_ && !saved_.count(k)) saved_[k] = std::vector<float>(o.local, o.local + 16);
        float m[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, a.pos[0], a.pos[1], a.pos[2], 1};  // (turned about y)
        std::memcpy(o.local, m, 64);
        L->update_world(k);
    }
}

void EvPlayer::place(const std::string &obj, const float p[3], float yaw, bool has_yaw) {
    Actor *a = actor(obj);
    if (!a) { note("place " + obj + " (not in the level)"); return; }
    std::memcpy(a->pos, p, 12);
    if (has_yaw) a->yaw = yaw;
    a->walking = false, a->placed = true;
    apply(*a);
}

void EvPlayer::move(const std::string &obj, const float to[3], bool run) {
    Actor *a = actor(obj);
    if (!a) { note("move " + obj + " (not in the level)"); return; }
    std::memcpy(a->to, to, 12);
    a->walking = true, a->run = run;
}

bool EvPlayer::moving(const std::string &obj) {
    auto it = actors_.find(obj);
    return it != actors_.end() && it->second.walking;
}

void EvPlayer::turn(const std::string &obj, float yaw) {
    if (Actor *a = actor(obj)) a->yaw = yaw, apply(*a);
}

void EvPlayer::look_at(const std::string &obj, const std::string &target) {
    Actor *a = actor(obj), *t = actor(target);
    if (!a || !t) return;
    a->yaw = std::atan2(t->pos[0] - a->pos[0], t->pos[2] - a->pos[2]) * 57.29578f;
    apply(*a);
}

void EvPlayer::visible(const std::string &obj, bool on) {
    Actor *a = actor(obj);
    if (!a) { note("show / hide " + obj + " (not in the level)"); return; }
    for (int k : a->objs) vis_[k] = on;
}

void EvPlayer::create(const std::string &obj, bool pokemon, const std::string &model, const float p[3], float yaw) {
    Level *L = lv_.level_.get();
    if (!L) return;
    actors_.erase(obj);
    LevelObject o;
    o.name = obj, o.type = "event";
    mat_identity(o.local), mat_identity(o.world);
    int k = (int)L->objects.size();
    o.owner = k;
    L->objects.push_back(o);
    std::vector<std::string> parts;
    if (pokemon) {  // ("pm_722_0_MOKUROO": species 722, form 0)
        int sp = 0, form = 0;
        if (std::sscanf(model.c_str(), "pm_%d_%d", &sp, &form) >= 1) {
            NpcPart part;
            if (pokemon_data().part(g_, sp, form, part)) parts.push_back(part.key());
        }
    } else if (g_.kind() == GameKind::ZA)
        for (const NpcPart &pt : npc_data().look(g_, model)) parts.push_back(pt.key());
    else
        for (const NpcPart &pt : npc_data().arceus_look(fnv1a64(model))) parts.push_back(pt.key());
    if (parts.empty()) L->objects[k].model_id = L->marker_model();
    for (const std::string &pk : parts) L->add_part(k, pk);
    lv_.sync_models();
    lv_.hidden_.resize(L->objects.size(), 0);
    Actor a;
    a.objs.push_back(k);
    std::memcpy(a.pos, p, 12);
    a.yaw = yaw, a.placed = true;
    apply(actors_.emplace(obj, a).first->second);
}

void EvPlayer::remove(const std::string &obj) {
    if (Actor *a = actor(obj)) for (int k : a->objs) vis_[k] = false;
}

void EvPlayer::camera(int frames, const float e[3], const float t[3]) {
    // from where the view is now (its eye and target), over the frames
    float pe[3] = {lv_.target_[0] + lv_.dist_ * std::cos(lv_.pitch_) * std::sin(lv_.yaw_), lv_.target_[1] + lv_.dist_ * std::sin(lv_.pitch_),
                   lv_.target_[2] + lv_.dist_ * std::cos(lv_.pitch_) * std::cos(lv_.yaw_)};
    std::memcpy(cam_from_e_, pe, 12), std::memcpy(cam_from_t_, lv_.target_, 12);
    std::memcpy(cam_e_, e, 12), std::memcpy(cam_t_, t, 12);
    cam_frames_ = cam_left_ = std::max(frames, 1);
    cam_on_ = true;
}

void EvPlayer::say(const std::string &who, const std::string &label) {
    std::string t = event_data().line_text(g_, label);
    for (size_t v; (v = t.find("[VAR ")) != std::string::npos;) {  // (the text's control tags)
        size_t ve = t.find(']', v);
        t.erase(v, ve == std::string::npos ? std::string::npos : ve - v + 1);
    }
    who_ = who, line_ = t.empty() ? "(" + label + ")" : t, waiting_ = true, line_age_ = 0;
}

// Z-A: the line's text from the message file the command names (ik_message/dat/English/{script,sk,common}/<file>.dat; the
// last one when it names none), the player's-gender pair "<label>_f" / "_m" when there's no plain one
void EvPlayer::say_in(const std::string &who, const std::string &label, const std::string &file) {
    if (g_.kind() != GameKind::ZA) { say(who, label); return; }
    if (!file.empty()) msg_file_ = file;
    std::string t;
    for (const char *dir : {"script/", "sk/", "common/", ""}) {
        std::string p = "ik_message/dat/English/" + std::string(dir) + msg_file_ + ".dat";
        if (msg_file_.empty() || g_.find(fnv1a64(p)) < 0) continue;
        if (MsgFile *mf = messages().get(g_, p))
            for (const char *sfx : {"", "_m", "_f"}) {
                for (const MsgLine &l : mf->lines)
                    if (l.label == label + sfx) { t = l.text; break; }
                if (!t.empty()) break;
            }
        if (!t.empty()) break;
    }
    for (size_t v; (v = t.find("[VAR ")) != std::string::npos;) {  // (the text's control tags)
        size_t ve = t.find(']', v);
        t.erase(v, ve == std::string::npos ? std::string::npos : ve - v + 1);
    }
    who_ = who, line_ = t.empty() ? "(" + label + ")" : t, waiting_ = true, line_age_ = 0;
}

void EvPlayer::fade(bool out, int frames) {
    fade_from_ = fade_, fade_to_ = out ? 1.0f : 0.0f;
    fade_frames_ = fade_left_ = std::max(frames, 1);
}

// one of the game's frames (1/30 s): walkers step, the camera and the fade move on, the script runs to its next yield
void EvPlayer::game_frame() {
    for (auto &[n, a] : actors_) {
        if (!a.walking) continue;
        float d[3] = {a.to[0] - a.pos[0], a.to[1] - a.pos[1], a.to[2] - a.pos[2]};
        float len = std::sqrt(d[0] * d[0] + d[2] * d[2]), step = (a.run ? 5.5f : 2.2f) / 30.0f;
        if (len <= step) { std::memcpy(a.pos, a.to, 12), a.walking = false; }
        else {
            for (int c = 0; c < 3; c++) a.pos[c] += d[c] * step / len;
            a.yaw = std::atan2(d[0], d[2]) * 57.29578f;
        }
        apply(a);
    }
    if (cam_left_ > 0) cam_left_--;
    if (cam_on_) {
        float f = cam_frames_ > 1 ? 1.0f - (float)cam_left_ / (float)cam_frames_ : 1.0f, e[3], t[3];
        f = f * f * (3 - 2 * f);  // (eased)
        for (int c = 0; c < 3; c++) e[c] = cam_from_e_[c] + (cam_e_[c] - cam_from_e_[c]) * f, t[c] = cam_from_t_[c] + (cam_t_[c] - cam_from_t_[c]) * f;
        float d[3] = {e[0] - t[0], e[1] - t[1], e[2] - t[2]}, len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len > 1e-4f) {
            std::memcpy(lv_.target_, t, 12);
            lv_.dist_ = len, lv_.pitch_ = std::asin(std::clamp(d[1] / len, -1.0f, 1.0f)), lv_.yaw_ = std::atan2(d[0], d[2]);
        }
    }
    if (fade_left_ > 0) {
        fade_left_--;
        fade_ = fade_from_ + (fade_to_ - fade_from_) * (1.0f - (float)fade_left_ / (float)fade_frames_);
    }
    if (!run_->frame()) active_ = false;
}

void EvPlayer::update(float dt) {
    static const bool fixed = std::getenv("LS_EV_FIXED") != nullptr;  // (tests: one game frame per view frame)
    if (fixed) dt = 1.0f / 30;
    if (!run_ || paused_) return;
    if (auto_ && waiting_ && (line_age_ += dt) > 1.2f + 0.045f * (float)line_.size()) waiting_ = false;  // (Auto: time to read it)
    if (!active_) return;
    acc_ += dt * speed_;
    for (int n = 0; acc_ >= 1.0f / 30 && n < 12 && active_; n++) acc_ -= 1.0f / 30, game_frame();
    if (acc_ > 0.5f) acc_ = 0;
}

void EvPlayer::overlay(float x, float y, float w, float h) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (fade_ > 0.001f) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(0, 0, 0, (int)(fade_ * 235)));
    // the bar: what plays, its frame, the controls
    ImGui::SetCursorScreenPos(ImVec2(x + 8, y + 8));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0.6f));
    ImGui::BeginChild("##evbar", ImVec2(std::min(w - 16, 640.0f), ImGui::GetFrameHeightWithSpacing() + 8), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos(ImVec2(6, 4));
    if (!run_) ImGui::Text("Event %s ended", script_.c_str());
    else if (!active_) {
        ImGui::Text("%s: ended after %ld frames%s", script_.c_str(), run_->frames(), run_->error().empty() ? "" : " (with an error)");
        std::string next = event_data().next_of(script_);
        if (!next.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton(("Next: " + next).c_str())) want_next = next;
            ImGui::SetItemTooltip("Play the event that follows (run after this one, or the story's next)");
        }
    }
    else ImGui::Text("Playing %s  frame %ld", script_.c_str(), run_->frames());
    if (run_ && !run_->error().empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", run_->error().c_str());
    ImGui::SameLine();
    if (active_ && ImGui::SmallButton(paused_ ? "Resume" : "Pause")) paused_ = !paused_;
    ImGui::SameLine();
    if (ImGui::SmallButton("Stop")) { stop(); ImGui::EndChild(); ImGui::PopStyleColor(); return; }
    ImGui::SetItemTooltip("End it: everything back as it was (nothing is saved)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    const char *sp[] = {"x0.5", "x1", "x2", "x4"};
    int si = speed_ < 0.75f ? 0 : speed_ < 1.5f ? 1 : speed_ < 3 ? 2 : 3;
    if (ImGui::Combo("##evspd", &si, sp, 4)) speed_ = si == 0 ? 0.5f : si == 1 ? 1 : si == 2 ? 2 : 4;
    ImGui::SameLine();
    ImGui::Checkbox("Auto lines", &auto_);
    ImGui::SameLine();
    int others = 0;
    for (auto &[k, n] : notes_) others += n;
    ImGui::TextDisabled("%d other commands", others);
    if (ImGui::IsItemHovered() && others) {
        std::string t;
        int shown = 0;
        for (auto &[k, n] : notes_) if (shown++ < 40) t += k + " x" + std::to_string(n) + "\n";
        ImGui::SetTooltip("The game does these; the editor doesn't show them:\n%s", t.c_str());
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    // the line said
    if (!line_.empty()) {
        float bw = std::min(w - 40, 760.0f), bh = 110, bx = x + (w - bw) / 2, by = y + h - bh - 18;
        dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(250, 248, 240, 235), 10);
        dl->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(120, 110, 90, 255), 10, 0, 2);
        if (!who_.empty()) {
            // who's speaking, readably: "area00_npc_doctor" / "evnpc_doctor" -> "doctor"; the player: "You"
            std::string n = who_ == "PlayerObject" ? "You" : who_;
            size_t k = n.find("npc_");
            if (k != std::string::npos) n = n.substr(k + 4);
            for (char &c : n) if (c == '_') c = ' ';
            dl->AddText(ImVec2(bx + 16, by + 10), IM_COL32(150, 90, 30, 255), n.c_str());
        }
        dl->AddText(nullptr, 0, ImVec2(bx + 16, by + 32), IM_COL32(40, 40, 40, 255), line_.c_str(), nullptr, bw - 32);
        if (waiting_) {
            ImGui::SetCursorScreenPos(ImVec2(bx + bw - 76, by + bh - 30));
            if (ImGui::Button("Next >") || ImGui::IsKeyPressed(ImGuiKey_Space) || ImGui::IsKeyPressed(ImGuiKey_Enter)) waiting_ = false;
        }
    }
}

}  // namespace ls
