#pragma once

#include <cstdint>

#include "layout/paragraph_setter.h"

// A checksum of lines of text, as the paragraph setter returns them, so that
// the lines that a device laid out can be shown to match the desktop's
// without either side keeping all of them. `bn-lines --figures` prints it,
// and so does the device check for layout.
//
// Each line adds 19 bytes to a CRC-32 (core/checksum.h), in little-endian
// order: where the line begins and ends, its width and its number in the
// paragraph (4 bytes each), how many spaces between words it has (2 bytes),
// and a byte of flags: 1 if it shows a hyphen, 2 if it is a last line, 4 if
// it is too wide. Line numbers start again at 0 in each paragraph, so the
// checksum also covers where one paragraph ends and the next begins.

namespace bn::layout {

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
