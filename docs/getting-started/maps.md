# Maps and the Room Builder

Make a new room (or a whole outdoor map) behind a door in the game - your own model, its collision, people, items, wild
Pokemon, light and sky.

## 1. Make the model

Any 3D program that exports **glTF / GLB** (Blender is fine). Metres, Y up. One material per surface; a base colour
picture (PNG) or colour each. Keep the floor at y = 0 near where the player comes in.

- Collision: a second GLB of simple shapes (or boxes in the room file); without it the player falls through.
- Light beams: name a material `lz_beam...` and it becomes a glowing see-through cone.
- Water: a material named `water` (or `water_<kind>`) becomes the game's water.

No model handy? `tools/rooms/mkroom.py <dir>` makes a plain test room, `tools/rooms/mkshowcase.py <dir>` the Studio
Cafe (Z-A) with its room file `tools/rooms/cafe.json`.

## 2. Build the room

**Tools > Room Builder...** (a mod must be open).

1. **New room**: give the map a name (`t1_lz<name>` for Z-A, `ha_lz<name>` for Arceus).
2. **Model** and **Collision**: pick your GLB files.
3. **Door in**: where its door stands in the game (Z-A: a door scene and position - Hotel Z's lobby by default;
   Arceus: an area and a position, e.g. in Jubilife Village) and where you come out inside (**Way out**).
4. Optional sections: settings (name, music, time of day, outdoor), people with lines, item balls, wild Pokemon,
   props, light (brightness, tint, baked light), fog, **Own sky**, moving parts.
   **In the open world** puts item balls (Z-A) or item spots and other placements (Arceus) in the game's own maps.
5. **Save**, then **Build into the mod**. The status line says what was made.

The room file is saved in `mods/<mod>/rooms/<name>.json` - you can edit it by hand too, and build it from the command
line: `legends-studio-cli --mod mods/<mod>/romfs <romfs> room <file>.json`.

## 3. Play

Switch the mod on (Mods page) and walk through the door. A save that is past the opening of the story is best (early
saves block doors). In Z-A a minimap of the room is drawn while you are inside it.

If you remove the mod later, a save made inside its map still loads (Z-A): you stand outside its door.

## Limits

- Arceus: the save screen doesn't show the room's place name; NPC pathing uses a generated navmesh (simple).
- A picture sky doesn't follow the time of day unless the room says so (see `docs/interiors.md`, "A sky of its own").
- Very big maps: see "Big maps" in `docs/interiors.md` (tiles, budgets).
