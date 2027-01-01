#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/checksum.h"

// The code that the targets share to correct the checksums of a chapter's
// segment that comes from the input. This code follows the segment's format
// (docs/segment.md), and uses none of the code that reads a segment.

namespace bn::fuzz {

// Read and write the numbers of a segment, low byte first.
inline std::uint32_t Get16(const std::vector<std::uint8_t>& from, std::size_t at) {
  return std::uint32_t{from[at]} | (std::uint32_t{from[at + 1]} << 8U);
}
inline std::uint32_t Get32(const std::vector<std::uint8_t>& from, std::size_t at) {
  return Get16(from, at) | (Get16(from, at + 2) << 16U);
}
inline void Put32(std::vector<std::uint8_t>& to, std::size_t at, std::uint32_t value) {
  for (std::size_t byte = 0; byte < 4; ++byte) {
    to[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
  }
}

// Corrects the checksums, in the directory at `directory`, of the index pages,
// the anchor pages, and the columns pages. The segment must have the
// directory's 24 fixed bytes. The rest may be damaged: the function skips a page
// that is not in front of the directory, and stops at a record that does not
// fit. Returns the offset where the records of the columns pages end, or where
// the function stopped.
inline std::size_t MendPages(std::vector<std::uint8_t>& segment, std::size_t directory) {
  const std::size_t indexPages = Get16(segment, directory);
  const std::size_t anchorPages = Get16(segment, directory + 2);
  const std::size_t pictures = Get16(segment, directory + 4);
  const std::size_t blocks = std::min<std::size_t>(Get32(segment, directory + 8), 65536);
  const std::size_t tables = Get16(segment, directory + 20);
  std::size_t at = directory + 24;
  for (std::size_t page = 0; page < indexPages + anchorPages && at + 12 <= segment.size(); ++page, at += 12) {
    const std::size_t where = Get32(segment, at);
    std::size_t length = Get16(segment, at + 4);
    if (page < indexPages) {
      length = page + 1 < indexPages ? 4096 : 16 * (blocks - std::min(blocks, 256 * page));
    }
    if (where <= directory && length <= directory - where) {
      Put32(segment, at + 8, core::Crc32(std::span(segment).subspan(where, length)));
    }
  }
  // The columns page of each table has four bytes for each column. The third
  // byte before the page's offset is the number of columns.
  at += pictures * 8;
  for (std::size_t table = 0; table < tables && at + 12 <= segment.size(); ++table, at += 12) {
    const std::size_t where = Get32(segment, at + 4);
    if (where >= 4 && where <= directory) {
      const std::size_t length = std::size_t{segment[where - 3]} * 4;
      if (length <= directory - where) {
        Put32(segment, at + 8, core::Crc32(std::span(segment).subspan(where, length)));
      }
    }
  }
  return at;
}

}  // namespace bn::fuzz
