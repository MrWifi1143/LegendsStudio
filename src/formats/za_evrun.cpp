// Playing a Z-A event in the editor (formats/za_evrun.h): Lua 5.4 (third_party/lua54, built in formats/lua54c.cpp
// inside namespace lua54) running the game's own event_ik chunk, the game's natives answered by stand-ins.
#include "za_evrun.h"

#include <limits.h>
#include <stdarg.h>
#include <stddef.h>

#include <cstdio>
#include <cstring>
#include <map>

namespace lua54 {
#include "../../third_party/lua54/lua.h"
#include "../../third_party/lua54/lauxlib.h"
#include "../../third_party/lua54/lualib.h"
}  // namespace lua54

namespace ls {

using namespace lua54;
using lua_State = lua54::lua_State;  // (not Lua 5.3's, formats/evrun.h)
using lua_Debug = lua54::lua_Debug;

namespace {

// ---- before the chunks run: the game's natives (lua_helper, the capitalised globals...) answer anything
const char *const kPrelude = R"LUA(
local Mock = {}
local function mock() return setmetatable({}, Mock) end
Mock.__index = function() return mock() end
Mock.__call = function() return mock() end
for _, op in ipairs({"__add", "__sub", "__mul", "__div", "__mod", "__pow", "__unm", "__idiv", "__band", "__bor", "__bxor", "__shl", "__shr", "__bnot"}) do
    Mock[op] = function() return 0 end
end
Mock.__concat = function(a, b) return tostring(a) .. tostring(b) end
Mock.__tostring = function() return "" end
Mock.__lt = function() return false end
Mock.__le = function() return false end
Mock.__len = function() return 0 end
__ls_mock = mock
package = {loaded = {}, path = "", cpath = ""}
require = function(n) return mock() end
lua_helper = {createtable = function(narr, nrec) return {} end}
setmetatable(lua_helper, {__index = function() return function() return mock() end end})
-- the game's natives (c<8 hex>.f<8 hex>): every function answers nothing
local Native = {__index = function() return function() return nil end end}
setmetatable(_G, {__index = function(t, k)
    if type(k) ~= "string" then return nil end
    if k:match("^c%x%x%x%x%x%x%x%x$") then local n = setmetatable({}, Native); rawset(t, k, n); return n end
    if k:match("^[A-Z_]") then local m = mock(); rawset(t, k, m); return m end
end})
)LUA";

// ---- playing (ZaEventRun): after both chunks, nothing answering nil fails (the natives' objects), the commands replaced
const char *const kNil = R"LUA(
local H = ...
local NilMeta = {__call = function() return nil end, __index = function() return nil end,
                 __concat = function(a, b) return tostring(a == nil and "" or a) .. tostring(b == nil and "" or b) end,
                 __lt = function() return false end, __le = function() return false end, __len = function() return 0 end}
for _, op in ipairs({"__add", "__sub", "__mul", "__div", "__mod", "__pow", "__unm", "__idiv", "__band", "__bor", "__bxor", "__shl", "__shr", "__bnot"}) do
    NilMeta[op] = function() return 0 end
end
debug.setmetatable(nil, NilMeta)
)LUA";

const char *const kInstall = R"LUA(
local H, evname, cls, labels = ...
local C = rawget(_G, "C0C062DE5AED06885")
if type(C) ~= "table" then error("main.blua has no command library (C0C062DE5AED06885)") end
local function id(n) return "S" .. H.hash(n) end
local function label(k) return labels[k] or k end
local yield = coroutine.yield
local budget, depth, idle = 0, 0, 0
local function frame_wait()  -- (one game frame; inside a game command waiting on the stand-ins: at most 3 seconds)
    if depth > 0 and budget > 0 then
        budget = budget - 1
        if budget == 0 then error("__ls_stuck", 0) end
    end
    idle = idle + 1  -- (the event's own loop waiting on something only the game answers: 20 seconds, then it ends)
    if idle > 600 then error("waited 20 seconds for something only the game does (the editor's stand-ins never answer)", 0) end
    yield()
end
local function wait(f, cap) local n = 0 while f() do idle = 0 yield() n = n + 1 if cap and n >= cap then break end end end
-- the frame time (0 until the game sets it: time-outs counted in it never ran out)
for _, c in ipairs({"CD28754E340F63A6C", "C0B6B8AD001243AFE"}) do
    local t = rawget(_G, c)
    if type(t) == "table" then t.S44460EB93267F798 = 1 / 30 end
end
-- an event's "wait until" (its own method: a condition and a time-out, 30 s by default): 3 seconds at most here
local B = rawget(_G, "C2D501656BC102CA2")
if type(B) == "table" and type(B.prototype) == "table" then
    B.prototype.F903489488FB9BA8D = function(self, cond, t)
        local n, most = 0, math.min(tonumber(t) or 30, 3) * 30
        while not cond() and n < most do n = n + 1 yield() end
    end
end
local function nm(o)
    if o == nil then return "" end
    if type(o) == "table" then return "" end
    return tostring(o)
end
local function secs(t) return math.max(1, math.floor((tonumber(t) or 0) * 30 + 0.5)) end
-- the framework's frame wait: one yield, a 30th of a second gone
local W = rawget(_G, "CC6FE82819C6E1D55")
if type(W) == "table" then W.S12F63EE47FFCB183 = function() frame_wait() return 1 / 30 end end
-- every command the editor doesn't do: the game's own code, noted; cut short when it waits too long
for k, f in next, C do
    if type(f) == "function" and type(k) == "string" and k:sub(1, 1) == "S" then
        local orig = f
        C[k] = function(...)
            if depth > 0 then return orig(...) end
            depth, budget = 1, 90
            local r = table.pack(pcall(orig, ...))
            depth = 0
            if not r[1] then
                local e = tostring(r[2])
                H.note((e:find("__ls_stuck", 1, true) and "(cut short) " or "(failed) ") .. label(k))
                return nil
            end
            H.note(label(k))
            return table.unpack(r, 2, r.n)
        end
    end
end
C.S12F63EE47FFCB183 = function() frame_wait() return 1 / 30 end
-- the ones the editor shows
local moved = {}
local function walking() for o in next, moved do if H.moving(o) then return true end end return false end
local function def(name, f) C[id(name)] = function(...) idle = 0 return f(...) end end
local function defid(k, f) C[k] = function(...) idle = 0 return f(...) end end
local where = {}  -- (where the editor put each one: the getters' answers)
local function place(o, x, y, z, a)
    where[nm(o)] = {tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0, tonumber(a) or (where[nm(o)] or {})[4] or 0}
    H.place(nm(o), tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0, tonumber(a))
end
local function v3(p) if type(p) == "table" then return tonumber(p[1]) or 0, tonumber(p[2]) or 0, tonumber(p[3]) or 0 end return 0, 0, 0 end
-- characters made by the event: a person (id, position, angle, look) / a Pokemon (id, position, angle, species, form...)
defid("SFE19B6F1B8686887", function(o, pos, ang, look)
    local x, y, z = v3(pos)
    where[nm(o)] = {x, y, z, tonumber(ang) or 0}
    H.create(nm(o), false, nm(look), x, y, z, tonumber(ang) or 0)
end)
defid("S0D43FC7826F5A0FA", function(o, pos, ang, species, form)
    local x, y, z = v3(pos)
    where[nm(o)] = {x, y, z, tonumber(ang) or 0}
    H.create(nm(o), true, "pm_" .. tostring(math.floor(tonumber(species) or 0)) .. "_" .. tostring(math.floor(tonumber(form) or 0)), x, y, z, tonumber(ang) or 0)
end)
def("FObj_Get_Pos", function(o) local w = where[nm(o)] if w then return {w[1], w[2], w[3]} end return {0, 0, 0} end)
def("FObj_Get_Angle", function(o) local w = where[nm(o)] return w and w[4] or 0 end)
def("FObj_Set_Pos_Ang", place)
def("FObj_Set_Pos_Ang_with_Reset", place)
def("FObj_Move_To_PosXYZ", function(o, x, y, z, speed)
    moved[nm(o)] = true
    where[nm(o)] = {tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0, (where[nm(o)] or {})[4] or 0}
    H.move(nm(o), tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0, (tonumber(speed) or 2) >= 2)
end)
C.S0958C602F426FF59 = function() wait(function() return walking() or H.camera_moving() end, 450) end  -- (waits for what's under way)
def("FObj_Set_Turn", function(o, a) H.turn(nm(o), tonumber(a) or 0) end)
def("FObj_Set_Turn_To_Obj", function(o, t) H.look_at(nm(o), nm(t)) end)
def("FObj_Set_Visibility", function(o, on) H.visible(nm(o), on and true or false) end)
local function cam(t, pos, ang)  -- (time, position, angles {pitch, yaw, roll} in degrees, field of view)
    if type(pos) ~= "table" or type(ang) ~= "table" then H.note("camera (no position)") return end
    local ex, ey, ez = v3(pos)
    local p, y = math.rad(tonumber(ang[1]) or 0), math.rad(tonumber(ang[2]) or 0)
    local fx, fy, fz = -math.sin(y) * math.cos(p), math.sin(p), -math.cos(y) * math.cos(p)
    H.camera(secs(t), ex, ey, ez, ex + fx * 4, ey + fy * 4, ez + fz * 4)
end
def("Camera_Move_Angle", cam)
defid("SE456EC5B145384AA", cam)  -- (its twin, as often used: the same arguments)
def("Wait_Camera", function() wait(H.camera_moving, 900) end)
def("Fade_In", function(c, t) H.fade(false, secs(t)) end)
def("Fade_Out", function(c, t) H.fade(true, secs(t)) end)
def("Wait_Fade", function() wait(H.fading, 300) end)
def("ShowMessage", function(kind, lab, file, who)
    H.say(nm(who), nm(lab), nm(file))
    wait(H.waiting)
end)
defid("S7871191F29A2B43F", function(kind, lab, file, who, a4, a5, during)  -- (a line, something done while it shows)
    H.say(nm(who), nm(lab), nm(file))
    if type(during) == "function" then pcall(during) end
    wait(H.waiting)
end)
def("HideMessageWindow", function() H.close_message() end)
def("ShowContextMenu", function(opts)  -- (a choice: its first option said, the first taken)
    local o = type(opts) == "table" and rawget(opts, 0)
    if o then H.say("", nm(o), "") wait(H.waiting) H.close_message() end
    return 0
end)
def("Wait_Time", function(t) for _ = 1, secs(t) do yield() end end)
-- the event, made as the game makes it
local ev
local F = rawget(_G, "CC02AF3675D71B096")
if type(F) == "table" and type(F[id("Create")]) == "function" then
    local ok, r = pcall(F[id("Create")], evname)
    if ok and type(r) == "table" then ev = r end
end
if not ev and cls ~= "" and type(rawget(_G, cls)) == "table" then ev = rawget(_G, cls).new() end
if type(ev) ~= "table" then error("the event " .. evname .. " wasn't made") end
local OnCreate, mainBody = "F" .. H.hash("OnCreate"), "F" .. H.hash("mainBody")
if type(ev[mainBody]) ~= "function" then error(evname .. " has no mainBody") end
return function()
    if type(ev[OnCreate]) == "function" then ev[OnCreate](ev) end
    ev[mainBody](ev)
end
)LUA";

std::string str(lua_State *L, int i) {
    const char *s = lua_tostring(L, i);
    return s ? s : "";
}

EvHost *host_of(lua_State *L) { return (EvHost *)lua_touserdata(L, lua_upvalueindex(1)); }
float num(lua_State *L, int i) {
    int ok = 0;
    lua_Number v = lua_tonumberx(L, i, &ok);
    return ok ? (float)v : 0.0f;
}
int h_place(lua_State *L) {
    float p[3] = {num(L, 2), num(L, 3), num(L, 4)};
    host_of(L)->place(str(L, 1), p, num(L, 5), !lua_isnoneornil(L, 5));
    return 0;
}
int h_move(lua_State *L) {
    float p[3] = {num(L, 2), num(L, 3), num(L, 4)};
    host_of(L)->move(str(L, 1), p, lua_toboolean(L, 5) != 0);
    return 0;
}
int h_moving(lua_State *L) { lua_pushboolean(L, host_of(L)->moving(str(L, 1))); return 1; }
int h_turn(lua_State *L) { host_of(L)->turn(str(L, 1), num(L, 2)); return 0; }
int h_look(lua_State *L) { host_of(L)->look_at(str(L, 1), str(L, 2)); return 0; }
int h_visible(lua_State *L) { host_of(L)->visible(str(L, 1), lua_toboolean(L, 2) != 0); return 0; }
int h_camera(lua_State *L) {
    float e[3] = {num(L, 2), num(L, 3), num(L, 4)}, t[3] = {num(L, 5), num(L, 6), num(L, 7)};
    host_of(L)->camera((int)luaL_optinteger(L, 1, 1), e, t);
    return 0;
}
int h_create(lua_State *L) {
    float p[3] = {num(L, 4), num(L, 5), num(L, 6)};
    host_of(L)->create(str(L, 1), lua_toboolean(L, 2) != 0, str(L, 3), p, num(L, 7));
    return 0;
}
int h_cammoving(lua_State *L) { lua_pushboolean(L, host_of(L)->camera_moving()); return 1; }
int h_say(lua_State *L) { host_of(L)->say_in(str(L, 1), str(L, 2), str(L, 3)); return 0; }
int h_waiting(lua_State *L) { lua_pushboolean(L, host_of(L)->waiting_for_key()); return 1; }
int h_close(lua_State *L) { host_of(L)->close_message(); return 0; }
int h_fade(lua_State *L) { host_of(L)->fade(lua_toboolean(L, 1) != 0, (int)luaL_optinteger(L, 2, 15)); return 0; }
int h_fading(lua_State *L) { lua_pushboolean(L, host_of(L)->fading()); return 1; }
int h_note(lua_State *L) { host_of(L)->note(str(L, 1)); return 0; }
int h_hash(lua_State *L) {  // (a name's id: FNV-1a 64 in upper-case hex)
    size_t n = 0;
    const char *p = luaL_checklstring(L, 1, &n);
    char b[24];
    std::snprintf(b, sizeof b, "%016llX", (unsigned long long)fnv1a64(p, n));
    lua_pushstring(L, b);
    return 1;
}

thread_local long g_steps;  // (instruction count hook: a frame running away)
void count_hook(lua_State *L, lua_Debug *) {
    if (++g_steps > 3000) luaL_error(L, "the script ran 300 million instructions without waiting for a frame");
}

}  // namespace

ZaEventRun::~ZaEventRun() {
    if (L_) lua_close(L_);
}

bool ZaEventRun::start(const Bytes &main_chunk, const Bytes &events_chunk, const std::string &event, const std::string &cls,
                       EvHost *host, std::string &err, const std::map<std::string, std::string> *names) {
    if (L_) lua_close(L_), L_ = co_ = nullptr;
    done_ = false, frames_ = 0, err_.clear();
    L_ = luaL_newstate();
    if (!L_) { err = "out of memory"; return false; }
    static const luaL_Reg libs[] = {{"_G", luaopen_base}, {LUA_COLIBNAME, luaopen_coroutine}, {LUA_TABLIBNAME, luaopen_table},
                                    {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8},
                                    {LUA_DBLIBNAME, luaopen_debug}};
    for (const luaL_Reg &l : libs) luaL_requiref(L_, l.name, l.func, 1), lua_pop(L_, 1);
    lua_newtable(L_);
    static const luaL_Reg hf[] = {{"place", h_place}, {"move", h_move}, {"moving", h_moving}, {"turn", h_turn}, {"look_at", h_look},
                                  {"visible", h_visible}, {"camera", h_camera}, {"camera_moving", h_cammoving}, {"say", h_say},
                                  {"waiting", h_waiting}, {"close_message", h_close}, {"fade", h_fade}, {"fading", h_fading}, {"note", h_note},
                                  {"create", h_create}};
    for (const luaL_Reg &f : hf) lua_pushlightuserdata(L_, host), lua_pushcclosure(L_, f.func, 1), lua_setfield(L_, -2, f.name);
    lua_pushcfunction(L_, h_hash), lua_setfield(L_, -2, "hash");
    int H = lua_gettop(L_);
    auto fail = [&](const char *what) {
        err = std::string(what) + ": " + str(L_, -1);
        lua_close(L_), L_ = nullptr;
        return false;
    };
    auto run = [&](const char *name, const char *code, size_t n, const char *mode, int nargs) {
        if (luaL_loadbufferx(L_, code, n, name, mode) != LUA_OK) return false;
        if (nargs) lua_insert(L_, -1 - nargs);
        return lua_pcall(L_, nargs, 1, 0) == LUA_OK;
    };
    if (!run("=prelude", kPrelude, std::strlen(kPrelude), "t", 0)) return fail("prelude");
    lua_pop(L_, 1);
    if (!run("=main", (const char *)main_chunk.data(), main_chunk.size(), "b", 0)) return fail("main.blua");
    lua_pop(L_, 1);
    if (!run("=event_ik", (const char *)events_chunk.data(), events_chunk.size(), "b", 0)) return fail("event_ik.blua");
    lua_pop(L_, 1);
    lua_pushvalue(L_, H);
    if (!run("=nil", kNil, std::strlen(kNil), "t", 1)) return fail("setup");
    lua_pop(L_, 1);
    lua_pushvalue(L_, H);
    lua_pushstring(L_, event.c_str());
    lua_pushstring(L_, cls.c_str());
    lua_newtable(L_);  // (the commands' names, for the notes)
    if (names)
        for (auto &[id, n] : *names)
            if (id.size() == 17 && id[0] == 'S') {
                size_t dot = n.rfind('.');
                lua_pushstring(L_, (dot == std::string::npos ? n : n.substr(dot + 1)).c_str()), lua_setfield(L_, -2, id.c_str());
            }
    if (!run("=install", kInstall, std::strlen(kInstall), "t", 4)) return fail("install");
    co_ = lua_newthread(L_);
    lua_pushvalue(L_, -2);
    lua_xmove(L_, co_, 1);
    lua_setfield(L_, LUA_REGISTRYINDEX, "ls_event_thread");
    lua_sethook(co_, count_hook, LUA_MASKCOUNT, 100000);
    return true;
}

bool ZaEventRun::frame() {
    if (!co_ || done_) return false;
    g_steps = 0;
    int nres = 0;
    int st = lua_resume(co_, L_, 0, &nres);
    if (st == LUA_YIELD) { frames_++; lua_settop(co_, 0); return true; }
    done_ = true;
    if (st != LUA_OK && err_.empty()) err_ = str(co_, -1);
    return false;
}

std::string za_ev_probe(const Bytes &main_chunk, const Bytes &events_chunk) {
    std::string out;
    lua_State *L = luaL_newstate();
    if (!L) return "no memory";
    static const luaL_Reg libs[] = {{"_G", luaopen_base}, {LUA_COLIBNAME, luaopen_coroutine}, {LUA_TABLIBNAME, luaopen_table},
                                    {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8},
                                    {LUA_DBLIBNAME, luaopen_debug}};  // (no io / os / package)
    for (const luaL_Reg &l : libs) luaL_requiref(L, l.name, l.func, 1), lua_pop(L, 1);
    auto run = [&](const char *what, const Bytes &code, bool binary) -> bool {
        if (luaL_loadbufferx(L, (const char *)code.data(), code.size(), what, binary ? "b" : "t") != LUA_OK ||
            lua_pcall(L, 0, 1, 0) != LUA_OK) {
            out += std::string(what) + ": " + str(L, -1) + "\n";
            lua_pop(L, 1);
            return false;
        }
        return true;
    };
    Bytes pre(kPrelude, kPrelude + std::strlen(kPrelude));
    if (!run("=prelude", pre, false)) { lua_close(L); return out; }
    lua_pop(L, 1);
    for (int k = 0; k < 2; k++) {
        const char *what = k ? "=event_ik" : "=main";
        if (!run(what, k ? events_chunk : main_chunk, true)) continue;
        out += std::string(what + 1) + " returned " + luaL_typename(L, -1) + "\n";
        if (lua_istable(L, -1)) {
            int n = 0;
            lua_pushnil(L);
            while (lua_next(L, -2) && n < 60) {
                out += "  " + std::string(lua_type(L, -2) == LUA_TSTRING ? str(L, -2) : luaL_typename(L, -2)) + ": " + luaL_typename(L, -1);
                if (lua_istable(L, -1)) {  // (one level more)
                    int m = 0;
                    std::string sub;
                    lua_pushnil(L);
                    while (lua_next(L, -2)) {
                        if (m++ < 12 && lua_type(L, -2) == LUA_TSTRING) sub += " " + str(L, -2);
                        lua_pop(L, 1);
                    }
                    out += " {" + std::to_string(m) + ":" + sub + "}";
                }
                out += "\n";
                lua_pop(L, 1), n++;
            }
        }
        lua_setglobal(L, k ? "__ls_events" : "__ls_main");
    }
    lua_close(L);
    return out;
}

}  // namespace ls
