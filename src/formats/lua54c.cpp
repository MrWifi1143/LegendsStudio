// Lua 5.4's compiler (third_party/lua54, MIT): its core built here as one C++ unit inside namespace lua54, so its names
// don't meet Lua 5.3's (third_party/lua, C) - as Lua's own onelua.c builds it, every internal function static.
#include "../../third_party/lua54/lprefix.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>

#include "lua54c.h"

namespace lua54 {

#define LUA_CORE
#define LUA_LIB
#define ltable_c
#define lvm_c
#include "../../third_party/lua54/luaconf.h"

#undef LUAI_FUNC
#undef LUAI_DDEC
#undef LUAI_DDEF
#define LUAI_FUNC static
#define LUAI_DDEC(def) /* empty */
#define LUAI_DDEF static

#include "../../third_party/lua54/lzio.c"
#include "../../third_party/lua54/lctype.c"
#include "../../third_party/lua54/lopcodes.c"
#include "../../third_party/lua54/lmem.c"
#include "../../third_party/lua54/lundump.c"
#include "../../third_party/lua54/ldump.c"
#include "../../third_party/lua54/lstate.c"
#include "../../third_party/lua54/lgc.c"
#include "../../third_party/lua54/llex.c"
#include "../../third_party/lua54/lcode.c"
#include "../../third_party/lua54/lparser.c"
#include "../../third_party/lua54/ldebug.c"
#include "../../third_party/lua54/lfunc.c"
#include "../../third_party/lua54/lobject.c"
#include "../../third_party/lua54/ltm.c"
#include "../../third_party/lua54/lstring.c"
#include "../../third_party/lua54/ltable.c"
#include "../../third_party/lua54/ldo.c"
#include "../../third_party/lua54/lvm.c"
#include "../../third_party/lua54/lapi.c"
#include "../../third_party/lua54/lauxlib.c"
// (the standard libraries an event script needs to run in the editor - formats/za_evrun; no io / os / package)
#include "../../third_party/lua54/lbaselib.c"
#include "../../third_party/lua54/lcorolib.c"
#include "../../third_party/lua54/ldblib.c"
#include "../../third_party/lua54/lmathlib.c"
#include "../../third_party/lua54/lstrlib.c"
#include "../../third_party/lua54/ltablib.c"
#include "../../third_party/lua54/lutf8lib.c"

}  // namespace lua54

namespace ls {

bool lua54_compile(const std::string &source, const std::string &name, Bytes &out, std::string &err, bool strip) {
    using namespace lua54;
    lua_State *L = luaL_newstate();
    if (!L) { err = "no memory for Lua"; return false; }
    bool ok = luaL_loadbufferx(L, source.data(), source.size(), ("=" + name).c_str(), "t") == LUA_OK;
    if (!ok) err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "doesn't compile";
    else {
        out.clear();
        lua_dump(L, [](lua_State *, const void *p, size_t n, void *ud) {
            Bytes &o = *static_cast<Bytes *>(ud);
            o.insert(o.end(), static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n);
            return 0;
        }, &out, strip ? 1 : 0);
    }
    lua_close(L);
    return ok;
}

}  // namespace ls
