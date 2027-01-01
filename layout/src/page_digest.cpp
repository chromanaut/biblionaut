#include "layout/page_digest.h"

#include <array>
#include <cstddef>

#include "core/checksum.h"

namespace bn::layout {

namespace {

// Puts numbers into bytes one after another, little-endian.
class Packed final {
 public:
  explicit Packed(std::span<std::uint8_t> bytes) noexcept : bytes_(bytes) {}

  Packed& Put(std::uint32_t value, std::size_t count) noexcept {
    for (std::size_t i = 0; i < count && at_ < bytes_.size(); ++i) {
      bytes_[at_++] = static_cast<std::uint8_t>(value >> (8U * i));
    }
    return *this;
  }

 private:
  std::span<std::uint8_t> bytes_;
  std::size_t at_ = 0;
};

}  // namespace

void PageDigest::Add(std::uint32_t chapter, const ChapterPage& page, std::span<const ChapterLine> lines) noexcept {
  std::array<std::uint8_t, 29> head{};
  Packed(head)
      .Put(chapter, 4)
      .Put(page.first.block, 4)
      .Put(page.first.into, 4)
      .Put(page.next.block, 4)
      .Put(page.next.into, 4)
      .Put(page.height, 4)
      .Put(static_cast<std::uint32_t>(lines.size()), 4)
      .Put((page.filledDown ? 1U : 0U) | (page.cutShort ? 2U : 0U), 1);
  crc_ = core::Crc32(head, crc_);
  for (const ChapterLine& line : lines) {
    std::array<std::uint8_t, 28> bytes{};
    Packed(bytes)
        .Put(line.block, 4)
        .Put(line.begin, 4)
        .Put(line.end, 4)
        .Put(line.width, 4)
        .Put(line.top, 4)
        .Put(line.height, 2)
        .Put(line.gap, 2)
        .Put(line.spaces, 2)
        .Put(line.flags, 1)
        .Put(line.beside, 1);
    crc_ = core::Crc32(bytes, crc_);
    if (line.room != 0) {
      std::array<std::uint8_t, 4> cell{};
      Packed(cell).Put(line.left, 2).Put(line.room, 2);
      crc_ = core::Crc32(cell, crc_);
    }
    if (line.indent != 0) {
      std::array<std::uint8_t, 2> indent{};
      Packed(indent).Put(line.indent, 2);
      crc_ = core::Crc32(indent, crc_);
    }
  }
  ++pages_;
  lines_ += lines.size();
}

}  // namespace bn::layout
