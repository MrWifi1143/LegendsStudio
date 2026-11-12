// Playing an Arceus event in the editor: its script (Lua 5.3 bytecode, third_party/lua) run for real, frame by frame,
// with the game's commands replaced by the editor's - characters placed, walked, created, shown and hidden, the event
// camera, the lines said, fades - and everything else the script asks of the game answered by stand-ins.
//   The script's chunk returns its exports; system.EventScriptMain.ScriptCall (name, "main", handle) is how the game
//   runs an event. Its upvalues hold the Haxe packages, whose FieldObjectCommand / CameraCommand / MessageCommand /
//   FadeCommand / SoundCommand ... classes are the boundary to the game's native code: those functions are replaced
//   (the ones shown with the host's, the rest with no-ops); the natives themselves (Global, Vector3, Quaternion...)
//   are stand-ins that take any call, and FnvHash64 keeps the names (so the commands get "evnpc_doctor", not hashes).
//   coroutine.yield() in the script is one game frame (30 a second).
#pragma once
#include <memory>
#include <string>

#include "../core/bytes.h"

struct lua_State;

namespace ls {

// what the editor does for the script's commands (names are the game's: "PlayerObject", "evnpc_doctor"...)
struct EvHost {
    virtual ~EvHost() = default;
    virtual void place(const std::string &obj, const float pos[3], float yaw_deg, bool has_yaw) = 0;
    virtual void move(const std::string &obj, const float to[3], bool run) = 0;  // (walks there)
    virtual bool moving(const std::string &obj) = 0;
    virtual void turn(const std::string &obj, float yaw_deg) = 0;
    virtual void look_at(const std::string &obj, const std::string &target) = 0;
    virtual void visible(const std::string &obj, bool on) = 0;
    virtual void create(const std::string &obj, bool pokemon, const std::string &model, const float pos[3], float yaw_deg) = 0;
    virtual void remove(const std::string &obj) = 0;
    virtual void camera(int frames, const float eye[3], const float target[3]) = 0;  // (frames: how long the move takes)
    virtual bool camera_moving() = 0;
    virtual void camera_end() = 0;
    virtual void say(const std::string &who, const std::string &label) = 0;  // (a line: its message label)
    // (Z-A: the line's message file given too - "main_02_01")
    virtual void say_in(const std::string &who, const std::string &label, const std::string &file) { (void)file, say(who, label); }
    virtual bool waiting_for_key() = 0;  // (the line shown, not yet clicked past)
    virtual void close_message() = 0;
    virtual void fade(bool out, int frames) = 0;
    virtual bool fading() = 0;
    virtual void note(const std::string &what) = 0;  // (any other command: shown, not acted on)
};

// a script being played, frame by frame (Arceus: EventRun; Z-A: ZaEventRun, formats/za_evrun.h)
class EvRunner {
public:
    virtual ~EvRunner() = default;
    virtual bool frame() = 0;  // one game frame: the script runs until its next yield; false once it has ended
    virtual const std::string &error() const = 0;
    virtual long frames() const = 0;
};

class EventRun : public EvRunner {
public:
    ~EventRun() override;
    // the script's bytecode, its event class's name ("ev_main_000040" -> Ev_main_000040 in package "main")
    bool start(const Bytes &bytecode, const std::string &name, EvHost *host, std::string &err);
    bool frame() override;  // one game frame: the script runs until its next yield; false once it has ended (or failed: error())
    bool done() const { return done_; }
    const std::string &error() const override { return err_; }
    long frames() const override { return frames_; }

private:
    ::lua_State *L_ = nullptr, *co_ = nullptr;
    bool done_ = false;
    long frames_ = 0;
    std::string err_;
};

}  // namespace ls
