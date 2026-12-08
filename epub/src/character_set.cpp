#include "epub/character_set.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "core/endian.h"

namespace bn::epub {

namespace {

// The bits of a requested row that the set does not have: no characters.
constexpr std::array<std::uint8_t, kCharacterRowBits> kNoBits{};

std::uint32_t NumberAt(std::span<const std::uint8_t> memory, std::size_t index) noexcept {
  return core::LoadLe16(memory.subspan(index * kCharacterRowBytes).first<2>());
}

// A part of the memory given to a set, or an empty span where that memory is
// too small.
std::span<std::uint8_t> PartOf(std::span<std::uint8_t> memory, std::size_t from, std::size_t length) noexcept {
  return memory.size() >= kCharacterSetBytes ? memory.subspan(from, length) : std::span<std::uint8_t>{};
}

}  // namespace

CharacterSet::CharacterSet(std::span<std::uint8_t> memory) noexcept
    : memory_(PartOf(memory, 0, kCharacterSetRowsBytes)),
      places_(PartOf(memory, kCharacterSetRowsBytes, kCharacterPlacedRows)) {
  Clear();
}

void CharacterSet::Clear() noexcept {
  rows_ = 0;
  whole_ = true;
  lastBits_ = {};
  lastRow_ = kNoRow;
  std::ranges::fill(places_, kNoPlace);
}

bool CharacterSet::Find(std::uint32_t row, std::size_t& index) const noexcept {
  if (row < places_.size() && places_[row] != kNoPlace) {
    index = places_[row];
    return true;
  }
  std::size_t low = 0;
  std::size_t high = rows_;
  while (low < high) {
    const std::size_t middle = (low + high) / 2;
    if (NumberAt(memory_, middle) < row) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  index = low;
  return low < rows_ && NumberAt(memory_, low) == row;
}

std::span<std::uint8_t> CharacterSet::RowFor(std::uint32_t row) noexcept {
  std::size_t index = 0;
  if (!Find(row, index)) {
    if (memory_.empty() || rows_ == kCharacterSetRows) {
      whole_ = false;
      return {};
    }
    // Move the rows after it up one.
    std::memmove(memory_.subspan((index + 1) * kCharacterRowBytes).data(),
                 memory_.subspan(index * kCharacterRowBytes).data(), (rows_ - index) * kCharacterRowBytes);
    const std::span<std::uint8_t> made = memory_.subspan(index * kCharacterRowBytes, kCharacterRowBytes);
    core::StoreLe16(made.first<2>(), static_cast<std::uint16_t>(row));
    std::ranges::fill(made.subspan(2), std::uint8_t{0});
    ++rows_;
    // Update the places of the new row and of the rows that it moved, up to
    // the last row that has a place; those rows come first.
    for (std::size_t i = index; i < rows_; ++i) {
      const std::uint32_t number = NumberAt(memory_, i);
      if (number >= places_.size()) {
        break;
      }
      places_[number] = static_cast<std::uint8_t>(i);
    }
  }
  // Where its bits are, which creating a row may have moved.
  lastBits_ = memory_.subspan((index * kCharacterRowBytes) + 2, kCharacterRowBits);
  lastRow_ = row;
  return lastBits_;
}

void CharacterSet::AddInAnotherRow(std::uint32_t codePoint) noexcept {
  const std::uint32_t row = codePoint >> 8U;
  if (row > kLastCharacterRow) {
    return;
  }
  const std::span<std::uint8_t> bits = RowFor(row);
  if (!bits.empty()) {
    const std::uint32_t within = codePoint & 0xFFU;
    bits[within / 8] = static_cast<std::uint8_t>(bits[within / 8] | (1U << (within % 8)));
  }
}

void CharacterSet::AddRow(std::uint32_t row, std::span<const std::uint8_t, kCharacterRowBits> bits) noexcept {
  if (row > kLastCharacterRow) {
    return;
  }
  const std::span<std::uint8_t> mine = RowFor(row);
  for (std::size_t i = 0; i < mine.size(); ++i) {
    mine[i] = static_cast<std::uint8_t>(mine[i] | bits[i]);
  }
}

void CharacterSet::Remove(std::uint32_t codePoint) noexcept {
  std::size_t index = 0;
  if (codePoint >> 8U > kLastCharacterRow || !Find(codePoint >> 8U, index)) {
    return;
  }
  const std::uint32_t within = codePoint & 0xFFU;
  std::uint8_t& byte = memory_[(index * kCharacterRowBytes) + 2 + (within / 8)];
  byte = static_cast<std::uint8_t>(byte & ~(1U << (within % 8)));
}

bool CharacterSet::Has(std::uint32_t codePoint) const noexcept {
  std::size_t index = 0;
  if (codePoint >> 8U > kLastCharacterRow || !Find(codePoint >> 8U, index)) {
    return false;
  }
  const std::uint32_t within = codePoint & 0xFFU;
  return ((std::uint32_t{memory_[(index * kCharacterRowBytes) + 2 + (within / 8)]} >> (within % 8)) & 1U) != 0;
}

std::uint32_t CharacterSet::Count() const noexcept {
  std::uint32_t count = 0;
  for (std::size_t i = 0; i < rows_; ++i) {
    for (const std::uint8_t byte : RowBits(i)) {
      count += static_cast<std::uint32_t>(std::popcount(byte));
    }
  }
  return count;
}

std::uint32_t CharacterSet::RowNumber(std::size_t index) const noexcept {
  return index < rows_ ? NumberAt(memory_, index) : 0U;
}

std::span<const std::uint8_t, kCharacterRowBits> CharacterSet::RowBits(std::size_t index) const noexcept {
  if (index >= rows_) {
    return kNoBits;
  }
  return memory_.subspan((index * kCharacterRowBytes) + 2).first<kCharacterRowBits>();
}

}  // namespace bn::epub
