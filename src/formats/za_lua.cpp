#include "za_lua.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <thread>
#include <unordered_map>

#include "lua54c.h"

namespace ls {

namespace {

const char *const kEventsPath = "script/lua/bin/release/event_ik/event_ik.blua";
const char *const kMainPath = "script/lua/bin/release/main/main.blua";
const char *const kMorePaths[] = {"script/lua/bin/release/main_dynamic/main_dynamic.blua", "script/lua/bin/release/dll_util/dll_util.blua"};  // (their strings: more names)
const char *const kMainBody = "FD8D5F3745B4B5174";  // (F + hash("mainBody"): every event's entry)

// names no string of the chunks holds: Haxe's own, and ones worked out elsewhere (the research notes' list)
const char *const kMembers[] = {
    "mainBody", "OnEnd", "OnStart", "OnUpdate", "OnFinish", "new", "_new", "super", "toString", "iterator", "hasNext",
    "next", "length", "push", "pop", "shift", "unshift", "get", "set", "exists", "remove", "keys", "concat", "join",
    "indexOf", "copy", "splice", "slice", "map", "filter", "instance", "GetInstance", "Main", "main", "Start", "Stop",
    "Wait", "Run", "Exec", "Execute", "Finalize", "Terminate", "Reset", "Clear", "Enter", "Exit", "Begin", "Load",
    "Unload", "Open", "Close", "Show", "Hide", "Enable", "Disable", "Cancel", "Skip", "Talk", "Message", "Select",
    "Yield", "yield", "Sleep", "Spawn", "Despawn", "Create", "Destroy", "Init", "Initialize", "Setup", "IsSetup",
    "Update", "PreUpdate", "PostUpdate", "Suspend", "Resume", "Pause", "Play", "End", "IsFinished", "Move", "Detach",
    "Info", "Warning", "Error", "Report", "Random", "Sign", "Lerp", "CatmullRom", "fmod", "DegreeToRadian",
    "RadianToDegree", "Scene", "GetPos", "SetScale", "AddItem", "BattleStart", "Fade", "FadeIn", "FadeOut", "FadeWait",
    "ExecuteScript", "CFunc_CallEvent", "CreatePartner", "CreateRotomPhoneLooseWait", "ShowMessageWindow",
    "ShowContextMenu", "PlayAnimation", "PostEventGlobal", "LoadLightScene", "FixLight", "FixGameTime", "ResetParam",
    "EnableInvisible", "DisableCulling", "EnableEyeAdaptation", "OverwriteAreaLight", "IsActivePlayingId",
    "IsSkillSet", "GetLocalRotation", "SetLocalRotation", "GetWorldRotation", "AnshaLookAtMenu", "LookAt_ObjOfs",
    "Camera_Shake", "AddChrLimitPriorityTag", "AddTag_NoRegisterPerception_ForEvent",
};
const char *const kClasses[] = {
    "Std", "Math", "StringTools", "Reflect", "Type", "EReg", "Array", "String", "StringBuf", "Lambda", "Date", "Xml",
    "haxe.Log", "haxe.ds.StringMap", "haxe.ds.IntMap", "haxe.ds.ObjectMap", "haxe.ds.List", "haxe.Exception",
    "haxe.ValueException", "haxe.iterators.ArrayIterator", "haxe.iterators.ArrayKeyValueIterator", "lua.Boot",
    "lua.UserData", "lua.Thread", "lua.Coroutine", "lua.PairTools", "Main",
};

// the chunk's locals holding Haxe's own classes (methods reach them as upvalues): known by a field stored into them
const char *const kLocalClass[][2] = {
    {"__cast", "Boot"}, {"__instanceof", "Boot"}, {"fromCharCode", "String"}, {"isNaN", "Math"}, {"parseFloat", "Std"},
    {"replace", "StringTools"}, {"thrown", "Exception"}, {"callStack", "CallStack"},
};

// words member names are made of (with the parts of the names found: joined two or three at a time, Z-A's commands
// being named that way - Camera_Move_Angle, HideMessageWindow, FObj_LookAt_Pos)
const char *const kParts =
    "Talk Msg Message Wait Window Open Close Fade In Out Start End Camera Play Stop Sound Se SE Bgm BGM Voice Motion Anim "
    "Effect Eff Flag Work Get Set Add Remove Reset Is Check Create Delete Load Unload Request Event Ev Pokemon Poke Player "
    "Npc NPC Item Money Move Turn Look LookAt Face Emotion Balloon Icon Select Yes No Choice Menu Result Show Hide Visible "
    "Invisible Enable Disable Obj Chr Char Model Pos Rot Ang Scale Time Frame Sec Speed Rate Blend Lock Unlock Input Pad "
    "Key Button Screen Light Weather Demo Cut Scene Timeline Battle Btl Trainer Party Box Area Zone Map Field Warp Teleport "
    "Async Sync For Finish Done Ready Name Id ID Num Count Index Value Param Text Label Sys System Global Local Me Ui UI Hud "
    "HUD Log Debug Print Call Run Exec Jump Goto Spawn Despawn Appear Disappear Pause Resume Cancel Skip Next Prev Begin "
    "Mode State Status Target Dir Direction Path Point Route Navi To From With Without All Each Off On Front Back Left "
    "Right Up Down Head Body Eye Mouth Expression Lip Bone Attach Detach Parent Child Root World Offset Distance Range "
    "Radius Angle Degree Radian Vec Vector Color Alpha Black White Interval Delay Timer Clock Day Night Hour Minute "
    "Change Facial Ex Once Loop Fix Free Release Hold Keep Clear Save Restore Push Pop Enter Leave Exit Speak Ask Confirm "
    "Decide Display Draw Refresh Apply Mark Marker Pin Guide Arrow Nav Quest Mission Sub Main Story Phase Step Progress "
    "Reward Give Take Receive Send Gift Trade Shop Buy Sell Bag Ball Catch Capture Heal Recover Sleep Wake Sit Stand Walk "
    "Dash Ride Fly Swim Fall Mega Evolve Rotom Phone Partner Rival Member Team Group Fixed Free Rand Random Rate Ratio "
    "Info Data List Table Array Tag Tags Type Kind Category Level Lv Exp Hp HP Stat Status Skill Waza Tokusei Ability";

bool hex_upper(const std::string &s, size_t from) {
    for (size_t k = from; k < s.size(); k++)
        if (!((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'A' && s[k] <= 'F'))) return false;
    return true;
}
bool is_id(const std::string &s) { return s.size() == 17 && (s[0] == 'C' || s[0] == 'S' || s[0] == 'F') && hex_upper(s, 1); }
bool is_native(const std::string &s) { return s.size() == 9 && (s[0] == 'c' || s[0] == 'f') && hex_upper(s, 1); }

uint64_t fnv(uint64_t h, const std::string &s) {
    for (unsigned char c : s) h = (h ^ c) * 0x100000001B3ull;
    return h;
}
const uint64_t kBasis = 0xCBF29CE484222645ull;
uint32_t fnv32(const std::string &s) {
    uint32_t h = 0x811C9DC5u;
    for (unsigned char c : s) h = (h ^ c) * 0x01000193u;
    return h;
}
std::string id_of(char k, uint64_t h) {
    char b[24];
    std::snprintf(b, sizeof b, "%c%016llX", k, (unsigned long long)h);
    return b;
}
std::string native_of(char k, uint32_t h) {
    char b[16];
    std::snprintf(b, sizeof b, "%c%08X", k, h);
    return b;
}
std::string short_name(const std::string &full) {
    size_t d = full.rfind('.');
    return d == std::string::npos ? full : full.substr(d + 1);
}

void each_fn(const Lua54Proto &f, const std::function<void(const Lua54Proto &)> &fn) {
    fn(f);
    for (const Lua54Proto &p : f.protos) each_fn(p, fn);
}

bool read_path(Game &g, const std::string &p, Bytes &out, std::string &err) {
    int fi = g.find(fnv1a64(p));
    if (fi < 0) { err = "no " + p + " (not Z-A?)"; return false; }
    if (g.files()[(size_t)fi].path.empty()) g.names().add(p), g.refresh_names();  // (named: the mod's copy is read first)
    return g.read(g.files()[(size_t)fi], out, err);
}

}  // namespace

bool ZaLua::load(Game &g, std::string &err) {
    if (loaded_) return true;
    Bytes eb, mb;
    if (!read_path(g, kEventsPath, eb, err) || !read_path(g, kMainPath, mb, err)) return false;
    ZaLua z;
    if (!lua54_read(eb, z.ev_, err) || !lua54_read(mb, z.main_, err)) { err = "event scripts: " + err; return false; }
    *this = std::move(z);
    for (const char *p : kMorePaths) {
        Bytes b;
        std::string e2;
        Lua54Proto f;
        if (read_path(g, p, b, e2) && lua54_read(b, f, e2)) more_.push_back(std::move(f));
    }
    static int loads = 0;
    serial_ = ++loads;
    reindex();
    loaded_ = true;
    return true;
}

void ZaLua::reindex() {
    events_.clear(), event_at_.clear(), names_.clear(), refs_.clear(), by_class_.clear(), reg_names_.clear();
    code_to_name_.clear(), code_to_id_.clear(), code_lits_.clear();
    // the factory: a string compared (EQ with the LOADK before it, or EQK), then within a few instructions a class
    // id and its "new"
    each_fn(main_, [&](const Lua54Proto &f) {
        auto str = [&](int k) -> const std::string * { return k >= 0 && k < (int)f.k.size() && f.k[k].kind == LuaConst::Str ? &f.k[k].s : nullptr; };
        static const int EQ = lua54_op("EQ"), EQK = lua54_op("EQK"), LOADK = lua54_op("LOADK"), GETTABUP = lua54_op("GETTABUP"),
                         GETFIELD = lua54_op("GETFIELD");
        for (size_t pc = 0; pc < f.code.size(); pc++) {
            Lua54Ins i = lua54_decode(f.code[pc]);
            const std::string *nm = nullptr;
            if (i.op == EQK) nm = str(i.b);
            else if (i.op == EQ && pc > 0) {
                Lua54Ins p = lua54_decode(f.code[pc - 1]);
                if (p.op == LOADK && (p.a == i.a || p.a == i.b)) nm = str(p.bx);
            }
            if (!nm || nm->empty() || is_id(*nm)) continue;
            std::string cls;
            for (size_t q = pc + 2; q < std::min(pc + 8, f.code.size()) && cls.empty(); q++) {
                Lua54Ins j = lua54_decode(f.code[q]);
                const std::string *s = j.op == LOADK ? str(j.bx) : j.op == GETTABUP || j.op == GETFIELD ? str(j.c) : nullptr;
                if (!s || s->size() != 17 || (*s)[0] != 'C' || !is_id(*s)) continue;
                for (size_t r = q + 1; r < std::min(q + 4, f.code.size()); r++) {
                    Lua54Ins n = lua54_decode(f.code[r]);
                    if (n.op == GETFIELD && str(n.c) && *str(n.c) == "new") { cls = *s; break; }
                }
            }
            if (!cls.empty() && !event_at_.count(*nm)) event_at_[*nm] = events_.size(), events_.push_back(ZaLuaEvent{*nm, cls});
        }
    });
    {  // (event_ik's locals: "Boot" for the one __cast is stored into; "_hxClasses" for the one every class is)
        static const int SETFIELD = lua54_op("SETFIELD"), SETTABLE = lua54_op("SETTABLE"), LOADK = lua54_op("LOADK");
        std::map<int, std::set<std::string>> keys;
        std::map<int, int> loaded;  // (register -> the constant a LOADK last put there: SETTABLE's keys past 255)
        auto str = [&](int k) { return k >= 0 && k < (int)ev_.k.size() && ev_.k[(size_t)k].kind == LuaConst::Str; };
        for (uint32_t c : ev_.code) {
            Lua54Ins i = lua54_decode(c);
            if (i.op == LOADK) loaded[i.a] = i.bx;
            else if (i.op == SETFIELD && str(i.b)) keys[i.a].insert(ev_.k[(size_t)i.b].s);
            else if (i.op == SETTABLE && loaded.count(i.b) && str(loaded[i.b])) keys[i.a].insert(ev_.k[(size_t)loaded[i.b]].s);
        }
        for (auto &[r, ks] : keys) {
            for (auto &kc : kLocalClass) if (ks.count(kc[0])) { reg_names_[r] = kc[1]; break; }
            size_t cls = (size_t)std::count_if(ks.begin(), ks.end(), [](const std::string &k) { return is_id(k) && k[0] == 'C'; });
            if (!reg_names_.count(r) && cls > 100) reg_names_[r] = "_hxClasses";
        }
    }
    ev_members_ = lua54_haxe_members(ev_);
    main_members_ = lua54_haxe_members(main_);
    for (size_t k = 0; k < ev_members_.size(); k++) by_class_[ev_members_[k].cls].push_back(k);
    build_names();
}

void ZaLua::restore(const Snapshot &s) {
    ev_ = s.ev, main_ = s.main, main_dirty_ = s.main_dirty, dirty_ = true;
    reindex();
}

namespace {
std::string class_of(const ZaLua &z, const std::string &event);
}

bool ZaLua::new_event(const std::string &event, const std::string &name, std::string &err) {
    if (!loaded_) { err = "the event scripts aren't read"; return false; }
    std::string tmpl = class_of(*this, event);
    if (tmpl.empty()) { err = "no event " + event; return false; }
    bool ok_name = !name.empty() && (std::isalpha((unsigned char)name[0]) || name[0] == '_') &&
                   std::all_of(name.begin(), name.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_'; });
    if (!ok_name) { err = "an event's name: letters, digits and _ (Ev_my_event_01)"; return false; }
    if (this->event(name)) { err = name + " is taken"; return false; }
    std::string id = id_of('C', fnv(kBasis, "event_ik." + name));  // (as the game's own: C + FNV-1a 64 of event_ik.<name>)
    if (names_.count(id) || by_class_.count(id)) { err = name + "'s class is taken"; return false; }
    static const int GETUPVAL = lua54_op("GETUPVAL"), LOADK = lua54_op("LOADK"), GETTABLE = lua54_op("GETTABLE"), SETTABLE = lua54_op("SETTABLE"),
                     MOVE = lua54_op("MOVE"), CALL = lua54_op("CALL"), CLOSURE = lua54_op("CLOSURE"), LOADTRUE = lua54_op("LOADTRUE"),
                     RETURN = lua54_op("RETURN"), EQ = lua54_op("EQ"), JMP = lua54_op("JMP"), GETFIELD = lua54_op("GETFIELD"),
                     TAILCALL = lua54_op("TAILCALL");
    Lua54Proto &m = ev_;
    // the main function's registers Haxe builds classes with: its _hx_e (MOVE x+2 H; CALL - "_ENV[cls] = H()") and
    // _hxClasses (SETTABLE R <cls> <class> - "R[cls] = cls"), found by the template's own lines
    int kt = -1;
    for (size_t k = 0; k < m.k.size() && kt < 0; k++) if (m.k[k].kind == LuaConst::Str && m.k[k].s == tmpl) kt = (int)k;
    int hx_e = -1, hx_classes = -1;
    std::map<int, std::string> held;  // (a register: the class id a LOADK put there)
    for (size_t pc = 0; pc + 1 < m.code.size() && (hx_e < 0 || hx_classes < 0); pc++) {
        Lua54Ins i = lua54_decode(m.code[pc]);
        if (i.op == LOADK) { if (i.bx < (int)m.k.size() && m.k[(size_t)i.bx].kind == LuaConst::Str) held[i.a] = m.k[(size_t)i.bx].s; else held.erase(i.a); continue; }
        if (i.op == MOVE && hx_e < 0 && held.count(i.a - 1) && held[i.a - 1] == tmpl) {
            Lua54Ins c = lua54_decode(m.code[pc + 1]), st = pc + 2 < m.code.size() ? lua54_decode(m.code[pc + 2]) : Lua54Ins{};
            if (c.op == CALL && c.a == i.a && st.op == SETTABLE && st.c == i.a) hx_e = i.b;
        }
        if (i.op == SETTABLE && hx_classes < 0 && held.count(i.b) && held[i.b] == tmpl && i.a < 57 && !i.k) hx_classes = i.a;
        if (i.op != GETUPVAL && i.op != GETTABLE) held.erase(i.a);
    }
    if (kt < 0 || hx_e < 0 || hx_classes < 0) { err = event + "'s class isn't built as expected"; return false; }
    // where: before the main function's last returns (and no jump goes past there)
    size_t at = m.code.size();
    while (at > 0 && lua54_decode(m.code[at - 1]).op == RETURN) at--;
    for (size_t pc = 0; pc < at; pc++) {
        Lua54Ins i = lua54_decode(m.code[pc]);
        if (i.op == JMP && (long)pc + 1 + i.sj >= (long)at) { err = "event_ik's main function doesn't end as expected"; return false; }
    }
    auto K = [&](Lua54Proto &f, const std::string &s) {  // (a string constant's index: the one there, or a new one)
        for (size_t k = 0; k < f.k.size(); k++) if (f.k[k].kind == LuaConst::Str && f.k[k].s == s) return (int)k;
        LuaConst c;
        c.kind = LuaConst::Str, c.s = s;
        f.k.push_back(c);
        return (int)f.k.size() - 1;
    };
    // the template's functions copied (its class id inside them: the new one's)
    std::function<void(Lua54Proto &)> rename = [&](Lua54Proto &f) {
        for (LuaConst &c : f.k) if (c.kind == LuaConst::Str && c.s == tmpl) c.s = id;
        for (Lua54Proto &q : f.protos) rename(q);
    };
    std::vector<std::pair<Lua54Member, int>> copies;  // (the member, its copy's index in main's functions)
    for (const Lua54Member &mb : members_of(tmpl)) {
        if (mb.fn < 0 || mb.fn >= (int)m.protos.size()) continue;
        Lua54Proto c = m.protos[(size_t)mb.fn];
        rename(c);
        m.protos.push_back(std::move(c));
        copies.push_back({mb, (int)m.protos.size() - 1});
    }
    // the class built - the lines Haxe writes for one, in its order
    int b = m.max_stack;
    if (b + 6 > 250) { err = "event_ik's main function has no registers to spare"; return false; }
    int kid = K(m, id), kproto = K(m, "prototype"), ktmpl = K(m, tmpl);
    std::vector<uint32_t> code;
    auto cls_in = [&](int r) { code.push_back(lua54_abc(GETUPVAL, r, 0, 0)), code.push_back(lua54_abx(LOADK, r + 1, kid)), code.push_back(lua54_abc(GETTABLE, r, r, r + 1)); };
    auto set_kv = [&](int t, int key, int v) { code.push_back(lua54_abx(LOADK, t + 1, key)); (void)v; };
    (void)set_kv;
    // _ENV[id] = _hx_e()
    code.push_back(lua54_abc(GETUPVAL, b, 0, 0)), code.push_back(lua54_abx(LOADK, b + 1, kid));
    code.push_back(lua54_abc(MOVE, b + 2, hx_e, 0)), code.push_back(lua54_abc(CALL, b + 2, 1, 2)), code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    for (auto &[mb, fi] : copies) {  // (statics: cls[key] = function)
        if (mb.method) continue;
        cls_in(b);
        code.push_back(lua54_abx(LOADK, b + 1, K(m, mb.key))), code.push_back(lua54_abx(CLOSURE, b + 2, fi)), code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    }
    // _hxClasses[id] = cls
    code.push_back(lua54_abx(LOADK, b, kid)), cls_in(b + 1), code.push_back(lua54_abc(SETTABLE, hx_classes, b, b + 1));
    // cls.__name__ = true; cls.prototype = _hx_e()
    cls_in(b), code.push_back(lua54_abx(LOADK, b + 1, K(m, "__name__"))), code.push_back(lua54_abc(LOADTRUE, b + 2, 0, 0)), code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    cls_in(b), code.push_back(lua54_abx(LOADK, b + 1, kproto)), code.push_back(lua54_abc(MOVE, b + 2, hx_e, 0)), code.push_back(lua54_abc(CALL, b + 2, 1, 2));
    code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    auto proto_in = [&](int r) { cls_in(r), code.push_back(lua54_abx(LOADK, r + 1, kproto)), code.push_back(lua54_abc(GETTABLE, r, r, r + 1)); };
    for (auto &[mb, fi] : copies) {  // (methods: cls.prototype[key] = function)
        if (!mb.method) continue;
        proto_in(b);
        code.push_back(lua54_abx(LOADK, b + 1, K(m, mb.key))), code.push_back(lua54_abx(CLOSURE, b + 2, fi)), code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    }
    // cls.prototype.__class__ = cls
    proto_in(b), code.push_back(lua54_abx(LOADK, b + 1, K(m, "__class__"))), cls_in(b + 2), code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    // cls.__super__ = <template>.__super__ (the template's own base)
    int ksup = K(m, "__super__");
    cls_in(b), code.push_back(lua54_abx(LOADK, b + 1, ksup));
    code.push_back(lua54_abc(GETUPVAL, b + 2, 0, 0)), code.push_back(lua54_abx(LOADK, b + 3, ktmpl)), code.push_back(lua54_abc(GETTABLE, b + 2, b + 2, b + 3));
    code.push_back(lua54_abx(LOADK, b + 3, ksup)), code.push_back(lua54_abc(GETTABLE, b + 2, b + 2, b + 3)), code.push_back(lua54_abc(SETTABLE, b, b + 1, b + 2));
    // setmetatable(cls.prototype, getmetatable(<template>.prototype)) - its methods inherited as the template's are
    code.push_back(lua54_abc(GETUPVAL, b, 0, 0)), code.push_back(lua54_abx(LOADK, b + 1, K(m, "setmetatable"))), code.push_back(lua54_abc(GETTABLE, b, b, b + 1));
    proto_in(b + 1);
    code.push_back(lua54_abc(GETUPVAL, b + 2, 0, 0)), code.push_back(lua54_abx(LOADK, b + 3, K(m, "getmetatable"))), code.push_back(lua54_abc(GETTABLE, b + 2, b + 2, b + 3));
    code.push_back(lua54_abc(GETUPVAL, b + 3, 0, 0)), code.push_back(lua54_abx(LOADK, b + 4, ktmpl)), code.push_back(lua54_abc(GETTABLE, b + 3, b + 3, b + 4));
    code.push_back(lua54_abx(LOADK, b + 4, kproto)), code.push_back(lua54_abc(GETTABLE, b + 3, b + 3, b + 4));
    code.push_back(lua54_abc(CALL, b + 2, 2, 2)), code.push_back(lua54_abc(CALL, b, 3, 1));
    // setmetatable(cls, {__index = <template>}): its static values (the main function's r57() sets them, before
    // this) read through from the template's
    static const int NEWTABLE = lua54_op("NEWTABLE"), EXTRAARG = lua54_op("EXTRAARG");
    code.push_back(lua54_abc(GETUPVAL, b, 0, 0)), code.push_back(lua54_abx(LOADK, b + 1, K(m, "setmetatable"))), code.push_back(lua54_abc(GETTABLE, b, b, b + 1));
    cls_in(b + 1);
    code.push_back(lua54_abc(NEWTABLE, b + 2, 1, 0)), code.push_back(lua54_abx(EXTRAARG, 0, 0));
    code.push_back(lua54_abx(LOADK, b + 3, K(m, "__index")));
    code.push_back(lua54_abc(GETUPVAL, b + 4, 0, 0)), code.push_back(lua54_abx(LOADK, b + 5, ktmpl)), code.push_back(lua54_abc(GETTABLE, b + 4, b + 4, b + 5));
    code.push_back(lua54_abc(SETTABLE, b + 2, b + 3, b + 4)), code.push_back(lua54_abc(CALL, b, 3, 1));
    m.code.insert(m.code.begin() + (long)at, code.begin(), code.end());
    m.max_stack = (uint8_t)(b + 6);
    // the factory (main.blua): if a0 == name then return _ENV[id].new() end, first
    const Lua54Proto *fp = nullptr;
    std::vector<int> fpath;
    {
        int most = 0;
        std::vector<int> path;
        std::function<void(const Lua54Proto &)> go = [&](const Lua54Proto &f) {
            int n = 0;
            for (uint32_t c : f.code) {
                Lua54Ins i = lua54_decode(c);
                if (i.op == lua54_op("EQK") && i.b < (int)f.k.size() && f.k[(size_t)i.b].kind == LuaConst::Str && this->event(f.k[(size_t)i.b].s)) n++;
            }
            if (n > most) most = n, fpath = path, fp = &f;
            for (size_t k = 0; k < f.protos.size(); k++) { path.push_back((int)k); go(f.protos[k]); path.pop_back(); }
        };
        go(main_);
    }
    if (!fp || fp->params < 1 || fp->vararg) { err = "main.blua's event factory isn't as expected"; return false; }
    Lua54Proto *f = const_cast<Lua54Proto *>(lua54_proto(main_, fpath));
    int knew = -1;
    for (size_t k = 0; k < f->k.size() && k < 256; k++) if (f->k[k].kind == LuaConst::Str && f->k[k].s == "new") knew = (int)k;
    if (knew < 0) { err = "main.blua's event factory isn't as expected (no \"new\")"; return false; }
    std::vector<uint32_t> br = {
        lua54_abx(LOADK, 1, K(*f, name)), lua54_abc(EQ, 0, 1, 0, 0), lua54_sj(JMP, 6),
        lua54_abc(GETUPVAL, 1, 0, 0), lua54_abx(LOADK, 2, K(*f, id)), lua54_abc(GETTABLE, 1, 1, 2), lua54_abc(GETFIELD, 1, 1, knew),
        lua54_abc(TAILCALL, 1, 1, 0), lua54_abc(RETURN, 1, 0, 0)};
    f->code.insert(f->code.begin(), br.begin(), br.end());
    if (f->max_stack < 3) f->max_stack = 3;
    dirty_ = true, main_dirty_ = true;
    reindex();
    names_[id] = "event_ik." + name;  // (named: the factory names it too, should the hash candidates miss it)
    if (!this->event(name)) { err = "the new event didn't read back"; return false; }
    return true;
}

void ZaLua::build_names() {
    // the ids in use (and by how many functions)
    std::set<std::string> ids, natives;
    auto scan = [&](const Lua54Proto &f) {
        for (const LuaConst &c : f.k) {
            if (c.kind != LuaConst::Str) continue;
            if (is_id(c.s)) ids.insert(c.s), refs_[c.s]++;
            else if (is_native(c.s)) natives.insert(c.s), refs_[c.s]++;
        }
    };
    each_fn(ev_, scan), each_fn(main_, scan);
    // candidates: every string and the identifiers in it; packages: main.blua's lower-case ones
    std::set<std::string> words, pkgs, class_words;
    auto add = [&](const std::string &s, bool from_main) {
        if (s.empty() || s.size() > 96 || is_id(s) || is_native(s)) return;
        words.insert(s);
        for (size_t i = 0; i < s.size();) {
            if (!(std::isalpha((unsigned char)s[i]) || s[i] == '_')) { i++; continue; }
            size_t j = i;
            while (j < s.size() && (std::isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
            std::string t = s.substr(i, j - i);
            words.insert(t);
            if (from_main) {
                bool lower = std::all_of(t.begin(), t.end(), [](char c) { return std::islower((unsigned char)c) || std::isdigit((unsigned char)c) || c == '_'; });
                if (lower && t.size() >= 2 && t.size() <= 20) pkgs.insert(t);
                if (std::isupper((unsigned char)t[0])) class_words.insert(t);
            }
            i = j;
        }
    };
    each_fn(ev_, [&](const Lua54Proto &f) { for (const LuaConst &c : f.k) if (c.kind == LuaConst::Str) add(c.s, false); });
    each_fn(main_, [&](const Lua54Proto &f) { for (const LuaConst &c : f.k) if (c.kind == LuaConst::Str) add(c.s, true); });
    for (const Lua54Proto &m : more_) each_fn(m, [&](const Lua54Proto &f) { for (const LuaConst &c : f.k) if (c.kind == LuaConst::Str) add(c.s, true); });
    for (const char *w : kMembers) words.insert(w);
    pkgs.insert("event_ik"), pkgs.insert("main"), pkgs.insert("event");
    auto hit = [&](const std::string &id, const std::string &name) {
        if ((ids.count(id) || natives.count(id)) && !names_.count(id)) names_[id] = name;
    };
    // the factory's events first: their classes, "event_ik.<name>" when the hash agrees
    for (const ZaLuaEvent &e : events_) {
        std::string full = "event_ik." + e.name;
        if (id_of('C', fnv(kBasis, full)) == e.cls) names_[e.cls] = full;
        else if (!names_.count(e.cls)) names_[e.cls] = "?." + e.name;  // (named by the factory only: its package unknown)
    }
    const uint64_t ev_pre = fnv(kBasis, "event_ik."), main_pre = fnv(kBasis, "main.");
    std::set<std::string> base = words;  // (Haxe's property accessors; the first letter's case the other way)
    for (const std::string &w : base) {
        words.insert("get_" + w), words.insert("set_" + w);
        std::string v = w;
        v[0] = std::isupper((unsigned char)v[0]) ? (char)std::tolower((unsigned char)v[0]) : (char)std::toupper((unsigned char)v[0]);
        words.insert(v);
    }
    for (const std::string &w : words) {
        uint64_t h = fnv(kBasis, w);
        hit(id_of('S', h), w), hit(id_of('F', h), w);
        hit(native_of('c', fnv32(w)), w), hit(native_of('f', fnv32(w)), w);
        hit(native_of('c', (uint32_t)h), w), hit(native_of('f', (uint32_t)h), w);
        hit(native_of('c', (uint32_t)(h >> 32)), w), hit(native_of('f', (uint32_t)(h >> 32)), w);
        if (std::isupper((unsigned char)w[0])) {
            hit(id_of('C', h), w);
            hit(id_of('C', fnv(ev_pre, w)), "event_ik." + w);
            hit(id_of('C', fnv(main_pre, w)), "main." + w);
        }
    }
    std::set<std::string> wide;  // (every piece of every string, capitalized: "msg_select_bed_01" -> Msg, Select, Bed)
    for (const std::string &w : base)
        for (size_t i = 0; i < w.size();) {
            if (!std::isalpha((unsigned char)w[i])) { i++; continue; }
            size_t j = i;
            while (j < w.size() && std::isalnum((unsigned char)w[j])) j++;
            if (j - i >= 2 && j - i <= 14) {
                std::string t = w.substr(i, j - i);
                t[0] = (char)std::toupper((unsigned char)t[0]);
                wide.insert(t);
            }
            i = j;
        }
    combine_names(ids, wide);
    for (const char *c : kClasses) hit(id_of('C', fnv(kBasis, c)), c), hit(id_of('C', fnv(main_pre, c)), std::string("main.") + c);
    for (const std::string &p : pkgs) {  // (<pkg>.<Class>, main.<pkg>.<Class>)
        uint64_t a = fnv(kBasis, p + "."), b = fnv(main_pre, p + ".");
        for (const std::string &w : class_words) hit(id_of('C', fnv(a, w)), p + "." + w), hit(id_of('C', fnv(b, w)), "main." + p + "." + w);
    }
}

void ZaLua::combine_names(const std::set<std::string> &ids, const std::set<std::string> &wide) {
    std::unordered_map<uint64_t, std::vector<std::string>> want;  // (hash -> the S / F ids still unnamed)
    for (const std::string &id : ids)
        if ((id[0] == 'S' || id[0] == 'F') && !names_.count(id)) want[std::stoull(id.substr(1), nullptr, 16)].push_back(id);
    for (int round = 0; round < 3 && !want.empty(); round++) {
        std::set<std::string> ps;
        for (size_t i = 0, j; i < std::strlen(kParts); i = j + 1) {
            j = std::strcspn(kParts + i, " ") + i;
            ps.insert(std::string(kParts + i, j - i));
        }
        for (auto &[id, nm] : names_) {  // (the names found: their parts, at '_' and at capitals)
            if (id[0] != 'S' && id[0] != 'F') continue;
            for (size_t i = 0; i < nm.size();) {
                size_t j = i + 1;
                while (j < nm.size() && nm[j] != '_' && !std::isupper((unsigned char)nm[j])) j++;
                if (nm[i] != '_') ps.insert(nm.substr(i, j - i));
                i = j;
            }
            for (size_t i = 0, j; i <= nm.size(); i = j + 1) {
                j = nm.find('_', i);
                if (j == std::string::npos) j = nm.size();
                if (j > i) ps.insert(nm.substr(i, j - i));
            }
        }
        std::vector<std::string> parts(ps.begin(), ps.end());
        std::vector<uint64_t> bloom(1 << 14, 0);  // (2^20 bits on the hashes' low bits: most candidates out at once)
        for (auto &[h, v] : want) bloom[(h >> 6) & 0x3FFF] |= 1ull << (h & 63);
        // the seeds: every part alone, then the names found cut after their second part or later
        // (FObj_Set, ShowMessage); each grown by one and two parts, on every core
        std::vector<std::pair<std::string, bool>> seeds;
        for (const std::string &a : parts) seeds.push_back({a, true});
        {
            std::set<std::string> heads;
            for (auto &[id, nm] : names_) {
                if (id[0] != 'S' && id[0] != 'F') continue;
                int n = 0;
                for (size_t k = 1; k <= nm.size(); k++)
                    if (k == nm.size() || nm[k] == '_' || (std::isupper((unsigned char)nm[k]) && nm[k - 1] != '_' && !std::isupper((unsigned char)nm[k - 1])))
                        if (++n >= 2) heads.insert(nm.substr(0, k));
            }
            for (const std::string &h : heads) seeds.push_back({h, false});
        }
        std::vector<std::vector<std::pair<uint64_t, std::string>>> hits(seeds.size());  // (per seed: deterministic order)
        std::atomic<size_t> next{0};
        auto work = [&]() {
            const size_t none = std::string::npos;
            for (size_t s; (s = next++) < seeds.size();) {
                const std::string &a = seeds[s].first;
                auto test = [&](uint64_t h, size_t b, size_t c, int sep) {  // (sep: joined with '_'; b / c: npos none)
                    if (!(bloom[(h >> 6) & 0x3FFF] >> (h & 63) & 1) || !want.count(h)) return;
                    std::string t = a;
                    if (b != none) t += (sep ? "_" : "") + parts[b];
                    if (c != none) t += (sep ? "_" : "") + parts[c];
                    hits[s].push_back({h, t});
                };
                uint64_t ha = fnv(kBasis, a), ha_ = fnv(ha, "_");
                if (seeds[s].second) test(ha, none, none, 0);
                for (size_t b = 0; b < parts.size(); b++) {
                    uint64_t hab = fnv(ha, parts[b]), hab_ = fnv(ha_, parts[b]), hab__ = fnv(hab_, "_");
                    test(hab, b, none, 0), test(hab_, b, none, 1);
                    for (size_t c = 0; c < parts.size(); c++) test(fnv(hab, parts[c]), b, c, 0), test(fnv(hab__, parts[c]), b, c, 1);
                }
            }
        };
        std::vector<std::thread> pool;
        for (unsigned k = 1; k < std::max(1u, std::thread::hardware_concurrency()); k++) pool.emplace_back(work);
        work();
        for (std::thread &t : pool) t.join();
        size_t found = 0;
        for (auto &v : hits)
            for (auto &[h, t] : v) {
                auto it = want.find(h);
                if (it == want.end()) continue;
                for (const std::string &id : it->second) names_[id] = t;
                want.erase(it), found++;
            }
        if (!found) break;
    }
    if (want.empty()) return;
    // then two at a time from every piece of every string (Show + Bed...), and after the names' heads
    std::vector<std::string> big(wide.begin(), wide.end()), seeds = big;
    for (auto &[id, nm] : names_) {
        if (id[0] != 'S' && id[0] != 'F') continue;
        int n = 0;
        for (size_t k = 1; k <= nm.size(); k++)
            if (k == nm.size() || nm[k] == '_' || (std::isupper((unsigned char)nm[k]) && nm[k - 1] != '_' && !std::isupper((unsigned char)nm[k - 1])))
                if (++n >= 1) seeds.push_back(nm.substr(0, k));
    }
    std::vector<uint64_t> bloom(1 << 14, 0);
    for (auto &[h, v] : want) bloom[(h >> 6) & 0x3FFF] |= 1ull << (h & 63);
    std::vector<std::vector<std::pair<uint64_t, std::string>>> hits(seeds.size());
    std::atomic<size_t> next{0};
    auto work = [&]() {
        for (size_t s; (s = next++) < seeds.size();) {
            uint64_t ha = fnv(kBasis, seeds[s]), ha_ = fnv(ha, "_");
            for (const std::string &b : big)
                for (uint64_t h : {fnv(ha, b), fnv(ha_, b)})
                    if ((bloom[(h >> 6) & 0x3FFF] >> (h & 63) & 1) && want.count(h)) hits[s].push_back({h, seeds[s] + (h == fnv(ha, b) ? "" : "_") + b});
        }
    };
    std::vector<std::thread> pool;
    for (unsigned k = 1; k < std::max(1u, std::thread::hardware_concurrency()); k++) pool.emplace_back(work);
    work();
    for (std::thread &t : pool) t.join();
    for (auto &v : hits)
        for (auto &[h, t] : v) {
            auto it = want.find(h);
            if (it == want.end()) continue;
            for (const std::string &id : it->second) names_[id] = t;
            want.erase(it);
        }
}

const ZaLuaEvent *ZaLua::event(const std::string &name) const {
    auto it = event_at_.find(name);
    return it == event_at_.end() ? nullptr : &events_[it->second];
}

std::string ZaLua::full_name(const std::string &id) const {
    auto it = names_.find(id);
    return it == names_.end() ? "" : it->second;
}

std::string ZaLua::name(const std::string &id) const {
    std::string f = full_name(id);
    return f.empty() || id[0] != 'C' ? f : short_name(f);
}

std::vector<Lua54Member> ZaLua::members_of(const std::string &cls) const {
    std::vector<Lua54Member> v;
    auto it = by_class_.find(cls);
    if (it != by_class_.end()) for (size_t k : it->second) v.push_back(ev_members_[k]);
    return v;
}

namespace {
// the event's class id (an event name, a class id or name; "" none) and its members to show: mainBody, the other
// methods, the statics; the constructor's (new, super) only with all
std::string class_of(const ZaLua &z, const std::string &event) {
    if (const ZaLuaEvent *e = z.event(event)) return e->cls;
    if (is_id(event) && event[0] == 'C') return event;
    for (auto &[id, nm] : z.names()) if (id[0] == 'C' && (nm == event || short_name(nm) == event)) return id;
    return "";
}
std::vector<Lua54Member> shown_members(const ZaLua &z, const std::string &cls, bool all) {
    std::vector<Lua54Member> ms = z.members_of(cls), out;
    auto rank = [&](const Lua54Member &m) {
        if (m.key == kMainBody) return 0;
        if (m.method) return 1;
        return m.key == "new" || m.key == "super" ? 3 : 2;
    };
    std::stable_sort(ms.begin(), ms.end(), [&](const Lua54Member &a, const Lua54Member &b) { return rank(a) < rank(b); });
    for (const Lua54Member &m : ms) if ((rank(m) < 3 || all) && m.fn >= 0 && m.fn < (int)z.events_chunk().protos.size()) out.push_back(m);
    return out;
}
}  // namespace

std::string ZaLua::method_head(const std::string &cn, const Lua54Member &m, std::vector<std::string> &ups, std::vector<std::string> &params) const {
    const Lua54Proto &p = ev_.protos[(size_t)m.fn];
    ups.clear(), params.clear();
    for (const auto &u : p.upvals) {
        auto rn = reg_names_.find(u.idx);
        ups.push_back(!u.instack ? (u.idx == 0 ? "_ENV" : "U" + std::to_string(u.idx)) : rn != reg_names_.end() ? rn->second : "r" + std::to_string(u.idx));
    }
    std::string ps;
    for (int a = 0; a < p.params; a++) {
        params.push_back(m.method && a == 0 ? "self" : "a" + std::to_string(a));
        if (!(m.method && a == 0)) ps += (ps.empty() ? "" : ", ") + params.back();
    }
    if (p.vararg) ps += std::string(ps.empty() ? "" : ", ") + "...";
    std::string mn = is_id(m.key) && !name(m.key).empty() ? name(m.key) : m.key;
    return "function " + cn + (m.method ? ":" : ".") + mn + "(" + ps + ")";
}

std::string ZaLua::script(const std::string &event, bool all) const {
    std::string cls = class_of(*this, event);
    if (cls.empty()) return "-- no event " + event + "\n";
    if (members_of(cls).empty()) return "-- " + event + ": class " + cls + " has no functions in event_ik\n";
    Lua54Rename rename = [this](const std::string &id) { return name(id); };
    std::string cn = name(cls).empty() ? cls : name(cls), full = full_name(cls);
    std::string o = "-- " + cn + ": class " + cls + (full.empty() || full[0] == '?' ? "" : " (" + full + ")") + "\n";
    for (const Lua54Member &m : shown_members(*this, cls, all)) {
        std::vector<std::string> ups, params;
        o += "\n" + method_head(cn, m, ups, params) + "  -- (event_ik function " + std::to_string(m.fn) + ")\n";
        o += lua54_decompile(ev_.protos[(size_t)m.fn], ups, 1, params, rename);
        o += "end\n";
    }
    return o;
}

ZaScriptListing ZaLua::listing(const std::string &event, bool all) const {
    ZaScriptListing L;
    std::string cls = class_of(*this, event);
    if (cls.empty()) return L;
    Lua54Rename rename = [this](const std::string &id) { return name(id); };
    std::string cn = name(cls).empty() ? cls : name(cls);
    for (const Lua54Member &m : shown_members(*this, cls, all)) {
        std::vector<std::string> ups, params;
        L.fns.push_back(ZaScriptFn{method_head(cn, m, ups, params), {m.fn}});
        for (auto &[path, sts] : lua54_listing(ev_, {m.fn}, ups, params, rename)) {
            std::vector<LuaStmt> &dst = L.stmts[path];
            dst = sts;
            for (LuaStmt &st : dst) st.text = za_script_aliases(st.text);
        }
    }
    return L;
}

std::vector<ZaScriptListing::Row> ZaScriptListing::rows() const {
    std::vector<Row> rows;
    for (const ZaScriptFn &m : fns) {
        rows.push_back(Row{nullptr, 0, m.title});
        for (auto &[path, sts] : stmts) {
            if (path.size() < m.path.size() || !std::equal(m.path.begin(), m.path.end(), path.begin())) continue;
            int extra = (int)(path.size() - m.path.size());
            if (extra) rows.push_back(Row{nullptr, extra, "(a function inside it)"});
            for (const LuaStmt &st : sts) rows.push_back(Row{&st, st.depth + extra, ""});
        }
    }
    return rows;
}

std::string za_value_text(const LuaConst &c) { return lua54_const_text(c); }

bool za_parse_value(const LuaConst &cur, const std::string &text, LuaConst &v, std::string &err) {
    v = cur;
    char *end = nullptr;
    switch (cur.kind) {
    case LuaConst::Str: v.s = text; return true;
    case LuaConst::Bool:
        if (text != "true" && text != "false") { err = "true or false"; return false; }
        v.b = text == "true";
        return true;
    case LuaConst::Int: case LuaConst::Num: {
        bool flt = cur.kind == LuaConst::Num || text.find_first_of(".eEnN") != std::string::npos;
        if (flt) v.kind = LuaConst::Num, v.n = std::strtod(text.c_str(), &end);
        else v.kind = LuaConst::Int, v.i = std::strtoll(text.c_str(), &end, 0);
        if (text.empty() || !end || *end) { err = "not a number: " + text; return false; }
        return true;
    }
    default: err = "this value can't be changed"; return false;
    }
}

bool ZaLua::set_value(const LuaKRef &r, const LuaConst &v, std::string &err) {
    if (!loaded_) { err = "the event scripts aren't read"; return false; }
    if (r.path.empty()) { err = "not an event's function"; return false; }
    if (!lua54_set_const(ev_, r, v, err)) return false;
    dirty_ = true;
    return true;
}

void ZaLua::restore_function(int fn, const Lua54Proto &p) {
    if (fn < 0 || fn >= (int)ev_.protos.size()) return;
    ev_.protos[(size_t)fn] = p;
    dirty_ = true;
}

bool ZaLua::save(Game &g, std::string &err) {
    int fi = g.find(fnv1a64(kEventsPath));
    if (fi < 0) { err = std::string("no ") + kEventsPath; return false; }
    g.names().add(kEventsPath), g.refresh_names();
    if (!g.write_mod(g.files()[(size_t)fi], lua54_write(ev_), err)) return false;
    if (main_dirty_) {  // (new events: the factory names them)
        int mi = g.find(fnv1a64(kMainPath));
        if (mi < 0) { err = std::string("no ") + kMainPath; return false; }
        g.names().add(kMainPath), g.refresh_names();
        if (!g.write_mod(g.files()[(size_t)mi], lua54_write(main_), err)) return false;
        main_dirty_ = false;
    }
    dirty_ = false;
    return true;
}

ZaLuaStats ZaLua::stats() const {
    ZaLuaStats s;
    for (auto &[id, n] : refs_) {
        bool named = names_.count(id) > 0;
        if (id[0] == 'C') {
            s.classes++, s.classes_named += named, s.class_refs += n, s.class_refs_named += named ? n : 0;
            s.classes_hashed += named && names_.at(id)[0] != '?';
        } else if (id[0] == 'S' || id[0] == 'F') s.members++, s.members_named += named, s.member_refs += n, s.member_refs_named += named ? n : 0;
        else s.natives++, s.natives_named += named, s.native_refs += n, s.native_refs_named += named ? n : 0;
    }
    s.events = events_.size();
    for (const ZaLuaEvent &e : events_) s.events_found += by_class_.count(e.cls) > 0;
    return s;
}

ZaLua &za_lua() {
    static ZaLua z;
    return z;
}

namespace {
bool lua_keyword(const std::string &w) {
    static const std::set<std::string> kw = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
                                             "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
    return kw.count(w) > 0;
}
bool lua_name(const std::string &w) {
    if (w.empty() || std::isdigit((unsigned char)w[0])) return false;
    return std::all_of(w.begin(), w.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_'; }) && !lua_keyword(w);
}
// Lua source's names (outside strings and comments) passed through fn
std::string lua_map_names(const std::string &src, const std::function<std::string(const std::string &)> &fn) {
    std::string o;
    o.reserve(src.size());
    auto longbracket = [&](size_t i) -> int {  // ([[ / [==[: its level; -1 none)
        if (src[i] != '[') return -1;
        size_t j = i + 1;
        while (j < src.size() && src[j] == '=') j++;
        return j < src.size() && src[j] == '[' ? (int)(j - i - 1) : -1;
    };
    auto skip_long = [&](size_t i, int lvl) {  // (past the closing ]==])
        std::string close = "]" + std::string((size_t)lvl, '=') + "]";
        size_t e = src.find(close, i);
        return e == std::string::npos ? src.size() : e + close.size();
    };
    for (size_t i = 0; i < src.size();) {
        char c = src[i];
        if (c == '-' && i + 1 < src.size() && src[i + 1] == '-') {  // (a comment)
            int lvl = i + 2 < src.size() ? longbracket(i + 2) : -1;
            size_t e = lvl >= 0 ? skip_long(i + 2, lvl) : src.find('\n', i);
            if (e == std::string::npos) e = src.size();
            o.append(src, i, e - i), i = e;
        } else if (c == '"' || c == '\'') {
            size_t j = i + 1;
            while (j < src.size() && src[j] != c && src[j] != '\n') j += src[j] == '\\' ? 2 : 1;
            j = std::min(j + 1, src.size());
            o.append(src, i, j - i), i = j;
        } else if (int lvl = longbracket(i); lvl >= 0) {
            size_t e = skip_long(i, lvl);
            o.append(src, i, e - i), i = e;
        } else if (std::isalpha((unsigned char)c) || c == '_') {
            size_t j = i;
            while (j < src.size() && (std::isalnum((unsigned char)src[j]) || src[j] == '_')) j++;
            o += fn(src.substr(i, j - i)), i = j;
        } else if (std::isdigit((unsigned char)c)) {  // (a number: its letters aren't names - 0x1F, 1e5)
            size_t j = i;
            while (j < src.size() && (std::isalnum((unsigned char)src[j]) || src[j] == '.' || ((src[j] == '+' || src[j] == '-') && (src[j - 1] == 'e' || src[j - 1] == 'E' || src[j - 1] == 'p' || src[j - 1] == 'P')))) j++;
            o.append(src, i, j - i), i = j;
        } else o += c, i++;
    }
    return o;
}
const std::pair<const char *, const char *> kAliases[] = {{"C0C062DE5AED06885", "Commands"}, {"C8B9E8071BDDC08BB", "Sound"}, {"CF74EC46ADA8DC783", "Message"}};
void strip_debug(Lua54Proto &p) {
    p.source.clear(), p.lineinfo.clear(), p.abslines.clear(), p.locals.clear(), p.upnames.clear();
    for (Lua54Proto &c : p.protos) strip_debug(c);
}
}  // namespace

void ZaLua::code_names(std::map<std::string, std::string> &to_name, std::map<std::string, std::string> &to_id, std::set<std::string> &lits) const {
    if (!code_to_name_.empty()) { to_name = code_to_name_, to_id = code_to_id_, lits = code_lits_; return; }  // (made once)
    lits.clear(), to_name.clear(), to_id.clear();
    each_fn(ev_, [&](const Lua54Proto &f) { for (const LuaConst &c : f.k) if (c.kind == LuaConst::Str && !is_id(c.s) && lua_name(c.s)) lits.insert(c.s); });
    std::map<std::string, std::vector<std::string>> by;  // (a name -> the ids shown by it)
    for (auto &[id, full] : names_) {
        std::string nm = name(id);
        if (lua_name(nm)) by[nm].push_back(id);
    }
    for (auto &[id, nm] : kAliases) by[nm].push_back(id);
    for (auto &[nm, ids] : by) {
        if (ids.size() != 1 || lits.count(nm)) continue;  // (shown by its id: the name would be read back as another)
        to_name[ids[0]] = nm, to_id[nm] = ids[0];
    }
    code_to_name_ = to_name, code_to_id_ = to_id, code_lits_ = lits;
}

std::map<std::string, int> ZaLua::chunk_locals() const {
    std::map<std::string, int> out;
    for (const Lua54Proto &c : ev_.protos)
        for (const auto &u : c.upvals)
            if (u.instack) {
                auto rn = reg_names_.find(u.idx);
                out[rn != reg_names_.end() ? rn->second : "r" + std::to_string(u.idx)] = u.idx;
            }
    return out;
}

int ZaLua::method_fn(const std::string &event, const std::string &method) const {
    std::string cls = class_of(*this, event);
    for (const Lua54Member &m : shown_members(*this, cls, true))
        if (m.key == method || name(m.key) == method) return m.fn;
    return -1;
}

std::vector<std::string> ZaLua::methods(const std::string &event) const {
    std::vector<std::string> v;
    for (const Lua54Member &m : shown_members(*this, class_of(*this, event), true)) v.push_back(name(m.key).empty() ? m.key : name(m.key));
    return v;
}

std::vector<std::pair<std::string, int>> ZaLua::commands() const {
    std::map<std::string, std::string> to_name, to_id;
    std::set<std::string> lits;
    code_names(to_name, to_id, lits);
    auto shown = [&](const std::string &id) { auto it = to_name.find(id); return it == to_name.end() ? id : it->second; };
    std::map<std::string, int> n;
    each_fn(ev_, [&](const Lua54Proto &f) {  // (a class read from _ENV into a register, then a field of it read)
        std::map<int, std::string> cls;
        for (uint32_t ins : f.code) {
            Lua54Ins d = lua54_decode(ins);
            const char *op = lua54_op_name(d.op);
            if (!op) continue;
            auto key = [&](int k) -> const std::string * { return k >= 0 && k < (int)f.k.size() && f.k[(size_t)k].kind == LuaConst::Str ? &f.k[(size_t)k].s : nullptr; };
            if (!std::strcmp(op, "GETTABUP")) {
                const std::string *k = key(d.c);
                if (k && k->size() == 17 && (*k)[0] == 'C' && is_id(*k)) cls[d.a] = *k;
                else cls.erase(d.a);
            } else if (!std::strcmp(op, "GETFIELD") && cls.count(d.b)) {
                const std::string *k = key(d.c);
                if (k) n[shown(cls[d.b]) + "." + shown(*k)]++;
                cls.erase(d.a);
            } else cls.erase(d.a);
        }
    });
    std::vector<std::pair<std::string, int>> v(n.begin(), n.end());
    std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.second > b.second; });
    return v;
}

std::string ZaLua::method_code(const std::string &event, const std::string &method, std::string *head) const {
    std::string cls = class_of(*this, event);
    std::map<std::string, std::string> to_name, to_id;
    std::set<std::string> lits;
    code_names(to_name, to_id, lits);
    for (const Lua54Member &m : shown_members(*this, cls, true)) {
        if (m.key != method && name(m.key) != method) continue;
        std::vector<std::string> ups, params;
        std::string cn = name(cls).empty() ? cls : name(cls), h = method_head(cn, m, ups, params);
        if (head) *head = h;
        Lua54Rename rename = [&](const std::string &id) { auto it = to_name.find(id); return it == to_name.end() ? std::string() : it->second; };
        return lua54_decompile(ev_.protos[(size_t)m.fn], ups, 0, params, rename, true);
    }
    return "";
}

bool ZaLua::set_method_code(const std::string &event, const std::string &method, const std::string &source, std::string &err) {
    if (!loaded_) { err = "the event scripts aren't read"; return false; }
    std::string cls = class_of(*this, event);
    const Lua54Member *mm = nullptr;
    std::vector<Lua54Member> ms = shown_members(*this, cls, true);
    for (const Lua54Member &m : ms) if (m.key == method || name(m.key) == method) mm = &m;
    if (!mm) { err = "no method " + method + " in " + event; return false; }
    std::vector<std::string> ups, params;
    std::string cn = name(cls).empty() ? cls : name(cls);
    method_head(cn, *mm, ups, params);
    const Lua54Proto &old = ev_.protos[(size_t)mm->fn];
    // the names back to ids
    std::map<std::string, std::string> to_name, to_id;
    std::set<std::string> lits;
    code_names(to_name, to_id, lits);
    std::map<std::string, int> locals = chunk_locals();
    std::string body = lua_map_names(source, [&](const std::string &w) {
        if (locals.count(w) || w == "self" || w == "_ENV") return w;
        auto it = to_id.find(w);
        return it == to_id.end() ? w : it->second;
    });
    // the wrapper: the chunk's locals (upvalues to be), the function with the method's parameters
    std::string pre = "local _ls_none";
    for (auto &[nm, r] : locals) pre += ", " + nm;
    std::string ps;
    for (const std::string &p : params) ps += (ps.empty() ? "" : ", ") + p;
    if (old.vararg) ps += std::string(ps.empty() ? "" : ", ") + "...";
    std::string src = pre + "\nreturn function(" + ps + ")\n" + body + "\nend\n";
    Bytes out;
    if (!lua54_compile(src, method, out, err, false)) {  // (not stripped: the upvalues' names say whose they are)  // ("method:12: ..." - the wrapper's two lines off)
        size_t c = err.find(':');
        int line = c == std::string::npos ? 0 : std::atoi(err.c_str() + c + 1);
        for (size_t at = err.find("at line "); at != std::string::npos; at = err.find("at line ", at + 8)) {  // (lines it names: the source's)
            int n = std::atoi(err.c_str() + at + 8);
            size_t e = err.find_first_not_of("0123456789", at + 8);
            if (n > 2) err.replace(at + 8, (e == std::string::npos ? err.size() : e) - (at + 8), std::to_string(n - 2));
        }
        int lines = (int)std::count(source.begin(), source.end(), '\n') + 1;
        if (line > 2 + lines) err = method + " (at its end)" + err.substr(err.find(':', c + 1));  // (an unclosed block / call)
        else if (line > 2) err = method + ":" + std::to_string(line - 2) + err.substr(err.find(':', c + 1));
        return false;
    }
    Lua54Proto chunk;
    if (!lua54_read(out, chunk, err) || chunk.protos.empty()) { if (err.empty()) err = "nothing compiled"; return false; }
    Lua54Proto fn = chunk.protos[0];
    // its upvalues: the method's own (_ENV: the chunk's), or the chunk's main function's registers
    std::vector<Lua54Proto::Up> nu;
    for (size_t i = 0; i < fn.upvals.size(); i++) {
        std::string nm = i < fn.upnames.size() ? fn.upnames[i] : "";
        auto own = std::find(ups.begin(), ups.end(), nm);
        if (own != ups.end()) nu.push_back(old.upvals[(size_t)(own - ups.begin())]);
        else if (nm == "_ENV") nu.push_back(Lua54Proto::Up{0, 0, 0});
        else if (locals.count(nm)) nu.push_back(Lua54Proto::Up{1, (uint8_t)locals[nm], 0});
        else { err = "it reads " + nm + ", which isn't one of the chunk's locals"; return false; }
    }
    fn.upvals = nu;
    // every field it reads, sets or calls a name the game has (an id, or a key the chunk already uses)
    std::string bad;
    std::function<void(const Lua54Proto &)> check = [&](const Lua54Proto &p) {
        for (uint32_t ins : p.code) {
            Lua54Ins d = lua54_decode(ins);
            const char *op = lua54_op_name(d.op);
            int k = -1;
            if (!op) continue;
            if (!std::strcmp(op, "GETFIELD") || !std::strcmp(op, "GETTABUP")) k = d.c;
            else if (!std::strcmp(op, "SETFIELD") || !std::strcmp(op, "SETTABUP")) k = d.b;
            else if (!std::strcmp(op, "SELF") && d.k) k = d.c;
            if (k < 0 || k >= (int)p.k.size() || p.k[(size_t)k].kind != LuaConst::Str) continue;
            const std::string &key = p.k[(size_t)k].s;
            if (!is_id(key) && !lits.count(key) && bad.empty()) bad = key;
        }
        for (const Lua54Proto &c : p.protos) check(c);
    };
    check(fn);
    if (!bad.empty()) { err = bad + ": not a name the game's scripts have (a command or field misspelt?)"; return false; }
    strip_debug(fn);
    fn.line = old.line, fn.last_line = old.last_line;
    ev_.protos[(size_t)mm->fn] = std::move(fn);
    dirty_ = true;
    return true;
}

std::string za_event_script(Game &g, const std::string &event) {
    std::string err;
    if (!za_lua().load(g, err)) return "-- " + err + "\n";
    bool used = false;
    std::string s = za_script_aliases(za_lua().script(event), &used);
    if (used) s = "-- (Commands, Sound, Message: the editor's names for framework classes whose real names aren't known)\n" + s;
    return s;
}

std::string za_script_aliases(const std::string &text, bool *used) {
    // (the framework classes every event calls whose real names aren't known: names of the editor's, from what they do)
    static const std::pair<const char *, const char *> alias[] = {
        {"C0C062DE5AED06885", "Commands"}, {"C8B9E8071BDDC08BB", "Sound"}, {"CF74EC46ADA8DC783", "Message"}};
    std::string s = text;
    for (auto &[h, n] : alias)
        for (size_t p = s.find(h); p != std::string::npos; p = s.find(h, p + std::strlen(n))) {
            s.replace(p, std::strlen(h), n);
            if (used) *used = true;
        }
    return s;
}

}  // namespace ls
