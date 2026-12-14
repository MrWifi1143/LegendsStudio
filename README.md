# Legends Studio

A mod editor for the PC recompilations of **Pokémon Legends: Arceus** and **Pokémon Legends: Z-A**
(LZ&A Recomp). The goal is a Creation Kit / Hammer-style editor where maps, behaviour and characters can be
changed without hand-editing binary files. Changes are saved as mods in the recomps' LayeredFS layout
(`mods/<name>/romfs/<game path>`), so the game files are never modified.

> **No game files are included.** The editor reads your own extracted RomFS (the same files the recomps use) and
> writes only into a mod folder.

## Getting started

New here? **[docs/getting-started/](docs/getting-started/README.md)** has a short page per tool: maps and the Room Builder,
outfits, quests, texture packs, Lua mods, game UI. Mods made with Studio's builders need the recomps with the modding
runtime: **PL:A Recomp 1.5.0** (Legends: Arceus) and **PL:Z-A Recomp 1.4.0** (Legends: Z-A) or newer - they run the
scripts, the quest library, and merge the files several mods change.

## Status (v0.50, alpha)

| | Legends: Z-A | Legends: Arceus |
|---|---|---|
| **Setup guide** | at the first start (and File > Setup guide): where to get the recomps (GitHub / GitLab releases) and what dumps are needed, then the recomps found on this computer - Windows release folders, Linux release folders and AppImages (their data in `~/.local/share/zarecomp`), source checkouts - each item OK or missing: the recomp, its game files, its Oodle decoder (checked by starting it), its mods folder; pick another or browse | the same (`~/.local/share/plarecomp`) |
| Files | the Trinity file system (`data.trpfd` / `data.trpfs` / TRPAK): all 238,546 files, from an extracted `romfs` folder or read in place from the recomp's `extracted/romfs.bin` | loose `bin/...` files and every `.gfpak` entry (a `romfs` folder or `romfs.bin`) |
| Compression | stored / zlib / LZ4 built in; **Oodle by your own recomp** running the game's decoder (`--oodle-server`, no window, no game started): nothing proprietary is shipped | same (Oodle packs through the Arceus recomp) |
| File names | from the game's files and code, its scene naming rules and scene references (about 17,000 names, 1,232 scenes); Tools > Load hash list adds community lists | from the game's files (about 30,000) |
| **Level editor** | Trinity scenes (`.trscn`): objects, model instancers (`.trins`), object templates (`.trsot`), sub-scenes as layers. Open Lumiose's `field_0` scene for the whole city (78,000 objects) or any interior | areas (`ha_area00` Jubilife ...): the terrain (heightfield), its trees, and the placed props (`bg_parts`) |
| **Levels by name** | the Open dialog and Files' "Levels" list every level by its in-game name (Lumiose City, Hotel Z, Wild Zone 12, Hyperspace Lumiose, the boss arenas by their Pokémon...), grouped, with its file path beside it | the areas by name (Obsidian Fieldlands ...) and their sub-areas by the places inside them |
| Edit and save | select (click), move / rotate / scale with the gizmo or the Properties panel; Level > Save into the mod. Verified in game: lamps raised across Lumiose float | the same; the mod gets the edited packs. Verified in game: Jubilife's water wheel, bridge and houses raised |
| **Add / copy / delete objects** | select an object: **Copy** (Ctrl+C) and **Paste** (Ctrl+V: a copy where the mouse points - paste as many as you like), Delete (Del); right-click: the same, or or **Add a model here** (any of the game's models, where you clicked); the scene is rewritten (every scene of the game reads back identical through the writer). Verified in game: a chair and a stuffed toy added to Room 201, its doll moved by a copy | Duplicate and Delete the area's props; Add places a copy of a model the area already uses. Verified in game: Jubilife's props all deleted, all copied, a water wheel added |
| Tables | Z-A ships FlatBuffers schemas (`.bfbs`) beside its tables: every field by name (encounters, items, Pokémon, the player's movement...), values edited in place | Arceus ships none: the editor's own for the game-data tables, every field by name and edited in place - species (base stats, types, abilities, EV yield, catch rate, items, dex numbers...), all 851 moves (power, accuracy, PP, effects, the Agile / Strong style values), evolutions, level-up learnsets, shops, the move tutor and the 377 trainers (their teams). Worked out from the files and checked against known values (Pikachu 35/55/40/50/50/90; Arceus's rebalanced moves: Thunderbolt 80); all 1,233 files read and written back identical. Unknown fields show as f<id>; ids (species, moves, items, abilities, types) shown with their names. A value the file leaves at its default (a move's priority 0, a species without a second item) can be typed in too: the table is rebuilt - checked in the game: rebuilt species and move tables load, the game runs normally. **Items** (item.dat, not FlatBuffers): an Items tab - every item by name, its price, Merit Point price, held effect, fling and natural gift power, pocket, bag stack, HP healed |
| **Animation editor** | any model with its skeleton (`.trskl`): the skinned mesh, its bones, a bone's weights as a heat map, every animation (`.tranm`) beside it played / scrubbed. Edit a bone's rest pose and an animation's rotation keys; Model > Save into the mod. Verified in game: the player's idle with a raised arm | the same; a Pokémon's animations are found inside its `.gfpak` (named from Z-A's naming, the rest by content) |
| **Model import / export** | export any model to glTF (`.glb` / `.gltf`: mesh, skeleton, skin weights, UVs, material names) for Blender; import glTF / GLB / OBJ over a model: every LOD rebuilt in the model's own vertex layout, skinned by bone name. Verified in game: a Blender mesh in place of a Lumiose street lamp | the same (the edited `.gfpak`). Verified in game: Galaxy Team's building replaced |
| **Textures** | the game's textures in the level and animation views (BNTX: BC1-BC7, unswizzled; materials' layer colours for the Pokémon; Arceus's terrain: its 7 layers by the splat map, the cliff triplanar; water by its colour), any texture exported as PNG, and **custom textures**: a PNG put in a texture's place in the mod (mipmaps made). Verified in game: a Lumiose street lamp re-textured. **Texture packs**: Tools > Export all textures (PNG + manifest), upscale or edit them, Tools > Compress a texture pack (GPU-ready `.dds`: BC7 colour, BC5 normals, BC4 masks, with mips); the recomp swaps them in | the same. Verified in game: Galaxy Team's building re-textured |
| **Outfit Builder** | **Tools > Outfit Builder**: new player clothes from the game's items - recoloured (the clothing's palette layers 1-4, a palette of the item's own), renamed, priced, sold in the boutiques that sell the base (or a lineup you name), owned from the start (a Legends Lua script the build writes), or with a **model of its own** (glTF / OBJ rigged to the player's skeleton, a PNG as its colour map: the look's own .ccdata and meshes). Nothing replaced. Checked in the game: bought in a boutique, in the Outfit screen, worn by both bodies, kept after save + restart (docs/outfits.md) | **Tools > Outfit Builder**: new player clothes from the game's items - recoloured (the item's three colour layers), renamed, priced, sold by the Clothier where the base is (or under any lineup flag), owned from the start (a Legends Lua script the build writes), or with a **model of its own** (glTF / OBJ rigged to the player's skeleton, a PNG as its colour map: a new model pack). Nothing replaced: added beside the game's. Checked in the game: bought at the Clothier, listed in the wardrobe, worn in the field by both bodies, kept after save + restart. CLI `outfits bases [slot]`, `outfits build <outfits.ini>` (docs/outfits.md) |
| **New maps and interiors** | **Tools > Room Builder** (or CLI `room <room.json>`): a new map from a glTF / OBJ model, entered through a door in any map (Hotel Z's lobby, a Lumiose wall...) - its collision (boxes, or a Havok mesh `.trcol` built from triangles), a generated navmesh (Recast -> Havok), its place name, music, time of day, weather, props, item balls, wild Pokémon, people with lines, a minimap picture, water, light baked into light maps of its own (our own path tracer), fog and an overcast sky, moving parts, the game's particle effects; big maps cut into tiles with drawing distances, the game's instancing and levels of detail, within the game's GPU buffer pool. Several room mods work together (the recomp merges their tables). Checked in the game, docs/interiors.md | **Tools > Room Builder** too (or CLI `room <room.json>` / `plainterior`): a new interior as a copy of the photo studio - the model, its Havok collision, a generated navmesh with stair ramps, water, the area and door rows, a place name; big maps in tiles, fog and an overcast sky (an env set of its own), moving parts, light beams, light baked into the AO maps, item spots in it and placements in the game's own areas. Checked in the game: in through a new door, walkable, out again, saved and restarted inside, two such mods together, fog, a turning fan, light beams, a room built from the Room Builder (docs/interiors.md, *Arceus interiors*) |
| **NPCs** | Lumiose's NPCs with every story chapter's NPC layer: each drawn with its look (the character's part models on its body's skeleton, standing in its idle, in its palette colours), listed in the NPCs panel; move them, change their look (any of the game's 2,141 NPC looks), see when they appear. **Show by story**: only the NPCs a story phase and time of day would show, and only those near the camera | the areas' NPCs (every story stage's placement), drawn as their characters (the character table's models, body, idle and colours), movable; shown by story stage too. Verified in game: Jubilife's NPCs moved |
| Shading | toon shading for characters and Pokémon (their shadow tone), sun and sky light, occlusion maps, a sky and distance haze; glowing effects (fire) added over the scene | the same |
| **Animation in levels** | NPCs and Pokémon near the camera play their idle animations | the same |
| **Pokémon** | every wild-zone and gimmick spawner (1,160) with its likeliest Pokémon standing there, from the spawner and encounter tables (species, levels, odds, when it's active); models from the game's resource catalog. **Edit what spawns**: species, form, levels and odds (species the game has no model for are refused). Verified in game: every Lumiose spawn turned into Ralts | every area's wild spawners (1,964) with their Pokémon, from the spawner and encounter tables; the species and levels editable |
| **Navmeshes** | the navigation meshes (Havok AI) of Lumiose, its interiors and battle areas, drawn over the level | each area's navmesh (two: people and larger agents) |
| **Dialogue / scripting** | what each NPC says, as rules: *when* (conditions: story phase, flags, work values, time of day...) -> *says* (lines). Edit the lines (any language), the conditions, add lines and rules; the talk data is rewritten with a schema worked out here, the message files get the new lines in every language | the NPCs' lines (from the talk tables), editable. Verified in game: Sho in Jubilife says the edited line |
| **Text** | any message file (`ik_message/...dat`) opens in the Inspector's Text tab: every line editable. Verified in game: the main menu's entries renamed | the same (`bin/message/...`) |
| **Game UI** | the Game UI panel (read-only): every interface layout in the game's archives and its panes - names, types, places, sizes - to name them in a UI mod (`ui/<layout>.ini`) or a script's `gameui.set` (the recomps' docs/lua-api.md) | the same |
| **Events** | the story's data (v0.24; editable v0.25 - each trigger, phase and quest under its Edit tree: kinds, targets, conditions, commands, numbers; Duplicate, Delete, New quest from this one; saved into the mod, undoable. Checked in the game: a story-stopper zone's trigger pointed at the opening event - walking into the zone played the opening cutscene): its 262 phases (what each waits for, what it does then), the 1,618 events the 5,750 triggers run - main story, requests, DLC, the rest - each with what starts it (when you talk to / walk into / win... and the conditions, in words), which phase and quest steps wait for it, and the 520 quests (their stages, rewards and triggers); any NPC's or zone's triggers by name. The level view's **Events** shows Lumiose's trigger zones (from placement_data_0.trscn: 774 zones, their places, shapes and when they're there), labelled with the event they start; click one for its triggers and its **position** (typed in, Enter: the zone moves - checked in the game: a zone moved 15 m, walking into the new spot starts its event, the old spot nothing). **Copy this zone...** makes a new zone like it (its shape, map and when it's there) under a new name wherever the camera looks, with copies of its triggers pointed at it (v0.33; checked in the game: a copied zone and trigger 13 m away played the opening cutscene; CLI `zaevents addzone <zone> <name> x y z`). Cutscene **timelines** (ik_demo/**.trtml) open in the Inspector's Timeline tab: each track's clips as bars over the frames (camera blue, animation green, fades grey, the rest orange), a clip's command, target and parameters, its start / end frames edited in place. Each event's **script** shows decompiled (Its script): Z-A's events are one Lua 5.4 chunk with hashed names - the editor reads Lua 5.4 bytecode itself, recovers if / else / loops, and names what it can from the hashes (all 1,713 events; 95% of classes, 64% of member uses; the framework's command library shown as Commands / Sound / Message). Its **Edit values** tab (v0.33) changes the script's values in place - numbers, strings, message labels, true / false - each one an undo step, saved with Ctrl+S into the mod's event_ik.blua (the chunk written back byte-identical otherwise; checked in the game: the opening cutscene's last warp turned to face the other way). A message label shows its line; **new** gives it a line of its own (both the female- and male-player versions copied, labelled after the event) and **text** changes what's said (v0.34; checked in the game: the rival's stopper line replaced). Its **Edit code** tab (v0.35) changes a method's code itself: the method as Lua (all 6,289 event methods compile back from it; 99.5% calling the same functions in the same order), Apply compiles it with Lua 5.4 (built in) into event_ik in place of the game's - names turned back into the game's hashed ids, the chunk's locals found again, a misspelt command refused - undoable, saved with Ctrl+S; beside it the framework functions the events call, to copy (checked in the game: a warp added after the rival's stopper line moves the player to the plaza). CLI `zalua code <event> <method>`, `zalua setcode <event> <method> <file.lua>`, `zalua codecheck`. **New event from this one...** (v0.40) makes an event of its own: the event's script copied under a new name - its class built at the end of event_ik's main function as Haxe builds one, the name added first to main.blua's event factory - optionally with copies of its triggers running the new one; then change its code and values like any other (checked in the game: a new event made from a story stopper, its line and a warp changed, ran from the stopper's trigger; the original unchanged). CLI `zalua newevent <event> <name>`. **Play in the level**: the event runs for real in the editor - the game's own framework (main.blua) and event (event_ik.blua) in the editor's Lua 5.4, with its characters made and placed (its own, by their look), walking and turning, the event camera, what's said (from the line's message file), fades and waits; the commands the editor can't show are counted in the bar (1,657 of the 1,713 events play to their end; checked in Lumiose with the rival's Ev_m02_0050). CLI `zaevrun <event>` prints what an event does. CLI `zalua <event> | list | stats | cmds | <event> ks | setk <event> <statement> <value> <new>`. Japanese names in the game's data display (a system Japanese font merged into the UI's) | the story in order (the prologue on Prelude Beach, then each chapter), the requests and the rest: where and when each event starts (its trigger zone, the story phase), what it leads to (the next events, warps into other areas, doors), and its **script**, decompiled from the game's Lua bytecode, with what everyone says beside each line. The level view's **Events** shows the trigger zones and the paths. **Play in the level**: the event's script runs for real in the editor (Lua 5.3), characters placed, walking and talking, the event camera, fades; then Next for the following event. An NPC's panel lists the events it's in, each with Play. **Editing**: a trigger's start (its kind, zone / NPC), conditions and what it does; a script's values (positions, waits, who appears, which line is said) and its dialogue text, saved into the mod |
| **Play / Play here** | the toolbar's **Play** starts the game from the recomp's folder with the mod (everything saved first; the recomp's own settings untouched); right-click a spot > **Play here** starts the game in that level at that spot, whichever level your save is in (with NPCs by story on: at that story point). Verified: Room 201, the player moved across the room; in Lumiose (with the LZA recomp's warp fix of 2026-11-11 - it took a townsperson's body for the player's before), the player put from a street at the Pokémon Center's counter | the same. Verified: Jubilife, the player put beside the water wheel |
| Mods | `mods/<name>/romfs`: the loose files plus `arc/data.trpfd` (the modded files removed) and `arc/data.trpfs.bpatch` (their pack entries renamed: Z-A loads whole packs). The game's own files are never changed; a file's **Back to the game's file** (Inspector) drops the mod's copy | the edited files, or whole `.gfpak` packs with the edited entries |

**Items and placements in the open world**: Z-A item balls anywhere (`itemadd`, or the Room Builder's *In the open world*); Arceus item spots (`plaitem`, or the Room
Builder's *In the open world*) and any other placement kind - Apricorn trees and ore, wisps, Unown, emitters... (`plaplace`):
docs/interiors.md. Item spots can give items none of the game's item objects give (a new object and its registry row) and go
in areas without spots of their own (Jubilife). Checked in the game: a Master Ball picked up in a Lumiose square, an Iron Chunk
in the Obsidian Fieldlands, a Poke Ball from a new item object in Jubilife, a copied Apricorn tree.

Planned next: more of Z-A's event commands in Play in the level (animations, effects, the player's own look); draw distances / levels of detail for Arceus big maps (no settings found).

### The window
The toolbar switches game, picks the mod to save into (or makes one), saves everything (Ctrl+S) and opens the
editors; the status bar shows what's open and what's unsaved. Files filters by kind (scenes, models, textures,
animations, tables); double-click a scene or a model to open it. Home (File > Home) checks the setup and lists where to
start. File > Settings > Interface sets the size and the theme (dark / light / classic).

### Controls
Help > Controls (F1, or the "?" in each view) lists them all. Level view: left click selects, right-drag looks,
hold right + W A S D / Q E flies (Shift faster), middle-drag pans, the wheel zooms, right click opens an object's menu,
W / E / R pick move / rotate / scale, F frames, Ctrl+C / Ctrl+V copy and paste (where the mouse points), Del deletes. Everywhere: Ctrl+S saves into the mod, Ctrl+Z undoes (placements, poses, keys, colours,
table values, and custom textures / imports already written into the mod), Ctrl+Y or Ctrl+Shift+Z redoes. Animation view: drag orbits, wheel zooms, click a bone's dot to select it.

### Using the level editor
Level > Open scene (Z-A) / Open area (Arceus). In the view: right-drag looks, WASD (with the right button) flies,
middle-drag pans, the wheel zooms, F frames the selection. Click an object, then W / E / R for move / rotate /
scale. Right-click an object (without dragging) for its menu: frame it, move / rotate /
scale, **Copy** / **Paste** (Ctrl+C / Ctrl+V: the copy goes where the mouse points, selected for the gizmo; Paste here in the right-click menu), **Delete** (Del), **Add a model
here** (pick one of the game's models: it stands where you right-clicked; Z-A adds the model alone, no collision;
Arceus adds a copy of one the area already places), its model's **Textures** (each with a preview, Export PNG and
Replace with PNG), edit the model, export it to glTF or import a model over it. Adding, copying and deleting are undone
like the rest (Ctrl+Z). "See inside" hides walls facing away (rooms seen from outside), "Helper meshes" shows shadow casters and
occluders. Objects lists everything (and the scene's layers), Properties edits the numbers. Level > Save into the
mod writes what changed; pick the mod on the recomp's start screen to play it.

### Playing a mod from the editor
**Play** (toolbar, or Level > Play) saves everything into the mod and starts the game: the recomp in File > Settings'
"recomp folder", with the open mod for that run only (its start screen's choice stays as it was). The mod has to be in
that recomp's `mods/` folder (point File > Settings' mods folder there). **Play here** (right-click a spot in the level,
or Level > Play here for where the camera looks) also puts the player at that spot once the level has loaded.
**Arceus: any area** - wherever your save is, the game first changes to the open area (its own map change, as the
triggers' map_change does it: an interior, Jubilife, the Fieldlands...), then puts you at the spot. Checked: a save in
Jubilife played into the Obsidian Fieldlands, the Crimson Mirelands and Galaxy HQ. **Z-A: any level too** - the
editor sets the Play save copy's place (the level and the spot it's saved at) to the open level and the spot, so the
game loads straight into it: Z-A's save is read and written by the editor itself (formats/za_save: the game's
"SwishCrypto" save format; an untouched save is written back byte for byte). Checked in the game: a save in Lumiose
started in Hotel Z's lobby. CLI `zasave <save_0/main> [place <level> x y z yaw]` shows or sets a save's place.
**Your save is never touched**: each Play runs on a fresh copy of it (in the editor's settings folder,
play-save-pla / play-save-za), so nothing done in a test is kept. With no save at all the game starts a new one.
Needs a recomp from 2026-10-24 on (LegendsZA 8f1cada; LegendsA 41cfb00 for other areas: `LARECOMP_WARP_AREA`).

**Play here at a story point**: with the level view's **NPCs by story** on, Play here (the right-click menu's "Play here
(story 80000)" / "(phase 80000)", or Level > Play here at story 80000) also sets the game's story to the filter's value -
Arceus's WPHA_STORY, Z-A's story phase: the number the slider shows - so the game shows the NPCs, lines and events you
were looking at. Arceus applies it at the map change into the open area (the area is always passed along with a story);
it all happens on the save copy, so your own progress stays as it is. With the filter off, Play here is as above. Needs
a recomp build that reads `LARECOMP_STORY`: LegendsA 0.5.1 / LegendsZA 0.4.0 or newer. Arceus also gets the story's
**flags** as of that point: every phase before it, in number order, its flags set and cleared (menus, warps, requests
unlocked...), so the game is as if played that far (LegendsA 0.5.2 on: `LARECOMP_FLAGS_FILE`). Verified at story 80000:
392 flags, the request menu enabled. **Z-A gets the same** (v0.46), written into the Play save copy: the story phase
(SYS_WORK_PHASE, and the DLC's), the flags the phases before it wait on and set, the works they set and the quests'
progress - the story filter's own state for that point (900 values at phase 100000) - so the game itself is at that
point, not only its spawn conditions. Checked in the game: a save at phase 30600 started at 100000 (the recomp's log:
"story phase 100000"), in Lumiose at the spot. The level's spawn conditions see the phase too (the same spot in Lumiose
an empty training yard at phase 10350, a Pokemon Center with its nurse at 100000). CLI `storydiff <scene> <phase a>
<phase b> [night]` lists the NPCs one phase shows and the other doesn't; `zasave <save> get <flag or work>` reads a
save's value.

### Events (Arceus)
The **Events** panel lists the game's events: **Story** in order (numbered by the story phase each belongs to - the
prologue starts with ev_main_000040, waking up on Prelude Beach, part of Jubilife Village's area ha_area00),
**Requests**, the rest, or **This level's**. Pick one to see when it starts (described from its trigger: "When you
enter pos_area00_001 (WPHA_STORY 200): runs Ev_main_000200"), what it leads to (events the game runs after it, warps
into other areas with an Open button, doors, the story's next) and its script: the game's commands one per line
(FieldObjectCommand.FObjMove, CameraCommand.EvCameraMove, MessageCommand.ChrMsg...) with the line said beside each
message. The level view's **Events** switch draws the trigger zones (orange: the story's) with the event each starts,
and the paths characters walk; click a zone for its events.

**Play in the level** runs the event's script (its bytecode, in an embedded Lua 5.3) in the level view: the characters
it names are the level's own or ones it creates (NPCs by their character, Pokemon by species), placed, walking, shown
and hidden; the view follows the event camera; each line said shows in a box (Next, or Auto lines); fades darken the
view. The bar pauses, stops (everything back as it was - nothing is saved), changes the speed, lists the commands the
editor doesn't act on, and at the end offers the next event. Select an NPC: its panel lists the events it's in, each
with Play.

**Editing events.** Under each trigger in **Starts**, *Edit this trigger*: what starts it (you enter a zone, talk to
someone, another event has run...) and where (the zone pos_area00_012, the NPC area00_npc_g025, the script), its
conditions (a work such as WPHA_STORY, the story phase, and its range) and what it does (the script it runs, the line
said, the flag set...). The script's **Edit values** tab lists the event's statements with each value in place as a
field: a character's position and turn, a camera's eye and target, a wait's frames, a model or NPC id, the message
label said (hover: its text; *text* changes what's said). Everything is undoable and goes into the mod with Ctrl+S
(the scripts' bytecode written back; the trigger files with longer strings appended, the rest as it was). Checked in
the game: a zone trigger made to say another line, a trigger moved onto another zone and kind (the archery
minigame's offer at the village gate), a script's line changed.

**Story phases.** The story's progress is the work WPHA_STORY, driven by the phase table
(bin/event/event_progress/phase/phase_progress_table_story.bin): the Events panel's **Story phases** lists it, and each
story event shows its phase. A phase has a number, a condition (usually the END flag of its event, set as that event
starts) and actions run when it moves on (flags, items, the time of day, requests). How the game uses it (worked out in
game): the phases are taken in **number order**; whenever a flag is set the game checks the current phase and, if its
condition holds, runs its actions and moves the story to the next number, one phase per check. So renumbering phases
reorders the story, and moving the ones in between past a later phase makes the story jump. Checked in the game: with
phases 11600 - 12600 renumbered past 12800, a save at phase 10000 went straight to 12800 and the gate opened
(Ev_main_012800: "You're ..., correct? I was informed you'd be passing through.").

**Names.** The trigger and phase kinds are hashed (FNV-1a 64) in the files; about 125 of them were found by hashing the
words of the game's own strings (pos_enter, npc_talk, flag_set, quest_progress_set, call_trainer_battle, time_change,
sound_event_post...), shown as tooltips; the rest are labelled from what they do. The conditions' comparisons are
equal, not_equal, greater_than_equal, less_than_equal and between.

**Scripts** (both games; the panel next to Level): the open mod's Lua scripts (`mods/<name>/lua/*.lua`). Each one in
an editor; **Create** makes a new one from a template (empty, walking townspeople, talk, console command); the **API**
tab has the whole mod API at hand. The recomp loads the scripts with the mod: **Play** runs them, and saving a script
while the game runs reloads it in the game. Scripts can make new characters the game itself creates and walk them,
react to the player (talk, near, buttons), set timers, add console commands and show notices (the recomp's
docs/lua-api.md).

**Quest Builder** (both games; Level > Quest Builder, beside Scripts): a quest as a form, no code. Make one (**New
quest**: its giver where the level view's camera looks), then fill it in:
1. **The giver** - a new character placed in the level (**At the camera**; name, look, facing) or one of the mod's own
   townspeople by name - and what they say: offering it, accepted, not now, while it's on, handing it in, afterwards
   (one row per page of talk).
2. **Steps**, from templates: talk to someone, go to a place (a radius, drawn in the level), find things at spots (they
   sparkle in the game), catch a species, show a character a species, bring items, win a battle (Arceus), wait for night
   or day (Z-A), wait a while. Each has the objective the game shows and what is said when it's done. **Characters**:
   the quest's own people for its steps.
3. **Rewards** (items, Pokemon into the boxes, money in Arceus) and **what it needs first** (a story point, other
   quests done).
4. **Save** writes it into the mod (`lua/quests/<id>.lua`, its source `<id>.json` and the loader `lua/quests.lua`);
   **Play here** starts the game with the mod in front of the giver.

In the game (the recomp's Legends Lua quest library, built into its plugin): a **!** over the giver, the offer window
(**Accept** / **Not now**), a tracker at the top right with the objective and a marker over where to go, progress kept
per save, a **?** to hand it in, the rewards, and a journal (J, or R + d-pad down) with the quests on and done. Arceus:
**the game's request list** can list it too (a request entry of its own, its progress set as the quest goes). Checked
in both games end to end (2026-11-19): the design and its limits are in docs/quests.md.

**The Add menu** (the menu bar's Add: where the camera looks; or right-click a spot > Add here):
- **NPC** - Arceus: a villager standing there at every story stage, with a name of its own (area00_npc_new_1). Its look:
  the NPC panel's **Character** (any character this area's NPCs have). Who it is: the NPC panel's **Name** - any name in
  the game's name list, or a new one (*Name it*); without one it has its character's (a new villager's: "???"). What
  it says: **Talk event**. Z-A: a **new townsperson** there, looking like the nearest NPC: the game makes it at run time
  (Legends Lua, the recomp's docs/lua-api.md) from the mod's `lua/studio_npcs.lua`, when the player comes near. The
  level view marks it (a blue dot and its name). The **Scripts** panel's *Studio NPCs* tab names it, turns it, changes
  its look and gives it a walk route (points where the camera looks; walked in a loop). A scene copy can't do this:
  one NPC per spawner name, and a copy under a new name never spawns (docs/za-events-research.md, section 8).
- **Talk event** (an NPC selected) - talking to it says a new line; the NPC panel lists its talk events, each line
  editable there, each trigger editable (run an event instead, a condition...).
- **Trigger zone** - a 3 m zone there and a trigger: walking in shows a new line (the Events panel shows the zone, its
  trigger and its line, all editable).
- **Pokemon spawner** - a copy of the nearest wild spawner, moved there (what it spawns: its panel). Checked in the
  game: a Snorlax spawner copied into the Obsidian Fieldlands next to the Bidoof meadow - the Snorlax stood there.
- **Model** - a prop / building there (the model picker).
Everything is one undo step. Checked in the game: an added NPC with Laventon's look saying its new line, an added zone
showing its line when walked into. (Its name prompt still shows the copied villager's name.)

**Quests (requests).** The **Quests** panel lists the main missions and the requests (bin/event/event_progress/
quest_list_main / _sub.bin): each one's title, client, description and stages - a progress value each (1 open, then its
steps 10, 20..., 255 done) with the objective the request list shows, its rewards and its map marker - all editable,
and the triggers that start, move and complete it. **New request from this one**: a copy under a name and number of its
own, every text its own line, opening at once. Then select an NPC in the level and **Start it** / **Step 10 -> 20** /
**Complete it**: each a trigger the editor builds (talking to the NPC at that progress says a new line and moves the
request), written into trigger_global.bin. Checked in the game: a new NPC, talked to, started a new request ("The
Editor's First Request" in the request tracker, with its own objective), and talked to again completed it.
(The game has room for only its own 151 trigger files - a 152nd crashed it at boot - so built triggers go into
trigger_global.bin, grown. Requests open only once the story allows them: before phase 12000 the request menu is off.)

**NPC walk routes.** Select an NPC > NPC panel **Walk route...** (or Add > Walk route): click points in the level
(with the level view's Navmesh on they snap onto the walkable surface), then **Done**. The editor makes an event that
walks the NPC through them - written as Lua and compiled by the editor's own Lua 5.3 into the game's bytecode (a copy of
a story event, its Body replaced: FObjMove + FObjMoveWait per point) - and a trigger: talking to the NPC runs it. The
game's navigator finds the way between the points over the navmesh. Checked in the game: a new villager walked to the
gate, across, and back. **You follow** (on by default): a real-time event, as the intro's walk to Jubilife with Laventon
(Ev_main_001225) - started by call_real_time_event, you keep control and follow; the NPC waits for you to catch up
(RTEvMovePointWait) and calls you back if you stray (Laventon's lines, for now). Checked in the game: the player walked
behind the new villager the whole way. Off: a cutscene. With You follow, each point can have a **line on the way**: said as the NPC sets off
for it, an auto-advancing bubble while it walks on (ChrMsgAuto, as Laventon talks on the way into Jubilife) - in a speech
bubble, a dark box or a shout; and the **come-back lines** (what it calls if you stray) are none, the intro's, or your
own. Checked in the game: lines said on the way while following, and no come-back lines when straying (none).
**Name boxes**: an Arceus line's speaker name is a tag in the line itself ([VAR 0114 n]: line n of common/namelist), so
the editor ends every new line an NPC says with its name's (its npc.bin name, else its character's) - and changing the
NPC's Name changes its talk and walk lines' tags too. Checked in the game: the gate guard's walk lines say "Ress", a
renamed villager's "Newcomer". (In Arceus, bin/field/param/placement/<area>/path/path.bin's paths are only Pokemon spawners'
routes - no NPC uses one - so NPCs walk in events, as the game's own do.)

**Removing things** (Arceus; each a button beside the thing, clicked twice; Undo puts it back): an NPC (the NPC panel's
**Delete this NPC**, or Del in the level: every story stage's placement of it - the panel says how many of the game's
events name it), a trigger (**Delete this trigger** under Edit this trigger, in the Events, zone and NPC panels), a
trigger zone (**Delete this zone and its triggers**), a story phase (**Delete this phase**: the story goes from the one
before straight to the one after) and a request (the Quests panel's **Delete this request**). The entry is taken out of
its file's list in place (the later entries' offsets moved down a slot); the rest of the file is the game's as it was.
CLI: `npcrm`, `questrm`, `events rmtrigger / rmzone / rmphase`. Checked in the game: Jubilife's gate guard, a request,
a zone, its trigger and a story phase removed together - the guard gone, the game fine.

**New events.** Everything is made from a copy, then changed:
- **An NPC**: select one in the level, Ctrl+C, point the mouse where it should stand, Ctrl+V. The copy gets a name of its own ("..._copy") and stands a
  metre over at each of its story stages; move it with the gizmo.
- **A trigger**: *Edit this trigger* > **Duplicate this trigger**, then change what starts it (talk to your NPC, a
  zone), when (the story phase) and what it does.
- **A script**: **New event from this one** (beside Play): a copy under a new name, registered with the game's list of
  scripts (script_id_record_release.bin); change its values in Edit values. A trigger runs it by its class name
  (Ev_mod_0001).
- **A line**: in Edit values, **new** beside a message label makes a line of its own (a copy of that one, in the same
  file), then **text** changes what's said.
- **A story phase**: **Duplicate this phase**, numbered just after the original.
The game's files are grown, not rewritten: their own entries stay byte for byte as they were, and the copies are
added in front (fb/grow). Checked in the game: a copied Ress beside the gate, a talk trigger for him at the save's
phase, running a new script (a copy of Ev_main_012610) whose first line was a brand new one: "Psst! I'm the new guard.
Legends Studio put me here, and this whole event too."

**Script editor.** The script's **Edit code** tab: a method of the event (Body first, PreBody...) written as Lua 5.3
and compiled by the editor's own Lua into the game's bytecode, in place of the method's (Apply; undoable; Play in the
level runs it; Ctrl+S saves it with the mod). The source is the method's body: `self` (or `a0`) is the event,
`H("name")` hashes a name (an NPC, a message label - what the game's code writes as
`_FnvHash.FnvHash_Impl_._new(FnvHash64.new("name"))`), the commands are `r20.<Class>.<Command>(...)`
(`r20.FieldObjectCommand.FObjMove(H("area00_npc_doctor"), 545, 455.5, 60.2, false)`, `r20.MessageCommand.ChrMsgAuto(who,
H("msg_..."), 90)`), `_G` and `coroutine` are there, and a Body ends with `return 0`. Until you write one, the box shows
what the method does now as comments (a starter). **Commands in this script** lists what the script's chunk defines,
with each one's parameter count; click one to copy its call. Each script carries only the commands it uses (Haxe
leaves the rest out), so a script can only call those: make the event from one that uses what you need (ev_main_001225,
the walk to Jubilife, has FObjMove, ChrMsgAuto and the real-time commands). A compile error is shown under the box with
the source's own line. The sources are kept beside the mod's romfs, in `<mod>/legends-studio/scripts/<script>.<method>.lua`,
and shown again when the mod is opened. The CLI does the same: `events setcode <script> <method> <file.lua>` and
`events commands <script>`. A game's own method opens as source made from its bytecode (`lua_editable`: registers as locals, `H()` for name hashes, loops as while; what the editor can't express is marked `-- !!`; the chunk's other packages - r21's PlannerCommandUtility (plc_ChrMsg...) - are reachable too: 99.8% of the game's Body / PreBody methods convert and compile back to the same command calls), so it can be changed in place; CLI `editable` / `roundtrip` show and check that conversion. Calls to a command the script's chunk doesn't have are refused at Apply, with the line (each chunk only carries the commands its own code uses). Checked in the game: a Body written in the editor - the gate guard walking over and saying a new line through PlannerCommandUtility - ran when entering its zone.

Known limits: values the scripts compute (not written as constants) aren't fields; the speaker / player placeholders in
lines stay as the game's codes; things can be added (copies) but not removed yet - a copy you don't want, edit it out
(another name, an impossible condition) or remove the mod's file; a line typed from scratch shows no speaker name
unless its text keeps the [VAR BD06 0000] tag of the line it was made from.

### Cutscenes (Arceus)
Each cutscene's sequence, bin/demo/sequence/<demo>.bseq (an event's **Cutscene d110** button opens it), shows in the
Inspector's **Cutscene** tab (v0.43): its tracks as rows over the frames - the camera, the models and characters, the
effects, the sounds - and every command in frame order; pick one to change when it happens (start / end frame) and its
values: a model's or effect's path, a position, rotation or scale, a sound's name, numbers. **Copy it** puts a copy of a
command just after it (another sound, effect or camera cut, then change it), **Copy its track** copies a whole track as
a new one (a second model or character like it, then change what and where), **Delete it** takes one out (v0.44;
checked in the game: the title logo's command copied and the original deleted - the logo shows from the copy; deleted
alone, it's gone). The format ("SESD": a table
of command types and their sizes, then fixed-size commands - start, end, track, type, data) is the editor's own
reading; every size is fixed, so edits stay in place. Checked in the game: the title screen's background model
swapped for its post-game one shows. CLI `bseq <path | all>`, `bseqset <path> <command> <value #> <value> | frames <start> <end>`.

### Using the animation editor
Select a `.trmdl` in Files (the Pokémon are `ik_pokemon/data/pmXXXX/...` in Z-A and `bin/pokemon/pmXXXX/...` in
Arceus) and press **Open in animation editor**. Drag to orbit, the wheel zooms; click a bone (in the view or the
Bones tree) to see its weights in red. Pick an animation, play / pause / scrub it, change its speed. The Bone panel
edits the rest pose (translation, rotation, scale) and the rotation key at the current frame; Model > Save skeleton /
animations into the mod writes them.

### NPCs and dialogue
Open a level (Z-A: Lumiose's `field_0`, which brings the NPC layers of every chapter - the first chapter's shown, the
others in Objects > layers; Arceus: an area). The **NPCs** panel lists them (filter by name or look); click one, or an
NPC in the view, and the **NPC** panel shows it: when it appears, its look (Z-A: pick any of the game's NPC looks),
and its dialogue. In Z-A the dialogue is a list of rules: each rule's conditions (click one to change its condition,
operator and values; "+ and" for presets: always, a flag set or not, a story phase range, day / night...) and the
lines it says (edit the text in any language, "+ line" for a new one, "+ Add a rule" for a new rule). Move NPCs with
the gizmo like any object. Ctrl+S saves the NPC tables, the talk data and the text into the mod.

**The story point**: the level toolbar's second row. Tick "Story point" (v0.41: it was "NPCs by story") and the whole
level is shown as it is at that moment of the story - its NPCs and Pokemon, and in the Events overlay only the trigger
zones that are there then and whose triggers can fire then, each labelled with what it starts then; the Events panel's
"at the story point" lists only the events that can start then. Pick the story point from its list (v0.37): every
point the story goes through, each with what you're doing then - the quest / request and its objective ("10350 Escape
from the Battle Zone!: Head to the safe spot...", "11600 In an Unfamiliar Land: Head to the Survey Corps quarters...")
and the event it waits for; Z-A's DLC story follows the main story's end ("DLC 10200 Hyperspace Lumiose Survey No. 1:
...", v0.42: its own phase, SYS_WORK_DLC_PHASE, with its flags and quests). Type to search it (an event, a quest, a place, a flag), step with the arrows, or type the
number itself. Then day or night (Z-A): only the NPCs the game would place then are drawn. Besides the story value it follows what the story has done by
then (v0.39): the event-end flags and the flags and works the story's phases set, Z-A's main-quest steps, each NPC
variant's own comparison (Arceus: "= 1220" only then, "<=", "between"); side quests and requests count as not taken
yet, so a quest's later-stage NPCs stay hidden. What only an event script sets can't be known and counts as met. Z-A's
chapter layers follow the phase. "NPCs within X m" draws only the NPCs near the camera (0: any distance),
which keeps a crowded Lumiose quick and readable.

**Pokémon**: the NPCs panel's "Pokemon" switch lists the level's Pokémon spawners; each shows its likeliest Pokémon in
the level, and selecting one shows everything it spawns (species, levels, odds) and when it's active. Change any row's
species, form, levels or odds there (undoable): Z-A's encounter entries are shared, so the panel says how many spawners
use the one you change. Only species the game has models for are offered (Z-A has no Snorlax, for one: its loading
would wait for it forever).

### Terrain (Arceus)
Tick **Sculpt** in the level toolbar and paint the ground with the left mouse button: **Raise**, **Lower**, **Smooth**
or **Flatten** (to the height where the stroke began), with a radius and a strength. Each stroke is one undo step. Ctrl+S
writes the changed chunks into the mod - all three copies the game keeps of the ground: its heightfield (`.trhf`, what
you walk on), its height map (what's drawn) and its normal map (its lighting, worked out again from the new slopes).
Checked in game: the player walks on the new hill. The CLI has `terrainbump <area> <x> <z> <radius> <metres> [mode]`.
**Paint** (the same tool's last mode, v0.38) brushes a ground layer over the terrain - the area's own: cliff, grasses,
sands, gravels (Alt+click picks the one under the mouse); the others fade to make room. It edits each chunk's splat map
(`<chunk>_splat_alpha.bntx`: BC7, two layers of four weights), re-encoding only the blocks it touches with the editor's
own BC7 encoder (modes 5 / 6 / 7: within about 1 of the game's values on average). Checked in game: a sand disc where
the grass was, the grass blades gone with it. CLI `terrainpaint <area> <x> <z> <radius> <layer> [strength]`.

### Navmeshes
The level toolbar's **Navmesh** draws the game's navigation mesh over the level: where characters and Pokémon can walk
(green low, blue high; dark red edges where the walkable ground ends). The combo beside it picks the file (the level's
own first) and, in Arceus, the mesh (people / larger agents). Read with formats/navmesh (Havok 2020 tagfiles).

### Textures
The views draw the game's textures (the level toolbar's and the animation editor's "Textures" switch them off). Select
a `.bntx` in Files (toolbar > Textures lists them) to see it, or open a model and use the **Materials** panel: every
material's textures with **Export PNG...** and **Replace with PNG...**. A replaced texture goes into the mod and shows in
the views at once; the game loads it like its own. The Materials panel also edits a material's colours (the Pokémon's
layer colours, for example), saved with Ctrl+S.

### Importing a model
1. Select the model to replace and press **Export to glTF...** (a `.glb`): it opens in Blender with its armature,
   weights, UVs, material slots and textures (the Pokémon's layer colours baked in).
2. Edit it, or make a new mesh: keep the armature and vertex groups (bone names) for skinned models, and use the
   model's material names (each mesh part uses the game's material of that name, textures included).
3. Export a `.glb` from Blender, select the same model in Legends Studio, **Import model...**, and import into the mod.
   Meshes named like the model's shapes replace them; other meshes go into its biggest shape; shapes nothing
   replaces are emptied (or kept, if you tick that). Every LOD gets the new mesh.

**Bones** (in the import window):
- *The game's skeleton*: the file's joints are matched to the game's bones by name.
- *Add new bones*: joints the game's skeleton doesn't have (a cape, an extra tail bone, a flag...) are added as new
  bones under their parent in the file. Skin your new mesh parts to them in Blender.
- *Its own skeleton*: a fully custom model. Every joint of the file becomes a new bone; the game's own bones stay,
  unused, because the game looks some of them up by name.

*Use the file's textures* puts the file's base colour pictures (PNG) into the materials' colour maps. The models stay in
their game's units (metres) and face +Z, like the exported ones.

### Importing an animation
Select the model and press **Import animation...** (or keep going after an import whose file has animations). Pick the
file's animation and what it replaces: the model's idles (*defaultwait01_loop*: what it plays while standing), every
motion, or a single motion. *Keep the motion's other bones* layers it over the game's own motion, for example a new tail
bone wagging while the body keeps its own idle. The file's bones are matched by name, and Blender's bone axes don't
matter. Gender variants (Arceus's female Bidoof, for example) are separate models, so import into each.

Limits: at most 256 palette slots per model (blend indices are bytes; the games use up to 205). New bones need the
motion layer file (`<set>_base.tracl`), which every Pokémon and character motion set has. Studio adds them to it. In Arceus, new bones hang from
"origin" and each motion carries the movement of the bone they follow, because Arceus doesn't pose a tracked new bone
from its own parent. Studio does this for you.

### Characters (NPC outfits)
A character is a body skeleton shared by every character on it, plus part models (clothes, face, hair). Select a part
(an outfit) and import onto it as above: Studio finds the body through the characters wearing it, so the export, the
weights and the animation editor use the body's bones, and *Add new bones* works on characters too:
- A part with a skeleton of its own (Arceus outfits with a "cloth" bone, Z-A clothes) takes the new bones into that
  skeleton. Its joints sit at a slice of the body's palette (Arceus outfits from 137, the Z-A collector's clothes from
  204), and its nodes hang from body bones by name. New bones there follow the bone they hang from (a cape on the
  spine moves with it).
- A part with no skeleton of its own puts new bones into the shared body, below the palette slots the other parts take.
  Z-A bodies have room (74 joints, the next part from 104 on). Arceus bodies don't (the faces start right after the body
  at 72), so in Arceus Studio gives the outfit a skeleton of its own instead (palette 137 on, the model names it) and a
  motion set of its own, copied from an outfit of the same kind and listed for every character wearing it (the game
  hangs at the title if an outfit's skeleton has no set listed). `partset <part> <like part>` does that step alone.
- An outfit's own motion set (Arceus `cc/motion/<kind>/<name>/`: its bones only, one looping motion) moves its new
  bones by themselves: *Import animation* into the target "part" (CLI `animimport <model> <file> <anim> part merge
  ownlength fps 60 loop`), e.g. a cape swaying while the character stands still.
- A fully custom character is a new mesh on the body's bones, with bones of its own added as above. The game's motions
  move it (`tools/rig/npcbody.py` makes a test robot).

New body bones get tracks in every motion of the characters' motion sets (all the sets of characters wearing that
part), so *Import animation* can move them, for example a tail wagging over the character's own idle.

Finding a Z-A outfit's body reads every character look once (about 30 s); the result is kept in the editor's folder
(`za_looks.txt`) until the game or the mod's look files change.

### New motion names
`legends-studio-cli --mod <mod>/romfs <romfs> motionadd <model.trmdl> <name> <file.glb> <animation> [like <motion>]
[play <state>]... [play-any <state>]... [merge]` adds a motion the game doesn't have: a new `.tranm` beside the model's
(or the character's) motions, an entry in `<set>_base.tracr` (a copy of *like*'s, default the idle), and with *play*
the state machine (`<set>_base.tracs`) states under that path play it instead (*play-any*: whatever they played).
`as <resource name part>` makes those resources play the new file under their own names (for characters that play
resources by name rather than through the states), and `motions=<set>_base.tracr` picks another set than the one found.
Z-A townspeople run two sets: their body type's base set (`ik_chara/motion_cc_base/<body>/ccNNNN_<type>/ccNNNN_00_base`,
e.g. cc0010_msl_m) and often a job set (`.../trNNNN_00_<job>/trNNNN_00_job`: their job's idle and moves); facility
people have a set of their own (the Pokemon Center lady: `df/tr0034_00_pclady_f/tr0034_00_base`). `readpacks all 0
motion_cc_base` lists them all. Pass the set with `motions=<set>.tracr` (motionadd) or give `motionstates` the .tracr.
`motionstates <model.trmdl | set.tracr> [filter]` lists the states, their motions, and the parameter routes into them, for example
`#0_def01_once_action02#` when `once_action_trigger` fires with `once_action_int == 2`. A script that sets those
parameters (Legends Lua `n:anim("once_action_int", 2)` then `n:trigger("once_action_trigger")`) plays the state, so
that is the way to play a new motion from Lua: put it on a once-action state (not tried in game yet).

`tools/rig/` has the Blender scripts that made the test assets (a new tail bone, a flapping or bent new bone, a fully
custom rigged creature with a texture and an idle, a cape or a tail with new bones for an outfit, a custom robot
character, test motions, and renders to compare against the game).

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
    legends-studio-cli --recomp <recomp folder> <romfs> tex <texture.bntx> out.png
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> texput <texture.bntx> in.png
    legends-studio-cli --recomp <recomp folder> --mod <mods>/<name>/romfs <romfs> import <model.trmdl> in.glb [scale] [keep]

## Setting up

The setup guide opens at the first start (File > Setup guide later): it links the recomps' releases, says which dumps
you need, finds the recomps already on the computer (release folders, AppImages, checkouts), checks each one's game
files and Oodle decoder, and fills in the settings below when you press Finish. The recomp's own setup leaves the game
files as `extracted/romfs.bin`: the editor reads that in place (no unpacking needed).

File > Settings:
- **Z-A romfs / Arceus romfs:** your own extracted games: a `romfs` folder, or the recomp's folder / its `extracted/`
  (its `romfs` folder or `romfs.bin` is found there).
- **Mods folders:** where mods are made, one per game. Use each recomp's `mods/` folder and pick the mod on the
  recomp's start screen to play it.
- **Recomp folders:** the folders you run the recomps from (they hold `extracted/` and `build/`). The editor starts
  the open game's recomp in a decoder-only mode in the background; it never starts the game, and leaves its log
  alone.

## Credits and references
- Lua 5.3.6 (MIT, third_party/lua): runs the event scripts.
- Lua 5.4.6 (MIT, third_party/lua54): its compiler, built in, for Z-A's event scripts (Edit code).

File formats were worked out from public community documentation; no code from GPL projects was copied.
References: pkNX (kwsch), gftool / Trinity Mod Loader (pkZukan), PokeDocs (pkZukan), Switch-Toolbox (KillzXGaming),
project-arceus. In `third_party`: Dear ImGui (MIT, docking branch), ImGuizmo (MIT), LZ4 (BSD-2), miniz (MIT), Recast 1.6.0
(zlib, recastnavigation: builds navigation meshes; its License.txt kept beside it), xatlas (MIT: the light maps' UV
atlas), bcdec (MIT / Unlicense: BC6H decoding).

This is an unofficial fan project, not affiliated with Nintendo, The Pokémon Company, Game Freak or Creatures.

## License

MIT (see LICENSE).
