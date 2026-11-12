#include "codec.h"

#include "../core/bytes.h"

#include <SDL3/SDL.h>
#include "lz4.h"
#include "miniz.h"  // (zlib-compatible: uncompress)

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ls {

Codec codec_trinity(int8_t v) {
    if (v == -1) return Codec::None;
    if (v == 1) return Codec::Zlib;
    if (v == 2) return Codec::Lz4;
    if (v >= 3 && v <= 7) return Codec::Oodle;
    return Codec::Unknown;
}

Codec codec_gfpak(uint16_t v) {
    if (v == 0) return Codec::None;
    if (v == 1) return Codec::Zlib;
    if (v == 2) return Codec::Lz4;
    if (v >= 3 && v <= 7) return Codec::Oodle;
    return Codec::Unknown;
}

const char *codec_name(Codec c) {
    switch (c) {
    case Codec::None: return "none";
    case Codec::Zlib: return "zlib";
    case Codec::Lz4: return "LZ4";
    case Codec::Oodle: return "Oodle";
    default: return "unknown";
    }
}

// OodleLZ_Decompress (oo2core 8 / 9): compBuf, compSize, rawBuf, rawLen, fuzzSafe, checkCRC, verbosity, decBufBase,
// decBufSize, fpCallback, callbackUserData, decoderMemory, decoderMemorySize, threadPhase
using OodleDecompress = long long (*)(const void *, long long, void *, long long, int, int, int, void *, long long, void *, void *,
                                      void *, long long, int);
static OodleDecompress g_oodle;

// the recomp's decode service (protocol: runtime/oodle_server.c in the Z-A recomp)
static SDL_Process *g_proc;
static SDL_IOStream *g_to, *g_from;
static std::mutex g_proc_lock;

static bool io_read(SDL_IOStream *s, void *p, size_t n) {
    uint8_t *b = (uint8_t *)p;
    while (n) {
        size_t r = SDL_ReadIO(s, b, n);
        if (!r) {
            if (SDL_GetIOStatus(s) == SDL_IO_STATUS_NOT_READY) { SDL_Delay(1); continue; }
            return false;
        }
        b += r, n -= r;
    }
    return true;
}

static bool io_write(SDL_IOStream *s, const void *p, size_t n) {  // (the pipe is non-blocking: partial writes)
    const uint8_t *b = (const uint8_t *)p;
    while (n) {
        size_t w = SDL_WriteIO(s, b, n);
        if (!w) {
            if (SDL_GetIOStatus(s) == SDL_IO_STATUS_NOT_READY) { SDL_Delay(1); continue; }
            return false;
        }
        b += w, n -= w;
    }
    return SDL_FlushIO(s);
}

static std::string g_proc_root, g_proc_exe;

// `<exe> extracted --oodle-server` in root: the process, its pipes; false + err when it can't decode
static SDL_Process *spawn_decoder(const std::string &root, const std::string &exe_in, SDL_IOStream *&to, SDL_IOStream *&from, std::string &err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string exe = exe_in;
    if (exe.empty())
        for (const char *rel : {"/build/lasrecomp", "/lasrecomp", "/ZARecomp.exe", "/PLARecomp.exe", "/build/lasrecomp.exe", "/lasrecomp.exe"})
            if (fs::exists(root + rel, ec)) { exe = root + rel; break; }
    if (exe.empty()) { err = "no recomp (build/lasrecomp) in " + root; return nullptr; }
    const char *args[] = {exe.c_str(), "extracted", "--oodle-server", nullptr};
    SDL_Environment *env = SDL_CreateEnvironment(true);
    SDL_SetEnvironmentVariable(env, "LARECOMP_DATA_ROOT", root.c_str(), true);
    SDL_PropertiesID pr = SDL_CreateProperties();
    SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetStringProperty(pr, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, root.c_str());
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, getenv("LS_DECODER_LOG") ? SDL_PROCESS_STDIO_INHERITED : SDL_PROCESS_STDIO_NULL);
    SDL_Process *p = SDL_CreateProcessWithProperties(pr);
    SDL_DestroyProperties(pr);
    SDL_DestroyEnvironment(env);
    if (!p) { err = std::string("could not start the recomp: ") + SDL_GetError(); return nullptr; }
    to = SDL_GetProcessInput(p);
    from = SDL_GetProcessOutput(p);
    int64_t ready = 0;
    if (!io_read(from, &ready, 8) || ready != 1) {
        err = ready == 0 ? "this recomp's game build has no known Oodle decoder (or its game files aren't set up yet)" : "the recomp's decoder did not start";
        SDL_KillProcess(p, true);
        SDL_DestroyProcess(p);
        return nullptr;
    }
    return p;
}

bool oodle_server_start(const std::string &root, std::string &err, const std::string &exe) {
    std::lock_guard<std::mutex> g(g_proc_lock);
    if (g_proc && g_proc_root == root) return true;
    if (g_proc) {  // (another game's recomp: closing its stdin ends it)
        SDL_DestroyProcess(g_proc);
        g_proc = nullptr;
    }
    g_proc = spawn_decoder(root, exe, g_to, g_from, err);
    if (!g_proc) return false;
    g_proc_root = root, g_proc_exe = exe;
    return true;
}

bool oodle_server_probe(const std::string &root, const std::string &exe, std::string &err) {
    SDL_IOStream *to = nullptr, *from = nullptr;
    SDL_Process *p = spawn_decoder(root, exe, to, from, err);
    if (!p) return false;
    SDL_KillProcess(p, false);
    SDL_WaitProcess(p, true, nullptr);
    SDL_DestroyProcess(p);
    return true;
}

// one request to the decoder (g_proc_lock held): false + err when it stopped (died: dead set)
static bool server_once(const uint8_t *in, size_t in_n, uint8_t *out, size_t out_n, std::string &err, bool &dead) {
    uint64_t hdr[2] = {in_n, out_n};
    int64_t r = 0;
    dead = false;
    auto stopped = [&](const char *what) {
        int code = 0;
        err = std::string("the recomp's decoder stopped ") + what;
        if (g_proc && SDL_WaitProcess(g_proc, false, &code)) err += " (exit code " + std::to_string(code) + ")", dead = true;
        return false;
    };
    if (!io_write(g_to, hdr, 16) || !io_write(g_to, in, in_n) || !io_read(g_from, &r, 8)) return stopped("answering");
    if (r != (int64_t)out_n) { err = "Oodle error " + std::to_string(r); if (r > 0) { Bytes skip(r); io_read(g_from, skip.data(), r); } return false; }
    if (io_read(g_from, out, out_n)) return true;
    return stopped("sending");
}

static bool server_decompress(const uint8_t *in, size_t in_n, uint8_t *out, size_t out_n, std::string &err) {
    std::lock_guard<std::mutex> g(g_proc_lock);
    bool dead = false;
    if (server_once(in, in_n, out, out_n, err, dead)) return true;
    if (!dead || g_proc_root.empty()) return false;
    // (the decoder process ended - something killed it: started again, the request sent once more)
    SDL_DestroyProcess(g_proc);
    std::string e2;
    g_proc = spawn_decoder(g_proc_root, g_proc_exe, g_to, g_from, e2);
    if (!g_proc) { err += "; not restarted: " + e2; return false; }
    return server_once(in, in_n, out, out_n, err, dead);
}

bool oodle_available() { return g_oodle != nullptr || g_proc != nullptr; }

bool oodle_load(const std::string &path, std::string &err) {
    std::vector<std::string> tries;
    if (!path.empty()) tries.push_back(path);
    else {
#ifdef _WIN32
        for (const char *n : {"oo2core_9_win64.dll", "oo2core_8_win64.dll"}) tries.push_back(n);
#else
        for (const char *n : {"./liboo2corelinux64.so.9", "./liboo2corelinux64.so.8", "./liboo2corelinux64.so"}) tries.push_back(n);
#endif
    }
    for (const std::string &t : tries) {
#ifdef _WIN32
        HMODULE m = LoadLibraryA(t.c_str());
        void *f = m ? (void *)GetProcAddress(m, "OodleLZ_Decompress") : nullptr;
#else
        void *m = dlopen(t.c_str(), RTLD_NOW | RTLD_LOCAL);
        void *f = m ? dlsym(m, "OodleLZ_Decompress") : nullptr;
#endif
        if (f) {
            g_oodle = (OodleDecompress)f;
            return true;
        }
    }
    err = path.empty() ? "no Oodle library found next to the program" : "could not load OodleLZ_Decompress from " + path;
    return false;
}

bool decompress(Codec c, const uint8_t *in, size_t in_n, uint8_t *out, size_t out_n, std::string &err) {
    switch (c) {
    case Codec::None:
        if (in_n < out_n) { err = "stored entry shorter than its size"; return false; }
        std::memcpy(out, in, out_n);
        return true;
    case Codec::Zlib: {
        uLongf n = (uLongf)out_n;
        int r = uncompress(out, &n, in, (uLong)in_n);
        if (r != Z_OK || n != out_n) { err = "zlib error " + std::to_string(r); return false; }
        return true;
    }
    case Codec::Lz4: {
        int r = LZ4_decompress_safe((const char *)in, (char *)out, (int)in_n, (int)out_n);
        if (r != (int)out_n) { err = "LZ4 error " + std::to_string(r); return false; }
        return true;
    }
    case Codec::Oodle: {
        if (!g_oodle && g_proc) return server_decompress(in, in_n, out, out_n, err);
        if (!g_oodle) { err = "Oodle-compressed: set the Z-A recomp folder (or an Oodle library) in Settings"; return false; }
        long long r = g_oodle(in, (long long)in_n, out, (long long)out_n, 1, 0, 0, nullptr, 0, nullptr, nullptr, nullptr, 0, 3);
        if (r != (long long)out_n) { err = "Oodle error " + std::to_string(r); return false; }
        return true;
    }
    default: err = "unknown compression"; return false;
    }
}

}  // namespace ls
