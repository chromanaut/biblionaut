#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "layout/chapter_pager.h"

namespace bn::reader {

// Counts the pages of one chapter, for the page's number and the chapter's
// page count on the line below a page ("12/34"). The book viewer lays the
// chapter out page by page from its first line, each page down from where the
// page before it ended, as Down shows them, and passes each page to Add().
// Once the pages reach the chapter's end, the count is done.
//
// A page's number is how many of the counted pages begin at or before the
// page's first line. A page that Down reached from the chapter's first page
// begins where a counted page begins, so its number is that page's. A page
// that begins elsewhere, such as the page where the book was left in another
// size, or a page that Up filled anew from its end, has the number of the
// counted page that holds its first line.
//
// It keeps where each page begins, in 4 bytes, for at most kMostPages pages,
// 4 KB. A chapter with more pages, or with a page that begins at a place too
// far into the chapter to keep in 4 bytes, has no count (TooLong()).
//
// Used by one task.
class PageCount {
 public:
  // The most pages of a chapter that it counts.
  static constexpr std::size_t kMostPages = 1024;

  // Begins counting `chapter` anew, from its first line.
  void Begin(std::size_t chapter) noexcept;
  // Forgets the count, for example when how pages are laid out has changed.
  void Reset() noexcept;

  // The chapter being counted or counted, if Begin() has been called since
  // the last Reset().
  std::optional<std::size_t> Chapter() const noexcept { return chapter_; }
  // Where the next page to count begins.
  layout::ChapterPlace Next() const noexcept { return next_; }
  // Whether the count is over: done, too long or failed.
  bool Over() const noexcept { return done_ || tooLong_ || failed_; }
  bool Done() const noexcept { return done_; }
  bool TooLong() const noexcept { return tooLong_; }
  // How many pages it has counted so far.
  std::size_t Pages() const noexcept { return pages_; }

  // Counts a page, which begins at Next(); `end` is the chapter's end. A page
  // that ends at the chapter's end is its last, and ends the count. A page
  // that does not move on from where it began ends the count as failed.
  void Add(const layout::ChapterPage& page, layout::ChapterPlace end) noexcept;
  // Ends the count as failed, for example because the pager could not lay out
  // a page.
  void Fail() noexcept { failed_ = true; }

  // A page's number and the chapter's page count, once the count is done.
  struct Number {
    std::size_t page = 0;
    std::size_t pages = 0;
  };
  // The number of the page of `chapter` that begins at `first`, if the
  // chapter is the one counted and the count is done.
  std::optional<Number> NumberOf(std::size_t chapter, layout::ChapterPlace first) const noexcept;
  // The same, written as "12/34" into `out`. Returns an empty view where there
  // is no number, or `out` is too small.
  static std::string_view Write(std::optional<Number> number, std::span<char> out) noexcept;

 private:
  // A place in 4 bytes, in the same order as places: the block in the high 18
  // bits and the characters into it in the low 14. A block holds at most
  // epub::kSegmentMostBlockCharacters (8,192), so the characters fit.
  static constexpr unsigned kIntoBits = 14;
  static constexpr std::uint32_t kMostBlock = (std::uint32_t{1} << (32U - kIntoBits)) - 1U;
  static constexpr std::uint32_t kMostInto = (std::uint32_t{1} << kIntoBits) - 1U;
  static std::optional<std::uint32_t> Pack(layout::ChapterPlace place) noexcept;

  std::optional<std::size_t> chapter_;
  layout::ChapterPlace next_;
  std::size_t pages_ = 0;
  bool done_ = false;
  bool tooLong_ = false;
  bool failed_ = false;
  std::array<std::uint32_t, kMostPages> starts_{};
};

}  // namespace bn::reader
