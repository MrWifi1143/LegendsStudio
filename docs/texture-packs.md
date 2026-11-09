# Texture packs

Replace or upscale any of the game's textures without rebuilding the game's archives. The recomps (Legends: Arceus
first; Z-A to follow) swap a texture for a pack's PNG when the game uploads it, at any size.

## 1. Export the game's textures

Legends Studio: **Tools > Export all textures (for a texture pack)...**, pick an empty folder. Or the CLI:

    legends-studio-cli [--recomp <recomp folder>] <romfs> texexport <export folder> [max] [name part]

You get `<export>/textures/<key>.png` - every texture, level 0, decoded - and `<export>/manifest.tsv`:

| column | |
|---|---|
| key | 16 hex digits: names the texture to the recomp (a hash of its pixel data as the game stores it) |
| kind | `color`, `normal`, `mask`, `data` - how to treat it (below) |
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
| normal | normal maps (BC5, `_nrm`) | Lanczos on x / y, z rebuilt, renormalized (AI models invent bumps: shimmering light) |
| mask | one channel (AO `_ao`, roughness `_rgn`, layer masks) | Lanczos, clamped - no invented detail |
| data | other linear RGBA (packed AO / roughness / metal `_arm`) | Lanczos, clamped |

Re-runs only add what's missing (delete a file to redo it). Hand-made replacements: drop your own `<key>.png` in the
pack - any size, 8 bits per channel, RGBA / RGB / gray. Keep the channel layout of the export (a normal map's x / y in
red / green, a mask in red).

## 3. Play it

A pack is a mod: copy `<pack>/textures/` to `<recomp>/mods/<name>/texpack/` (or `texpack/textures/`) and turn the mod on
in the recomp's Mods page. For a quick test, `LARECOMP_TEXPACK=<pack folder>` loads one for that run. The log says how
many replacements the pack has (`[texpack]`) and names the first ones used.

## Limits (framework)

- One mod is active at a time in the recomp, so a texture pack can't be combined with another mod yet.
- PNGs are decoded when the game first uses the texture: a short hitch each time; and they sit in video memory as RGBA8
  (4 bytes a pixel where the game's BC7 has 1). A 2x pack of everything is big. Next: background loading + BC7
  encoding.
- A shader that reads a texture's size would see the new one; the games' material shaders don't.
