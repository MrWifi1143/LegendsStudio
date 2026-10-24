// Lua 5.3 bytecode (Arceus's event scripts: bin/haxe/release/event/*.blua, Haxe compiled to Lua, then to bytecode):
// read into its functions, and decompiled to readable Lua - each function's registers folded back into expressions,
// forward jumps into if / else blocks and backward ones into loops where they nest, labels and gotos where they don't.
// Format (lundump.c 5.3): header "\x1bLua" 0x53 0 "\x19\x93\r\n\x1a\n" + type sizes + 0x5678 + 370.5, the main
// function's upvalue count, then functions: source, lines, params, vararg, max stack, code (u32: op 6 bits, A 8, C 9,
// B 9 / Bx 18 / Ax 26), constants, upvalues, inner functions, debug (lines, locals, upvalue names).
#pragma once
#include <cstdint>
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

bool lua_read(const Bytes &file, LuaProto &main, std::string &err);
std::string lua_decompile(const LuaProto &main);  // the whole chunk as Lua source
std::string lua_disassemble(const LuaProto &f);   // (one function's instructions, for checking the decompiler)
std::string lua_const_text(const LuaConst &c);    // as a Lua literal

}  // namespace ls
