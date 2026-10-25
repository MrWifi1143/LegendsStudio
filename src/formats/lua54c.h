// Lua 5.4 source compiled to a binary chunk (Z-A's scripts' format), by Lua 5.4's own compiler (third_party/lua54)
#pragma once
#include <string>

#include "../core/bytes.h"

namespace ls {

// source -> a chunk (as luac -s writes it when strip); false: err has the compiler's message ("name:line: ...")
bool lua54_compile(const std::string &source, const std::string &name, Bytes &out, std::string &err, bool strip = true);

}  // namespace ls
