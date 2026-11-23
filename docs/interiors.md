# New maps and interiors (Z-A)

A new interior is a map of its own, entered through a door, as the game's own buildings are. Research, findings and
the limits: `testout/interiors/RESEARCH.md` in the workspace (not in this repo). The CLI does it in four steps
(`formats/interior.h`), all into a mod (`--mod <mods/<name>/romfs>`):

1. `interiormodel <static field model.trmdl> <in.glb> <tag>` - the geometry as a model of the map's own, beside the base
   model (`<name>_<tag>.trmdl/.trmsh/.trmbf/.trmtr` + textures `<tag>_*.bntx`). glTF materials named after the base's
   materials go to their parts (field/model/t1/t1_i/t1_i003/t1_i003.trmdl has 8 opaque ones: floor01/02, wall01-04,
   obj01, symbol01). Baked light maps are switched off; the map's own light lights it.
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
  (`navrect`: one rectangle over the room - the game opens that pack for every area, and needs a navmesh in it);
- two doors (`pladooradd`): the way in standing in the outside area at x y z facing yaw, the way out where the studio's
  stands (`exit=` is that spot in the glTF's frame; you come out facing +x).

Checked in game: in through the new door, the room and its collision (slopes, stairs, dome, curved wall), the way out, save
and restart inside, and two such mods at once (PLARecomp branch interiors-pla: the runtime adds the files later mods add
to a pack). Doors need a save past the opening story (early on every door says "head to the Wallflower").
