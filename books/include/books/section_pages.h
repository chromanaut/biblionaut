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

namespace bn::reader {

class BookShelf;
class PageFinder;

// Translates a page's number in its document to its number in the section
// that owns the page's first line.
// One document can contribute its beginning to one section and its end
// to another. Keep document counts independent of those boundaries.
class SectionPages final {
 public:
  // The most documents whose pages it keeps. A move to a document whose pages,
  // and those of the documents on the way to it, are kept reads no count but
  // that document's own. A longer section keeps the documents nearest to the
  // one shown, which is enough for a reader who goes from each to the next.
  static constexpr std::size_t kMostKept = 128;

  SectionPages(core::Storage& storage, core::TraceStream& stream) noexcept;
  ~SectionPages();
  SectionPages(const SectionPages&) = delete;
  SectionPages& operator=(const SectionPages&) = delete;

  // The viewer found that a document has more pages than a count can have, so
  // the rest of its section does not count it either.
  void TooLong(std::size_t document) noexcept;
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
  // What it keeps of a document, in two bytes: how many pages the section that
  // runs on past the document's end has there, or, with kBeginning, how many
  // the section that ends in the document has. The last three values hold no
  // pages, and are about the document as a whole.
  using Piece = std::uint16_t;
  static constexpr Piece kBeginning = 0x8000;
  static constexpr Piece kUnknown = 0xFFFF;
  static constexpr Piece kFailedOnce = 0xFFFE;
  static constexpr Piece kNoCount = 0xFFFD;
  static_assert(PageCount::kMostPages < kNoCount - kBeginning);
  struct Other;
  void Fail() noexcept;
  void NotCounted(bool tooLong, std::size_t page) noexcept;
  void Local(const PageCount& count) noexcept;
  std::optional<std::size_t> ReadRank(std::uint16_t index, layout::ChapterPlace cut, PaginationKey key,
                                      std::size_t pages) const noexcept;
  // Saves a rank, a step at a time. Returns true while the file is still too
  // short to hold it, which each step makes one sector longer.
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
  void ReadOther(PageFinder& finder, std::uint64_t until) noexcept;
  void Finish(std::size_t pages) noexcept;

  core::Storage& storage_;
  core::TraceStream& stream_;
  BookShelf* shelf_ = nullptr;
  ChapterTitles::Section section_{};
  std::size_t document_ = 0;
  std::size_t cursor_ = 0;
  std::optional<PaginationKey> key_;
  std::optional<std::size_t> skip_;
  std::optional<std::size_t> end_;
  bool checked_ = false;
  // The section's pages before a document, and all of its pages. Once every
  // document has been added, totalsAt_ is the document that before_ is for, and
  // both totals stay while the reader moves within the section.
  std::size_t before_ = 0;
  std::size_t total_ = 0;
  std::optional<std::size_t> totalsAt_;
  State state_ = State::kIdle;
  // Only a missing sparse boundary needs a copy of the current starts.
  ReaderWorkspace* workspace_ = nullptr;
  WorkspaceRegion* Scratch() const noexcept { return workspace_ ? &workspace_->Scratch() : nullptr; }
  WorkspacePtr<PageCount> replay_;
  WorkspacePtr<Other> other_;
  // The pieces of the kMostKept documents from firstKept_ on. A document has
  // the same place in the array wherever the run begins.
  std::size_t firstKept_ = 0;
  std::array<Piece, kMostKept> pieces_{};
};

}  // namespace bn::reader
