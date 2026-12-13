# Lua mods

Scripts that run inside the game: new characters that walk and talk, menus, overlays, sounds, timers, items, the time of
day, the game's own scripts. The API is in the recomps' `docs/lua-api.md`.

## A first script

`mods/Hello/lua/hello.lua` in the recomp's folder:

```lua
local t
t = timer.every(1, function()
  local p = player.pos()
  if not p then return end          -- no level yet: try again in a second
  timer.cancel(t)
  local n = npc.spawn{pos = player.ahead(3), name = "Hello"}
  n:on("talk", function(n) n:face_player() n:say("Hello!") end)
  ui.notify("Hello mod loaded")
end)
```

Switch the mod on (Mods page) and start the game: a person stands in front of you; walk up and press A.

## Writing scripts in Studio

The **Scripts** panel (a tab beside the level view) lists the open mod's scripts, edits them, has templates and the API
reference, and a **Studio NPCs** tab that places townspeople with walking routes from the level view.

- Saving a script while the game runs reloads all scripts within half a second.
- Errors go to the game's log (`[lua]` lines) and never stop the game.
- The console: a file `lua_cmd` in the game folder runs one command per line (`help`, `npcs`, `where`, your own
  `cmd.add` ones); the answer goes to `lua_out.txt` beside it.

## Good to know

- Each mod has its own globals; `storage.set/get` keeps values in your save.
- `game.level()` (Z-A) says which map you are in; `game.menu_up()` whether a game menu is open.
- Online play: `net`, `chat` and `players` work on community servers with the shared world on.
