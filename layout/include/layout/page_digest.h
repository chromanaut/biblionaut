#pragma once

#include <cstdint>
#include <span>

#include "layout/chapter_lines.h"

namespace bn::layout {

// A checksum of the pages that the chapter pager returns. Compare a device's
// checksum with the desktop's to find out whether both lay out the same pages.
// `bn-pages figures` and the pages check print it (docs/pages-check.md).
//
// Each page adds these values to a CRC-32 (core/checksum.h), in little-endian
// order. First, 29 bytes for the page:
//
//   - the chapter's number, `first.block`, `first.into`, `next.block`,
//     `next.into`, `height`, and the number of lines (4 bytes each);
//   - flags (1 byte): 1 for `filledDown`, and 2 for `cutShort`.
//
// Then, for each ChapterLine:
//
//   - `block`, `begin`, `end`, `width`, and `top` (4 bytes each);
//   - `height`, `gap`, and `spaces` (2 bytes each);
//   - `flags` and `beside` (1 byte each);
//   - `left` and `room` (2 bytes each), only if `room` is not 0;
//   - `indent` (2 bytes), only if it is not 0.
class PageDigest final {
 public:
  // Adds a page of chapter number `chapter`, and its lines.
  void Add(std::uint32_t chapter, const ChapterPage& page, std::span<const ChapterLine> lines) noexcept;

  std::uint32_t Checksum() const noexcept { return crc_; }
  std::uint64_t Pages() const noexcept { return pages_; }
  std::uint64_t Lines() const noexcept { return lines_; }

 private:
  std::uint32_t crc_ = 0;
  std::uint64_t pages_ = 0;
  std::uint64_t lines_ = 0;
};

}  // namespace bn::layout
