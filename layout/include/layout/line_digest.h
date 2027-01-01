#pragma once

#include <cstdint>

#include "layout/paragraph_setter.h"

namespace bn::layout {

// A checksum of the lines that the paragraph setter emits. Compare a device's
// checksum with the desktop's to find out whether both lay out the same lines.
// `bn-lines --figures` and the layout check print it (docs/layout-check.md).
//
// Each line adds 19 bytes to a CRC-32 (core/checksum.h), in little-endian
// order:
//
//   - TextLine::begin, end, width, and number (4 bytes each);
//   - TextLine::spaces (2 bytes);
//   - flags (1 byte): 1 for `hyphen`, 2 for `last`, and 4 for `overfull`.
//
// Line numbers start at 0 in each paragraph, so the checksum also covers where
// each paragraph begins.
class LineDigest final {
 public:
  void Add(const TextLine& line) noexcept;

  std::uint32_t Checksum() const noexcept { return crc_; }
  std::uint64_t Lines() const noexcept { return lines_; }

 private:
  std::uint32_t crc_ = 0;
  std::uint64_t lines_ = 0;
};

}  // namespace bn::layout
