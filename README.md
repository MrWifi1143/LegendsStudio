# Legends Studio

A mod editor for the PC recompilations of **Pokémon Legends: Arceus** and **Pokémon Legends: Z-A**
(LZ&A Recomp). The goal is a Creation Kit / Hammer-style editor where maps, behaviour and characters can be
changed without hand-editing binary files. Changes are saved as mods in the recomps' LayeredFS layout
(`mods/<name>/romfs/<game path>`), so the game files are never modified.

> **No game files are included.** The editor reads your own extracted RomFS (the same files the recomps use) and
> writes only into a mod folder.

## Status (v0.2, early)

| | Legends: Z-A | Legends: Arceus |
|---|---|---|
| Files | the Trinity file system (`data.trpfd` / `data.trpfs` / TRPAK): all 238,546 files | loose `bin/...` files and every `.gfpak` entry |
| Compression | stored / zlib / LZ4 built in; **Oodle by your own recomp** running the game's decoder (`--oodle-server`, no window, no game started): nothing proprietary is shipped | same (Oodle packs through the Arceus recomp) |
| File names | from the game's files and code, its scene naming rules and scene references (about 17,000 names, 1,232 scenes); Tools > Load hash list adds community lists | from the game's files (about 30,000) |
| **Level editor** | Trinity scenes (`.trscn`): objects, model instancers (`.trins`), object templates (`.trsot`), sub-scenes as layers. Open Lumiose's `field_0` scene for the whole city (78,000 objects) or any interior | areas (`ha_area00` Jubilife ...): the terrain (heightfield), its trees, and the placed props (`bg_parts`) |
| Edit and save | select (click), move / rotate / scale with the gizmo or the Properties panel; Level > Save into the mod. Verified in game: lamps raised across Lumiose float | the same; the mod gets the edited packs. Verified in game: Jubilife's water wheel, bridge and houses raised |
| Tables | Z-A ships FlatBuffers schemas (`.bfbs`) beside its tables: every field by name (encounters, items, Pokémon, the player's movement...), values edited in place | schema-less view (Arceus ships no schemas) |
| **Animation editor** | any model with its skeleton (`.trskl`): the skinned mesh, its bones, a bone's weights as a heat map, every animation (`.tranm`) beside it played / scrubbed. Edit a bone's rest pose and an animation's rotation keys; Model > Save into the mod. Verified in game: the player's idle with a raised arm | the same; a Pokémon's animations are found inside its `.gfpak` (named from Z-A's naming, the rest by content) |
| **Model import / export** | export any model to glTF (`.glb` / `.gltf`: mesh, skeleton, skin weights, UVs, material names) for Blender; import glTF / GLB / OBJ over a model: every LOD rebuilt in the model's own vertex layout, skinned by bone name. Verified in game: a Blender mesh in place of a Lumiose street lamp | the same (the edited `.gfpak`). Verified in game: Galaxy Team's building replaced |
| Mods | `mods/<name>/romfs`: the loose files plus `arc/data.trpfd` (the modded files removed) and `arc/data.trpfs.bpatch` (their pack entries renamed: Z-A loads whole packs) | the edited files, or whole `.gfpak` packs with the edited entries |

Planned next: textures (import / export) and the game's materials in the view, new bones and animations, adding / removing / duplicating objects (needs
re-writing the FlatBuffers rather than patching values), NPC / spawner / item placement, values a table leaves at
their defaults, Arceus's other placement kinds, behaviour (Lua event scripts), and a live link to the running recomp.

### Using the level editor
Level > Open scene (Z-A) / Open area (Arceus). In the view: right-drag looks, WASD (with the right button) flies,
middle-drag pans, the wheel zooms, F frames the selection. Click an object, then W / E / R for move / rotate /
scale. "See inside" hides walls facing away (rooms seen from outside), "Helper meshes" shows shadow casters and
occluders. Objects lists everything (and the scene's layers), Properties edits the numbers. Level > Save into the
mod writes what changed; pick the mod on the recomp's start screen to play it.

### Using the animation editor
Select a `.trmdl` in Files (the Pokémon are `ik_pokemon/data/pmXXXX/...` in Z-A and `bin/pokemon/pmXXXX/...` in
Arceus) and press **Open in animation editor**. Drag to orbit, the wheel zooms; click a bone (in the view or the
Bones tree) to see its weights in red. Pick an animation, play / pause / scrub it, change its speed. The Bone panel
edits the rest pose (translation, rotation, scale) and the rotation key at the current frame; Model > Save skeleton /
animations into the mod writes them.

### Importing a model
1. Select the model to replace and press **Export to glTF...** (a `.glb`): it opens in Blender with its armature,
   weights, UVs and material slots.
2. Edit it, or make a new mesh: keep the armature and vertex groups (bone names) for skinned models, and use the
   model's material names (each mesh part uses the game's material of that name, textures included).
3. Export a `.glb` from Blender, select the same model in Legends Studio, **Import model...**, and import into the mod.
   Meshes named like the model's shapes replace them; other meshes go into its biggest shape; shapes nothing
   replaces are emptied (or kept, if you tick that). Every LOD gets the new mesh.

The model keeps its skeleton and materials: a new character is a new mesh on the existing rig, textured with the
game's textures (custom textures are planned).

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
    legends-studio-cli --recomp <recomp folder> <romfs> rig <model.trmdl> [anim.tranm]
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> turn <anim.tranm> <bone> rx ry rz
    legends-studio-cli --recomp <recomp folder> <romfs> export <model.trmdl> out.glb
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> import <model.trmdl> in.glb [scale] [keep]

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
