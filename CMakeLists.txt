cmake_minimum_required(VERSION 3.20)
project(LegendsStudio CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(LZ4 REQUIRED liblz4)
find_package(ZLIB REQUIRED)
find_package(SDL3 REQUIRED CONFIG)

add_library(lscore STATIC
  src/core/bytes.cpp src/fb/flatbuf.cpp src/fb/reflection.cpp src/fb/inspect.cpp src/formats/scene.cpp src/formats/model.cpp src/formats/level.cpp
  src/vfs/codec.cpp src/vfs/nso.cpp src/vfs/trinity.cpp src/vfs/gfpak.cpp src/vfs/names.cpp src/vfs/game.cpp)
target_include_directories(lscore PUBLIC src ${LZ4_INCLUDE_DIRS})
target_link_libraries(lscore PUBLIC ${LZ4_LINK_LIBRARIES} ZLIB::ZLIB SDL3::SDL3 ${CMAKE_DL_LIBS})
target_compile_options(lscore PRIVATE -Wall -Wextra)

add_executable(legends-studio-cli src/cli.cpp)
target_link_libraries(legends-studio-cli lscore)

# The editor: SDL3 + OpenGL 3.3 + Dear ImGui (docking branch, third_party/imgui)
find_package(OpenGL REQUIRED)
set(IMGUI third_party/imgui)
add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/imgui_demo.cpp ${IMGUI}/backends/imgui_impl_sdl3.cpp ${IMGUI}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${IMGUI} ${IMGUI}/backends)
target_link_libraries(imgui PUBLIC SDL3::SDL3 OpenGL::GL)

add_executable(legends-studio src/app/main.cpp src/app/settings.cpp src/app/gl.cpp src/app/levelview.cpp
  third_party/imguizmo/src/ImGuizmo.cpp)
target_include_directories(legends-studio PRIVATE third_party/imguizmo/src)
target_link_libraries(legends-studio lscore imgui)
target_compile_options(legends-studio PRIVATE -Wall -Wextra)
