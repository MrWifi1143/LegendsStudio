#include "ui.h"

#include <cstdio>
#include <filesystem>

namespace ls {

static const char *first_existing(std::initializer_list<const char *> paths) {
    std::error_code ec;
    for (const char *p : paths)
        if (std::filesystem::exists(p, ec)) return p;
    return nullptr;
}

UiFonts ui_fonts(float scale) {
    ImGuiIO &io = ImGui::GetIO();
    io.Fonts->Clear();
    UiFonts f;
    float size = 16.0f * scale;
#ifdef _WIN32
    const char *body = first_existing({"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf"});
    const char *bold = first_existing({"C:/Windows/Fonts/segoeuib.ttf", "C:/Windows/Fonts/arialbd.ttf"});
    const char *mono = first_existing({"C:/Windows/Fonts/consola.ttf", "C:/Windows/Fonts/cour.ttf"});
#else
    const char *body = first_existing({"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                                       "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                       "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"});
    const char *bold = first_existing({"/usr/share/fonts/noto/NotoSans-SemiBold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
                                       "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                                       "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"});
    const char *mono = first_existing({"/usr/share/fonts/noto/NotoSansMono-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
                                       "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                                       "/usr/share/fonts/liberation/LiberationMono-Regular.ttf"});
#endif
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0100, 0x017F, 0x2010, 0x205E, 0x2190, 0x21FF, 0x2500, 0x25FF, 0};
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    if (body) f.body = io.Fonts->AddFontFromFileTTF(body, size, &cfg, ranges);
    if (f.body) {  // (Japanese merged in from a system font when there is one: the games' data names things in it)
#ifdef _WIN32
        const char *cjk = first_existing({"C:/Windows/Fonts/meiryo.ttc", "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/msgothic.ttc"});
#else
        const char *cjk = first_existing({"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                                          "/usr/share/fonts/adobe-source-han-sans/SourceHanSans-Regular.ttc"});
#endif
        if (cjk) {
            ImFontConfig m;
            m.MergeMode = true, m.OversampleH = 1, m.PixelSnapH = true;
            io.Fonts->AddFontFromFileTTF(cjk, size, &m, io.Fonts->GetGlyphRangesJapanese());
        }
    }
    if (!f.body) {
        ImFontConfig d;
        d.SizePixels = 13.0f * scale;
        f.body = io.Fonts->AddFontDefault(&d);
    }
    if (mono) f.mono = io.Fonts->AddFontFromFileTTF(mono, 14.0f * scale, &cfg, ranges);
    if (!f.mono) f.mono = f.body;
    if (bold) f.title = io.Fonts->AddFontFromFileTTF(bold, 24.0f * scale, &cfg, ranges);
    if (!f.title) f.title = f.body;
    io.FontDefault = f.body;
    return f;
}

static ImVec4 g_accent = ImVec4(0.30f, 0.62f, 0.95f, 1.0f);
ImVec4 ui_accent() { return g_accent; }

void ui_theme(const std::string &theme, float scale) {
    ImGuiStyle &s = ImGui::GetStyle();
    s = ImGuiStyle();
    if (theme == "classic") {
        ImGui::StyleColorsDark();
        g_accent = ImVec4(0.26f, 0.59f, 0.98f, 1);
        s.ScaleAllSizes(scale);
        return;
    }
    bool light = theme == "light";
    if (light) ImGui::StyleColorsLight();
    else ImGui::StyleColorsDark();
    s.WindowRounding = 6, s.ChildRounding = 4, s.FrameRounding = 4, s.PopupRounding = 5, s.ScrollbarRounding = 6;
    s.GrabRounding = 4, s.TabRounding = 5, s.WindowBorderSize = 1, s.FrameBorderSize = 0, s.TabBorderSize = 0;
    s.WindowPadding = ImVec2(10, 9), s.FramePadding = ImVec2(8, 4), s.ItemSpacing = ImVec2(8, 6), s.ItemInnerSpacing = ImVec2(6, 4);
    s.IndentSpacing = 16, s.ScrollbarSize = 13, s.GrabMinSize = 10, s.WindowTitleAlign = ImVec2(0.02f, 0.5f);
    s.DockingSeparatorSize = 3;
    ImVec4 *c = s.Colors;
    auto rgb = [](int r, int g, int b, float a = 1) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); };
    if (!light) {
        g_accent = rgb(77, 158, 242);
        ImVec4 bg = rgb(24, 26, 31), panel = rgb(30, 33, 39), frame = rgb(40, 44, 52), hover = rgb(52, 58, 69), act = rgb(62, 70, 84);
        c[ImGuiCol_Text] = rgb(222, 226, 232);
        c[ImGuiCol_TextDisabled] = rgb(128, 136, 150);
        c[ImGuiCol_WindowBg] = panel;
        c[ImGuiCol_ChildBg] = rgb(0, 0, 0, 0);
        c[ImGuiCol_PopupBg] = rgb(32, 35, 42, 0.98f);
        c[ImGuiCol_Border] = rgb(48, 53, 63);
        c[ImGuiCol_FrameBg] = frame;
        c[ImGuiCol_FrameBgHovered] = hover;
        c[ImGuiCol_FrameBgActive] = act;
        c[ImGuiCol_TitleBg] = bg;
        c[ImGuiCol_TitleBgActive] = bg;
        c[ImGuiCol_TitleBgCollapsed] = bg;
        c[ImGuiCol_MenuBarBg] = bg;
        c[ImGuiCol_ScrollbarBg] = rgb(0, 0, 0, 0);
        c[ImGuiCol_ScrollbarGrab] = rgb(58, 64, 76);
        c[ImGuiCol_ScrollbarGrabHovered] = rgb(72, 80, 95);
        c[ImGuiCol_ScrollbarGrabActive] = rgb(86, 96, 114);
        c[ImGuiCol_CheckMark] = g_accent;
        c[ImGuiCol_SliderGrab] = g_accent;
        c[ImGuiCol_SliderGrabActive] = rgb(120, 182, 250);
        c[ImGuiCol_Button] = frame;
        c[ImGuiCol_ButtonHovered] = hover;
        c[ImGuiCol_ButtonActive] = rgb(46, 104, 170);
        c[ImGuiCol_Header] = rgb(45, 72, 110);
        c[ImGuiCol_HeaderHovered] = rgb(52, 84, 128);
        c[ImGuiCol_HeaderActive] = rgb(58, 96, 146);
        c[ImGuiCol_Separator] = rgb(48, 53, 63);
        c[ImGuiCol_SeparatorHovered] = g_accent;
        c[ImGuiCol_SeparatorActive] = g_accent;
        c[ImGuiCol_ResizeGrip] = rgb(0, 0, 0, 0);
        c[ImGuiCol_ResizeGripHovered] = g_accent;
        c[ImGuiCol_ResizeGripActive] = g_accent;
        c[ImGuiCol_Tab] = bg;
        c[ImGuiCol_TabHovered] = hover;
        c[ImGuiCol_TabSelected] = panel;
        c[ImGuiCol_TabSelectedOverline] = g_accent;
        c[ImGuiCol_TabDimmed] = bg;
        c[ImGuiCol_TabDimmedSelected] = panel;
        c[ImGuiCol_TabDimmedSelectedOverline] = rgb(60, 66, 78);
        c[ImGuiCol_DockingPreview] = ImVec4(g_accent.x, g_accent.y, g_accent.z, 0.5f);
        c[ImGuiCol_DockingEmptyBg] = bg;
        c[ImGuiCol_TableHeaderBg] = rgb(36, 40, 48);
        c[ImGuiCol_TableBorderStrong] = rgb(48, 53, 63);
        c[ImGuiCol_TableBorderLight] = rgb(40, 44, 52);
        c[ImGuiCol_TableRowBgAlt] = rgb(255, 255, 255, 0.025f);
        c[ImGuiCol_TextSelectedBg] = rgb(77, 158, 242, 0.35f);
        c[ImGuiCol_NavCursor] = g_accent;
    } else {
        g_accent = rgb(30, 112, 210);
        c[ImGuiCol_WindowBg] = rgb(246, 247, 249);
        c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_MenuBarBg] = rgb(232, 234, 238);
        c[ImGuiCol_FrameBg] = rgb(228, 231, 236);
        c[ImGuiCol_Header] = rgb(196, 218, 245);
        c[ImGuiCol_HeaderHovered] = rgb(180, 206, 240);
        c[ImGuiCol_Button] = rgb(226, 229, 235);
        c[ImGuiCol_ButtonHovered] = rgb(206, 216, 232);
        c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = g_accent;
        c[ImGuiCol_TabSelectedOverline] = g_accent;
    }
    s.ScaleAllSizes(scale);
}

void ui_tag(const char *text, ImVec4 col) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos(), ts = ImGui::CalcTextSize(text);
    float padx = 4, h = ImGui::GetTextLineHeight();
    ImVec2 sz(ts.x + padx * 2, h);
    dl->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), ImGui::GetColorU32(ImVec4(col.x, col.y, col.z, 0.22f)), 3);
    dl->AddText(ImVec2(p.x + padx, p.y), ImGui::GetColorU32(col), text);
    ImGui::Dummy(sz);
}

bool ui_toggle(const char *label, bool on, const char *tip) {
    if (on) {
        ImVec4 a = ui_accent();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(a.x * 0.6f, a.y * 0.6f, a.z * 0.6f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(a.x * 0.75f, a.y * 0.75f, a.z * 0.75f, 1));
    }
    bool pressed = ImGui::Button(label);
    if (on) ImGui::PopStyleColor(2);
    if (tip) ui_tip(tip);
    return pressed;
}

void ui_tip(const char *tip) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tip);
}

void ui_check(bool ok, const char *label) {
    float h = ImGui::GetTextLineHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + h * 0.5f + 2, p.y + h * 0.5f);
    if (ok) {
        dl->AddCircleFilled(c, h * 0.42f, ImGui::GetColorU32(ImVec4(0.3f, 0.75f, 0.4f, 1)));
        dl->AddLine(ImVec2(c.x - h * 0.2f, c.y), ImVec2(c.x - h * 0.05f, c.y + h * 0.17f), IM_COL32(255, 255, 255, 255), 2);
        dl->AddLine(ImVec2(c.x - h * 0.05f, c.y + h * 0.17f), ImVec2(c.x + h * 0.22f, c.y - h * 0.18f), IM_COL32(255, 255, 255, 255), 2);
    } else dl->AddCircle(c, h * 0.4f, ImGui::GetColorU32(ImVec4(0.95f, 0.6f, 0.3f, 1)), 0, 2);
    ImGui::Dummy(ImVec2(h + 8, h));
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
}

}  // namespace ls
