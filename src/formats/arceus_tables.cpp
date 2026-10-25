#include "arceus_tables.h"

#include <vector>

namespace ls {

namespace {

// (63 areas surveyed: the parts' fields 3, 6 - 11 single bytes, 5 four; a placement's strings 2 - 6 mostly empty,
// some UTF-8 ("●=") - 5 and 6 never anything else, taken for strings)
const char *const kBgParts = R"(
    BgParts { 0 parts [Part] }
    Part { 0 name string; 1 id u64; 2 model u64; 3 f3 u8; 4 placements [Placement]; 5 f5 u32; 6 f6 u8; 7 f7 u8;
           8 f8 u8; 9 f9 u8; 10 f10 u8; 11 f11 u8 }
    Placement { 0 id u64; 1 f1 u64; 2 s2 string; 3 s3 string; 4 s4 string; 5 s5 string; 6 s6 string;
                7 position Vec3; 8 rotation Vec3; 9 scale Vec3 }
    Vec3 { 0 x f32; 1 y f32; 2 z f32 }
)";

// the game-data tables (a survey of every file, checked against known values: Pikachu 35/55/40/50/50/90, the moves'
// power and PP, the message files' names lining up with the ids; 1,233 files read and written back identical). f<id>:
// a field whose meaning isn't known
const struct { const char *path, *text; } kTables[] = {
    {"bin/pml/personal/personal_data_total.perbin", R"(
PersonalTable { 0 entries [Personal] }
Personal { 0 species u16; 1 form u16; 2 present bool; 3 type1 u8; 4 type2 u8;
           5 ability1 u16; 6 ability2 u16; 7 ability_hidden u16;
           8 hp u8; 9 atk u8; 10 def u8; 11 spa u8; 12 spd u8; 13 spe u8;
           14 gender_ratio u8; 15 growth_rate u8; 16 evo_stage u8; 17 catch_rate u8; 19 color u8;
           20 height_cm u16; 21 weight_hg u16;
           22 tm_bits0 u32; 23 tm_bits1 u32; 24 tm_bits2 u32; 25 tm_bits3 u32;
           26 tr_bits0 u32; 27 tr_bits1 u32; 28 tr_bits2 u32; 29 tr_bits3 u32; 30 tutor_bits u32;
           31 base_exp u16;
           32 ev_hp u8; 33 ev_atk u8; 34 ev_def u8; 35 ev_spa u8; 36 ev_spd u8; 37 ev_spe u8;
           38 item_common u16; 39 item_rare u16;
           41 egg_group1 u8; 42 egg_group2 u8; 43 hatch_species u16; 44 f44 u16; 45 f45 u8; 46 hatch_form u16;
           47 hatch_cycles u8; 48 base_friendship u8; 49 dex_hisui u16; 50 dev_no u16;
           51 dex_obsidian u32; 52 dex_crimson u32; 53 dex_cobalt u32; 54 dex_coronet u32; 55 dex_alabaster u32;
           56 move_shop_bits0 u32; 57 move_shop_bits1 u32 }
)"},
    {"bin/pml/waza/waza*.wazabin", R"(
Waza { 0 move_id u32; 1 can_use bool; 2 type u8; 3 quality u8; 4 category u8; 5 power u8; 6 accuracy u8; 7 pp u8;
       8 priority i8; 9 hit_max u8; 10 hit_min u8; 11 inflict u16; 12 inflict_percent u8; 13 inflict_count u8;
       14 inflict_turn_min u8; 15 inflict_turn_max u8; 16 crit_stage u8; 17 flinch_percent u8; 18 effect_sequence u16;
       19 recoil_drain i8; 20 heal i8; 21 target u8;
       22 stat1 u8; 23 stat2 u8; 24 stat3 u8; 25 stat1_stage i8; 26 stat2_stage i8; 27 stat3_stage i8;
       28 stat1_percent u8; 29 stat2_percent u8; 30 stat3_percent u8; 31 stat1_turns u8; 32 stat2_turns u8;
       34 max_move_power u8;
       35 flag_contact bool; 36 flag_charge bool; 37 flag_recharge bool; 38 flag_protect bool; 39 flag_reflectable bool;
       40 flag_snatch bool; 41 flag_mirror bool; 42 flag_punch bool; 43 flag_sound bool; 44 flag_gravity bool;
       45 flag_defrost bool; 46 flag_distance_triple bool; 47 flag_heal bool; 48 flag_ignore_substitute bool;
       49 flag_fail_sky_battle bool; 50 flag_animate_ally bool; 51 flag_dance bool; 52 flag_metronome bool;
       53 f53 u8; 54 f54 u8; 55 f55 u8; 56 f56 u8; 57 f57 u8; 58 f58 u8; 59 f59 u8; 60 f60 u8; 61 f61 u8;
       62 f62 u8; 63 f63 u8; 64 f64 u8; 65 f65 u8; 66 f66 u8; 67 status_power_percent u32; 68 f68 u8;
       69 f69 i32; 70 f70 i32; 71 f71 u32; 72 f72 u32; 73 f73 u32;
       74 agile_power u8; 75 agile_heal i8; 76 agile_inflict_turns u8; 77 agile_f77 u8; 78 agile_stat_turns u8;
       79 strong_power u8; 80 strong_accuracy u8; 81 strong_f81 u8; 82 strong_inflict_percent u8;
       83 strong_stat_percent u8; 84 strong_inflict_turns u8; 85 strong_f85 u8; 86 strong_stat_turns u8;
       87 strong_recoil_drain i32; 88 strong_heal i8; 89 strong_f89 u8 }
)"},
    {"bin/pml/evolution/evolution_data_total.evobin", R"(
EvolutionTable { 0 entries [EvolutionSet] }
EvolutionSet { 0 species u16; 1 form u16; 2 evolutions [Evolution] }
Evolution { 0 method u16; 1 argument u16; 2 species u16; 3 form u16; 4 level u16 }
)"},
    {"bin/pml/waza_oboe/waza_oboe_total.wazaoboe", R"(
LearnsetTable { 0 entries [Learnset] }
Learnset { 0 species u16; 1 form u16; 2 levelup_swsh [LearnSwsh]; 3 levelup [Learn] }
LearnSwsh { 0 level u16; 2 move u16 }
Learn { 0 level u16; 1 mastery_level u16; 2 move u16 }
)"},
    {"bin/appli/shop/bin/ha_shop_data.bin", R"(
ShopTable { 0 rows [ShopItem] }
ShopItem { 0 shop u64; 1 condition u64; 2 item u32 }
)"},
    {"bin/appli/wazaremember/bin/wazashop_table.bin", R"(
MoveShopTable { 0 rows [MoveShopItem] }
MoveShopItem { 0 slot u32; 1 move u32; 2 price u32; 3 condition u64 }
)"},
    {"bin/trainer/trdata_*.bin", R"(
Trainer { 0 trainer_id u64; 1 trainer_class u64; 2 trainer_type_label u64; 3 bgm string; 4 f4 string; 5 f5 string;
          6 f6 string; 7 f7 u64; 8 f8 u64; 9 f9 TrainerVec4; 10 f10 u32; 11 f11 u32; 12 f12 u32;
          16 f16 u8; 17 f17 u8; 18 f18 u8; 20 f20 u8; 21 f21 u8; 22 team [TrainerPoke] }
TrainerVec4 { 0 x f32; 1 y f32; 2 z f32; 3 w f32 }
TrainerPoke { 0 species u32; 1 form u32; 2 move1 TrainerMove; 3 move2 TrainerMove; 4 move3 TrainerMove;
              5 move4 TrainerMove; 6 level u32; 7 nature u32; 8 gender u32;
              9 effort0 u32; 10 effort1 u32; 11 effort2 u32; 12 effort3 u32; 13 effort4 u32; 14 effort5 u32; 16 f16 u8 }
TrainerMove { 0 move u32; 1 mastered bool }
)"},
};

bool path_matches(const std::string &path, const std::string &pat) {  // (one '*' at most)
    size_t star = pat.find('*');
    if (star == std::string::npos) return path == pat;
    std::string a = pat.substr(0, star), b = pat.substr(star + 1);
    return path.size() >= a.size() + b.size() && path.compare(0, a.size(), a) == 0 && path.compare(path.size() - b.size(), b.size(), b) == 0;
}

}  // namespace

const fb::Schema *arceus_schema(const std::string &path) {
    static fb::Schema bg;
    static bool made = false;
    static std::vector<fb::Schema> tables(sizeof kTables / sizeof *kTables);
    static std::vector<bool> ok(tables.size());
    if (!made) {
        std::string err;
        made = bg.from_text(kBgParts, err);
        for (size_t i = 0; i < tables.size(); i++) ok[i] = tables[i].from_text(kTables[i].text, err);
    }
    if (path.size() >= 12 && path.compare(path.size() - 12, 12, "bg_parts.bin") == 0) return made ? &bg : nullptr;
    for (size_t i = 0; i < tables.size(); i++) if (ok[i] && path_matches(path, kTables[i].path)) return &tables[i];
    return nullptr;
}

}  // namespace ls
