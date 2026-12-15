#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/endian.h"

// The offsets and sizes of the fields in a chapter's segment, for the source
// files of the segment writer and the segment reader.

namespace bn::epub::segment_format {

inline constexpr std::size_t kPage = 4096;
// The head that begins every record: a kind, a byte for the kind, and a
// length.
inline constexpr std::size_t kHead = 4;

// A block's record in an index page.
inline constexpr std::size_t kIndexRecord = 16;
inline constexpr std::size_t kIndexAtOffset = 0;
inline constexpr std::size_t kIndexAtCharacters = 4;
inline constexpr std::size_t kIndexAtSource = 8;
inline constexpr std::size_t kIndexAtKind = 12;
inline constexpr std::size_t kIndexAtBreaking = 13;

// The bytes that an id occupies in an anchor page besides its name: the
// name's length before the name, and the block and the number of characters
// into the block after it.
inline constexpr std::size_t kAnchorOther = 7;

// The directory: the fields it begins with, and its entries.
inline constexpr std::size_t kDirectoryHead = 24;
inline constexpr std::size_t kDirectoryAtIndexPages = 0;
inline constexpr std::size_t kDirectoryAtAnchorPages = 2;
inline constexpr std::size_t kDirectoryAtPictures = 4;
inline constexpr std::size_t kDirectoryAtLanguages = 6;
inline constexpr std::size_t kDirectoryAtBlocks = 8;
inline constexpr std::size_t kDirectoryAtCharacters = 12;
inline constexpr std::size_t kDirectoryAtSourceBytes = 16;
inline constexpr std::size_t kDirectoryAtTables = 20;
inline constexpr std::size_t kDirectoryAtCharacterRows = 22;
inline constexpr std::size_t kPageEntry = 12;
inline constexpr std::size_t kPictureEntry = 8;
// A table's entry: its first block, where its columns' record is, and the
// record's checksum.
inline constexpr std::size_t kTableEntry = 12;
// A column in a table's record: its longest word and its longest block.
inline constexpr std::size_t kColumnBytes = 4;
// The entry of the page of characters: where it is, and its checksum.
inline constexpr std::size_t kCharactersEntry = 8;

// The field of a block's style record that holds its marker: a byte with the
// marker in its low six bits and the count of outer markers in its high two,
// and the item's number; then each outer marker, as its marker, its number
// and its offset.
inline constexpr std::size_t kMarkerBytes = 5;
inline constexpr unsigned kOuterCountShift = 6;
inline constexpr std::uint8_t kMarkerMask = (1U << kOuterCountShift) - 1U;
inline constexpr std::size_t kOuterMarkerBytes = 11;

// The lengths of the items whose length is fixed, and of what the other
// items hold before their text.
inline constexpr std::size_t kEndBytes = 8;
inline constexpr std::size_t kStyleBytes = 10;
inline constexpr std::size_t kLinkBytes = 3;
inline constexpr std::size_t kPictureBytes = 16;

inline std::uint16_t Get16(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return core::LoadLe16(bytes.subspan(at).first<2>());
}

inline std::uint32_t Get32(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return core::LoadLe32(bytes.subspan(at).first<4>());
}

inline void Put16(std::span<std::uint8_t> bytes, std::size_t at, std::uint16_t value) noexcept {
  core::StoreLe16(bytes.subspan(at).first<2>(), value);
}

inline void Put32(std::span<std::uint8_t> bytes, std::size_t at, std::uint32_t value) noexcept {
  core::StoreLe32(bytes.subspan(at).first<4>(), value);
}

}  // namespace bn::epub::segment_format
