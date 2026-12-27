#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/storage.h"
#include "reader/chapter_titles.h"
#include "reader/page_count.h"
#include "reader/pagination_key.h"
#include "reader/workspace.h"

namespace bn::reader {

class BookShelf;
class PageFinder;

// Translates a page's number in its document to its number in the section
// that owns the page's first line.
// One document can contribute its beginning to one section and its end
// to another. Keep document counts independent of those boundaries.
class SectionPages final {
 public:
  explicit SectionPages(core::Storage& storage) noexcept;
  ~SectionPages();
  SectionPages(const SectionPages&) = delete;
  SectionPages& operator=(const SectionPages&) = delete;

  void Forget() noexcept;
  // Release the borrowed work area before a press, import or sleep.
  void Interrupt() noexcept;
  void Pause() noexcept;
  void Imported() noexcept;
  std::optional<PageCount::Number> Number(BookShelf& shelf, std::size_t document,
                                          std::optional<ChapterTitles::Section> section, const PageCount& count,
                                          const layout::ChapterPage& page, std::optional<PaginationKey> key) noexcept;
  bool Ready() const noexcept { return state_ == State::kReady; }
  bool Pending(std::size_t document) const noexcept;
  // A first footer may use saved siblings without borrowing the pager.
  bool RestoreStep(PageFinder& finder) noexcept;
  void Step(PageFinder& finder, const PageCount& count, std::uint64_t until) noexcept;

 private:
  enum class State : std::uint8_t { kIdle, kLocal, kOther, kWaiting, kReady, kFailed };
  enum class Part : std::uint8_t { kWhole, kPrefix, kSuffix };
  struct Piece {
    std::uint16_t document = UINT16_MAX;
    std::uint16_t pages = 0;
    Part part = Part::kWhole;
  };
  struct Other;
  void Fail() noexcept;
  void Local(const PageCount& count) noexcept;
  std::optional<std::size_t> ReadRank(std::uint16_t index, layout::ChapterPlace cut, PaginationKey key,
                                      std::size_t pages) const noexcept;
  void SaveRank(std::size_t document, std::uint16_t index, layout::ChapterPlace cut, PaginationKey key,
                std::size_t pages, std::size_t rank) const noexcept;
  void Advance() noexcept;
  void Add(std::size_t pages) noexcept;
  Part Portion(std::size_t document) const noexcept;
  void Keep(std::size_t document, std::size_t pages) noexcept;
  void ReadOther(PageFinder& finder, std::uint64_t until) noexcept;

  core::Storage& storage_;
  BookShelf* shelf_ = nullptr;
  ChapterTitles::Section section_{};
  std::size_t document_ = 0;
  std::size_t cursor_ = 0;
  std::optional<PaginationKey> key_;
  std::optional<std::size_t> skip_;
  std::optional<std::size_t> end_;
  bool checked_ = false;
  std::size_t before_ = 0;
  std::size_t total_ = 0;
  State state_ = State::kIdle;
  // Only a missing sparse boundary needs a copy of the current starts.
  ReaderWorkspace* workspace_ = nullptr;
  WorkspaceRegion* Scratch() const noexcept { return workspace_ ? &workspace_->Scratch() : nullptr; }
  WorkspacePtr<PageCount> replay_;
  WorkspacePtr<Other> other_;
  // A short run of adjacent files can be traversed in either direction
  // without reading their counts again. Longer runs stream through it.
  std::array<Piece, 16> pieces_{};
};

}  // namespace bn::reader
