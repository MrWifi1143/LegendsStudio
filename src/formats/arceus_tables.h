// Arceus ships no schemas for its tables: the ones the editor rewrites (objects added, copied, removed) are written
// out here, field by field, from a survey of every area's file (each field's size, and what its offsets point to).
//   bin/field/param/placement/<area>/bg_parts/bg_parts.bin: the area's props - a part per model, its placements
//   and the game-data tables: personal (species), waza (moves), evolutions, learnsets, shops, the move tutor, trainers
#pragma once
#include <string>

#include "../fb/reflection.h"

namespace ls {

const fb::Schema *arceus_schema(const std::string &path);  // nullptr: none for that file

}  // namespace ls
