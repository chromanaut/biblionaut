#pragma once

#include <compare>  // IWYU pragma: keep (the defaulted operator<=>)
#include <cstdint>

namespace bn::layout {

// The records in which the chapter pager (layout/chapter_pager.h) returns a
// chapter's lines and pages. This header includes no other header of the
// project, so that code which only stores a place or reads a page's lines does
// not depend on the pager.

// A place in a chapter: a block, and the number of characters before the place
// in that block. The place of a line is its first character. The place of the
// chapter's end is the start of the block after its last block.
struct ChapterPlace {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  // In reading order.
  constexpr auto operator<=>(const ChapterPlace&) const noexcept = default;
};

// The flags of a line (ChapterLine::flags).
inline constexpr std::uint8_t kLineKept = 1U << 0U;      // It is kept with the previous line.
inline constexpr std::uint8_t kLineStarts = 1U << 1U;    // It always begins a page.
inline constexpr std::uint8_t kLineHyphen = 1U << 2U;    // A hyphen follows its text.
inline constexpr std::uint8_t kLineLast = 1U << 3U;      // It ends its paragraph, or ends at a forced break.
inline constexpr std::uint8_t kLineOverfull = 1U << 4U;  // It is wider than the lines of its block may be.
inline constexpr std::uint8_t kLineFirst = 1U << 5U;     // It is its block's first line.
// It is in the same table row as the previous line, and the row is laid out
// side by side. The page chooser counts the row as one line, but each line has
// its own `top`.
inline constexpr std::uint8_t kLineSameRow = 1U << 6U;
// It holds only an inline picture that is too large for a line of text
// (PictureStandsAlone()), and is as high as the picture.
inline constexpr std::uint8_t kLinePicture = 1U << 7U;

// A line of a chapter.
struct ChapterLine {
  std::uint32_t block = 0;
  // The characters of the block that are on the line: from `begin` up to, but
  // not including, `end`, as in TextLine. 16 bits are enough for `end`, because
  // a block has at most epub::kSegmentMostBlockCharacters characters.
  std::uint32_t begin = 0;
  std::uint16_t end = 0;
  // The line's indentation (TextLine::indent), in the measure's unit. 0 unless
  // the block keeps its white space as written (epub::kBreakSpaceAsWritten).
  std::uint16_t indent = 0;
  // The width of its characters, without the indentation, in the measure's
  // unit.
  std::uint32_t width = 0;
  // On a page, the distance from the top of the page to the top of the line.
  std::uint32_t top = 0;
  std::uint16_t height = 0;
  // The space above the line, which the page omits if the line is its first,
  // unless the line starts a page (kLineStarts).
  std::uint16_t gap = 0;
  // The number of spaces between its words.
  std::uint16_t spaces = 0;
  std::uint8_t flags = 0;
  // The number of lines that the block's drop cap needs beside it from this line
  // down, including this line. 0 for a line that is not beside a drop cap.
  //
  // The characters of the block's first line include the drop cap, but `width`
  // excludes it. `width` also excludes any spaces between the drop cap and the
  // next word (ParagraphSetter::IsSpace), so code that draws the line must skip
  // those spaces. If the block has fewer lines than the drop cap needs, its
  // last line is higher by the missing lines, and has its text at the top.
  std::uint8_t beside = 0;
  // The position of a line in a table row laid out side by side, in the
  // measure's unit. `left` is the distance from the left edge of the page's text
  // to the left edge of the block's lines, and `room` is the width available to
  // them. For any other line, `room` is 0, and the block's own measures apply.
  std::uint16_t left = 0;
  std::uint16_t room = 0;

  ChapterPlace Place() const noexcept { return {.block = block, .into = begin}; }
  bool Is(std::uint8_t flag) const noexcept { return (flags & flag) != 0; }
};
static_assert(sizeof(ChapterLine) == 32);

// A page.
struct ChapterPage {
  // False above a chapter's first line, and at a chapter's end, where there is
  // no page.
  bool found = false;
  // True if the pager filled the page down from its first line, and false if it
  // filled the page up from its last line.
  bool filledDown = true;
  // Whether the page holds fewer lines than fit, because the line records or
  // the page chooser's entries ran out. Also true if the chapter is damaged and
  // the pager dropped lines from the top of a page filled up, to fit the rest.
  bool cutShort = false;
  // The places of the page's first line, and of the line after its last line.
  ChapterPlace first;
  ChapterPlace next;
  // The distance from the top of the page to the bottom of its last line.
  std::uint32_t height = 0;
  // The number of line records that the page uses.
  std::uint32_t lines = 0;
};

}  // namespace bn::layout
