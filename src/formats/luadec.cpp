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
struct Expr {
    std::string s;
    int prec = 10;
    bool call = false;   // (has side effects: kept in order with the statements)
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

    Fn(const LuaProto &p, std::vector<std::string> ups, int d) : f(p), upname(std::move(ups)), depth(d) {
        for (uint32_t c : f.code) ins.push_back(decode(c));
    }

    std::string reg(int r, int pc) const {  // (a register's name: the debug info's local, else rN / the parameters aN)
        int n = 0;
        for (const auto &l : f.locals) {
            if (l.from <= pc && pc < l.to) {
                if (n == r) return l.name;
                n++;
            }
        }
        return r < f.params ? "a" + std::to_string(r) : "r" + std::to_string(r);
    }
    std::string kstr(int i) const { return i < (int)f.k.size() ? lua_const_text(f.k[i]) : "K" + std::to_string(i); }
    const LuaConst *kc(int i) const { return i < (int)f.k.size() ? &f.k[i] : nullptr; }

    // per register: the expression waiting to be used (folded into its one reader), or none (then the register's name)
    struct Pend { bool has = false; Expr e; int uses = 0; std::vector<std::string> items; bool table = false, sticky = false; };
    std::vector<Pend> pend;
    std::vector<int> uses_at;  // (instruction defining a register -> how many times it is read before redefined, same block)
    std::string open_multi;    // (the last call / vararg left open: CALL B=0 / RETURN B=0 take everything from it)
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
        case LOADK: case LOADKX: case LOADBOOL: case GETUPVAL: case NEWTABLE: case CLOSURE: wr.push_back(i.a); break;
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
    void analyse() {
        int n = (int)ins.size();
        std::vector<char> leader(n + 1, 0);
        leader[0] = 1;
        for (int pc = 0; pc < n; pc++) {
            const Ins &i = ins[pc];
            int t = -1;
            if (i.op == JMP || i.op == FORLOOP || i.op == FORPREP || i.op == TFORLOOP) t = pc + 1 + i.sbx;
            if (i.op == LOADBOOL && i.c) t = pc + 2;
            if (t >= 0 && t <= n) leader[t] = 1, targets.insert(t);
            if (t >= 0 || i.op == EQ || i.op == LT || i.op == LE || i.op == TEST || i.op == TESTSET || i.op == RETURN || i.op == TAILCALL)
                if (pc + 1 <= n) leader[pc + 1] = 1;
        }
        block_start.assign(n, 0);
        for (int pc = 0, s = 0; pc < n; pc++) {
            if (leader[pc]) s = pc;
            block_start[pc] = s;
        }
        // uses of each definition: reads before the register is written again, inside the block; read in a later block: "many"
        uses_at.assign(n, 0);
        for (int pc = 0; pc < n; pc++) {
            std::vector<int> rd, wr;
            regs_of(pc, rd, wr);
            if (wr.size() != 1) { uses_at[pc] = 99; continue; }
            int r = wr[0], cnt = 0;
            bool live = false, ctor = ins[pc].op == NEWTABLE;  // (a table's own field stores don't use it up)
            for (int q = pc + 1; q < n; q++) {
                std::vector<int> r2, w2;
                regs_of(q, r2, w2, !ctor);
                int c = (int)std::count(r2.begin(), r2.end(), r);
                if (block_start[q] != block_start[pc]) { if (c) live = true; break; }
                cnt += c;
                if (std::find(w2.begin(), w2.end(), r) != w2.end()) break;
            }
            uses_at[pc] = live ? 99 : cnt;
        }
    }

    // ---- the statements of [s, e) with nesting
    std::string ind(int extra = 0) const { return std::string((size_t)(depth + extra) * 4, ' '); }
    int lvl = 0;  // (nesting inside this function)
    void line(const std::string &s) { out += ind(lvl) + s + "\n"; }

    Expr use(int r, int pc) {  // (a register read: its waiting expression, used up, or its name)
        if (r < (int)pend.size() && pend[r].has) {
            Pend &p = pend[r];
            if (p.table) {
                std::string t = "{";
                for (size_t k = 0; k < p.items.size(); k++) t += (k ? ", " : "") + p.items[k];
                p.e.s = t + "}";
            }
            Expr e = p.e;
            if (!p.sticky) p.has = false;  // (a constant read several times in its block: copied into each)
            return e;
        }
        return Expr{reg(r, pc), 10, false};
    }
    Expr rk(int x, int pc) { return (x & 0x100) ? Expr{kstr(x & 0xFF), 10, false} : use(x, pc); }
    void flush(int pc, int except = -1) {  // (waiting expressions written out, in register order: before a statement)
        for (int r = 0; r < (int)pend.size(); r++)
            if (pend[r].has && pend[r].sticky) pend[r].has = false;  // (constants: all their reads were in this block)
            else if (pend[r].has && r != except) {
                Expr e = use(r, pc);
                line(reg(r, pc) + " = " + e.s);
            }
    }
    void flush_calls(int pc) {  // (only those with side effects: a statement must not run before them)
        for (int r = 0; r < (int)pend.size(); r++)
            if (pend[r].has && pend[r].e.call) {
                Expr e = use(r, pc);
                line(reg(r, pc) + " = " + e.s);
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
            pend[r].has = true, pend[r].e = e, pend[r].table = table, pend[r].items.clear();
            if (table) pend[r].e.prec = 10;
            return;
        }
        if (uses_at[pc] == 0 && !e.call && !table && dead_const(pc, r)) return;  // (a constant never read: loaded for nothing)
        flush_calls(pc);
        if (table) line(reg(r, pc) + " = {}");
        else line(reg(r, pc) + " = " + e.s);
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
        line(reg(r, pc) + " = " + e.s);
    }
    std::string index(const Expr &t, const Expr &k, int kidx) {  // t.k / t[k]
        const LuaConst *c = kidx >= 0 ? kc(kidx) : nullptr;
        if (c && c->kind == LuaConst::Str && is_ident(c->s)) return paren(t, 10) + "." + c->s;
        return paren(t, 10) + "[" + k.s + "]";
    }
    std::string call_text(int a, int b, int pc, bool method, int &nargs) {
        std::vector<std::string> args;
        Expr fn = use(a, pc);
        int first = a + 1;
        std::string self_obj;
        if (method && a + 1 < (int)pend.size()) first = a + 2, pend[a + 1].has = false;  // (SELF put the object in a + 1: implied by ':')
        if (b > 0) for (int r = first; r < a + b; r++) args.push_back(use(r, pc).s);
        else {  // (up to the open call's results, then them)
            int top = open_reg >= first ? open_reg : first;
            for (int r = first; r < top; r++) args.push_back(use(r, pc).s);
            if (!open_multi.empty()) args.push_back(open_multi), open_multi.clear();
        }
        nargs = (int)args.size();
        std::string s = fn.s + "(";
        for (size_t k = 0; k < args.size(); k++) s += (k ? ", " : "") + args[k];
        return s + ")";
    }

    // a condition jump at pc (EQ/LT/LE/TEST/TESTSET, then the JMP at pc + 1): the text of "the jump is taken"
    std::string cond_taken(int pc) {
        const Ins &i = ins[pc];
        if (i.op == TEST) { Expr e = use(i.a, pc); return i.c ? e.s : "not " + paren(e, 8); }
        if (i.op == TESTSET) { Expr e = use(i.b, pc); return i.c ? e.s : "not " + paren(e, 8); }
        Expr l = rk(i.b, pc), r = rk(i.c, pc);
        const char *op = i.op == EQ ? (i.a ? "==" : "~=") : i.op == LT ? (i.a ? "<" : ">=") : (i.a ? "<=" : ">");
        return paren(l, 5) + " " + op + " " + paren(r, 5);
    }
    static std::string negate(const std::string &c) { return "not (" + c + ")"; }
    bool is_cond(int pc) const {
        if (pc + 1 >= (int)ins.size() || ins[pc + 1].op != JMP) return false;
        int o = ins[pc].op;
        return o == EQ || o == LT || o == LE || o == TEST || o == TESTSET;
    }
    bool jumps_within(int s, int e) const {  // (every jump in [s, e) lands in [s, e])
        for (int pc = s; pc < e; pc++) {
            const Ins &i = ins[pc];
            if (i.op == JMP || i.op == FORLOOP || i.op == FORPREP || i.op == TFORLOOP) {
                int t = pc + 1 + i.sbx;
                if (t < s || t > e) return false;
            }
        }
        return true;
    }

    void range(int s, int e) {
        for (int pc = s; pc < e;) {
            if (labels.count(pc)) { flush(pc); line("::L" + std::to_string(pc) + "::"); }
            pc = step(pc, e);
        }
        flush(e);
    }

    // one statement (or a nested construct) from pc; the pc after it
    int step(int pc, int e) {
        const Ins &i = ins[pc];
        int n = (int)ins.size();
        auto bin = [&](const char *op, int prec) {
            Expr l = rk(i.b, pc), r = rk(i.c, pc);
            def(i.a, pc, Expr{paren(l, prec) + " " + op + " " + paren(r, prec + 1), prec, l.call || r.call});
        };
        // structured: if / else, while
        if (is_cond(pc)) {
            int t = pc + 2 + ins[pc + 1].sbx;
            // while: L: cond -> exit E; body; JMP L (the last of the body) - E just after it
            if (t > pc + 2 && t <= e && ins[t - 1].op == JMP && t - 1 + 1 + ins[t - 1].sbx == block_start[pc] && targets.count(block_start[pc]) &&
                jumps_within(pc + 2, t - 1) && block_start[pc] >= 0) {
                // (only when the loop's head is this condition's block start and nothing else jumps there)
                std::string c = cond_taken(pc);
                flush(pc);
                line("while " + negate(c) + " do");
                lvl++;
                range(pc + 2, t - 1);
                lvl--;
                line("end");
                return t;
            }
            if (t > pc + 2 && t <= e && jumps_within(pc + 2, t)) {
                std::string c = cond_taken(pc);
                flush(pc);
                // else: the block's last instruction jumps forward over it
                int last = t - 1;
                if (ins[last].op == JMP && last > pc + 1) {
                    int et = last + 1 + ins[last].sbx;
                    if (et > t && et <= e && jumps_within(pc + 2, last) && jumps_within(t, et)) {
                        line("if " + negate(c) + " then");
                        lvl++, range(pc + 2, last), lvl--;
                        line("else");
                        lvl++, range(t, et), lvl--;
                        line("end");
                        return et;
                    }
                }
                line("if " + negate(c) + " then");
                lvl++, range(pc + 2, t), lvl--;
                line("end");
                return t;
            }
            std::string c = cond_taken(pc);
            flush(pc);
            line("if " + c + " then goto L" + std::to_string(t) + " end");
            needed.insert(t);
            return pc + 2;
        }
        switch (i.op) {
        case MOVE: def(i.a, pc, use(i.b, pc)); break;
        case LOADK: def(i.a, pc, Expr{kstr(i.bx), 10, false}); break;
        case LOADKX: def(i.a, pc, Expr{pc + 1 < n ? kstr((int)(f.code[pc + 1] >> 6)) : "?", 10, false}); return pc + 2;
        case LOADBOOL:
            def(i.a, pc, Expr{i.b ? "true" : "false", 10, false});
            if (i.c) { flush(pc); line("goto L" + std::to_string(pc + 2)); }
            break;
        case LOADNIL:
            if (i.b == 0) { def(i.a, pc, Expr{"nil"}); break; }
            for (int r = i.a; r <= i.a + i.b; r++) { flush_calls(pc); if (r < (int)pend.size()) pend[r].has = false; line(reg(r, pc) + " = nil"); }
            break;
        case GETUPVAL: def(i.a, pc, Expr{i.b < (int)upname.size() ? upname[i.b] : "U" + std::to_string(i.b), 10, false}); break;
        case GETTABUP: {
            std::string up = i.b < (int)upname.size() ? upname[i.b] : "U" + std::to_string(i.b);
            Expr k = rk(i.c, pc);
            const LuaConst *c = (i.c & 0x100) ? kc(i.c & 0xFF) : nullptr;
            if (up == "_ENV" && c && c->kind == LuaConst::Str && is_ident(c->s)) def(i.a, pc, Expr{c->s, 10, false});
            else def(i.a, pc, Expr{index(Expr{up}, k, (i.c & 0x100) ? (i.c & 0xFF) : -1), 10, false});
            break;
        }
        case GETTABLE: {
            Expr t = use(i.b, pc), k = rk(i.c, pc);
            def(i.a, pc, Expr{index(t, k, (i.c & 0x100) ? (i.c & 0xFF) : -1), 10, t.call || k.call});
            break;
        }
        case SETTABUP: {
            std::string up = i.a < (int)upname.size() ? upname[i.a] : "U" + std::to_string(i.a);
            Expr k = rk(i.b, pc), v = rk(i.c, pc);
            const LuaConst *c = (i.b & 0x100) ? kc(i.b & 0xFF) : nullptr;
            flush_calls(pc);
            if (up == "_ENV" && c && c->kind == LuaConst::Str && is_ident(c->s)) line(c->s + " = " + v.s);
            else line(index(Expr{up}, k, (i.b & 0x100) ? (i.b & 0xFF) : -1) + " = " + v.s);
            break;
        }
        case SETUPVAL: {
            Expr v = use(i.a, pc);
            flush_calls(pc);
            line((i.b < (int)upname.size() ? upname[i.b] : "U" + std::to_string(i.b)) + " = " + v.s);
            break;
        }
        case SETTABLE: {
            Expr k = rk(i.b, pc), v = rk(i.c, pc);
            if (i.a < (int)pend.size() && pend[i.a].has && pend[i.a].table) {  // (into a table being built: {k = v})
                const LuaConst *c = (i.b & 0x100) ? kc(i.b & 0xFF) : nullptr;
                pend[i.a].items.push_back(c && c->kind == LuaConst::Str && is_ident(c->s) ? c->s + " = " + v.s : "[" + k.s + "] = " + v.s);
                break;
            }
            Expr t = use(i.a, pc);
            flush_calls(pc);
            line(index(t, k, (i.b & 0x100) ? (i.b & 0xFF) : -1) + " = " + v.s);
            break;
        }
        case NEWTABLE: def(i.a, pc, Expr{"{}"}, true); break;
        case SELF: {
            Expr o = use(i.b, pc), k = rk(i.c, pc);
            const LuaConst *c = (i.c & 0x100) ? kc(i.c & 0xFF) : nullptr;
            std::string m = c && c->kind == LuaConst::Str && is_ident(c->s) ? paren(o, 10) + ":" + c->s : paren(o, 10) + "[" + k.s + "]";
            if (i.a + 1 >= (int)pend.size()) pend.resize(i.a + 2);
            pend[i.a].has = true, pend[i.a].e = Expr{m, 10, false}, pend[i.a].table = false;  // (its object's calls run first anyway: not flushed)
            pend[i.a + 1].has = true, pend[i.a + 1].e = Expr{"(self)"}, pend[i.a + 1].table = false;  // (dropped by the call)
            self_at = i.a;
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
        case UNM: { Expr x = use(i.b, pc); def(i.a, pc, Expr{"-" + paren(x, 8), 8, x.call}); break; }
        case BNOT: { Expr x = use(i.b, pc); def(i.a, pc, Expr{"~" + paren(x, 8), 8, x.call}); break; }
        case NOT: { Expr x = use(i.b, pc); def(i.a, pc, Expr{"not " + paren(x, 8), 8, x.call}); break; }
        case LEN: { Expr x = use(i.b, pc); def(i.a, pc, Expr{"#" + paren(x, 8), 8, x.call}); break; }
        case CONCAT: {
            std::string s;
            bool cl = false;
            for (int r = i.b; r <= i.c; r++) { Expr x = use(r, pc); s += (r > i.b ? " .. " : "") + paren(x, 6); cl |= x.call; }
            def(i.a, pc, Expr{s, 5, cl});
            break;
        }
        case JMP: {
            int t = pc + 1 + i.sbx;
            flush(pc);
            if (t == pc + 1) break;
            line("goto L" + std::to_string(t));
            needed.insert(t);
            break;
        }
        case CALL: case TAILCALL: {
            bool method = self_at == i.a;
            self_at = -1;
            int nargs;
            std::string s = call_text(i.a, i.b, pc, method, nargs);
            if (i.op == TAILCALL) { flush(pc); line("return " + s); break; }
            if (i.c == 1) { flush(pc); line(s); }
            else if (i.c == 2) def(i.a, pc, Expr{s, 10, true});
            else if (i.c == 0) { flush_calls(pc); open_multi = s, open_reg = i.a; }  // (all its results: the next call's last arguments)
            else {
                flush(pc);
                std::string l;
                for (int r = i.a; r < i.a + i.c - 1; r++) l += (r > i.a ? ", " : "") + reg(r, pc);
                line(l + " = " + s);
            }
            break;
        }
        case RETURN: {
            std::vector<std::string> v;
            if (i.b > 1) for (int r = i.a; r < i.a + i.b - 1; r++) v.push_back(use(r, pc).s);
            else if (i.b == 0) {
                for (int r = i.a; r < open_reg; r++) v.push_back(use(r, pc).s);
                if (!open_multi.empty()) v.push_back(open_multi), open_multi.clear();
            }
            flush(pc);
            if (pc == n - 1 && v.empty()) break;  // (the implicit one at the end)
            std::string s = "return";
            for (size_t k = 0; k < v.size(); k++) s += (k ? ", " : " ") + v[k];
            line(s);
            break;
        }
        case FORPREP: {
            int loop = pc + 1 + i.sbx;  // (the FORLOOP)
            Expr a0 = use(i.a, pc), a1 = use(i.a + 1, pc), a2 = use(i.a + 2, pc);
            flush(pc);
            if (loop < e && loop > pc && ins[loop].op == FORLOOP && jumps_within(pc + 1, loop)) {
                line("for " + reg(i.a + 3, pc + 1) + " = " + a0.s + ", " + a1.s + (a2.s == "1" ? "" : ", " + a2.s) + " do");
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
            flush(pc);
            line("-- setlist " + reg(i.a, pc));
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
            std::string params;
            for (int a = 0; a < p.params; a++) params += (a ? ", " : "") + inner.reg(a, 0);
            if (p.vararg) params += std::string(p.params ? ", " : "") + "...";
            std::string body = inner.run();
            def(i.a, pc, Expr{"function(" + params + ")\n" + body + ind(lvl) + "end", 10, false});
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
    int self_at = -1;

    std::string run() {  // (twice: the first pass finds which labels the gotos need)
        analyse();
        for (int pass = 0; pass < 2; pass++) {
            out.clear(), lvl = 0, open_multi.clear(), open_reg = -1, self_at = -1;
            labels = needed, needed.clear();
            pend.assign(std::max<int>(f.max_stack, 1) + 2, Pend{});
            range(0, (int)ins.size());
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

std::string lua_decompile(const LuaProto &main) {
    std::vector<std::string> ups = main.upnames.empty() ? std::vector<std::string>{"_ENV"} : main.upnames;
    Fn f(main, ups, 0);
    return f.run();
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
