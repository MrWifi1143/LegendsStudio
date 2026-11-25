// The Game UI panel (read-only, formats/bflyt): every interface layout in the game's .arc archives and its panes - their
// names, types, places and sizes - to find what to name in a mod's ui/<layout>.ini or a script's gameui.set (the recomps'
// docs/lua-api.md "Game UI"). Editing them here: later.
#pragma once
#include "../vfs/game.h"

namespace ls {

void gameui_window(Game &g);

}  // namespace ls
