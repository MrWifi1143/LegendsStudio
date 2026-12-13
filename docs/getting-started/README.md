# Getting started

One short page per tool. Each makes a **mod**: a folder `mods/<name>/` in the recomp's folder that you switch on in the
recomp's start screen (**Mods**) - or start straight from Studio with **Level > Play**.

You need:

- **Legends Studio** set up with your game files (the setup guide opens at the first start: File > Setup guide).
- The recomps with the modding runtime: **PL:A Recomp 1.5.0** (Legends: Arceus) and **PL:Z-A Recomp 1.4.0** (Legends:
  Z-A) or newer. Scripts, quests, outfits' "owned from the start", room minimaps and several mods together need them.
- A mod open in Studio: **File > New mod...** (or pick one in the toolbar). Everything a tool builds goes into it.

| Page | What you make |
|---|---|
| [Maps and the Room Builder](maps.md) | a new room or map behind a door, item balls in the open world |
| [Outfits](outfits.md) | new clothes for the player, sold in the game's shops |
| [Quests](quests.md) | a quest with steps, people to talk to and rewards |
| [Texture packs](texture-packs.md) | the game's textures replaced or upscaled |
| [Lua mods](lua-mods.md) | scripts: new characters, menus, anything the API offers |
| [Game UI](game-ui.md) | the game's own interface moved, resized or hidden |

The long references are one level up: `docs/interiors.md`, `docs/outfits.md`, `docs/quests.md`, `docs/texture-packs.md`,
and the recomps' `docs/lua-api.md`.

Several mods at once: the recomp merges the game's tables, message files and packs that more than one mod changes, so a
room mod, a quest mod and an outfit mod can all be on together. Where two mods change the same thing, the one higher in
the Mods list wins.

This is an alpha. Keep a copy of your saves before playing with mods.
