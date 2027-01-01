#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "epub/bundle.h"
#include "epub/import_sources.h"
#include "epub/package.h"

// The paths table of a bundle, for tests that write a bundle's tables
// themselves, and for tests that look up paths without a bundle.

namespace bn::test {

// Writes the paths table of a book with `documents` documents and `pictures`
// pictures. Every path has the hash zero. Write the other tables first.
inline epub::BundleStatus WriteBlankPaths(epub::BundleMaker& maker, std::size_t documents, std::size_t pictures = 0) {
  if (const epub::BundleStatus begun = maker.BeginTable(epub::BundleTable::kPaths); begun != epub::BundleStatus::kOk) {
    return begun;
  }
  return maker.Write(std::vector<std::uint8_t>(epub::BundlePathsBytes(documents, pictures)));
}

// Returns the paths table of the book that `package` has read, or an empty
// vector if it has read none. Copies the table `part` bytes at a time.
inline std::vector<std::uint8_t> PathsOf(const epub::Package& package, std::size_t part = 4096) {
  std::vector<std::uint8_t> table;
  std::vector<std::uint8_t> out(part);
  while (const std::size_t written = epub::BookPaths::CopyTable(package, table.size(), out)) {
    table.insert(table.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(written));
  }
  return table;
}

}  // namespace bn::test
