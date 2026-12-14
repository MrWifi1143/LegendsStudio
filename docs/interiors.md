# New maps and interiors (Z-A, Arceus)

A new interior is a map of its own, entered through a door, as the game's own buildings are. Research, findings and
the limits: `testout/interiors/RESEARCH.md` in the workspace (not in this repo). The CLI does it in four steps
(`formats/interior.h`), all into a mod (`--mod <mods/<name>/romfs>`):

1. `interiormodel <static field model.trmdl> <in.glb> <tag>` - the geometry as a model of the map's own, beside the base
   model (`<name>_<tag>.trmdl/.trmsh/.trmbf/.trmtr` + textures `<tag>_*.bntx`). Any number of materials: each glTF
   material becomes a material of its own (see *Materials* below); one named after a base material
   (field/model/t1/t1_i/t1_i003/t1_i003.trmdl: floor01/02, wall01-04, obj01, symbol01...) goes to that one's part.
   Baked light maps are switched off (the map's own light lights it) unless a bake file is given:
   `interiormodel <base> <in.glb> <tag> <bake.json>` bakes the room's light into a light map of its own (below).
2. `sceneareaadd <map> <copy of> [areaInfo field=value...]` - the map registered in
   `world/ik_data/field/area/field_scene_area/field_scene_area_array.bin` (without a row, a door to it fades out and
   back). Copy an interior (`t1_i003`: room, interior light) or set outdoor light: `lightFile_p1= lightFile_p2=
   weatherTable=weather_table_main areaType=2 isRoom=false shadowPresetName=field`. `mainAreaName` = a place name label
   (`msgadd ik_message/dat/<language>/common/place_name.dat PLACENAME_<map> "Name"`), shown on the door and on arrival.
3. `interior <map> <model.trmdl> <boxes.json> x y z yaw <to map> <to door> <door name> [half] [model=<more>.trmdl]` -
   `world/ik_scene/field/area/<map>_/<map>_0.trscn` (the model, one solid box per `{"min":[..],"max":[..]}`, and a sub
   scene with the way out: a map change door standing at x y z facing yaw; the player arrives 2 m in front of it).
   `model=field/model/env/sky/sky1/sky1.trmdl` adds the outdoor sky.
4. `interiordoor <door scene> <copy of> <name> x y z yaw <to map> <to door> [open close]` - the door in from outside,
   e.g. Lumiose's `world/ik_scene/field/area/t1/sub_scene/t1_gimmick/t1_map_change_gimmick_/t1_map_change_gimmick_0.trscn`
   (copy of `mj_t1_1a`, Hotel Z's door).

5. `interiorarea <map> [copy=<map>] key=value...` - the map's settings in words (`interiorarea - list music|ambience|time|light|weather`
   lists the values the game's own maps use):
   - `name=<text>` the place name in every language (PLACENAME_<map>; on its doors and on arrival)
   - `music=<bgm>` / `ambience=<sound>` (the row's bgm / soundEffect: A_T1_I001 ...; `none`)
   - `weather=main|room|snowy|desert` (main = Lumiose's changing weather, room = none)
   - `time=clock|interior|night|<light/env set>` (clock = the sun by the time of day; interior = env_interior_24h; night =
     env_t1_tower_bousou2, Lumiose by night - checked in game)
   - `light=<light/env set>` the room's own light on top (lightFile_p2)
   - `outdoor=1|0`, `ride=1|0`, `balls=1|0`, `partner=1|0`, `safe=1|0`, `start=x,y,z,yaw`, or any areaInfo field as it is.

Saves made inside a map: `interiordoor` writes the mod's `maps.ini` (`<map> = <outside map> x y z yaw`, where to stand
outside the door). The runtime (ZARecomp `runtime/savefix.c`) remembers it, and a save made inside a map whose mod has been
taken out loads there (else the save's last place in the game's own levels, else Lumiose's start). The save file itself is
not changed.

### Mesh collision (Havok)

The game's own rooms collide through `.trcol` files: Havok physics tagfiles holding an `hknpMeshShape` (Z-A Havok 2022.2,
Arceus 2020.2). `formats/havokcol.h` reads and writes them (every non-empty game file is written back byte for byte) and
builds new ones from triangles:

- `colbuild <in.glb|gltf|obj> <game path .trcol> [scale=<s>] [mat=<surface>] [local=<file>]` - the file's triangles as a
  mesh collision, into the mod (and/or a local file). A glTF material named as one of the game's surfaces (Z-A
  `attr_shiba`, `attr_dairiseki`...; Arceus `attribute_soil`, `attribute_wood`...) gives its triangles that surface (the
  footstep sounds and effects); the rest get `mat=`. Walls should have both faces.
- `interior ... mesh=<the .trcol>` - the new map's model object collides with it, as the game's interiors do (layer 1, what
  the player stands on, and layer 18, every character). Boxes can be left out (`[]`) or added on top.
- `colinfo <.trcol>` / `colexport <.trcol> <out.obj>` (any game collision as an OBJ, a group per surface), `coltest <all |
  path part>` (every game file read, written again, rebuilt; ray casts through the new trees against every triangle).

Checked in Z-A: a room with no boxes at all (floor, a 20 and a 35 degree ramp, stairs, a dome, a curved wall, a round
pillar): the player stands on each slope at its height, climbs the stairs, and stops at the curved wall and the pillar.

Two mods' rows and doors are merged by the runtime (ZARecomp branch `interiors-za`, runtime/modmerge.c).
`colscan [path part]` lists the collision components of the game's scenes (research).

## Room files and the Room Builder

`Tools > Room Builder` edits a room file, `mods/<mod>/rooms/<map>.json`, and builds it into the mod; the CLI builds the
same file: `legends-studio-cli --mod <mods/<mod>/romfs> <romfs> room <room.json>` (`formats/interior.h` `za_room_build`).

```json
{
  "map": "t1_lzcafe",                       // a new areaName - give it a prefix of your own
  "model": "cafe.glb",                      // .glb / .gltf / .obj, .fbx / .dae / .3ds / .blend through Blender, or a .trmdl
  "settings": {"copy": "t1_i003", "name": "Studio Cafe", "music": "A_T1_I001"},   // interiorarea's keys
  "light": {"brightness": 1.3, "tint": [1, 0.92, 0.8], "set": {"p1:Global/AOEnable2": 1}},
  "navmesh": true, "minimap": true, "sky": false,
  "collision": "collision.json",            // or [{"min": [x, y, z], "max": [x, y, z]}, ...] (full-size solid boxes)
  "collision_mesh": "collision.glb",        // triangles made into a Havok .trcol (Mesh collision above), on top of any boxes
  "exit": {"name": "mj_lzcafe_out", "pos": [0, 0, 4.45], "yaw": 180, "to_map": "t1_i001", "to_door": "mj_t1_i001_lzcafe",
           "model": "field/model/t1/t1_i/t1_i001/t1_i001_elevatordoor.trmdl"},
  "doors": [{"name": "...", "pos": [...], "yaw": 0, "to_map": "t1_lzroom2", "to_door": "...", "model": "..."}],
  "entrances": [{"scene": "<a map's door scene>", "copy_of": "mj_t1_i001_1", "name": "mj_t1_i001_lzcafe",
                 "pos": [-5.65, 0, -2.0], "yaw": 90, "model": "..."}],
  "props": [{"model": "field/model/t1/t1_i/t1_i001/teapot.trmdl", "pos": [x, y, z], "yaw": 20, "scale": 1, "solid": false}],
  "npcs": [{"pos": [x, y, z], "yaw": -90, "look": "npc_main_t1_i003_001", "lines": ["Welcome!", "A second window."]}],
  "items": [{"pos": [x, y, z], "item": 17}],
  "pokemon": [{"pos": [x, y, z], "species": 25, "level": 5, "count": 1}],
  "open_items": [{"item": 17, "pos": [-560.5, 0.15, -256.5], "yaw": 0}],
  "bake": {"lights": [{"type": "point", "pos": [-3, 3.8, -2.5], "color": [1, 0.85, 0.65], "intensity": 9, "radius": 0.2}],
           "emissive_materials": {"Window": [0.5, 0.58, 0.75]}, "sky": [0, 0, 0], "density": 16, "bounces": 3, "samples": 256}
}
```

- **Model**: any material names, any number of them (see *Materials*) - each with its own textures (the glTF base
  colour picture, PNG; or its base colour factor). Light maps are turned off and the room's light lights it - or, with
  `"bake"`, the light is baked into a light map of the room's own (see Baked light). `"textures": {"max": 1024,
  "budget_mb": 512, "bc7": true}`: the pictures' largest side, halved further while all of them would pass the budget,
  stored as BC7 (our encoder) or RGBA8. `"model_materials": 64`: materials per model (more: the room is split into
  several models placed together).
- **Doors** are triggers; `model` places one of the game's door props at the door (`za_door_models`: Hotel Z's elevator
  door, a plain interior door, the sewers' shutter, the passage gate wings). Entrances go into any map's door scene (other
  maps' doors, the lobby of Hotel Z...); `doors` lead to other new rooms (both rooms list their side).
- **Props** stand on `pos` by their bottom's middle; `solid` adds a box from their bounds.
- **People**: copies of a Quasartico visitor's spawner (in `<map>_placement_npc_spawner`), always there, `look` from
  npc_asset_data, `lines` said in the game's own window (every language).
- **Item balls**: the game's own (picked up once, kept in the save); `item` is the item number.
- **Wild Pokemon**: a spawner box with an encounter of its own (species, form, levels, how many).
- **open_items** (the Room Builder's *In the open world*): item balls out in the game's own maps, at world positions there -
  as `itemadd` below (Lumiose's map change gimmick scene unless an item says `"scene"`), named `itb_lz_<map>_ow_<n>` and made
  again on every build.
- **navmesh**: `"auto"` (or `{"auto": true, ...}`) generates it from the room's collision - its boxes, the solid props' boxes
  and an optional `"mesh": "<.glb/.obj/.trcol>"` - as Hammer makes a Source map's nav (see *Navigation meshes* below):
  walls, counters and tables cut out, slopes and steps followed. Options: `radius` (0.1, as the games' own: their runtime keeps each character off the edges by its size), `height` (1.8), `climb` (0.4),
  `slope` (45), `cell` (voxel size, 0.1 m for a room), `seeds` ([[x, y, z]...]: only the floor reached from these is kept;
  default the player's arrival, the people and the Pokemon), `clip` ({min, max}), `obj` (an OBJ of it, to look at).
  The older `true` fits the game's one-face arena navmesh to the floor; `{"min": [x, z], "max": [x, z], "y": 0}` a rectangle.
- **light**: the room's two light files copied and edited (`brightness` scales the lights' intensities, `tint` their
  colours, `set` any value of the files: `group/param` or `p1:` / `p2:` for one file).
- **minimap**: a picture of the room from above (`mods/<mod>/minimap/<map>.png`) and `lua/lz_minimap.lua`, which draws it in
  the game's minimap circle while the player is in the room (Legends Lua `game.level()`, mod API 10).
- The mod's `maps.ini` gets where to stand outside each room's door (saves made inside a room whose mod is gone load there).
- Runtime merges (ZARecomp `runtime/modmerge.c`): the map rows, door scenes, place names, spawner / encounter / item ball /
  transform tables and the people's talk, so several room mods work together.

## Big maps (tiles, drawing distances, instancing, levels of detail)

A map merged into a few huge models is drawn whole every frame (a converted Source map with 13,206 props, 14 M triangles: 10 fps,
GPU ~97 ms). Room file keys for big maps (all of them: GPU ~3 ms on the same map, the 60 fps cap):

- `"tiles": 64` or `{"size": 64, "meshes": true}`: the model's triangles cut into square tiles (x, z) by each triangle's centre, each
  tile a model of its own (with `meshes`: per glTF mesh name too) - the game leaves out models whose bounds are off screen.
- `"cull": {"<mesh name prefix>": metres}`: models of those meshes aren't drawn farther away - a `trinity_ModelCullingSetting` (a regex
  over model paths and a distance, as the game's `common_resident` scene has them: 65 / 100 / 130 / 250 m) in the map's own scene.
  Checked in game: it counts per copy and per tile; the Detail draw distance setting scales it (x4 at most).
- `"instances": {"models": "<props.glb>", "placements": "<json>", "tile": 0, "fade_scale": 1, "lod": [0.25, 0.5, 0.75]}`: repeated
  models placed by the game's own instancing (a SceneObject with `trinity_ModelInstancerComponent` naming a `.trins`: `{0
  "SrtInstanceBuffer", 1 1, 2 count, 4 {0 [ubyte]: column-major 4 x 4 world matrices}}`, the object at the copies' middle, field 9
  their radius - copied from a Lumiose plant's). `props.glb`: a mesh per model in its own space; `"<mesh>#lod<k>"` meshes are its
  lower levels of detail. Placements: `{"instances": [{"model": "<mesh>", "m": [16 floats], "fade": metres}]}`. Each model per
  distance band (`f<metres>`) is a model of its own with a culling setting; `tile` 0 = one instancer per model (the game culls and
  picks the level of detail per copy). `"min_copies"`: models with fewer copies are **baked** into the map instead (their most
  detailed mesh moved into place, in a model per drawing distance band and `"bake_tile"` square - 32 m: `<band>_bk_x<i>z<j>`,
  culled at the band's distance + the square's half diagonal + the copy's radius, rounded up to 25 / 50 / 75 / 100 / 150 / 200 /
  300 m, farther = always drawn). 0 (the default) = 2, raised until the map fits its budget (below).
- **The game's pools** (Z-A, measured with a Lua hook on the pool's count): a loaded model's materials and parts (a mesh's run
  of one material, every level of detail's mesh) take slots of a fixed pool of **32,768 GPU buffer handles** (`f_7001811e80`;
  when its free list is empty the game aborts - nndiagAbort right after nvnBufferMap): ~5.6 a model material + ~4.65 a mesh
  part + ~3.3 an instancer (fitted to three builds). The game holds ~900 before a map loads (Hotel Z's lobby: 2,650 in all);
  Harvest Hollow took 9,400 (735 model materials, 201 instancers), 7,000 with atlases. gm_gmall_2 with an instancer per prop
  model (3,058) and 64 m tiles had ~7,000 model materials (~80,000 slots): it aborted while loading with 2 GB of heap still
  free. The room build counts it (`pools:` in the log, a WARNING past `"budget": {"slots": 24000}`, the map's share) and
  bakes more models (`min_copies`) until the estimate fits.
  The heap (4.25 GB at 1080p on the recomp, ~2.3 GB free when a map loads) holds the models' vertices and textures: 907
  tile models of Harvest Hollow's 14 M baked triangles ran it out.
- `"atlas"` (on for a tiled / instanced room without a bake; `false` = off, or `{"cell": 0, "max": 2048, "growth": 8}`): each
  model's materials (all copies of one template differing by their picture) merged into one per kind - opaque, cut-out - over
  atlas pictures (`formats/mapatlas.h`): each picture in a cell with a border of its own wrapped texels; triangles that span
  several UV units (a repeating wall texture) cut along whole units, each piece moved into its square. A material whose
  triangles would become more than `growth` x as many pieces (+ 512) stays as it is. `cell` 0 = the largest (256, 128...) whose
  atlases fit their share of the texture budget; the atlas pictures keep their size in the model.
- Levels of detail: the model's `.trmdl` lists its LOD meshes (`{1 [meshes], 4 [{0 [{0 index}], 1 "Custom"}]}`), switched at a
  `trinity_ModelLodSetting` per band (`lod` x its distance). The game's own "Field" setting (`^field/model/`, 50 / 100 / 150 m) is
  matched first, so a tiled / instanced map's models go to a folder of their own: `field/lzmdl/<the base's folders>/<map>/`
  (`"model_dir"` sets another; textures the models don't write are pointed back with `../`). In game: Source LOD 0 near and its
  lowest far cost the same GPU time as the lowest everywhere (3 ms); under `field/model/` (Field's 50 m) it was 44 ms.
- **Game limits of its instancing** (Z-A, found on Harvest Hollow - huge stretched dark sheets over the cornfield and the sky):
  an instancer holds at most **1024 copies** (its vertex shader reads the copies' 64-byte matrices from a 64 KB constant
  buffer; copy 1024 and up read past it), so bigger sets are cut in halves across their longer side until each fits; and
  a model has at most **3 levels of detail** (with 4 the game gave it no switch distances and never reset its 4th culling
  bucket: the draws' instance count grew every frame - 45 ms of GPU, every prop gone, garbage sheets). Of Source's LOD 0-3,
  LOD 0, 1 and 3 are kept.
- `"distance_dither": true`: EnableDistanceDither on every material (the game's props fade out by dithering).
- Every room model now leaves out the base's parts and shapes nothing went to (each was an empty draw call) and the base's
  materials no part uses.
- `"teleports": [{"min", "max", "to"}]`: boxes that move the player (a Source trigger_teleport): the mod's `lua/lz_tp_<map>.lua`.
## Atmosphere (fog, weather, sky)

The game keeps fog, sky and weather looks in its light files (`.trlgt`: groups `Fog`, `Sky`, `Global`, `dir_*`... of float and
colour values, most of the master light's with time of day keys). A map row names two: `lightFile_p1`, the time of day's light
(`""` = the clock's master light, `light/master/master/master.trlgt`), and `lightFile_p2`, laid over it. Weather is the master
light plus an offset file the game adds while that weather lasts (`world/ik_data/field/environment/field_environment_table`:
cloudy -> `light/offset/offset_cloudy`, rain, storm, mist, clear_sunny, rainbow); which weather comes is
`field_weather_table` (its tags are a fixed enum: weather_table_main, room, snowy, desert - no new tables).

    "atmosphere": {"weather": "mist",
                   "fog": {"color": [146, 146, 146], "start": 26, "end": 96.5, "density": 1, "overcast": true},
                   "sky": {"zenith": [..], "horizon": [..], "clouds": [..], "coverage": 1},
                   "set": {"Fog/HeightFogIntensity": 1, "Global/CbCrScale": 0.9}}

- `weather`: that weather kept for good - its offset added into a copy of the time of day's light (every value and every
  time of day key, a colour's channels each; values that were 0 or more stay so), which becomes the map's `lightFile_p1`. The
  copy keeps the master light's pictures (probe, atmosphere LUT, shadows) beside it. Pair it with `"settings": {"weather":
  "room"}` so the game's own changing weather isn't added on top. `"time": "night"` copies the night set instead.
- `fog`: the light files' `Fog` values - `start` / `end` metres (DistanceFogNear/Far and their Min and colour fades), `density`
  (FogIntensity), `color` (0-255 sRGB or linear 0-1), `far_color`, `height` {top, bottom, intensity, color, top_color},
  `scattering` (the sun's glow through it, 0 by default). The game lights the fog colour: `brightness` (1) scales it - with
  `overcast` that put Blighthouse's grey (146) fog at the brightness of its sky on screen, so the map's edge walls vanish
  into it as in Source. Values put are constant (their time of day keys dropped), so the fog keeps its colour at night.
- `overcast` (with `fog`): clouds all over and every sky colour (zenith, horizon, clouds, haze, sun tint) turned toward the
  fog's colour, each hour keeping its own brightness x `sky_brightness` (0.45) - a grey day, a dark night.
- `slot`: 1 = the copy of the time of day's light (the default with a weather, `night` or `lights`), 2 = a small file of its
  own laid over it (the default otherwise: the fog works there, the sky doesn't take p2's values). The black sky once blamed on
  "a p1 with few values" was env_interior_24h's `SkyVisible` / `SkyEnable` 0 (the interior set the bake's light files started
  from); the night set (`env_t1_tower_bousou2`) is a small file too and keeps its sky.
- An outdoor map (`time` clock or night, or `outdoor`) gets `lightFile_p2` "" unless the room says otherwise: the copied room
  row's own (t1_i003's `env_t1_i003`) laid over a night put that room's grey probe on everything, its people's lights and its
  `FogIntensity` 0 - the "full-bright" night Blighthouse with no fog.
- Checked in game: gm_blighthouse_pr (internal test map) - dense grey fog, the lighthouse a silhouette from 80 m, an overcast
  sky, the edge walls hidden; its night version below.

### Night (a map lit by its own lamps)

    "settings": {"time": "night", "outdoor": 1, "weather": "room"},
    "bake": {"lights": [...the map's lamps, the moon as a weak sun...], "sky": [0.0002, 0.0002, 0.0004], "probe_level": "floors",
             "density": 8, "max_size": 4096},
    "atmosphere": {"weather": "mist", "fog": {...}, "night": {"moon": 0.08, "ambient": 1, "specular": 0.1, "exposure": 1},
                   "lights": [{"pos": [x, y, z], "color": [r, g, b], "intensity": 1, "range": 8}]}

- `time: night` takes the game's night set (`env_t1_tower_bousou2`, Lumiose by night) as the time of day's light; with a bake its
  light files start from it too (the weather, fog and overcast sky go in), the bake's probe replacing its `probemain_diffuse`.
- The bake is the map's light: surfaces lit by its lamps and the moon at the source map's level (Blighthouse: floors' median 0.017
  = Valve's 0.034 x 0.5), everything away from them near black. Glass (glTF BLEND materials) casts no baked shadow (`clear_blend`,
  as VRAD's `$translucent`): lamps light through windows and the lighthouse's lantern.
- `"probe_level": "floors"` (bake): the probe that lights people and props at the floors' median light, not an interior's grey
  0.77 - the player is as dark as the ground around them.
- `night` puts constant values over the night set's own brightening (the master light's night keys raise the probe x 3-5 and
  every category's directional light to keep Lumiose readable): `dir_0`..`dir_7` Intensity = `moon` (the converter: the Source
  sun's intensity x pi), `GILightCommon/Intensity0..7` 1, `ProbeMain/DiffuseProbeIntensity` = `ambient`, the specular probes =
  `specular` (an interior's reflections lit the elevator door gold), `Global/CbOffset` / `CrOffset` 0 (a neutral grade: grey fog
  stays grey; `"grade": "blue"` keeps the night's tint) and `exposure` = `Global/TMScale` (the picture's exposure: x 2 lifted
  a night view's grey 28 -> 44). Checked: the game does NOT brighten a dark scene back up - the eye adaptation's
  `TMMinBrightness` / `TMMaxBrightness` (0.1 / 0.8; 0.02 and 0.8 both ends tried) and `PfxEyeAdaptationEnable` 0 changed nothing.
- `lights`: real-time point lights in the light file (type `Point` groups as Lumiose's street lamps: transform {scale = `range`,
  position}, `Color` {r, g, b, `intensity`}, `source_radius`, `specular`, `flicker` [min, max, hz]) - they light people AND the
  light-mapped ground (on top of the bake), drawn within 35 m of the camera. `lightset <in.trlgt> <out.trlgt> Group/Param=v...
  point/<name>=x,y,z,r,g,b,intensity,range` (CLI) puts values / point lights into a light file for quick tests.

## A sky of its own (pictures: GMod skies, panoramas, cubemaps)

    "skybox": {"faces": {"rt": "sky/rt.png", "lf": "sky/lf.png", "ft": "sky/ft.png", "bk": "sky/bk.png", "up": "sky/up.png", "dn": ""},
               "brightness": 1, "saturation": 1, "yaw": 0}
    "skybox": {"image": "panorama.hdr", "exposure": 0.8}
    "skybox": {"faces": ["px.png", "nx.png", "py.png", "ny.png", "pz.png", "nz.png"]}

How the games draw their sky: Z-A - `field/model/env/sky/sky1/sky1.trmdl` (`"sky": true`), a 4.5 km sphere with the SkySimple
shader: zenith / horizon colours, two cloud layers, sun, moon and stars from the light files' `Sky` values by the time of day - no
picture slot. Arceus - no model at all: a full-screen pass (`system_resource/gfx2/shader/env/system/ha_sky.bnsh`) with each env
set's cloud0 / cloud1 / moon / star pictures. So a picture sky is a model of its own: the six faces (or a panorama, resampled) put
into ONE atlas picture (3 x 2 cells, each with an 8-pixel border taken from its neighbours by direction - no seams through
filtering and mips) on a sphere round the map (the cube's faces, 16 x 16 quads each, pushed out to radius `distance`: default
past the model's farthest point, at least 1500 m, at most 4400; centred on the model's middle at eye height over the way out -
centred at y 0 above gm_flatgrass's floor (-312) the picture's horizon stood 11 degrees up, curved), turned inward. Not a box: the
game's far plane is between 5.1 and 6.1 km (a 5.5 km box lost its far faces in game) and a box's corners are 1.7x out. A 3D
skybox reaching past 4.4 km (gm_construct's city with gmod2studio --skybox, 6.8 km) is cut by the sky there:

- Z-A: a copy of the game's **Unlit** material (ik_chara ob0005 `tower_crystal_in_mat`: colour x BaseColor x EmissionIntensity -
  no light, no shadow). The game's sky model is left out (`"game_sky": true` keeps it behind). Calibrated on a grey-ramp panorama by day: the game's
  tone curve made mid greys 1.33x brighter and paled bright blues, so `brightness` 1 = EmissionIntensity 0.72 and `saturation` 1 =
  1.35x before it - the picture's colours on screen (gm_construct's zenith 136 193 255 -> 128 205 244). The darkest greys stay a
  little darker (the curve's toe). Tried and dropped: the Effect shader (light shaft glow) came out white; `"render": "Blend"` changed
  nothing.
- Arceus: its Unlit shader is only on Pokemon, and a field model with that material crashed the area's loading (SIGSEGV in
  f_7002a31604 setting the models up). The sky is a black **Standard** material (Jubilife's `objects_area00_house03_04`) whose
  picture is its emission (`"material": "emission"`), no shadows; a model row of its own (a copy of the room's) and a bg_parts entry.
  Brightness 1 = emission 0.8 (gm_flatgrass's sky by day: x1 clipped the zenith 65 209 255 to 84 255 255, x0.65 gave 53 175 215).
- Fog: the box stands in the game's fog like the map does. The master light's (Lumiose's haze, FogIntensity 0.8 past ~700-900 m)
  left Harvest Hollow's sky box mostly fog colour; Arceus's photo studio set the same. `"fog"`: `"auto"` (default) turns the
  game's fog off when the room has no fog of its own (Z-A: Fog/FogIntensity and HeightFogIntensity 0 in its light file; Arceus:
  the time table's Gradation/DepthGradColor alpha 0 - it's the gradation's strength: the studio set's left the sky a flat teal at
  420 m and 1500 m alike, near / far pushed to 20 / 40 km changed nothing) - as a GMod map without env_fog_controller has none; `"keep"` keeps it (a hazy sky);
  `"off"` always. A room fog of its own (atmosphere fog / Arceus fog=) fogs the sky too, as far as the box is.
- The time of day: a picture sky drawn unlit is as bright at night as by day (checked: Z-A's sky by 21:00 = by 15:00). See
  "The sky by the time of day" below for a night picture or a sky that dims.
- Faces: a face is the view from the middle looking that way, not mirrored. GMod / Source names rt (+x, east), lf (-x), bk (-z,
  north), ft (+z), up (top edge west), dn (top edge east) - gmod2studio's frame; Quake's st_to_vec drawn with its skytexorder, lf
  and bk swapped from its table (checked on HL2's skies: every edge meets its neighbour's). OpenGL cubemap faces (what exporters
  write; also right left top bottom front back): px +x, nx -x, pz -z (front, north), nz +z, py up (top edge south), ny down. A
  face left out or "" is black. Panorama (2:1 equirectangular): its middle looks north (-z), east at three quarters.
- A panorama's poles are its own: content that varies along the top row pinches to a point straight up (the test sunset's
  noise clouds did) - use a panorama made for skies (or six faces).
- Pictures: PNG (sRGB) or Radiance .hdr (linear; `exposure` scales it before it's clamped to 1). Colours pushed past 1 by
  saturation are kept by storing the atlas darker and the material's intensity higher (the log's "stored / x").
- `size`: a face's pixels in the atlas (1024: a 3120 x 2080 BC7 picture, ~6 MB). `yaw`: turns the sky (east toward south).
- `material`: Z-A `unlit` (default; `standard` = a lit copy, research), Arceus `emission` (default); `lit` = the time of day's
  lit sky (below).
- CLI: `room` builds it; `skypano <room.json> <out.png> [width] [atlas.png] [day|night]` - the sky as the box will show it, as
  a panorama (north in the middle), and the atlas the game gets (`night`: the night picture). Room Builder (both games): "Own sky
  (a picture)" - panorama or six faces (GMod or cubemap names), brightness, turn, distance, saturation, HDR exposure, the time of
  day (below) with a night panorama, a live panorama preview.

### The sky by the time of day (a night picture)

    "skybox": {"image": "day.png", "night": {"image": "night.png", "brightness": 1}}                 // Z-A: swapped by the clock
    "skybox": {"day": {"faces": {...}}, "night": {"image": "night.hdr", "exposure": 0.5}, "change": "script"}
    "skybox": {"image": "day.png", "change": "script", "night_dim": 0.3}                              // Z-A: one picture, dimmed at night
    "skybox": {"image": "day.png", "night": {"image": "night.png"}, "change": "light"}                // the lit sky (research)

The day picture is the skybox's own `image` / `faces` (or a `"day"` object of its own); `"night"` is a second picture with its
own `image` / `faces`, `brightness`, `exposure`, `saturation`, `yaw` (the day's when left out). Neither game's sky shaders take a
picture, and no material value follows the clock, so the two ways are:

- **`"change": "script"` - Z-A (the default there with a night picture). Checked in game.** Both pictures are unlit skies as above:
  the day's is the map's (always there), the night's an **object template of the mod's own**
  (`world/ik_obj_template/lz/<map>_skyn_/<map>_skyn_0.trsot`, a copy of a Lumiose fountain's template with only its model, the
  sphere 1% inside the day's) and the room build writes `lua/lz_sky_<map>.lua`: every 3 s it asks the game's clock
  (`Commands.IsDayTime()` through `game.script`) and whether its prop is there; at night it makes the night sky as a prop
  (`world.prop`: CreateObjectTemplate), by day it hides it. Z-A changes the time with its own black fade and loads the map again
  (the prop goes with it): the script makes it again within a few seconds. Checked (testout `studio050/sky-tod/game/e3_sheet.png`):
  15:00 day picture, set_time 21 night picture (stars, NIGHT N/E), set_time 7 day again, set_time 22 night again; with no night
  picture (`e4_sheet.png`) the day picture at `night_dim` 0.3 by night. The game's IsDayTime is day / night only (18:00 was still
  day, 21:00 night, 6:00 day again): no dusk picture. Needs Legends Lua on (without it the day picture stays). A map's own scene
  object can't be hidden from a script - the framework's `FObj_Set_Visibility` / `FObj_Get_Pos` don't find it (they failed with
  "field 'debug'") - hence the prop. A game event's end, or another mod's `world.props_clear()`, removes props: the script
  makes it again.
- **`"change": "light"` - one sphere lit by the game's light** (both games, research - it didn't do the job in either): the day
  picture is the colour of a lit Standard material (Z-A: a copy of Hotel Z's window backdrop `t1_i001_scenery01_` in t1_i003's
  .trmtr - colour and emission pictures, no normal map, no shadows; Arceus: Jubilife's `objects_area00_house03_04`), every
  vertex's normal straight up - it takes the light an open floor takes - and the night picture is its emission (glowing at its
  calibrated brightness all the time; seen once the day picture has dimmed). `brightness` scales the day picture into the
  colour (a lit colour can't pass 1: stored at x0.5). Without a night picture it's just a day picture that dims. **Z-A: dims
  little** - the night light there (moon, probe) lights the open ground and the sky alike: by 21:00 the day picture was still
  plainly there under the night's glow (`e2_sheet.png`), so Z-A uses the script. **Arceus:** the area's light doesn't change
  (below), so the night picture glows over the day one at every hour (`p5_sheet.png`).
- **Arceus: no sky by the time of day (yet).** A new Arceus area is a copy of the photo studio's row (an interior) with its env
  set: its light doesn't change with `game.set_time` at all (checked: `p2_sheet.png`, noon = 3:00 - the same `set_time` in
  Jubilife itself turned noon / evening / night, `p4_sheet.png`). `"env_from": "ha_area00"` copies an outdoor area's env set
  instead (Jubilife's light_time_table): the colours changed, the hours still didn't (`p3_sheet.png`); putting the row's interior
  flag (field 5, u8 1 on the game's interiors, absent on field areas) to 0 as well changed nothing either (`p5_sheet.png`, not
  kept). And Arceus scripts have no clock reader (the Lua API's `game.time` is a steady clock; the runtime sets the time - the
  clock object's +0x70 minute of day, lua-api `game.set_time` - but doesn't hand it to scripts), so no script swap. A night
  picture on an Arceus room without `"change"` is refused with that reason. What it would take: a `game.hour()` in the runtime
  (reading that clock) plus a way to show / hide a model from a script (Arceus has no prop make: `world.prop` is Z-A only), or
  finding what keeps a new area's light at one time.

## Moving parts and the game's effects

- `"movers": [{"model": "<glb>", "pos": [pivot], "spin": {"axis": [0, 1, 0], "speed": degrees a second}}]` (or `"swing":
  {"axis", "angle", "period", "phase"}`): the file (modelled round its pivot) imported over a skinned Lumiose boat
  (`t1_ar038b`, bone `joint` at its origin) with every vertex on `joint`, into `field/lzmdl/t1/t1_ar/<map>/`, and a motion set
  of its own - the boat's `.tracn` / `.tracr` / `.tracs` / `.tracl` copied and pointed at a generated `.tranm` that turns
  `joint` - played by the game's own `trinity_AnimationComponent` on the scene object (the boat's, `update_distance` x its
  distances where it updates less often). Checked in game: Blighthouse's lamp turns at 5 degrees a second, its beam sweeps.
  Gotchas: the boat's `.tracl` has no name in the game's lists - without it the map's loading waited forever; keys 90 frames
  apart froze the motion (keys every 15 frames at most now).
- `"glow": {"<material>": {"color", "glow", "opacity"}}` on a mover: that material made to shine like the beams (the lighthouse's
  lens; gmod2studio sets it for see-through materials on a mover with spotlights, colour from `$refracttint`).
- GlTF materials named `lz_beam...` in a mover are light beams: the sewers' light shaft material (`lightshaft_glow01`, an
  Effect shader; `"beam": {"material": "transparent"}` = their `light_blur01`), `"beam": {"color", "glow" (EmissionIntensity),
  "opacity"}` - the templates' BaseColor alpha is 0 (unseen until set), vertex colours off (the boat's vertices have none).
- `"effects": [{"effect": "fire" | "smoke" | "steam" | "fountain" | "rain" | "mist" | "<.ptcl path>", "pos", "yaw", "distance",
  "scale"}]`: scene objects with the game's `ManagedParticle` (a Lumiose fountain's), the effect playing in a loop. Checked:
  fire (`mega_yadorigi/fire.ptcl`) burns and flickers.


gmod2studio (internal): `--split instance --prop-lod 0 --prop-lods` writes `<map>_world.glb` + `<map>_props.glb` / `.json` and a room
file with all of the above (fade distances from the sprp lump, else the map's farz).

## Materials

A room model's materials are copies of the base interior's (`formats/interior.cpp` `trmtr_clone`): an opaque glTF material
becomes a copy of `t1_i003_floor01` (Standard shader, normal / roughness / metal / occlusion maps, light map on UV 2), a
`MASK` or `BLEND` one a copy of `t1_i003_plant02_alp01` (alpha tested, DiscardValue 0.5: leaves and fences as cut-outs;
BLEND is drawn as a cut-out too), named `<tag>_<n>_<glTF name>`. The `.trmtr` is written again with the copies (fb/raw),
the mesh gets a part per material (`ImportOptions::new_parts`: a copy of the shape's first part with its own material and
index range), and each material gets its own textures: the picture as BaseColorMap, flat normal / roughness / metal /
emission / occlusion maps shared by the room, and the baked light map when there is one.

- **The game keeps textures by the name inside the BNTX**, not by the file: copies of one template texture all showed
  whichever was loaded first (every copied material drew `t1_i003_floor01`'s triangle tiles, checked in game). Every
  texture Studio writes gets a name of its own (`bntx_rename`, `bntx_unique_name`: same length, the last 4 characters
  kept, the rest a hash of its path - the dictionary's bit index worked out again).
- **No material limit was found**: the game's own models have at most 102 materials in a `.trmtr` (sky_t4) and 77 parts in
  a shape (`mtrstats`); a room is split into models of `model_materials` (64) materials each, placed together (the
  scene's extra model objects; the minimap merges them). Checked in game: gm_construct 48 materials (one model),
  gm_gmall_2 with its props 3848 materials in 61 models, 7 M triangles - every surface textured, leaves cut out.
- Big maps: the texture budget halves the pictures (gm_gmall_2: 3848 pictures at 256 px, 231 MB BC7) - with atlases: 383 atlas
  pictures of 256 px cells (~435 MB) + 594 pictures left (123 MB), the game heap ~1.2 GB free in the map.
- gm_gmall_2 in game (Z-A, 1080p, RTX 4090): it aborted loading before; now 1,141 models (25 world tiles, 161 baked squares, 955
  instancers - models with 1-2 copies baked), 1,422 model materials: 19,400 pool slots (was > 32,768), 60 fps, GPU 1.8-3.7 ms
  outside, ~3.5 ms in the mall (Harvest Hollow: 7,950 slots, GPU ~3.5 ms). Five room mods together load each map in turn.

## Water

A room's water is the game's own: give its water surfaces a glTF material named `water` (Blender's `water.001` too) or
`water_<kind>`, or list any material in the room file's `"water": {"materials": {"<name>": "<kind>"}}`. They are taken out of
the room model (no light map, not in the bake - light reaches the pond's bottom) and made into a model of their own with the
game's water material, plus the water's collision (`formats/interior.h` `water_model`, `water_kind`).

- **What the game has** (checked in every water object of `world/ik_scene/field/unity_output`): an object with a model whose
  materials use the `Water` shader (two scrolling normal maps, flow map, foam mask, waves, depth fade at the shore, refraction,
  screen space reflections on some) and a mesh collision of the surface on **layer 2** with the surface `attr_mizu_ike`
  (ponds, fountains, the sea) or `attr_mizu_kawa` (rivers). The water models' vertex colours carry the foam mask (red) and the
  opacity (alpha); their UVs run over the surface at ~0.1-0.3 per metre (the materials' UVScaleOffset, flow and foam scales
  are made for that).
- **Kinds** (Z-A): `pond` (Wild Zone 2's pond, water_t1_g_water_river01_ssr03: calm, translucent, screen space reflections - the
  default), `school` (the school's pond, t1_b_water), `lake` (the ponds by Hotel Z, t1_g_water01_lake: rougher), `fountain`, `river` (Lumiose's canals, with screen space reflections), `stream`, `shore` (the foam strips along the game's
  edges), `waterfall`, `sea` (t4_sp05) - or any game Water material by its name (`water_t1_g_water_river01_ssr01`...). The model
  is imported over `t1_blue_water` (its vertex layout is what the shader reads); materials of other files are copied in whole
  (`InteriorTextures::foreign`, `trmtr_clone` from another .trmtr: their textures are `../../../../share_tex/...`, the same from
  every model folder).
- **Room keys** `"water": {"kind", "materials", "uv_scale" (per metre; default the kind's), "uv_angle" (degrees - a river's flow
  runs along v), "keep_uv" (the file's own UVs), "foam" (0.08), "opacity" (1) - the vertex colours where the file has none,
  "surface" (the collision surface for all), "collision" (true), "wall" (true), "wall_depth" (1), "wall_height" (3),
  "params" ({"NormalHeight": 1.5, "WaterOpaqueDistance": 8, "BaseColor": [r, g, b, a]...}: any value the material stores)}`.
- **How it looks** depends on the water's depth as in the game: the material turns opaque at `WaterOpaqueDistance` (5 m) - a
  shallow pool shows its bottom through ripples and refraction, a 20 m Source lake reads dark with the sky's reflection on top.
  An outdoor room on the clock (`"time": "clock"`) now also clears `lightFile_p2` (as Lumiose's own row): the copied room row's
  interior light set (env_t1_i003) had put an interior's reflection probe over the map - its water reflected that room.
- **Collision**: the water surface goes on layer 2 (`<tag>_water_col.trcol`), never into the solid collision; a collision mesh's
  triangles with a `water...` or `attr_mizu_...` material go there too (then the model's water isn't added twice). Navmeshes
  leave water surfaces out.
- **Gameplay, checked in the game's own pond (Wild Zone 2)**: Z-A has no wading or swimming - walking in from the bank, the
  player stops at the water line; put into the water (Lua teleport), they stand on the bottom under it. So a room's water gets
  a **wall along its edge** (the surface's outline, `wall_depth` under to `wall_height` over it, both faces) on layer 18, every
  character - the player stops at the water line as in the game. Magikarp swim in the game's ponds (their spawners'
  swim behaviours).

## Navigation meshes

People and Pokemon find their way on a navmesh (`.trnm`, Havok AI `hkaiNavMesh`). `formats/hknav.h` reads and writes the
whole file - faces, edges with their opposites, vertices, face data, the face tree (`hkcdStaticAabbTree` of
`Aabb6BytesCodec` nodes) and the cluster graph (Z-A `hkaiClusterGraph`, Arceus `hkaiDirectedGraphExplicitCost`) plus Z-A's
traversal annotations - in Havok's own item order: `navtest` writes 95 of Z-A's 97 game files back byte for byte (the two
Lumiose files with streaming sets aren't kept) and all 63 of Arceus's, and checks each (faces convex and wound as the
game's, edges paired, every face inside its tree leaf).

`formats/navgen.h` makes one from collision with Recast (third_party/recastnavigation, zlib): the triangles voxelized, what an
agent of `radius` / `height` can stand on kept (slopes up to `slope`, steps up to `climb`), eroded by the radius - so walls
and solid props are cut out -, traced into convex polygons of up to 12 corners, their heights from Recast's detail mesh. The
polygons become Havok faces (wound x z' - x' z negative, as the game's), shared edges get their opposites, and the editor
builds the face tree and a cluster graph (groups of ~20 faces, costs = the walk between them).

    navbuild <in[+in2...]> <out> [radius= height= climb= slope= cell= scale= seed=x,y,z clip=x0,y0,z0,x1,y1,z1 obj=<file> local=<file>]

`in`: a .glb / .gltf / .obj / .trcol, or a .json list of solid boxes; with `--mod`, `out` is the game path the file goes to.
`navexport <.trnm> <out.obj>` writes any navmesh's faces as an OBJ; `interior ... navmesh=<file.trnm>` uses a made one.
Erosion is 0.1 m by default, as the games' own navmeshes (their `erosionRadius`, written as used): the runtime keeps each
character off the edges by its own size, and more erosion made people hook round corners. Long outline edges are split at
3 m (`edge=`). Checked in Z-A: script people sent by `walk_to` walk round gm_flatgrass's central block and the cafe's
counter and tables by the game's navigation. (A person starting right by a corner first heads at it and backs off - the
game's own steering; it does the same on Hotel Z's lobby navmesh.) Lua-made Z-A Pokemon take no move commands at all, so
Pokemon pathing wasn't shown.

A big map (gm_flatgrass, 800 m) gets 0.4 m voxels (Recast's watershed gives up past ~3000 cells a side); `seed=` keeps
only the floor reached from where people are (not box tops or the sky's roof).

## Baked light (light maps)

Z-A lights its interiors with baked light maps, and Studio has a baker of its own (`formats/lightbake.h`, in the spirit
of Source's VRAD) - give the room file a `"bake"` object (or tick "Baked light" in the Room Builder) and the build bakes:

- **What the game wants** (decoded from t1_i003): each material with `EnableLightMap` samples a `LightMap` texture with
  its second UV set (`UVIndexLightMap` 1). The file is a BC6H (unsigned half float) texture array of two layers, one mip:
  layer 0 is the light in linear HDR (what a white surface reflects; the game's own rooms average 0.3-0.6, lamps up to
  ~30), layer 1 a direct-light part at ~1.2% of it (scaled by the light files' `LightMapIntensity1`). The light map is
  the ONLY diffuse light such surfaces get (a black map leaves them black); characters and props are lit by the env
  set's probe (`probemain_diffuse.bntx`, a cube - the game's interiors use a plain grey ~0.77) and its lights.
- **The bake**: light map uvs laid out by xatlas (charts aligned to BC6H's 4x4 blocks, vertices split at seams); every
  texel lit by a path tracer over the room and its props (BVH; point / spot / sun lights with soft shadows, emissive
  materials as area lights, the sky through openings, `bounces` of indirect light, texels inside walls moved out or
  dropped, an edge-stopping denoiser that keeps contact shadows); dilated, written as the game's BC6H array (our own
  encoder) beside the model (`<tag>_lgt.bntx`); the materials keep `EnableLightMap` with it. With room files, a diffuse
  probe of the room (its colour and light direction, kept at the game's level) replaces the probe in the room's light
  files, so people in the room take its tint. Pictures of the bake go to `rooms/<map>_bake/` (the map, previews).
- **Keys**: `lights` [{`type` point / spot / sun, `pos`, `dir`, `color`, `intensity` (point / spot: E = intensity x
  cos / d^2 - 9 is a ceiling lamp 2.5 m up lighting the floor at the game's level; sun: the light on a face turned to
  it), `radius` (soft shadows; sun: angular radius in degrees), `range`, `cone` / `cone_inner`, `atten` [c, l, q]: falloff
  1 / (c + l d + q d^2) in metres, default [0, 0, 1]}], `sky` (radiance of
  rays leaving the room), `emissive_materials` {material: [r, g, b]} (glTF emissive factors count too, x `emissive`),
  `density` (texels per metre, 12), `max_size` (2048), `focus` {`min`, `max`, `outside`: density factor outside the box
  - for big outdoor maps}, `bounces` (3), `samples` (rays per texel per bounce, 256), `light_samples` (24), `exposure`,
  `albedo`, `layer1`, `probe` / `probe_level` (a number, or `"floors"`: the floors' median - a night map), `cast_shadows`,
  `clear_blend` (true: BLEND materials cast no shadow), `denoise`, `threads`, `previews` [{`name`, `pos`, `at`, `fov`}].
  Charts longer than half the atlas are scaled down to that (one 5 km strip of a converted map's cliffs had taken the whole
  map from 8 texels a metre to 0.8).
  `"exposure": "auto"` scales the bake so the floors' median light (texels facing up) is `exposure_target` (0.45); the
  log always gives the floors' p10 / median / p90 (compare: the game's rooms 0.3-0.6).
- **Source maps** (gmod2studio, internal): its `lights.json` converts each light as VRAD bakes it (brightness / 255 x the
  colour's linear value, attenuation keys normalized at 100 units, `_fifty_percent_distance`, HDR values) and x 0.5 for
  Z-A. Checked against Valve's own baked luxels (`valve_light.json`): gm_construct's sun + sky give its sunlit floor (1.64
  vs Valve's 1.60), gm_flatgrass 1.14 vs 1.14; lamps land at 0.93-1.3 x Valve's luxel under them. In game, x 1 and x 0.5
  look alike where the game adapts its exposure; x 1 blew out gm_construct's white room.
- An outdoor map on the game's clock (`"time": "clock"`) keeps its empty `lightFile_p1`: the bake's probe (light files
  copied from env_interior_24h) turned its sky black; people there take the clock's light.
- **CLI**: `lightbake <model.glb> <bake.json> <out dir>` bakes on its own (`lightmap0.png`, `lightmap1.png`,
  `lightmap.bntx`, previews); `lightmapinfo <file.bntx> [prefix]` shows a light map's layers (PNG + PFM) and how well
  our encoder keeps it. A 12 x 10 m room bakes in about 2 s on 24 threads; gm_flatgrass (780 m, 16 texels/m in a
  90 m focus box, 2688 x 2668) in about 20 s.
- The baked room's materials also get `CastShadow` 1 (`cast_shadows`, on by default): the game's real-time shadows
  from the room fall on people in it (the arch's shade over the player). Its sun is the game's own (its time of day),
  not the bake's; a baked map doesn't follow the day either.
- Outdoor maps (`lightFile` empty, weather_table_main): the weather's cloud shadows still pass over a baked map, and the
  outdoor exposure is brighter than a room's - bake outdoor maps at about half the light.

## Items in the open world (Z-A)

`--mod <dir> itemadd <tag> <item>@x,y,z[,yaw]... [scene=<.trscn>]` puts the game's item balls anywhere, not only in new rooms
(formats/interior.h `za_add_items`): copies of the item ball spawner point (`itb_lz_<tag>_<n>`) in a scene loaded with the map -
Lumiose's `t1_map_change_gimmick` by default - with the same rows a room's balls get (spawner, transform, the item's one-item
table; a new table for an item none gives alone). Running it again with the same tag makes that set again. The runtime merges
the scene's top-level entries and the rows by id, so several such mods work together. Checked in game: three balls in a
Lumiose square, the Master Ball picked up ("Master Ball x1", `testout/maps2/za-items/`). The Room Builder does the same from a
room file's `"open_items"` (its **In the open world** section, v0.50).

## Arceus placements: item spots and the other kinds

An Arceus area's placement files (`bin/field/param/placement/<area>/<kind>/<kind>.bin`, in resident_release.gfpak) list
entries `{0 name, 1 unique id, ..., [placement {0 / 1 condition hashes, 2-6 flag strings, 7 position, 8 rotation (degrees),
9 scale}]}` (formats/pla_areas.h `pla_place_add`). Studio adds an entry as a copy of one of the file's own (renamed, its
id the Arceus hash of `<area>/<kind>/<name>`, moved), the file written again whole:

    --mod <dir> plaplace <area> <kind> <copy of | -> <new name> x y z [yaw] [from=<area>]
    --mod <dir> plaitem <area> <item>@x,y,z[,yaw]... [copy=<entry>] [tag=<name>]

- Kinds: `item` (item spots), `search_item`, `landmark_item` (the trees and ore rocks you shake / break: field 2 its kind,
  8 its drop table), `mkrg` (Spiritomb's wisps), `unnn` (Unown), `balloon`, `ai_target`, `emitter` (field 2 an effect),
  `bg_parts`, `wormhole`. `from=` takes the entry from another area's file when this one is empty.
- Item spots: field 2 names an item object (resident_release #50314b165714ec47: `{0 key, 1 / 2 model / collision, 3, 4 the
  item}`); `plaitem` picks the game's object for the item (58 objects: ores, Apricorns, mushrooms, berries, Poke Balls...).
  An item none gives: `new_items=1` makes an object of its own (a copy of the first, "item_lz_<item>") AND its row in the
  game's item object registry (resident_release #a09597854bcf8f1f, 185 rows `{0 key, 1 / 2 model / collision, 3-5, 6 the
  item, 7 name}`): the game looks each spot's object up there with `unordered_map::at`, and a key missing there aborted the
  game as the area loaded (found 2026-11-26 with a Lua hook on the abort: f_7001be6d0c, the miss at 0x7001be7270; the
  object's row alone was the old "new item rows abort" and the "Jubilife aborts" dead ends - both the same missing key).
- Checked in game (the Obsidian Fieldlands, `testout/maps2/evidence/`): an item spot added in front of the player lay
  there and was picked up ("Iron Chunk x1"); a copied Apricorn tree (`landmark_item`) stood where put; a copy of a path torch's
  `emitter` (`#2`: by place - many entries are named "none") burns where put - the game's particle effects for maps. Jubilife
  Village (no item spots of its own): two spots from the Fieldlands' file (`from=ha_area01`), one a new object for item 1710,
  lay by the gate and the new one was picked up ("Poke Ball x1", `testout/maps2/evidence/pla_jubilife_*`). A wisp copy
  (`mkrg`) didn't show (its entry waits for FSYS_MKRG_ENABLE_PLACEMENT).

## Arceus interiors

Arceus has no scene files: an area is a row of the area table, a door a row of the door table (both in
`bin/archive/field/resident_release.gfpak`, formats/pla_areas.h). `plainterior` makes a whole new interior in one command,
as a copy of the photo studio (`ha_area00_s09`):

    --mod <dir> plainterior <area> <model.glb> <collision.glb | -> <x y z yaw> [exit=<x,y,z>] [outside=ha_area00] [name=<place name>]

- the model: the glTF imported over the studio's room model (`room_area00_s09_<tag>`, materials named `room_area00_s09_01` /
  `_04` get their pictures), into the studio's model pack;
- its Havok collision (`colbuild` of the collision glTF, else of the model; surfaces `attribute_*`), in `collision.gfpak`;
- the model's row in the bg_parts model table (`plamodeladd`: without one the map change aborts) and a placement file of
  the area's own with the room (`plabgparts`, the studio entry's name and id kept: renamed, it isn't created);
- empty placement files of its own (people, photo spots, events, cameras, limit walls - `plaempty`), a place name box
  (`plalocation`) and its text;
- the area row (`plaareaadd`): its bounds (fields 52 / 53, min and max corner - the player is kept inside them, and an
  arrival outside them fails), and its terrain pack `bin/archive/field/terrain/<area>.gfpak` with a navmesh of its own
  (the game opens that pack for every area and keeps the player on its navmesh): generated from the collision
  (*Navigation meshes* above; `navagent=radius,height,climb,slope`, `navobj=<file.obj>`), or `nav=rect` for the old one
  rectangle over the room (`navrect`);
- stair ramps in its collision: Arceus's player doesn't step up 0.25 m risers, so every rise up to the climb height gets a
  30 degree ramp laid on its step edges (`navgen_step_ramps`, a 0.1 m grid; walls and real slopes get none; `ramps=0`:
  none) - checked in game: up the test room's stairs to their platform;
- two doors (`pladooradd`): the way in standing in the outside area at x y z facing yaw, the way out where the studio's
  stands (`exit=` is that spot in the glTF's frame; you come out facing +x).

- water: glTF materials `water` / `water_<kind>` (as for Z-A rooms, *Water* above) become a model of their own imported over
  `ground_area01_s01_water01` with the game's Water material (kinds `pond` - that one, the default -, `lake` ground_area00_water02,
  `river` ground_area02_water01, `marsh`, `sea` ground_area01_water01; UVs planar at 1 / the game model's size, as the
  materials' UVScaleOffset tiles a whole lake's 0..1), its textures copied into the studio's pack (they live in other areas'
  packs), a model-table row (a copy of ground_area01_s01_water01's), a collision of its own with `attribute_water`
  (`attribute_pond` for marsh; the collision file's `water...` / `attribute_water` / `attribute_pond` triangles, else the
  model's water) and a second bg_parts entry - a copy of the room's (the studio's other entries are its photo screens and
  chair, only made with their events) with **field 6 = 1**, as Jubilife's own water entries (ground_area00_water01 / 03) have:
  without it the water's collision is a floor and the player walks on the surface. Checked in game against Jubilife's river
  (the player waist-deep on its bed): in the pool the player wades on the bottom of the shallow end (legs refracted, ripples
  and splashes at the feet); in the deep end they struggle and the game wipes them back to the shore (no swimming without a
  ride). Riding Basculegion on it wasn't tried (the test save has no ride). Navmeshes leave the water surface out.

### Arceus: big maps, fog and sky, moving parts, baked light (plainterior options)

    plainterior ... [tiles=<m>] [mover=<model.glb>@x,y,z[,x|y|z,degrees a second]]... [fog=near,far[,r,g,b]] [sky=r,g,b]
                    [time=Group/Param=v...] [light=Group/Param=v...] [weather=Group/Param=m...] [env] [bake=<bake.json>]
                    [beam=r,g,b[,glow[,opacity]]]

- **Big maps** (`tiles=64`): the model's triangles cut into square tiles (`split_tiles`, as Z-A's), each tile a model of its own
  with its own model-table row and bg_parts entry (the room's collision on the first; the others get a stand-in far below).
  A model with more than 64 materials is split the same way (before, only its first model was placed). Checked in game: the
  test hall in 10 tiles and a converted test map (internal) of 55 materials in 20 tiles load and draw whole. Arceus has no
  Trinity scenes: no culling / LOD settings or instancing were found for bg_parts (the model table's field 3 is a 4-entry LOD
  index list, `[0 1 2 2]` on the game's houses, with no distances; the engine picks them itself), so tiles are the lever.
- **Atmosphere**: an area's light is its *env set* (`bin/field/env/<set>/` in light.gfpak, named by the area row's field 21:
  `area.trlgt` - probes laid over `env/common/common.trlgt` -, `light_time_table.bin` - each value at each time of day -,
  `light_weather_table.bin` - what each of the 9 weathers multiplies it by -, and the two probe pictures). Any of these options
  gives the area a set of its own (a copy of the studio's; all five files: a set missing light_time_table.bin crashed the
  area's loading). `fog=` sets the time table's distance fog (Gradation/DepthGradNear, Far, Color) at every time of day;
  `sky=` its sky and cloud colours (an overcast sky); `time=` / `light=` / `weather=` any value of the time table, the
  area.trlgt or the weather table. Checked in game: `fog=1,18,1,0.05,0.05` filled the test hall with red fog from 1 m (fully
  red by 18 m); `fog=4,45,0.55,0.56,0.58 sky=0.45,0.46,0.48` a grey overcast day, the far end in grey haze; Gradation values
  put into area.trlgt, or the weather table's multipliers, changed nothing in an interior.
- **Moving parts** (`mover=`): the model imported over Jubilife's water wheel (objects_area00_riverside04, every vertex on
  its `jointroot`), the wheel's skeleton beside it, the wheel's motion set (.tracn / .tracp / .tracr / .tracs / .tracl - the
  .tracl has no name in the lists) copied and pointed at a generated .tranm turning `jointroot` (`za_mover_files` with
  `kPlaMoverBase`), its model row a copy of the wheel's (the row's field 9 names the .tracn: the game plays it, as the
  wheel's) and a bg_parts entry at its pivot. Checked in game: a fan 3 m up in the test hall turning at 45 degrees a second.
- **Light beams**: glTF materials named `lz_beam...` (in the room's model or a mover's) become copies of the photo studio's glass
  (`room_area00_s09_03`: Standard, render state `Blend`, alpha from its colour picture) glowing in the beam's colour -
  `beam=r,g,b,glow,opacity` (EmissionIntensity 3 and 0.3 by default; the template's EmissionIntensity 0 isn't stored in the file,
  so the value is appended). Their picture is the glTF's own (its alpha: how see-through - a fade along the cone), else a plain
  one at `opacity`. Arceus's field models have no Effect shader (Z-A's beams use t3_road_line_g's `lightshaft_glow01`); a
  survey of every material (`mtrfind -`: 2,562 Standard, 105 DepthFade, 50 Water, Unlit / Transparent only on Pokemon and
  people) found the blended Standard ones (windows, cave mouths) as the only see-through ones a field model can use.
  Checked in game: a cone from a lamp 5.5 m up down to the hall's floor, glowing and see-through, and a mover's horizontal beam
  sweeping across the walls (`testout/maps2/evidence/pla_light_beams.png`; kit `testout/maps2/kit/beam.py`).
- **Baked light** (`bake=<bake.json>`, the room file's bake settings): Arceus's rooms have no light maps - their light and
  shadow is in each material's AO map, on the colour's UVs. The room is baked (the light map atlas) and becomes one
  material on that atlas: its colour picture the room's own pictures resampled into it, its AO picture the baked light
  (the brightest 5% = 1, `"ao_floor"` 0.08 the darkest); `"into": "colour"` multiplies the light into the colour too. Checked
  in game: the AO picture is used, but the game's AO shades only the ambient part of its light (a wall facing away from the
  baked sun ~7% darker; the game's real-time light stays on top); with `"into": "colour"` the bake shows whole - the pillars'
  long shadows across the floor, walls away from the sun dark. The colour pictures come out at the bake's density (12 texels
  a metre in the test: patterns soften). Light beams (`lz_beam...`) are left out of the bake (v0.50): no light baked into
  them, no baked shadow from them - in Z-A's bake too they let the light through.

### Arceus room files and the Room Builder

`Tools > Room Builder` with Legends: Arceus open edits an Arceus room file (`mods/<mod>/rooms/<area>.json`, formats/pla_room.h
`pla_room_build`; CLI `--mod <dir> room <room.json>` builds the same) - everything above in one file:

```json
{"game": "arceus", "area": "ha_lzgui", "name": "Studio Hall", "model": "hall_beam.glb", "collision": "hall_col.glb",
 "door": {"outside": "ha_area00", "pos": [536.8, 60.7, 452.5], "yaw": 177.82}, "exit": [-38, 0, 0],
 "tiles": 0, "fog": {"near": 6, "far": 70, "color": [0.55, 0.56, 0.58]}, "sky": [0.45, 0.46, 0.48], "env": false,
 "time": {"Group/Param": [v]}, "light": {"Group/Param": [v]}, "weather": {"Group/Param": [m]},
 "beam": {"color": [1, 0.93, 0.75], "glow": 3, "opacity": 0.35}, "bake": {...bake settings, "ao_floor": 0.08, "into": "colour"},
 "navmesh": "auto" | "rect", "ramps": true, "new_items": true,
 "movers": [{"model": "lamp.glb", "pos": [-10, 4.5, 0], "axis": "y", "speed": 30}],
 "items": [{"item": 1613, "pos": [-33.5, 0.1, 1.2], "yaw": 0}],
 "placements": [{"area": "ha_area00", "kind": "item", "copy_of": "001", "from": "ha_area01", "pos": [538.5, 60.8, 456], "item": 1613}]}
```

- The window's sections: **Map** (area and place name, model, collision model, the way in - an area of the game and the spot,
  the way out in the model's frame, navmesh, stair ramps, tiles), **Atmosphere and light** (fog, overcast sky, an env set of its
  own, the light beams' colour / glow / opacity, baked light with its lamps), **Moving parts**, **Item spots in the room** (item
  number with its name; items no game object gives need *New item objects*), **In the open world** (placements of any kind in
  the game's areas: area, kind, the entry copied - a name or `#<n>` -, another area to copy from, place, yaw, item). The picture
  from above places the way out, the item spots and the moving parts (pick one, click).
- `items` are in the room's frame (moved with it); their file is the area's own empty one, so the first is a copy of the
  Fieldlands' item spot `001`. `placements` are in their area's frame, one file per area and kind.
- Checked in game (`testout/maps2/evidence/pla_gui_room_in_game.png`, `pla_room_builder_gui*.png`): a room built by the window
  (LS_TEST_ROOM, the window's own load and build): its door in Jubilife with an item spot added beside it, inside grey fog and an
  overcast sky, the light beam, the turning lamp's beam and two item spots (one a new object).

Checked in game: in through the new door, the room and its collision (slopes, stairs, dome, curved wall), the way out, save
and restart inside, and two such mods at once (PLARecomp branch interiors-pla: the runtime adds the files later mods add
to a pack). Doors need a save past the opening story (early on every door says "head to the Wallflower").
