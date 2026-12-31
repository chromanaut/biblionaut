#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/checksum.h"

// What the fuzz targets that take a chapter's segment from their input's own
// bytes share. All of it follows the segment's format (docs/segment.md), not
// the code that reads a segment.

namespace bn::fuzz {

// Numbers in a file, the low byte first.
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

// Corrects the checksum of each index page, anchor page and columns page that
// the directory at `directory` names, as far as the function can follow the
// directory, which must hold at least its 24 fixed bytes. Returns where the
// directory's records of those pages end.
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
  // A table's columns page: as many columns as the byte before its length
  // states.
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
