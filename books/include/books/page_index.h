#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/page_count.h"
#include "books/pagination_key.h"
#include "core/block_file.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

inline constexpr std::uint16_t kPageIndexFormat = 1;

// The open chapter and its identity from PageFinder::CountKey.
struct PageIndexEntry {
  std::uint16_t documents = 0;
  std::size_t chapter = 0;
  std::uint32_t blocks = 0;
  PaginationKey key;
};

// A section uses the whole document, the starts before a heading, or
// the remaining starts. Only a gap in a sparse record can hide the rank.
struct PageSummary {
  std::size_t pages = 0;
  std::optional<std::size_t> before;
  // Inclusive limits when the cut is between two retained starts.
  std::size_t least = 0;
  std::size_t most = 0;
};

enum class PageIndexStatus : std::uint8_t {
  kMore,         // Call Step again.
  kOk,           // Loaded or safely saved.
  kMiss,         // Absent, damaged or stale.
  kInvalid,      // Invalid request or count.
  kStoreFailed,  // StoreStatus reports how.
};

// One operation at a time. Load and Save open the file. While they return
// kMore, keep the count alive and unchanged and call Step or Cancel before
// using it again. Each step transfers at most two sectors or syncs once.
// Starting another operation cancels the previous one, and closes the file
// except as Summarize says. See docs/page-index.md.
class PageIndex {
 public:
  explicit PageIndex(core::Storage& storage) noexcept : storage_(storage) {}

  // Load into a reset count. A miss or failure leaves it reset.
  [[nodiscard]] PageIndexStatus Load(std::string_view epubPath, PageIndexEntry entry, PageCount& count) noexcept;
  // Validate the complete record without restoring its starts. Publish
  // the result only on kOk. Keep summary alive until completion or Cancel.
  // The file stays open after kOk and kMiss, with the sector of the directory
  // that names the record. So a caller that asks for one chapter of a book
  // after another opens the file once, and reads that sector again only for a
  // chapter in another part of the directory. Cancel closes the file: call it
  // before another book, or anyone else's save.
  [[nodiscard]] PageIndexStatus Summarize(std::string_view epubPath, PageIndexEntry entry, layout::ChapterPlace cut,
                                          PageSummary& summary) noexcept;
  // Save a completed count. An identical record needs no write.
  [[nodiscard]] PageIndexStatus Save(std::string_view epubPath, PageIndexEntry entry, const PageCount& count) noexcept;
  [[nodiscard]] PageIndexStatus Step() noexcept;
  void Cancel() noexcept;
  core::StorageStatus StoreStatus() const noexcept { return status_; }

 private:
  enum class Stage : std::uint8_t { kIdle, kDirectory, kRead, kPad, kAppend, kSync, kPublish, kFinish };
  PageIndexStatus Open(std::string_view epubPath, PageIndexEntry entry) noexcept;
  PageIndexStatus Directory() noexcept;
  PageIndexStatus Locate() noexcept;
  PageIndexStatus Read() noexcept;
  PageIndexStatus Miss() noexcept;
  PageIndexStatus Append() noexcept;
  PageIndexStatus Finish(PageIndexStatus result) noexcept;
  PageIndexStatus Failed(core::StorageStatus status) noexcept;

  core::Storage& storage_;
  core::BlockFile file_{{}};
  core::StorageStatus status_ = core::StorageStatus::kOk;
  Stage stage_ = Stage::kIdle;
  PageIndexEntry entry_;
  PageSummary* summary_ = nullptr;
  layout::ChapterPlace cut_;
  std::size_t below_ = 0;
  std::uint32_t previous_ = 0;
  bool exact_ = false;
  PageCount* destination_ = nullptr;
  const PageCount* source_ = nullptr;
  std::array<std::uint8_t, 2 * core::kSlotBytes> slots_{};
  std::size_t current_ = 0;
  std::uint32_t sequence_ = 0;
  std::uint32_t record_ = 0;
  std::size_t pages_ = 0;
  std::size_t kept_ = 0;
  std::size_t part_ = 0;

  core::Slot DirectorySlot() noexcept { return core::Slot(slots_.data() + current_, core::kSlotBytes); }
  core::Slot Scratch() noexcept { return core::Slot(slots_.data() + core::kSlotBytes - current_, core::kSlotBytes); }
};

}  // namespace bn::reader
