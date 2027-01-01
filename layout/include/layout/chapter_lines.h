#pragma once

#include <compare>  // IWYU pragma: keep (the defaulted operator<=>)
#include <cstdint>

namespace bn::layout {

// The records in which the pager returns a chapter's lines and pages
// (layout/chapter_pager.h): a place in a chapter, a line, and a page. Code
// that keeps a place or reads a page's lines needs nothing else of the pager,
// so this header includes none of the project's other headers.

// A place in a chapter: a block, and a count of characters into it. A
// line's place is where it begins. The block after a chapter's last block,
// with no characters, is the chapter's end.
struct ChapterPlace {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  // In reading order.
  constexpr auto operator<=>(const ChapterPlace&) const noexcept = default;
};

// The flags of a line (ChapterLine::flags).
inline constexpr std::uint8_t kLineKept = 1U << 0U;      // It is kept with the line before it.
inline constexpr std::uint8_t kLineStarts = 1U << 1U;    // It starts a page, whatever is above it.
inline constexpr std::uint8_t kLineHyphen = 1U << 2U;    // A hyphen is shown at its end.
inline constexpr std::uint8_t kLineLast = 1U << 3U;      // It ends its paragraph, or at a forced break.
inline constexpr std::uint8_t kLineOverfull = 1U << 4U;  // It is wider than its block's lines may be.
inline constexpr std::uint8_t kLineFirst = 1U << 5U;     // It is its block's first line.
// It is in the same row of a table as the line before it, and the page
// chooser counts the two as one line. Its `top` is still its own.
inline constexpr std::uint8_t kLineSameRow = 1U << 6U;
// It holds nothing but a picture among the words that stands on a line of its
// own (PictureStandsAlone()), and is as high as the picture.
inline constexpr std::uint8_t kLinePicture = 1U << 7U;

// One line of a chapter. 32 bytes.
struct ChapterLine {
  std::uint32_t block = 0;
  // The characters of the block that are on it: from `begin` up to, and
  // not including, `end`, as TextLine has them. A block has at most
  // epub::kSegmentMostBlockCharacters characters, so 16 bits hold `end`.
  std::uint32_t begin = 0;
  std::uint16_t end = 0;
  // How far in the line's text begins from where the line does, in the
  // measure's unit: its indentation, in a block that keeps its spaces as
  // written (TextLine::indent). 0 on any other line.
  std::uint16_t indent = 0;
  // How wide its characters are, in the measure's unit.
  std::uint32_t width = 0;
  // On a page: where the line begins, down from the top of the page.
  std::uint32_t top = 0;
  std::uint16_t height = 0;
  // The space that belongs above it, whether or not the page has it there.
  std::uint16_t gap = 0;
  // How many spaces between words it has.
  std::uint16_t spaces = 0;
  std::uint8_t flags = 0;
  // On a line that stands beside its block's drop cap: how many such lines
  // there are from this one down, including this one, which on the block's
  // first line is all of them. 0 on any other line. The first line's
  // characters begin with the capital's, and its width covers only the
  // text after the capital. The setter leaves out any spaces between the
  // capital and the next word (ParagraphSetter::IsSpace), so the width does
  // not count them, and code that draws the line skips them. The last of
  // these lines may be higher than the others, by one line for each line
  // that the block lacks, with its text at the top.
  std::uint8_t beside = 0;
  // In a row of a table laid out side by side: where its block's lines begin
  // in its cell, measured from the side of the page that lines are measured
  // from, and how wide they may be, in the measure's unit. A room of 0 marks
  // a line in no such row, which is as wide as its block's lines may be.
  std::uint16_t left = 0;
  std::uint16_t room = 0;

  ChapterPlace Place() const noexcept { return {.block = block, .into = begin}; }
  bool Is(std::uint8_t flag) const noexcept { return (flags & flag) != 0; }
};
static_assert(sizeof(ChapterLine) == 32);

// A page.
struct ChapterPage {
  // The page exists. There is no page above a chapter's first line, and
  // none that begins at a chapter's end.
  bool found = false;
  // True if it was filled down from its first line; false if it was filled
  // up from its last.
  bool filledDown = true;
  // It holds fewer lines than it could. Either the records or entries ran
  // out, or the pager dropped lines from the top of a page filled up because
  // the lines it read exceeded the page's height, which only a damaged
  // chapter causes.
  bool cutShort = false;
  // Its first line, and the line after its last.
  ChapterPlace first;
  ChapterPlace next;
  // How far down its lines reach, from the top of the page to the bottom of
  // the last line; and how many lines there are in the records.
  std::uint32_t height = 0;
  std::uint32_t lines = 0;
};

}  // namespace bn::layout
