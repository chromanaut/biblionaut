#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/endian.h"

// A set of characters, in memory that the caller provides: the characters in a
// chapter's text, as its segment records them (epub/segment.h), or the
// characters in a whole book.
//
// The set stores rows of 256 characters. A character's row is its number
// shifted right by eight bits. A row occupies kCharacterRowBytes: the row's
// number in two bytes, little-endian, and then a bit for each character, from
// the lowest bit of the first byte. The set keeps its rows in increasing order,
// and has a row for every character that was added. A segment stores the same
// bytes.
//
// The set holds at most kCharacterSetRows rows, which is more than any book in
// corpus/ uses. If a character needs a row for which there is no room, the set
// drops the character, and Whole() returns false.
//
// Adding a character is fast, because the importer adds every character of a
// book. Add() needs no search and no call if the character is in the same row
// as the previous one, or in any row of the Basic Multilingual Plane (U+0000 to
// U+FFFF) that the set already has. Chinese text needs the second case, because
// successive characters are usually in different rows.
//
// Used by one task.

namespace bn::epub {

// The size of a row's bits, and of a whole row.
inline constexpr std::size_t kCharacterRowBits = 32;
inline constexpr std::size_t kCharacterRowBytes = 2 + kCharacterRowBits;
// The number of the last row, which has U+10FF00 to U+10FFFF.
inline constexpr std::uint32_t kLastCharacterRow = 0x10FF;
// The most rows in a set, and their size: as many as fit in a page of a segment
// after the page's header.
inline constexpr std::size_t kCharacterSetRows = 120;
inline constexpr std::size_t kCharacterSetRowsBytes = kCharacterSetRows * kCharacterRowBytes;
// The rows of the Basic Multilingual Plane. For each, the set keeps a byte with
// the row's index among its rows.
inline constexpr std::size_t kCharacterPlacedRows = 256;
// The memory of a set: its rows, and then those indexes.
inline constexpr std::size_t kCharacterSetBytes = kCharacterSetRowsBytes + kCharacterPlacedRows;

class CharacterSet {
 public:
  // `memory` must be at least kCharacterSetBytes, and must stay valid while the
  // set is in use. If it is smaller, the set can hold no characters. A new set
  // is empty, and Whole() returns true.
  explicit CharacterSet(std::span<std::uint8_t> memory) noexcept;

  CharacterSet(const CharacterSet&) = delete;
  CharacterSet& operator=(const CharacterSet&) = delete;
  ~CharacterSet() = default;

  // Empties the set. Whole() returns true again.
  void Clear() noexcept;

  // Adds a character. Add() ignores a number above U+10FFFF.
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
  // Adds the characters of a row, from bits in the form of RowBits(). AddRow()
  // ignores a `row` above kLastCharacterRow.
  void AddRow(std::uint32_t row, std::span<const std::uint8_t, kCharacterRowBits> bits) noexcept;
  // Removes a character. The set keeps the character's row, even if the row is
  // then empty.
  void Remove(std::uint32_t codePoint) noexcept;
  // Makes Whole() return false, for a caller that knows that characters are
  // missing.
  void MarkNotWhole() noexcept { whole_ = false; }

  bool Has(std::uint32_t codePoint) const noexcept;
  // Returns whether the set kept every character that was added.
  bool Whole() const noexcept { return whole_; }
  // The number of rows, and the number of characters.
  std::size_t Rows() const noexcept { return rows_; }
  std::uint32_t Count() const noexcept;
  // The number and the bits of a row. `index` is its position among the rows.
  std::uint32_t RowNumber(std::size_t index) const noexcept;
  std::span<const std::uint8_t, kCharacterRowBits> RowBits(std::size_t index) const noexcept;
  // Calls `each` with each character of a row, in increasing order. `each` may
  // remove the current character, because Remove() does not move rows.
  void ForEachInRow(std::size_t index, const auto& each) const noexcept {
    const auto bits = RowBits(index);
    const std::uint32_t first = RowNumber(index) << 8U;
    for (std::uint32_t at = 0; at < bits.size(); at += 4) {
      std::uint32_t word = core::LoadLe32(bits, at);
      if (word == 0) {
        continue;
      }
      const std::uint32_t base = first + (at * 8);
      // Clearing one bit at a time is faster for a sparse word. For a dense
      // word, it is faster to test all 32 bits.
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
  // The rows, as a segment stores them.
  std::span<const std::uint8_t> Bytes() const noexcept { return memory_.first(rows_ * kCharacterRowBytes); }

 private:
  // Returns whether the set has row `row`, and sets `index` to the row's
  // position, or to the position at which to insert it.
  bool Find(std::uint32_t row, std::size_t& index) const noexcept;
  // Returns the bits of row `row`, and inserts the row if the set lacks it. If
  // there is no room, RowFor() returns an empty span, and the set is not whole.
  std::span<std::uint8_t> RowFor(std::uint32_t row) noexcept;
  // Does the work of Add() for a row above U+FFFF, or for a row that the set
  // does not have.
  void AddInAnotherRow(std::uint32_t codePoint) noexcept;

  // The value of lastRow_ while there is no last row. No character's row equals
  // it, because a 32-bit number shifted right by eight bits is at most
  // 0xFFFFFF.
  static constexpr std::uint32_t kNoRow = 0xFFFFFFFFU;
  // The value in places_ for a row that the set does not have.
  static constexpr std::uint8_t kNoPlace = 0xFF;
  static_assert(kCharacterSetRows < kNoPlace);

  // The rows, and the index of each row of the Basic Multilingual Plane among
  // them. Both are empty if the caller's memory was too small.
  std::span<std::uint8_t> memory_;
  std::span<std::uint8_t> places_;
  std::size_t rows_ = 0;
  // The bits and the number of the row used last, or kNoRow. Most characters are
  // in the same row as the previous one.
  std::span<std::uint8_t> lastBits_;
  std::uint32_t lastRow_ = kNoRow;
  bool whole_ = true;
};

}  // namespace bn::epub
