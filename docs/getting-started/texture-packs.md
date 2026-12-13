# Texture packs

Replace any of the game's textures - recolour, repaint or upscale them - without touching the game's archives. Both games.

## 1. Export

**Tools > Export all textures (for a texture pack)...** and pick an empty folder. You get `textures/<key>.png` for every
texture and a `manifest.tsv` (key, kind, size, format, name). The key is what the recomp matches, so keep the file names.
Command line: `legends-studio-cli <romfs> texexport <folder> [max] [name part]` (e.g. `0 t1_` for Lumiose's textures only).

## 2. Edit or upscale

Change the PNGs you want (any size; keep the channel layout - a normal map's x / y in red / green, a mask in red) and
delete the ones you don't. To upscale: `python tools/texpack_upscale.py <export folder> <pack folder> [--scale 2]`
(Real-ESRGAN optional).

## 3. Compress

**Tools > Compress a texture pack...** on the pack folder: each PNG gets a GPU-ready `.dds` beside it (faster to load, a
quarter of the video memory). Optional but recommended.

## 4. Play

Copy the pack's `textures/` into `mods/<name>/texpack/` in the recomp's folder and switch the mod on. Several packs: the
one higher in the Mods list wins. Quick test without a mod: start the recomp with `LARECOMP_TEXPACK=<pack folder>`.
The log (`lasrecomp.log`) says how many replacements were found (`[texpack]` lines).

## Limits

- Single 2D textures only (no cube maps or texture arrays).
- A replacement shows a moment after the game's own texture (it is loaded in the background).
