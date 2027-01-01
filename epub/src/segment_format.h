#pragma once

#include <cstddef>
#include <cstdint>

// The offsets and sizes of the fields of a segment (docs/segment.md), for
// SegmentWriter and SegmentReader.

namespace bn::epub::segment_format {

inline constexpr std::size_t kPage = 4096;
// The head of a record: its kind, a byte whose meaning depends on the kind, and
// the length of the rest (2).
inline constexpr std::size_t kHead = 4;

// A block's record in an index page.
inline constexpr std::size_t kIndexRecord = 16;
inline constexpr std::size_t kIndexAtOffset = 0;
inline constexpr std::size_t kIndexAtCharacters = 4;
inline constexpr std::size_t kIndexAtSource = 8;
inline constexpr std::size_t kIndexAtKind = 12;
inline constexpr std::size_t kIndexAtBreaking = 13;

// The bytes of an id in an anchor page besides its name: the length of the name
// (1) before it, and the number of the block (2) and the characters into the
// block (4) after it.
inline constexpr std::size_t kAnchorOther = 7;

// The fields at the start of the directory, and the sizes of its entries.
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
// A columns page's entry: the table's first block, the page's offset, and its
// checksum.
inline constexpr std::size_t kTableEntry = 12;
// A column in a columns page: its longest word and its longest block.
inline constexpr std::size_t kColumnBytes = 4;
// The entry of the page of characters: its offset and its checksum.
inline constexpr std::size_t kCharactersEntry = 8;

// The marker in a style record: a byte with the marker in its low six bits and
// the count of outer markers in its high two, and the item's number (4). Each
// outer marker follows, as its marker (1), its number (4), and its offset (6).
inline constexpr std::size_t kMarkerBytes = 5;
inline constexpr unsigned kOuterCountShift = 6;
inline constexpr std::uint8_t kMarkerMask = (1U << kOuterCountShift) - 1U;
inline constexpr std::size_t kOuterMarkerBytes = 11;

// The lengths of the items of a fixed length, and of the fields before the text
// in a link start and in a picture.
inline constexpr std::size_t kEndBytes = 8;
inline constexpr std::size_t kStyleBytes = 10;
inline constexpr std::size_t kNamedStyleBytes = kStyleBytes + 4;
inline constexpr std::size_t kLinkBytes = 3;
inline constexpr std::size_t kPictureBytes = 16;

}  // namespace bn::epub::segment_format
