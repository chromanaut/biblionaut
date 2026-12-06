#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// A set of characters: which a chapter's text uses, as its segment keeps
// them (segment.h), or which a book's chapters use between them.
//
// The characters are kept by rows of 256, a row being a character's number
// shifted right eight places, from 0 to 0x10FF so that every character
// there is has one. A row is kCharacterRowBytes: its number in two bytes,
// little-endian, and a bit for each of its characters, the lowest bit of
// the first byte for the row's first character. The rows are in the order
// of their numbers, with no two alike and none of no characters, which is
// how a segment's page of characters has them.
//
// It holds kCharacterSetRows rows at the most, in memory the caller gives:
// more than any chapter of the books in corpus/ uses (89, a chapter of its
// Chinese novel) and than any of them uses between all its chapters (91).
// A character of a row there is no room for is not kept, and the set says
// it is then not whole.
//
// Nothing here takes more than one row's work, but for a row added
// between two others, which moves the rows after it: kCharacterSetRowsBytes
// at the most. A character added in the row of the one added before it,
// which is most of a text in a European language, is the row's number
// compared and a bit set, here in the header so that it costs no call.
// A character of another row of the Basic Multilingual Plane (U+0000 to
// U+FFFF) that the set has is found here too, with no search and no call:
// the set keeps where each of those rows is among its rows. In Chinese
// text that is nearly every character, the next being in another of the
// 82 rows of the main block of Chinese characters nine times in ten. A row
// above U+FFFF is searched for among the rows, as is one the set has not
// yet.
//
// Used by one task.

namespace bn::epub {

// A row's bits, and all of a row.
inline constexpr std::size_t kCharacterRowBits = 32;
inline constexpr std::size_t kCharacterRowBytes = 2 + kCharacterRowBits;
// The number of the last row, which has U+10FF00 to U+10FFFF.
inline constexpr std::uint32_t kLastCharacterRow = 0x10FF;
// The most rows a set holds, and what they take: as many as fit in a page
// of a segment after the page's head.
inline constexpr std::size_t kCharacterSetRows = 120;
inline constexpr std::size_t kCharacterSetRowsBytes = kCharacterSetRows * kCharacterRowBytes;
// The rows whose places among the rows are kept, those of the Basic
// Multilingual Plane, a byte each.
inline constexpr std::size_t kCharacterPlacedRows = 256;
// The memory a set takes: its rows, and then the places.
inline constexpr std::size_t kCharacterSetBytes = kCharacterSetRowsBytes + kCharacterPlacedRows;

class CharacterSet {
 public:
  // `memory` is kCharacterSetBytes, the caller's, alive and left alone for
  // as long as this is in use. The set begins with no character, and whole.
  explicit CharacterSet(std::span<std::uint8_t> memory) noexcept;

  CharacterSet(const CharacterSet&) = delete;
  CharacterSet& operator=(const CharacterSet&) = delete;
  ~CharacterSet() = default;

  // No character, and whole.
  void Clear() noexcept;

  // Adds a character. One past U+10FFFF is no character, and is not kept.
  void Add(std::uint32_t codePoint) noexcept {
    const std::uint32_t row = codePoint >> 8U;
    if (row != lastRow_) {
      if (row >= places_.size() || places_[row] == kNoPlace) {
        AddInAnotherRow(codePoint);
        return;
      }
      lastBits_ = memory_.subspan((std::size_t{places_[row]} * kCharacterRowBytes) + 2, kCharacterRowBits);
      lastRow_ = row;
    }
    const std::uint32_t within = codePoint & 0xFFU;
    lastBits_[within / 8] = static_cast<std::uint8_t>(lastBits_[within / 8] | (1U << (within % 8)));
  }
  // Adds the characters of a row, as a set's bytes have them: `row` must
  // be kLastCharacterRow at the most, or nothing is added.
  void AddRow(std::uint32_t row, std::span<const std::uint8_t, kCharacterRowBits> bits) noexcept;
  // Takes a character out. Its row stays, with one character fewer.
  void Remove(std::uint32_t codePoint) noexcept;
  // Says the set is not whole: some characters were not kept, here or
  // wherever its rows came from.
  void MarkNotWhole() noexcept { whole_ = false; }

  bool Has(std::uint32_t codePoint) const noexcept;
  // Whether every character added was kept.
  bool Whole() const noexcept { return whole_; }
  // How many rows it has, and how many characters.
  std::size_t Rows() const noexcept { return rows_; }
  std::uint32_t Count() const noexcept;
  // A row, by its place among the rows, which are in the order of their
  // numbers.
  std::uint32_t RowNumber(std::size_t index) const noexcept;
  std::span<const std::uint8_t, kCharacterRowBits> RowBits(std::size_t index) const noexcept;
  // The rows as a segment's page of characters has them.
  std::span<const std::uint8_t> Bytes() const noexcept { return memory_.first(rows_ * kCharacterRowBytes); }

 private:
  // The row of that number: where it is among the rows, and whether it is
  // there; or, if it is not, where it would go.
  bool Find(std::uint32_t row, std::size_t& index) const noexcept;
  // The bits of the row of that number, the row made if there is room.
  // Empty if there is not, the set being then not whole.
  std::span<std::uint8_t> RowFor(std::uint32_t row) noexcept;
  // Add() of a character in a row with no place: one above U+FFFF, or one
  // the set has not.
  void AddInAnotherRow(std::uint32_t codePoint) noexcept;

  // What no character's row is, a number shifted right eight places being
  // 0xFFFFFF at the most: so that Add() of one past U+10FFFF, which has
  // no row, never takes it for the row last asked for.
  static constexpr std::uint32_t kNoRow = 0xFFFFFFFFU;
  // The place of a row the set has not.
  static constexpr std::uint8_t kNoPlace = 0xFF;
  static_assert(kCharacterSetRows < kNoPlace);

  // The rows, and where each row of the Basic Multilingual Plane is among
  // them, kNoPlace for one that is not: both empty where the memory given
  // was too small.
  std::span<std::uint8_t> memory_;
  std::span<std::uint8_t> places_;
  std::size_t rows_ = 0;
  // The row last asked for, which most text stays in: its bits, and its
  // number, kNoRow where there is none.
  std::span<std::uint8_t> lastBits_;
  std::uint32_t lastRow_ = kNoRow;
  bool whole_ = true;
};

}  // namespace bn::epub
