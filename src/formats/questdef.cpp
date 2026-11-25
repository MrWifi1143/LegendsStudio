#include "questdef.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../core/json.h"

namespace ls {

namespace fs = std::filesystem;

const std::vector<std::string> &quest_step_kinds() {
    static const std::vector<std::string> k = {"talk", "go", "collect", "catch", "show", "item", "battle", "time", "wait", "custom"};
    return k;
}
const char *quest_step_help(const std::string &k) {
    if (k == "talk") return "Talk to a character (the giver or one of the quest's own); it says the step's lines";
    if (k == "go") return "Go to a place: within the radius of a spot";
    if (k == "collect") return "Find things at spots: walk over each one (they sparkle when near)";
    if (k == "catch") return "Catch a species: more of it in the party and the boxes than when the step began";
    if (k == "show") return "Show a character a species: talk to them with it in the party";
    if (k == "item") return "Bring a character items: talk to them with enough in the bag (taken; both games count the bag)";
    if (k == "battle") return "Battle (Arceus): talking to the character starts a wild battle (an event encounter); done when it ends and wasn't lost";
    if (k == "time") return "Wait for night or day (Z-A: the game's own day / night)";
    if (k == "wait") return "Wait some seconds of play";
    if (k == "custom") return "Done when the mod's own code calls quest.advance(id)";
    return "";
}

// ---------------------------------------------------------------- JSON
static std::string jstr(const std::string &s) { return json_escape(s); }  // (quoted by it)
static std::string jnum(double v) {
    char b[48];
    if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 1e15) std::snprintf(b, sizeof b, "%lld", (long long)std::llround(v));
    else std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}
static std::string jvec(const std::array<float, 3> &p) { return "[" + jnum(p[0]) + ", " + jnum(p[1]) + ", " + jnum(p[2]) + "]"; }
static std::string jlines(const std::vector<std::string> &v) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) o += (i ? ", " : "") + jstr(v[i]);
    return o + "]";
}
static std::string jnpc(const QuestNpc &n) {
    return "{\"name\": " + jstr(n.name) + ", \"model\": " + jstr(n.model) + ", \"pos\": " + jvec(n.pos) + ", \"yaw\": " + jnum(n.yaw) +
           (n.existing ? ", \"existing\": true" : "") + (n.dressed ? ", \"dressed\": true" : "") + "}";
}
std::string quest_to_json(const QuestDef &q) {
    std::string o = "{\n";
    o += "  \"id\": " + jstr(q.id) + ",\n  \"title\": " + jstr(q.title) + ",\n  \"description\": " + jstr(q.description) + ",\n";
    if (!q.area.empty()) o += "  \"area\": " + jstr(q.area) + ",\n";
    o += "  \"giver\": " + jnpc(q.giver) + ",\n";
    o += "  \"npcs\": [";
    for (size_t i = 0; i < q.npcs.size(); i++) o += std::string(i ? ",\n    " : "\n    ") + jnpc(q.npcs[i]);
    o += q.npcs.empty() ? "],\n" : "\n  ],\n";
    o += "  \"lines\": {\"offer\": " + jlines(q.offer) + ", \"accept\": " + jlines(q.accept) + ", \"decline\": " + jlines(q.decline) +
         ",\n            \"progress\": " + jlines(q.progress) + ", \"done\": " + jlines(q.done) + ", \"after\": " + jlines(q.after) +
         ", \"locked\": " + jlines(q.locked) + "},\n";
    o += "  \"steps\": [";
    for (size_t i = 0; i < q.steps.size(); i++) {
        const QuestStep &s = q.steps[i];
        o += std::string(i ? ",\n    " : "\n    ") + "{\"kind\": " + jstr(s.kind) + ", \"text\": " + jstr(s.text);
        if (s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle") o += ", \"npc\": " + jstr(s.npc);
        if (s.kind == "go") o += ", \"pos\": " + jvec(s.pos) + ", \"radius\": " + jnum(s.radius) + ", \"place\": " + jstr(s.place);
        if (s.kind == "collect") {
            o += ", \"spots\": [";
            for (size_t k = 0; k < s.spots.size(); k++) o += (k ? ", " : "") + jvec(s.spots[k]);
            o += "], \"radius\": " + jnum(s.radius) + ", \"one\": " + jstr(s.one);
        }
        if (s.kind == "catch" || s.kind == "show") o += ", \"species\": " + jnum(s.species);
        if (s.kind == "catch" || s.kind == "item") o += ", \"count\": " + jnum(s.count);
        if (s.kind == "item") o += ", \"item\": " + jnum(s.item) + ", \"take\": " + (s.take ? "true" : "false");
        if (s.kind == "battle") o += ", \"encounter\": " + jstr(s.encounter);
        if (s.kind == "time") o += ", \"when\": " + jstr(s.when);
        if (s.kind == "wait") o += ", \"seconds\": " + jnum(s.seconds);
        if (!s.what.empty()) o += ", \"what\": " + jstr(s.what);
        o += ", \"lines\": " + jlines(s.lines);
        if (!s.missing.empty()) o += ", \"missing\": " + jlines(s.missing);
        if (!s.marker.empty()) o += ", \"marker\": " + jstr(s.marker) + ", \"marker_map\": " + jstr(s.marker_map);
        o += "}";
    }
    o += q.steps.empty() ? "],\n" : "\n  ],\n";
    o += "  \"rewards\": {\"items\": [";
    for (size_t i = 0; i < q.items.size(); i++)
        o += (i ? ", " : "") + std::string("{\"id\": ") + jnum(q.items[i].id) + ", \"n\": " + jnum(q.items[i].n) + ", \"name\": " + jstr(q.items[i].name) + "}";
    o += "], \"pokemon\": [";
    for (size_t i = 0; i < q.pokemon.size(); i++)
        o += (i ? ", " : "") + std::string("{\"species\": ") + jnum(q.pokemon[i].species) + ", \"level\": " + jnum(q.pokemon[i].level) +
             ", \"shiny\": " + (q.pokemon[i].shiny ? "true" : "false") + ", \"name\": " + jstr(q.pokemon[i].name) + "}";
    o += "], \"money\": " + jnum(q.money) + "},\n";
    o += "  \"requires\": {\"story\": " + jnum(q.story) + ", \"quests\": " + jlines(q.after_quests) + "},\n";
    o += std::string("  \"turn_in\": ") + (q.turn_in ? "true" : "false") + ",\n  \"auto_accept\": " + (q.auto_accept ? "true" : "false") + ",\n";
    o += "  \"native\": " + jstr(q.native);
    if (q.native_work) o += ",\n  \"native_work\": " + jnum(q.native_work);
    if (q.native_events) o += ",\n  \"native_events\": true";
    if (q.native_rewards) o += ",\n  \"native_rewards\": true";
    if (!q.native_guide.empty()) {
        o += ",\n  \"native_guide\": [";
        for (size_t i = 0; i < q.native_guide.size(); i++) o += (i ? ", " : "") + jnum(q.native_guide[i]);
        o += "]";
    }
    o += "\n}\n";
    return o;
}

static void rd_vec(const Json &j, std::array<float, 3> &p) { for (int i = 0; i < 3; i++) p[i] = (float)j[(size_t)i].number(p[i]); }
static void rd_lines(const Json &j, std::vector<std::string> &v) {
    v.clear();
    if (j.type == Json::Str) { if (!j.str.empty()) v.push_back(j.str); return; }
    for (size_t i = 0; i < j.size(); i++) v.push_back(j[i].string());
}
static void rd_npc(const Json &j, QuestNpc &n) {
    n.name = j["name"].string(), n.model = j["model"].string();
    rd_vec(j["pos"], n.pos);
    n.yaw = (float)j["yaw"].number(0);
    n.existing = j["existing"].b, n.dressed = j["dressed"].b;
}
bool quest_from_json(const std::string &text, QuestDef &q, std::string &err) {
    Json j;
    if (!Json::parse(text, j, err)) return false;
    if (j.type != Json::Obj) { err = "not a quest (a JSON object)"; return false; }
    q = QuestDef();
    q.id = j["id"].string(), q.title = j["title"].string(), q.description = j["description"].string(), q.area = j["area"].string();
    rd_npc(j["giver"], q.giver);
    q.giver_existing = q.giver.existing;
    for (size_t i = 0; i < j["npcs"].size(); i++) { QuestNpc n; rd_npc(j["npcs"][i], n); q.npcs.push_back(n); }
    const Json &l = j["lines"];
    rd_lines(l["offer"], q.offer), rd_lines(l["accept"], q.accept), rd_lines(l["decline"], q.decline), rd_lines(l["progress"], q.progress);
    rd_lines(l["done"], q.done), rd_lines(l["after"], q.after), rd_lines(l["locked"], q.locked);
    for (size_t i = 0; i < j["steps"].size(); i++) {
        const Json &s = j["steps"][i];
        QuestStep st;
        st.kind = s["kind"].string(), st.text = s["text"].string();
        if (s.has("npc")) st.npc = s["npc"].string();
        rd_vec(s["pos"], st.pos);
        st.radius = (float)s["radius"].number(st.kind == "collect" ? 1.6 : 5);
        st.place = s["place"].string(), st.what = s["what"].string(), st.one = s["one"].string();
        for (size_t k = 0; k < s["spots"].size(); k++) { std::array<float, 3> p{}; rd_vec(s["spots"][k], p); st.spots.push_back(p); }
        st.species = s["species"].integer(0), st.count = s["count"].integer(1), st.item = s["item"].integer(0);
        st.take = !s.has("take") || s["take"].b;
        st.encounter = s["encounter"].string();
        if (s.has("when")) st.when = s["when"].string();
        st.seconds = (float)s["seconds"].number(60);
        rd_lines(s["lines"], st.lines), rd_lines(s["missing"], st.missing);
        st.marker = s["marker"].string();
        if (s.has("marker_map") && !s["marker_map"].string().empty()) st.marker_map = s["marker_map"].string();
        q.steps.push_back(st);
    }
    const Json &r = j["rewards"];
    for (size_t i = 0; i < r["items"].size(); i++) q.items.push_back({r["items"][i]["id"].integer(0), r["items"][i]["n"].integer(1), r["items"][i]["name"].string()});
    for (size_t i = 0; i < r["pokemon"].size(); i++) {
        const Json &p = r["pokemon"][i];
        q.pokemon.push_back({p["species"].integer(0), p["level"].integer(5), p["shiny"].b, p["name"].string()});
    }
    q.money = r["money"].integer(0);
    q.story = j["requires"]["story"].integer(0);
    rd_lines(j["requires"]["quests"], q.after_quests);
    q.turn_in = !j.has("turn_in") || j["turn_in"].b;
    q.auto_accept = j["auto_accept"].b;
    q.native = j["native"].type == Json::Str ? j["native"].string() : (j["native"].b ? "auto" : "");
    q.native_work = j["native_work"].integer(0);
    q.native_events = j["native_events"].b;
    q.native_rewards = j["native_rewards"].b;
    q.native_guide.clear();
    if (j.has("native_guide")) for (size_t i = 0; i < j["native_guide"].size(); i++) q.native_guide.push_back((int)j["native_guide"][i].integer(0));
    return true;
}

// ---------------------------------------------------------------- Lua
static std::string lstr(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += (char)c;
        else if (c == '\n') o += "\\n";
        else if (c < 32) { char b[8]; std::snprintf(b, sizeof b, "\\%03u", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
static std::string lnum(double v) { return jnum(v); }
static std::string lvec(const std::array<float, 3> &p) { return "{" + lnum(p[0]) + ", " + lnum(p[1]) + ", " + lnum(p[2]) + "}"; }
static std::string llines(const std::vector<std::string> &v) {
    if (v.empty()) return "nil";
    std::string o = "{";
    for (size_t i = 0; i < v.size(); i++) o += (i ? ", " : "") + lstr(v[i]);
    return o + "}";
}
static std::string lnpc(const QuestNpc &n) {
    std::string o = "{name = " + lstr(n.name) + ", pos = " + lvec(n.pos) + ", yaw = " + lnum(n.yaw);
    if (!n.model.empty()) o += ", model = " + lstr(n.model);
    if (n.dressed) o += ", outfit = \"player\"";
    return o + "}";
}
std::string quest_to_lua(const QuestDef &q, bool za) {
    std::string o;
    o += "-- " + q.title + ": a quest made in Legends Studio's Quest Builder (its source: " + q.id + ".json beside this file - edit\n"
         "-- that in the Studio; this file is written anew from it). Run by the recomp's Legends Lua quest library\n"
         "-- (lib/quest.lua, built into the plugin): docs/lua-api.md \"Quests\".\n";
    o += "local quest = include(\"lib/quest.lua\")\n\n";
    o += "quest.define{\n";
    o += "  id = " + lstr(q.id) + ",\n  title = " + lstr(q.title) + ",\n";
    if (!q.description.empty()) o += "  description = " + lstr(q.description) + ",\n";
    if (!q.area.empty() && !za) o += "  area = " + lstr(q.area) + ",\n";
    if (q.giver.existing) o += "  giver = " + lstr(q.giver.name) + ",  -- (a character another script makes)\n";
    else o += "  giver = " + lnpc(q.giver) + ",\n";
    if (!q.npcs.empty()) {
        o += "  npcs = {\n";
        for (const QuestNpc &n : q.npcs) o += "    " + (n.existing ? "{name = " + lstr(n.name) + ", existing = true}" : lnpc(n)) + ",\n";
        o += "  },\n";
    }
    o += "  lines = {\n";
    auto line = [&](const char *k, const std::vector<std::string> &v) { if (!v.empty()) o += std::string("    ") + k + " = " + llines(v) + ",\n"; };
    line("offer", q.offer), line("accept", q.accept), line("decline", q.decline), line("progress", q.progress);
    line("done", q.done), line("after", q.after), line("locked", q.locked);
    o += "  },\n  steps = {\n";
    for (const QuestStep &s : q.steps) {
        o += "    {kind = " + lstr(s.kind);
        if (!s.text.empty()) o += ", text = " + lstr(s.text);
        if (s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle") o += ", npc = " + lstr(s.npc.empty() ? "giver" : s.npc);
        if (s.kind == "go") { o += ", pos = " + lvec(s.pos) + ", radius = " + lnum(s.radius); if (!s.place.empty()) o += ", place = " + lstr(s.place); }
        if (s.kind == "collect") {
            o += ", spots = {";
            for (size_t k = 0; k < s.spots.size(); k++) o += (k ? ", " : "") + lvec(s.spots[k]);
            o += "}, radius = " + lnum(s.radius);
            if (!s.one.empty()) o += ", one = " + lstr(s.one);
        }
        if (s.kind == "catch" || s.kind == "show") o += ", species = " + lnum(s.species);
        if (s.kind == "catch" || s.kind == "item") o += ", count = " + lnum(std::max(1, s.count));
        if (s.kind == "item") o += ", item = " + lnum(s.item) + (s.take ? "" : ", take = false");
        if (s.kind == "battle") o += ", encounter = " + lstr(s.encounter);
        if (s.kind == "time") o += ", when = " + lstr(s.when);
        if (s.kind == "wait") o += ", seconds = " + lnum(s.seconds);
        if (!s.what.empty()) o += ", what = " + lstr(s.what);
        if (!s.lines.empty()) o += ", lines = " + llines(s.lines);
        if (!s.missing.empty()) o += ", missing = " + llines(s.missing);
        o += "},\n";
    }
    o += "  },\n";
    if (!q.items.empty() || !q.pokemon.empty() || q.money > 0) {
        o += "  rewards = {";
        bool any = false;
        if (!q.items.empty()) {
            o += "items = {";
            for (size_t i = 0; i < q.items.size(); i++)
                o += (i ? ", " : "") + std::string("{id = ") + lnum(q.items[i].id) + ", n = " + lnum(q.items[i].n) +
                     (q.items[i].name.empty() ? "" : ", name = " + lstr(q.items[i].name)) + "}";
            o += "}", any = true;
        }
        if (!q.pokemon.empty()) {
            o += std::string(any ? ", " : "") + "pokemon = {";
            for (size_t i = 0; i < q.pokemon.size(); i++)
                o += (i ? ", " : "") + std::string("{species = ") + lnum(q.pokemon[i].species) + ", level = " + lnum(q.pokemon[i].level) +
                     (q.pokemon[i].shiny ? ", shiny = true" : "") + (q.pokemon[i].name.empty() ? "" : ", name = " + lstr(q.pokemon[i].name)) +
                     (!za && q.native_rewards && !q.native.empty() ? ", preset = " + lstr("lzq_" + q.native + "_" + std::to_string(i)) : "") + "}";
            o += "}", any = true;
        }
        if (q.money > 0) o += std::string(any ? ", " : "") + "money = " + lnum(q.money);
        o += "},\n";
    }
    if (q.story > 0 || !q.after_quests.empty()) {
        o += "  requires = {";
        if (q.story > 0) o += "story = " + lnum(q.story);
        if (!q.after_quests.empty()) o += std::string(q.story > 0 ? ", " : "") + "quests = " + llines(q.after_quests);
        o += "},\n";
    }
    if (!q.turn_in) o += "  turn_in = false,\n";
    if (q.auto_accept) o += "  auto_accept = true,\n";
    // native: the one shape the library reads in both games (lib/quest.lua) - {id, work (Z-A), events, rewards (Arceus)}
    if (!q.native.empty() && q.native != "auto" && !za) {  // (the game's own request: Missions & Requests, its HUD tracker, banners, markers)
        o += "  native = {id = " + lstr(q.native) + (q.native_events ? ", events = true" : "") + (q.native_rewards ? ", rewards = true" : "") +
             "},  -- (the game's own request - Missions & Requests, its tracker, banners and markers: questnative.h)\n";
    }
    if (za && q.native.rfind("sub_", 0) == 0 && q.native_work > 0)
    {
        std::string gd;
        for (size_t i = 0; i < q.native_guide.size(); i++) gd += (i ? ", " : "") + lnum(q.native_guide[i]);
        o += "  native = {id = " + lstr(q.native) + ", work = " + lstr("SYS_WORK_QUEST_" + std::to_string(q.native_work)) +
             ", events = true" + (gd.empty() ? "" : ", guide = {" + gd + "}") + "},  -- (the game's own side mission entry: Map > X > Side - za_questbin.cpp)\n";
    }
    o += "}\n";
    return o;
}

std::string quest_step_objective(const QuestDef &q, const QuestStep &s) {  // (lib/quest.lua's K.<kind>.text, the same words)
    if (!s.text.empty()) return s.text;
    auto who = [&]() -> std::string {
        if (s.npc.empty() || s.npc == "giver") return q.giver.name.empty() ? "them" : q.giver.name;
        return s.npc;
    };
    auto what = [&](const std::string &d) { return s.what.empty() ? d : s.what; };
    char b[256];
    if (s.kind == "talk") return "Talk to " + who();
    if (s.kind == "go") return s.place.empty() ? "Go to the marked place" : "Go to " + s.place;
    if (s.kind == "collect") return "Find " + what("the items");
    if (s.kind == "catch") {
        std::string n = s.count > 1 ? std::to_string(s.count) + " x " : "";
        return "Catch " + n + what("#" + std::to_string(s.species));
    }
    if (s.kind == "show") return "Show " + who() + " " + what("#" + std::to_string(s.species));
    if (s.kind == "item") { std::snprintf(b, sizeof b, "Bring %s %d %s", who().c_str(), std::max(1, s.count), what("of item " + std::to_string(s.item)).c_str()); return b; }
    if (s.kind == "battle") return s.what.empty() ? "Battle with " + who() : "Defeat " + s.what;
    if (s.kind == "time") return s.when == "day" ? "Wait until it is day" : "Wait until night";
    if (s.kind == "wait") return "Wait a while";
    return "...";
}

std::string quests_loader(const std::vector<std::string> &ids) {
    std::string o = "-- The mod's quests (Legends Studio's Quest Builder writes this file anew): each one is lua/quests/<id>.lua.\n"
                    "-- (Files in a folder below lua/ run only when included - this does it, in this order.)\n"
                    "for _, id in ipairs({";
    for (size_t i = 0; i < ids.size(); i++) o += (i ? ", " : "") + lstr(ids[i]);
    o += "}) do\n"
         "  local ok, err = pcall(include, \"quests/\" .. id .. \".lua\")\n"
         "  if not ok then log(\"quest \" .. id .. \": \" .. tostring(err)) end\n"
         "end\n";
    return o;
}

std::string quest_check(const QuestDef &q, bool za) {
    std::string e;
    auto bad = [&](const std::string &s) { e += s + "\n"; };
    if (q.id.empty()) bad("It needs an id (its file's name)");
    for (char c : q.id) if (!std::isalnum((unsigned char)c) && c != '_' && c != '-') { bad("The id: letters, digits, _ and - only"); break; }
    if (q.title.empty()) bad("It needs a title");
    if (q.giver.name.empty()) bad("The giver needs a name");
    if (!za && q.area.empty()) bad("Arceus: the area its places are in (place the giver in an open area)");
    for (size_t i = 0; i < q.steps.size(); i++) {
        const QuestStep &s = q.steps[i];
        std::string n = "Step " + std::to_string(i + 1) + " (" + s.kind + "): ";
        if ((s.kind == "catch" || s.kind == "show") && s.species <= 0) bad(n + "which species");
        if (s.kind == "collect" && s.spots.empty()) bad(n + "no spots yet");
        if (s.kind == "item" && s.item <= 0) bad(n + "which item");
        if (s.kind == "battle" && za) bad(n + "Z-A can't start a battle from a script");
        if (s.kind == "battle" && s.encounter.empty()) bad(n + "which encounter (poke_event_encount: aipom01...)");
        if (s.kind == "time" && !za) bad(n + "Arceus: no reader of its clock yet");
        if (s.kind == "talk" || s.kind == "show" || s.kind == "item" || s.kind == "battle") {
            bool found = s.npc == "giver" || s.npc.empty();
            for (const QuestNpc &m : q.npcs) found = found || m.name == s.npc;
            if (!found) bad(n + "no character named " + s.npc);
        }
    }
    return e;
}

// ---------------------------------------------------------------- files
static bool read_text(const std::string &p, std::string &out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream s;
    s << f.rdbuf();
    out = s.str();
    return true;
}
static bool write_text(const std::string &p, const std::string &t, std::string &err) {
    std::error_code ec;
    fs::create_directories(fs::path(p).parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f || !(f << t)) { err = "can't write " + p; return false; }
    return true;
}
std::vector<std::string> quest_ids(const std::string &lua_dir) {
    std::vector<std::string> v;
    std::error_code ec;
    if (lua_dir.empty() || !fs::is_directory(lua_dir + "/quests", ec)) return v;
    for (const auto &e : fs::directory_iterator(lua_dir + "/quests", ec))
        if (e.path().extension() == ".json") v.push_back(e.path().stem().string());
    std::sort(v.begin(), v.end());
    return v;
}
bool quest_load(const std::string &lua_dir, const std::string &id, QuestDef &q, std::string &err) {
    std::string t;
    if (!read_text(lua_dir + "/quests/" + id + ".json", t)) { err = "can't read quests/" + id + ".json"; return false; }
    return quest_from_json(t, q, err);
}
static bool write_loader(const std::string &lua_dir, std::string &err) {
    return write_text(lua_dir + "/quests.lua", quests_loader(quest_ids(lua_dir)), err);  // (also what makes a running game reload)
}
bool quest_save(const std::string &lua_dir, const QuestDef &q, bool za, std::string &err) {
    if (lua_dir.empty()) { err = "open a mod first"; return false; }
    if (q.id.empty()) { err = "the quest needs an id"; return false; }
    std::string d = lua_dir + "/quests/";
    return write_text(d + q.id + ".json", quest_to_json(q), err) && write_text(d + q.id + ".lua", quest_to_lua(q, za), err) && write_loader(lua_dir, err);
}
bool quest_remove(const std::string &lua_dir, const std::string &id, std::string &err) {
    std::error_code ec;
    fs::remove(lua_dir + "/quests/" + id + ".json", ec);
    fs::remove(lua_dir + "/quests/" + id + ".lua", ec);
    return write_loader(lua_dir, err);
}

QuestDef quest_example(bool za, const float at[3], const std::string &area) {
    QuestDef q;
    q.id = "new_quest", q.title = "A New Quest", q.area = za ? "" : area;
    q.description = "Someone here needs a hand.";
    q.giver.name = "Client";
    q.giver.pos = {at[0], at[1], at[2]};
    q.offer = {"Hello there! Could you help me with something?"};
    q.accept = {"Thank you! Talk to me again when you're done."};
    q.progress = {"Any luck?"};
    q.done = {"You did it! Here, take this."};
    q.after = {"Thanks again for your help!"};
    QuestStep go;
    go.kind = "go", go.pos = {at[0] + 10, at[1], at[2]}, go.place = "the spot nearby";
    q.steps.push_back(go);
    q.items.push_back({za ? 4 : 1710, 5, "Poke Ball"});
    return q;
}

}  // namespace ls
