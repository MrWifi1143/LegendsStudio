# Outfit Builder

New player clothes for a mod, made from the game's own items: recoloured, renamed, priced, sold where the base item is
sold (or in a lineup of your choice), owned from the start if you like, and - in Arceus - with a model of your own.
Nothing is replaced: the items are added next to the game's.

**Tools > Outfit Builder** (or `legends-studio-cli <romfs> --mod mods/<mod>/romfs outfits build mods/<mod>/outfits.ini`).
The items live in `mods/<mod>/outfits.ini`; every build makes the mod's files again from the game's own, so it can be
run as often as you like. `outfits bases [slot]` lists the items to start from (name, colour, price, colour layers).

```ini
mod = My Clothes

[item ruby_kimono]          # the key: the item's ids and names are made from it (and the mod's name) - keep it
slot = top                  # hat top bottom overall shoes glasses
base = tps0003_00_kimono_purple
name = Ruby Kimono          # shown name (empty: the base's)
color_name = Ruby           # shown colour name
price = 1200
color1 = 200 20 60          # Arceus: the item's three colour layers (empty: the base's)
shop = yes                  # sold where the base is sold
lineup = FSYS_CLOTH_LINEUP_VALID_1   # (optional) sold under this lineup flag instead
start = no                  # owned from the start (every save)
model = /path/to/top.glb    # (optional, Arceus) a model of its own, rigged to the player's skeleton
texture = /path/to/top.png  # (optional, Arceus) its colour map
```

## Legends: Arceus (works, checked in the game)

* `bin/chara/table/dressup_table_p1.bin` / `_p2.bin` (male / female) get a copy of the base's entry each: a new name
  (`<base model>_ls<hash>`), a free index of its kind (from the key's hash: the same every build), price, colours,
  lineup flag, name labels. The tables are rebuilt losslessly (a build with no items gives the game's entries back field
  for field). Names go into `common/dressup_item_name.dat` in every language.
* The colours are the table's: three RGB layers (fields 11-13, 16-18, 21-23). Which ones an item shows depends on its
  model (the base's are filled in; a layer the base leaves black usually isn't used - the Warm Cap's band is layer 2).
* The save owns an item by its index: a byte per item per kind (hats/tops/bottoms/shoes 200, dresses/glasses 100; the
  game uses 153 / 142 / 142 / 127 / 84 / 60) - new items fit the game's own saves.
* **Owned from the start** writes `mods/<mod>/lua/studio_outfits.lua` (Legends Lua, switch it on in the start screen's
  Mods page): while playing, the game keeps ownership in its own object, not in the save's block, so the script puts
  the items there every few seconds; the game saves them with everything else.
* **A model of its own**: the base model's pack is copied as a new one
  (`bin/archive/chara/data/pc/<body>/model/<kind>/<new>.gfpak`), the custom geometry imported over it (weights by the
  player body's joint names - export a base item with File > Export to get a rigged starting point), the PNG as its
  colour map. The table's colours still tint it: white keeps the texture as painted.
* Checked: shop (name, colour, price, purchase, "Already purchased"), wardrobe (Change clothing), the player in the field
  (both bodies), save + restart, owned-from-start on a save that never bought them, a custom model posed in the field.
  Evidence in the workspace's testout/outfits.

## Legends: Z-A (works, checked in the game)

* `world/exl/dress_up_data/dress_up_data/dress_up_data.bin` gets an entry: its own id in the base item's range (kind x
  1,000,000 + item x 10,000, a look 90-99 and a colour from the key's hash; the table stays sorted by id - the game
  looks items up by it), its name as a group of its own (`dress_up_group_data.bin` + a label), its colour label, price.
* The game finds a worn look **by its name** - `<item>_<.trmmt variation>_r<NN>_c<NN>` (`_<NN>` for one-option items):
  the item's look name is `<item>_ls<hash>_<the base's options>` - in the body's look list:
  `ik_chara/savm_pc/p1_<kind>/p1_<kind>.ccdatam` (male; not in the usual file lists), `p2_<kind>/` (female), the
  kind's own (`hdw/hdw.ccdatam`...) for unisex items. Every list gets the line; without it a worn new look keeps the
  loading screen up forever (found with a heap scan: the male list was in memory, its file name nowhere).
* The `.ccdata` (each body) gets a variant, the model's `.trmmt` a variation of its own (the file rebuilt whole - a
  variation copied in place with shared tables never loads; the shape checked against all 185 clothing .trmmt files:
  `outfits trmmtcheck` + testout's tools/trmmt_shape_check.py) on a new `.trmtr` whose palette (ColorTableMap, a new
  64x4 BNTX) has the item's layer columns (BaseColorIndex1-4 as the base's options resolve them) in the new colours.
* Sold in every lineup that sells the base (or the named one), `force_condition`.
* **Owned from the start**: the same Legends Lua script; Z-A keeps ownership in one object (vtables 0x7003d5a228 /
  0x7003d5a278, +0x20 an array of {id, flags} records, a range per kind) - the script adds {id, 0x11}.
* Checked: a boutique sells it (name, colour, price, purchase, "All Collected"), the Outfit screen lists it, it renders
  on both bodies, save + restart keep it (a save with it worn loads), a start-owned hat shows in the Outfit screen.
* Not done: custom models in Z-A (the base's model is used).

## Several outfit mods at once

Each outfit mod carries whole copies of the clothing files it adds to. With the recomp's mod merging
(`runtime/modmerge.c`, branches outfits-merge-za / outfits-merge-pla on top of the quest-native branches) two or more
outfit mods on together are merged at load: Z-A `dress_up_data.bin` (by id, kept sorted), the group data, the look
lists (`.ccdatam`), `.ccdata` variants, `.trmmt` variations and the shop lineups (a lineup both mods add to gets both
mods' items); Arceus `dressup_table_p1/p2.bin` (by name); the item names (message files, by label) in both. Checked in
the game: two Z-A mods adding vests to the same base item - the later mod's vest is worn and both mods' items share a
boutique; two Arceus mods' items side by side at the Clothier. Without that runtime the first mod's files win.
