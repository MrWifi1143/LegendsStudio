// An Arceus event played in the level view (formats/evrun runs its script): the characters it names are the level's
// own (by name) or ones it creates (an NPC by its character, a Pokemon by "pm_<species>_<form>_..."), placed, walked
// and shown / hidden; the view follows the event camera; what's said is shown in a box (click Next, or Auto); fades
// darken the view. Stop puts everything back as it was (nothing is written to the files).
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../formats/evrun.h"
#include "../vfs/game.h"

namespace ls {

class LevelView;

class EvPlayer : public EvHost {
public:
    EvPlayer(LevelView &lv, Game &g) : lv_(lv), g_(g) {}
    ~EvPlayer() override;
    bool start(const std::string &script, std::string &err);
    void update(float dt);                                        // (the view's frame: the script's frames for that time)
    void overlay(float x, float y, float w, float h);             // (over the view: the bar, the line said, the fade)
    void stop();                                                  // (everything put back)
    bool hidden(int obj, bool &is) const;                         // (its visibility during the event, when it set one)
    const std::string &script() const { return script_; }
    bool active() const { return active_; }
    bool has_run() const { return run_ != nullptr; }
    std::string want_next;  // (the bar's "Next" pressed: the level view plays it)

    // EvHost
    void place(const std::string &obj, const float pos[3], float yaw_deg, bool has_yaw) override;
    void move(const std::string &obj, const float to[3], bool run) override;
    bool moving(const std::string &obj) override;
    void turn(const std::string &obj, float yaw_deg) override;
    void look_at(const std::string &obj, const std::string &target) override;
    void visible(const std::string &obj, bool on) override;
    void create(const std::string &obj, bool pokemon, const std::string &model, const float pos[3], float yaw_deg) override;
    void remove(const std::string &obj) override;
    void camera(int frames, const float eye[3], const float target[3]) override;
    bool camera_moving() override { return cam_left_ > 0; }
    void camera_end() override { cam_on_ = false; }
    void say(const std::string &who, const std::string &label) override;
    void say_in(const std::string &who, const std::string &label, const std::string &file) override;
    bool waiting_for_key() override { return !line_.empty() && waiting_; }
    void close_message() override { line_.clear(), who_.clear(), waiting_ = false; }
    void fade(bool out, int frames) override;
    bool fading() override { return fade_left_ > 0; }
    void note(const std::string &what) override { notes_[what]++; }

private:
    LevelView &lv_;
    Game &g_;
    std::unique_ptr<EvRunner> run_;  // (Arceus: EventRun; Z-A: ZaEventRun)
    std::string script_;
    bool active_ = false, paused_ = false, auto_ = false;
    float speed_ = 1, acc_ = 0;
    struct Actor {                       // (a character the event moves)
        std::vector<int> objs;           // its level objects (an NPC's story variants share its name)
        float pos[3] = {0, 0, 0}, yaw = 0, to[3] = {0, 0, 0};
        bool walking = false, run = false, placed = false;
    };
    std::map<std::string, Actor> actors_;
    std::map<int, std::vector<float>> saved_;  // (objects' local matrices before the event: put back by stop)
    std::map<int, bool> vis_;
    size_t objects_before_ = 0;
    float cam_from_e_[3], cam_from_t_[3], cam_e_[3], cam_t_[3];
    int cam_frames_ = 0, cam_left_ = 0;
    bool cam_on_ = false;
    float saved_cam_[6];  // (the view's camera before: target, yaw, pitch, dist)
    std::string who_, line_;
    bool waiting_ = false;
    float line_age_ = 0;
    float fade_ = 0, fade_from_ = 0, fade_to_ = 0;
    int fade_frames_ = 0, fade_left_ = 0;
    std::map<std::string, int> notes_;
    Actor *actor(const std::string &name);
    int add_figure(const std::string &name, const std::vector<std::string> &parts);  // (a new object: those models, else a marker)
    std::string msg_file_;  // (Z-A: the message file the last line came from)
    void apply(Actor &a);
    void game_frame();
};

}  // namespace ls
