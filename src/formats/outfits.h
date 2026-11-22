// New player clothes as a mod (the Outfit Builder): items made from one of the game's own, recoloured or with their own
// model, added to the game's clothing data - never in place of an item - so they show in the wardrobe and the shops.
//
// Legends: Arceus (docs/outfits.md): bin/chara/table/dressup_table_p1.bin (male body) / _p2.bin (female) list every
// item variant {0 name "p1_tps0003_00_kimono_purple", 3 name label (FNV of a common/dressup_item_name.dat label),
// 5 colour label, 7 price, 8 index in its kind, 9 shop lineup flag (FNV of an FSYS_CLOTH_LINEUP_* system flag),
// 11-13 / 16-18 / 21-23 three RGB colours, 27-36 the model per slot (hair face eyebrows eyewear hat tops bottoms dress
// shoes bag; "x" takes that slot off), 39-44 pattern texture, 50}. The save owns an item by its index: one u8 per
// item (1 no, 2 yes) in a block per kind (PKHeX's KFashionUnlocked*). A new item = a new entry in both tables (same
// name but the body prefix), a free index, its own labels.
// Legends: Z-A: world/exl/dress_up_data/dress_up_data/dress_up_data.bin {0 id (kind x 1,000,000 + ...), 1 group,
// 2 kind, 3 variant name (ik_chara/savm_pc/<kind>/<kind>.ccdatam), 4/5 colour kinds, 6/7 colour labels, 9 price,
// 10 sort}; the save owns an item by id ({u32 id, u32 flags} lists per kind); shops list ids in
// world/exl/shop/shop_dress_up_lineup/shop_dress_up_lineup.bin. NOT WORKING YET in Z-A: the game builds the player from
// the worn variant's NAME (<item>_<.trmmt variation>_r<NN>_c<NN>) - a new variation in a rebuilt .trmmt renders (checked
// with a vanilla variant moved onto it) - but a variant name the game's own lists don't have never resolves (the loading
// screen waits, dress_up_data.bin is read again and again): something besides the tables above lists them.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../vfs/game.h"

namespace ls {

struct OutfitItem {
    std::string key;            // the modder's own short name for it ("ruby_kimono"): the item's ids are made from it
    std::string slot;           // hat top bottom overall shoes glasses (Z-A also gloves legwear bag accessory)
    std::string base;           // the game item it starts from (its variant name, body prefix optional)
    std::string name;           // shown name ("" the base's)
    std::string color_name;     // shown colour name ("" the base's)
    int price = -1;             // (-1 the base's)
    // its colours (-1: the base's): Arceus the table's three colour layers; Z-A the clothing's palette layers 1-4
    int rgb[4][3] = {{-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}};
    bool shop = true;           // sold where the base is sold (else only owned)
    std::string lineup;         // Arceus: the lineup flag it's sold under ("" the base's); Z-A: the shop lineup
    bool start = false;         // owned from the start (every save)
    std::string model;          // a custom model (.glb / .gltf / .obj, rigged to the player's skeleton): "" the base's
    std::string texture;        // a custom texture (PNG, its colour map) for the custom model
};

struct OutfitSet {
    std::string mod;                   // the mod's name (part of every id)
    bool experimental = false;         // (Z-A: built only when set - a new Z-A item worn keeps the game loading forever,
                                       // docs/outfits.md; the data is right as far as known, the game's lookup isn't found)
    std::vector<OutfitItem> items;
    bool load(const std::string &ini, std::string &err);
    bool save(const std::string &ini, std::string &err) const;
};

struct OutfitBase {           // an item a new one can start from
    std::string variant;      // its variant name, body prefix dropped ("tps0003_00_kimono_purple")
    std::string slot;
    std::string name, color;  // its shown name and colour (English)
    int price = 0;
    int rgb[3][3] = {};
};
std::vector<OutfitBase> outfit_bases(Game &g, const std::string &slot);  // ("" every slot)
const std::vector<std::string> &outfit_slots(GameKind k);

struct OutfitBuilt {          // what an item became
    std::string key, slot, names[2];  // (its variant names: male, female body)
    uint64_t hash[2] = {};      // (FNV-1a of those: what the save's worn data holds)
    uint32_t index = 0;         // Arceus: its index in its kind (the save's unlock byte); Z-A: its id
    uint32_t save_block = 0;    // the save block that owns it
    bool start = false;         // (owned from the start: in the grant script)
};
struct OutfitResult {
    std::vector<OutfitBuilt> built;
    std::vector<std::string> files;  // (written into the mod)
    std::string log;
};

// every item of the set into the active mod (g.set_mod): the clothing tables rebuilt from the game's own with the
// items appended, their names in every language, the start-owned grant script (lua/studio_outfits.lua)
bool outfit_build(Game &g, const OutfitSet &set, OutfitResult &r, std::string &err);

}  // namespace ls
