#pragma once

#include <cstdint>
#include <span>

#include "layout/chapter_lines.h"

// A checksum of pages, as the chapter pager returns them, so that a device's
// pages can be shown to match the desktop's without either side keeping all
// of them. `bn-pages figures` prints it, and so does the device check for
// pages.
//
// Each page adds to a CRC-32 (core/checksum.h), in little-endian order. It
// first adds 29 bytes for the page: the number of its chapter, the block and
// the character that its first line begins at, the same for the line after
// its last line, how far down its lines reach and how many lines it has (4
// bytes each), and a byte of flags (1 if it was filled down, 2 if it was cut
// short). It then adds 28 bytes for each of its lines: the line's block, the
// characters that it begins and ends at, its width and where it stands on
// the page (4 bytes each), its height, the space that belongs above it and
// how many spaces between words it has (2 bytes each), its flags (the
// kLine... bits), and how many lines beside a drop cap there are from it
// down (1 byte each). Only for a line in a row of a table laid out side by
// side, it adds 4 more bytes: where the line's cell begins and how wide it
// is (2 bytes each). Only for a line with an indentation, it adds how far in
// the line's text begins (2 bytes).

namespace bn::layout {

class PageDigest final {
 public:
  // Adds a page found in the chapter with that number, and its lines.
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
