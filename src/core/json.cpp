#include "json.h"

#include <cstdio>
#include <cstdlib>

namespace ls {

const Json &Json::null_value() {
    static const Json n;
    return n;
}

const Json &Json::operator[](const std::string &key) const {
    if (type == Obj)
        for (const auto &[k, v] : obj)
            if (k == key) return v;
    return null_value();
}

const Json &Json::operator[](size_t i) const { return type == Arr && i < arr.size() ? arr[i] : null_value(); }

namespace {

struct Parser {
    const std::string &s;
    size_t i = 0;
    std::string err;
    int depth = 0;

    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++; }
    bool fail(const char *what) {
        if (err.empty()) err = std::string(what) + " at byte " + std::to_string(i);
        return false;
    }
    static void utf8(std::string &o, unsigned c) {
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) o += (char)(0xc0 | c >> 6), o += (char)(0x80 | (c & 63));
        else if (c < 0x10000) o += (char)(0xe0 | c >> 12), o += (char)(0x80 | ((c >> 6) & 63)), o += (char)(0x80 | (c & 63));
        else o += (char)(0xf0 | c >> 18), o += (char)(0x80 | ((c >> 12) & 63)), o += (char)(0x80 | ((c >> 6) & 63)), o += (char)(0x80 | (c & 63));
    }
    bool string(std::string &o) {
        if (s[i] != '"') return fail("expected a string");
        i++;
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c != '\\') { o += c; continue; }
            if (i >= s.size()) break;
            char e = s[i++];
            switch (e) {
            case 'n': o += '\n'; break;
            case 't': o += '\t'; break;
            case 'r': o += '\r'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'u': {
                if (i + 4 > s.size()) return fail("bad escape");
                unsigned c1 = (unsigned)std::strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                i += 4;
                if (c1 >= 0xd800 && c1 < 0xdc00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    unsigned c2 = (unsigned)std::strtoul(s.substr(i + 2, 4).c_str(), nullptr, 16);
                    i += 6;
                    c1 = 0x10000 + ((c1 - 0xd800) << 10) + (c2 - 0xdc00);
                }
                utf8(o, c1);
                break;
            }
            default: o += e;
            }
        }
        if (i >= s.size()) return fail("unterminated string");
        i++;
        return true;
    }
    bool value(Json &v) {
        if (++depth > 256) return fail("nested too deep");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        char c = s[i];
        bool ok = true;
        if (c == '{') {
            v.type = Json::Obj;
            i++;
            ws();
            if (i < s.size() && s[i] == '}') i++;
            else
                for (;;) {
                    ws();
                    std::string k;
                    if (i >= s.size() || !string(k)) { ok = false; break; }
                    ws();
                    if (i >= s.size() || s[i] != ':') { ok = fail("expected ':'"); break; }
                    i++;
                    Json x;
                    if (!value(x)) { ok = false; break; }
                    v.obj.emplace_back(std::move(k), std::move(x));
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == '}') { i++; break; }
                    ok = fail("expected ',' or '}'");
                    break;
                }
        } else if (c == '[') {
            v.type = Json::Arr;
            i++;
            ws();
            if (i < s.size() && s[i] == ']') i++;
            else
                for (;;) {
                    Json x;
                    if (!value(x)) { ok = false; break; }
                    v.arr.push_back(std::move(x));
                    ws();
                    if (i < s.size() && s[i] == ',') { i++; continue; }
                    if (i < s.size() && s[i] == ']') { i++; break; }
                    ok = fail("expected ',' or ']'");
                    break;
                }
        } else if (c == '"') {
            v.type = Json::Str;
            ok = string(v.str);
        } else if (s.compare(i, 4, "true") == 0) v.type = Json::Bool, v.b = true, i += 4;
        else if (s.compare(i, 5, "false") == 0) v.type = Json::Bool, i += 5;
        else if (s.compare(i, 4, "null") == 0) i += 4;
        else {
            const char *b = s.c_str() + i;
            char *e = nullptr;
            v.num = std::strtod(b, &e);
            if (e == b) ok = fail("unexpected character");
            else v.type = Json::Num, i += (size_t)(e - b);
        }
        depth--;
        return ok;
    }
};

}  // namespace

bool Json::parse(const std::string &text, Json &out, std::string &err) {
    Parser p{text, 0, {}, 0};
    out = Json();
    if (!p.value(out)) { err = p.err; return false; }
    return true;
}

std::string json_escape(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += (char)c;
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        } else o += (char)c;
    }
    return o + "\"";
}

}  // namespace ls
