cmake_minimum_required(VERSION 3.20)
project(LegendsStudio C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(SDL3 REQUIRED CONFIG)

# Lua 5.3.6 (MIT, third_party/lua): runs Arceus's event scripts (their bytecode) in the editor
file(GLOB LUA_SRC third_party/lua/*.c)
add_library(lua53 STATIC ${LUA_SRC})
target_include_directories(lua53 PUBLIC third_party/lua)
if(NOT WIN32)
  target_compile_definitions(lua53 PRIVATE LUA_USE_POSIX)
endif()

# Recast 1.6.0 (zlib, third_party/recastnavigation): navigation meshes built from a room's collision (formats/navgen.h)
file(GLOB RECAST_SRC third_party/recastnavigation/Recast/Source/*.cpp)
add_library(recast STATIC ${RECAST_SRC})
target_include_directories(recast PUBLIC third_party/recastnavigation/Recast/Include)

add_library(lscore STATIC
  src/core/bytes.cpp src/fb/flatbuf.cpp src/fb/reflection.cpp src/fb/inspect.cpp src/formats/scene.cpp src/formats/model.cpp src/formats/level.cpp src/formats/skeleton.cpp src/formats/meshio.cpp src/formats/texture.cpp src/formats/bc6h.cpp src/formats/lightbake.cpp third_party/xatlas/xatlas.cpp src/formats/texpack.cpp src/formats/foliage.cpp src/formats/outfits.cpp src/formats/outfits_za.cpp src/formats/interior.cpp src/formats/mapatlas.cpp src/formats/skybox.cpp src/formats/material.cpp src/formats/message.cpp src/formats/npc.cpp src/formats/navmesh.cpp src/formats/hknav.cpp src/formats/navgen.cpp src/formats/havokcol.cpp src/formats/pla_areas.cpp src/formats/pla_room.cpp src/formats/pokemon.cpp src/formats/places.cpp src/formats/arceus_tables.cpp src/formats/arceus_items.cpp src/formats/trtml.cpp src/formats/bseq.cpp src/formats/terrain.cpp src/formats/luadec.cpp src/formats/events.cpp src/formats/za_events.cpp src/formats/quests.cpp src/formats/questdef.cpp src/formats/za_questbin.cpp src/formats/questnative.cpp src/formats/evrun.cpp src/formats/gltf.cpp src/formats/importer.cpp src/formats/rig.cpp src/formats/bflyt.cpp src/fb/raw.cpp src/fb/builder.cpp src/fb/grow.cpp src/fb/doc.cpp src/core/json.cpp
  third_party/lz4/lz4.c third_party/miniz/miniz.c
  src/formats/luadec54.cpp src/formats/za_lua.cpp src/formats/za_evrun.cpp src/formats/lua54c.cpp src/formats/za_save.cpp
  src/vfs/codec.cpp src/vfs/nso.cpp src/vfs/trinity.cpp src/vfs/gfpak.cpp src/vfs/names.cpp src/vfs/game.cpp src/vfs/installs.cpp)
target_include_directories(lscore PUBLIC src third_party/lz4 third_party/miniz)
target_link_libraries(lscore PUBLIC SDL3::SDL3 lua53 recast ${CMAKE_DL_LIBS})
target_compile_options(lscore PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

add_executable(legends-studio-cli src/cli.cpp)
target_link_libraries(legends-studio-cli lscore lua53)

# The editor: SDL3 + OpenGL 3.3 + Dear ImGui (docking branch, third_party/imgui)
if (NOT WIN32)
  find_package(OpenGL REQUIRED)
endif()
set(IMGUI third_party/imgui)
add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/imgui_demo.cpp ${IMGUI}/backends/imgui_impl_sdl3.cpp ${IMGUI}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${IMGUI} ${IMGUI}/backends)
if (WIN32)
  target_link_libraries(imgui PUBLIC SDL3::SDL3 opengl32)
else()
  target_link_libraries(imgui PUBLIC SDL3::SDL3 OpenGL::GL)
endif()

add_executable(legends-studio src/app/roompanel.cpp src/app/main.cpp src/app/settings.cpp src/app/gl.cpp src/app/levelview.cpp src/app/animview.cpp src/app/texcache.cpp src/app/ui.cpp src/app/npcpanel.cpp src/app/play.cpp src/app/eventpanel.cpp src/app/zaeventpanel.cpp src/app/questpanel.cpp src/app/outfitpanel.cpp src/app/scriptpanel.cpp src/app/questbuilder.cpp src/app/evplay.cpp src/app/setupguide.cpp src/app/gameuipanel.cpp
  third_party/imguizmo/src/ImGuizmo.cpp)
target_include_directories(legends-studio PRIVATE third_party/imguizmo/src)
target_link_libraries(legends-studio lscore imgui lua53)
target_compile_options(legends-studio PRIVATE -Wall -Wextra)

# xatlas (MIT, third_party/xatlas): light map uv atlases (formats/lightbake.h) - built as it is, without our warnings
set_source_files_properties(third_party/xatlas/xatlas.cpp PROPERTIES COMPILE_OPTIONS "-w")
