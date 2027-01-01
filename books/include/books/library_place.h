#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/checksum.h"
#include "core/text.h"

namespace bn::reader {

// Identifies a page of the library by its first book, and stores the row of the
// mark. To return to the page, the library lists the books from that book on
// (BookShelf::Window::From::kName). See docs/screens.md, Returning to a page.
struct LibraryPlace {
  // The settings have room for only this many bytes of a name. The checksum of
  // the whole name distinguishes books whose names begin with the same bytes.
  static constexpr std::size_t kMostNameBytes = 40;

  // The first book's number in the library's order (books/reading_order.h), the
  // CRC-32 of its name, and the first bytes of its name. An empty name means the
  // library's first page.
  std::uint32_t read = 0;
  std::uint32_t nameChecksum = 0;
  std::array<char, kMostNameBytes> nameBytes{};
  std::uint8_t nameLength = 0;
  // The row of the mark on the page, from 0.
  std::uint8_t row = 0;

  std::string_view Name() const noexcept { return {nameBytes.data(), nameLength}; }
  void SetName(std::string_view name) noexcept {
    nameChecksum = core::Crc32(core::BytesOf(name));
    const std::string_view kept = core::Part(name, 0, std::min(name.size(), kMostNameBytes));
    nameBytes.fill('\0');
    std::ranges::copy(kept, nameBytes.begin());
    nameLength = static_cast<std::uint8_t>(kept.size());
  }
  // Returns whether `name` is the whole name of the page's first book.
  bool BeganWith(std::string_view name) const noexcept {
    return name.starts_with(Name()) && core::Crc32(core::BytesOf(name)) == nameChecksum;
  }
  bool operator==(const LibraryPlace&) const noexcept = default;
};

}  // namespace bn::reader
