# Cross-building for Windows from Linux with zig (the recomps' toolchain):
#   cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake -DCMAKE_C_COMPILER=<zig cc wrapper>
#         -DCMAKE_CXX_COMPILER=<zig c++ wrapper> -DSDL3_DIR=<Windows SDL3>/lib/cmake/SDL3
# (the wrappers: `zig cc -target x86_64-windows-gnu "$@"`, `zig c++ -target x86_64-windows-gnu "$@"`)
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_RC_COMPILER_INIT false)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
