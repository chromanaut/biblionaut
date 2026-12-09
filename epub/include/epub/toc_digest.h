#pragma once

#include <cstdint>

#include "epub/toc.h"

// For comparing TocReader with itself elsewhere (on a device with the
// desktop), or with another reading of the table of contents altogether.

namespace bn::epub {

// Reduces the entries that a TocReader found in a table of contents to a
// count and a checksum. Pass it to a TocReader as the handler.
//
// The digest represents each entry as a line of four fields, with a tab
// between each:
//
//   its depth, from 0
//   the document it points into, by its index in the spine from 0, or "-"
//     for none
//   the place within the document, or "-" for its start
//   its label
//
// The checksum is the CRC-32 of those lines, each with its line end. They
// are the lines that `bn-epub toc` prints for the entries, except for a
// byte in a label or a place that the tool writes out as a number. The
// digest keeps none of the lines.
//
// Two readings of a table of contents that have the same count and
// checksum found the same entries, in the same order.
class TocDigest final : public TocHandler {
 public:
  TocDigest() noexcept = default;

  // Always returns true: it never stops the reading.
  bool OnEntry(const TocEntry& entry) noexcept override;

  // Resets the count and the checksum to zero.
  void Reset() noexcept;

  std::uint32_t Checksum() const noexcept { return checksum_; }
  std::uint32_t Entries() const noexcept { return entries_; }
  // How many levels deep the entries go: 0 with no entries, 1 if no entry
  // is under another.
  std::uint32_t Levels() const noexcept { return levels_; }
  // How many of the entries point into no document.
  std::uint32_t WithoutDocument() const noexcept { return withoutDocument_; }

 private:
  std::uint32_t checksum_ = 0;
  std::uint32_t entries_ = 0;
  std::uint32_t levels_ = 0;
  std::uint32_t withoutDocument_ = 0;
};

}  // namespace bn::epub
