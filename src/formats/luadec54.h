// Lua 5.4 bytecode (Z-A's scripts: script/lua/bin/release/**/*.blua, Haxe compiled to Lua, debug info stripped): read
// into its functions, and decompiled statement by statement like luadec.h's 5.3 one - registers folded back into
// expressions, forward jumps into if / else blocks, backward ones into loops where they nest, gotos where they don't.
// Format (lundump.c 5.4): header "\x1bLua" 0x54 0 "\x19\x93\r\n\x1a\n" 4 8 8 + 0x5678 + 370.5, the main function's
// upvalue count, then functions: source, lines, params, vararg, max stack, code (u32: op 7 bits, A 8, k 1, B 8, C 8 /
// Bx 17 / sJ 25), constants, upvalues (in stack, index, kind), inner functions, debug (line deltas, absolute lines,
// locals, upvalue names). Sizes and counts are varints (7 bits a byte, high bit set on the last).
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "luadec.h"

namespace ls {

struct Lua54Proto {
    std::string source;
    int line = 0, last_line = 0;
    uint8_t params = 0, vararg = 0, max_stack = 0;
    std::vector<uint32_t> code;
    std::vector<LuaConst> k;  // (5.3's: Bool, Int, Num, Str - short and long strings alike)
    struct Up { uint8_t instack = 0, idx = 0, kind = 0; };
    std::vector<Up> upvals;
    std::vector<Lua54Proto> protos;
    std::vector<int8_t> lineinfo;
    std::vector<std::pair<int, int>> abslines;  // (pc, line)
    struct Local { std::string name; int from = 0, to = 0; };
    std::vector<Local> locals;
    std::vector<std::string> upnames;
};

bool lua54_read(const Bytes &file, Lua54Proto &main, std::string &err);
Bytes lua54_write(const Lua54Proto &main);  // (the same format back: a chunk read and written unchanged comes out identical)
// totals over the function and everything inside it (the counts luac -l prints, summed)
struct Lua54Totals { size_t functions = 0, instructions = 0, constants = 0, upvalues = 0, strings = 0; };
Lua54Totals lua54_totals(const Lua54Proto &f);
const Lua54Proto *lua54_proto(const Lua54Proto &main, const std::vector<int> &path);

// one function decompiled: its statements at depth (4 spaces each), the upvalues by the names given (the chunk's
// first: "_ENV"), the parameters too when names are given (else a0, a1...); rename: every C / S / F + 16 hex digits
// identifier in the text through it (empty: kept)
using Lua54Rename = std::function<std::string(const std::string &)>;
std::string lua54_decompile(const Lua54Proto &f, const std::vector<std::string> &upnames, int depth = 0,
                            const std::vector<std::string> &params = {}, const Lua54Rename &rename = {}, bool locals = false);
// the whole chunk (locals: every function's registers declared local - Lua that runs, for checking the decompiler)
std::string lua54_decompile_chunk(const Lua54Proto &main, const Lua54Rename &rename = {}, bool locals = false);
// the function at path (its upvalues, parameters, rename as lua54_decompile's) and the functions inside it: each one's
// statements with the values in them (LuaKRef: constants, and LOADI / LOADF / EQI... / LOADTRUE values in the instruction)
std::map<std::vector<int>, std::vector<LuaStmt>> lua54_listing(const Lua54Proto &main, const std::vector<int> &path,
                                                               const std::vector<std::string> &upnames,
                                                               const std::vector<std::string> &params = {},
                                                               const Lua54Rename &rename = {});
bool lua54_value(const Lua54Proto &main, const LuaKRef &r, LuaConst &v);  // (what the reference holds now)
// the value r refers to changed to v: a constant in place when only that instruction uses it, else a constant of its
// own for this use (an equal one the function has, or a new one at the end of its table); a value in the instruction
// rewritten when the new one fits there, else made a constant (LOADI / LOADF -> LOADK, EQI -> EQK). False (err) when
// it can't: the operand too narrow for the constant's index, a key not a short string, arithmetic on a non-number...
bool lua54_set_const(Lua54Proto &main, const LuaKRef &r, const LuaConst &v, std::string &err);
std::string lua54_disassemble(const Lua54Proto &f);  // (one function's instructions, luac -l's names)
std::string lua54_const_text(const LuaConst &c);     // as a Lua literal (floats as luac prints them)
std::string lua54_rename(const std::string &text, const Lua54Rename &rename);  // (the identifiers replaced)

// one instruction's fields (sbx, sj, sb, sc: signed, their offsets taken off); op: lua54_op_name's index
struct Lua54Ins { int op, a, k, b, c, bx, sbx, sj, sb, sc; };
Lua54Ins lua54_decode(uint32_t i);
// instructions made: iABC (k the flag bit), iABx, isJ (a jump by sj)
uint32_t lua54_abc(int op, int a, int b, int c, int k = 0);
uint32_t lua54_abx(int op, int a, int bx);
uint32_t lua54_sj(int op, int sj);
const char *lua54_op_name(int op);  // ("LOADK"; nullptr past the last)
int lua54_op(const char *name);     // (the reverse: -1 unknown)

// Haxe's classes, as its Lua output builds them in the chunk's main function: a global table per class, its statics
// stored into it and its methods into its prototype ("<C>.new = function", "<C>.prototype.<F> = function")
struct Lua54Member { std::string cls, key; bool method = false; int fn = -1; int pc = 0; };  // (fn: main's inner function)
std::vector<Lua54Member> lua54_haxe_members(const Lua54Proto &main);

}  // namespace ls
