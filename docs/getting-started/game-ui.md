# Game UI

Move, resize, fade or hide parts of the game's own interface (the HUD, menus), or change their text - with a small text
file, no code.

## Find the part

The **Game UI** panel (a tab beside the level view): **Read the layouts**, then pick a layout (one screen or HUD piece,
e.g. Z-A's party bar) and its panes (the pieces inside it). The panel shows the names to use. In the game, the console
command `ui` lists the layouts on screen right now.

## Write the file

`mods/<name>/ui/<layout>.ini` in the recomp's folder - the file's name is the layout's:

```ini
; mods/Small Party Bar/ui/hud_pokelist_00.ini
[layout]            ; the whole layout
alpha = 0.6
[RootPane/all]      ; one pane: a path of pane names
scale = 0.8
y = 60
```

Keys: `x`, `y` (move), `scale` / `sx` / `sy`, `w`, `h`, `alpha`, `hide = 1`, `text = ...`, `anchor = left|right|...`,
`image = <file.png>` (a picture beside the .ini replaces the texture the pane draws - everywhere that texture is used, as a
texture pack would), and a section of its own with `clone = <pane>` draws a pane once more (move it with `x` / `y`).
A mod with only `ui/` is a mod (switch it on in the Mods page). The files are read again within two seconds when one
changes, while the game runs.

Scripts can do the same: `gameui.set(layout, pane, {scale = 0.8})` (see the recomps' `docs/lua-api.md`, "Game UI").

## Limits

- A pane's picture is a texture the game may use elsewhere too: `image =` changes it everywhere.
- A clone is the same pane drawn again (same text and animation), not a new pane of its own.
- Studio reads the layouts but doesn't edit them in place yet: you write the `.ini`.
