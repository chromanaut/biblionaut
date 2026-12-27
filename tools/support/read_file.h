#pragma once

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace bn::tools {

// Reads the whole file at `path` into `contents`. If it cannot open the file,
// it reports that on the standard error, in a line that starts with `who`, and
// returns false.
inline bool ReadFile(const char* who, const std::string& path, std::string& contents) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::fprintf(stderr, "%s: cannot read %s\n", who, path.c_str());
    return false;
  }
  contents.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return true;
}

}  // namespace bn::tools
