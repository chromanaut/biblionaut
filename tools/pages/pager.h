#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/made_up_setting.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"

// A chapter of a bundle set in pages, for bn-pages.
//
// The pages are the firmware's own: layout::ChapterPager reads the chapter
// through the reader of its segment, sets each block with the paragraph
// setter and chooses pages with the page chooser. What is here is the rest
// of what a tool needs: the text of each line, which the pager does not
// give; and a line known by its number in its block, as a tool that prints
// lines would have it.
//
// What a block's record comes to on a page is the pager's to ask and
// whoever makes one of these's to answer: by the made-up rules in the
// made-up face (layout/made_up_setting.h), which the device check for
// pages sets by too, or in a fonts image's faces (layout/face_setting.h).
//
// A place in a chapter is a block and how many characters into it. A line
// is known here by its block and which of the block's lines it is.

namespace bn::tools {

// What a page is set to.
using PageGeometry = layout::PageGeometry;

// One line of a block.
struct ChapterLine {
  std::uint32_t begin = 0;  // The characters of the block that are on it: from here
  std::uint32_t end = 0;    // up to, and not including, here.
  std::uint32_t width = 0;
  std::uint16_t height = 0;
  std::uint16_t gap = 0;     // The space that belongs above it.
  std::uint16_t spaces = 0;  // How many places between words it has.
  bool keep = false;         // It is kept with the line before.
  bool starts = false;       // It starts a page.
  bool hyphen = false;       // A hyphen is shown at its end.
  bool last = false;         // It ends its paragraph, or a line the text asked to end.
  bool overfull = false;     // It is wider than its block's lines may be.
  bool first = false;        // It is its block's first line.
  // How many lines beside its block's dropped capital there are from it
  // down, itself among them; 0 for a line that is beside none.
  std::uint8_t beside = 0;
  // In a row of a table set side by side: it is one line with the line
  // before as pages are chosen, if it is not the row's first; where its
  // cell's columns begin and how wide they are. A room of 0 is a line of no
  // such row.
  bool sameRow = false;
  std::uint16_t left = 0;
  std::uint16_t room = 0;
  std::string text;  // Its characters, a picture being the byte kPictureByte.
};

// The byte that stands for a picture among a block's characters.
inline constexpr char kPictureByte = layout::ChapterPager::kPictureByte;

// A line of a chapter: which block, and which of the block's lines. One
// past a chapter's last block, with line 0, is the chapter's end.
struct LineRef {
  std::uint32_t block = 0;
  std::uint32_t line = 0;

  bool operator==(const LineRef&) const = default;
  auto operator<=>(const LineRef&) const = default;
};

// A block as it was read and set.
struct SetBlock {
  std::uint8_t kind = 0;
  std::uint8_t level = 0;
  // How many of its first characters its record says are a capital that
  // is dropped.
  std::uint8_t dropped = 0;
  // The marker before it, if it is the first block of an item of a list:
  // an epub::StyleMarker, as its number, and the item's number.
  std::uint8_t marker = 0;
  std::uint32_t markerNumber = 0;
  std::uint32_t characters = 0;
  std::uint32_t charactersBefore = 0;
  std::vector<ChapterLine> lines;
};

// A page.
struct Page {
  bool found = false;      // There is such a page: false for the page above a chapter's first line.
  bool filledDown = true;  // It was filled down from its first line; false, up from its last.
  bool cutShort = false;   // It holds fewer lines than it might, for want of room to remember them in.
  LineRef first;
  LineRef next;  // The line after its last.
  std::uint32_t height = 0;
  std::vector<LineRef> lines;
  std::vector<std::uint32_t> tops;  // Where each of them begins, down from the top of the page.
  // The lines as the pager gave them, which the book viewer draws a page
  // from (reader/page_drawer.h).
  std::vector<layout::ChapterLine> laid;
};

class Pager {
 public:
  // `reader` has the chapter open, and is used by nothing else while this
  // is. `setting` says what a block comes to and `measure` how wide text
  // is, in one unit; both outlast this.
  Pager(epub::SegmentReader& reader, const PageGeometry& geometry, layout::BlockSetting& setting,
        layout::TextMeasure& measure);

  // Each of these says false if the chapter could not be read or set, and
  // Error() then says why.

  // A block, read and set. What is given lasts as long as it is held,
  // whatever other blocks are asked for meanwhile: only so many are kept
  // here, and the one set least lately is let go for another.
  bool Block(std::uint32_t block, std::shared_ptr<const SetBlock>& set);
  // The line of a block that holds the character so far into it.
  bool LineHolding(std::uint32_t block, std::uint32_t into, LineRef& line);
  // The page that begins with a line.
  bool Forward(LineRef first, Page& page);
  // The page that ends with the line above one. Where filling it up comes
  // to a line that starts a page, it is that line's page filled down, as
  // a reader going back to a chapter's start is shown its first page.
  bool Back(LineRef before, Page& page);
  // The page a chapter entered at a place is shown: it begins with the
  // line that holds the place, or a little above it where that line is
  // kept with those before.
  bool Entering(std::uint32_t block, std::uint32_t into, Page& page);

  // The line after the chapter's last.
  LineRef End() const { return {.block = reader_.Blocks(), .line = 0}; }
  const std::string& Error() const { return error_; }
  // How many blocks the pager has given the setter.
  std::uint64_t BlocksSet() const { return pager_.BlocksSet(); }

 private:
  bool Fail(const std::string& what, epub::SegmentStatus status);
  // Does the work the pager was begun on, to its end.
  bool Run(layout::PagerStatus begun, const std::string& what);
  // Reads a block's head and its characters.
  bool Read(std::uint32_t block, SetBlock& set, std::string& characters);
  // Where a line begins, as the pager knows a place; and the line that
  // begins at a place.
  bool PlaceOf(LineRef line, layout::ChapterPlace& place);
  bool RefOf(layout::ChapterPlace place, LineRef& line);
  // The page the pager has made, with each of its lines found among its
  // block's.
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
  // The blocks that have been set, and which was set least lately.
  std::map<std::uint32_t, std::shared_ptr<const SetBlock>> blocks_;
  std::vector<std::uint32_t> order_;
};

}  // namespace bn::tools
