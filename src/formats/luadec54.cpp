#include "luadec54.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

namespace ls {

namespace {

// ---- reading

struct Reader {
    const Bytes &b;
    size_t at = 0;
    bool ok = true;
    template <class T> T get() {
        T v{};
        if (at + sizeof(T) > b.size()) { ok = false; return v; }
        std::memcpy(&v, b.data() + at, sizeof(T));
        at += sizeof(T);
        return v;
    }
    size_t size() {  // (7 bits a byte, most significant first; the last byte has its high bit set)
        size_t x = 0;
        for (int n = 0;; n++) {
            uint8_t c = get<uint8_t>();
            if (!ok || n > 9) { ok = false; return 0; }
            x = (x << 7) | (c & 0x7F);
            if (c & 0x80) return x;
        }
    }
    int count() {  // (a size that must fit what's left of the file)
        size_t n = size();
        if (!ok || n > b.size()) { ok = false; return 0; }
        return (int)n;
    }
    std::string str(bool *null = nullptr) {  // (the size counts one more than the bytes; 0: no string)
        size_t n = size();
        if (null) *null = n == 0;
        if (!n) return "";
        n--;
        if (at + n > b.size()) { ok = false; return ""; }
        std::string s((const char *)b.data() + at, n);
        at += n;
        return s;
    }
    bool function(Lua54Proto &f, const std::string &parent_source, int depth) {
        if (depth > 200) return ok = false;
        bool null = false;
        f.source = str(&null);
        if (null) f.source = parent_source;
        f.line = (int)size(), f.last_line = (int)size();
        f.params = get<uint8_t>(), f.vararg = get<uint8_t>(), f.max_stack = get<uint8_t>();
        int n = count();
        if (!ok || (size_t)n * 4 > b.size() - std::min(at, b.size())) return ok = false;
        f.code.resize((size_t)n);
        for (auto &c : f.code) c = get<uint32_t>();
        n = count();
        f.k.resize((size_t)n);
        for (LuaConst &c : f.k) {
            switch (get<uint8_t>()) {
            case 0x00: c.kind = LuaConst::Nil; break;
            case 0x01: c.kind = LuaConst::Bool, c.b = false; break;
            case 0x11: c.kind = LuaConst::Bool, c.b = true; break;
            case 0x03: c.kind = LuaConst::Int, c.i = get<int64_t>(); break;
            case 0x13: c.kind = LuaConst::Num, c.n = get<double>(); break;
            case 0x04: case 0x14: c.kind = LuaConst::Str, c.s = str(); break;  // (short, long)
            default: return ok = false;
            }
            if (!ok) return false;
        }
        n = count();
        if (!ok || n > 255) return ok = false;
        f.upvals.resize((size_t)n);
        for (auto &u : f.upvals) u.instack = get<uint8_t>(), u.idx = get<uint8_t>(), u.kind = get<uint8_t>();
        n = count();
        if (!ok) return false;
        f.protos.resize((size_t)n);
        for (Lua54Proto &p : f.protos) if (!function(p, f.source, depth + 1)) return false;
        n = count();
        f.lineinfo.resize((size_t)n);
        for (int8_t &l : f.lineinfo) l = get<int8_t>();
        n = count();
        f.abslines.resize((size_t)n);
        for (auto &l : f.abslines) l.first = (int)size(), l.second = (int)size();
        n = count();
        f.locals.resize((size_t)n);
        for (auto &l : f.locals) l.name = str(), l.from = (int)size(), l.to = (int)size();
        n = count();
        f.upnames.resize((size_t)n);
        for (auto &u : f.upnames) u = str();
        return ok;
    }
};

// ---- instructions

enum Op {
    MOVE, LOADI, LOADF, LOADK, LOADKX, LOADFALSE, LFALSESKIP, LOADTRUE, LOADNIL, GETUPVAL, SETUPVAL, GETTABUP, GETTABLE,
    GETI, GETFIELD, SETTABUP, SETTABLE, SETI, SETFIELD, NEWTABLE, SELF, ADDI, ADDK, SUBK, MULK, MODK, POWK, DIVK, IDIVK,
    BANDK, BORK, BXORK, SHRI, SHLI, ADD, SUB, MUL, MOD, POW, DIV, IDIV, BAND, BOR, BXOR, SHL, SHR, MMBIN, MMBINI, MMBINK,
    UNM, BNOT, NOT, LEN, CONCAT, CLOSE, TBC, JMP, EQ, LT, LE, EQK, EQI, LTI, LEI, GTI, GEI, TEST, TESTSET, CALL, TAILCALL,
    RETURN, RETURN0, RETURN1, FORLOOP, FORPREP, TFORPREP, TFORCALL, TFORLOOP, SETLIST, CLOSURE, VARARG, VARARGPREP,
    EXTRAARG, NOPS
};
const char *const kOpName[] = {"MOVE", "LOADI", "LOADF", "LOADK", "LOADKX", "LOADFALSE", "LFALSESKIP", "LOADTRUE",
    "LOADNIL", "GETUPVAL", "SETUPVAL", "GETTABUP", "GETTABLE", "GETI", "GETFIELD", "SETTABUP", "SETTABLE", "SETI",
    "SETFIELD", "NEWTABLE", "SELF", "ADDI", "ADDK", "SUBK", "MULK", "MODK", "POWK", "DIVK", "IDIVK", "BANDK", "BORK",
    "BXORK", "SHRI", "SHLI", "ADD", "SUB", "MUL", "MOD", "POW", "DIV", "IDIV", "BAND", "BOR", "BXOR", "SHL", "SHR",
    "MMBIN", "MMBINI", "MMBINK", "UNM", "BNOT", "NOT", "LEN", "CONCAT", "CLOSE", "TBC", "JMP", "EQ", "LT", "LE", "EQK",
    "EQI", "LTI", "LEI", "GTI", "GEI", "TEST", "TESTSET", "CALL", "TAILCALL", "RETURN", "RETURN0", "RETURN1", "FORLOOP",
    "FORPREP", "TFORPREP", "TFORCALL", "TFORLOOP", "SETLIST", "CLOSURE", "VARARG", "VARARGPREP", "EXTRAARG"};

using Ins = Lua54Ins;
Ins decode(uint32_t i) {
    Ins d;
    d.op = (int)(i & 0x7F), d.a = (int)((i >> 7) & 0xFF), d.k = (int)((i >> 15) & 1);
    d.b = (int)((i >> 16) & 0xFF), d.c = (int)((i >> 24) & 0xFF);
    d.bx = (int)(i >> 15), d.sbx = d.bx - 65535, d.sj = (int)(i >> 7) - 16777215;
    d.sb = d.b - 127, d.sc = d.c - 127;
    return d;
}
bool is_cmp(int op) { return op == EQ || op == LT || op == LE || (op >= EQK && op <= GEI) || op == TEST || op == TESTSET; }
bool is_return(int op) { return op == RETURN || op == RETURN0 || op == RETURN1 || op == TAILCALL; }

bool is_ident(const std::string &s) {
    static const std::set<std::string> kw = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
                                             "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
    if (s.empty() || (!std::isalpha((unsigned char)s[0]) && s[0] != '_')) return false;
    for (char c : s) if (!std::isalnum((unsigned char)c) && c != '_') return false;
    return !kw.count(s);
}

std::string quote(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += (char)c;
        else if (c == '\n') o += "\\n";
        else if (c < 0x20 || c == 0x7f) { char b[8]; std::snprintf(b, sizeof b, "\\%d", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

// a value used: the instruction, its operand (LuaKRef's fields), the constant (-1: in the instruction), a key or a value
struct KUse { int pc; char field; int k; bool key; };
using KUses = std::vector<KUse>;
KUses cat(std::initializer_list<const KUses *> v) {
    KUses o;
    for (auto *x : v) o.insert(o.end(), x->begin(), x->end());
    return o;
}

// an expression and how tightly it binds (for parentheses): 10 atom / call / index, 8 unary, 7 * /, 6 + -, 5 .., 4 cmp, 3 and, 2 or
struct Expr {
    std::string s;
    int prec = 10;
    bool call = false;   // (has side effects: kept in order with the statements)
    int kconst = -1;     // (exactly one constant: its index)
    KUses ks = {};       // (the values it's made of: what an editor can change)
};
std::string paren(const Expr &e, int need) { return e.prec < need ? "(" + e.s + ")" : e.s; }

std::string num_text(double n) {
    char b[64];
    std::snprintf(b, sizeof b, "%.14g", n);
    return std::strpbrk(b, ".eni") ? b : std::string(b) + ".0";
}

// ---- decompiling one function

struct Fn {
    const Lua54Proto &f;
    std::vector<std::string> upname;  // (what each upvalue is called here)
    std::vector<std::string> pnames;  // (the parameters' names, when given)
    int depth;                        // (indentation of nested functions)
    const Lua54Rename *rename = nullptr;
    std::vector<Ins> ins;
    std::set<int> targets;
    std::set<int> labels, needed;     // (labels written: the gotos of the previous pass; gotos written in this one)
    std::string out;
    int break_to = -1, loop_head = -1, loop_jmp = -1;  // (inside a loop: its exit, its head, its back-jump)
    std::vector<int> path;  // (this function: inner-function indices from the chunk's)
    std::map<std::vector<int>, std::vector<LuaStmt>> *sink = nullptr;  // (lua54_listing: every function's statements)
    bool recording = false;  // (the final pass)
    std::vector<LuaStmt> stmts;

    Fn(const Lua54Proto &p, std::vector<std::string> ups, int d) : f(p), upname(std::move(ups)), depth(d) {
        for (uint32_t c : f.code) ins.push_back(decode(c));
    }

    std::string reg(int r, int pc) const {  // (the debug info's local, else rN / the parameters aN)
        int n = 0;
        for (const auto &l : f.locals) {
            if (l.from <= pc && pc < l.to) {
                if (n == r) return l.name;
                n++;
            }
        }
        std::string nm = r < f.params ? (r < (int)pnames.size() ? pnames[r] : "a" + std::to_string(r)) : "r" + std::to_string(r);
        if (locals && r >= f.params) used.insert(r);
        if (std::find(upname.begin(), upname.end(), nm) != upname.end()) nm += "_";  // (not an upvalue's name: the enclosing function's register)
        return nm;
    }
    bool locals = false;           // (the registers declared local at the top: Lua that runs as the bytecode did)
    mutable std::set<int> used;
    std::string up(int i) const { return i < (int)upname.size() ? upname[i] : "U" + std::to_string(i); }
    std::string kstr(int i) const { return i < (int)f.k.size() ? lua54_const_text(f.k[i]) : "K" + std::to_string(i); }
    const LuaConst *kc(int i) const { return i >= 0 && i < (int)f.k.size() ? &f.k[i] : nullptr; }
    Expr kexpr(int i, int pc = -1, char field = 0, bool key = false) const {  // (field: tracked as that operand's)
        Expr e{kstr(i)};
        e.kconst = i;
        if (field) e.ks.push_back(KUse{pc, field, i, key});
        return e;
    }

    // per register: the expression waiting to be used (folded into its one reader), or none (then the register's name)
    struct Pend { bool has = false; Expr e; std::vector<std::string> items; bool table = false, sticky = false, keep = false; KUses tks; };  // (keep: a table read more than once - written out at its first read)
    std::vector<Pend> pend;
    std::vector<int> uses_at;  // (instruction defining a register -> how many times it is read before redefined, same block)
    std::string open_multi;    // (the last call / vararg left open: CALL B=0 / RETURN B=0 take everything from it)
    KUses open_ks;
    int open_reg = -1;         // (where its results start)

    int open_base(int pc) const {  // (the register the call / vararg left open before pc starts its results at)
        for (int q = pc - 1; q >= 0; q--) {
            const Ins &j = ins[q];
            if ((j.op == CALL && j.c == 0) || (j.op == VARARG && j.c == 0)) return j.a;
        }
        return -1;
    }
    // registers an instruction reads and writes (for the use counts; table_target false: stores into a table being
    // built don't count as its uses)
    void regs_of(int pc, std::vector<int> &rd, std::vector<int> &wr, bool table_target = true) const {
        const Ins &i = ins[pc];
        auto rkc = [&]() { if (!i.k) rd.push_back(i.c); };
        switch (i.op) {
        case MOVE: rd.push_back(i.b), wr.push_back(i.a); break;
        case LOADI: case LOADF: case LOADK: case LOADKX: case LOADFALSE: case LFALSESKIP: case LOADTRUE: case GETUPVAL:
        case NEWTABLE: case GETTABUP:
            wr.push_back(i.a);
            break;
        case CLOSURE:  // (the registers it captures: read, as far as anyone can tell)
            if (i.bx < (int)f.protos.size()) for (const auto &u : f.protos[(size_t)i.bx].upvals) if (u.instack) rd.push_back(u.idx);
            wr.push_back(i.a);
            break;
        case LOADNIL: for (int r = i.a; r <= i.a + i.b; r++) wr.push_back(r); break;
        case GETTABLE: rd.push_back(i.b), rd.push_back(i.c), wr.push_back(i.a); break;
        case GETI: case GETFIELD: rd.push_back(i.b), wr.push_back(i.a); break;
        case SETTABUP: rkc(); break;
        case SETUPVAL: rd.push_back(i.a); break;
        case SETTABLE: if (table_target) rd.push_back(i.a); rd.push_back(i.b), rkc(); break;
        case SETI: case SETFIELD: if (table_target) rd.push_back(i.a); rkc(); break;
        case SELF: rd.push_back(i.b), rkc(), wr.push_back(i.a), wr.push_back(i.a + 1); break;
        case UNM: case BNOT: case NOT: case LEN: rd.push_back(i.b), wr.push_back(i.a); break;
        case CONCAT: for (int r = i.a; r < i.a + i.b; r++) rd.push_back(r); wr.push_back(i.a); break;
        case EQ: case LT: case LE: rd.push_back(i.a), rd.push_back(i.b); break;
        case EQK: case EQI: case LTI: case LEI: case GTI: case GEI: case TEST: rd.push_back(i.a); break;
        case TESTSET: rd.push_back(i.b), wr.push_back(i.a); break;
        case CALL: case TAILCALL: {
            rd.push_back(i.a);
            if (i.b > 0) for (int r = i.a + 1; r < i.a + i.b; r++) rd.push_back(r);
            else for (int r = i.a + 1; r <= open_base(pc); r++) rd.push_back(r);  // (up to the open call's results)
            if (i.c > 1) for (int r = i.a; r < i.a + i.c - 1; r++) wr.push_back(r);
            if (i.c == 0) wr.push_back(i.a);
            break;
        }
        case RETURN:
            if (i.b > 1) for (int r = i.a; r < i.a + i.b - 1; r++) rd.push_back(r);
            else if (i.b == 0) for (int r = i.a; r <= open_base(pc); r++) rd.push_back(r);
            break;
        case RETURN1: rd.push_back(i.a); break;
        case FORPREP: case FORLOOP:
            rd.push_back(i.a), rd.push_back(i.a + 1), rd.push_back(i.a + 2);
            wr.push_back(i.a), wr.push_back(i.a + 1), wr.push_back(i.a + 3);
            break;
        case TFORPREP: rd.push_back(i.a), rd.push_back(i.a + 1), rd.push_back(i.a + 2); break;
        case TFORCALL: rd.push_back(i.a), rd.push_back(i.a + 1), rd.push_back(i.a + 2); for (int r = i.a + 4; r <= i.a + 3 + i.c; r++) wr.push_back(r); break;
        case TFORLOOP: rd.push_back(i.a + 4), wr.push_back(i.a + 2); break;
        case SETLIST:
            if (table_target) rd.push_back(i.a);
            if (i.b > 0) for (int r = i.a + 1; r <= i.a + i.b; r++) rd.push_back(r);
            else for (int r = i.a + 1; r <= open_base(pc); r++) rd.push_back(r);
            break;
        case VARARG: if (i.c > 1) for (int r = i.a; r < i.a + i.c - 1; r++) wr.push_back(r); else if (i.c == 0) wr.push_back(i.a); break;
        default:
            if (i.op >= ADDI && i.op <= SHLI) rd.push_back(i.b), wr.push_back(i.a);
            else if (i.op >= ADD && i.op <= SHR) rd.push_back(i.b), rd.push_back(i.c), wr.push_back(i.a);
            // (MMBIN*: the metamethod fallback of the instruction before - not a use)
        }
    }

    std::vector<int> block_start;
    std::vector<std::pair<int, int>> jumps;  // (every jump: from, to)
    int jump_target(int pc) const {          // (-1: falls through only)
        const Ins &i = ins[pc];
        switch (i.op) {
        case JMP: return pc + 1 + i.sj;
        case FORPREP: return pc + 2 + i.bx;  // (no iterations: past the FORLOOP)
        case FORLOOP: case TFORLOOP: return pc + 1 - i.bx;
        case TFORPREP: return pc + 1 + i.bx;
        case LFALSESKIP: return pc + 2;
        }
        return -1;
    }
    int succs(int q, int out[2]) const {
        const Ins &j = ins[q];
        int c = 0;
        switch (j.op) {
        case JMP: case TFORPREP: case LFALSESKIP: out[c++] = jump_target(q); break;
        case FORPREP: case FORLOOP: case TFORLOOP: out[c++] = q + 1, out[c++] = jump_target(q); break;
        case RETURN: case RETURN0: case RETURN1: case TAILCALL: break;
        default:
            if (is_cmp(j.op)) out[c++] = q + 1, out[c++] = q + 2;
            else out[c++] = q + 1;
        }
        return c;
    }
    std::vector<int> mark;
    int gen = 0;
    bool live_from(int from, int r, bool ctor) {  // (some path from instruction `from` reads r before writing it)
        int n = (int)ins.size();
        gen++;
        std::vector<int> stack{from};
        while (!stack.empty()) {
            int q = stack.back();
            stack.pop_back();
            if (q < 0 || q >= n || mark[(size_t)q] == gen) continue;
            mark[(size_t)q] = gen;
            std::vector<int> rd, wr;
            regs_of(q, rd, wr, !ctor);
            if (std::find(rd.begin(), rd.end(), r) != rd.end()) return true;
            if (std::find(wr.begin(), wr.end(), r) != wr.end()) continue;
            int s[2];
            for (int k = 0, c = succs(q, s); k < c; k++) stack.push_back(s[k]);
        }
        return false;
    }
    void analyse() {
        int n = (int)ins.size();
        std::vector<char> leader(n + 1, 0);
        leader[0] = 1;
        for (int pc = 0; pc < n; pc++) {
            const Ins &i = ins[pc];
            int t = jump_target(pc);
            if (t >= 0 && t <= n) leader[t] = 1, targets.insert(t), jumps.push_back({pc, t});
            if (t >= 0 || is_cmp(i.op) || is_return(i.op))
                if (pc + 1 <= n) leader[pc + 1] = 1;
        }
        block_start.assign(n, 0);
        for (int pc = 0, s = 0; pc < n; pc++) {
            if (leader[pc]) s = pc;
            block_start[pc] = s;
        }
        uses_at.assign(n, 0);
        mark.assign((size_t)n, 0);
        for (int pc = 0; pc < n; pc++) {
            std::vector<int> rd, wr;
            regs_of(pc, rd, wr);
            if (wr.size() != 1) { uses_at[pc] = 99; continue; }
            int r = wr[0], cnt = 0, q = pc + 1;
            bool live = false, written = false, ctor = ins[pc].op == NEWTABLE;
            for (; q < n && block_start[q] == block_start[pc]; q++) {
                std::vector<int> r2, w2;
                regs_of(q, r2, w2, !ctor);
                cnt += (int)std::count(r2.begin(), r2.end(), r);
                if (std::find(w2.begin(), w2.end(), r) != w2.end()) { written = true; break; }
            }
            if (!written) {
                int s[2];
                for (int k = 0, c = succs(q - 1, s); k < c && !live; k++) live = live_from(s[k], r, ctor);
            }
            uses_at[pc] = live ? 99 : cnt;
        }
    }

    // ---- the statements of [s, e) with nesting
    std::string ind(int extra = 0) const { return std::string((size_t)(depth + extra) * 4, ' '); }
    int lvl = 0;
    void line(const std::string &s, const KUses &ks = {}) {
        out += ind(lvl) + s + "\n";
        if (!recording) return;
        LuaStmt st;
        st.text = s, st.depth = lvl;
        for (const KUse &u : ks) st.ks.push_back(LuaKRef{path, u.pc, u.field, u.k, u.key});
        stmts.push_back(std::move(st));
    }

    Expr use(int r, int pc) {
        if (r < (int)pend.size() && pend[r].has) {
            Pend &p = pend[r];
            if (p.table) {
                std::string t = "{";
                for (size_t k = 0; k < p.items.size(); k++) t += (k ? ", " : "") + p.items[k];
                p.e.s = t + "}";
                p.e.ks = p.tks;
                if (p.keep) {
                    p.has = false;
                    line(reg(r, pc) + " = " + p.e.s, p.e.ks);
                    return Expr{reg(r, pc)};
                }
            }
            Expr e = p.e;
            if (!p.sticky) p.has = false;
            return e;
        }
        return Expr{reg(r, pc)};
    }
    Expr rkc(const Ins &i, int pc, bool key = false) { return i.k ? kexpr(i.c, pc, 'c', key) : use(i.c, pc); }
    void flush(int pc, int except = -1) {
        for (int r = 0; r < (int)pend.size(); r++)
            if (pend[r].has && pend[r].sticky) pend[r].has = false;
            else if (pend[r].has && r != except) {
                bool kept = pend[r].table && pend[r].keep;
                Expr e = use(r, pc);
                if (!kept) line(reg(r, pc) + " = " + e.s, e.ks);
            }
    }
    void flush_calls(int pc) {
        for (int r = 0; r < (int)pend.size(); r++)
            if (pend[r].has && pend[r].e.call) {
                Expr e = use(r, pc);
                line(reg(r, pc) + " = " + e.s, e.ks);
            }
    }
    static bool const_op(int op) { return op == LOADK || op == LOADKX || op == LOADI || op == LOADF || op == LOADFALSE || op == LOADTRUE || op == LOADNIL; }
    void def(int r, int pc, Expr e, bool table = false, bool constant = true) {
        if (r >= (int)pend.size()) pend.resize(r + 1);
        if (pend[r].has) flush_one(r, pc);
        constant = constant && const_op(ins[pc].op);
        if (constant && uses_at[pc] > 1 && uses_at[pc] < 99) {
            pend[r].has = true, pend[r].e = e, pend[r].table = false, pend[r].sticky = true;
            return;
        }
        pend[r].sticky = false, pend[r].keep = false;
        if (uses_at[pc] == 1 || table) {
            pend[r].has = true, pend[r].e = e, pend[r].table = table, pend[r].items.clear(), pend[r].tks.clear(), pend[r].keep = table && uses_at[pc] > 1;
            if (table) pend[r].e.prec = 10;
            return;
        }
        if (uses_at[pc] == 0 && !e.call && !table && constant && dead_const(pc, r)) return;
        flush_calls(pc);
        if (table) line(reg(r, pc) + " = {}");
        else line(reg(r, pc) + " = " + e.s, e.ks);
    }
    bool dead_const(int pc, int r) const {  // (a constant at pc nothing reads)
        for (int q = pc + 1; q < (int)ins.size(); q++) {
            std::vector<int> rd, wr;
            regs_of(q, rd, wr);
            if (std::find(rd.begin(), rd.end(), r) != rd.end()) return false;
            int t = jump_target(q);
            if (t >= 0 && t <= pc) return false;
            if (std::find(wr.begin(), wr.end(), r) != wr.end()) return true;
        }
        return true;
    }
    void flush_one(int r, int pc) {
        bool kept = pend[r].table && pend[r].keep;
        Expr e = use(r, pc);
        if (!kept) line(reg(r, pc) + " = " + e.s, e.ks);
    }
    std::string index(const Expr &t, const Expr &k, int kidx) const {  // t.k / t[k]
        const LuaConst *c = kidx >= 0 ? kc(kidx) : nullptr;
        if (c && c->kind == LuaConst::Str && is_ident(c->s)) return paren(t, 10) + "." + c->s;
        return paren(t, 10) + "[" + k.s + "]";
    }
    std::string call_text(int a, int b, int pc, bool method, KUses &ks) {
        std::vector<std::string> args;
        Expr fn = use(a, pc);
        ks = fn.ks;
        auto arg = [&](const Expr &e) { args.push_back(e.s), ks.insert(ks.end(), e.ks.begin(), e.ks.end()); };
        int first = a + 1;
        if (method && a + 1 < (int)pend.size()) first = a + 2, pend[a + 1].has = false;  // (SELF's object: implied by ':')
        if (b > 0) for (int r = first; r < a + b; r++) arg(use(r, pc));
        else {
            int top = open_reg >= first ? open_reg : first;
            for (int r = first; r < top; r++) arg(use(r, pc));
            if (!open_multi.empty()) args.push_back(open_multi), ks.insert(ks.end(), open_ks.begin(), open_ks.end()), open_multi.clear(), open_ks.clear();
        }
        std::string s = paren(fn, 10) + "(";
        for (size_t k = 0; k < args.size(); k++) s += (k ? ", " : "") + args[k];
        return s + ")";
    }

    // a condition at pc (then the JMP at pc + 1): the text of "the jump is taken" (cond_ks: its values)
    KUses cond_ks;
    std::string cond_taken(int pc) {
        const Ins &i = ins[pc];
        cond_ks.clear();
        auto cmp = [&](const Expr &l, const char *yes, const char *no, const std::string &r) {
            cond_ks.insert(cond_ks.begin(), l.ks.begin(), l.ks.end());
            return paren(l, 5) + " " + (i.k ? yes : no) + " " + r;
        };
        auto imm = [&]() { cond_ks.push_back(KUse{pc, 's', -1, false}); return i.c ? num_text(i.sb) : std::to_string(i.sb); };  // (C: a float)
        switch (i.op) {
        case TEST: { Expr e = use(i.a, pc); cond_ks = e.ks; return i.k ? e.s : "not " + paren(e, 8); }
        case TESTSET: {  // (the value kept in A when the jump is taken: a or b, a and b)
            Expr e = use(i.b, pc);
            flush(pc);
            line(reg(i.a, pc) + " = " + e.s, e.ks);
            return i.k ? reg(i.a, pc) : "not " + reg(i.a, pc);
        }
        case EQ: case LT: case LE: {
            Expr l = use(i.a, pc), r = use(i.b, pc);
            cond_ks = r.ks;
            if (i.op == EQ) return cmp(l, "==", "~=", paren(r, 5));
            if (i.op == LT) return cmp(l, "<", ">=", paren(r, 5));
            return cmp(l, "<=", ">", paren(r, 5));
        }
        case EQK: cond_ks.push_back(KUse{pc, 'b', i.b, false}); return cmp(use(i.a, pc), "==", "~=", kstr(i.b));
        case EQI: { std::string v = imm(); return cmp(use(i.a, pc), "==", "~=", v); }
        case LTI: { std::string v = imm(); return cmp(use(i.a, pc), "<", ">=", v); }
        case LEI: { std::string v = imm(); return cmp(use(i.a, pc), "<=", ">", v); }
        case GTI: { std::string v = imm(); return cmp(use(i.a, pc), ">", "<=", v); }
        case GEI: { std::string v = imm(); return cmp(use(i.a, pc), ">=", "<", v); }
        }
        return "?";
    }
    static std::string negate(const std::string &c) {  // ("not x" -> x, one comparison flipped, else not (...))
        if (c.rfind("not ", 0) == 0) return c.substr(4);
        static const char *const ops[] = {"==", "~=", "<=", ">=", "<", ">"}, *const flip[] = {"~=", "==", ">", "<", ">=", "<="};
        int depth = 0, found = -1;
        size_t at = 0;
        bool atom = true;  // (no space outside brackets and strings: "not x" needs no parentheses)
        for (size_t i = 0; i < c.size(); i++) {
            if (depth == 0 && c[i] == ' ') atom = false;
            char ch = c[i];
            if (ch == '"') { for (i++; i < c.size() && c[i] != '"'; i++) if (c[i] == '\\') i++; continue; }
            if (ch == '(' || ch == '[' || ch == '{') depth++;
            else if (ch == ')' || ch == ']' || ch == '}') depth--;
            else if (depth == 0 && ch == ' ' && i + 1 < c.size()) {
                for (int k = 0; k < 6; k++) {
                    size_t l = std::strlen(ops[k]);
                    if (c.compare(i + 1, l, ops[k]) == 0 && i + 1 + l < c.size() && c[i + 1 + l] == ' ') {
                        if (found >= 0) return "not (" + c + ")";
                        found = k, at = i + 1;
                        break;
                    }
                }
            }
        }
        if (found >= 0) return c.substr(0, at) + flip[found] + c.substr(at + std::strlen(ops[found]));
        return atom ? "not " + c : "not (" + c + ")";
    }
    // the parts of c joined by op (" or " / " and ") outside brackets and strings
    static std::vector<std::string> split_top(const std::string &c, const std::string &op) {
        std::vector<std::string> v;
        int depth = 0;
        size_t from = 0;
        for (size_t i = 0; i < c.size(); i++) {
            char ch = c[i];
            if (ch == '"') { for (i++; i < c.size() && c[i] != '"'; i++) if (c[i] == '\\') i++; continue; }
            if (ch == '(' || ch == '[' || ch == '{') depth++;
            else if (ch == ')' || ch == ']' || ch == '}') depth--;
            else if (depth == 0 && c.compare(i, op.size(), op) == 0) v.push_back(c.substr(from, i - from)), i += op.size() - 1, from = i + 1;
        }
        v.push_back(c.substr(from));
        return v;
    }
    static bool wrapped(const std::string &c) {  // ("(...)" as a whole)
        if (c.size() < 2 || c[0] != '(' || c.back() != ')') return false;
        int depth = 0;
        for (size_t i = 0; i < c.size(); i++) {
            if (c[i] == '"') { for (i++; i < c.size() && c[i] != '"'; i++) if (c[i] == '\\') i++; continue; }
            if (c[i] == '(') depth++;
            else if (c[i] == ')' && --depth == 0 && i + 1 < c.size()) return false;
        }
        return true;
    }
    static std::string and_(const std::string &a, const std::string &b) {  // (or binds looser: its operands in brackets)
        auto w = [](const std::string &x) { return split_top(x, " or ").size() > 1 ? "(" + x + ")" : x; };
        return w(a) + " and " + w(b);
    }
    static std::string neg(const std::string &c) {  // (negate, through and / or: De Morgan)
        if (wrapped(c)) return neg(c.substr(1, c.size() - 2));
        std::vector<std::string> v = split_top(c, " or ");
        if (v.size() > 1) {
            std::string o = neg(v[0]);
            for (size_t k = 1; k < v.size(); k++) o = and_(o, neg(v[k]));
            return o;
        }
        v = split_top(c, " and ");
        if (v.size() > 1) {
            std::string o;
            for (size_t k = 0; k < v.size(); k++) o += (k ? " or " : "") + neg(v[k]);
            return o;
        }
        return negate(c);
    }
    bool is_cond(int pc) const { return pc + 1 < (int)ins.size() && ins[pc + 1].op == JMP && is_cmp(ins[pc].op); }
    // where a block ending at e goes on to: e's own jump when it is one (a jump there leaves the block too); -1 none
    int follow(int e) const { return e >= 0 && e < (int)ins.size() && ins[e].op == JMP && !(e > 0 && is_cond(e - 1)) ? e + 1 + ins[e].sj : -1; }
    bool jumps_within(int s, int e) const {
        int f2 = follow(e);
        for (int pc = s; pc < e; pc++) {
            int t = jump_target(pc);
            if (t >= 0 && (t < s || t > e) && t != break_to && t != loop_head && t != loop_jmp && t != f2) return false;
        }
        return true;
    }
    bool entered(int s, int e, bool head = true, int except_lo = -1, int except_hi = -1) const {  // (except: jumps from there)
        for (auto [from, to] : jumps)
            if ((from < s || from >= e) && !(from >= except_lo && from <= except_hi) && (head ? to > s : to >= s) && to < e) return true;
        return false;
    }
    bool pure(int pc) const {  // (only loads a register - a call's one result too: can be folded into a condition after it)
        int op = ins[pc].op;
        return (op == CALL && ins[pc].c == 2) || op == SELF || op == MOVE || op == LOADI || op == LOADF || op == LOADK || op == LOADFALSE || op == LOADTRUE || op == GETUPVAL ||
               op == GETTABUP || op == GETTABLE || op == GETI || op == GETFIELD || (op >= ADDI && op <= MMBINK) || (op >= UNM && op <= CONCAT);
    }
    int loop_end(int h, int e) const {
        int q = -1;
        for (auto [from, to] : jumps) if (to == h && from > h && from < e && ins[from].op == JMP) q = std::max(q, from);
        if (q < 0 || !jumps_within(h, q + 1) || entered(h, q + 1)) return -1;
        return q;
    }

    void range(int s, int e, bool head = false) {
        for (int pc = s; pc < e;) {
            if (labels.count(pc) && !(head && pc == s)) { flush(pc); line("::L" + std::to_string(pc) + "::"); }
            int q = loop_end(pc, e);
            pc = q >= 0 ? loop(pc, q) : step(pc, e);
        }
        flush(e);
    }

    int loop(int h, int q) {  // (the loop [h, q], q its back-jump: while true do ... end, its exits as break)
        bool tail_cond = q > h && is_cond(q - 1);
        int body_end = tail_cond ? q - 1 : q;
        flush(h);
        size_t mark_out = out.size(), mark_st = stmts.size();
        line("while true do");
        int save_b = break_to, save_h = loop_head, save_j = loop_jmp;
        break_to = q + 1, loop_head = h, loop_jmp = q;
        lvl++;
        range(h, body_end, true);
        if (labels.count(body_end)) line("::L" + std::to_string(body_end) + "::");
        if (tail_cond) {
            std::string c = cond_taken(q - 1);
            KUses cks = cond_ks;
            flush(q - 1);
            line("if " + negate(c) + " then break end", cks);
        }
        lvl--;
        break_to = save_b, loop_head = save_h, loop_jmp = save_j;
        line("end");
        std::string first = out.substr(mark_out);  // (the body opening with its exit condition: while <not it> do)
        size_t nl = first.find('\n');
        std::string second = nl == std::string::npos ? "" : first.substr(nl + 1, first.find('\n', nl + 1) - nl - 1);
        size_t ns = second.find_first_not_of(' ');
        std::string t = ns == std::string::npos ? "" : second.substr(ns);
        if (t.rfind("if ", 0) == 0 && t.size() > 17 && t.compare(t.size() - 15, 15, " then break end") == 0) {
            std::string c = t.substr(3, t.size() - 18);
            out = out.substr(0, mark_out) + ind(lvl) + "while " + negate(c) + " do\n" + first.substr(first.find('\n', nl + 1) + 1);
            if (recording && stmts.size() > mark_st + 1) {
                stmts[mark_st].text = "while " + negate(c) + " do", stmts[mark_st].ks = stmts[mark_st + 1].ks;
                stmts.erase(stmts.begin() + (long)mark_st + 1);
            }
        }
        return q + 1;
    }

    int step(int pc, int e) {
        const Ins &i = ins[pc];
        int n = (int)ins.size();
        auto bin = [&](Expr l, Expr r, const char *op, int prec) {
            Expr x{paren(l, prec) + " " + op + " " + paren(r, prec + 1), prec, l.call || r.call};
            x.ks = cat({&l.ks, &r.ks});
            def(i.a, pc, x);
        };
        if (is_cond(pc)) {
            int t = pc + 2 + ins[pc + 1].sj;
            if (t > e && t == follow(e)) t = e;  // (out of the block the way its end goes)
            // r = <condition>: cond, JMP over LFALSESKIP r to LOADTRUE r
            if (t == pc + 3 && pc + 3 < n && ins[pc + 2].op == LFALSESKIP && ins[pc + 3].op == LOADTRUE && ins[pc + 2].a == ins[pc + 3].a &&
                !entered(pc + 2, pc + 4, false, pc + 1, pc + 1) && ins[pc].op != TESTSET) {
                Expr x{cond_taken(pc), 4, false};
                x.ks = cond_ks;
                def(ins[pc + 3].a, pc + 3, x, false, false);
                return pc + 4;
            }
            // short-circuit conditions: the next ones (only their operands loaded between) each jumping either past
            // the block or into it (its start: just after the last of them) - one condition joined with and / or
            struct Cond { int pc, to; std::string taken; KUses ks; };
            struct Snap { size_t out, st; std::vector<Pend> pend; std::set<int> needed, self; std::string multi; int open; KUses oks; };
            auto snap = [&]() { return Snap{out.size(), stmts.size(), pend, needed, self_regs, open_multi, open_reg, open_ks}; };
            auto back = [&](const Snap &z) {
                out.resize(z.out), stmts.resize(z.st), pend = z.pend, needed = z.needed, self_regs = z.self, open_multi = z.multi, open_reg = z.open, open_ks = z.oks;
            };
            std::string c0 = cond_taken(pc);
            std::vector<Cond> cs{{pc, t, c0, cond_ks}};
            flush(pc);
            std::vector<Snap> snaps{snap()};
            for (;;) {
                int j = cs.back().pc + 2;
                while (j < e && pure(j) && !is_cond(j)) j++;
                if (j >= e || !is_cond(j)) break;
                int tj = j + 2 + ins[j + 1].sj;
                if (tj > e && tj == follow(e)) tj = e;
                if (tj <= j + 1 || tj > e || entered(cs.back().pc + 2, j + 2, false, pc, cs.back().pc + 1)) break;
                for (int k = cs.back().pc + 2; k < j;) k = step(k, e);
                std::string c = cond_taken(j);
                bool left = std::any_of(pend.begin(), pend.end(), [](const Pend &x) { return x.has && !x.sticky; });
                if (out.size() != snaps.back().out || needed != snaps.back().needed || left) { back(snaps.back()); break; }
                cs.push_back({j, tj, c, cond_ks}), snaps.push_back(snap());
            }
            // reduced pairwise to one condition: x then y (only reached from x) going the same place -> x or y; x going
            // where y would fall through -> not x and y (Cifuentes' compound conditions); left over: the longest run
            // whose every jump goes past the block or to its start
            struct Node { int start; std::string taken; int to; };
            std::vector<Node> ns;
            for (size_t q = 0; q < cs.size(); q++) ns.push_back({q ? cs[q - 1].pc + 2 : pc, cs[q].taken, cs[q].to});
            int bs = cs.back().pc + 2;
            for (bool more = true; more && ns.size() > 1;) {
                more = false;
                for (size_t q = 0; q + 1 < ns.size() && !more; q++) {
                    Node &x = ns[q], &y = ns[q + 1];
                    int ny = q + 2 < ns.size() ? ns[q + 2].start : bs;
                    bool other = false;
                    for (size_t r = 0; r < ns.size(); r++) other |= r != q && ns[r].to == y.start;
                    if (other || x.to == y.start) continue;
                    if (x.to == y.to) x.taken = x.taken + " or " + y.taken;
                    else if (x.to == ny) x.taken = and_(neg(x.taken), y.taken), x.to = y.to;
                    else continue;
                    ns.erase(ns.begin() + (long)q + 1), more = true;
                }
            }
            std::string any, none;  // (the jump taken; the block run)
            if (ns.size() == 1 && ns[0].to > bs) {
                t = ns[0].to, any = ns[0].taken, none = neg(any);
            } else {
                size_t k = cs.size();
                for (; k > 1; k--) {
                    int b2 = cs[k - 1].pc + 2, en = cs[k - 1].to;
                    bool ok = en > b2;
                    for (size_t q = 0; q + 1 < k && ok; q++) ok = cs[q].to == en || cs[q].to == b2;
                    if (ok) break;
                }
                if (k < cs.size()) back(snaps[k - 1]), cs.resize(k);
                t = cs.back().to;
                none = neg(cs.back().taken);  // (built from the last one back)
                for (size_t q = k - 1; q-- > 0;) none = cs[q].to != t ? cs[q].taken + " or " + none : and_(neg(cs[q].taken), none);
                any = neg(none);
            }
            int cpc = cs.back().pc;
            KUses cks;  // (the values of the conditions kept)
            for (const Cond &x : cs) cks.insert(cks.end(), x.ks.begin(), x.ks.end());
            {  // (r = <condition>: the conditions jumping to LOADTRUE r, falling into LFALSESKIP r before it)
                int f0 = cpc + 2;
                if (t == f0 + 1 && f0 + 1 < n && ins[f0].op == LFALSESKIP && ins[f0 + 1].op == LOADTRUE && ins[f0].a == ins[f0 + 1].a &&
                    !entered(f0, f0 + 2, false, pc, cpc + 1)) {
                    Expr x{any, 2, false};
                    x.ks = cks;
                    def(ins[f0].a, f0 + 1, x, false, false);
                    return f0 + 2;
                }
            }
            int body = cpc + 2, last = t - 1;
            if (t > body && t <= e && ins[last].op == JMP && last > cpc + 1 && !is_cond(last - 1)) {  // (else: the block's last instruction jumps over it)
                int et = last + 1 + ins[last].sj;
                if (et > e && et == follow(e)) et = e;
                if (et > t && et <= e && jumps_within(body, last) && !entered(body, last, false, pc, cpc + 1) && jumps_within(t, et) &&
                    !entered(t, et, false, pc, cpc + 1)) {
                    line("if " + none + " then", cks);
                    lvl++, range(body, last), end_label(last), lvl--;
                    size_t at_else = out.size(), st_else = stmts.size();
                    line("else");
                    size_t from = out.size();
                    lvl++, range(t, et), lvl--;
                    elseif(at_else, from, st_else);
                    line("end");
                    return et;
                }
            }
            if (t > body && t <= e && jumps_within(body, t) && !entered(body, t, false, pc, cpc + 1)) {
                line("if " + none + " then", cks);
                lvl++, range(body, t), lvl--;
                line("end");
                return t;
            }
            line("if " + any + " then " + jump_text(t) + " end", cks);
            return body;
        }
        switch (i.op) {
        case MOVE: def(i.a, pc, use(i.b, pc)); break;
        case LOADI: case LOADF: {
            Expr x{i.op == LOADI ? std::to_string(i.sbx) : num_text(i.sbx), i.sbx < 0 ? 8 : 10};
            x.ks.push_back(KUse{pc, 'i', -1, false});
            def(i.a, pc, x);
            break;
        }
        case LOADK: def(i.a, pc, kexpr(i.bx, pc, 'x')); break;
        case LOADKX: {
            int ax = pc + 1 < n ? (int)(f.code[pc + 1] >> 7) : 0;
            def(i.a, pc, pc + 1 < n ? kexpr(ax, pc + 1, 'a') : Expr{"?"});
            return pc + 2;
        }
        case LOADFALSE: case LOADTRUE: {
            Expr x{i.op == LOADTRUE ? "true" : "false"};
            x.ks.push_back(KUse{pc, 'o', -1, false});
            def(i.a, pc, x);
            break;
        }
        case LFALSESKIP: def(i.a, pc, Expr{"false"}); flush(pc); line(jump_text(pc + 2)); break;
        case LOADNIL:
            if (i.b == 0) { def(i.a, pc, Expr{"nil"}); break; }
            for (int r = i.a; r <= i.a + i.b; r++) { flush_calls(pc); if (r < (int)pend.size()) pend[r].has = false; line(reg(r, pc) + " = nil"); }
            break;
        case GETUPVAL: def(i.a, pc, Expr{up(i.b)}); break;
        case SETUPVAL: { Expr v = use(i.a, pc); flush_calls(pc); line(up(i.b) + " = " + v.s, v.ks); break; }
        case GETTABUP: {
            std::string u = up(i.b);
            const LuaConst *c = kc(i.c);
            Expr k = kexpr(i.c, pc, 'c', true);
            Expr x{u == "_ENV" && c && c->kind == LuaConst::Str && is_ident(c->s) ? c->s : index(Expr{u}, k, i.c)};
            x.ks = k.ks;
            def(i.a, pc, x);
            break;
        }
        case GETTABLE: {
            Expr t = use(i.b, pc), k = use(i.c, pc);
            for (KUse &u : k.ks) u.key = true;
            std::string s = t.s == "_ENV" && kc(k.kconst) && kc(k.kconst)->kind == LuaConst::Str && is_ident(kc(k.kconst)->s) ? kc(k.kconst)->s : index(t, k, k.kconst);
            Expr x{s, 10, t.call || k.call};
            x.ks = cat({&t.ks, &k.ks});
            def(i.a, pc, x);
            break;
        }
        case GETI: { Expr t = use(i.b, pc); Expr x{paren(t, 10) + "[" + std::to_string(i.c) + "]", 10, t.call}; x.ks = t.ks; def(i.a, pc, x); break; }
        case GETFIELD: {
            Expr t = use(i.b, pc), k = kexpr(i.c, pc, 'c', true);
            Expr x{index(t, k, i.c), 10, t.call};
            x.ks = cat({&t.ks, &k.ks});
            def(i.a, pc, x);
            break;
        }
        case SETTABUP: {
            std::string u = up(i.a);
            Expr v = rkc(i, pc), k = kexpr(i.b, pc, 'b', true);
            const LuaConst *c = kc(i.b);
            flush_calls(pc);
            if (u == "_ENV" && c && c->kind == LuaConst::Str && is_ident(c->s)) line(c->s + " = " + v.s, cat({&k.ks, &v.ks}));
            else line(index(Expr{u}, k, i.b) + " = " + v.s, cat({&k.ks, &v.ks}));
            break;
        }
        case SETTABLE: case SETI: case SETFIELD: {
            Expr k = i.op == SETTABLE ? use(i.b, pc) : i.op == SETI ? Expr{std::to_string(i.b)} : kexpr(i.b, pc, 'b', true);
            for (KUse &u : k.ks) u.key = true;
            int ki = i.op == SETTABLE ? k.kconst : i.op == SETFIELD ? i.b : -1;
            Expr v = rkc(i, pc);
            if (i.a < (int)pend.size() && pend[i.a].has && pend[i.a].table) {  // (into a table being built: {k = v})
                const LuaConst *c = kc(ki);
                pend[i.a].items.push_back(c && c->kind == LuaConst::Str && is_ident(c->s) ? c->s + " = " + v.s : "[" + k.s + "] = " + v.s);
                pend[i.a].tks.insert(pend[i.a].tks.end(), k.ks.begin(), k.ks.end());
                pend[i.a].tks.insert(pend[i.a].tks.end(), v.ks.begin(), v.ks.end());
                break;
            }
            Expr t = use(i.a, pc);
            flush_calls(pc);
            KUses ks = cat({&t.ks, &k.ks, &v.ks});
            if (t.s == "_ENV" && kc(ki) && kc(ki)->kind == LuaConst::Str && is_ident(kc(ki)->s)) line(kc(ki)->s + " = " + v.s, ks);
            else line(index(t, k, ki) + " = " + v.s, ks);
            break;
        }
        case NEWTABLE: def(i.a, pc, Expr{"{}"}, true); return pc + 1 < n && ins[pc + 1].op == EXTRAARG ? pc + 2 : pc + 1;
        case SELF: {
            Expr o = use(i.b, pc), k = rkc(i, pc, true);
            for (KUse &u : k.ks) u.key = true;
            const LuaConst *c = i.k ? kc(i.c) : kc(k.kconst);
            std::string m = c && c->kind == LuaConst::Str && is_ident(c->s) ? paren(o, 10) + ":" + c->s : paren(o, 10) + "[" + k.s + "]";
            if (i.a + 1 >= (int)pend.size()) pend.resize(i.a + 2);
            pend[i.a].has = true, pend[i.a].e = Expr{m}, pend[i.a].table = false, pend[i.a].sticky = false;  // (its call comes next: not written out alone)
            pend[i.a].e.ks = cat({&o.ks, &k.ks});
            pend[i.a + 1].has = true, pend[i.a + 1].e = Expr{"(self)"}, pend[i.a + 1].table = false, pend[i.a + 1].sticky = false;
            self_regs.insert(i.a);
            break;
        }
        case ADDI: bin(use(i.b, pc), Expr{std::to_string(std::abs(i.sc))}, i.sc < 0 ? "-" : "+", 6); break;  // (x - 1, not x + -1)
        case SHRI: bin(use(i.b, pc), Expr{std::to_string(i.sc)}, ">>", 4); break;
        case SHLI: bin(Expr{std::to_string(i.sc)}, use(i.b, pc), "<<", 4); break;
        case ADDK: case SUBK: case MULK: case MODK: case POWK: case DIVK: case IDIVK: case BANDK: case BORK: case BXORK:
        case ADD: case SUB: case MUL: case MOD: case POW: case DIV: case IDIV: case BAND: case BOR: case BXOR: case SHL: case SHR: {
            static const char *const sym[] = {"+", "-", "*", "%", "^", "/", "//", "&", "|", "~", "<<", ">>"};
            static const int prec[] = {6, 6, 7, 7, 9, 7, 7, 4, 4, 4, 4, 4};
            bool kop = i.op <= BXORK;
            int o = kop ? i.op - ADDK : i.op - ADD;
            bin(use(i.b, pc), kop ? kexpr(i.c, pc, 'c') : use(i.c, pc), sym[o], prec[o]);
            break;
        }
        case MMBIN: case MMBINI: case MMBINK: case CLOSE: case TBC: case VARARGPREP: case EXTRAARG: break;
        case UNM: case BNOT: case NOT: case LEN: {
            Expr x = use(i.b, pc);
            const char *o = i.op == UNM ? "-" : i.op == BNOT ? "~" : i.op == NOT ? "not " : "#";
            Expr y{o + paren(x, 8), 8, x.call};
            y.ks = x.ks;
            def(i.a, pc, y);
            break;
        }
        case CONCAT: {
            std::string s;
            bool cl = false;
            KUses ks;
            for (int r = i.a; r < i.a + i.b; r++) { Expr x = use(r, pc); s += (r > i.a ? " .. " : "") + paren(x, 6); cl |= x.call; ks.insert(ks.end(), x.ks.begin(), x.ks.end()); }
            Expr y{s, 5, cl};
            y.ks = ks;
            def(i.a, pc, y);
            break;
        }
        case JMP: {
            int t = pc + 1 + i.sj;
            flush(pc);
            if (t != pc + 1) line(jump_text(t));
            break;
        }
        case CALL: case TAILCALL: {
            bool method = self_regs.erase(i.a) > 0;
            // another call's result waiting outside this call's registers: every waiting call written out first, in
            // order - folded into what comes after, it would run after this call instead of before it
            // (not with a table being built, a list of values open or a method call set up: they hold what came before)
            bool building = !open_multi.empty() || !self_regs.empty() || std::any_of(pend.begin(), pend.end(), [](const Pend &p) { return p.has && p.table; });
            if (i.b != 0 && (i.c == 1 || i.c == 2) && !building)
                for (int r = 0; r < (int)pend.size(); r++)
                    if (pend[r].has && pend[r].e.call && !pend[r].sticky && (r < i.a || r > i.a + i.b - 1)) { flush_calls(pc); break; }
            KUses ks;
            std::string s = call_text(i.a, i.b, pc, method, ks);
            if (i.op == TAILCALL) { flush(pc); line("return " + s, ks); return pc + 1 < n && ins[pc + 1].op == RETURN ? pc + 2 : pc + 1; }
            if (i.c == 1) { flush(pc); line(s, ks); }
            else if (i.c == 2) { Expr x{s, 10, true}; x.ks = ks; def(i.a, pc, x); }
            else if (i.c == 0) { flush_calls(pc); open_multi = s, open_reg = i.a, open_ks = ks; }
            else {
                flush(pc);
                std::string l;
                for (int r = i.a; r < i.a + i.c - 1; r++) l += (r > i.a ? ", " : "") + reg(r, pc);
                line(l + " = " + s, ks);
            }
            break;
        }
        case RETURN: case RETURN0: case RETURN1: {
            std::vector<std::string> v;
            KUses ks;
            auto val = [&](const Expr &e) { v.push_back(e.s), ks.insert(ks.end(), e.ks.begin(), e.ks.end()); };
            if (i.op == RETURN1) val(use(i.a, pc));
            else if (i.op == RETURN && i.b > 1) for (int r = i.a; r < i.a + i.b - 1; r++) val(use(r, pc));
            else if (i.op == RETURN && i.b == 0) {
                for (int r = i.a; r < open_reg; r++) val(use(r, pc));
                if (!open_multi.empty()) v.push_back(open_multi), ks.insert(ks.end(), open_ks.begin(), open_ks.end()), open_multi.clear(), open_ks.clear();
            }
            flush(pc);
            if (pc == n - 1 && v.empty()) break;  // (the implicit one at the end)
            std::string s = "return";
            for (size_t k = 0; k < v.size(); k++) s += (k ? ", " : " ") + v[k];
            line(s, ks);
            break;
        }
        case FORPREP: {
            int lp = pc + 1 + i.bx;  // (the FORLOOP)
            Expr a0 = use(i.a, pc), a1 = use(i.a + 1, pc), a2 = use(i.a + 2, pc);
            flush(pc);
            int save_b = break_to, save_h = loop_head, save_j = loop_jmp;
            break_to = lp + 1, loop_head = loop_jmp = -1;  // (a jump past the loop: break)
            if (lp < e && lp > pc && ins[lp].op == FORLOOP && jumps_within(pc + 1, lp)) {
                line("for " + reg(i.a + 3, pc + 1) + " = " + a0.s + ", " + a1.s + (a2.s == "1" ? "" : ", " + a2.s) + " do", cat({&a0.ks, &a1.ks, &a2.ks}));
                lvl++, range(pc + 1, lp), end_label(lp), lvl--;
                break_to = save_b, loop_head = save_h, loop_jmp = save_j;
                line("end");
                return lp + 1;
            }
            break_to = save_b, loop_head = save_h, loop_jmp = save_j;
            line("-- for prep " + a0.s + ", " + a1.s + ", " + a2.s + "; goto L" + std::to_string(lp + 1) + " when it doesn't run");
            needed.insert(lp + 1);
            break;
        }
        case FORLOOP: flush(pc); line("-- for loop: goto L" + std::to_string(jump_target(pc))); needed.insert(jump_target(pc)); break;
        case TFORPREP: {
            int t = pc + 1 + i.bx;  // (the TFORCALL, then the TFORLOOP back to pc + 1)
            Expr a0 = use(i.a, pc), a1 = use(i.a + 1, pc), a2 = use(i.a + 2, pc);
            flush(pc);
            int save_b = break_to, save_h = loop_head, save_j = loop_jmp;
            break_to = t + 2, loop_head = loop_jmp = -1;
            if (t + 1 < e && t > pc && ins[t].op == TFORCALL && ins[t + 1].op == TFORLOOP && jump_target(t + 1) == pc + 1 && jumps_within(pc + 1, t)) {
                std::string vars;
                for (int r = i.a + 4; r <= i.a + 3 + ins[t].c; r++) vars += (r > i.a + 4 ? ", " : "") + reg(r, pc + 1);
                line("for " + vars + " in " + a0.s + ", " + a1.s + ", " + a2.s + " do", cat({&a0.ks, &a1.ks, &a2.ks}));
                lvl++, range(pc + 1, t), end_label(t), lvl--;
                break_to = save_b, loop_head = save_h, loop_jmp = save_j;
                line("end");
                return t + 2;
            }
            break_to = save_b, loop_head = save_h, loop_jmp = save_j;
            line("-- for in " + a0.s + ", " + a1.s + ", " + a2.s + "; goto L" + std::to_string(t));
            needed.insert(t);
            break;
        }
        case TFORCALL: {
            flush(pc);
            std::string vars;
            for (int r = i.a + 4; r <= i.a + 3 + i.c; r++) vars += (r > i.a + 4 ? ", " : "") + reg(r, pc);
            line(vars + " = " + reg(i.a, pc) + "(" + reg(i.a + 1, pc) + ", " + reg(i.a + 2, pc) + ")");
            break;
        }
        case TFORLOOP:
            flush(pc);
            line("if " + reg(i.a + 4, pc) + " ~= nil then " + reg(i.a + 2, pc) + " = " + reg(i.a + 4, pc) + "; goto L" + std::to_string(jump_target(pc)) + " end");
            needed.insert(jump_target(pc));
            break;
        case SETLIST: {
            std::vector<std::string> items;
            std::vector<KUses> iks;
            auto item = [&](const Expr &e) { items.push_back(e.s), iks.push_back(e.ks); };
            if (i.b == 0) {
                for (int r = i.a + 1; r < open_reg; r++) item(use(r, pc));
                if (!open_multi.empty()) items.push_back(open_multi), iks.push_back(open_ks), open_multi.clear(), open_ks.clear();
            } else
                for (int r = i.a + 1; r <= i.a + i.b; r++) item(use(r, pc));
            if (i.a < (int)pend.size() && pend[i.a].has && pend[i.a].table) {
                pend[i.a].items.insert(pend[i.a].items.end(), items.begin(), items.end());
                for (const KUses &x : iks) pend[i.a].tks.insert(pend[i.a].tks.end(), x.begin(), x.end());
            } else {  // (a table already written out: its items stored one by one)
                flush(pc);
                int base = i.c + (i.k && pc + 1 < n ? (int)(f.code[pc + 1] >> 7) * 256 : 0);
                for (size_t k = 0; k < items.size(); k++) line(reg(i.a, pc) + "[" + std::to_string(base + (int)k + 1) + "] = " + items[k], iks[k]);
            }
            return i.k ? pc + 2 : pc + 1;
        }
        case CLOSURE: {
            if (i.bx >= (int)f.protos.size()) break;
            const Lua54Proto &p = f.protos[i.bx];
            for (const auto &u : p.upvals)  // (what it captures written out first: it may run at once)
                if (u.instack && u.idx < pend.size() && pend[u.idx].has) pend[u.idx].sticky = false, flush_one(u.idx, pc);
            std::vector<std::string> ups;
            for (size_t u = 0; u < p.upvals.size(); u++) {
                std::string nm = u < p.upnames.size() && !p.upnames[u].empty() ? p.upnames[u] : "";
                if (nm.empty()) nm = p.upvals[u].instack ? reg(p.upvals[u].idx, pc) : up(p.upvals[u].idx);
                ups.push_back(nm);
            }
            Fn inner(p, ups, depth + lvl + 1);
            inner.locals = locals;
            inner.sink = sink, inner.path = path, inner.path.push_back(i.bx);
            std::string params;
            for (int a = 0; a < p.params; a++) params += (a ? ", " : "") + inner.reg(a, 0);
            if (p.vararg) params += std::string(p.params ? ", " : "") + "...";
            std::string body = inner.run();
            Expr fx{"function(" + params + ")\n" + body + ind(lvl) + "end", 9, false};
            def(i.a, pc, fx);
            break;
        }
        case VARARG:
            if (i.c == 0) { flush_calls(pc); open_multi = "...", open_reg = i.a, open_ks.clear(); }
            else if (i.c == 2) def(i.a, pc, Expr{"..."});
            else {  // (several: one assignment)
                flush(pc);
                std::string l;
                for (int r = i.a; r < i.a + i.c - 1; r++) l += (r > i.a ? ", " : "") + reg(r, pc);
                line(l + " = ...");
            }
            break;
        default: flush(pc); line("-- " + std::string(i.op < NOPS ? kOpName[i.op] : "?")); break;
        }
        return pc + 1;
    }
    std::set<int> self_regs;

    // an else block holding one if statement and nothing else: "elseif" (the else line at at_else, its body from body)
    void elseif(size_t at_else, size_t body, size_t st_else) {
        std::string in = ind(lvl + 1), tail = "\n" + in + "end\n";
        size_t n = in.size();
        if (out.compare(body, n + 3, in + "if ") != 0 || out.size() < body + tail.size() + 1 ||
            out.compare(out.size() - tail.size(), tail.size(), tail) != 0)
            return;
        size_t stop = out.size() - tail.size() + 1;  // (the last line: its end)
        for (size_t p = out.find('\n', body) + 1; p < stop; p = out.find('\n', p) + 1)  // (its other lines at its level: else / elseif)
            if (out.compare(p, n, in) == 0 && out[p + n] != ' ' && out.compare(p + n, 5, "else\n") != 0 && out.compare(p + n, 7, "elseif ") != 0) return;
        std::string o = ind(lvl) + "else";
        o.reserve(stop - body);
        for (size_t p = body + n; p < stop;) {  // (one level less indented)
            size_t q = out.find('\n', p) + 1;
            o.append(out, p, q - p);
            p = q + (q < stop ? 4 : 0);
        }
        out.resize(at_else);
        out += o;
        // (the statements the same way: else + if -> elseif, the rest one level out, the inner end gone)
        if (recording && st_else + 2 < stmts.size() && stmts[st_else + 1].text.rfind("if ", 0) == 0 && stmts.back().text == "end") {
            stmts[st_else].text = "else" + stmts[st_else + 1].text, stmts[st_else].ks = stmts[st_else + 1].ks;
            stmts.erase(stmts.begin() + (long)st_else + 1);
            stmts.pop_back();
            for (size_t k = st_else + 1; k < stmts.size(); k++) stmts[k].depth--;
        }
    }

    void end_label(int at) {  // (a jump to the instruction closing a block - its else jump, its loop's - lands at the block's end)
        if (labels.count(at)) line("::L" + std::to_string(at) + "::");
    }
    std::string jump_text(int t) {
        if (t == break_to) return "break";
        if (t == loop_jmp) t = loop_head;
        needed.insert(t);
        return "goto L" + std::to_string(t);
    }

    std::string run() {  // (twice: the first pass finds which labels the gotos need)
        analyse();
        for (int pass = 0; pass < 2; pass++) {
            out.clear(), lvl = 0, open_multi.clear(), open_ks.clear(), open_reg = -1, self_regs.clear();
            recording = pass == 1 && sink, stmts.clear();
            labels = needed, needed.clear();
            pend.assign(std::max<int>(f.max_stack, 1) + 2, Pend{});
            range(0, (int)ins.size());
        }
        if (sink) (*sink)[path] = std::move(stmts);
        return_last();
        if (locals && !used.empty()) {
            std::string d = ind(0) + "local";
            for (int r : used) d += (r == *used.begin() ? " " : ", ") + reg(r, 0);
            out = d + "\n" + out;
        }
        return out;
    }
    // a return with more after it in its block (dead code, labels) as do return end: Lua wants it last
    void return_last() {
        std::string o;
        o.reserve(out.size() + 64);
        for (size_t p = 0; p < out.size();) {
            size_t q = out.find('\n', p);
            std::string l = out.substr(p, q - p);
            size_t in = l.find_first_not_of(' '), r = q + 1;
            if (in != std::string::npos && l.compare(in, 6, "return") == 0 && (l.size() == in + 6 || l[in + 6] == ' ') && l.find("function(") == std::string::npos && r < out.size()) {
                std::string nx = out.substr(r, out.find('\n', r) - r);
                size_t nin = nx.find_first_not_of(' ');
                bool closes = nin != in || nx.compare(nin, 3, "end") == 0 || nx.compare(nin, 4, "else") == 0;
                if (!closes) l = l.substr(0, in) + "do " + l.substr(in) + " end";
            }
            o += l + "\n";
            p = r;
        }
        out = o;
    }
};

bool hex_id(const std::string &s, size_t at, size_t &len) {  // (C / S / F + 16 upper-case hex digits at s[at])
    if (at + 17 > s.size() || (s[at] != 'C' && s[at] != 'S' && s[at] != 'F')) return false;
    for (size_t k = 1; k <= 16; k++) {
        char c = s[at + k];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    }
    len = 17;
    return true;
}

}  // namespace

std::string lua54_const_text(const LuaConst &c) {
    char b[64];
    switch (c.kind) {
    case LuaConst::Nil: return "nil";
    case LuaConst::Bool: return c.b ? "true" : "false";
    case LuaConst::Int: std::snprintf(b, sizeof b, "%lld", (long long)c.i); return b;
    case LuaConst::Num: return num_text(c.n);
    case LuaConst::Str: return quote(c.s);
    }
    return "?";
}

bool lua54_read(const Bytes &file, Lua54Proto &main, std::string &err) {
    static const uint8_t sig[] = {0x1b, 'L', 'u', 'a', 0x54, 0, 0x19, 0x93, '\r', '\n', 0x1a, '\n', 4, 8, 8};
    if (file.size() < 32 || std::memcmp(file.data(), sig, sizeof sig)) { err = "not Lua 5.4 bytecode"; return false; }
    int64_t i;
    double d;
    std::memcpy(&i, file.data() + 15, 8), std::memcpy(&d, file.data() + 23, 8);
    if (i != 0x5678 || d != 370.5) { err = "Lua 5.4 bytecode of another machine"; return false; }
    Reader r{file, 32};  // (31: the main function's upvalue count)
    if (!r.function(main, "", 0)) { err = "the bytecode is cut short or malformed"; return false; }
    return true;
}

namespace {
struct Writer {  // (ldump.c 5.4: sizes and ints as varints, strings size + 1 then the bytes, 0 for none)
    Bytes b;
    template <class T> void put(T v) { const uint8_t *p = (const uint8_t *)&v; b.insert(b.end(), p, p + sizeof v); }
    void size(size_t x) {  // (7 bits a byte, most significant first, the last byte's high bit set)
        uint8_t t[12];
        int n = 0;
        do t[n++] = (uint8_t)(x & 0x7F), x >>= 7; while (x);
        t[0] |= 0x80;
        while (n) b.push_back(t[--n]);
    }
    void str(const std::string &s) { size(s.size() + 1), b.insert(b.end(), s.begin(), s.end()); }
    void function(const Lua54Proto &f, const std::string &parent_source, bool main) {
        if ((!main && f.source == parent_source) || (main && f.source.empty())) size(0);  // (none: the parent's; stripped)
        else str(f.source);
        size((size_t)f.line), size((size_t)f.last_line);
        put<uint8_t>(f.params), put<uint8_t>(f.vararg), put<uint8_t>(f.max_stack);
        size(f.code.size());
        for (uint32_t c : f.code) put<uint32_t>(c);
        size(f.k.size());
        for (const LuaConst &c : f.k) {
            switch (c.kind) {
            case LuaConst::Nil: put<uint8_t>(0x00); break;
            case LuaConst::Bool: put<uint8_t>(c.b ? 0x11 : 0x01); break;
            case LuaConst::Int: put<uint8_t>(0x03), put<int64_t>(c.i); break;
            case LuaConst::Num: put<uint8_t>(0x13), put<double>(c.n); break;
            case LuaConst::Str: put<uint8_t>(c.s.size() <= 40 ? 0x04 : 0x14), str(c.s); break;  // (short strings: up to 40 bytes)
            }
        }
        size(f.upvals.size());
        for (const auto &u : f.upvals) put<uint8_t>(u.instack), put<uint8_t>(u.idx), put<uint8_t>(u.kind);
        size(f.protos.size());
        for (const Lua54Proto &p : f.protos) function(p, f.source, false);
        size(f.lineinfo.size());
        for (int8_t l : f.lineinfo) put<int8_t>(l);
        size(f.abslines.size());
        for (auto &l : f.abslines) size((size_t)l.first), size((size_t)l.second);
        size(f.locals.size());
        for (auto &l : f.locals) str(l.name), size((size_t)l.from), size((size_t)l.to);
        size(f.upnames.size());
        for (auto &u : f.upnames) str(u);
    }
};
}  // namespace

Bytes lua54_write(const Lua54Proto &main) {
    Writer w;
    static const uint8_t head[] = {0x1b, 'L', 'u', 'a', 0x54, 0, 0x19, 0x93, '\r', '\n', 0x1a, '\n', 4, 8, 8};
    w.b.assign(head, head + sizeof head);
    w.put<int64_t>(0x5678), w.put<double>(370.5);
    w.put<uint8_t>((uint8_t)main.upvals.size());
    w.function(main, "", true);
    return w.b;
}

Lua54Totals lua54_totals(const Lua54Proto &f) {
    Lua54Totals t;
    t.functions = 1, t.instructions = f.code.size(), t.constants = f.k.size(), t.upvalues = f.upvals.size();
    for (const LuaConst &c : f.k) t.strings += c.kind == LuaConst::Str;
    for (const Lua54Proto &p : f.protos) {
        Lua54Totals s = lua54_totals(p);
        t.functions += s.functions, t.instructions += s.instructions, t.constants += s.constants, t.upvalues += s.upvalues, t.strings += s.strings;
    }
    return t;
}

const Lua54Proto *lua54_proto(const Lua54Proto &main, const std::vector<int> &path) {
    const Lua54Proto *p = &main;
    for (int i : path) {
        if (i < 0 || i >= (int)p->protos.size()) return nullptr;
        p = &p->protos[(size_t)i];
    }
    return p;
}

std::string lua54_rename(const std::string &text, const Lua54Rename &rename) {
    if (!rename) return text;
    std::string o;
    o.reserve(text.size());
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    for (size_t i = 0; i < text.size();) {
        size_t len;
        if ((i == 0 || !word(text[i - 1])) && hex_id(text, i, len) && (i + len >= text.size() || !word(text[i + len]))) {
            std::string id = text.substr(i, len), nm = rename(id);
            o += nm.empty() ? id : nm;
            i += len;
        } else o += text[i++];
    }
    return o;
}

std::string lua54_decompile(const Lua54Proto &f, const std::vector<std::string> &upnames, int depth,
                            const std::vector<std::string> &params, const Lua54Rename &rename, bool locals) {
    Fn fn(f, upnames, depth);
    fn.pnames = params;
    fn.locals = locals;
    return lua54_rename(fn.run(), rename);
}

std::string lua54_decompile_chunk(const Lua54Proto &main, const Lua54Rename &rename, bool locals) {
    Fn fn(main, main.upnames.empty() ? std::vector<std::string>{"_ENV"} : main.upnames, 0);
    fn.locals = locals;
    return lua54_rename(fn.run(), rename);
}

Lua54Ins lua54_decode(uint32_t i) { return decode(i); }
uint32_t lua54_abc(int op, int a, int b, int c, int k) { return (uint32_t)op | (uint32_t)a << 7 | (uint32_t)k << 15 | (uint32_t)b << 16 | (uint32_t)c << 24; }
uint32_t lua54_abx(int op, int a, int bx) { return (uint32_t)op | (uint32_t)a << 7 | (uint32_t)bx << 15; }
uint32_t lua54_sj(int op, int sj) { return (uint32_t)op | (uint32_t)(sj + 16777215) << 7; }
const char *lua54_op_name(int op) { return op >= 0 && op < NOPS ? kOpName[op] : nullptr; }
int lua54_op(const char *name) {
    for (int k = 0; k < NOPS; k++) if (!std::strcmp(kOpName[k], name)) return k;
    return -1;
}

std::vector<Lua54Member> lua54_haxe_members(const Lua54Proto &main) {
    // each register's value, followed in order (the class building is straight-line code): the globals table, a
    // string constant, a class (a global C...), its prototype, an inner function
    struct Val { enum Kind { None, Env, Str, Cls, Proto, Fn } kind = None; std::string s; int fn = -1; };
    std::vector<Val> r((size_t)main.max_stack + 2);
    std::vector<Lua54Member> out;
    auto str = [&](int k) -> const std::string * { return k >= 0 && k < (int)main.k.size() && main.k[k].kind == LuaConst::Str ? &main.k[k].s : nullptr; };
    auto at = [&](int x) -> Val & { if (x >= (int)r.size()) r.resize((size_t)x + 1); return r[(size_t)x]; };
    auto global = [&](const std::string *s) { Val v; if (s && s->size() > 1 && (*s)[0] == 'C') v.kind = Val::Cls, v.s = *s; return v; };
    auto field = [&](const Val &t, const std::string *s) {  // (t.s)
        if (t.kind == Val::Env) return global(s);
        Val v;
        if (t.kind == Val::Cls && s && *s == "prototype") v.kind = Val::Proto, v.s = t.s;
        return v;
    };
    auto store = [&](const Val &t, const std::string *key, const Val &v, int pc) {
        if ((t.kind == Val::Cls || t.kind == Val::Proto) && key && v.kind == Val::Fn) out.push_back(Lua54Member{t.s, *key, t.kind == Val::Proto, v.fn, pc});
    };
    Fn all(main, {}, 0);  // (for which registers each instruction writes)
    for (size_t pc = 0; pc < main.code.size(); pc++) {
        Ins i = decode(main.code[pc]);
        Val rk = i.k ? Val{} : at(i.c);
        switch (i.op) {
        case LOADK: at(i.a) = Val{Val::Str, str(i.bx) ? *str(i.bx) : ""}; break;
        case GETUPVAL: at(i.a) = Val{i.b == 0 ? Val::Env : Val::None}; break;  // (the chunk's _ENV)
        case GETTABUP: at(i.a) = global(str(i.c)); break;
        case GETFIELD: at(i.a) = field(at(i.b), str(i.c)); break;
        case GETTABLE: { Val k = at(i.c); at(i.a) = field(at(i.b), k.kind == Val::Str ? &k.s : nullptr); break; }
        case CLOSURE: at(i.a) = Val{Val::Fn, "", i.bx}; break;
        case SETTABUP: break;
        case SETFIELD: store(at(i.a), str(i.b), rk, (int)pc); break;
        case SETTABLE: { Val k = at(i.b); store(at(i.a), k.kind == Val::Str ? &k.s : nullptr, rk, (int)pc); break; }
        case MOVE: at(i.a) = at(i.b); break;
        default: {  // (anything else written: unknown)
            std::vector<int> rd, wr;
            all.regs_of((int)pc, rd, wr);
            for (int w : wr) at(w) = Val{};
        }
        }
    }
    return out;
}

std::map<std::vector<int>, std::vector<LuaStmt>> lua54_listing(const Lua54Proto &main, const std::vector<int> &path,
                                                               const std::vector<std::string> &upnames,
                                                               const std::vector<std::string> &params, const Lua54Rename &rename) {
    std::map<std::vector<int>, std::vector<LuaStmt>> sink;
    const Lua54Proto *p = lua54_proto(main, path);
    if (!p) return sink;
    Fn fn(*p, upnames, 1);
    fn.pnames = params, fn.sink = &sink, fn.path = path;
    fn.run();
    if (rename)
        for (auto &[q, sts] : sink) for (LuaStmt &st : sts) st.text = lua54_rename(st.text, rename);
    return sink;
}

namespace {
bool same_const(const LuaConst &a, const LuaConst &b) {  // (floats bit for bit: 0.0 and -0.0 apart)
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case LuaConst::Nil: return true;
    case LuaConst::Bool: return a.b == b.b;
    case LuaConst::Int: return a.i == b.i;
    case LuaConst::Num: return std::memcmp(&a.n, &b.n, sizeof a.n) == 0;
    case LuaConst::Str: return a.s == b.s;
    }
    return false;
}
// the constant an operand names: 'x' Bx, 'a' Ax, 'b' B, 'c' C (-1: none)
int operand_k(uint32_t w, char field) {
    switch (field) {
    case 'x': return (int)(w >> 15);
    case 'a': return (int)(w >> 7);
    case 'b': return (int)((w >> 16) & 0xFF);
    case 'c': return (int)((w >> 24) & 0xFF);
    }
    return -1;
}
uint32_t with_k(uint32_t w, char field, int k) {
    switch (field) {
    case 'x': return (w & 0x7FFFu) | ((uint32_t)k << 15);
    case 'a': return (w & 0x7Fu) | ((uint32_t)k << 7);
    case 'b': return (w & ~(0xFFu << 16)) | ((uint32_t)k << 16);
    case 'c': return (w & ~(0xFFu << 24)) | ((uint32_t)k << 24);
    }
    return w;
}
int max_k(char field) { return field == 'x' ? 0x1FFFF : field == 'a' ? 0x1FFFFFF : 0xFF; }
// a constant index for v in p usable by that operand: an equal one already there, else a new one (-1: past its reach)
int k_for(Lua54Proto &p, const LuaConst &v, char field) {
    for (size_t i = 0; i < p.k.size() && (int)i <= max_k(field); i++) if (same_const(p.k[i], v)) return (int)i;
    if ((int)p.k.size() > max_k(field)) return -1;
    p.k.push_back(v);
    return (int)p.k.size() - 1;
}
bool fits_sbx(const LuaConst &v, int64_t &n) {  // (LOADI / LOADF's -65535..65536; a float: a whole one)
    if (v.kind == LuaConst::Int) n = v.i;
    else if (v.kind == LuaConst::Num && v.n == std::floor(v.n) && std::fabs(v.n) < 1e9 && !(v.n == 0 && std::signbit(v.n))) n = (int64_t)v.n;
    else return false;
    return n >= -65535 && n <= 65536;
}
}  // namespace

bool lua54_value(const Lua54Proto &main, const LuaKRef &r, LuaConst &v) {
    const Lua54Proto *p = lua54_proto(main, r.path);
    if (!p || r.pc < 0 || r.pc >= (int)p->code.size()) return false;
    uint32_t w = p->code[(size_t)r.pc];
    Ins d = decode(w);
    v = LuaConst{};
    switch (r.field) {
    case 'o':
        if (d.op != LOADTRUE && d.op != LOADFALSE) return false;
        v.kind = LuaConst::Bool, v.b = d.op == LOADTRUE;
        return true;
    case 'i':
        if (d.op == LOADK) break;  // (made a constant by an edit: the reference is stale but still right)
        if (d.op != LOADI && d.op != LOADF) return false;
        if (d.op == LOADI) v.kind = LuaConst::Int, v.i = d.sbx;
        else v.kind = LuaConst::Num, v.n = d.sbx;
        return true;
    case 's':
        if (d.op == EQK) { if (d.b >= (int)p->k.size()) return false; v = p->k[(size_t)d.b]; return true; }
        if (d.op < EQI || d.op > GEI) return false;
        if (d.c) v.kind = LuaConst::Num, v.n = d.sb;
        else v.kind = LuaConst::Int, v.i = d.sb;
        return true;
    }
    int k = r.field == 'i' ? d.bx : operand_k(w, r.field);
    if (k < 0 || k >= (int)p->k.size()) return false;
    v = p->k[(size_t)k];
    return true;
}

bool lua54_set_const(Lua54Proto &main, const LuaKRef &r, const LuaConst &v, std::string &err) {
    Lua54Proto *p = const_cast<Lua54Proto *>(lua54_proto(main, r.path));
    if (!p || r.pc < 0 || r.pc >= (int)p->code.size()) { err = "no such value"; return false; }
    uint32_t &w = p->code[(size_t)r.pc];
    Ins d = decode(w);
    auto set_op = [&](int op) { w = (w & ~0x7Fu) | (uint32_t)op; };
    switch (r.field) {
    case 'o':  // (LOADTRUE / LOADFALSE)
        if (d.op != LOADTRUE && d.op != LOADFALSE) { err = "not a true / false load"; return false; }
        if (v.kind != LuaConst::Bool) { err = "true or false only here"; return false; }
        set_op(v.b ? LOADTRUE : LOADFALSE);
        return true;
    case 'i': {  // (LOADI / LOADF: the number in sBx; else a LOADK of a constant)
        if (d.op == LOADK) { LuaKRef x = r; x.field = 'x', x.k = d.bx; return lua54_set_const(main, x, v, err); }
        if (d.op != LOADI && d.op != LOADF) { err = "not a number load"; return false; }
        int64_t n;
        if (fits_sbx(v, n)) {
            set_op(v.kind == LuaConst::Int ? LOADI : LOADF);
            w = (w & 0x7FFFu) | ((uint32_t)(n + 65535) << 15);
            return true;
        }
        int k = k_for(*p, v, 'x');
        if (k < 0) { err = "the function has too many constants for a LOADK of this value"; return false; }
        set_op(LOADK);
        w = with_k(w, 'x', k);
        return true;
    }
    case 's': {  // (EQI / LTI / LEI / GTI / GEI: the number in sB, C set for a float)
        if (d.op == EQK) { LuaKRef x = r; x.field = 'b', x.k = d.b; return lua54_set_const(main, x, v, err); }
        if (d.op < EQI || d.op > GEI) { err = "not a comparison with a number"; return false; }
        int64_t n;
        if (fits_sbx(v, n) && n >= -127 && n <= 128) {
            w = (w & ~(0xFFu << 16) & ~(0xFFu << 24)) | ((uint32_t)(n + 127) << 16) | ((uint32_t)(v.kind == LuaConst::Num) << 24);
            return true;
        }
        if (d.op != EQI) { err = "this comparison holds a number from -127 to 128 only (a bigger one needs a register: not in place)"; return false; }
        int k = k_for(*p, v, 'b');  // (EQI -> EQK: the value a constant)
        if (k < 0) { err = "the function has too many constants for this comparison's"; return false; }
        set_op(EQK);
        w = (w & ~(0xFFu << 24));
        w = with_k(w, 'b', k);
        return true;
    }
    case 'x': case 'a': case 'b': case 'c': break;
    default: err = "unknown operand"; return false;
    }
    int cur = operand_k(w, r.field);
    if (cur != r.k || cur < 0 || cur >= (int)p->k.size()) { err = "the reference is stale (the code changed)"; return false; }
    // what the operand takes: keys (GETFIELD / GETTABUP / SETFIELD / SETTABUP's) short strings; arithmetic numbers
    bool key = ((d.op == GETTABUP || d.op == GETFIELD) && r.field == 'c') || ((d.op == SETTABUP || d.op == SETFIELD) && r.field == 'b');
    if (key && (v.kind != LuaConst::Str || v.s.size() > 40)) { err = "a field name: a string of 40 bytes at most"; return false; }
    if (d.op == SELF && r.field == 'c' && v.kind != LuaConst::Str) { err = "a method name: a string"; return false; }
    if (d.op >= ADDK && d.op <= IDIVK && v.kind != LuaConst::Int && v.kind != LuaConst::Num) { err = "a number here (arithmetic)"; return false; }
    if (d.op >= BANDK && d.op <= BXORK && v.kind != LuaConst::Int) { err = "a whole number here (bitwise arithmetic)"; return false; }
    // its uses in the function (an arithmetic K's MMBINK after it: the same use)
    int uses = 0;
    for (size_t pc = 0; pc < p->code.size(); pc++) {
        uint32_t c = p->code[pc];
        Ins i = decode(c);
        switch (i.op) {
        case LOADK: uses += i.bx == r.k; break;
        case EXTRAARG: uses += pc > 0 && decode(p->code[pc - 1]).op == LOADKX && (int)(c >> 7) == r.k; break;
        case GETTABUP: case GETFIELD: uses += i.c == r.k; break;
        case SETTABUP: case SETFIELD: uses += (i.b == r.k) + (i.k && i.c == r.k); break;
        case SETTABLE: case SETI: case SELF: uses += i.k && i.c == r.k; break;
        case EQK: uses += i.b == r.k; break;
        case MMBINK: break;
        default: if (i.op >= ADDK && i.op <= BXORK) uses += i.c == r.k;
        }
    }
    if (uses <= 1) { p->k[(size_t)r.k] = v; return true; }
    int k = k_for(*p, v, r.field);
    if (k < 0) { err = "the function has too many constants: a new one wouldn't fit this instruction's operand"; return false; }
    w = with_k(w, r.field, k);
    if (d.op >= ADDK && d.op <= BXORK && r.pc + 1 < (int)p->code.size()) {  // (its metamethod fallback names the constant too)
        uint32_t &m = p->code[(size_t)r.pc + 1];
        if (decode(m).op == MMBINK && decode(m).b == r.k) m = with_k(m, 'b', k);
    }
    return true;
}

std::string lua54_disassemble(const Lua54Proto &f) {
    std::string o;
    char b[256];
    for (size_t pc = 0; pc < f.code.size(); pc++) {
        Ins i = decode(f.code[pc]);
        std::snprintf(b, sizeof b, "%4zu  %-10s a %3d k %d b %3d c %3d   bx %d sbx %d sj %d\n", pc + 1, i.op < NOPS ? kOpName[i.op] : "?", i.a, i.k, i.b, i.c, i.bx, i.sbx, i.sj);
        o += b;
    }
    return o;
}

}  // namespace ls
