#include "arceus_items.h"

#include <cstring>

namespace ls {

const std::vector<ItemField> &item_fields() {
    static const std::vector<ItemField> f = {
        {"price", 0x00, 4, "in the shops (Poke Ball 200, Great Ball 600, Rare Candy 10000)"},
        {"price_mp", 0x08, 4, "in Merit Points (1: none)"},
        {"held_effect", 0x0C, 1, "what holding it does"},
        {"held_argument", 0x0D, 1, "how much (Sitrus Berry 25)"},
        {"natural_gift_power", 0x0F, 1, "berries"},
        {"natural_gift_type", 0x10, 1, "berries (low 5 bits: a type)"},
        {"fling_power", 0x12, 1, ""},
        {"pocket", 0x16, 1, "1 medicine, 2 held items, 3 materials, 5 balls, 8 berries, 10 recipes, 11 battle items"},
        {"sort_index", 0x18, 2, "its place in the bag"},
        {"icon_item", 0x1A, 2, "the item whose icon it shows"},
        {"max_stack", 0x1C, 2, "how many the bag holds"},
        {"hp_restored", 0x31, 1, "healing items (Potion 60; 255 all, 254 half)"},
    };
    return f;
}

static uint32_t rd(const Bytes &b, size_t at, size_t n) {
    uint32_t v = 0;
    if (at + n <= b.size()) std::memcpy(&v, b.data() + at, n);
    return v;
}

bool ItemTable::parse(const Bytes &b) {
    if (b.size() < 0x50) return false;
    items = rd(b, 2, 2), records = rd(b, 4, 2), rec_off = rd(b, 0x48, 4);
    return rec_off + records * 60 <= b.size() && 0x4C + items * 2 <= rec_off;
}

long ItemTable::record(const Bytes &b, size_t item) const {
    if (item >= items) return -1;
    size_t r = rd(b, 0x4C + item * 2, 2);
    return r < records ? (long)(rec_off + r * 60) : -1;
}

uint32_t item_get(const Bytes &b, long rec, const ItemField &f) { return rec < 0 ? 0 : rd(b, (size_t)rec + f.off, f.size); }

void item_set(Bytes &b, long rec, const ItemField &f, uint32_t v) {
    if (rec >= 0 && (size_t)rec + f.off + f.size <= b.size()) std::memcpy(b.data() + rec + f.off, &v, f.size);
}

}  // namespace ls
