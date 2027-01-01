#include "ui/ink_band.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"

namespace bn::ui {

namespace {

// The low bit and the high bit of each pixel in a word.
constexpr std::uint32_t kLow = 0x55555555U;
constexpr std::uint32_t kHigh = 0xAAAAAAAAU;
constexpr std::uint32_t kAll = 0xFFFFFFFFU;

// Four rows of a column of words.
using Block = std::array<std::uint32_t, 4>;

// Returns a mask of `count` pixels of a word from pixel `first` on. Pixel 0 is
// in the top bits.
constexpr std::uint32_t Mask(std::uint32_t first, std::uint32_t count) noexcept {
  return (kAll << (32U - (count * 2))) >> (first * 2);
}

// Returns the darker ink of each pair of pixels.
constexpr std::uint32_t Darker(std::uint32_t a, std::uint32_t b) noexcept {
  const std::uint32_t highA = (a >> 1U) & kLow;
  const std::uint32_t highB = (b >> 1U) & kLow;
  // Use the low bit of the pixel that has the larger high bit, or both low bits
  // if the high bits are equal.
  const std::uint32_t low = (a & kLow & (highA | ~highB)) | (b & kLow & (highB | ~highA));
  return ((highA | highB) << 1U) | low;
}

// Returns `count` pixels of a bitmap from pixel `first` on, in the top bits of a
// word. Reads only the bytes that hold them, because the bitmap can end there.
std::uint32_t PixelsAt(const std::uint8_t* bitmap, std::size_t first, std::uint32_t count) noexcept {
  const std::uint8_t* const at = bitmap + (first / 4);
  const auto skip = static_cast<std::uint32_t>(first % 4) * 2;
  const std::uint32_t end = skip + (count * 2);
  std::uint32_t word = std::uint32_t{at[0]} << 24U;
  if (end > 8) {
    word |= std::uint32_t{at[1]} << 16U;
  }
  if (end > 16) {
    word |= std::uint32_t{at[2]} << 8U;
  }
  if (end > 24) {
    word |= at[3];
  }
  word <<= skip;
  if (end > 32) {
    word |= std::uint32_t{at[4]} >> (8U - skip);
  }
  return word & Mask(0, count);
}

// Returns the pixels of a word in reverse order.
constexpr std::uint32_t Reversed(std::uint32_t word) noexcept {
  word = ((word >> 2U) & 0x33333333U) | ((word & 0x33333333U) << 2U);
  word = ((word >> 4U) & 0x0F0F0F0FU) | ((word & 0x0F0F0F0FU) << 4U);
  word = ((word >> 8U) & 0x00FF00FFU) | ((word & 0x00FF00FFU) << 8U);
  return (word >> 16U) | (word << 16U);
}

// Moves the high bits of a word's pixels to the top half of the word, in the
// same order.
constexpr std::uint32_t Packed(std::uint32_t word) noexcept {
  word &= kHigh;
  word = (word | (word << 1U)) & 0xCCCCCCCCU;
  word = (word | (word << 2U)) & 0xF0F0F0F0U;
  word = (word | (word << 4U)) & 0xFF00FF00U;
  return (word | (word << 8U)) & 0xFFFF0000U;
}

// Calls `use` with the function that selects the pixels of a plane. The function
// takes the high bits and the low bits of some pixels' ink, and returns the bits
// that the plane stores for them. A pixel's level is 3 minus its ink, so ink 2
// is the dark gray.
template <typename Use>
void WithSelection(core::PlaneRule rule, Use use) noexcept {
  using Bits = std::uint32_t;
  switch (rule) {
    case core::PlaneRule::kWhite:
      use([](Bits high, Bits low) { return ~(high | low); });
      return;
    case core::PlaneRule::kLight:
      use([](Bits high, Bits) { return ~high; });
      return;
    case core::PlaneRule::kDarkGray:
      use([](Bits high, Bits low) { return high & ~low; });
      return;
    case core::PlaneRule::kEitherGray:
      use([](Bits high, Bits low) { return high ^ low; });
      return;
  }
}

// Swaps the rows and the columns of each square of four by four pixels. Word k
// then holds pixel 4n + k of all four rows in its byte n, where byte 0 is the
// top byte.
constexpr void Transpose(Block& block) noexcept {
  auto& [a, b, c, d] = block;
  std::uint32_t swap = ((b >> 2U) ^ a) & 0x33333333U;
  a ^= swap;
  b ^= swap << 2U;
  swap = ((d >> 2U) ^ c) & 0x33333333U;
  c ^= swap;
  d ^= swap << 2U;
  swap = ((c >> 4U) ^ a) & 0x0F0F0F0FU;
  a ^= swap;
  c ^= swap << 4U;
  swap = ((d >> 4U) ^ b) & 0x0F0F0F0FU;
  b ^= swap;
  d ^= swap << 4U;
}

// Writes a transposed block into one column of bytes of a strip, whose rows are
// `rowBytes` apart. Writes one byte for each of the first `count` pixels of the
// page's row or, if `reversed` is true, for each of its last `count` pixels in
// reverse order.
void PutColumn(std::uint8_t* to, std::size_t rowBytes, std::uint32_t count, const Block& block,
               bool reversed) noexcept {
  if (count < 16) {
    for (std::uint32_t row = 0; row < count; ++row, to += rowBytes) {
      const std::uint32_t pixel = reversed ? 15 - row : row;
      *to = static_cast<std::uint8_t>(block.at(pixel % 4) >> (24 - (pixel / 4 * 8)));
    }
    return;
  }
  // Almost every byte of a page goes through this loop, so it computes no index
  // for a byte.
  const std::uint32_t first = reversed ? block[3] : block[0];
  const std::uint32_t second = reversed ? block[2] : block[1];
  const std::uint32_t third = reversed ? block[1] : block[2];
  const std::uint32_t fourth = reversed ? block[0] : block[3];
  for (std::uint32_t i = 0; i < 4; ++i) {
    const std::uint32_t shift = (reversed ? i : 3 - i) * 8;
    *to = static_cast<std::uint8_t>(first >> shift);
    to += rowBytes;
    *to = static_cast<std::uint8_t>(second >> shift);
    to += rowBytes;
    *to = static_cast<std::uint8_t>(third >> shift);
    to += rowBytes;
    *to = static_cast<std::uint8_t>(fourth >> shift);
    to += rowBytes;
  }
}

}  // namespace

InkBand::InkBand(std::span<std::uint32_t> memory, const PageRect& area, core::PanelTurn turn) noexcept
    : area_(area),
      turn_(turn),
      rowWords_(RowWords(static_cast<std::uint32_t>(area.right - area.left))),
      rows_(Rows(static_cast<std::uint32_t>(area.bottom - area.top))),
      left_(area.left),
      top_(area.top),
      words_(memory.first(std::size_t{rowWords_} * rows_)) {
  // Put the edge of the area that becomes the panel's first row or column at the
  // edge of a word or of a group of rows. The conversions begin there.
  if (turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kClockwise) {
    left_ = area.right - static_cast<std::int32_t>(rowWords_ * kWordPixels);
  }
  if (turn == core::PanelTurn::kHalf || turn == core::PanelTurn::kAnticlockwise) {
    top_ = area.bottom - static_cast<std::int32_t>(rows_);
  }
  std::ranges::fill(words_, std::uint32_t{0});
}

template <typename Draw>
void InkBand::ForEachColumn(const PageRect& rect, Draw draw) noexcept {
  const std::int32_t left = std::max<std::int32_t>(rect.left, area_.left);
  const std::int32_t right = std::min<std::int32_t>(rect.right, area_.right);
  const std::int32_t top = std::max<std::int32_t>(rect.top, area_.top);
  const std::int32_t bottom = std::min<std::int32_t>(rect.bottom, area_.bottom);
  if (left >= right || top >= bottom) {
    return;
  }
  std::uint32_t* const row = words_.data() + (static_cast<std::size_t>(top - top_) * rowWords_);
  const auto end = static_cast<std::uint32_t>(right - left_);
  for (auto at = static_cast<std::uint32_t>(left - left_); at < end;) {
    const std::uint32_t first = at % kWordPixels;
    const std::uint32_t count = std::min<std::uint32_t>(kWordPixels - first, end - at);
    draw(Column{.word = row + (at / kWordPixels),
                .rows = static_cast<std::uint32_t>(bottom - top),
                .first = first,
                .count = count,
                .x = left_ + static_cast<std::int32_t>(at),
                .y = top});
    at += count;
  }
}

void InkBand::DrawBitmap(std::span<const std::uint8_t> bitmap, const PageRect& rect) noexcept {
  const auto width = static_cast<std::size_t>(rect.right - rect.left);
  ForEachColumn(rect, [bitmap, width, left = rect.left, top = rect.top, rowWords = rowWords_](const Column& column) {
    // The pixels of a bitmap follow one another, with no gap between the rows.
    std::size_t pixel = (static_cast<std::size_t>(column.y - top) * width) + static_cast<std::size_t>(column.x - left);
    std::uint32_t* word = column.word;
    for (std::uint32_t row = 0; row < column.rows; ++row, word += rowWords, pixel += width) {
      const std::uint32_t ink = PixelsAt(bitmap.data(), pixel, column.count) >> (column.first * 2);
      if (ink != 0) {
        *word = *word == 0 ? ink : Darker(*word, ink);
      }
    }
  });
}

void InkBand::DrawRow(std::span<const std::uint8_t> ink, std::int32_t left, std::int32_t y) noexcept {
  const PageRect rect{.left = left, .top = y, .right = left + static_cast<std::int32_t>(ink.size()), .bottom = y + 1};
  ForEachColumn(rect, [&](const Column& column) {
    std::uint32_t pixels = 0;
    for (const std::uint8_t one : ink.subspan(static_cast<std::size_t>(column.x - left), column.count)) {
      pixels = (pixels << 2U) | (one & 3U);
    }
    pixels <<= (kWordPixels - column.first - column.count) * 2;
    *column.word = Darker(*column.word, pixels);
  });
}

void InkBand::Fill(const PageRect& rect, std::uint32_t ink) noexcept {
  ForEachColumn(rect, [&](const Column& column) {
    const std::uint32_t pixels = (ink * kLow) & Mask(column.first, column.count);
    std::uint32_t* word = column.word;
    for (std::uint32_t row = 0; row < column.rows; ++row, word += rowWords_) {
      *word = Darker(*word, pixels);
    }
  });
}

void InkBand::Invert(const PageRect& rect) noexcept {
  ForEachColumn(rect, [&](const Column& column) {
    const std::uint32_t mask = Mask(column.first, column.count);
    std::uint32_t* word = column.word;
    for (std::uint32_t row = 0; row < column.rows; ++row, word += rowWords_) {
      *word ^= mask;
    }
  });
}

bool InkBand::HasGray() const noexcept {
  return std::ranges::any_of(words_, [](std::uint32_t word) { return ((word ^ (word >> 1U)) & kLow) != 0; });
}

template <typename Gather>
void InkBand::TurnAQuarter(std::span<std::uint8_t> out, std::uint32_t byteRows, std::uint8_t blank,
                           Gather gather) const noexcept {
  std::ranges::fill(out, blank);
  // Clockwise, the page's first row is the panel's first column, and the last
  // pixel of each row is in the panel's first row. Anticlockwise, both are the
  // other way around.
  const bool clockwise = turn_ == core::PanelTurn::kClockwise;
  const auto words = static_cast<std::ptrdiff_t>(rowWords_);
  const std::ptrdiff_t down = clockwise ? words : -words;
  const std::uint32_t* const firstRow =
      words_.data() + (clockwise ? 0 : (static_cast<std::ptrdiff_t>(rows_) - 1) * words);
  const auto panelRows = static_cast<std::uint32_t>(area_.right - area_.left);
  const std::size_t rowBytes = out.size() / panelRows;
  for (std::size_t column = 0; column < rowBytes; ++column) {
    const std::uint32_t* const row = firstRow + (down * static_cast<std::ptrdiff_t>(column * byteRows));
    for (std::uint32_t i = 0; i < rowWords_; ++i) {
      Block block;
      if (gather(row + (clockwise ? rowWords_ - 1 - i : i), down, block)) {
        const std::uint32_t panelRow = i * kWordPixels;
        Transpose(block);
        PutColumn(out.data() + (panelRow * rowBytes) + column, rowBytes,
                  std::min<std::uint32_t>(kWordPixels, panelRows - panelRow), block, clockwise);
      }
    }
  }
}

template <typename Convert>
void InkBand::WriteRows(std::span<std::uint8_t> out, std::uint32_t wordBytes, Convert convert) const noexcept {
  const bool upsideDown = turn_ == core::PanelTurn::kHalf;
  const auto panelRows = static_cast<std::size_t>(area_.bottom - area_.top);
  const std::size_t rowBytes = out.size() / panelRows;
  for (std::size_t y = 0; y < panelRows; ++y) {
    const std::span<const std::uint32_t> row =
        words_.subspan((upsideDown ? rows_ - 1 - y : y) * std::size_t{rowWords_}, rowWords_);
    for (std::size_t at = 0; at < rowBytes; ++at) {
      const std::size_t word = at / wordBytes;
      const std::uint32_t pixels = convert(upsideDown ? Reversed(row[rowWords_ - 1 - word]) : row[word]);
      out[(y * rowBytes) + at] = static_cast<std::uint8_t>(pixels >> (24 - (at % wordBytes * 8)));
    }
  }
}

void InkBand::Levels(std::span<std::uint8_t> out) const noexcept {
  if (!core::IsQuarterTurn(turn_)) {
    WriteRows(out, 4, [](std::uint32_t word) { return ~word; });
    return;
  }
  TurnAQuarter(out, 4, 0xFF, [](const std::uint32_t* word, std::ptrdiff_t down, Block& block) {
    std::uint32_t ink = 0;
    std::ptrdiff_t at = 0;
    for (std::uint32_t& row : block) {
      ink |= word[at];
      row = ~word[at];
      at += down;
    }
    return ink != 0;
  });
}

void InkBand::Bits(core::PlaneRule rule, std::span<std::uint8_t> out) const noexcept {
  if (!core::IsQuarterTurn(turn_)) {
    WriteRows(out, 2, [rule](std::uint32_t word) {
      std::uint32_t bits = 0;
      WithSelection(rule, [word, &bits](auto select) { bits = Packed(select(word, word << 1U)); });
      return bits;
    });
    return;
  }
  // Every device's panel is turned a quarter. So each rule has its own copy of
  // this loop, and the loop does not choose a rule for every word.
  WithSelection(rule, [this, out](auto select) {
    const auto blank = static_cast<std::uint8_t>(select(0U, 0U));
    TurnAQuarter(out, kRowGroup, blank, [select](const std::uint32_t* word, std::ptrdiff_t down, Block& block) {
      std::uint32_t ink = 0;
      std::ptrdiff_t at = 0;
      for (std::uint32_t& row : block) {
        // A plane has one bit for each pixel, where the band has two. So each
        // word of the block has room for two rows of the page.
        const std::uint32_t one = word[at];
        const std::uint32_t two = word[at + down];
        at += down * 2;
        ink |= one | two;
        row = select((one & kHigh) | ((two & kHigh) >> 1U), ((one & kLow) << 1U) | (two & kLow));
      }
      return ink != 0;
    });
  });
}

}  // namespace bn::ui
