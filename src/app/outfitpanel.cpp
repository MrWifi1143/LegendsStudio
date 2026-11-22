#include "outfitpanel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "../formats/outfits.h"
#include "imgui.h"

namespace ls {

namespace {

struct State {
    std::string mod_romfs;  // (the mod the set was loaded for)
    OutfitSet set;
    int sel = -1;
    char filter[64] = "";
    std::string bases_slot;
    std::vector<OutfitBase> bases;
    std::string status;
    bool dirty = false;
} g_o;

std::string ini_path(const Game &g) {  // mods/<mod>/outfits.ini (the mod's romfs folder's parent)
    return std::filesystem::path(g.mod()).parent_path().string() + "/outfits.ini";
}
std::string mod_name(const Game &g) { return std::filesystem::path(g.mod()).parent_path().filename().string(); }

void load(Game &g) {
    g_o.mod_romfs = g.mod(), g_o.sel = -1, g_o.dirty = false, g_o.status.clear();
    g_o.set = OutfitSet();
    std::string err;
    if (std::filesystem::exists(ini_path(g)) && !g_o.set.load(ini_path(g), err)) g_o.status = err;
    g_o.set.mod = mod_name(g);
    if (!g_o.set.items.empty()) g_o.sel = 0;
}

bool save(Game &g) {
    std::string err;
    g_o.set.mod = mod_name(g);
    if (!g_o.set.save(ini_path(g), err)) { g_o.status = err; return false; }
    g_o.dirty = false;
    return true;
}

bool build(Game &g) {
    if (!save(g)) return false;
    OutfitResult r;
    std::string err;
    if (!outfit_build(g, g_o.set, r, err)) { g_o.status = "Not built: " + err; return false; }
    if (g.kind() == GameKind::ZA && !g.update_mod_trpfd(err)) { g_o.status = "Not built: " + err; return false; }
    g_o.status = r.log + std::to_string(r.files.size()) + " files written into the mod.";
    return true;
}

std::string bare(const std::string &v) {  // (a variant name without its body prefix: p0_ / p1_ / p2_)
    return v.size() > 3 && v[0] == 'p' && v[2] == '_' && v[1] >= '0' && v[1] <= '2' ? v.substr(3) : v;
}
const OutfitBase *find_base(const std::string &v) {
    for (const OutfitBase &b : g_o.bases)
        if (bare(b.variant) == bare(v)) return &b;
    return nullptr;
}

void refresh_bases(Game &g, const std::string &slot) {
    if (slot == g_o.bases_slot && !g_o.bases.empty()) return;
    g_o.bases_slot = slot, g_o.bases = outfit_bases(g, slot);
}

void item_editor(Game &g, OutfitItem &it) {
    char buf[512];
    auto text = [&](const char *label, std::string &v, const char *hint) {
        std::snprintf(buf, sizeof buf, "%s", v.c_str());
        ImGui::SetNextItemWidth(-140);
        if (ImGui::InputTextWithHint(label, hint, buf, sizeof buf) && v != buf) v = buf, g_o.dirty = true;
    };
    text("Key", it.key, "a short name of your own: the item's ids are made from it");
    const std::vector<std::string> &slots = outfit_slots(g.kind());
    ImGui::SetNextItemWidth(-140);
    if (ImGui::BeginCombo("Slot", it.slot.empty() ? "(pick one)" : it.slot.c_str())) {
        for (const std::string &s : slots)
            if (ImGui::Selectable(s.c_str(), s == it.slot)) it.slot = s, it.base.clear(), g_o.dirty = true;
        ImGui::EndCombo();
    }
    if (it.slot.empty()) return;
    refresh_bases(g, it.slot);
    const OutfitBase *b = find_base(it.base);
    std::string shown = b ? b->name + " - " + b->color + "  (" + b->variant + ")" : it.base.empty() ? "(pick the item it starts from)" : it.base;
    ImGui::SetNextItemWidth(-140);
    if (ImGui::BeginCombo("Base item", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##flt", "filter", g_o.filter, sizeof g_o.filter);
        for (const OutfitBase &x : g_o.bases) {
            std::string l = x.name + " - " + x.color + "  " + std::to_string(x.price) + "  (" + x.variant + ")";
            if (g_o.filter[0]) {
                std::string a = l, f = g_o.filter;
                std::transform(a.begin(), a.end(), a.begin(), ::tolower), std::transform(f.begin(), f.end(), f.begin(), ::tolower);
                if (a.find(f) == std::string::npos) continue;
            }
            ImVec4 c(x.rgb[0][0] / 255.f, x.rgb[0][1] / 255.f, x.rgb[0][2] / 255.f, 1);
            ImGui::ColorButton(("##c" + x.variant).c_str(), c, ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
            ImGui::SameLine();
            if (ImGui::Selectable(l.c_str(), x.variant == it.base)) it.base = x.variant, g_o.dirty = true;
        }
        ImGui::EndCombo();
    }
    b = find_base(it.base);
    ImGui::SeparatorText("Shown as");
    text("Name", it.name, b ? b->name.c_str() : "the base's");
    text("Colour name", it.color_name, b ? b->color.c_str() : "the base's");
    int price = it.price >= 0 ? it.price : b ? b->price : 0;
    ImGui::SetNextItemWidth(160);
    if (ImGui::InputInt("Price", &price, 100, 1000)) it.price = std::max(0, price), g_o.dirty = true;
    {
        bool pla = g.kind() == GameKind::Arceus;
        int layers = pla ? 3 : 4;
        ImGui::SeparatorText("Colours");
        if (pla)
            ImGui::TextDisabled("The item's three colour layers (which ones show depends on its model: the base's are filled in;\n"
                                "a layer the base leaves black usually isn't used).");
        else
            ImGui::TextDisabled("The clothing's colour layers 1-4 (its palette columns as the base colour has them; a layer\n"
                                "the item doesn't use changes nothing). Unticked: the base's colour.");
        for (int c = 0; c < layers; c++) {
            bool own = it.rgb[c][0] >= 0;
            ImGui::PushID(c);
            if (ImGui::Checkbox("##own", &own)) {
                for (int j = 0; j < 3; j++) it.rgb[c][j] = own ? (b && pla ? b->rgb[c][j] : 128) : -1;
                g_o.dirty = true;
            }
            ImGui::SameLine();
            float col[3];
            for (int j = 0; j < 3; j++) col[j] = (own ? it.rgb[c][j] : b && pla ? b->rgb[c][j] : 0) / 255.f;
            ImGui::BeginDisabled(!own);
            std::snprintf(buf, sizeof buf, "%s %d%s", pla ? "Colour" : "Layer", c + 1, own ? "" : " (the base's)");
            if (ImGui::ColorEdit3(buf, col, ImGuiColorEditFlags_DisplayRGB)) {
                for (int j = 0; j < 3; j++) it.rgb[c][j] = (int)(col[j] * 255.f + 0.5f);
                g_o.dirty = true;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    ImGui::SeparatorText("Where it shows");
    if (ImGui::Checkbox("Sold in the shop (where the base is sold)", &it.shop)) g_o.dirty = true;
    if (it.shop) text("Lineup", it.lineup, g.kind() == GameKind::Arceus ? "the base's (e.g. FSYS_CLOTH_LINEUP_VALID_1)" : "the base's lineup");
    if (ImGui::Checkbox("Owned from the start (in the wardrobe in every save)", &it.start)) g_o.dirty = true;
    ImGui::SeparatorText("Custom model (optional)");
    text("Model file", it.model, ".glb / .gltf / .obj on the player's skeleton; empty: the base's model");
    text("Texture", it.texture, "PNG colour map for the custom model");
}

}  // namespace

void outfits_window(Game &g, bool *open) {
    if (!*open) return;
    ImGui::SetNextWindowSize(ImVec2(860, 760), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Outfit Builder", open)) { ImGui::End(); return; }
    if (g.mod().empty()) {
        ImGui::TextWrapped("Open or make a mod first (File > New mod): the new clothes are built into it.");
        ImGui::End();
        return;
    }
    if (g_o.mod_romfs != g.mod()) load(g), g_o.bases_slot.clear();
    ImGui::TextDisabled("%s - %s", mod_name(g).c_str(), ini_path(g).c_str());
    if (g.kind() == GameKind::ZA) {
        ImGui::TextColored(ImVec4(1, .55f, .3f, 1), "Z-A: experimental. A new item builds (tables, colours, shop) but once worn the game never "
                                                   "finishes loading - research on test saves only.");
        if (ImGui::Checkbox("Experimental (build Z-A items anyway)", &g_o.set.experimental)) g_o.dirty = true;
    }
    if (ImGui::Button("Add item")) {
        OutfitItem it;
        it.key = "item" + std::to_string(g_o.set.items.size() + 1);
        it.slot = outfit_slots(g.kind())[1];
        g_o.set.items.push_back(it), g_o.sel = (int)g_o.set.items.size() - 1, g_o.dirty = true;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(g_o.sel < 0);
    if (ImGui::Button("Remove") && g_o.sel >= 0) {
        g_o.set.items.erase(g_o.set.items.begin() + g_o.sel);
        g_o.sel = std::min(g_o.sel, (int)g_o.set.items.size() - 1), g_o.dirty = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(g_o.dirty ? "Save*" : "Save")) save(g) && (g_o.status = "Saved " + ini_path(g), true);
    ImGui::SameLine();
    if (ImGui::Button("Build into the mod")) build(g);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The game's clothing tables rebuilt with these items added (none replaced), their names in every\n"
                          "language, and the start-owned list. Turn the mod on in the recomp's start screen to play it.");
    ImGui::BeginChild("items", ImVec2(220, 0), ImGuiChildFlags_Borders);
    for (size_t i = 0; i < g_o.set.items.size(); i++) {
        const OutfitItem &it = g_o.set.items[i];
        std::string l = it.key + "  (" + it.slot + ")";
        if (ImGui::Selectable(l.c_str(), (int)i == g_o.sel)) g_o.sel = (int)i;
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("item", ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 4));
    if (g_o.sel >= 0 && g_o.sel < (int)g_o.set.items.size()) item_editor(g, g_o.set.items[(size_t)g_o.sel]);
    else ImGui::TextDisabled("Add an item, pick its slot and the game item it starts from.");
    ImGui::EndChild();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 228);
    ImGui::BeginChild("status", ImVec2(0, 0));
    ImGui::TextWrapped("%s", g_o.status.c_str());
    ImGui::EndChild();
    ImGui::End();
}

void outfits_test(Game &g) {
    const char *t = std::getenv("LS_TEST_OUTFITS");
    if (!t || g.mod().empty()) return;
    std::string s = t, src = s.substr(0, s.find('|'));
    if (!src.empty() && src != ini_path(g)) std::filesystem::copy_file(src, ini_path(g), std::filesystem::copy_options::overwrite_existing);
    load(g);
    if (s.find("|build") != std::string::npos) build(g);
    std::fprintf(stderr, "LS_TEST_OUTFITS: %zu items; %s\n", g_o.set.items.size(), g_o.status.c_str());
}

}  // namespace ls
