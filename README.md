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
| Z-A file system | `arc/data.trpfd` / `data.trpfs` / TRPAK packs: all 238,546 files read |
| Arceus file system | loose `bin/...` files and the files inside every `.gfpak` |
| Compression | stored / zlib / LZ4 built in. **Oodle** (most Z-A files, Arceus's Pokémon packs) is decoded by **your own recomp running the game's own decoder** (`lasrecomp --oodle-server`, no window, no game started), so no Oodle library is shipped or needed |
| File names | the archives store only hashes: names come from paths inside the game's files and its code (Tools > Discover file names: about 15,000 Z-A names, every table with a schema), from hash lists you load, and are remembered |
| Tables | Z-A ships FlatBuffers schemas (`.bfbs`) beside its tables: the Table tab shows every field by name and type (encounters, items, Pokémon, the player's movement...) and edits the values a file holds |
| Mods | new / open a mod; Save to mod writes the file into `mods/<name>/romfs/<path>` and, for Z-A, a `romfs/arc/data.trpfd` without the modded files, so the game loads them loose (the usual Trinity mod layout: works in the recomp, and on other setups that take Trinity mods) |
| Browser / inspector | search, hex view, a schema-less FlatBuffer tree for files without a schema |

Planned, in order: values a table leaves at their defaults (needs re-writing the FlatBuffer), adding / removing
rows; Arceus tables (its schemas aren't shipped); a 3D view of models (Trinity `.trmdl` / `.trmsh` / `.trmbf`, BNTX
textures); map placement editing (Arceus `bin/field/param/placement`, Z-A `.trscn` scenes) with objects you can
select and move; behaviour (Arceus's Lua 5.3 event scripts, Z-A's Lua bundles); a live link to the running recomp
(teleport, spawn, reload).

## Building (Linux)

Needs CMake, Ninja (or make), a C++20 compiler, SDL3, OpenGL, zlib and LZ4.

    cmake -S . -B build -G Ninja
    ninja -C build
    ./build/legends-studio

`legends-studio-cli` is the same file system from a terminal:

    legends-studio-cli --recomp <recomp folder> <romfs> ls encount
    legends-studio-cli --recomp <recomp folder> <romfs> cat '#0123456789abcdef' out.bin
    legends-studio-cli --recomp <recomp folder> <romfs> discover names.txt
    legends-studio-cli --recomp <recomp folder> <romfs> dump world/ik_data/field/playables/field_player/data.bin
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> set <table.bin> Field.Field <value>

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
project-arceus. Dear ImGui (MIT, docking branch) is in `third_party/imgui`.

This is an unofficial fan project, not affiliated with Nintendo, The Pokémon Company, Game Freak or Creatures.

## License

MIT (see LICENSE).
