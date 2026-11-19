// The editor's look: fonts (a system UI font when there is one: Segoe UI on Windows, Noto Sans / DejaVu Sans on Linux,
// plus a monospace one for hex and the log), the colour themes, and small widgets shared by the panels.
#pragma once
#include <string>

#include "imgui.h"

namespace ls {

struct UiFonts {
    ImFont *body = nullptr, *mono = nullptr, *title = nullptr;
};

// (re)builds the font atlas at the scale; call before ImGui::NewFrame (the renderer's font texture is remade by the caller)
UiFonts ui_fonts(float scale);
void ui_theme(const std::string &theme, float scale);

ImVec4 ui_accent();
// a small coloured tag ("MDL", "TEX"...) on the current line
void ui_tag(const char *text, ImVec4 color);
// a toolbar button that shows pressed when on
bool ui_toggle(const char *label, bool on, const char *tip = nullptr);
void ui_tip(const char *tip);  // a tooltip for the last item
// a checklist line: a coloured mark and a label
void ui_check(bool ok, const char *label);
ImFont *ui_mono_font();  // (main.cpp: the monospace font of the atlas in use)

}  // namespace ls
