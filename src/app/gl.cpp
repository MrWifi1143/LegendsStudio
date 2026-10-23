#include "gl.h"

#include <SDL3/SDL.h>

#define LS_GL_DEFINE(type, name) type ls_##name;
LS_GL_FUNCS(LS_GL_DEFINE)
#undef LS_GL_DEFINE

namespace ls {

bool gl_load() {
    bool ok = true;
#define LS_GL_LOAD(type, name) ok &= (ls_##name = (type)SDL_GL_GetProcAddress(#name)) != nullptr;
    LS_GL_FUNCS(LS_GL_LOAD)
#undef LS_GL_LOAD
    return ok;
}

}  // namespace ls
