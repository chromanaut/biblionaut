#pragma once

#include <cstdint>

#include "epub/toc.h"

namespace bn::epub {

// Computes a checksum of the entries of a table of contents, to compare a
// device's result with the desktop's. Pass it to a TocReader as the handler.
//
// The checksum is the CRC-32 of a line for each entry, with tabs between the
// fields:
//
//   the depth, from 0
//   the index of the document in the spine, from 0, or "-" for none
//   the id of the element in the document, or "-" for none
//   the label
//
// `bn-epub toc` prints the same lines, except that it prints some bytes of an
// id or a label as numbers.
class TocDigest final : public TocHandler {
 public:
  TocDigest() noexcept = default;

  // Always returns true.
  bool OnEntry(const TocEntry& entry) noexcept override;

  // Resets the counts and the checksum to zero.
  void Reset() noexcept;

  std::uint32_t Checksum() const noexcept { return checksum_; }
  std::uint32_t Entries() const noexcept { return entries_; }
  // The number of levels of entries: 0 without entries, and 1 if no entry is
  // under another.
  std::uint32_t Levels() const noexcept { return levels_; }
  // The number of entries that have no document.
  std::uint32_t WithoutDocument() const noexcept { return withoutDocument_; }

 private:
  std::uint32_t checksum_ = 0;
  std::uint32_t entries_ = 0;
  std::uint32_t levels_ = 0;
  std::uint32_t withoutDocument_ = 0;
};

}  // namespace bn::epub
