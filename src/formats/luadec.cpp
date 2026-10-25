#include "luadec.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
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
    std::string str() {  // (a size byte, 0xFF: a size_t follows; the size counts one more than the bytes)
        size_t n = get<uint8_t>();
        if (n == 0xFF) n = (size_t)get<uint64_t>();
        if (!n) return "";
        n--;
        if (at + n > b.size()) { ok = false; return ""; }
        std::string s((const char *)b.data() + at, n);
        at += n;
        return s;
    }
    bool function(LuaProto &f, const std::string &parent_source, int depth) {
        if (depth > 200) return ok = false;
        f.source = str();
        if (f.source.empty()) f.source = parent_source;
        f.line = get<int32_t>(), f.last_line = get<int32_t>();
        f.params = get<uint8_t>(), f.vararg = get<uint8_t>(), f.max_stack = get<uint8_t>();
        int32_t n = get<int32_t>();
        if (!ok || n < 0 || (size_t)n * 4 > b.size()) return ok = false;
        f.code.resize((size_t)n);
        for (auto &c : f.code) c = get<uint32_t>();
        n = get<int32_t>();
        if (!ok || n < 0 || (size_t)n > b.size()) return ok = false;
        f.k.resize((size_t)n);
        for (LuaConst &c : f.k) {
            uint8_t t = get<uint8_t>();
            switch (t) {
            case 0: c.kind = LuaConst::Nil; break;
            case 1: c.kind = LuaConst::Bool, c.b = get<uint8_t>() != 0; break;
            case 3: c.kind = LuaConst::Num, c.n = get<double>(); break;
            case 0x13: c.kind = LuaConst::Int, c.i = get<int64_t>(); break;
            case 4: case 0x14: c.kind = LuaConst::Str, c.s = str(); break;
            default: return ok = false;
            }
        }
        n = get<int32_t>();
        if (!ok || n < 0 || n > 256) return ok = false;
        f.upvals.resize((size_t)n);
        for (auto &u : f.upvals) u.first = get<uint8_t>(), u.second = get<uint8_t>();
        n = get<int32_t>();
        if (!ok || n < 0 || (size_t)n > b.size()) return ok = false;
        f.protos.resize((size_t)n);
        for (LuaProto &p : f.protos) if (!function(p, f.source, depth + 1)) return false;
        n = get<int32_t>();
        if (!ok || n < 0 || (size_t)n * 4 > b.size()) return ok = false;
        f.lines.resize((size_t)n);
        for (int &l : f.lines) l = get<int32_t>();
        n = get<int32_t>();
        if (!ok || n < 0 || (size_t)n > b.size()) return ok = false;
        f.locals.resize((size_t)n);
        for (auto &l : f.locals) l.name = str(), l.from = get<int32_t>(), l.to = get<int32_t>();
        n = get<int32_t>();
        if (!ok || n < 0 || n > 256) return ok = false;
        f.upnames.resize((size_t)n);
        for (auto &u : f.upnames) u = str();
        return ok;
    }
};

// ---- instructions

enum Op {
    MOVE, LOADK, LOADKX, LOADBOOL, LOADNIL, GETUPVAL, GETTABUP, GETTABLE, SETTABUP, SETUPVAL, SETTABLE, NEWTABLE, SELF,
    ADD, SUB, MUL, MOD, POW, DIV, IDIV, BAND, BOR, BXOR, SHL, SHR, UNM, BNOT, NOT, LEN, CONCAT, JMP, EQ, LT, LE, TEST,
    TESTSET, CALL, TAILCALL, RETURN, FORLOOP, FORPREP, TFORCALL, TFORLOOP, SETLIST, CLOSURE, VARARG, EXTRAARG, NOPS
};
const char *const kOpName[] = {"MOVE", "LOADK", "LOADKX", "LOADBOOL", "LOADNIL", "GETUPVAL", "GETTABUP", "GETTABLE",
    "SETTABUP", "SETUPVAL", "SETTABLE", "NEWTABLE", "SELF", "ADD", "SUB", "MUL", "MOD", "POW", "DIV", "IDIV", "BAND",
    "BOR", "BXOR", "SHL", "SHR", "UNM", "BNOT", "NOT", "LEN", "CONCAT", "JMP", "EQ", "LT", "LE", "TEST", "TESTSET",
    "CALL", "TAILCALL", "RETURN", "FORLOOP", "FORPREP", "TFORCALL", "TFORLOOP", "SETLIST", "CLOSURE", "VARARG", "EXTRAARG"};

struct Ins {
    int op, a, b, c, bx, sbx;
};
Ins decode(uint32_t i) {
    Ins d;
    d.op = (int)(i & 0x3F), d.a = (int)((i >> 6) & 0xFF), d.c = (int)((i >> 14) & 0x1FF), d.b = (int)((i >> 23) & 0x1FF);
    d.bx = (int)(i >> 14), d.sbx = d.bx - 131071;
    return d;
}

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

// an expression and how tightly it binds (for parentheses): 10 atom / call / index, 8 unary, 7 * /, 6 + -, 5 .., 4 cmp, 3 and, 2 or
struct KUse { int pc; char field; int k; };  // (a constant used: the instruction, its operand x Bx / b B / c C / a Ax)
struct Expr {
    std::string s;
    int prec = 10;
    bool call = false;   // (has side effects: kept in order with the statements)
    std::vector<KUse> ks;  // (the constants it's made of: what an editor can change)
    int closure = -1;      // (a function made here: its index among the inner functions)
    int kconst = -1;       // (exactly one constant: its index)
};
std::vector<KUse> cat(std::initializer_list<const std::vector<KUse> *> v) {
    std::vector<KUse> o;
    for (auto *x : v) o.insert(o.end(), x->begin(), x->end());
    return o;
}

struct Sink {  // (lua_listing: every function's statements, and the class methods found)
    std::map<std::vector<int>, std::vector<LuaStmt>> stmts;
    std::vector<LuaMethod> methods;
};

std::string paren(const Expr &e, int need) { return e.prec < need ? "(" + e.s + ")" : e.s; }

// ---- decompiling one function

struct Fn {
    const LuaProto &f;
    std::vector<std::string> upname;  // (what each upvalue is called here)
    int depth;                        // (indentation of nested functions)
    std::vector<Ins> ins;
    std::set<int> targets;            // (jump targets: where blocks start)
    std::set<int> labels, needed;     // (labels written: the gotos of the previous pass; gotos written in this one)
    std::string out;

    std::vector<int> path;   // (this function: inner-function indices from the chunk's)
    Sink *sink = nullptr;
    bool recording = false;  // (the final pass)
    std::vector<LuaStmt> stmts;
    std::map<int, std::vector<std::pair<std::string, int>>> proto_calls;  // (register -> the methods its call result names)

    // editable: Lua that compiles (lua_editable) - the registers declared local at the top, the hash idiom as H("x"),
    // returns closed in do ... end when more follows, what can't be expressed marked "-- !!" (and listed in notes)
    bool editable = false;
    std::vector<std::string> *notes = nullptr;
    mutable std::set<std::string> seen_regs;  // (the registers this function names: its locals)
    int break_to = -1, loop_head = -1, loop_jmp = -1;  // (inside a loop: its exit, its head, its back-jump)

    Fn(const LuaProto &p, std::vector<std::string> ups, int d) : f(p), upname(std::move(ups)), depth(d) {
        for (uint32_t c : f.code) ins.push_back(decode(c));
    }

    std::string reg(int r, int pc) const {  // (a register's name: the debug info's local, else rN / the parameters aN)
        int n = 0;
        for (const auto &l : f.locals) {
            if (l.from <= pc && pc < l.to) {
                if (n == r) { if (editable && r >= f.params) seen_regs.insert(l.name); return l.name; }
                n++;
            }
        }
        std::string nm = r < f.params ? "a" + std::to_string(r) : "r" + std::to_string(r);
        if (editable && std::find(upname.begin(), upname.end(), nm) != upname.end()) nm += "_";  // (not the package's / an upvalue's name)
        if (editable && r >= f.params) seen_regs.insert(nm);
        return nm;
    }
    void note(const std::string &s) { if (notes) notes->push_back(s); }
    std::string kstr(int i) const { return i < (int)f.k.size() ? lua_const_text(f.k[i]) : "K" + std::to_string(i); }
    const LuaConst *kc(int i) const { return i < (int)f.k.size() ? &f.k[i] : nullptr; }

    // per register: the expression waiting to be used (folded into its one reader), or none (then the register's name)
    struct Pend { bool has = false; Expr e; int uses = 0; std::vector<std::string> items; bool table = false, sticky = false; std::vector<KUse> tks; };
    std::vector<Pend> pend;
    std::vector<int> uses_at;  // (instruction defining a register -> how many times it is read before redefined, same block)
    std::string open_multi;    // (the last call / vararg left open: CALL B=0 / RETURN B=0 take everything from it)
    std::vector<KUse> open_ks;
    int open_reg = -1;         // (where its results start)

    // registers an instruction reads and writes (for the use counts)
    int open_base(int pc) const {  // (the register the call / vararg left open before pc starts its results at)
        for (int q = pc - 1; q >= 0; q--) {
            const Ins &j = ins[q];
            if ((j.op == CALL && j.c == 0) || (j.op == VARARG && j.b == 0)) return j.a;
        }
        return -1;
    }
    void regs_of(int pc, std::vector<int> &rd, std::vector<int> &wr, bool table_target = true) const {
        const Ins &i = ins[pc];
        auto rk = [&](int x) { if (!(x & 0x100)) rd.push_back(x); };
        switch (i.op) {
        case MOVE: rd.push_back(i.b), wr.push_back(i.a); break;
        case LOADK: case LOADKX: case LOADBOOL: case GETUPVAL: case NEWTABLE: wr.push_back(i.a); break;
        case CLOSURE:  // (the registers it captures: read - a value only a closure reads isn't dropped)
            if (i.bx < (int)f.protos.size()) for (const auto &u : f.protos[(size_t)i.bx].upvals) if (u.first) rd.push_back(u.second);
            wr.push_back(i.a);
            break;
        case LOADNIL: for (int r = i.a; r <= i.a + i.b; r++) wr.push_back(r); break;
        case GETTABUP: rk(i.c), wr.push_back(i.a); break;
        case GETTABLE: rd.push_back(i.b), rk(i.c), wr.push_back(i.a); break;
        case SETTABUP: rk(i.b), rk(i.c); break;
        case SETUPVAL: rd.push_back(i.a); break;
        case SETTABLE: if (table_target) rd.push_back(i.a); rk(i.b), rk(i.c); break;  // (into a table being built: no use)
        case SELF: rd.push_back(i.b), rk(i.c), wr.push_back(i.a), wr.push_back(i.a + 1); break;
        case UNM: case BNOT: case NOT: case LEN: rd.push_back(i.b), wr.push_back(i.a); break;
        case CONCAT: for (int r = i.b; r <= i.c; r++) rd.push_back(r); wr.push_back(i.a); break;
        case EQ: case LT: case LE: rk(i.b), rk(i.c); break;
        case TEST: rd.push_back(i.a); break;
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
        case FORLOOP: case FORPREP: rd.push_back(i.a), rd.push_back(i.a + 1), rd.push_back(i.a + 2); wr.push_back(i.a); wr.push_back(i.a + 3); break;
        case TFORCALL: rd.push_back(i.a), rd.push_back(i.a + 1), rd.push_back(i.a + 2); for (int r = i.a + 3; r <= i.a + 2 + i.c; r++) wr.push_back(r); break;
        case TFORLOOP: rd.push_back(i.a + 1), wr.push_back(i.a); break;
        case SETLIST:
            if (table_target) rd.push_back(i.a);
            if (i.b > 0) for (int r = i.a + 1; r <= i.a + i.b; r++) rd.push_back(r);
            else for (int r = i.a + 1; r <= open_base(pc); r++) rd.push_back(r);
            break;
        case VARARG: if (i.b > 1) for (int r = i.a; r < i.a + i.b - 1; r++) wr.push_back(r); else if (i.b == 0) wr.push_back(i.a); break;
        default:
            if (i.op >= ADD && i.op <= SHR) rk(i.b), rk(i.c), wr.push_back(i.a);
        }
    }

    std::vector<int> block_start;  // (pc -> the start of its basic block)
    std::vector<std::pair<int, int>> jumps;  // (every jump: from, to)
    int jump_target(int pc) const {          // (-1: falls through only)
        const Ins &i = ins[pc];
        if (i.op == JMP || i.op == FORLOOP || i.op == FORPREP || i.op == TFORLOOP) return pc + 1 + i.sbx;
        if (i.op == LOADBOOL && i.c) return pc + 2;
        return -1;
    }
    int succs(int q, int out[2]) const {  // (where control goes after instruction q)
        const Ins &j = ins[q];
        int c = 0;
        switch (j.op) {
        case JMP: case FORPREP: out[c++] = q + 1 + j.sbx; break;
        case FORLOOP: case TFORLOOP: out[c++] = q + 1, out[c++] = q + 1 + j.sbx; break;
        case EQ: case LT: case LE: case TEST: case TESTSET: out[c++] = q + 1, out[c++] = q + 2; break;
        case LOADBOOL: out[c++] = j.c ? q + 2 : q + 1; break;
        case RETURN: case TAILCALL: break;
        default: out[c++] = q + 1;
        }
        return c;
    }
    std::vector<int> mark;  // (live_from's visited set: a generation per search)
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
            if (t >= 0 || i.op == EQ || i.op == LT || i.op == LE || i.op == TEST || i.op == TESTSET || i.op == RETURN || i.op == TAILCALL)
                if (pc + 1 <= n) leader[pc + 1] = 1;
        }
        block_start.assign(n, 0);
        for (int pc = 0, s = 0; pc < n; pc++) {
            if (leader[pc]) s = pc;
            block_start[pc] = s;
        }
        // uses of each definition: reads before the register is written again, inside the block; still live where the
        // block ends (some path on reads it before writing it): "many"
        uses_at.assign(n, 0);
        mark.assign((size_t)n, 0);
        for (int pc = 0; pc < n; pc++) {
            std::vector<int> rd, wr;
            regs_of(pc, rd, wr);
            if (wr.size() != 1) { uses_at[pc] = 99; continue; }
            int r = wr[0], cnt = 0, q = pc + 1;
            bool live = false, written = false, ctor = ins[pc].op == NEWTABLE;  // (a table's own field stores don't use it up)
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
    int lvl = 0;  // (nesting inside this function)
    void line(std::string s, const std::vector<KUse> &ks = {}) {
        if (editable && s.rfind("-- ", 0) == 0) { s = "-- !! " + s.substr(3); note(s.substr(6)); }  // (an instruction with no Lua for it)
        out += ind(lvl) + s + "\n";
        if (!recording) return;
        LuaStmt st;
        st.text = s, st.depth = lvl;
        for (const KUse &u : ks) st.ks.push_back(LuaKRef{path, u.pc, u.field, u.k});
        stmts.push_back(std::move(st));
    }

    Expr use(int r, int pc) {  // (a register read: its waiting expression, used up, or its name)
        if (r < (int)pend.size() && pend[r].has) {
            Pend &p = pend[r];
            if (p.table) {
                std::string t = "{";
                for (size_t k = 0; k < p.items.size(); k++) t += (k ? ", " : "") + p.items[k];
                p.e.s = t + "}";
                p.e.ks = p.tks;
            }
            Expr e = p.e;
            if (!p.sticky) p.has = false;  // (a constant read several times in its block: copied into each)
            return e;
        }
        return Expr{reg(r, pc), 10, false};
    }
    Expr rk(int x, int pc, char field = 0) {  // (field: track the constant as that operand's)
        if (!(x & 0x100)) return use(x, pc);
        Expr e{kstr(x & 0xFF), 10, false};
        if (field) e.ks.push_back(KUse{pc, field, x & 0xFF});
        e.kconst = x & 0xFF;
        return e;
    }
    void flush(int pc, int except = -1) {  // (waiting expressions written out, in register order: before a statement)
        for (int r = 0; r < (int)pend.size(); r++)
            if (pend[r].has && pend[r].sticky) pend[r].has = false;  // (constants: all their reads were in this block)
            else if (pend[r].has && r != except) {
                Expr e = use(r, pc);
                line(reg(r, pc) + " = " + e.s, e.ks);
            }
    }
    void flush_calls(int pc) {  // (only those with side effects: a statement must not run before them)
        for (int r = 0; r < (int)pend.size(); r++)
            if (pend[r].has && pend[r].e.call) {
                Expr e = use(r, pc);
                line(reg(r, pc) + " = " + e.s, e.ks);
            }
    }
    void def(int r, int pc, Expr e, bool table = false) {  // (a register written)
        if (r >= (int)pend.size()) pend.resize(r + 1);
        if (pend[r].has) flush_one(r, pc);
        int op = ins[pc].op;
        bool constant = op == LOADK || op == LOADBOOL || op == LOADNIL || op == LOADKX;
        if (constant && uses_at[pc] > 1 && uses_at[pc] < 99) {
            pend[r].has = true, pend[r].e = e, pend[r].table = false, pend[r].sticky = true;
            return;
        }
        pend[r].sticky = false;
        if (uses_at[pc] == 1 || (table && uses_at[pc] <= 1)) {
            pend[r].has = true, pend[r].e = e, pend[r].table = table, pend[r].items.clear(), pend[r].tks.clear();
            if (table) pend[r].e.prec = 10;
            return;
        }
        if (uses_at[pc] == 0 && !e.call && !table && dead_const(pc, r)) return;  // (a constant never read: loaded for nothing)
        flush_calls(pc);
        if (table) line(reg(r, pc) + " = {}");
        else line(reg(r, pc) + " = " + e.s, e.ks);
    }
    // a constant at pc nothing reads: no instruction reads r before it is written again (in order), and no jump after pc
    // goes back to before it (a loop could read it again)
    bool dead_const(int pc, int r) const {
        int o = ins[pc].op;
        if (o != LOADK && o != LOADBOOL && o != LOADNIL && o != LOADKX) return false;
        for (int q = pc + 1; q < (int)ins.size(); q++) {
            std::vector<int> rd, wr;
            regs_of(q, rd, wr);
            if (std::find(rd.begin(), rd.end(), r) != rd.end()) return false;
            const Ins &j = ins[q];
            if ((j.op == JMP || j.op == FORLOOP || j.op == TFORLOOP) && q + 1 + j.sbx <= pc) return false;
            if (std::find(wr.begin(), wr.end(), r) != wr.end()) return true;
        }
        return true;
    }
    void flush_one(int r, int pc) {
        Expr e = use(r, pc);
        line(reg(r, pc) + " = " + e.s, e.ks);
    }
    std::string index(const Expr &t, const Expr &k, int kidx) {  // t.k / t[k]
        const LuaConst *c = kidx >= 0 ? kc(kidx) : nullptr;
        if (c && c->kind == LuaConst::Str && is_ident(c->s)) return paren(t, 10) + "." + c->s;
        return paren(t, 10) + "[" + k.s + "]";
    }
    std::string call_text(int a, int b, int pc, bool method, int &nargs, std::vector<KUse> &ks, std::vector<Expr> *arg_exprs = nullptr) {
        std::vector<std::string> args;
        Expr fn = use(a, pc);
        ks = fn.ks;
        auto arg = [&](Expr e) { ks.insert(ks.end(), e.ks.begin(), e.ks.end()); if (arg_exprs) arg_exprs->push_back(e); args.push_back(e.s); };
        int first = a + 1;
        std::string self_obj;
        if (method && a + 1 < (int)pend.size()) first = a + 2, pend[a + 1].has = false;  // (SELF put the object in a + 1: implied by ':')
        if (b > 0) for (int r = first; r < a + b; r++) arg(use(r, pc));
        else {  // (up to the open call's results, then them)
            int top = open_reg >= first ? open_reg : first;
            for (int r = first; r < top; r++) arg(use(r, pc));
            if (!open_multi.empty()) { Expr m{open_multi}; m.ks = open_ks; arg(m); open_multi.clear(), open_ks.clear(); }
        }
        nargs = (int)args.size();
        if (editable) {  // (the name-hash idiom: H("x") - the wrapper's local function)
            if (args.size() == 1 && fn.s == "r20._FnvHash.FnvHash_Impl_._new" && args[0].rfind("FnvHash64.new(", 0) == 0 && args[0].back() == ')')
                return "H(" + args[0].substr(14, args[0].size() - 15) + ")";
            for (const std::string &x : args) if (x == "(self)") note("a method call's object was lost: " + fn.s + "(...)");
        }
        std::string s = paren(fn, 10) + "(";
        for (size_t k = 0; k < args.size(); k++) s += (k ? ", " : "") + args[k];
        return s + ")";
    }

    // a condition jump at pc (EQ/LT/LE/TEST/TESTSET, then the JMP at pc + 1): the text of "the jump is taken"
    std::vector<KUse> cond_ks;  // (the last condition's constants)
    std::string cond_taken(int pc) {
        const Ins &i = ins[pc];
        if (i.op == TEST) { Expr e = use(i.a, pc); cond_ks = e.ks; return i.c ? e.s : "not " + paren(e, 8); }
        if (i.op == TESTSET) { Expr e = use(i.b, pc); cond_ks = e.ks; return i.c ? e.s : "not " + paren(e, 8); }
        Expr l = rk(i.b, pc, 'b'), r = rk(i.c, pc, 'c');
        cond_ks = cat({&l.ks, &r.ks});
        const char *op = i.op == EQ ? (i.a ? "==" : "~=") : i.op == LT ? (i.a ? "<" : ">=") : (i.a ? "<=" : ">");
        return paren(l, 5) + " " + op + " " + paren(r, 5);
    }
    // the opposite condition: "not x" -> x, one comparison flipped, else not (...)
    static std::string negate(const std::string &c) {
        if (c.rfind("not ", 0) == 0) return c.substr(4);  // (cond_taken parenthesizes what the not applies to)
        static const char *const ops[] = {"==", "~=", "<=", ">=", "<", ">"}, *const flip[] = {"~=", "==", ">", "<", ">=", "<="};
        int depth = 0, found = -1;
        size_t at = 0;
        for (size_t i = 0; i < c.size(); i++) {  // (the one comparison outside parentheses and strings)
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
        return "not (" + c + ")";
    }
    bool is_cond(int pc) const {
        if (pc + 1 >= (int)ins.size() || ins[pc + 1].op != JMP) return false;
        int o = ins[pc].op;
        return o == EQ || o == LT || o == LE || o == TEST || o == TESTSET;
    }
    // every jump in [s, e) lands in [s, e] - or leaves the enclosing loop (break) / goes back to its head (goto its label)
    bool jumps_within(int s, int e) const {
        for (int pc = s; pc < e; pc++) {
            int t = jump_target(pc);
            if (t >= 0 && (t < s || t > e) && t != break_to && t != loop_head && t != loop_jmp) return false;
        }
        return true;
    }
    // a jump from outside [s, e) lands inside it: no block can hold it (head: at its start too - a loop's head gets its
    // label before the loop, an if's body can't; except_from: the if's own jump)
    bool entered(int s, int e, bool head = true, int except_from = -1) const {
        for (auto [from, to] : jumps)
            if ((from < s || from >= e) && from != except_from && (head ? to > s : to >= s) && to < e) return true;
        return false;
    }
    // the loop starting at h: the last JMP back to h (its back-jump) when all of [h, that] jumps within itself; -1 none
    int loop_end(int h, int e) const {
        int q = -1;
        for (auto [from, to] : jumps) if (to == h && from > h && from < e && ins[from].op == JMP) q = std::max(q, from);
        if (q < 0 || !jumps_within(h, q + 1) || entered(h, q + 1)) return -1;
        return q;
    }

    void range(int s, int e, bool head = false) {  // (head: the label at s is the enclosing loop's, written before it)
        for (int pc = s; pc < e;) {
            if (labels.count(pc) && !(head && pc == s)) { flush(pc); line("::L" + std::to_string(pc) + "::"); }
            int q = loop_end(pc, e);
            pc = q >= 0 ? loop(pc, q) : step(pc, e);
        }
        flush(e);
    }

    // the loop [h, q] (q its back-jump to h): while true do ... end, its exits as break, its head's label kept outside
    int loop(int h, int q) {
        bool tail_cond = q > h && is_cond(q - 1);  // (the back-jump is a condition's: a do ... while)
        int body_end = tail_cond ? q - 1 : q;
        flush(h);
        size_t mark_out = out.size(), mark_st = stmts.size();
        line("while true do");
        int save_b = break_to, save_h = loop_head, save_j = loop_jmp;
        break_to = q + 1, loop_head = h, loop_jmp = q;
        lvl++;
        range(h, body_end, true);
        if (labels.count(body_end)) line("::L" + std::to_string(body_end) + "::");  // (a continue: jumps to the back-jump)
        if (tail_cond) {
            std::string c = cond_taken(q - 1);
            flush(q - 1);
            line("if " + negate(c) + " then break end", cond_ks);
        }
        lvl--;
        break_to = save_b, loop_head = save_h, loop_jmp = save_j;
        line("end");
        // the body opening with its exit condition: while <not it> do
        std::string first = out.substr(mark_out);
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

    // one statement (or a nested construct) from pc; the pc after it
    int step(int pc, int e) {
        const Ins &i = ins[pc];
        int n = (int)ins.size();
        auto bin = [&](const char *op, int prec) {
            Expr l = rk(i.b, pc, 'b'), r = rk(i.c, pc, 'c');
            Expr x{paren(l, prec) + " " + op + " " + paren(r, prec + 1), prec, l.call || r.call};
            x.ks = cat({&l.ks, &r.ks});
            def(i.a, pc, x);
        };
        // structured: if / else (loops: range() finds them at their head)
        if (is_cond(pc)) {
            int t = pc + 2 + ins[pc + 1].sbx;
            // else: the then-block's last instruction jumps forward over it (that jump lands past t: checked first, the
            // plain if's test below can't hold for it)
            int last = t - 1;
            if (t > pc + 3 && t <= e && ins[last].op == JMP) {
                int et = last + 1 + ins[last].sbx;
                if (et > t && et <= e && et != break_to && jumps_within(pc + 2, last) && !entered(pc + 2, last, false) && jumps_within(t, et) &&
                    !entered(t, et, false, pc + 1)) {
                    std::string c = cond_taken(pc);
                    flush(pc);
                    line("if " + negate(c) + " then", cond_ks);
                    lvl++, range(pc + 2, last), lvl--;
                    line("else");
                    lvl++, range(t, et), lvl--;
                    line("end");
                    return et;
                }
            }
            if (t > pc + 2 && t <= e && jumps_within(pc + 2, t) && !entered(pc + 2, t, false)) {
                std::string c = cond_taken(pc);
                flush(pc);
                line("if " + negate(c) + " then", cond_ks);
                lvl++, range(pc + 2, t), lvl--;
                line("end");
                return t;
            }
            std::string c = cond_taken(pc);
            flush(pc);
            line("if " + c + " then " + jump_text(t) + " end", cond_ks);
            return pc + 2;
        }
        switch (i.op) {
        case MOVE: def(i.a, pc, use(i.b, pc)); break;
        case LOADK: { Expr x{kstr(i.bx), 10, false}; x.ks.push_back(KUse{pc, 'x', i.bx}); x.kconst = i.bx; def(i.a, pc, x); break; }
        case LOADKX: {
            int ax = pc + 1 < n ? (int)(f.code[pc + 1] >> 6) : 0;
            Expr x{pc + 1 < n ? kstr(ax) : "?", 10, false};
            if (pc + 1 < n) x.ks.push_back(KUse{pc + 1, 'a', ax}), x.kconst = ax;
            def(i.a, pc, x);
            return pc + 2;
        }
        case LOADBOOL:
            def(i.a, pc, Expr{i.b ? "true" : "false", 10, false});
            if (i.c) { flush(pc); line(jump_text(pc + 2)); }
            break;
        case LOADNIL:
            if (i.b == 0) { def(i.a, pc, Expr{"nil"}); break; }
            for (int r = i.a; r <= i.a + i.b; r++) { flush_calls(pc); if (r < (int)pend.size()) pend[r].has = false; line(reg(r, pc) + " = nil"); }
            break;
        case GETUPVAL: def(i.a, pc, Expr{i.b < (int)upname.size() ? upname[i.b] : "U" + std::to_string(i.b), 10, false}); break;
        case GETTABUP: {
            std::string up = i.b < (int)upname.size() ? upname[i.b] : "U" + std::to_string(i.b);
            Expr k = rk(i.c, pc);
            int ki = (i.c & 0x100) ? (i.c & 0xFF) : k.kconst;  // (k.kconst: a key past RK's reach, loaded into a register)
            const LuaConst *c = ki >= 0 ? kc(ki) : nullptr;
            if (up == "_ENV" && c && c->kind == LuaConst::Str && is_ident(c->s)) def(i.a, pc, Expr{c->s, 10, false});
            else def(i.a, pc, Expr{index(Expr{up}, k, ki), 10, false});
            break;
        }
        case GETTABLE: {
            Expr t = use(i.b, pc), k = rk(i.c, pc);
            Expr x{index(t, k, (i.c & 0x100) ? (i.c & 0xFF) : k.kconst), 10, t.call || k.call};  // (k.kconst: a key past RK's reach, loaded)
            x.ks = cat({&t.ks, &k.ks});
            def(i.a, pc, x);
            break;
        }
        case SETTABUP: {
            std::string up = i.a < (int)upname.size() ? upname[i.a] : "U" + std::to_string(i.a);
            Expr k = rk(i.b, pc), v = rk(i.c, pc, 'c');
            int ki = (i.b & 0x100) ? (i.b & 0xFF) : k.kconst;
            const LuaConst *c = ki >= 0 ? kc(ki) : nullptr;
            flush_calls(pc);
            if (up == "_ENV" && c && c->kind == LuaConst::Str && is_ident(c->s)) line(c->s + " = " + v.s, v.ks);
            else line(index(Expr{up}, k, ki) + " = " + v.s, v.ks);
            break;
        }
        case SETUPVAL: {
            Expr v = use(i.a, pc);
            flush_calls(pc);
            line((i.b < (int)upname.size() ? upname[i.b] : "U" + std::to_string(i.b)) + " = " + v.s, v.ks);
            break;
        }
        case SETTABLE: {
            int vreg = (i.c & 0x100) ? -1 : i.c;
            Expr k = rk(i.b, pc), v = rk(i.c, pc, 'c');
            if (i.a < (int)pend.size() && pend[i.a].has && pend[i.a].table) {  // (into a table being built: {k = v})
                const LuaConst *c = (i.b & 0x100) ? kc(i.b & 0xFF) : nullptr;
                pend[i.a].items.push_back(c && c->kind == LuaConst::Str && is_ident(c->s) ? c->s + " = " + v.s : "[" + k.s + "] = " + v.s);
                pend[i.a].tks.insert(pend[i.a].tks.end(), v.ks.begin(), v.ks.end());
                break;
            }
            Expr t = use(i.a, pc);
            flush_calls(pc);
            const LuaConst *kcn = (i.b & 0x100) ? kc(i.b & 0xFF) : k.kconst >= 0 ? kc(k.kconst) : nullptr;  // (k.kconst: a key past RK's reach, loaded)
            if (recording && sink && vreg >= 0 && kcn && kcn->kind == LuaConst::Str && kcn->s == "prototype" && proto_calls.count(vreg)) {
                std::string cls = t.s.substr(t.s.rfind('.') == std::string::npos ? 0 : t.s.rfind('.') + 1);  // (a class's methods: "<...>.<Class>.prototype = ...")
                for (auto &[nm, bx] : proto_calls[vreg]) {
                    LuaMethod m;
                    m.cls = cls, m.name = nm, m.path = path, m.path.push_back(bx);
                    sink->methods.push_back(m);
                }
                proto_calls.erase(vreg);
            }
            line(index(t, k, (i.b & 0x100) ? (i.b & 0xFF) : k.kconst) + " = " + v.s, cat({&t.ks, &v.ks}));
            break;
        }
        case NEWTABLE: def(i.a, pc, Expr{"{}"}, true); break;
        case SELF: {
            Expr o = use(i.b, pc), k = rk(i.c, pc);
            const LuaConst *c = (i.c & 0x100) ? kc(i.c & 0xFF) : k.kconst >= 0 ? kc(k.kconst) : nullptr;
            std::string m = c && c->kind == LuaConst::Str && is_ident(c->s) ? paren(o, 10) + ":" + c->s : paren(o, 10) + "[" + k.s + "]";
            if (i.a + 1 >= (int)pend.size()) pend.resize(i.a + 2);
            pend[i.a].has = true, pend[i.a].e = Expr{m, 10, false}, pend[i.a].table = false;  // (its object's calls run first anyway: not flushed)
            pend[i.a].e.ks = o.ks;
            pend[i.a + 1].has = true, pend[i.a + 1].e = Expr{"(self)"}, pend[i.a + 1].table = false;  // (dropped by the call)
            self_regs.insert(i.a);
            break;
        }
        case ADD: bin("+", 6); break;
        case SUB: bin("-", 6); break;
        case MUL: bin("*", 7); break;
        case MOD: bin("%", 7); break;
        case POW: bin("^", 9); break;
        case DIV: bin("/", 7); break;
        case IDIV: bin("//", 7); break;
        case BAND: bin("&", 4); break;
        case BOR: bin("|", 4); break;
        case BXOR: bin("~", 4); break;
        case SHL: bin("<<", 4); break;
        case SHR: bin(">>", 4); break;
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
            std::vector<KUse> ks;
            for (int r = i.b; r <= i.c; r++) { Expr x = use(r, pc); s += (r > i.b ? " .. " : "") + paren(x, 6); cl |= x.call; ks.insert(ks.end(), x.ks.begin(), x.ks.end()); }
            Expr y{s, 5, cl};
            y.ks = ks;
            def(i.a, pc, y);
            break;
        }
        case JMP: {
            int t = pc + 1 + i.sbx;
            flush(pc);
            if (t == pc + 1) break;
            line(jump_text(t));
            break;
        }
        case CALL: case TAILCALL: {
            bool method = self_regs.erase(i.a) > 0;  // (SELF put its object in a + 1: a method call)
            int nargs;
            std::vector<KUse> ks;
            std::vector<Expr> ax;
            std::string s = call_text(i.a, i.b, pc, method, nargs, ks, &ax);
            if (recording && i.c == 2 && ax.size() >= 2 && ax.size() % 2 == 0) {  // (a class's methods: f("Name", function ..., ...))
                std::vector<std::pair<std::string, int>> ms;
                for (size_t q = 0; q + 1 < ax.size(); q += 2) {
                    const LuaConst *c = ax[q].kconst >= 0 ? kc(ax[q].kconst) : nullptr;
                    if (!c || c->kind != LuaConst::Str) { ms.clear(); break; }
                    if (ax[q + 1].closure >= 0) ms.push_back({c->s, ax[q + 1].closure});  // (other pairs: "__class__", the class)
                }
                if (!ms.empty()) proto_calls[i.a] = ms;
            }
            if (i.op == TAILCALL) { flush(pc); line(ret_text("return " + s, pc, e), ks); break; }
            if (i.c == 1) { flush(pc); line(s, ks); }
            else if (i.c == 2) { Expr x{s, 10, true}; x.ks = ks; def(i.a, pc, x); }
            else if (i.c == 0) { flush_calls(pc); open_multi = s, open_reg = i.a, open_ks = ks; }  // (all its results: the next call's last arguments)
            else {
                flush(pc);
                std::string l;
                for (int r = i.a; r < i.a + i.c - 1; r++) l += (r > i.a ? ", " : "") + reg(r, pc);
                line(l + " = " + s, ks);
            }
            break;
        }
        case RETURN: {
            std::vector<std::string> v;
            std::vector<KUse> ks;
            auto val = [&](Expr e) { v.push_back(e.s), ks.insert(ks.end(), e.ks.begin(), e.ks.end()); };
            if (i.b > 1) for (int r = i.a; r < i.a + i.b - 1; r++) val(use(r, pc));
            else if (i.b == 0) {
                for (int r = i.a; r < open_reg; r++) val(use(r, pc));
                if (!open_multi.empty()) v.push_back(open_multi), ks.insert(ks.end(), open_ks.begin(), open_ks.end()), open_multi.clear();
            }
            flush(pc);
            if (pc == n - 1 && v.empty()) break;  // (the implicit one at the end)
            std::string s = "return";
            for (size_t k = 0; k < v.size(); k++) s += (k ? ", " : " ") + v[k];
            line(ret_text(s, pc, e), ks);
            break;
        }
        case FORPREP: {
            int loop = pc + 1 + i.sbx;  // (the FORLOOP)
            Expr a0 = use(i.a, pc), a1 = use(i.a + 1, pc), a2 = use(i.a + 2, pc);
            flush(pc);
            if (loop < e && loop > pc && ins[loop].op == FORLOOP && jumps_within(pc + 1, loop)) {
                line("for " + reg(i.a + 3, pc + 1) + " = " + a0.s + ", " + a1.s + (a2.s == "1" ? "" : ", " + a2.s) + " do", cat({&a0.ks, &a1.ks, &a2.ks}));
                lvl++, range(pc + 1, loop), lvl--;
                line("end");
                return loop + 1;
            }
            line("-- for prep " + a0.s + ", " + a1.s + ", " + a2.s + "; goto L" + std::to_string(loop));
            needed.insert(loop);
            break;
        }
        case FORLOOP: flush(pc); line("-- for loop: goto L" + std::to_string(pc + 1 + i.sbx)); needed.insert(pc + 1 + i.sbx); break;
        case TFORCALL: {
            // JMP to here first (from before the body), then TFORLOOP back: written as generic for when it nests
            flush(pc);
            std::string vars;
            for (int r = i.a + 3; r <= i.a + 2 + i.c; r++) vars += (r > i.a + 3 ? ", " : "") + reg(r, pc);
            line("-- for " + vars + " in " + reg(i.a, pc) + ", " + reg(i.a + 1, pc) + ", " + reg(i.a + 2, pc));
            break;
        }
        case TFORLOOP: flush(pc); line("if " + reg(i.a + 1, pc) + " ~= nil then " + reg(i.a, pc) + " = " + reg(i.a + 1, pc) + "; goto L" + std::to_string(pc + 1 + i.sbx) + " end"); needed.insert(pc + 1 + i.sbx); break;
        case SETLIST: {
            if (i.a < (int)pend.size() && pend[i.a].has && pend[i.a].table) {
                int cnt = i.b;
                if (cnt == 0) {
                    for (int r = i.a + 1; r < open_reg; r++) pend[i.a].items.push_back(use(r, pc).s);
                    if (!open_multi.empty()) pend[i.a].items.push_back(open_multi), open_multi.clear();
                } else
                    for (int r = i.a + 1; r <= i.a + cnt; r++) pend[i.a].items.push_back(use(r, pc).s);
                break;
            }
            {  // (a table already written out: its items stored one by one)
                std::vector<std::string> items;
                if (i.b == 0) {
                    for (int r = i.a + 1; r < open_reg; r++) items.push_back(use(r, pc).s);
                    if (!open_multi.empty()) items.push_back(open_multi), open_multi.clear();
                } else
                    for (int r = i.a + 1; r <= i.a + i.b; r++) items.push_back(use(r, pc).s);
                flush(pc);
                int base = (i.c ? i.c - 1 : 0) * 50;  // (C: which block of 50; 0: EXTRAARG holds it - not seen here)
                for (size_t k = 0; k < items.size(); k++) line(reg(i.a, pc) + "[" + std::to_string(base + (int)k + 1) + "] = " + items[k]);
            }
            break;
        }
        case CLOSURE: {
            if (i.bx >= (int)f.protos.size()) break;
            const LuaProto &p = f.protos[i.bx];
            std::vector<std::string> ups;
            for (size_t u = 0; u < p.upvals.size(); u++) {
                std::string nm = u < p.upnames.size() && !p.upnames[u].empty() ? p.upnames[u] : "";
                if (nm.empty()) nm = p.upvals[u].first ? reg(p.upvals[u].second, pc) : (p.upvals[u].second < upname.size() ? upname[p.upvals[u].second] : "U?");
                ups.push_back(nm);
            }
            Fn inner(p, ups, depth + lvl + 1);
            inner.sink = sink, inner.path = path, inner.path.push_back(i.bx);
            inner.editable = editable, inner.notes = notes;
            std::string params;
            for (int a = 0; a < p.params; a++) params += (a ? ", " : "") + inner.reg(a, 0);
            if (p.vararg) params += std::string(p.params ? ", " : "") + "...";
            std::string body = inner.run();
            Expr fx{"function(" + params + ")\n" + body + ind(lvl) + "end", 9, false};  // (called at once: (function() ... end)())
            fx.closure = i.bx;
            def(i.a, pc, fx);
            break;
        }
        case VARARG:
            if (i.b == 0) { flush_calls(pc); open_multi = "...", open_reg = i.a; }
            else for (int r = i.a; r < i.a + i.b - 1; r++) def(r, pc, Expr{"..."});
            break;
        default: flush(pc); line("-- " + std::string(i.op < NOPS ? kOpName[i.op] : "?")); break;
        }
        return pc + 1;
    }
    std::set<int> self_regs;  // (registers a SELF loaded, their CALL still to come)

    // a jump to t: break out of the loop, else goto its label (a jump to the back-jump: to the head it goes to)
    std::string jump_text(int t) {
        if (t == break_to) return "break";
        if (t == loop_jmp) t = loop_head;
        needed.insert(t);
        return "goto L" + std::to_string(t);
    }
    // a return: closed in do ... end when it isn't its block's last statement (editable: Lua requires that)
    std::string ret_text(const std::string &s, int pc, int e) const {
        if (!editable) return s;
        int n = (int)ins.size();
        bool last = pc + 1 >= e || (pc + 2 == n && ins[n - 1].op == RETURN && ins[n - 1].b == 1 && !labels.count(n - 1));
        return last ? s : "do " + s + " end";
    }

    std::string run() {  // (twice: the first pass finds which labels the gotos need)
        analyse();
        for (int pass = 0; pass < 2; pass++) {
            out.clear(), lvl = 0, open_multi.clear(), open_reg = -1, self_regs.clear(), open_ks.clear();
            recording = pass == 1 && sink, stmts.clear(), proto_calls.clear();
            if (notes && depth == 0) notes->clear();
            seen_regs.clear();
            labels = needed, needed.clear();
            pend.assign(std::max<int>(f.max_stack, 1) + 2, Pend{});
            range(0, (int)ins.size());
        }
        if (sink) sink->stmts[path] = stmts;
        if (editable && !seen_regs.empty()) {  // (the registers as locals, declared before any label a goto could cross)
            std::vector<std::string> v(seen_regs.begin(), seen_regs.end());
            std::sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
            std::string d = ind(0) + "local";
            for (size_t k = 0; k < v.size(); k++) d += (k ? ", " : " ") + v[k];
            out = d + "\n" + out;
        }
        return out;
    }
};

}  // namespace

std::string lua_const_text(const LuaConst &c) {
    char b[64];
    switch (c.kind) {
    case LuaConst::Nil: return "nil";
    case LuaConst::Bool: return c.b ? "true" : "false";
    case LuaConst::Int: std::snprintf(b, sizeof b, "%lld", (long long)c.i); return b;
    case LuaConst::Num: std::snprintf(b, sizeof b, "%.9g", c.n); return std::strchr(b, '.') || std::strchr(b, 'e') || std::strchr(b, 'n') ? b : std::string(b) + ".0";
    case LuaConst::Str: return quote(c.s);
    }
    return "?";
}

bool lua_read(const Bytes &file, LuaProto &main, std::string &err) {
    static const uint8_t sig[] = {0x1b, 'L', 'u', 'a', 0x53, 0, 0x19, 0x93, '\r', '\n', 0x1a, '\n', 4, 8, 4, 8, 8};
    if (file.size() < 34 || std::memcmp(file.data(), sig, sizeof sig)) { err = "not Lua 5.3 bytecode"; return false; }
    Reader r{file, 33};  // (the header, its 0x5678 and 370.5 checks)
    r.get<uint8_t>();    // (the main function's upvalue count)
    if (!r.function(main, "", 0)) { err = "the bytecode is cut short or malformed"; return false; }
    return true;
}

namespace {
struct Writer {
    Bytes b;
    template <class T> void put(T v) { const uint8_t *p = (const uint8_t *)&v; b.insert(b.end(), p, p + sizeof v); }
    void str(const std::string &s, bool null_if_empty) {
        if (s.empty() && null_if_empty) { put<uint8_t>(0); return; }
        size_t n = s.size() + 1;
        if (n < 0xFF) put<uint8_t>((uint8_t)n);
        else put<uint8_t>(0xFF), put<uint64_t>(n);
        b.insert(b.end(), s.begin(), s.end());
    }
    void function(const LuaProto &f, const std::string &parent_source) {
        str(f.source == parent_source && !parent_source.empty() ? "" : f.source, true);  // (inner functions: the parent's source)
        put<int32_t>(f.line), put<int32_t>(f.last_line);
        put<uint8_t>(f.params), put<uint8_t>(f.vararg), put<uint8_t>(f.max_stack);
        put<int32_t>((int32_t)f.code.size());
        for (uint32_t c : f.code) put<uint32_t>(c);
        put<int32_t>((int32_t)f.k.size());
        for (const LuaConst &c : f.k) {
            switch (c.kind) {
            case LuaConst::Nil: put<uint8_t>(0); break;
            case LuaConst::Bool: put<uint8_t>(1), put<uint8_t>(c.b ? 1 : 0); break;
            case LuaConst::Num: put<uint8_t>(3), put<double>(c.n); break;
            case LuaConst::Int: put<uint8_t>(0x13), put<int64_t>(c.i); break;
            case LuaConst::Str: put<uint8_t>(c.s.size() <= 40 ? 4 : 0x14), str(c.s, false); break;  // (short strings: up to 40 bytes)
            }
        }
        put<int32_t>((int32_t)f.upvals.size());
        for (auto &u : f.upvals) put<uint8_t>(u.first), put<uint8_t>(u.second);
        put<int32_t>((int32_t)f.protos.size());
        for (const LuaProto &p : f.protos) function(p, f.source);
        put<int32_t>((int32_t)f.lines.size());
        for (int l : f.lines) put<int32_t>(l);
        put<int32_t>((int32_t)f.locals.size());
        for (auto &l : f.locals) str(l.name, false), put<int32_t>(l.from), put<int32_t>(l.to);
        put<int32_t>((int32_t)f.upnames.size());
        for (auto &u : f.upnames) str(u, false);
    }
};
}  // namespace

Bytes lua_write(const LuaProto &main) {
    Writer w;
    static const uint8_t head[] = {0x1b, 'L', 'u', 'a', 0x53, 0, 0x19, 0x93, '\r', '\n', 0x1a, '\n', 4, 8, 4, 8, 8};
    w.b.assign(head, head + sizeof head);
    w.put<int64_t>(0x5678), w.put<double>(370.5);
    w.put<uint8_t>((uint8_t)main.upvals.size());
    w.function(main, "");
    return w.b;
}

std::string lua_decompile(const LuaProto &main) {
    std::vector<std::string> ups = main.upnames.empty() ? std::vector<std::string>{"_ENV"} : main.upnames;
    Fn f(main, ups, 0);
    return f.run();
}

LuaListing lua_listing(const LuaProto &main) {
    Sink sink;
    std::vector<std::string> ups = main.upnames.empty() ? std::vector<std::string>{"_ENV"} : main.upnames;
    Fn f(main, ups, 0);
    f.sink = &sink;
    f.run();
    LuaListing l;
    l.methods = std::move(sink.methods), l.stmts = std::move(sink.stmts);
    return l;
}

std::string lua_editable(const LuaProto &main, const std::vector<int> &path, std::string *notes) {
    // the upvalue names down the path, as the decompiler gives them (the register at each CLOSURE, else the enclosing one's)
    std::vector<std::string> ups = main.upnames.empty() ? std::vector<std::string>{"_ENV"} : main.upnames;
    std::set<std::string> reachable;  // (a method of the main function's: the chunk locals rN it reads, which the wrapper
                                      // declares and the editor gives it - r21's PlannerCommandUtility and the like)
    const LuaProto *p = &main;
    for (int idx : path) {
        if (idx < 0 || idx >= (int)p->protos.size()) return "-- !! no such function\n";
        const LuaProto &c = p->protos[(size_t)idx];
        int cpc = 0;
        for (size_t pc = 0; pc < p->code.size(); pc++) { Ins d = decode(p->code[pc]); if (d.op == CLOSURE && d.bx == idx) { cpc = (int)pc; break; } }
        Fn parent(*p, ups, 0);
        std::vector<std::string> nu;
        for (size_t u = 0; u < c.upvals.size(); u++) {
            std::string nm = u < c.upnames.size() ? c.upnames[u] : "";
            if (nm.empty()) nm = c.upvals[u].first ? parent.reg(c.upvals[u].second, cpc) : (c.upvals[u].second < ups.size() ? ups[c.upvals[u].second] : "U?");
            if (path.size() == 1 && c.upvals[u].first && nm == "r" + std::to_string(c.upvals[u].second) && c.upvals[u].second >= 10 && c.upvals[u].second <= 29)
                reachable.insert(nm);
            nu.push_back(nm);
        }
        ups = nu, p = &c;
    }
    // the wrapper's upvalues: r20 the command package (the one read for _FnvHash / the <...>Command tables), _ENV the
    // globals; any other is a chunk local the editor can't give it
    int up_pkg = -1;
    std::map<std::string, std::string> foreign;  // (upvalue -> what it's read for)
    for (uint32_t ci : p->code) {
        Ins d = decode(ci);
        if (d.op != GETTABUP || !(d.c & 0x100) || (d.c & 0xFF) >= (int)p->k.size() || p->k[(size_t)(d.c & 0xFF)].kind != LuaConst::Str) continue;
        const std::string &key = p->k[(size_t)(d.c & 0xFF)].s;
        bool cmd = key == "_FnvHash" || (key.size() > 7 && key.compare(key.size() - 7, 7, "Command") == 0) || key == "MotionType";
        if (cmd && up_pkg < 0) up_pkg = d.b;
        if (d.b < (int)ups.size() && ups[(size_t)d.b] != "_ENV" && !foreign.count(ups[(size_t)d.b])) foreign[ups[(size_t)d.b]] = key;
    }
    if (up_pkg >= 0 && up_pkg < (int)ups.size()) foreign.erase(ups[(size_t)up_pkg]), ups[(size_t)up_pkg] = "r20";
    std::vector<std::string> nl;
    Fn fn(*p, ups, 0);
    fn.editable = true, fn.notes = &nl;
    std::string body = fn.run(), head;
    if (p->params > 1) {
        head += "local";
        for (int a = 1; a < p->params; a++) head += (a > 1 ? ", a" : " a") + std::to_string(a);
        head += "  -- !! the editor's wrapper passes only a0: these stay nil\n";
        nl.push_back("the method takes " + std::to_string(p->params) + " parameters; the wrapper passes only a0");
    }
    for (auto &[nm, key] : foreign) {
        if (reachable.count(nm) && nm != "r20") continue;
        head += "-- !! " + nm + " (read for " + key + ") is a local of the script's chunk the editor can't reach: only r20 and globals\n";
        nl.push_back("upvalue " + nm + " (" + key + ") isn't reachable from the wrapper");
    }
    if (notes) {
        std::set<std::string> seen;
        notes->clear();
        for (const std::string &s : nl) if (seen.insert(s).second) *notes += s + "\n";
    }
    return head + body;
}

const LuaProto *lua_proto(const LuaProto &main, const std::vector<int> &path) {
    const LuaProto *p = &main;
    for (int i : path) {
        if (i < 0 || i >= (int)p->protos.size()) return nullptr;
        p = &p->protos[i];
    }
    return p;
}

static bool same_const(const LuaConst &a, const LuaConst &b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case LuaConst::Nil: return true;
    case LuaConst::Bool: return a.b == b.b;
    case LuaConst::Int: return a.i == b.i;
    case LuaConst::Num: return a.n == b.n;
    case LuaConst::Str: return a.s == b.s;
    }
    return false;
}

bool lua_set_const(LuaProto &main, const LuaKRef &r, const LuaConst &v, bool &shared, std::string &err) {
    shared = false;
    LuaProto *p = const_cast<LuaProto *>(lua_proto(main, r.path));
    if (!p || r.pc < 0 || r.pc >= (int)p->code.size() || r.k < 0 || r.k >= (int)p->k.size()) { err = "no such constant"; return false; }
    uint32_t &ins = p->code[(size_t)r.pc];
    // its uses in the function (LOADK / LOADKX, and the RK operands of the instructions that take them)
    int uses = 0;
    for (uint32_t c : p->code) {
        Ins d = decode(c);
        switch (d.op) {
        case LOADK: uses += d.bx == r.k; break;
        case EXTRAARG: uses += (int)(c >> 6) == r.k; break;
        case GETTABUP: case GETTABLE: case SELF: uses += d.c == (0x100 | r.k); break;
        case SETTABUP: case SETTABLE: case EQ: case LT: case LE: uses += (d.b == (0x100 | r.k)) + (d.c == (0x100 | r.k)); break;
        default:
            if (d.op >= ADD && d.op <= SHR) uses += (d.b == (0x100 | r.k)) + (d.c == (0x100 | r.k));
        }
    }
    if (uses <= 1) { p->k[(size_t)r.k] = v; return true; }
    // shared: this use gets a constant of its own (an equal one if the function has it)
    int nk = -1;
    for (size_t i = 0; i < p->k.size() && nk < 0; i++) if (same_const(p->k[i], v)) nk = (int)i;
    if (nk < 0) nk = (int)p->k.size();
    bool rk = r.field == 'b' || r.field == 'c';
    if (rk && nk > 255) { p->k[(size_t)r.k] = v, shared = true; return true; }  // (RK reaches constants 0-255 only)
    if (nk == (int)p->k.size()) p->k.push_back(v);
    switch (r.field) {
    case 'x': ins = (ins & 0x3FFFu) | ((uint32_t)nk << 14); break;
    case 'a': ins = (ins & 0x3Fu) | ((uint32_t)nk << 6); break;
    case 'b': ins = (ins & ~(0x1FFu << 23)) | ((uint32_t)(0x100 | nk) << 23); break;
    case 'c': ins = (ins & ~(0x1FFu << 14)) | ((uint32_t)(0x100 | nk) << 14); break;
    default: err = "unknown operand"; return false;
    }
    return true;
}

std::string lua_disassemble(const LuaProto &f) {
    std::string o;
    char b[256];
    for (size_t pc = 0; pc < f.code.size(); pc++) {
        Ins i = decode(f.code[pc]);
        std::snprintf(b, sizeof b, "%4zu  %-9s %3d %4d %4d   bx %d sbx %d\n", pc, i.op < NOPS ? kOpName[i.op] : "?", i.a, i.b, i.c, i.bx, i.sbx);
        o += b;
    }
    return o;
}

}  // namespace ls
