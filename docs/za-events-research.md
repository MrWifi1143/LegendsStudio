# Legends: Z-A events, triggers, quests, cutscenes and flags (research notes, 2026-10-24)

What the editor needs to know to give Z-A an Events / Quests editor like Arceus's. Found by reading the game's files
(through the editor's CLI) and its exe; addresses are Z-A 1.0's. Scratch tools and decoded dumps were left in the
session's job folder (`zaev/`: fbd.py schemaless dump, trig.py trigger parser, resolve.py name recovery).

## In short

Same design as Arceus, three differences:
- the event data is FlatBuffers **without** `.bfbs` schemas, but every name in it is a plain string (Arceus hashed them);
- trigger kinds and command kinds are numbers (u32 enums) - the exe holds no names for them;
- scripts are **Lua 5.4** (Arceus: 5.3), from Haxe, every identifier obfuscated to an FNV-1a hash, all events in one
  7.6 MB chunk, the name -> class lookup in `main.blua`.

| | Arceus | Z-A |
|---|---|---|
| Event scripts | `bin/haxe/release/event/*.blua`, one per event, Lua 5.3, readable names | `script/lua/bin/release/event_ik/event_ik.blua` (~1,700 events, one chunk), Lua 5.4, obfuscated |
| Script registry | `script_id_record_release.bin` | an if-chain factory in `script/lua/bin/release/main/main.blua` |
| Triggers | hashed kinds | `ik_event/bin/trigger/**/trigger_*.bin`: 5,750 triggers, 236 files, kinds 1..107, commands 1..163 |
| Story | WPHA_STORY + phase table | work `SYS_WORK_PHASE` + `ik_event/bin/phase/phase.bin` (192 phases); DLC `SYS_WORK_DLC_PHASE` + `dlc_phase.bin` (70) |
| Quests | quest_list_main / _sub | `ik_event/bin/quest/{main,sub,dlc,momiji}_quest.bin` (42 / 203 / 14 / 261), one schema |
| Flags / works | hashed | declared by name in `ik_event/bin/flag/*.bin` (7 lists) |
| NPC talk | npc_talk_table | `npc_talk_data.bin` (already in the editor) |
| Cutscenes | event scripts + cameras | timelines `ik_demo/**.trtml` + demo scene `.trscn` + cameras `.trcma` + `ik_chara/demo_cc_ir` animations |

## 1. Scripts

All event logic is data; the exe holds the engine (trigger kinds, commands, conditions, natives).
- Lua 5.4 embedded ("Lua 5.4" at 0x70031bb860), loading `script/lua/bin/release/` + `.blua` (0x700073b790).
- `event_ik.blua`: stripped; one main function, 144,436 instructions, 9,075 constants, 6,432 functions. Also
  `main.blua` (478 KB: framework, command wrappers, factory), `main_dynamic.blua`, `dll_util.blua`.
- Obfuscation (verified):
  - classes `"C" + FNV1a64("<package>.<Class>")` in upper-case hex; events `event_ik.` (`C72EF5A1F2D7C018F` =
    event_ik.Ev_d00_0000; 1,630 of 1,734 resolve), framework `main.<pkg>.`;
  - members `"S"` (static) / `"F"` (method) + FNV1a64(name), no package. Every event's entry: `FD8D5F3745B4B5174` =
    **mainBody**; some `OnEnd`. Commands: 28 of 440 names recovered (from main.blua's debug strings, e.g.
    "FObj_Set_Animation" = S64AD521A4557D4C8); the command library class `C0C062DE5AED06885` (130,664 calls) unnamed;
  - natives `c<8hex>.f<8hex>` (5,711, names obfuscated in the exe too: meaning from the bound C function).
- Data in scripts is plain: positions, NPC ids, 13,926 `msg_*` labels, motions, sounds, flags, demo paths.
- An event by name: trigger command 22 `["Ev_m01_0015", args]` -> `CFunc_CallEvent` (main.blua) ->
  `CC02AF3675D71B096.Create(name)` (`S988D7D0A4EEF693D`): a 16,751-instruction if-chain over 1,713 names returning
  `<class>.new()`. A new event = a class in event_ik **and** a branch in this factory.
- `ik_event/bin/event_control/event_control.bin` (1,659 rows): {0 name, 1 kind, 2..23 bools (unnamed), 8 the event's
  flag ("flag_Ev_m01_0015"), 12 message file ("main_01_01"), 18/19 sound states}. `event_xconst.bin`: 67 constants.
  `trigger_command_preset.bin`: 13 named command lists with `[param1]` placeholders (command 27).
- Reading them in the editor: `src/formats/luadec54` (5.4 reader + decompiler; `lua54 <file> locals` gives Lua that
  runs, checked by round trips of luac5.4 -s test programs) and `src/formats/za_lua` (names; `za_event_script`).
  CLI: `zalua <event> [all]`, `zalua list`, `zalua stats`, `zalua check [dir]`. Names: all 1,713 factory events by
  their hash (`event_ik.<name>`); members 372 of 1,222 (64% of uses) - the strings of the four chunks, then names
  made of parts of those found and a word list joined two or three at a time, every piece of every string two at a time (`Camera_Move_Angle`,
  `HideMessageWindow`, `FObj_LookAt_Pos`); framework classes (89, e.g. the command library `C0C062DE5AED06885`) and
  natives `c../f..` (8 hex digits; FNV-1a 32 and both halves of the 64-bit hash tried) still unnamed.
- Editing values (the Events panel's "Edit values" under "Its script"; CLI `zalua <event> ks`, `--mod <dir> zalua setk
  <event> <statement> <value #> <value>`): each statement's values - LOADK constants, LOADI / LOADF / EQI... numbers
  and LOADTRUE / LOADFALSE in the instruction, field names (keys) - changed with `lua54_set_const` (in place when the
  constant has that one use, else an equal or new constant for it; numbers past an instruction's reach made a constant:
  LOADI / LOADF -> LOADK, EQI -> EQK) and the whole chunk written back with `lua54_write` (byte-identical when
  unchanged). Refused: a new constant past an 8-bit operand (B / C) in functions with over 255 constants (mostly keys),
  a key longer than 40 bytes (field lookups take short strings only), LTI / LEI / GTI / GEI past -127..128.

## 2. Triggers

```
File{0:[Trigger{0:Body{0 kind u32, 1 [targets], 2 [Rule{0 [CondGroup{0 [Cond{0 name, 1 op, 2 [params], 3?, 4?}]}],
                                                       1 [CmdList{0 [Cmd{0 id u32, 1 [string params]}]}]}]}}]}
```
A rule runs when every group holds; a group holds when any of its conditions does. Operators: 0 always, 1 ==, 2 !=,
3 <, 4 <=, 5 >, 6 >=, 7 open range, 8 closed range (evaluator 0x7000066bac, table 0x7003393e7a; npc.cpp's
cond_holds matches). 82 condition names (strings): phase_, flag_, work_, force_, player_sex_, map_, time_*,
have_item/pokemon_*, last_lose_battle_, selected_waza_*, is_in_za_royale_mode, is_in_another_dimension...

Files loaded: `trigger_main_%02d` (chapters 00..10), `trigger/sub/trigger_%s` (%s = the quest id: all 203 sub quests,
plus sub_0301..0309), `trigger_dlc_%02d`, `trigger_global`, `trigger_map_t2`, trainer / wild / boss / last-battle
globals, two minigames. Fired by **0x70004e9e14** (kind 1..107) from 83 call sites, each a fixed kind.

Kinds (inferred from data): 1 talk to an NPC (1,328), 2 arrive in a map, 3 a door (mj_*), 4 examine a pos_* zone,
5 enter a pos_* zone (473), 10 after an event script with its result (709), 12/13 trainer battle won/lost, 20/21 rogue
Mega won/lost, 33/34/64 wild battle won/lost/caught, 35-37/49/50 shops, 38 leave a zone, 41 dimension box, 47 hologram
warp, 48 story stopper, 54/73 fainted/whited out, 57/65/76 a move on a field gimmick, 59/60 last battle, 74/96 battle
start / mid-battle, 28/29/40/67/70/97/102 in-battle HUD lines, 91-94/106 DLC, 98-101 minigame.

Commands (inferred): 3 say a line (speaker, file, label, window), 6/83/136 warp (83 continue point), 8 set flag
(1,794), 9 set work (1,731), 92/93 add to a work, 10 give/trade a Pokemon, 25/26 add/take item, **22 run an event**
(3,578), 23/53 trainer/wild battle, 27 command preset, 28/30 time, 31-33 HUD message, 35/47/36 tips, 46 sound/system
event, 51 weather, 55 shop, **58 set phase**, 61 set position, **65/123 complete a quest**, 66 gimmick animation,
73 door warp, 80 clothes, 86/106/125-128/146/147 spawners, 91 story checkpoint, 108/148 timers, 121 counter, 140 tag
partner.

Phases: `phase.bin` = {0 [Phase{0 number, 1 [CondGroup] (usually the flag_Ev_* of the event ending it), 2 [Cmd]}]};
e.g. 10000 <- flag_Ev_m01_0020, then sunny weather, SYS_FLAG_TRAVEL_BAG=FALSE, FLAG_PHOTOMODE_ENABLE. Advance:
0x7002ace9cc.

## 3. Quests

```
{0 id, 1 number, 4 bool, 5 work "SYS_WORK_QUEST_1", 6 title label, 7 category (1 main / 2 sub), 8 bool, 9 message file "sub_001",
 10 rewards [{0 kind (1 money / 2 item [no, count] / 6 momiji), 1 [params]}], 11 opens when [CondGroup],
 12 stages [{0 progress (1, 10, 20 ... 255), 1 outline label, 2 [CondGroup] step done (flag_Ev_sub_001_010),
            3 {0 purpose label, 1 [map marker {0 map, 1 target npc / pos, 2 [CondGroup]}]}}]}
```
A request (trigger_sub_0001.bin): talk with the quest work at 1 -> Ev_sub_001_001; at 10 -> Ev_sub_001_010; a kind-10
trigger after it sets flag_Ev_sub_001_010, trades (command 10) and completes it (`65 sub_0001`); at 255 the NPC's lines
change. Opened elsewhere by `9 SYS_WORK_QUEST_1 1`. Quest works declared in `quest_work.bin`.

## 4. Cutscenes

`ik_demo/{ev,ee,sd}/<id>/<id>.trtml` (18 story demos, 256 "ee": Megas, catches, rogue Megas; 9 system), schemaless but
self-describing: tracks (an object, "d030.tr0002_00_m") with clips (a command - "Animation/SetInt",
"Model/SetVisibility", "Fade/SetFadeIn", "Title/Message/ShowMessageWindow" - start/end frames, named parameters),
gender variants; root: length in frames, the demo scene `world/ik_scene/parts/demo/ev/d030_/d030_0.trscn`, effect
templates. The demo scene holds a CameraEntity with a CameraAnimationComponent per cut (`*_cam_c01.trcma`...) and the
characters (CharacterCreationMasterComponent + the DemoObjectBehavior script); per-cut animations
`ik_chara/demo_cc_ir/<chara>/d031_*_anim_cNN.tranm`; `demo_player_array.bin` (has a schema) the outfit parts per demo.
Started from scripts (the timeline path as a constant), the DemoPlay event, command 27. Most cutscenes are scripted
FObj / camera commands, as in Arceus.

## 5. Flags and works

Declared by name in `ik_event/bin/flag/`: event_flag 1,527 (flag_Ev_*, story), system_flag 687, system_work 63,
quest_work 322, momiji_work 264, temp_flag 65, temp_work 64. At run time: maps keyed by FNV-1a 64 of the name (work
manager 0x7003ec3328, getter 0x700048b3b0, setter 0x700092dca0 - never inserts: a name must be declared to exist).
Set by commands 8/9/92/93/58, phases, natives, event_control field 8. Open: the save is encrypted - whether flags are
stored by hash or by list position is unknown (test before adding flags anywhere but at a list's end).

## 6. Feasibility

| Piece | Show | Edit values | Add new |
|---|---|---|---|
| Triggers | easy | easy | easy: a hand-written schema (like npc.cpp's talk schema) + fb/grow; a new quest's trigger_sub_<id> loads by id |
| Phases | easy | easy | easy |
| Quests | easy | easy | easy-moderate (a quest_work name, message labels, triggers) |
| Flag / work lists | easy | - | moderate: append only, check the save keeps them |
| event_control | easy | easy (bools unnamed) | easy |
| Lua 5.4 scripts | moderate (5.4 undump/decompiler + de-obfuscation) | moderate (constant patches) | moderate-hard (clone a class + a factory branch; compiling needs Lua 5.4 beside 5.3) |
| Playing events in the editor | hard (the ~400 commands and natives mapped) | - | - |
| Timelines (.trtml) | easy-moderate | moderate | hard (copy and retarget only) |

## 7. Plan

1. `za_events.{h,cpp}`: schemas for triggers, phases, quests, flag lists, event_control, xconst, presets; CLI
   zatriggers / zaquests / zaphases + roundtrips; `za_eventkinds.inc` from the tables above.
2. A read-only Z-A Events panel: the story (phase -> its flag -> the events setting it), events by chapter / quest /
   DLC, each with its triggers, what follows, its event_control row, the quests testing its flag; the NPC panel's
   events; zones in the level view once pos_* / mj_* are found.
3. Editing triggers, phases and quests (conditions with the npcpanel editor, a typed form per command), duplicates,
   "New request from this one", Start / Step / Complete it (commands 9 / 65); in-game checks (talk trigger, a request
   opening and completing, a new flag surviving a save).
4. Lua 5.4 reading (undump + decompiler + de-obfuscator with a user-editable name map).
5. Script editing (constants, then new events: class clone + factory branch; optionally Lua 5.4 to compile source).
6. A timeline viewer, then frame / label / visibility edits.
7. Playing events in the editor (name the commands and natives from their registrations).

Zones (found after the first pass): `world/ik_scene/system/field_system/placement_data_/placement_data_0.trscn`,
trinity_PlacementRegistry entries - one {0 [{0 name, 1 u32, 2 template "objtmp_pos_box" / "_box_wall" /
"_box_interact" / "_shpere" / "_quest_pin"}]} (807, the shape), one {0 [{0 name, 1 map "t1" / "t1_i001_2", 2 [variant {0
"<name>_pos", 1 {0 u8, 1 condition {0 name, 1 op, 2 [params]}}}]}]} (774, when each is there), one {0 [{0 "<name>_pos",
1 position Vec3 struct, 2 rotation Vec3 struct, 3 [params: "1.000", [53], "2.5" - sizes?]}]} (509; e.g.
pos_t1_byebye_000 at -794.1 1.1 -904.8). Checked in the game: trigger_main_01 #32 (walk into
pos_t1_stopper_010350_010) pointed at Ev_m01_0015 by the editor - warping into the zone played the opening cutscene.
Still open: drawing these zones in the level view; the gift Pokemon table (`sub_addpoke_*`) wasn't found; flag storage in the save; event_control's / trigger_command_option's unnamed bools; naming the 107 kinds from
their 83 fire sites.

## 8. New NPCs (tested in game 2026-10-29, not shipped)

What a Z-A NPC is: a spawner object in an area's NPC spawner scene (an ObjectTemplate of placement_npc_spawner_object
.trsot, its name in field 0 - no id or hash of it anywhere else in the scene) named by a SpawnerObjectInfo.objectName in
placement_npc_spawner_data (47 groups by kind, not by hash), under the AppearingCondition it shows with.
- A copy of the spawner object under the **same name** shows in the game - in place of the original (one NPC per
  name: the copy, the later one in the scene, wins). That's the editor's Copy / Add > NPC today.
- A copy under a **new name** never shows: with an entry of its own (the original's copied, new id, the new name only,
  its talk entry copied), or with the new name added beside the original's in the original's entry; with a longer
  name (appended to the object's data) or one of the same length (in place). The original keeps showing every time.
  Checked at a phase-10100 townsperson in Lumiose (spawner_npc_talk_A01_r04_1700_010), its look changed for the copy.
So the game takes spawner object names from somewhere else as well - not this scene (the name occurs once in it) nor
the spawner table. Next: find where the spawner system gets its object list (the code reading
placement_npc_spawner_data's objectName and the scene's spawner objects), before a new NPC can be made.


### 2026-11-11: where the spawner objects really are (not solved yet)

- Lumiose's spawner objects are in **three** kinds of file: the ten chapter scenes
  (`t1_gimmick/t1_placement_npc_spawner_chapter_NN_/..._0.trscn`, which the editor shows and edits), a merged scene
  `t1_gimmick/t1_placement_npc_spawner_/t1_placement_npc_spawner_0.trscn` (3,224 spawner objects - every chapter's; it
  wasn't in the editor's names), and an unnamed table **#752ab534177be8ca** (1,080,600 bytes):
  `{0 [group {0 [{0 object name, 1 position {x, y, z}, 2 rotation {x, y, z}}]}]}`, 158 groups (one per spawner scene,
  it seems), each spawner object's name and place. The townsperson's scene entry id (3d03d80b8d57f928) is only in the
  chapter scenes and the merged one; its name only in those, the spawner table and #752ab534177be8ca.
- Checked in game: a renamed copy added to the **merged** scene with its own spawner entry (CLI `zanpcnew`) doesn't
  show either. Next: the same with the copy's name and position added to #752ab534177be8ca - which needs its path for
  the mod (the recomps' LayeredFS replaces files by path; brute force over likely names found nothing). Ways to get it:
  a Legends Lua hook on the game's FNV-1a of paths logging the string that hashes to 752ab534177be8ca, or the code
  around the exe string "placement_npc_spawner_streaming".
- (A test harness note: something on this machine sends SIGTERM to lasrecomp processes now and then; the editor's
  Oodle decoder is restarted when that happens.)
