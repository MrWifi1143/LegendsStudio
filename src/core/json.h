// A small JSON reader (glTF files): values as a tree; objects keep their order. Missing keys read as null.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace ls {

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json &operator[](const std::string &key) const;
    const Json &operator[](size_t i) const;
    size_t size() const { return type == Arr ? arr.size() : type == Obj ? obj.size() : 0; }
    bool has(const std::string &key) const { return type == Obj && &(*this)[key] != &null_value(); }
    double number(double def = 0) const { return type == Num ? num : def; }
    int integer(int def = -1) const { return type == Num ? (int)num : def; }
    const std::string &string() const { return str; }
    static const Json &null_value();

    static bool parse(const std::string &text, Json &out, std::string &err);
};

// writing: a value already formatted is appended as is; strings get escaped
std::string json_escape(const std::string &s);

}  // namespace ls
