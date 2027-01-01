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

// Identifies the count of a chapter: the number of documents in the book, the
// chapter, its number of blocks, and its key from PageFinder::CountKey().
struct PageIndexEntry {
  std::uint16_t documents = 0;
  std::size_t chapter = 0;
  std::uint32_t blocks = 0;
  PaginationKey key;
};

// A summary of a saved count, for a section's page number.
struct PageSummary {
  std::size_t pages = 0;
  std::optional<std::size_t> before;  // The number of pages that begin before the place passed to Summarize().
  // The least and the most that this number can be, if the place is between two
  // saved starts. `before` is then empty.
  std::size_t least = 0;
  std::size_t most = 0;
};

enum class PageIndexStatus : std::uint8_t {
  kMore,         // Call Step() again.
  kOk,           // The index has loaded the count, or the count is on the card.
  kMiss,         // The card has no valid record for the entry.
  kInvalid,      // The entry, the path, or the count is not valid, or no operation has begun.
  kStoreFailed,  // The card failed: StoreStatus() returns the reason.
};

// Saves the page counts of chapters on the card, and loads them again.
// docs/page-index.md describes the files.
//
// Load(), Summarize(), and Save() begin an operation, and cancel the previous
// one. While an operation returns kMore, call Step(), and keep the count or the
// summary alive and unchanged. Each step does at most one transfer of up to two
// sectors, or one sync.
//
// Used by one task.
class PageIndex {
 public:
  explicit PageIndex(core::Storage& storage) noexcept : storage_(storage) {}

  // Loads a count into `count`, which must be reset. Unless the result is kOk,
  // `count` stays reset.
  [[nodiscard]] PageIndexStatus Load(std::string_view epubPath, PageIndexEntry entry, PageCount& count) noexcept;
  // Reads how many pages the chapter has and how many begin before `cut`, after
  // the same checks as Load(). Unless the result is kOk, `summary` is empty.
  //
  // After kOk and kMiss the file stays open, so that the next summary for the
  // same book and layout needs fewer reads. Call Cancel() before you summarize
  // another book, or before anything else writes to the file.
  [[nodiscard]] PageIndexStatus Summarize(std::string_view epubPath, PageIndexEntry entry, layout::ChapterPlace cut,
                                          PageSummary& summary) noexcept;
  // Saves a finished count. Writes nothing if the card has the same record.
  [[nodiscard]] PageIndexStatus Save(std::string_view epubPath, PageIndexEntry entry, const PageCount& count) noexcept;
  [[nodiscard]] PageIndexStatus Step() noexcept;
  // Ends the operation and closes the file.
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
