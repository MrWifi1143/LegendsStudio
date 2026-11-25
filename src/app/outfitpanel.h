// The Outfit Builder window (formats/outfits): the mod's new player clothes - each made from one of the game's items
// (picked by slot, with its name, colour and price shown), recoloured, renamed, priced, sold where its base is sold or
// owned from the start, optionally with a custom model - kept in mods/<mod>/outfits.ini and built into the mod.
#pragma once
#include <string>

#include "../vfs/game.h"

namespace ls {

void outfits_window(Game &g, bool *open);
void outfits_test(Game &g);  // (tests: LS_TEST_OUTFITS="<ini to copy in>|build" - the window's own load / build)

}  // namespace ls
