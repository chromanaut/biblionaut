#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "layout/chapter_lines.h"

namespace bn::reader {

// Counts the pages of one chapter (one document of the spine), and knows where
// they begin. SectionPages (books/section_pages.h) combines these counts into
// the number that the footer shows.
//
// The caller lays out the pages in order, each from where the previous page
// ends. Next() returns the page to lay out, and Add() adds it to the count. The
// count is done when a page ends at the chapter's end.
//
// A page's number is the number of counted pages that begin before the page's
// end. A page that begins between two counted starts, such as a page that the
// pager filled upward, therefore has the number of the counted page that holds
// its last line.
//
// The count keeps each start in 4 bytes. For a chapter of more than kMostKept
// pages, it keeps only every second start, and then every fourth, up to every
// kMostApart-th. A stretch is the pages from one kept start to the next. If
// the count keeps only some starts, the end of the array holds the other starts
// of up to kStretches stretches. To find those starts, the caller lays out the
// pages again: Next() returns these pages too. Remember() uses pages that the
// viewer lays out anyway.
//
// A chapter cannot be counted, and TooLong() returns true, if it has more than
// kMostPages pages or a start that does not fit in 4 bytes.
//
// Used by one task.
class PageCount {
 public:
  static constexpr std::size_t kMostKept = 1024;  // The most starts in the array.
  static constexpr std::size_t kMostApart = 16;   // The most pages from one kept start to the next.
  static constexpr std::size_t kStretches = 4;    // The most stretches whose other starts the count keeps.
  // The most starts of the whole chapter if it keeps only some of them.
  static constexpr std::size_t kSparse = kMostKept - kStretches * kMostApart;
  static constexpr std::size_t kMostPages = kSparse * kMostApart;

  // Begins the count of `chapter` from its first line.
  void Begin(std::size_t chapter) noexcept;
  // Forgets the count. Call this when the layout of pages changes.
  void Reset() noexcept;

  // The chapter that Begin() or PageIndex set, or nothing after Reset().
  std::optional<std::size_t> Chapter() const noexcept { return chapter_; }

  // A page to lay out: where it begins, and its number.
  struct Page {
    layout::ChapterPlace first;
    std::size_t number = 0;
  };
  // Returns the page to lay out next. Until the count is done, this is the
  // chapter's next page. After that, it is a page whose layout gives a missing
  // start. `target` is the end of the page to number: Next() first looks for
  // missing starts before `target` in its stretch, and then in the previous
  // stretch, for a turn back. Returns nothing if neither lacks a start, or if
  // the count is paused or has failed.
  std::optional<Page> Next(layout::ChapterPlace target) const noexcept;
  // Adds the next start from a page that the viewer laid out, if that start is
  // missing and Next() would return the same page.
  void Remember(const layout::ChapterPage& page) noexcept;
  // Returns whether the whole chapter is counted. This includes a paused count,
  // because only the search for missing starts is paused.
  bool Done() const noexcept { return state_ == State::kDone || Paused(); }
  bool Paused() const noexcept { return state_ == State::kPaused; }
  bool TooLong() const noexcept { return state_ == State::kTooLong; }
  // The number of pages counted so far.
  std::size_t Pages() const noexcept { return pages_; }

  // Adds the page that Next(target) returned, as the caller laid it out. `end`
  // is the chapter's end. The count fails if the page does not end after its
  // start, or contradicts a start that the count has.
  void Add(layout::ChapterPlace target, const layout::ChapterPage& page, layout::ChapterPlace end) noexcept;
  // Call this if the page cannot be laid out reliably. An unfinished count
  // fails. A finished one pauses, and Next() returns nothing until Resume().
  void LayoutFailed() noexcept;
  void Resume() noexcept;

  // Returns whether `page` agrees with the starts of a finished count. Also
  // returns true for a page that cannot be compared, such as a page that the
  // pager filled upward, or a page that begins inside a counted page.
  bool Fits(const layout::ChapterPage& page) const noexcept;

  // A page's number and the chapter's page count, once the count is done.
  struct Number {
    std::size_t page = 0;
    std::size_t pages = 0;
  };
  // Returns the number of `page`. Returns nothing if the count is not done or
  // is for another chapter. Also returns nothing if the count lacks the starts
  // around the page's end, and the page does not begin at a known start.
  std::optional<Number> NumberOf(std::size_t chapter, const layout::ChapterPage& page) const noexcept;
  // StartAt() returns where the counted page that holds the line at `place`
  // begins. StartBefore() returns the last counted start before `place`. Both
  // also work on an unfinished count. They return nothing for a place after the
  // pages counted so far, or if the start is missing.
  std::optional<layout::ChapterPlace> StartAt(layout::ChapterPlace place) const noexcept;
  std::optional<layout::ChapterPlace> StartBefore(layout::ChapterPlace place) const noexcept;
  // Returns how many counted pages begin before `boundary`, such as a heading.
  // Returns nothing if the count is not done, or lacks the starts around the
  // boundary: lay out the pages of Next(boundary) to find them.
  std::optional<std::size_t> StartsBefore(layout::ChapterPlace boundary) const noexcept;
  // Returns whether StartsBefore(cut) could be `rank`, as far as the count
  // knows. Use it to check a rank that ContentsPlaces saved.
  bool AllowsRank(layout::ChapterPlace cut, std::size_t rank) const noexcept;
  // Writes the number as "12/34" into `out`, and returns it. Returns an empty
  // text if there is no number, or if `out` is too small.
  static std::string_view Write(std::optional<Number> number, std::span<char> out) noexcept;

 private:
  // PageIndex reads saved starts directly into kept_, and calls Restore() once
  // it has checked all of them.
  friend class PageIndex;
  static std::uint8_t ApartFor(std::size_t pages) noexcept;
  static std::size_t KeptFor(std::size_t pages) noexcept;
  static bool ValidStretch(std::uint32_t packed, layout::ChapterPlace after, std::size_t length) noexcept;
  bool ValidStarts(std::size_t pages, layout::ChapterPlace end) const noexcept;
  void Restore(std::size_t chapter, std::size_t pages, layout::ChapterPlace end) noexcept;
  void ClearSlots() noexcept;

  // A packed place: the block in the high 18 bits, and the characters into it
  // in the low 14. Packed places compare as places do. A block has at most
  // epub::kSegmentMostBlockCharacters (8,192) characters, so they always fit.
  static constexpr unsigned kIntoBits = 14;
  static constexpr std::uint32_t kMostBlock = (std::uint32_t{1} << (32U - kIntoBits)) - 1U;
  static constexpr std::uint32_t kMostInto = (std::uint32_t{1} << kIntoBits) - 1U;
  static std::optional<std::uint32_t> Pack(layout::ChapterPlace place) noexcept;
  // Returns the packed place, or the largest number if the place does not fit.
  static std::uint32_t PackOrLast(layout::ChapterPlace place) noexcept;
  static layout::ChapterPlace Unpack(std::uint32_t packed) noexcept;

  // Returns where in kept_ the slot for a stretch begins. A slot holds all
  // starts of one stretch except the first. The slot's first word gives the
  // number of the stretch, and how many starts follow.
  static constexpr std::size_t Slot(std::size_t which) noexcept { return kSparse + (which % kStretches) * kMostApart; }
  static_assert(kSparse % 2 == 0 && kMostKept % 2 == 0 && kMostKept / 2 <= kSparse);

  // Returns the number of starts kept for the whole chapter, which is also the
  // number of stretches.
  std::size_t Kept() const noexcept { return (pages_ + apart_ - 1) / apart_; }
  // Returns the stretch that holds a place.
  std::size_t StretchAt(std::uint32_t packed) const noexcept;
  // Returns the last counted start at or before a place, if the count has it.
  std::optional<layout::ChapterPlace> LastStart(std::uint32_t packed) const noexcept;
  // Returns how many pages a stretch has after its first page.
  std::size_t PagesAfterFirst(std::size_t which) const noexcept;
  // Returns the starts that the count has in a stretch, without the first.
  std::span<const std::uint32_t> StartsIn(std::size_t which) const noexcept;
  // Returns the stretch in which Next() is to find a start, or nothing.
  std::optional<std::size_t> Missing(layout::ChapterPlace target) const noexcept;
  // Add() for an unfinished count, and for a stretch of a finished one.
  void AddToChapter(const layout::ChapterPage& page, layout::ChapterPlace end) noexcept;
  void AddToStretch(std::size_t which, layout::ChapterPlace next, layout::ChapterPlace end) noexcept;

  std::optional<std::size_t> chapter_;
  layout::ChapterPlace next_;
  std::size_t pages_ = 0;
  // The number of pages in a stretch, except in the last, which can be shorter.
  std::uint8_t apart_ = 1;
  enum class State : std::uint8_t { kCounting, kDone, kPaused, kTooLong, kFailed };
  State state_ = State::kCounting;
  std::array<std::uint32_t, kMostKept> kept_{};
};

}  // namespace bn::reader
