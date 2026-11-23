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

Two mods' rows and doors are merged by the runtime (ZARecomp branch `interiors-za`, runtime/modmerge.c).
`colscan [path part]` lists the collision components of the game's scenes (research).
