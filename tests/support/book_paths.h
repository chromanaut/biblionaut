#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "epub/bundle.h"
#include "epub/import_sources.h"
#include "epub/package.h"

// The table of a book's paths, for tests that make a bundle's tables by hand,
// and for tests that look paths up without a bundle.

namespace bn::test {

// Writes the paths table of a book of so many documents and pictures, with a
// hash of zero for every path. The maker must have written the other tables.
inline epub::BundleStatus WriteBlankPaths(epub::BundleMaker& maker, std::size_t documents, std::size_t pictures = 0) {
  if (const epub::BundleStatus begun = maker.BeginTable(epub::BundleTable::kPaths); begun != epub::BundleStatus::kOk) {
    return begun;
  }
  return maker.Write(std::vector<std::uint8_t>(epub::BundlePathsBytes(documents, pictures)));
}

// The paths table of the book that `package` has read, copied `part` bytes at a
// time. Empty if it has read none.
inline std::vector<std::uint8_t> PathsOf(const epub::Package& package, std::size_t part = 4096) {
  std::vector<std::uint8_t> table;
  std::vector<std::uint8_t> out(part);
  while (const std::size_t written = epub::BookPaths::CopyTable(package, table.size(), out)) {
    table.insert(table.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(written));
  }
  return table;
}

}  // namespace bn::test
