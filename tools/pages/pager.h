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

// A chapter of a bundle laid out in pages, for bn-pages.
//
// The pages are the firmware's own: layout::ChapterPager reads the chapter
// through its segment's reader, lays out each block with the paragraph
// setter, and chooses pages with the page chooser. This file adds the rest
// of what a tool needs: the text of each line, which the pager does not
// return, and a way to identify a line by its number in its block, as a tool
// that prints lines needs.
//
// The pager queries what a block's record measures on a page, and the code
// that creates a Pager answers: by the made-up rules in the made-up face
// (layout/made_up_setting.h), which the pages check also lays out by, or in
// a fonts image's faces (layout/face_setting.h).
//
// A place in a chapter is a block and how many characters into it. Pager
// identifies a line by its block and by which of the block's lines it is.

namespace bn::tools {

// The geometry that a page is laid out to.
using PageGeometry = layout::PageGeometry;

// One line of a block.
struct ChapterLine {
  std::uint32_t begin = 0;  // The characters of the block that are on it: from here
  std::uint32_t end = 0;    // up to, and not including, here.
  std::uint32_t width = 0;
  std::uint16_t indent = 0;  // How far in its text begins, where the block keeps its spaces.
  std::uint16_t height = 0;
  std::uint16_t gap = 0;     // The space that belongs above it.
  std::uint16_t spaces = 0;  // How many places between words it has.
  bool keep = false;         // It is kept with the line before.
  bool starts = false;       // It starts a page.
  bool hyphen = false;       // A hyphen is shown at its end.
  bool last = false;         // It ends its paragraph, or ends at a line end in the text.
  bool overfull = false;     // It is wider than its block's lines may be.
  bool first = false;        // It is its block's first line.
  bool picture = false;      // It holds nothing but a picture that stands on a line of its own.
  // How many lines beside its block's drop cap there are from this line
  // down, counting this line; 0 for a line that is beside no drop cap.
  std::uint8_t beside = 0;
  // For a line in a row of a table laid out side by side, `sameRow` is set
  // where the line is not the row's first, and means that the page chooser
  // treats it as one line with the line before. `left` and `room` state where
  // its cell's columns begin and how wide they are. A `room` of 0 marks a
  // line in no such row.
  bool sameRow = false;
  std::uint16_t left = 0;
  std::uint16_t room = 0;
  std::string text;  // Its characters, with the byte kPictureByte for each picture.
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

// A block as Pager read it and laid it out.
struct SetBlock {
  std::uint8_t kind = 0;
  std::uint8_t level = 0;
  // How many of its first characters form a drop cap, as its record states.
  std::uint8_t dropped = 0;
  // The marker before it, if it is the first block of an item of a list:
  // an epub::StyleMarker, as its number, and the item's number.
  std::uint8_t marker = 0;
  std::uint32_t markerNumber = 0;
  // And the markers of the items around that item whose first block it also
  // is, from the nearest outward, each as a marker and a number.
  std::vector<std::pair<std::uint8_t, std::uint32_t>> outer;
  std::uint32_t characters = 0;
  std::uint32_t charactersBefore = 0;
  std::vector<ChapterLine> lines;
};

// A page.
struct Page {
  bool found = false;      // There is such a page: false for the page above a chapter's first line.
  bool filledDown = true;  // It was filled down from its first line; false, up from its last.
  bool cutShort = false;   // It holds fewer lines than it might, because there was no room to record them.
  LineRef first;
  LineRef next;  // The line after its last.
  std::uint32_t height = 0;
  std::vector<LineRef> lines;
  std::vector<std::uint32_t> tops;  // Where each of them begins, down from the top of the page.
  // The lines as the pager returned them, from which the book viewer draws a
  // page (reader/page_drawer.h).
  std::vector<layout::ChapterLine> laid;
};

class Pager {
 public:
  // `reader` has the chapter open, and nothing else uses it while this Pager
  // exists. A page holds `mostLines` lines at the most, counting those of
  // each cell of a table, and ends early where it would hold more
  // (Page::cutShort). `setting` reports what a block measures, and `measure`
  // how wide text is, in one unit; both outlast this Pager.
  Pager(epub::SegmentReader& reader, const PageGeometry& geometry, std::size_t mostLines, layout::BlockSetting& setting,
        layout::TextMeasure& measure);

  // Each of these returns false if the chapter could not be read or laid
  // out, and Error() then reports why.

  // A block, read and laid out. The block returned lasts as long as the
  // caller holds it, whatever other blocks are requested meanwhile: Pager
  // keeps only a fixed number of blocks, and drops the one laid out least
  // recently to make room for another.
  bool Block(std::uint32_t block, std::shared_ptr<const SetBlock>& set);
  // The line of a block that holds the character `into` characters into it.
  bool LineHolding(std::uint32_t block, std::uint32_t into, LineRef& line);
  // The page that begins with a line.
  bool Forward(LineRef first, Page& page);
  // The page that ends with the line above `before`. Where filling the page
  // upward reaches a line that starts a page, the result is the page filled
  // down from that line, just as a reader who goes back to a chapter's start
  // sees the chapter's first page.
  bool Back(LineRef before, Page& page);
  // The page shown when the chapter is entered at a place: it begins with
  // the line that holds the place, or a little above it where that line is
  // kept with the lines before it.
  bool Entering(std::uint32_t block, std::uint32_t into, Page& page);

  // The line after the chapter's last.
  LineRef End() const { return {.block = reader_.Blocks(), .line = 0}; }
  const std::string& Error() const { return error_; }
  // How many blocks the pager has given the setter.
  std::uint64_t BlocksSet() const { return pager_.BlocksSet(); }

 private:
  bool Fail(const std::string& what, epub::SegmentStatus status);
  // Runs the work that the pager began, to its end.
  bool Run(layout::PagerStatus begun, const std::string& what);
  // Reads a block's head and its characters.
  bool Read(std::uint32_t block, SetBlock& set, std::string& characters);
  // PlaceOf() returns where a line begins, as the pager identifies a place,
  // and RefOf() returns the line that begins at a place.
  bool PlaceOf(LineRef line, layout::ChapterPlace& place);
  bool RefOf(layout::ChapterPlace place, LineRef& line);
  // Copies the page that the pager has made, finding each of its lines
  // among its block's lines.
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
  // The blocks that have been laid out, and the order in which they were
  // laid out.
  std::map<std::uint32_t, std::shared_ptr<const SetBlock>> blocks_;
  std::vector<std::uint32_t> order_;
};

}  // namespace bn::tools
