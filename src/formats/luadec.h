// Lua 5.3 bytecode (Arceus's event scripts: bin/haxe/release/event/*.blua, Haxe compiled to Lua, then to bytecode):
// read into its functions, and decompiled to readable Lua - each function's registers folded back into expressions,
// forward jumps into if / else blocks and backward ones into loops where they nest, labels and gotos where they don't.
// Format (lundump.c 5.3): header "\x1bLua" 0x53 0 "\x19\x93\r\n\x1a\n" + type sizes + 0x5678 + 370.5, the main
// function's upvalue count, then functions: source, lines, params, vararg, max stack, code (u32: op 6 bits, A 8, C 9,
// B 9 / Bx 18 / Ax 26), constants, upvalues, inner functions, debug (lines, locals, upvalue names).
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct LuaConst {
    enum Kind { Nil, Bool, Int, Num, Str } kind = Nil;
    bool b = false;
    int64_t i = 0;
    double n = 0;
    std::string s;
};

struct LuaProto {
    std::string source;
    int line = 0, last_line = 0;
    uint8_t params = 0, vararg = 0, max_stack = 0;
    std::vector<uint32_t> code;
    std::vector<LuaConst> k;
    std::vector<std::pair<uint8_t, uint8_t>> upvals;  // (in stack, index)
    std::vector<LuaProto> protos;
    std::vector<int> lines;
    struct Local { std::string name; int from = 0, to = 0; };
    std::vector<Local> locals;
    std::vector<std::string> upnames;
};

// a constant as one instruction uses it: the function (inner-function indices from the chunk's), the instruction, which
// of its operands ('x' LOADK's Bx, 'b' / 'c' an RK operand, 'a' LOADKX's EXTRAARG; 5.4 also: 'i' LOADI / LOADF's
// sBx, 's' EQI... 's sB, 'o' LOADTRUE / LOADFALSE - values in the instruction itself, k -1) and the constant's index;
// key: a table key / field name rather than a value
struct LuaKRef { std::vector<int> path; int pc = 0; char field = 'x'; int k = 0; bool key = false; };
struct LuaStmt { std::string text; std::vector<LuaKRef> ks; int depth = 0; };  // (a decompiled statement and its constants)
struct LuaMethod { std::string cls, name; std::vector<int> path; };  // (a class method: "Body" of Ev_main_000040)
struct LuaListing {
    std::vector<LuaMethod> methods;
    std::map<std::vector<int>, std::vector<LuaStmt>> stmts;  // (each function's statements, by path)
};
LuaListing lua_listing(const LuaProto &main);
// the method at path as Lua 5.3 source that compiles in the editor's wrapper ("local r20 / return function(a0) / local
// self = a0 / local function H(s) ..."): its registers locals declared at the top, name hashes as H("x"), the command
// package as r20, loops as while, gotos only where no block form was found; what it can't express is marked "-- !!"
// (notes: a line about each)
std::string lua_editable(const LuaProto &main, const std::vector<int> &path, std::string *notes = nullptr);
const LuaProto *lua_proto(const LuaProto &main, const std::vector<int> &path);
// the constant that instruction uses changed to v: in place when it's the only use; else a new constant for this use
// alone (shared = true: it could only change every use - an RK operand past constant 255)
bool lua_set_const(LuaProto &main, const LuaKRef &r, const LuaConst &v, bool &shared, std::string &err);

bool lua_read(const Bytes &file, LuaProto &main, std::string &err);
Bytes lua_write(const LuaProto &main);  // (the same format back: a file read and written unchanged comes out identical)
std::string lua_decompile(const LuaProto &main);  // the whole chunk as Lua source
std::string lua_disassemble(const LuaProto &f);   // (one function's instructions, for checking the decompiler)
std::string lua_const_text(const LuaConst &c);    // as a Lua literal

}  // namespace ls
