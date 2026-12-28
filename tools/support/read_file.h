#pragma once

#include <cstdio>
#include <string>

#include "hw/read_file.h"

namespace bn::tools {

// Reads the whole file at `path` into `contents`. If it cannot read the file,
// it reports that on the standard error, in a line that starts with `who`, and
// returns false.
inline bool ReadFile(const char* who, const std::string& path, auto& contents) {
  if (!hw::host::ReadWholeFile(path, contents)) {
    std::fprintf(stderr, "%s: cannot read %s\n", who, path.c_str());
    return false;
  }
  return true;
}

}  // namespace bn::tools
