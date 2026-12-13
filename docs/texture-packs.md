# Texture packs

Replace or upscale any of the game's textures without rebuilding the game's archives. Both recomps (Legends:
Arceus and Z-A) swap a texture for a pack's PNG / DDS when the game uploads it, at any size.

## 1. Export the game's textures

Legends Studio: **Tools > Export all textures (for a texture pack)...**, pick an empty folder. Or the CLI:

    legends-studio-cli [--recomp <recomp folder>] <romfs> texexport <export folder> [max] [name part]

You get `<export>/textures/<key>.png` - every texture, level 0, decoded - and `<export>/manifest.tsv`:

| column | |
|---|---|
| key | 16 hex digits: names the texture to the recomp (a hash of its pixel data as the game stores it) |
| kind | `color`, `normal`, `mask`, `data` - how to treat it, by the original's format (below) |
| width, height, format, srgb, mips, layers | the original |
| name, source | the texture's name and the game file#index it came from |

Each texture is exported once, even when many files carry it. Not exported (listed with kind `skip-...`): HDR (BC6H),
3D textures, texture arrays and cube maps - the recomp replaces single 2D textures only.

## 2. Make the pack

    pip install pillow numpy
    python tools/texpack_upscale.py <export folder> <pack folder> [--scale 2|4]
                                    [--esrgan <realesrgan-ncnn-vulkan>] [--kinds color,normal,mask,data]

| kind | what it is | how it's upscaled |
|---|---|---|
| color | sRGB colour (albedo, `_alb`) | Real-ESRGAN when `--esrgan` is given (GPU), Lanczos otherwise; alpha always Lanczos |
| normal | BC5: normal maps (`_nrm`) | Lanczos on x / y, z rebuilt, renormalized (AI models invent bumps: shimmering light) |
| mask | BC4 / R8, one channel (AO `_ao`, roughness `_rgn`) | Lanczos, clamped - no invented detail |
| data | other linear RGBA (packed AO / roughness / metal `_arm`, layer masks) | Lanczos, clamped |

(By format, not name: names lie - `_windmask` is a four-channel BC7.)

Re-runs only add what's missing (delete a file to redo it). Hand-made replacements: drop your own `<key>.png` in the
pack - any size, 8 bits per channel, RGBA / RGB / gray. Keep the channel layout of the export (a normal map's x / y in
red / green, a mask in red).

## 3. Compress it

**Tools > Compress a texture pack...** (or `legends-studio-cli texpackbuild <pack folder> [threads]`): every
`textures/<key>.png` gets a `<key>.dds` beside it - BC5 where the original was BC5, BC4 where it was BC4 / R8, BC7
otherwise (sRGB when the original was), all mips (normal maps renormalized per level). The recomp uploads these as they
are: no decoding, a quarter of RGBA8's video memory (an eighth for masks). Re-runs only redo PNGs newer than their .dds.
The PNGs can stay (the recomp takes the .dds when both are there) or go.

## 4. Play it

A pack is a mod: copy `<pack>/textures/` to `<recomp>/mods/<name>/texpack/` (or `texpack/textures/`) and turn the mod on
in the recomp's Mods page - with any other mods: the arrows set the order, and where two packs replace the same
texture the higher one wins. For a quick test, `LARECOMP_TEXPACK=<pack folder>` loads one for that run. The log says how
many replacements the pack has (`[texpack]`) and names the first ones used.

## Limits (framework)

- The recomp reads replacements on a loader thread: the game's own texture shows for the moment it takes. PNG-only
  replacements (not compressed) are kept as RGBA8 - compress the pack.
- A shader that reads a texture's size would see the new one; the games' material shaders don't.
- Both games: the same runtime loader (PL:A Recomp, PL:Z-A Recomp). Checked in game (2026-12-12, the Z-A 1.4.0 release
  build): Studio's export of Lumiose's `t1_` colour textures, tinted, compressed with texpackbuild and installed as
  `mods/<name>/texpack/` - the plaza's buildings drawn with the pack (`[texpack] ... replaced` in the log).
