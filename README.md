# Legends Studio

A mod editor for the PC recompilations of **Pokémon Legends: Arceus** and **Pokémon Legends: Z-A**
(LZ&A Recomp). The goal is a Creation Kit / Hammer-style editor where maps, behaviour and characters can be
changed without hand-editing binary files. Changes are saved as mods in the recomps' LayeredFS layout
(`mods/<name>/romfs/<game path>`), so the game files are never modified.

> **No game files are included.** The editor reads your own extracted RomFS (the same files the recomps use) and
> writes only into a mod folder.

## Status (v0.1, early)

| | Legends: Z-A | Legends: Arceus |
|---|---|---|
| Files | the Trinity file system (`data.trpfd` / `data.trpfs` / TRPAK): all 238,546 files | loose `bin/...` files and every `.gfpak` entry |
| Compression | stored / zlib / LZ4 built in; **Oodle by your own recomp** running the game's decoder (`--oodle-server`, no window, no game started): nothing proprietary is shipped | same (Oodle packs through the Arceus recomp) |
| File names | from the game's files and code, its scene naming rules and scene references (about 17,000 names, 1,232 scenes); Tools > Load hash list adds community lists | from the game's files (about 30,000) |
| **Level editor** | Trinity scenes (`.trscn`): objects, model instancers (`.trins`), object templates (`.trsot`), sub-scenes as layers. Open Lumiose's `field_0` scene for the whole city (78,000 objects) or any interior | areas (`ha_area00` Jubilife ...): the terrain (heightfield), its trees, and the placed props (`bg_parts`) |
| Edit and save | select (click), move / rotate / scale with the gizmo or the Properties panel; Level > Save into the mod. Verified in game: lamps raised across Lumiose float | the same; the mod gets the edited packs. Verified in game: Jubilife's water wheel, bridge and houses raised |
| Tables | Z-A ships FlatBuffers schemas (`.bfbs`) beside its tables: every field by name (encounters, items, Pokémon, the player's movement...), values edited in place | schema-less view (Arceus ships no schemas) |
| Mods | `mods/<name>/romfs`: the loose files plus `arc/data.trpfd` (the modded files removed) and `arc/data.trpfs.bpatch` (their pack entries renamed: Z-A loads whole packs) | the edited files, or whole `.gfpak` packs with the edited entries |

Planned next: textures and the game's materials in the view, adding / removing / duplicating objects (needs
re-writing the FlatBuffers rather than patching values), NPC / spawner / item placement, values a table leaves at
their defaults, Arceus's other placement kinds, behaviour (Lua event scripts), and a live link to the running recomp.

### Using the level editor
Level > Open scene (Z-A) / Open area (Arceus). In the view: right-drag looks, WASD (with the right button) flies,
middle-drag pans, the wheel zooms, F frames the selection. Click an object, then W / E / R for move / rotate /
scale. "See inside" hides walls facing away (rooms seen from outside), "Helper meshes" shows shadow casters and
occluders. Objects lists everything (and the scene's layers), Properties edits the numbers. Level > Save into the
mod writes what changed; pick the mod on the recomp's start screen to play it.

## Building (Linux)

Needs CMake, Ninja (or make), a C++20 compiler, SDL3 and OpenGL (LZ4 and miniz are in third_party).

    cmake -S . -B build -G Ninja
    ninja -C build
    ./build/legends-studio

Windows, cross-built on Linux with zig (the recomps' toolchain):

    cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/zig-windows.cmake \
          -DCMAKE_C_COMPILER=<zig cc wrapper> -DCMAKE_CXX_COMPILER=<zig c++ wrapper> -DSDL3_DIR=<Windows SDL3>/lib/cmake/SDL3
    ninja -C build-win      (then SDL3.dll and libiconv-2.dll beside the exe)

`legends-studio-cli` is the same file system from a terminal:

    legends-studio-cli --recomp <recomp folder> <romfs> ls encount
    legends-studio-cli --recomp <recomp folder> <romfs> cat '#0123456789abcdef' out.bin
    legends-studio-cli --recomp <recomp folder> <romfs> discover names.txt
    legends-studio-cli --recomp <recomp folder> <romfs> dump world/ik_data/field/playables/field_player/data.bin
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> set <table.bin> Field.Field <value>
    legends-studio-cli --recomp <recomp folder> <romfs> level <scene.trscn | Arceus area>
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> move <scene | area> <name part> dx dy dz

## Setting up

File > Settings:
- **Z-A romfs / Arceus romfs:** the `romfs` folders of your own extracted games (for the recomps these are
  `extracted/romfs`).
- **Mods folders:** where mods are made, one per game. Use each recomp's `mods/` folder and pick the mod on the
  recomp's start screen to play it.
- **Recomp folders:** the folders you run the recomps from (they hold `extracted/` and `build/`). The editor starts
  the open game's recomp in a decoder-only mode in the background; it never starts the game, and leaves its log
  alone.

## Credits and references

File formats were worked out from public community documentation; no code from GPL projects was copied.
References: pkNX (kwsch), gftool / Trinity Mod Loader (pkZukan), PokeDocs (pkZukan), Switch-Toolbox (KillzXGaming),
project-arceus. In `third_party`: Dear ImGui (MIT, docking branch), ImGuizmo (MIT), LZ4 (BSD-2), miniz (MIT).

This is an unofficial fan project, not affiliated with Nintendo, The Pokémon Company, Game Freak or Creatures.

## License

MIT (see LICENSE).
