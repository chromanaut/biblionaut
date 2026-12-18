#include "pager.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace bn::tools {

namespace {

using epub::ItemKind;
using epub::SegmentBlock;
using epub::SegmentItem;
using epub::SegmentPlace;
using epub::SegmentStatus;
using layout::ChapterPlace;
using layout::PagerStatus;

// How many laid-out blocks Pager keeps.
constexpr std::size_t kBlocksKept = 256;

// Collects the lines of a block that the pager returns.
class Gathered final : public layout::ChapterLineSink {
 public:
  void OnChapterLine(const layout::ChapterLine& line) noexcept override { lines.push_back(line); }
  std::vector<layout::ChapterLine> lines;
};

// Whether a line on a page matches the same line of its block.
bool Same(const layout::ChapterLine& on, const ChapterLine& line) {
  return on.begin == line.begin && on.end == line.end && on.width == line.width && on.height == line.height &&
         on.gap == line.gap && on.spaces == line.spaces && on.Is(layout::kLineKept) == line.keep &&
         on.Is(layout::kLineStarts) == line.starts && on.Is(layout::kLineHyphen) == line.hyphen &&
         on.Is(layout::kLineLast) == line.last && on.Is(layout::kLineOverfull) == line.overfull &&
         on.Is(layout::kLineFirst) == line.first && on.beside == line.beside &&
         on.Is(layout::kLineSameRow) == line.sameRow && on.Is(layout::kLinePicture) == line.picture &&
         on.left == line.left && on.room == line.room;
}

}  // namespace

// ---- The pager, and what the tool adds to it ----

// The page chooser receives an entry, and a page receives a line record, for
// every line that a page could hold, since a line is at least a pixel high.
// So no page is cut short for lack of either.
Pager::Pager(epub::SegmentReader& reader, const PageGeometry& geometry, layout::BlockSetting& setting,
             layout::TextMeasure& measure)
    : reader_(reader),
      geometry_(geometry),
      nodes_(layout::LineBreaker::kUsualNodes),
      records_(layout::ParagraphSetter::kUsualRecords),
      setter_(nodes_, records_),
      entries_(std::max<std::size_t>(layout::PageFromBottom::kUsualEntries, std::size_t{geometry.height} + 1)),
      lines_(std::max<std::size_t>(layout::ChapterPager::kMinLines, std::size_t{geometry.height} + 1)),
      pager_(reader_, setter_, measure, setting, entries_, lines_) {}

bool Pager::Fail(const std::string& what, SegmentStatus status) {
  error_ = what + ": " + epub::SegmentStatusName(status);
  return false;
}

bool Pager::Run(PagerStatus begun, const std::string& what) {
  PagerStatus status = begun;
  if (status == PagerStatus::kOk) {
    while (pager_.Step()) {
    }
    status = pager_.Status();
  }
  if (status == PagerStatus::kOk) {
    return true;
  }
  error_ = what + ": " +
           (status == PagerStatus::kReadFailed  ? epub::SegmentStatusName(pager_.ReaderStatus())
            : status == PagerStatus::kSetFailed ? layout::ParagraphStatusName(pager_.SetterStatus())
                                                : layout::PagerStatusName(status));
  return false;
}

bool Pager::Read(std::uint32_t block, SetBlock& set, std::string& characters) {
  if (block >= reader_.Blocks()) {
    error_ = "the chapter has no block " + std::to_string(block);
    return false;
  }
  // Finds the block by the index, or, for a block past the last indexed
  // block, reads on from that indexed block.
  const std::uint32_t indexed = std::min(block, reader_.IndexedBlocks() - 1);
  if (const SegmentStatus status = reader_.FindBlock(indexed); status != SegmentStatus::kOk) {
    return Fail("reading the index", status);
  }
  const SegmentPlace place = reader_.Place();
  if (!place.found) {
    error_ = "the index has no block " + std::to_string(indexed);
    return false;
  }
  if (const SegmentStatus status = reader_.Seek(place); status != SegmentStatus::kOk) {
    return Fail("seeking to a block", status);
  }
  for (std::uint32_t at = indexed; at <= block; ++at) {
    SegmentBlock head;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      status = reader_.ReadBlock(head);
    }
    if (status != SegmentStatus::kOk) {
      return Fail("reading a block's head", status);
    }
    characters.clear();
    for (;;) {
      SegmentItem item;
      status = reader_.NextItem(item);
      if (status == SegmentStatus::kMore) {
        continue;
      }
      if (status != SegmentStatus::kOk) {
        return Fail("reading an item", status);
      }
      if (item.kind == ItemKind::kEnd) {
        set.characters = item.characters;
        break;
      }
      if (item.kind == ItemKind::kText) {
        characters += item.text;
      } else if (item.kind == ItemKind::kPicture) {
        characters += kPictureByte;
      }
    }
    set.kind = head.kind;
    set.level = head.level;
    set.dropped = static_cast<std::uint8_t>((std::uint32_t{head.style.breaking} & std::uint32_t{epub::kBreakDropped}) >>
                                            epub::kBreakDroppedShift);
    set.charactersBefore = head.charactersBefore;
    if ((head.style.has & epub::kBlockMarker) != 0) {
      set.marker = head.style.marker;
      set.markerNumber = head.style.markerNumber;
      for (std::size_t i = 0; i < std::min<std::size_t>(head.style.outerMarkers, epub::kMostOuterMarkers); ++i) {
        set.outer.emplace_back(head.style.outer.at(i).marker, head.style.outer.at(i).number);
      }
    }
  }
  return true;
}

bool Pager::Block(std::uint32_t block, std::shared_ptr<const SetBlock>& set) {
  auto found = blocks_.find(block);
  if (found == blocks_.end()) {
    SetBlock made;
    std::string characters;
    if (!Read(block, made, characters)) {
      return false;
    }
    Gathered gathered;
    if (!Run(pager_.BeginLines(block, gathered, geometry_.height), "setting a block")) {
      return false;
    }
    for (const layout::ChapterLine& line : gathered.lines) {
      if (line.end < line.begin || line.end > characters.size()) {
        error_ = "block " + std::to_string(block) + " has a line outside its characters";
        return false;
      }
      ChapterLine one;
      one.begin = line.begin;
      one.end = line.end;
      one.width = line.width;
      one.height = line.height;
      one.gap = line.gap;
      one.spaces = line.spaces;
      one.overfull = line.Is(layout::kLineOverfull);
      one.keep = line.Is(layout::kLineKept);
      one.starts = line.Is(layout::kLineStarts);
      one.hyphen = line.Is(layout::kLineHyphen);
      one.last = line.Is(layout::kLineLast);
      one.first = line.Is(layout::kLineFirst);
      one.beside = line.beside;
      one.sameRow = line.Is(layout::kLineSameRow);
      one.picture = line.Is(layout::kLinePicture);
      one.left = line.left;
      one.room = line.room;
      one.text = characters.substr(line.begin, line.end - line.begin);
      made.lines.push_back(std::move(one));
    }
    if (order_.size() == kBlocksKept) {
      blocks_.erase(order_.front());
      order_.erase(order_.begin());
    }
    order_.push_back(block);
    found = blocks_.emplace(block, std::make_shared<const SetBlock>(std::move(made))).first;
  }
  set = found->second;
  return true;
}

bool Pager::LineHolding(std::uint32_t block, std::uint32_t into, LineRef& line) {
  std::shared_ptr<const SetBlock> set;
  if (!Block(block, set)) {
    return false;
  }
  // The last of its lines that begins at or before the place.
  std::uint32_t holding = 0;
  for (std::uint32_t i = 0; i < set->lines.size(); ++i) {
    if (set->lines[i].begin <= into) {
      holding = i;
    }
  }
  line = {.block = block, .line = holding};
  return true;
}

bool Pager::PlaceOf(LineRef line, ChapterPlace& place) {
  // One past a block's last line is the first of the block after it.
  for (;;) {
    if (line.block >= reader_.Blocks()) {
      place = pager_.End();
      return true;
    }
    std::shared_ptr<const SetBlock> set;
    if (!Block(line.block, set)) {
      return false;
    }
    if (line.line < set->lines.size()) {
      place = {.block = line.block, .into = set->lines[line.line].begin};
      return true;
    }
    line = {.block = line.block + 1, .line = 0};
  }
}

bool Pager::RefOf(ChapterPlace place, LineRef& line) {
  if (place.block >= reader_.Blocks()) {
    line = End();
    return true;
  }
  std::shared_ptr<const SetBlock> set;
  if (!Block(place.block, set)) {
    return false;
  }
  for (std::uint32_t i = 0; i < set->lines.size(); ++i) {
    if (set->lines[i].begin == place.into) {
      line = {.block = place.block, .line = i};
      return true;
    }
  }
  error_ = "a page has a line at " + std::to_string(place.block) + "+" + std::to_string(place.into) +
           ", where no line of that block begins";
  return false;
}

bool Pager::Take(Page& page) {
  // The pager's page and lines are lost once anything requests a block's
  // lines from it, so Take() copies them first.
  const layout::ChapterPage made = pager_.Page();
  const std::vector<layout::ChapterLine> lines(pager_.Lines().begin(), pager_.Lines().end());
  page.found = made.found;
  page.filledDown = made.filledDown;
  page.cutShort = made.cutShort;
  page.height = made.height;
  page.lines.clear();
  page.tops.clear();
  page.laid.clear();
  if (!made.found) {
    return true;
  }
  page.laid = lines;
  if (!RefOf(made.first, page.first) || !RefOf(made.next, page.next)) {
    return false;
  }
  for (const layout::ChapterLine& on : lines) {
    LineRef line;
    std::shared_ptr<const SetBlock> set;
    if (!RefOf(on.Place(), line) || !Block(line.block, set)) {
      return false;
    }
    if (!Same(on, set->lines[line.line])) {
      error_ = "the line at " + std::to_string(on.block) + "+" + std::to_string(on.begin) +
               " differs on the page from the same line in its block";
      return false;
    }
    page.lines.push_back(line);
    page.tops.push_back(on.top);
  }
  return true;
}

bool Pager::Forward(LineRef first, Page& page) {
  page = Page{};
  page.first = first;
  page.next = End();
  ChapterPlace place;
  return PlaceOf(first, place) && Run(pager_.BeginDown(place, geometry_.height), "laying out a page") && Take(page);
}

bool Pager::Back(LineRef before, Page& page) {
  page = Page{};
  page.filledDown = false;
  page.next = before;
  ChapterPlace place;
  return PlaceOf(before, place) && Run(pager_.BeginUp(place, geometry_.height), "laying out a page") && Take(page);
}

bool Pager::Entering(std::uint32_t block, std::uint32_t into, Page& page) {
  page = Page{};
  if (block >= reader_.Blocks()) {
    error_ = "the chapter has no block " + std::to_string(block);
    return false;
  }
  return Run(pager_.BeginAbout({.block = block, .into = into}, geometry_.height), "laying out a page") && Take(page);
}

}  // namespace bn::tools
