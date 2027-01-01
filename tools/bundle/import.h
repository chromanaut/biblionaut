#pragma once

#include <cstddef>
#include <string>

namespace bn::tools {

// Runs `bn-bundle import`: imports chapters of the EPUB at `bookPath` into the
// bundle at `bundlePath`, which must have been made from that EPUB. `which` is
// the number of a chapter, or "all". Commits each chapter before it imports the
// next.
//
// Prints a line for each chapter, and a line for the memory that the import
// received. `rulesBytes` is the size of the table of rules, or 0 for the size
// in the budget of the device that BN_DEVICE names, or else the X4's. Returns
// the program's exit status.
int ImportChapters(const std::string& bookPath, const std::string& bundlePath, const std::string& which,
                   std::size_t rulesBytes);

}  // namespace bn::tools
