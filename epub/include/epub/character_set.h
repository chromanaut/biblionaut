#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/endian.h"

// A set of characters: those that a chapter's text uses, as its segment
// records them (segment.h), or those that a book's chapters use together.
//
// The set stores the characters in rows of 256. A character's row is its
// number shifted right eight places, from 0 to 0x10FF, so every character
// has a row. A row is kCharacterRowBytes: its number in two bytes,
// little-endian, and a bit for each of its characters, with the lowest bit
// of the first byte for the row's first character. The rows are in the
// order of their numbers, with no two alike and none empty, which is how a
// segment's page of characters holds them.
//
// The set holds at most kCharacterSetRows rows, in memory that the caller
// provides: more than any chapter of the books in corpus/ uses (89, a
// chapter of its Chinese novel), and more than any of those books uses
// across all its chapters (91). The set does not keep a character whose
// row it has no room for, and then reports that it is not whole.
//
// No operation here does more than one row's work, except adding a row
// between two others, which moves the rows after it: at most
// kCharacterSetRowsBytes. Adding a character in the same row as the
// character added before it, which covers most of a text in a European
// language, costs a comparison of the row's number and the setting of a
// bit, here in the header so that it costs no call. For a character of
// another row of the Basic Multilingual Plane (U+0000 to U+FFFF) that the
// set has, Add() also finds the row here, with no search and no call: the
// set keeps the place of each of those rows among its rows. In Chinese text
// that covers nearly every character, since nine times in ten the next
// character is in another of the 82 rows of the main block of Chinese
// characters. The set searches its rows for a row above U+FFFF, and for a
// row that it does not have yet.
//
// Used by one task.

namespace bn::epub {

// A row's bits, and all of a row.
inline constexpr std::size_t kCharacterRowBits = 32;
inline constexpr std::size_t kCharacterRowBytes = 2 + kCharacterRowBits;
// The number of the last row, which has U+10FF00 to U+10FFFF.
inline constexpr std::uint32_t kLastCharacterRow = 0x10FF;
// The most rows that a set holds, and the bytes they occupy: as many as fit
// in a page of a segment after the page's head.
inline constexpr std::size_t kCharacterSetRows = 120;
inline constexpr std::size_t kCharacterSetRowsBytes = kCharacterSetRows * kCharacterRowBytes;
// The rows whose places among the set's rows the set records: those of the
// Basic Multilingual Plane, a byte each.
inline constexpr std::size_t kCharacterPlacedRows = 256;
// The memory that a set uses: its rows, and then the places.
inline constexpr std::size_t kCharacterSetBytes = kCharacterSetRowsBytes + kCharacterPlacedRows;

class CharacterSet {
 public:
  // `memory` is kCharacterSetBytes that the caller owns, and must stay alive,
  // with nothing else using it, for as long as the set is in use. The set
  // starts empty, and whole.
  explicit CharacterSet(std::span<std::uint8_t> memory) noexcept;

  CharacterSet(const CharacterSet&) = delete;
  CharacterSet& operator=(const CharacterSet&) = delete;
  ~CharacterSet() = default;

  // Empties the set, and marks it whole.
  void Clear() noexcept;

  // Adds a character. A number past U+10FFFF is not a character, and the set
  // does not keep it.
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
  // Adds the characters of a row, in the form that a set's bytes hold them:
  // `row` must be at most kLastCharacterRow, or AddRow() adds nothing.
  void AddRow(std::uint32_t row, std::span<const std::uint8_t, kCharacterRowBits> bits) noexcept;
  // Removes a character. Its row stays, with one character fewer.
  void Remove(std::uint32_t codePoint) noexcept;
  // Marks the set as not whole: some characters were not kept, here or
  // wherever its rows came from.
  void MarkNotWhole() noexcept { whole_ = false; }

  bool Has(std::uint32_t codePoint) const noexcept;
  // Whether every character added was kept.
  bool Whole() const noexcept { return whole_; }
  // How many rows it has, and how many characters.
  std::size_t Rows() const noexcept { return rows_; }
  std::uint32_t Count() const noexcept;
  // A row, by its index among the rows, which are in the order of their
  // numbers.
  std::uint32_t RowNumber(std::size_t index) const noexcept;
  std::span<const std::uint8_t, kCharacterRowBits> RowBits(std::size_t index) const noexcept;
  // Visit the characters in increasing order. The visitor may remove the
  // current character, which leaves the row in place.
  void ForEachInRow(std::size_t index, const auto& each) const noexcept {
    const auto bits = RowBits(index);
    const std::uint32_t first = RowNumber(index) << 8U;
    for (std::uint32_t at = 0; at < bits.size(); at += 4) {
      std::uint32_t word = core::LoadLe32(bits, at);
      if (word == 0) {
        continue;
      }
      const std::uint32_t base = first + (at * 8);
      // Clearing individual bits helps sparse rows. In a dense word,
      // testing all 32 positions costs less than locating each set bit.
      if (std::popcount(word) <= 5) {
        while (word != 0) {
          each(base + static_cast<std::uint32_t>(std::countr_zero(word)));
          word &= word - 1;
        }
      } else {
        for (std::uint32_t bit = 0; bit < 32; ++bit) {
          if (((word >> bit) & 1U) != 0) {
            each(base + bit);
          }
        }
      }
    }
  }
  // The rows, in the form that a segment's page of characters holds them.
  std::span<const std::uint8_t> Bytes() const noexcept { return memory_.first(rows_ * kCharacterRowBytes); }

 private:
  // Finds the row with that number: sets `index` to its place among the
  // rows and returns true, or, if the set lacks the row, sets `index` to
  // where the row would go and returns false.
  bool Find(std::uint32_t row, std::size_t& index) const noexcept;
  // The bits of the row with that number, which RowFor() creates if there
  // is room. Empty if there is not, and the set is then not whole.
  std::span<std::uint8_t> RowFor(std::uint32_t row) noexcept;
  // Add() for a character in a row with no place: a row above U+FFFF, or one
  // that the set does not have.
  void AddInAnotherRow(std::uint32_t codePoint) noexcept;

  // A value that no character's row has, since a number shifted right eight
  // places is at most 0xFFFFFF: so that Add() of a number past U+10FFFF,
  // which has no row, never mistakes its row for the row last used.
  static constexpr std::uint32_t kNoRow = 0xFFFFFFFFU;
  // The place of a row that the set does not have.
  static constexpr std::uint8_t kNoPlace = 0xFF;
  static_assert(kCharacterSetRows < kNoPlace);

  // The rows, and the place of each row of the Basic Multilingual Plane
  // among them, kNoPlace for a row that the set lacks. Both are empty where
  // the caller's memory was too small.
  std::span<std::uint8_t> memory_;
  std::span<std::uint8_t> places_;
  std::size_t rows_ = 0;
  // The row last used, which most text stays in: its bits, and its number,
  // or kNoRow where there is none.
  std::span<std::uint8_t> lastBits_;
  std::uint32_t lastRow_ = kNoRow;
  bool whole_ = true;
};

}  // namespace bn::epub
