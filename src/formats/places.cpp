#include "places.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "message.h"
#include "pokemon.h"

namespace ls {

namespace {

struct Cache {
    const Game *game = nullptr;
    std::vector<Place> places;
    std::map<std::string, std::string> names;  // open -> name
} g_cache;

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// label (lowercase, without "placename_") -> text, of the files given
std::map<std::string, std::string> labels(Game &g, std::initializer_list<const char *> files) {
    std::map<std::string, std::string> out;
    for (const char *f : files) {
        MsgFile *m = messages().get(g, f);
        if (!m) continue;
        for (const MsgLine &l : m->lines) {
            std::string k = lower(l.label);
            if (k.rfind("placename_", 0) != 0 || l.text.empty() || l.text == "???") continue;
            out.emplace(k.substr(10), l.text);
        }
    }
    return out;
}

// the name of id: the label that is it, or ends with "_" + it; then the same with id's trailing parts dropped
std::string za_name(const std::map<std::string, std::string> &lab, std::string id) {
    id = lower(id);
    if (id.rfind("t1_", 0) == 0 || id.rfind("t4_", 0) == 0) id = id.substr(3);
    for (std::string c = id; !c.empty();) {
        auto it = lab.find(c);
        if (it != lab.end()) return it->second;
        for (const auto &[k, v] : lab)
            if (k.size() > c.size() && k.compare(k.size() - c.size(), c.size(), c) == 0 && k[k.size() - c.size() - 1] == '_') return v;
        size_t u = c.rfind('_');
        if (u != std::string::npos) c.resize(u);
        else if (c.size() > 4 && std::isalpha((unsigned char)c.back())) c.pop_back();  // (i004a -> i004)
        else break;
    }
    return "";
}

void list_za(Game &g, std::vector<Place> &out) {
    auto lab = labels(g, {"ik_message/dat/English/common/place_name.dat", "ik_message/dat/English/common/place_name_spe.dat"});
    const std::string root = "world/ik_scene/field/area/";
    std::set<std::string> seen;
    for (const FileRef &f : g.files()) {
        const std::string &p = f.path;
        if (p.rfind(root, 0) != 0 || p.size() < 8 || p.compare(p.size() - 8, 8, "_0.trscn") != 0 || !seen.insert(p).second) continue;
        std::string rest = p.substr(root.size());
        Place pl;
        pl.open = p;
        size_t s1 = rest.find('/');
        std::string top = rest.substr(0, s1);
        if (top.size() > 1 && top.back() == '_' && rest.find('/', s1 + 1) == std::string::npos) {  // an area's root scene
            pl.id = top.substr(0, top.size() - 1);
            if (pl.id == "t1") continue;  // (Lumiose: its field_ scene, below)
            bool hyper = pl.id.rfind("t4_", 0) == 0 || pl.id == "t5" || pl.id.rfind("t5_", 0) == 0;
            std::string n = hyper && pl.id.find("_i0") == std::string::npos ? "" : za_name(lab, pl.id);  // (t4_02 is no café)
            if (hyper) pl.group = "Hyperspace Lumiose";
            else if (pl.id.find("battle") != std::string::npos) pl.group = "Battle areas";
            else if (pl.id.rfind("t1_i", 0) == 0) pl.group = "Interiors";
            else if (pl.id == "t2" || pl.id == "t3" || pl.id.rfind("t3_", 0) == 0) pl.group = "Dungeons";
            else pl.group = "Other areas";
            if (hyper && !n.empty()) n += " (Hyperspace)";
            if (hyper && n.empty()) {  // "Hyperspace Lumiose 02", "... special 03", t5: "... (final)"
                std::string k = pl.id.substr(pl.id[1] == '4' ? 3 : 2);
                n = pl.id[1] == '5' ? "Hyperspace Lumiose (t5" + k + ")" : k.rfind("sp", 0) == 0 ? "Hyperspace Lumiose special " + k.substr(2, 2) : "Hyperspace Lumiose " + k.substr(0, 2);
            }
            if (n.empty() && pl.id.rfind("t1_battle", 0) == 0) n = "Battle Zone " + pl.id.substr(9);
            if (n.empty() && pl.id.rfind("t1_net_battle", 0) == 0) n = "Online battle " + pl.id.substr(13);
            if (n.empty() && pl.id == "t1_last_battle") n = "Final battle";
            if (n.empty() && pl.id.rfind("t1_replace", 0) == 0) n = "Lumiose, replacement layer " + pl.id.substr(15);
            if (n.empty() && pl.id.rfind("t1_ev", 0) == 0) n = "Lumiose event " + pl.id.substr(5);
            pl.name = n.empty() ? pl.id : n;
            if (pl.id.find("_sub") != std::string::npos || pl.id.find("_ev") != std::string::npos) pl.name += " (event / quest version)";
        } else if (top == "boss" && s1 != std::string::npos) {  // boss arenas: ba_area_<species>_NN_
            std::string b = rest.substr(s1 + 1, rest.find('/', s1 + 1) - s1 - 1);
            if (b.empty() || b.back() != '_' || rest.find('/', s1 + 1 + b.size() + 1) != std::string::npos) continue;
            pl.id = b.substr(0, b.size() - 1);
            int sp = 0;
            size_t k = pl.id.find_first_of("0123456789");
            if (k != std::string::npos) sp = std::atoi(pl.id.c_str() + k);
            pl.group = "Boss arenas";
            pl.name = (sp ? pokemon_data().name(g, sp) : pl.id) + " arena" + (pl.id.find("battle") != std::string::npos ? " (battle)" : " (field)");
            if (pl.id.find("_z_") != std::string::npos) pl.name += ", Z";
        } else if (top == "t1" && rest == "t1/sub_scene/field_/field_0.trscn") {
            pl.id = "t1", pl.group = "Lumiose City", pl.name = "Lumiose City (the whole city, with its NPCs and Pokemon)";
        } else if (top == "t1" && rest.find("/t1_zone/") != std::string::npos && rest.find("_field_/") != std::string::npos) {
            size_t z = rest.find("/t1_zone/") + 9;
            pl.id = rest.substr(z, rest.find('/', z) - z);  // t1_wild_a0601_w01
            if (pl.id.find("wild") == std::string::npos) continue;
            pl.group = "Wild Zones";
            std::string n = za_name(lab, pl.id);
            pl.name = n.empty() ? pl.id : n;
            static const char *const district[] = {"", "Vert", "Bleu", "Magenta", "Rouge", "Jaune", "Centrico"};
            if (size_t w = pl.id.find("wild_a"); w != std::string::npos) {
                int d = std::atoi(pl.id.substr(w + 6, 2).c_str());
                if (d > 0 && d <= 6) pl.name += std::string(", ") + district[d] + (d == 6 ? " Plaza" : " District");
            }
            if (size_t v = pl.id.find("_v0"); v != std::string::npos) pl.name += " (variant " + pl.id.substr(v + 2) + ")";
        } else continue;
        out.push_back(pl);
    }
}

void list_arceus(Game &g, std::vector<Place> &out) {
    auto lab = labels(g, {"bin/message/English/script/place_name.dat"});
    const std::string pre = "bin/field/param/placement/";
    std::set<std::string> areas;
    for (const FileRef &f : g.files())
        if (f.path.rfind(pre, 0) == 0) areas.insert(f.path.substr(pre.size(), f.path.find('/', pre.size()) - pre.size()));
    for (const std::string &a : areas) {
        Place pl;
        pl.open = pl.id = a;
        std::string main = a.substr(0, std::min(a.size(), (size_t)9));  // "ha_area01"
        std::string num = main.size() >= 9 ? main.substr(7, 2) : "";
        auto it = lab.find("area" + num);
        std::string area_name = it != lab.end() ? it->second : main;
        pl.group = area_name;
        pl.order = std::atoi(num.c_str());
        if (a.size() <= 9) pl.name = area_name;
        else {  // a sub-area: the most specific place its location triggers name
            Bytes b;
            std::string err, best;
            int fi = g.find(fnv1a64(pre + a + "/location/location.bin"));
            if (fi >= 0 && g.read(g.files()[fi], b, err)) {
                std::string cur;
                for (size_t i = 0; i <= b.size(); i++) {
                    char c = i < b.size() ? (char)b[i] : 0;
                    if (c >= 0x20 && c < 0x7f) { cur += c; continue; }
                    std::string k = lower(cur);
                    if (k.rfind("placename_area", 0) == 0 && k.size() > 16 && best.empty()) {
                        auto t = lab.find(k.substr(10));
                        if (t != lab.end()) best = t->second;
                    }
                    cur.clear();
                }
            }
            pl.name = area_name + " - " + (best.empty() ? std::string(num == "00" ? "interior " : "sub-area ") + a.substr(10) : best);
        }
        out.push_back(pl);
    }
}

}  // namespace

const std::vector<Place> &game_places(Game &g) {
    if (g_cache.game == &g && !g_cache.places.empty()) return g_cache.places;
    g_cache = Cache();
    g_cache.game = &g;
    if (g.kind() == GameKind::ZA) list_za(g, g_cache.places);
    else list_arceus(g, g_cache.places);
    auto natural = [](const std::string &a, const std::string &b) {  // ("Wild Zone 2" before "Wild Zone 10")
        size_t i = 0, j = 0;
        while (i < a.size() && j < b.size()) {
            if (std::isdigit((unsigned char)a[i]) && std::isdigit((unsigned char)b[j])) {
                size_t i2 = i, j2 = j;
                while (i2 < a.size() && std::isdigit((unsigned char)a[i2])) i2++;
                while (j2 < b.size() && std::isdigit((unsigned char)b[j2])) j2++;
                long x = std::atol(a.substr(i, i2 - i).c_str()), y = std::atol(b.substr(j, j2 - j).c_str());
                if (x != y) return x < y;
                i = i2, j = j2;
                continue;
            }
            if (a[i] != b[j]) return a[i] < b[j];
            i++, j++;
        }
        return a.size() - i < b.size() - j;
    };
    std::sort(g_cache.places.begin(), g_cache.places.end(), [&](const Place &a, const Place &b) {
        if (a.group != b.group) {  // (the main places first)
            auto rank = [](const Place &p) { return p.group == "Lumiose City" ? 0 : p.group == "Wild Zones" ? 1 : p.group == "Interiors" ? 2 : 3 + p.order; };
            if (rank(a) != rank(b)) return rank(a) < rank(b);
            return a.group < b.group;
        }
        if ((a.id.size() <= 9) != (b.id.size() <= 9) && a.id.rfind("ha_area", 0) == 0) return a.id.size() <= 9;  // (the area itself first)
        return a.name != b.name ? natural(a.name, b.name) : a.id < b.id;
    });
    for (const Place &p : g_cache.places) g_cache.names[p.open] = p.name;
    return g_cache.places;
}

std::string place_name(Game &g, const std::string &s) {
    game_places(g);
    auto it = g_cache.names.find(s);
    return it == g_cache.names.end() ? "" : it->second;
}

void places_reset() { g_cache = Cache(); }

}  // namespace ls
