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

## Legends: Z-A (experimental - not working in the game yet)

The builder writes everything the data has: `dress_up_data.bin` (an entry with its own id in the base's item range,
the table kept sorted by id), a group with the new name, colour labels, the base's shop lineups, the `.ccdatam` line,
a `.ccdata` variant per body, a new `.trmmt` variation (the file rebuilt whole) on a new `.trmtr` whose palette
(ColorTableMap, a new 64x4 BNTX) has the item's layer columns in the new colours.

What was found in the game:
* The player is built from the worn variant's **name**: `<item>_<.trmmt variation>_r<NN>_c<NN>` (or `_<NN>` for
  one-option items) - the `.ccdata` and `.trmmt` are read by path from the item part, the `.ccdatam` is never read.
* A `.trmmt` grown by copying a variation in place (fb::grow) never loads; rebuilt whole it does: a vanilla variant moved
  onto a new variation (`LS_ZA_TEST_REMAPVANILLA=1`, with `LS_ZA_TEST_SAMETRMTR=1`) renders.
* But a **variant name the game's own lists don't have** never resolves: wearing it (ours, or even an unlisted vanilla-
  style `normal_r00_c25`) keeps the loading screen up while `dress_up_data.bin` is read again and again. Something
  besides `dress_up_data` / the group table / the `.ccdatam` lists the known variants - not found yet. Until it is, Z-A
  builds need `experimental = yes`, and a new item must never be worn on a save you care about (the save keeps it).
