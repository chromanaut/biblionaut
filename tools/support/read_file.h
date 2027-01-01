#pragma once

#include <cstdio>
#include <string>

#include "hw/read_file.h"

namespace bn::tools {

// Reads the whole file at `path` into `contents`. On failure, prints a line
// that starts with `who` to standard error, and returns false.
inline bool ReadFile(const char* who, const std::string& path, auto& contents) {
  if (!hw::host::ReadWholeFile(path, contents)) {
    std::fprintf(stderr, "%s: cannot read %s\n", who, path.c_str());
    return false;
  }
  return true;
}

}  // namespace bn::tools
