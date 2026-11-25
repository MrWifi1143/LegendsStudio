// The games' interface layouts (both games use Nintendo's nn::ui2d): a .arc (SARC) holds blyt/<name>.bflyt layouts
// (and anim/*.bflan, timg/*.bntx textures...). A layout is a tree of named panes - Pane (null) / Picture / TextBox /
// Window / Parts / Bounding / Capture / Alignment / Scissor - each with a translate, rotate, scale, size, alpha and a
// visibility flag. Read-only here: enough to find a pane's name for the recomps' game UI edits (mods/<name>/ui/
// <layout>.ini, Lua gameui.set - the recomps' docs/lua-api.md "Game UI").
//   Z-A: romfs ui/data/<group>/<name>.arc (Trinity file system); Arceus: bin/appli/<group>/bin/<name>.arc (loose).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct SarcEntry {
    std::string name;   // ("" when the archive keeps no names)
    uint32_t begin = 0, end = 0;  // (bytes of the archive)
};
// The entries of a SARC archive; false (err) when it isn't one
bool sarc_list(const Bytes &arc, std::vector<SarcEntry> &out, std::string &err);

struct UiPane {
    std::string kind;   // pan1 / pic1 / txt1 / wnd1 / prt1 / bnd1 / ali1 / scr1 ... (shown as Pane / Picture ...)
    std::string name;
    int depth = 0;
    float t[3] = {0, 0, 0}, r[3] = {0, 0, 0}, s[2] = {1, 1}, size[2] = {0, 0};
    uint8_t alpha = 255;
    bool visible = true;
    std::string part_of;  // (prt1: the layout it places)
};
struct UiLayout {
    std::string name;    // (the .bflyt's name, without blyt/ and .bflyt: what the recomps call the layout)
    float w = 0, h = 0;  // (its size, lyt1)
    std::vector<UiPane> panes;  // tree order (depth)
};
const char *ui_pane_type(const std::string &kind);  // "pic1" -> "Picture"
bool bflyt_read(const uint8_t *p, size_t n, UiLayout &out, std::string &err);
// Every layout of an archive
bool arc_layouts(const Bytes &arc, std::vector<UiLayout> &out, std::string &err);

}  // namespace ls
