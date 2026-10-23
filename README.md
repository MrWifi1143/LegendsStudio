# Legends Studio

A mod editor for the PC recompilations of **Pokémon Legends: Arceus** and **Pokémon Legends: Z-A**
(LZ&A Recomp). The goal is a Creation Kit / Hammer-style editor where maps, behaviour and characters can be
changed without hand-editing binary files. Changes are saved as mods in the recomps' LayeredFS layout
(`mods/<name>/romfs/<game path>`), so the game files are never modified.

> **No game files are included.** The editor reads your own extracted RomFS (the same files the recomps use) and
> writes only into a mod folder.

## Status (v0.1, early)

| Area | State |
|---|---|
| Z-A file system | `arc/data.trpfd` / `data.trpfs` / TRPAK packs read; all 238,546 files listed by hash |
| Z-A compression | Oodle (most files) decoded by **your Z-A recomp running the game's own decoder** (`lasrecomp --oodle-server`), so no Oodle library is shipped or needed. zlib / LZ4 / stored built in |
| Arceus file system | loose `bin/...` files and the files inside every `.gfpak` (zlib / LZ4 / stored; Oodle-packed ones need an Oodle library for now) |
| File names | hashes are named from paths the game's own files mention (Tools > Discover file names), from hash lists you load, and remembered between sessions |
| Browser / inspector | search, hex view, a schema-less FlatBuffer tree (almost all of both games' data is FlatBuffers) |
| Mods | new / open a mod; the mod's copy of a file wins over the game's, and is marked in the file list |

Planned, in order: proper editors for the data tables (Pokémon, encounters, items, trainers) with real field names;
a 3D view of models (Trinity `.trmdl` / `.trmsh` / `.trmbf`, BNTX textures); map placement editing (Arceus
`bin/field/param/placement`, Z-A `.trscn` scenes) with objects you can select and move; behaviour (Arceus's Lua 5.3
event scripts, Z-A's Lua bundles); a live link to the running recomp (teleport, spawn, reload).

## Building (Linux)

Needs CMake, Ninja (or make), a C++20 compiler, SDL3, OpenGL, zlib and LZ4.

    cmake -S . -B build -G Ninja
    ninja -C build
    ./build/legends-studio

`legends-studio-cli` is the same file system from a terminal:

    legends-studio-cli --recomp <Z-A recomp folder> <romfs> ls ai_
    legends-studio-cli --recomp <Z-A recomp folder> <romfs> cat '#0123456789abcdef' out.bin

## Setting up

File > Settings:
- **Z-A romfs / Arceus romfs:** the `romfs` folders of your own extracted games (for the recomps these are
  `extracted/romfs`).
- **Mods folder:** where mods are made. Use the recomp's `mods/` folder to play them straight away.
- **Z-A recomp folder:** the folder you run the Z-A recomp from (it holds `extracted/` and `build/`). The editor
  starts it in a decoder-only mode in the background; it never starts the game.

## Credits and references

File formats were worked out from public community documentation; no code from GPL projects was copied.
References: pkNX (kwsch), gftool / Trinity Mod Loader (pkZukan), PokeDocs (pkZukan), Switch-Toolbox (KillzXGaming),
project-arceus. Dear ImGui (MIT, docking branch) is in `third_party/imgui`.

This is an unofficial fan project, not affiliated with Nintendo, The Pokémon Company, Game Freak or Creatures.

## License

MIT (see LICENSE).
