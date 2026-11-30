#pragma once

#include <cstdint>
#include <span>

#include "layout/chapter_pager.h"

// A checksum of pages, as the chapter pager gives them: so that the pages
// a device came to can be shown to be the desktop's without either
// carrying them all. `bn-pages figures` prints it, and so does the device
// check for pages.
//
// Each page adds to a CRC-32 (core/checksum.h), little-endian: 29 bytes
// for the page, which are the number of its chapter, the block and the
// character its first line begins at, the same for the line after its
// last, how high its lines stand and how many they are (4 bytes each),
// and a byte of flags, 1 if it was filled down and 2 if it was cut short;
// and then 28 bytes for each of its lines, which are its block, the
// characters it begins and ends at, its width and where it stands on the
// page (4 bytes each), its height, the space that belongs above it and
// how many places between words it has (2 each), its flags (the kLine...
// bits), and how many lines beside a dropped capital there are from it
// down (a byte each); and, for a line of a row of a table set side by
// side only, 4 more: where its cell begins and how wide it is (2 each).

namespace bn::layout {

class PageDigest final {
 public:
  // A page that was found, of the chapter of that number, and its lines.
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
