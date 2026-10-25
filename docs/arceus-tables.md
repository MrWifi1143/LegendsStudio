# Legends: Arceus's game-data tables (research notes, 2026-10-24)

Arceus ships no FlatBuffers schemas. The editor's own (src/formats/arceus_tables.cpp) were worked out from the files
and checked against known values and the message files (monsname = species id, wazaname = move id, itemname = item id,
tokusei = ability id, typename = type id). All 1,233 files (personal, evolution, learnsets, shop, move tutor, 851 moves,
377 trainers) read with no field the schemas don't name, and written back identical. `f<id>`: meaning unknown.

## Species: bin/pml/personal/personal_data_total.perbin
1,276 rows, one per (species, form), sorted; 318 with `present` (the Hisui dex). The rest are placeholders (Bulbasaur
isn't in Arceus). Fields: 0 species, 1 form, 2 present, 3/4 type1/type2, 5/6/7 abilities (hidden last), 8-13 base stats
(HP Atk Def SpA SpD Spe: Pikachu 35/55/40/50/50/90), 14 gender ratio (0 male only, 254 female only, 255 genderless),
15 growth rate, 16 evolution stage, 17 catch rate, 19 colour, 20 height cm, 21 weight hg, 22-29 Sword/Shield TM / TR
bits (left over), 30 tutor bits, 31 base exp, 32-37 EV yield, 38/39 held items (common / rare), 41/42 egg groups,
43 hatch species, 44 f44, 45 f45, 46 hatch form, 47 hatch cycles, 48 base friendship, 49 Hisui dex number, 50 the model
number (pm####; 1001-1007 for the new species), 51-55 the five areas' dex numbers, 56/57 move-shop bits (bit n =
wazashop slot n+1).

Enums: types 0 Normal, 1 Fighting, 2 Flying, 3 Poison, 4 Ground, 5 Rock, 6 Bug, 7 Ghost, 8 Steel, 9 Fire, 10 Water,
11 Grass, 12 Electric, 13 Psychic, 14 Ice, 15 Dragon, 16 Dark, 17 Fairy. Growth 0 Medium Fast, 1 Erratic,
2 Fluctuating, 3 Medium Slow, 4 Fast, 5 Slow. Colour 0 Red, 1 Blue, 2 Yellow, 3 Green, 4 Black, 5 Brown, 6 Purple,
7 Gray, 8 White, 9 Pink. Egg groups 1 Monster, 2 Water 1, 3 Bug, 4 Flying, 5 Field, 6 Fairy, 7 Grass, 8 Human-Like,
9 Water 3, 10 Mineral, 11 Amorphous, 12 Water 2, 13 Ditto, 14 Dragon, 15 Undiscovered.

## Moves: bin/pml/waza/waza<NNNN>.wazabin (851 files)
0 id, 1 can_use (in Arceus), 2 type, 3 quality, 4 category (0 status, 1 physical, 2 special), 5 power, 6 accuracy
(101 never misses), 7 PP, 8 priority, 9/10 hits max/min, 11 inflict (1 paralysis, 4 burn, 5 poison, 6 drowsy,
7 frostbite, 48 splinters, 65535 random), 12 inflict %, 13-15 its count / turns, 16 crit stage, 17 flinch %,
18 effect handler, 19 recoil / drain %, 20 heal %, 21 target, 22-32 stat changes (stat, stage, %, turns), 34 Max Move
power (left over), 35-52 flags (contact, charge, recharge, protect, reflectable, snatch, mirror, punch, sound, gravity,
defrost, triple, heal, ignore substitute, sky battle, ally, dance, metronome). Arceus's own: 74-78 the Agile style's
values, 79-88 the Strong style's (power, accuracy, inflict %, stat %, turns, recoil / drain, heal), 67 power % on a
statused target (Hex 200); 53-73's others unknown. Arceus rebalanced moves: Tackle PP 30, Thunderbolt 80.

## Evolutions: bin/pml/evolution/evolution_data_total.evobin
1,276 sets by (species, form): {0 species, 1 form, 2 [evolution {0 method, 1 argument (item / move / type), 2 species,
3 form, 4 level}]}. Methods: 1 friendship, 2 by day, 3 at night, 4 level, 5 trade, 8 item, 12/13 Wurmple, 17/18 item
male / female, 21 knows a move, 22 with a teammate, 23/24 level male / female, 25 magnetic field, 26 moss rock, 27 ice
rock, 29 affection + a move type, 31 level in rain; Arceus's: 48 item by day, 49 item at night, 50 item under a full
moon, 51 Agile style uses, 52 Strong style uses, 53/54 recoil damage male / female.

## Learnsets: bin/pml/waza_oboe/waza_oboe_total.wazaoboe
By (species, form): 3 [{0 level, 1 mastery level, 2 move}] (2: Sword/Shield's, left over).

## Shops: bin/appli/shop/bin/ha_shop_data.bin, the tutor: bin/appli/wazaremember/bin/wazashop_table.bin
Shop rows {0 shop (hash), 1 unlock flag (hash; fnv("") none), 2 item}: shop_base_01, shop_heart_01 (Merit Points),
shop_icho_01 (berries)... unlocks FSYS_UPDATE_ITEM_SHOP_2..5 and the like. Prices are in item.dat. Tutor rows
{0 slot, 1 move, 2 price, 3 condition}.

## Trainers: bin/trainer/trdata_*.bin (377)
0 id (fnv of the file's name), 1 class, 2 type label, 3 BGM, 22 team [{0 species, 1 form, 2-5 moves {0 move,
1 mastered}, 6 level, 7 nature, 8 gender, 9-14 effort levels}]; the other header fields unknown.

## item.dat (not FlatBuffers)
u16 counts (items 1,829, index 1,832, records 807, machines 200); at 0x48 u32 records offset (0x1414); 0x4C u16 index
[item id -> record]; 0xE9C the Sword/Shield TM list; records of 60 bytes from 0x1414: 0x00 price (Poke Ball 200, Great Ball 600, Potion 200, Rare Candy 10000), 0x08 Merit Point
price, 0x0C/0x0D held effect / argument, 0x0F natural gift power, 0x10 its type (low 5 bits), 0x12 fling power,
0x16 pocket, 0x18 sort index, 0x1A icon item, 0x1C max stack, 0x20-0x3B use-effect parameters (0x31 HP restored).
The Inspector's Items tab edits these.

## grow_table/grow_0N.bin
101 u32: the total EXP at levels 0-100 for growth rate N (06 and 07 copy Medium Fast).

## What can be edited safely
Scalars present in a file: in place (the rest of the file stays the game's). A field the file leaves out (at its
default, e.g. type1 0) needs a rebuild: the game loads rebuilt tables (checked: personal and a move rebuilt, the game in the field). Never add or remove personal / evolution / learnset rows
(found by position). Hashes are FNV-1a 64 (basis 0xcbf29ce484222645).
