#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/line_breaker.h"
#include "layout/made_up_setting.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"

namespace bn::tools {

using PageGeometry = layout::PageGeometry;

// A layout::ChapterLine with its flags as separate members, and with its text.
struct ChapterLine {
  // The line's characters in its block: from `begin` up to, and not including,
  // `end`.
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
  std::uint32_t width = 0;
  std::uint16_t indent = 0;
  std::uint16_t height = 0;
  std::uint16_t gap = 0;
  std::uint16_t spaces = 0;
  bool keep = false;      // kLineKept
  bool starts = false;    // kLineStarts
  bool hyphen = false;    // kLineHyphen
  bool last = false;      // kLineLast
  bool overfull = false;  // kLineOverfull
  bool first = false;     // kLineFirst
  bool picture = false;   // kLinePicture
  std::uint8_t beside = 0;
  bool sameRow = false;  // kLineSameRow
  std::uint16_t left = 0;
  std::uint16_t room = 0;
  std::string text;  // With kPictureByte for each picture.
};

// The byte that represents a picture in a block's text.
inline constexpr char kPictureByte = layout::ChapterPager::kPictureByte;

// A line of a chapter: the number of its block, and its number in the block.
// The end of a chapter is line 0 of the block after the last.
struct LineRef {
  std::uint32_t block = 0;
  std::uint32_t line = 0;

  bool operator==(const LineRef&) const = default;
  auto operator<=>(const LineRef&) const = default;
};

// A block that Pager has read and laid out.
struct SetBlock {
  std::uint8_t kind = 0;
  std::uint8_t level = 0;
  // The number of characters in the drop cap, from the block's record.
  std::uint8_t dropped = 0;
  // For the first block of a list item: the number of its epub::StyleMarker,
  // and the item's number.
  std::uint8_t marker = 0;
  std::uint32_t markerNumber = 0;
  // The marker and the number of each enclosing item that begins with the same
  // block, from the innermost.
  std::vector<std::pair<std::uint8_t, std::uint32_t>> outer;
  std::uint32_t characters = 0;
  std::uint32_t charactersBefore = 0;
  std::vector<ChapterLine> lines;
};

// A page.
struct Page {
  // False if the page does not exist, such as a page above a chapter's first
  // line.
  bool found = false;
  // Whether the pager filled the page down from its first line, and not up from
  // its last.
  bool filledDown = true;
  // Whether the page could hold more lines than it has (ChapterPage::cutShort).
  bool cutShort = false;
  LineRef first;
  LineRef next;  // The line after its last.
  std::uint32_t height = 0;
  std::vector<LineRef> lines;
  std::vector<std::uint32_t> tops;  // The top of each line, from the top of the page.
  // The lines as the pager returned them, for reader::PageDrawer.
  std::vector<layout::ChapterLine> laid;
};

// Lays out a chapter of a bundle in pages, for bn-pages (docs/pages.md).
//
// The pages come from the firmware's layout::ChapterPager. This class runs it
// to completion, adds the text of each line, and identifies a line by its
// number in its block. It also checks that each line of a page is the same as
// when the pager lays out the line's block alone.
class Pager {
 public:
  // `reader` must have the chapter open. The caller may use it between calls to
  // this Pager, but must not open another chapter. `setting` and `measure` must
  // use the same unit. All three must outlast this Pager.
  //
  // A page holds at most `mostLines` lines, or ChapterPager::kMinLines if that
  // is more. Each line of each cell of a table counts.
  Pager(epub::SegmentReader& reader, const PageGeometry& geometry, std::size_t mostLines, layout::BlockSetting& setting,
        layout::TextMeasure& measure);

  // The functions below return false if they cannot read or lay out the
  // chapter, and Error() then returns the reason.

  // Reads and lays out a block. Pager keeps a fixed number of blocks, and drops
  // the oldest to make room for another. A block that the caller holds stays
  // valid.
  bool Block(std::uint32_t block, std::shared_ptr<const SetBlock>& set);
  // Finds the line of a block that holds the character at `into`.
  bool LineHolding(std::uint32_t block, std::uint32_t into, LineRef& line);
  // Lays out the page that begins with the line `first`.
  bool Forward(LineRef first, Page& page);
  // Lays out the page that ends above the line `before`. If the page reaches a
  // line that starts a page, the result is the page filled down from that line.
  bool Back(LineRef before, Page& page);
  // Lays out the page that the book viewer shows when it opens the chapter at a
  // place. The page begins with the line that holds the place, or above it if
  // that line is kept with the lines before it.
  bool Entering(std::uint32_t block, std::uint32_t into, Page& page);

  // Returns the line after the chapter's last.
  LineRef End() const { return {.block = reader_.Blocks(), .line = 0}; }
  const std::string& Error() const { return error_; }
  // Returns how many blocks the pager has passed to the setter.
  std::uint64_t BlocksSet() const { return pager_.BlocksSet(); }

 private:
  bool Fail(const std::string& what, epub::SegmentStatus status);
  // Steps the pager until it finishes its work. `begun` is the status that the
  // pager returned when the work began.
  bool Run(layout::PagerStatus begun, const std::string& what);
  // Reads a block's record and its characters.
  bool Read(std::uint32_t block, SetBlock& set, std::string& characters);
  // Convert between a line and the place where it begins.
  bool PlaceOf(LineRef line, layout::ChapterPlace& place);
  bool RefOf(layout::ChapterPlace place, LineRef& line);
  // Copies the pager's page, and compares each line with the same line of its
  // block.
  bool Take(Page& page);

  epub::SegmentReader& reader_;
  PageGeometry geometry_;
  std::vector<layout::LineBreaker::Node> nodes_;
  std::vector<layout::ParagraphSetter::Record> records_;
  layout::ParagraphSetter setter_;
  std::vector<layout::PageFromBottom::Entry> entries_;
  std::vector<layout::ChapterLine> lines_;
  layout::ChapterPager pager_;
  std::string error_;
  // The blocks that Pager keeps, and their numbers from the oldest to the
  // newest.
  std::map<std::uint32_t, std::shared_ptr<const SetBlock>> blocks_;
  std::vector<std::uint32_t> order_;
};

}  // namespace bn::tools
