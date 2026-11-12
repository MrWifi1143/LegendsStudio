// The setup guide (File > Setup guide, and at the first start): what the editor needs and where to get it - the recomps
// (GitHub / GitLab releases), the user's own game dumps - then, per game, the recomp found on this computer (vfs/installs),
// its game files, whether it decodes Oodle for the editor, and its mods folder, each shown OK or missing and changeable.
#pragma once
#include <SDL3/SDL.h>

namespace ls {

struct Settings;

void setup_guide_open(const Settings &s);  // (shown, the computer scanned again)
bool setup_guide_shown();
// draws it while shown; true when Finish wrote the settings (the caller re-reads the mods, opens a game)
bool setup_guide_window(Settings &s, SDL_Window *win);

}  // namespace ls
