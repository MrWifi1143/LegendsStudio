#include "play.h"

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace ls {

namespace fs = std::filesystem;

static std::string recomp_exe(const std::string &root) {
    std::error_code ec;
    for (const char *rel : {"/build/lasrecomp", "/lasrecomp", "/ZARecomp.exe", "/PLARecomp.exe", "/build/lasrecomp.exe", "/lasrecomp.exe"})
        if (fs::exists(root + rel, ec)) return root + rel;
    return "";
}

bool recomp_running(const std::string &root, const std::string &exe_given) {
#ifdef __linux__
    std::error_code ec;
    std::string exe = exe_given.empty() ? recomp_exe(root) : exe_given;
    if (exe.empty()) return false;
    fs::path want = fs::canonical(exe, ec);
    for (const auto &e : fs::directory_iterator("/proc", ec)) {
        std::string pid = e.path().filename().string();
        if (pid.empty() || pid.find_first_not_of("0123456789") != std::string::npos) continue;
        std::error_code e2;
        fs::path p = fs::read_symlink(e.path() / "exe", e2);
        if (e2 || p != want) continue;
        std::ifstream cl(e.path() / "cmdline", std::ios::binary);
        std::string args((std::istreambuf_iterator<char>(cl)), std::istreambuf_iterator<char>());
        if (args.find("--oodle-server") == std::string::npos) return true;  // (the editor's own decoder isn't a game)
    }
#else
    (void)root, (void)exe_given;
#endif
    return false;
}

bool play_save_copy(const std::string &root, const std::string &dir, std::string &err) {
    std::error_code ec;
    fs::path from = fs::path(root) / "save";
    if (!fs::exists(from, ec) || fs::is_empty(from, ec)) { err = "no save in " + from.string(); return false; }
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    fs::copy(from, dir, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) { err = "could not copy the save: " + ec.message(); return false; }
    return true;
}

bool play_recomp(const std::string &root, const PlayOpts &o, std::string &err) {
    const std::string &mod = o.mod;
    const float *at = o.at;
    std::string exe = o.exe.empty() ? recomp_exe(root) : o.exe;
    if (exe.empty()) { err = "no recomp (build/lasrecomp or the .exe) in " + root + ": set it in File > Settings"; return false; }
    bool dry = std::getenv("LS_PLAY_DRY") != nullptr;  // (tests: what would start, logged in one line; nothing does, whatever runs)
    if (!dry && recomp_running(root, o.exe)) { err = "the game is already running: close it first (Play starts it with the mod)"; return false; }
    std::error_code ec;
    std::string script = root + "/play.sh";  // (Linux checkouts: the recomp's own start script, its window placement)
    bool sh = o.exe.empty() && fs::exists(script, ec);
#ifdef _WIN32
    sh = false;
#endif
    const char *sh_args[] = {script.c_str(), "--play", nullptr};
    const char *exe_args[] = {exe.c_str(), "extracted", "--play", nullptr};
    SDL_Environment *env = SDL_CreateEnvironment(true);
    SDL_SetEnvironmentVariable(env, "LARECOMP_DATA_ROOT", root.c_str(), true);
    SDL_UnsetEnvironmentVariable(env, "SDL_VIDEO_DRIVER");  // (the editor's own choice - offscreen in tests - isn't the game's)
    if (!mod.empty()) SDL_SetEnvironmentVariable(env, "LARECOMP_MOD", mod.c_str(), true);
    else SDL_UnsetEnvironmentVariable(env, "LARECOMP_MOD");
    char warp[96] = "";
    if (at) std::snprintf(warp, sizeof warp, "%.3f %.3f %.3f", at[0], at[1], at[2]), SDL_SetEnvironmentVariable(env, "LARECOMP_WARP", warp, true);
    else SDL_UnsetEnvironmentVariable(env, "LARECOMP_WARP");
    // (Arceus: the map change first; always along with a story, which the game applies at that map change)
    if ((at || o.story >= 0) && !o.area.empty()) SDL_SetEnvironmentVariable(env, "LARECOMP_WARP_AREA", o.area.c_str(), true);
    else SDL_UnsetEnvironmentVariable(env, "LARECOMP_WARP_AREA");
    char story[16] = "";
    if (o.story >= 0) std::snprintf(story, sizeof story, "%d", o.story), SDL_SetEnvironmentVariable(env, "LARECOMP_STORY", story, true);
    else SDL_UnsetEnvironmentVariable(env, "LARECOMP_STORY");
    if (o.story >= 0 && !o.flags_file.empty()) SDL_SetEnvironmentVariable(env, "LARECOMP_FLAGS_FILE", o.flags_file.c_str(), true);
    else SDL_UnsetEnvironmentVariable(env, "LARECOMP_FLAGS_FILE");
    if (!o.save_dir.empty()) SDL_SetEnvironmentVariable(env, "LARECOMP_SAVE_DIR", o.save_dir.c_str(), true);
    else SDL_UnsetEnvironmentVariable(env, "LARECOMP_SAVE_DIR");
    if (dry) {
        std::string line = "Play (dry run): in " + root + ":";
        for (const char *v : {"LARECOMP_DATA_ROOT", "LARECOMP_MOD", "LARECOMP_WARP", "LARECOMP_WARP_AREA", "LARECOMP_STORY", "LARECOMP_FLAGS_FILE", "LARECOMP_SAVE_DIR"})
            if (const char *x = SDL_GetEnvironmentVariable(env, v)) line += std::string(" ") + v + "=" + x;
        for (const char **a = sh ? sh_args : exe_args; *a; a++) line += std::string(" ") + *a;
        SDL_Log("%s", line.c_str());
        SDL_DestroyEnvironment(env);
        return true;
    }
    SDL_PropertiesID pr = SDL_CreateProperties();
    SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)(sh ? sh_args : exe_args));
    SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetStringProperty(pr, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, root.c_str());
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetBooleanProperty(pr, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);  // (it outlives the editor)
    SDL_Process *p = SDL_CreateProcessWithProperties(pr);
    SDL_DestroyProperties(pr);
    SDL_DestroyEnvironment(env);
    if (!p) { err = std::string("could not start the recomp: ") + SDL_GetError(); return false; }
    SDL_DestroyProcess(p);  // (background: nothing to wait for)
    return true;
}

}  // namespace ls
