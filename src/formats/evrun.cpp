#include "evrun.h"

#include <cstring>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace ls {

namespace {

// ---- the stand-ins, before the script's chunk runs (Lua): the game's natives answer anything; FnvHash64 keeps names
const char *const kPrelude = R"LUA(
local H = ...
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

local Hash = {}
Hash.__index = function() return function() return mock() end end
Hash.__eq = function(a, b) return rawget(a, "__ls_name") ~= nil and rawget(a, "__ls_name") == rawget(b, "__ls_name") end
Hash.__tostring = function(h) return rawget(h, "__ls_name") end
local function hash(s)
    if type(s) == "table" and rawget(s, "__ls_name") then return s end
    return setmetatable({__ls_name = tostring(s == nil and "" or s)}, Hash)
end
FnvHash64 = setmetatable({new = hash, GetEmptyString = function() return hash("") end}, {__index = function() return function() return mock() end end})

-- the script's own error handling (pcall around the event) reports to the editor too
local real_pcall = pcall
pcall = function(f, ...)
    local r = table.pack(xpcall(f, function(e) H.error(tostring(e) .. "\n" .. debug.traceback()) return e end, ...))
    return table.unpack(r, 1, r.n)
end

-- a native answering nothing, then called or indexed: nothing (counted), not an error that ends the event
local NilMeta = {__call = function() H.note("(a call to nothing)") return nil end, __index = function() return nil end,
                 __concat = function(a, b) return tostring(a == nil and "" or a) .. tostring(b == nil and "" or b) end,
                 __lt = function() return false end, __le = function() return false end, __len = function() return 0 end}
for _, op in ipairs({"__add", "__sub", "__mul", "__div", "__mod", "__pow", "__unm", "__idiv", "__band", "__bor", "__bxor", "__shl", "__shr", "__bnot"}) do
    NilMeta[op] = function() H.note("(arithmetic on nothing)") return 0 end
end
debug.setmetatable(nil, NilMeta)

-- the game's field isn't there: the events' field setup and clean-up (waits for the player to land...) are skipped
Utility = setmetatable({ExistsField = function() return false end}, {__index = function() return function() return __ls_mock() end end})

-- any other native (a capitalised global the game provides): a stand-in
setmetatable(_G, {__index = function(t, k)
    if type(k) == "string" and k:match("^[A-Z]") then local m = mock(); rawset(t, k, m); return m end
end})
)LUA";

// ---- after it: the command classes found through ScriptCall's upvalues, replaced; returns the event's coroutine body
const char *const kInstall = R"LUA(
local exports, cls, H = ...
local sc = exports and exports.system and exports.system.EventScriptMain and exports.system.EventScriptMain.ScriptCall
if type(sc) ~= "function" then error("the script has no system.EventScriptMain.ScriptCall") end
local seen, pkgs = {}, {}
local function visit(v, d)
    if d > 5 or seen[v] then return end
    seen[v] = true
    if type(v) == "table" then
        if rawget(v, "FieldObjectCommand") or rawget(v, "PlannerCommandUtility") or rawget(v, "CameraCommand") or rawget(v, "Utility") then pkgs[#pkgs + 1] = v end
        for _, x in next, v do if type(x) == "table" or type(x) == "function" then visit(x, d + 1) end end
    elseif type(v) == "function" then
        for i = 1, 255 do
            local n, x = debug.getupvalue(v, i)
            if n == nil then break end
            if type(x) == "table" or type(x) == "function" then visit(x, d + 1) end
        end
    end
end
visit(sc, 0)
local function nm(h)
    if type(h) == "table" then return rawget(h, "__ls_name") or "" end
    if h == nil then return "" end
    return tostring(h)
end
local function wait(f) while f() do coroutine.yield() end end
local cmd = {}
for _, P in ipairs(pkgs) do
    for cname, c in next, P do
        if type(cname) == "string" and cname:match("Command$") and type(c) == "table" then
            cmd[cname] = c
            for fname, f in next, c do  -- (the boundary to the game: each one a no-op the editor lists)
                if type(f) == "function" and fname ~= "new" and fname ~= "super" then
                    local label = cname .. "." .. fname
                    if fname:match("^%a*Get") or fname:match("^Get") then  -- (a getter: something to go on with)
                        c[fname] = function() H.note(label) return __ls_mock() end
                    else
                        c[fname] = function() H.note(label) end
                    end
                end
            end
        end
    end
end
for _, P in ipairs(pkgs) do  -- (the game's field isn't there: the events' field setup and clean-up are skipped)
    local u = rawget(P, "Utility")
    if type(u) == "table" then u.ExistsField = function() return false end end
end
local function n3(x, y, z)  -- (three numbers, or a vector given as one: .x .y .z)
    if type(x) == "table" then return tonumber(rawget(x, "x")) or 0, tonumber(rawget(x, "y")) or 0, tonumber(rawget(x, "z")) or 0 end
    return tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0
end
local F, C, M, Fd, S = cmd.FieldObjectCommand or {}, cmd.CameraCommand or {}, cmd.MessageCommand or {}, cmd.FadeCommand or {}, cmd.SoundCommand or {}
F.FObjSetPosAng = function(o, x, z, ang, y) H.place(nm(o), x or 0, y or 0, z or 0, ang) end
F.FObjSetPos = function(o, x, z, y) H.place(nm(o), x or 0, y or 0, z or 0, nil) end
F.FObjSetAng = function(o, ang) H.turn(nm(o), ang or 0) end
F.FObjMove = function(o, x, z, y, run) H.move(nm(o), x or 0, y or 0, z or 0, run and true or false) end
F.FObjMoveWait = function(o) wait(function() return H.moving(nm(o)) end) end
F.FObjSetVisible = function(o, v) H.visible(nm(o), v and true or false) end
F.FObjCreateNPC = function(x, y, z, ang, id, model) H.create(nm(id), false, nm(model), x or 0, y or 0, z or 0, ang or 0) end
F.FObjCreateNPCPokemon = function(x, y, z, ang, id, model) H.create(nm(id), true, nm(model), x or 0, y or 0, z or 0, ang or 0) end
F.FObjCreateWait = function() end
F.FObjIsAllCreated = function() return true end
F.FObjStreamLoadWait = function() end
F.FObjDelete = function(o) H.remove(nm(o)) end
F.FObjLookAt = function(o, t) H.look_at(nm(o), nm(t)) end
C.EvCameraMove = function(frames, ex, ey, ez, tx, ty, tz)
    if type(ex) == "table" then  -- (vectors: eye, target)
        local e1, e2, e3 = n3(ex); local t1, t2, t3 = n3(ey)
        if e1 == 0 and e2 == 0 and e3 == 0 then H.note("CameraCommand.EvCameraMove (to the field camera)") return end
        H.camera(tonumber(frames) or 1, e1, e2, e3, t1, t2, t3) return
    end
    local e1, e2, e3 = n3(ex, ey, ez)  -- (a call mid-list gives one value: each first)
    local t1, t2, t3 = n3(tx, ty, tz)
    H.camera(tonumber(frames) or 1, e1, e2, e3, t1, t2, t3)
end
C.EvCameraMoveWait = function() wait(H.camera_moving) end
C.EvCameraEnd = function() H.camera_end() end
M.ChrMsg = function(who, label) H.say(nm(who), nm(label)); wait(H.waiting) end
M.SysMsg = function(label) H.say("", nm(label)); wait(H.waiting) end
M.Msg = function(label) H.say("", nm(label)); wait(H.waiting) end
M.MsgKeyWait = function() wait(H.waiting) end
M.MsgClose = function() H.close_message() end
Fd.FadeIn = function(t, frames) H.fade(false, frames or 15) end
Fd.FadeOut = function(t, frames) H.fade(true, frames or 15) end
Fd.FadeWait = function() wait(H.fading) end
-- the handle the game gives an event: not skipping, no target
local handle = setmetatable({IsSkip = function() return false end, GetTargetID = function() return 0 end}, {__index = function() return function() return __ls_mock() end end})
return function() return sc(cls, "main", handle) end
)LUA";

EvHost *host_of(lua_State *L) { return (EvHost *)lua_touserdata(L, lua_upvalueindex(1)); }
std::string str(lua_State *L, int i) { const char *s = lua_tostring(L, i); return s ? s : ""; }
float num(lua_State *L, int i) {  // (anything but a number: 0)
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
int h_create(lua_State *L) {
    float p[3] = {num(L, 4), num(L, 5), num(L, 6)};
    host_of(L)->create(str(L, 1), lua_toboolean(L, 2) != 0, str(L, 3), p, num(L, 7));
    return 0;
}
int h_remove(lua_State *L) { host_of(L)->remove(str(L, 1)); return 0; }
int h_camera(lua_State *L) {
    float e[3] = {num(L, 2), num(L, 3), num(L, 4)}, t[3] = {num(L, 5), num(L, 6), num(L, 7)};
    host_of(L)->camera((int)luaL_optinteger(L, 1, 1), e, t);
    return 0;
}
int h_cammoving(lua_State *L) { lua_pushboolean(L, host_of(L)->camera_moving()); return 1; }
int h_camend(lua_State *L) { host_of(L)->camera_end(); return 0; }
int h_say(lua_State *L) { host_of(L)->say(str(L, 1), str(L, 2)); return 0; }
int h_waiting(lua_State *L) { lua_pushboolean(L, host_of(L)->waiting_for_key()); return 1; }
int h_close(lua_State *L) { host_of(L)->close_message(); return 0; }
int h_fade(lua_State *L) { host_of(L)->fade(lua_toboolean(L, 1) != 0, (int)luaL_optinteger(L, 2, 15)); return 0; }
int h_fading(lua_State *L) { lua_pushboolean(L, host_of(L)->fading()); return 1; }
int h_note(lua_State *L) { host_of(L)->note(str(L, 1)); return 0; }
int h_error(lua_State *L) {
    std::string *e = (std::string *)lua_touserdata(L, lua_upvalueindex(2));
    if (e->empty()) *e = str(L, 1);
    return 0;
}

}  // namespace

EventRun::~EventRun() {
    if (L_) lua_close(L_);
}

bool EventRun::start(const Bytes &code, const std::string &name, EvHost *host, std::string &err) {
    if (L_) lua_close(L_), L_ = co_ = nullptr;
    done_ = false, frames_ = 0, err_.clear();
    L_ = luaL_newstate();
    if (!L_) { err = "out of memory"; return false; }
    static const luaL_Reg libs[] = {{"_G", luaopen_base}, {LUA_COLIBNAME, luaopen_coroutine}, {LUA_TABLIBNAME, luaopen_table},
                                    {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8},
                                    {LUA_DBLIBNAME, luaopen_debug}};  // (no io / os / package: the script needs none)
    for (const luaL_Reg &l : libs) luaL_requiref(L_, l.name, l.func, 1), lua_pop(L_, 1);
    // the host's functions, as table H
    lua_newtable(L_);
    static const luaL_Reg hf[] = {{"place", h_place}, {"move", h_move}, {"moving", h_moving}, {"turn", h_turn}, {"look_at", h_look},
                                  {"visible", h_visible}, {"create", h_create}, {"remove", h_remove}, {"camera", h_camera},
                                  {"camera_moving", h_cammoving}, {"camera_end", h_camend}, {"say", h_say}, {"waiting", h_waiting},
                                  {"close_message", h_close}, {"fade", h_fade}, {"fading", h_fading}, {"note", h_note}};
    for (const luaL_Reg &f : hf) lua_pushlightuserdata(L_, host), lua_pushcclosure(L_, f.func, 1), lua_setfield(L_, -2, f.name);
    lua_pushlightuserdata(L_, host), lua_pushlightuserdata(L_, &err_), lua_pushcclosure(L_, h_error, 2), lua_setfield(L_, -2, "error");
    int H = lua_gettop(L_);
    auto fail = [&](const char *what) {
        err = std::string(what) + ": " + str(L_, -1);
        lua_close(L_), L_ = nullptr;
        return false;
    };
    if (luaL_loadbufferx(L_, kPrelude, std::strlen(kPrelude), "=prelude", "t") != LUA_OK) return fail("prelude");
    lua_pushvalue(L_, H);
    if (lua_pcall(L_, 1, 0, 0) != LUA_OK) return fail("prelude");
    if (luaL_loadbufferx(L_, (const char *)code.data(), code.size(), ("=" + name).c_str(), "b") != LUA_OK) return fail("the script");
    if (lua_pcall(L_, 0, 1, 0) != LUA_OK) return fail("the script's setup");
    int exports = lua_gettop(L_);
    if (luaL_loadbufferx(L_, kInstall, std::strlen(kInstall), "=install", "t") != LUA_OK) return fail("install");
    lua_pushvalue(L_, exports);
    std::string cls = name;
    if (!cls.empty()) cls[0] = (char)std::toupper((unsigned char)cls[0]);
    lua_pushstring(L_, cls.c_str());
    lua_pushvalue(L_, H);
    if (lua_pcall(L_, 3, 1, 0) != LUA_OK) return fail("install");
    co_ = lua_newthread(L_);
    lua_pushvalue(L_, -2);  // (the body function, into the thread)
    lua_xmove(L_, co_, 1);
    lua_setfield(L_, LUA_REGISTRYINDEX, "ls_event_thread");  // (kept from the collector)
    return true;
}

bool EventRun::frame() {
    if (!co_ || done_) return false;
    int st = lua_resume(co_, L_, 0);
    if (st == LUA_YIELD) { frames_++; lua_settop(co_, 0); return true; }
    done_ = true;
    if (st != LUA_OK && err_.empty()) err_ = str(co_, -1);
    return false;
}

}  // namespace ls
