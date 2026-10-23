// The game's executable (exefs/main, NSO): its segments unpacked into one image, read for the file paths its code
// names (tables are named there without their extension: Names::discover tries the usual ones).
#pragma once
#include <string>

#include "../core/bytes.h"

namespace ls {

bool nso_image(const std::string &path, Bytes &image, std::string &err);

}  // namespace ls
