#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "layout/chapter_lines.h"

namespace bn::reader {

// Counts the pages of one spine document. SectionPages combines these
// counts for the section named in the footer. The book viewer lays the
// document out page by page from its first line, each page down from where the
// page before it ended, as Down shows them, and passes each page to Add().
// Once the pages reach the chapter's end, the count is done.
//
// A page's number is how many of the counted pages begin before the page's
// end. A page that Down reached from the chapter's first page begins where a
// counted page begins, so its number is that page's. A page that begins
// elsewhere, such as the page where the book was left in another size, or a
// page that Up filled anew from its end, has the number of the counted page
// that holds its last line. So the page that ends the chapter always has the
// chapter's last number, wherever it begins. StartAt() and StartBefore() say
// where the counted pages begin, so that the viewer can show those instead.
//
// Each place takes four bytes. Once the chapter outgrows the array, keep
// every second start, then every fourth, up to every sixteenth. The pages
// from one kept start to the next form a stretch. The end of the same array
// then holds the starts within a few nearby stretches. A page filled down
// from a known start gives the next start for free. After a jump the viewer
// can find missing starts by laying out pages from the nearest kept start.
//
// A chapter with more pages, or with a page that begins at a place too far
// into the chapter to keep in 4 bytes, has no count (TooLong()).
//
// Used by one task.
class PageCount {
 public:
  static constexpr std::size_t kMostKept = 1024;
  static constexpr std::size_t kMostApart = 16;
  static constexpr std::size_t kStretches = 4;
  static constexpr std::size_t kSparse = kMostKept - kStretches * kMostApart;
  static constexpr std::size_t kMostPages = kSparse * kMostApart;

  // Begins counting `chapter` anew, from its first line.
  void Begin(std::size_t chapter) noexcept;
  // Forgets the count, for example when how pages are laid out has changed.
  void Reset() noexcept;

  // The chapter being counted or counted, if Begin() has been called since
  // the last Reset().
  std::optional<std::size_t> Chapter() const noexcept { return chapter_; }

  // A page to lay out: where it begins, and its number.
  struct Page {
    layout::ChapterPlace first;
    std::size_t number = 0;
  };
  // Count the whole chapter, then find how many pages begin before `target`
  // (the end of a page to number) and fill the preceding stretch for a turn
  // back.
  // Returns nothing when ready, paused or unable to count.
  std::optional<Page> Next(layout::ChapterPlace target) const noexcept;
  // Use a page the viewer already laid out if it supplies a missing start.
  void Remember(const layout::ChapterPage& page) noexcept;
  // A pause in finding nearby starts leaves the completed count intact.
  bool Done() const noexcept { return state_ == State::kDone || Paused(); }
  bool Paused() const noexcept { return state_ == State::kPaused; }
  bool TooLong() const noexcept { return state_ == State::kTooLong; }
  // How many of the chapter's pages it has counted so far.
  std::size_t Pages() const noexcept { return pages_; }

  // Counts the page that Next(target) returned; `end` is the chapter's end. A
  // page that ends at the chapter's end is its last. A page that does not move
  // on from where it began ends the count as failed, and so does a page that
  // runs past its stretch when it is laid out again.
  void Add(layout::ChapterPlace target, const layout::ChapterPage& page, layout::ChapterPlace end) noexcept;
  // The pager could not supply a reliable page. Stop an unfinished count,
  // or pause a lookup until the viewer shows another page.
  void LayoutFailed() noexcept;
  void Resume() noexcept;

  // Does a reliable page laid out from a known start agree with the
  // boundaries we kept? A jump or a page filled upward can differ.
  bool Fits(const layout::ChapterPage& page) const noexcept;

  // A page's number and the chapter's page count, once the count is done.
  struct Number {
    std::size_t page = 0;
    std::size_t pages = 0;
  };
  // The number of `page` of `chapter`, if the chapter is the one counted, the
  // count is done, and the count keeps either where the pages around the end of
  // `page` begin or that a counted page begins where `page` does.
  std::optional<Number> NumberOf(std::size_t chapter, const layout::ChapterPage& page) const noexcept;
  // Where the counted page that holds the line at `place` begins, and where the
  // last counted page that begins before `place` does. Both know the pages
  // counted so far, before the count is done. They return nothing for a place
  // past those pages, or in a sparse stretch whose starts are still missing.
  std::optional<layout::ChapterPlace> StartAt(layout::ChapterPlace place) const noexcept;
  std::optional<layout::ChapterPlace> StartBefore(layout::ChapterPlace place) const noexcept;
  // Number of page starts strictly before a section boundary. A missing
  // start within a sparse stretch needs a replay from Next(boundary).
  std::optional<std::size_t> StartsBefore(layout::ChapterPlace boundary) const noexcept;
  // Check a cached rank against the stretch containing the heading.
  bool AllowsRank(layout::ChapterPlace cut, std::size_t rank) const noexcept;
  // The page number written as "12/34" into `out`. Returns an empty view where there
  // is no number, or `out` is too small.
  static std::string_view Write(std::optional<Number> number, std::span<char> out) noexcept;

 private:
  // PageIndex decodes directly into an idle count. Only Restore makes
  // the starts visible, after the last sector passes its checks.
  friend class PageIndex;
  static std::uint8_t ApartFor(std::size_t pages) noexcept;
  static std::size_t KeptFor(std::size_t pages) noexcept;
  static bool ValidStretch(std::uint32_t packed, layout::ChapterPlace after, std::size_t length) noexcept;
  bool ValidStarts(std::size_t pages, layout::ChapterPlace end) const noexcept;
  void Restore(std::size_t chapter, std::size_t pages, layout::ChapterPlace end) noexcept;
  void ClearSlots() noexcept;

  // A place in 4 bytes, in the same order as places: the block in the high 18
  // bits and the characters into it in the low 14. A block holds at most
  // epub::kSegmentMostBlockCharacters (8,192), so the characters fit.
  static constexpr unsigned kIntoBits = 14;
  static constexpr std::uint32_t kMostBlock = (std::uint32_t{1} << (32U - kIntoBits)) - 1U;
  static constexpr std::uint32_t kMostInto = (std::uint32_t{1} << kIntoBits) - 1U;
  static std::optional<std::uint32_t> Pack(layout::ChapterPlace place) noexcept;
  // The same, where a place too far into the chapter to pack is past every
  // place that is not.
  static std::uint32_t PackOrLast(layout::ChapterPlace place) noexcept;
  static layout::ChapterPlace Unpack(std::uint32_t packed) noexcept;

  // Each slot has one word for its stretch index and the number of starts
  // that follow it, then room for the fifteen starts after the first.
  static constexpr std::size_t Slot(std::size_t which) noexcept { return kSparse + (which % kStretches) * kMostApart; }
  static_assert(kSparse % 2 == 0 && kMostKept % 2 == 0 && kMostKept / 2 <= kSparse);

  // How many pages the count keeps for the whole chapter, which is how many
  // stretches it has.
  std::size_t Kept() const noexcept { return (pages_ + apart_ - 1) / apart_; }
  // The stretch that holds a place.
  std::size_t StretchAt(std::uint32_t packed) const noexcept;
  // The last start at or before a place on a page counted so far.
  std::optional<layout::ChapterPlace> LastStart(std::uint32_t packed) const noexcept;
  // How many pages of a stretch come after its first.
  std::size_t PagesAfterFirst(std::size_t which) const noexcept;
  // Where the pages of a stretch after its first begin, as far as they have
  // been laid out again.
  std::span<const std::uint32_t> StartsIn(std::size_t which) const noexcept;
  // Which stretch, if any, needs another page laid out.
  std::optional<std::size_t> Missing(layout::ChapterPlace target) const noexcept;
  // Counts a page of the whole chapter, and one of a stretch laid out again.
  void AddToChapter(const layout::ChapterPage& page, layout::ChapterPlace end) noexcept;
  void AddToStretch(std::size_t which, layout::ChapterPlace next, layout::ChapterPlace end) noexcept;

  std::optional<std::size_t> chapter_;
  layout::ChapterPlace next_;
  std::size_t pages_ = 0;
  // How many pages apart the pages in kept_ are.
  std::uint8_t apart_ = 1;
  enum class State : std::uint8_t { kCounting, kDone, kPaused, kTooLong, kFailed };
  State state_ = State::kCounting;
  std::array<std::uint32_t, kMostKept> kept_{};
};

}  // namespace bn::reader
