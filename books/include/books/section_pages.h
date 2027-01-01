#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/chapter_titles.h"
#include "books/page_count.h"
#include "books/pagination_key.h"
#include "books/workspace.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"

namespace bn::reader {

class BookShelf;
class PageFinder;

// Finds the number of a page in its section, and the number of pages in that
// section, which can span several documents. docs/section-pages.md gives the
// rules.
//
// Call Number() at each drawing. While Pending() returns true and the count of
// the document shown is done, call Step() in idle turns. Number() returns the
// number once Ready() returns true. Before the first footer of a document,
// RestoreStep() can find the number from saved counts alone.
//
// The work allocates objects in the reader workspace, or on the heap. Call
// Interrupt() before other work needs that memory, or an import begins. Before
// a page turn, Pause() is enough. Call Forget() when the book or the layout
// changes.
//
// Used by one task.
class SectionPages final {
 public:
  // The most documents whose numbers of pages to remember. In a longer section,
  // these are the documents nearest to the document shown.
  static constexpr std::size_t kMostKept = 128;

  SectionPages(core::Storage& storage, core::TraceStream& stream) noexcept;
  ~SectionPages();
  SectionPages(const SectionPages&) = delete;
  SectionPages& operator=(const SectionPages&) = delete;

  // Records that `document` has more pages than a count can have, so that the
  // other documents of its section do not count it again.
  void TooLong(std::size_t document) noexcept;
  // Frees the work's objects, and forgets all documents and totals.
  void Forget() noexcept;
  // Frees the work's objects. Step() begins the document in progress again.
  void Interrupt() noexcept;
  // Like Interrupt(), but keeps the pages counted so far of another document,
  // and the objects that hold them. Frees the pager.
  void Pause() noexcept;
  // Call this after an import: the work may have been waiting for that
  // document.
  void Imported() noexcept;
  // Returns the number of `page`, which is in `document` and `section`, or
  // nothing if the number is not known yet or cannot be found. `count` and
  // `key` belong to `document`. Begins new work if the page is in another
  // document or section, or if the previous attempt failed.
  std::optional<PageCount::Number> Number(BookShelf& shelf, std::size_t document,
                                          std::optional<ChapterTitles::Section> section, const PageCount& count,
                                          const layout::ChapterPage& page, std::optional<PaginationKey> key) noexcept;
  // Returns whether the totals of the section are known.
  bool Ready() const noexcept { return state_ == State::kReady; }
  // Returns whether Step() has work for the section of `document`.
  bool Pending(std::size_t document) const noexcept;
  // Does one step of reading the saved counts of other documents. Returns
  // false, and does nothing, if the work has to lay out pages first, waits for
  // an import, or is over.
  bool RestoreStep(PageFinder& finder, const core::Deadline& deadline) noexcept;
  // Advances the section count. Yields during layout on input or timeout.
  void Step(PageFinder& finder, const PageCount& count, const core::Deadline& deadline) noexcept;

 private:
  enum class State : std::uint8_t {
    kIdle,
    kLocal,    // Finding the section's boundaries in the document shown.
    kOther,    // Finding the pages of the document at cursor_.
    kWaiting,  // Waiting for the importer to import the document at cursor_.
    kReady,
    kFailed
  };
  // The part of a document that is in the section.
  enum class Part : std::uint8_t { kWhole, kPrefix, kSuffix };
  // The number of pages that a document adds to a section. The flag kBeginning
  // means that only the document's beginning is in the section. The other three
  // constants are not numbers of pages.
  using Piece = std::uint16_t;
  static constexpr Piece kBeginning = 0x8000;
  static constexpr Piece kUnknown = 0xFFFF;
  static constexpr Piece kFailedOnce = 0xFFFE;
  static constexpr Piece kNoCount = 0xFFFD;  // The document cannot be counted.
  static_assert(PageCount::kMostPages < kNoCount - kBeginning);
  struct Other;
  void Fail() noexcept;
  void NotCounted(bool tooLong, std::size_t page) noexcept;
  void Local(const PageCount& count) noexcept;
  std::optional<std::size_t> ReadRank(std::uint16_t index, layout::ChapterPlace cut, PaginationKey key,
                                      std::size_t pages) const noexcept;
  // Saves a rank. Returns true if the caller must call it again, because the
  // file is still too short. Each call extends the file by at most one sector.
  bool SaveRank(std::size_t document, std::uint16_t index, layout::ChapterPlace cut, PaginationKey key,
                std::size_t pages, std::size_t rank) const noexcept;
  void Advance() noexcept;
  void Add(std::size_t pages) noexcept;
  Part Portion(std::size_t document) const noexcept;
  void Frame() noexcept;
  Piece Kept(std::size_t document) const noexcept;
  void Keep(std::size_t document, Piece piece) noexcept;
  void KeepPages(std::size_t document, std::size_t pages) noexcept;
  std::optional<std::size_t> PagesOf(std::size_t document) const noexcept;
  bool Uncountable() const noexcept;
  bool Move() noexcept;
  void ReadOther(PageFinder& finder, const core::Deadline& deadline) noexcept;
  void Finish(std::size_t pages) noexcept;

  core::Storage& storage_;
  core::TraceStream& stream_;
  BookShelf* shelf_ = nullptr;
  ChapterTitles::Section section_{};
  std::size_t document_ = 0;  // The document shown.
  std::size_t cursor_ = 0;    // The document whose pages to add next.
  std::optional<PaginationKey> key_;
  // How many pages of the document shown begin before the section, and before
  // its end.
  std::optional<std::size_t> skip_;
  std::optional<std::size_t> end_;
  bool checked_ = false;  // Whether Local() has looked for saved ranks.
  // The section's pages before the document shown, and all its pages. totalsAt_
  // is the document that before_ is for, once both are complete.
  std::size_t before_ = 0;
  std::size_t total_ = 0;
  std::optional<std::size_t> totalsAt_;
  State state_ = State::kIdle;
  ReaderWorkspace* workspace_ = nullptr;
  WorkspaceRegion* Scratch() const noexcept { return workspace_ ? &workspace_->Scratch() : nullptr; }
  // A copy of the count of the document shown, which exists only while a
  // boundary is between two starts that the count keeps.
  WorkspacePtr<PageCount> replay_;
  WorkspacePtr<Other> other_;
  // The pieces of kMostKept documents from firstKept_ on. A document's index in
  // the array is its number modulo kMostKept, and does not depend on
  // firstKept_.
  std::size_t firstKept_ = 0;
  std::array<Piece, kMostKept> pieces_{};
};

}  // namespace bn::reader
