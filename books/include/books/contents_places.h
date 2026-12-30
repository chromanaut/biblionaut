#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/pagination_key.h"
#include "core/block_file.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

class BookShelf;

// Optional hints beside the bundle. Each entry has a layout-independent
// position and room for the last exact rank found inside a sparse stretch.
class ContentsPlaces {
 public:
  ContentsPlaces(core::Storage& storage, const BookShelf& shelf, bool update) noexcept;
  // Select a row by contents ordinal. A writer may need more turns to
  // extend the file or flush a previous group. A read never waits, and
  // neither does a writer whose card failed to extend the file, which then
  // has no row.
  bool More(std::size_t index) noexcept;
  void Flush() noexcept;
  static std::uint32_t Key(const epub::Bundle& bundle, std::size_t document,
                           const epub::BundleChapter& record) noexcept;
  std::optional<layout::ChapterPlace> Place(std::uint32_t key, std::uint32_t blocks) const noexcept;
  void Keep(std::uint32_t key, layout::ChapterPlace place) noexcept;
  std::optional<std::size_t> Rank(layout::ChapterPlace place, PaginationKey key, std::size_t pages) const noexcept;
  void KeepRank(layout::ChapterPlace place, PaginationKey key, std::size_t pages, std::size_t rank) noexcept;

 private:
  core::BlockFile file_{{}};
  std::array<std::uint8_t, core::kSlotBytes> bytes_{};
  std::uint32_t group_ = UINT32_MAX;
  std::size_t at_ = 0;
  bool update_ = false;
  bool dirty_ = false;
};

}  // namespace bn::reader
