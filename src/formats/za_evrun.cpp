// Playing a Z-A event in the editor (formats/za_evrun.h): Lua 5.4 (third_party/lua54, built in formats/lua54c.cpp
// inside namespace lua54) running the game's own event_ik chunk, the game's natives answered by stand-ins.
#include "za_evrun.h"

#include <limits.h>
#include <stdarg.h>
#include <stddef.h>

#include <cstring>

namespace lua54 {
#include "../../third_party/lua54/lua.h"
#include "../../third_party/lua54/lauxlib.h"
#include "../../third_party/lua54/lualib.h"
}  // namespace lua54

namespace ls {

using namespace lua54;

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
lua_helper = {createtable = function(narr, nrec) return {} end}
setmetatable(lua_helper, {__index = function() return function() return mock() end end})
setmetatable(_G, {__index = function(t, k)
    if type(k) == "string" and k:match("^[A-Z_]") then local m = mock(); rawset(t, k, m); return m end
end})
)LUA";

std::string str(lua_State *L, int i) {
    const char *s = lua_tostring(L, i);
    return s ? s : "";
}

}  // namespace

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
