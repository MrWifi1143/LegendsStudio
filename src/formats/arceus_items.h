// Legends: Arceus's item data, bin/pml/item/item.dat (not FlatBuffers; docs/arceus-tables.md): u16 counts (items,
// index, records, machines), at 0x48 the records' offset, at 0x4C a u16 per item id - its record - then 60-byte
// records. Each item's numbers edited in place.
#pragma once
#include <cstdint>
#include <vector>

#include "../core/bytes.h"

namespace ls {

struct ItemField { const char *name; uint16_t off; uint8_t size; const char *note; };
const std::vector<ItemField> &item_fields();  // (the record's known fields)

struct ItemTable {
    bool parse(const Bytes &b);
    size_t items = 0, records = 0, rec_off = 0;
    long record(const Bytes &b, size_t item) const;  // its record's offset in b, -1 none (an item without data)
};
uint32_t item_get(const Bytes &b, long rec, const ItemField &f);
void item_set(Bytes &b, long rec, const ItemField &f, uint32_t v);

}  // namespace ls
