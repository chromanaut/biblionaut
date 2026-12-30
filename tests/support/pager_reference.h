#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/block_setting.h"
#include "layout/chapter_lines.h"
#include "layout/chapter_pager.h"
#include "layout/line_breaker.h"
#include "layout/made_up_face.h"
#include "layout/paragraph_setter.h"

// A second working-out of a chapter's lines and pages, for comparison with what
// layout::ChapterPager returns (layout/chapter_pager.h).
//
// It works from the whole chapter, held in memory as a test wrote it down. It
// passes the setter each block's whole text and gathers the lines, and it
// chooses a page by summing the heights of every line from the page's first.
// The pager reads the chapter from a segment a piece at a time, and holds a
// few blocks' lines at once. The two share the ParagraphSetter, the made-up
// face and the BlockSetting that the test passes to both. They share none of
// the code that reads a block, finds its drop cap, gives a line its height, its
// space above and its marks, or chooses where a page begins and ends.
//
// It does not lay out a table's rows side by side: the unit tests work those
// out themselves, from the lines that this header returns for each cell.

namespace bn::test {

// A picture among a block's characters: where it is, its number among the
// book's pictures, and the width and height that it declares.
struct HandPicture {
  std::size_t at = 0;
  std::uint16_t number = 0;
  epub::StyleLength width;
  epub::StyleLength height;
};

// A block, as the test passed it to the segment writer.
struct HandBlock {
  epub::SegmentBlockKind kind = epub::SegmentBlockKind::kParagraph;
  epub::BlockStyle style;
  // Its characters, with the pager's byte for each picture
  // (ChapterPager::kPictureByte), and where each run of them ends, with the
  // style item that the run stands under. The setter receives each run in one
  // piece.
  std::string characters;
  std::vector<std::pair<std::size_t, epub::RunStyle>> runs;
  // The picture that comes before any character, if one does: its number
  // among the book's pictures, and the width and height that it declares.
  bool pictureFirst = false;
  std::uint16_t picture = 0;
  epub::StyleLength pictureWidth;
  epub::StyleLength pictureHeight;
  // Every picture among its characters, the first one included.
  std::vector<HandPicture> pictures;
  // Where a drop cap at the block's start can extend no further: the first
  // picture, or the first style item that has characters before it. And the
  // last style item that has no characters before it, which a drop cap stands
  // under.
  std::size_t capitalEnd = std::string::npos;
  epub::RunStyle capitalRun;
  // Its end records that the next block continues it (epub::kEndCarriedOn).
  bool carriedOn = false;
};

// The width and the height of each picture that the chapter's directory
// records a size for, by the picture's number.
using HandSizes = std::map<std::uint16_t, std::pair<std::uint16_t, std::uint16_t>>;

// Where a block of a table's row laid out side by side goes: where its cell's
// columns begin, and how wide they are.
struct HandCell {
  std::uint16_t left = 0;
  std::uint16_t room = 0;
};
// The cell of each block that has one, by the block's number.
using HandCells = std::map<std::uint32_t, HandCell>;

// Every line of a chapter, computed one block at a time by passing the setter
// the block's whole text, without the pager. `rules` measures each block, run
// and drop cap, as it does for the pager, and `nodes` is how many nodes the
// line breaker has. A block in `cells` is as wide as its cell, and has no drop
// cap. Where `wide` is given, it receives each block in `cells` that holds a
// picture wider than its cell: a picture that the block is, or one among its
// words on a line of its own. The value says whether the picture starts
// the block, for keeping a caption on the second pass. Where `cut` is given,
// it receives each block in `cells` whose lines are narrower than on the page
// and of which one cuts a word (layout::TextLine::cut). Returns false, with the
// lines so far, if the setter refused to begin a block.
[[nodiscard]] inline bool LinesByHand(const std::vector<HandBlock>& chapter, const HandSizes& sizes,
                                      layout::BlockSetting& rules, std::size_t nodes, const HandCells& cells,
                                      std::vector<layout::ChapterLine>& all,
                                      std::map<std::uint32_t, bool>* wide = nullptr,
                                      std::set<std::uint32_t>* cut = nullptr) {
  class Gathered final : public layout::TextLineSink {
   public:
    void OnLine(const layout::TextLine& line) noexcept override { text.push_back(line); }
    std::vector<layout::TextLine> text;
  };
  const auto asks = [](const epub::BlockStyle& style, std::uint16_t bit) { return (style.breaking & bit) != 0; };

  all.clear();
  std::vector<layout::LineBreaker::Node> breakerNodes(nodes);
  std::vector<layout::ParagraphSetter::Record> records(layout::ParagraphSetter::kUsualRecords);
  layout::ParagraphSetter setter(breakerNodes, records);
  layout::MadeUpFace face;
  bool keptWithBefore = false;
  std::uint32_t spaceAbove = 0;
  for (std::uint32_t number = 0; number < chapter.size(); ++number) {
    const HandBlock& block = chapter[number];
    epub::SegmentBlock head;
    head.kind = std::to_underlying(block.kind);
    head.style = block.style;
    layout::BlockMeasures measures;
    rules.MeasureBlock(head, measures);
    std::uint16_t lineHeight = measures.lineHeight;
    const auto cell = cells.find(number);
    const bool inCell = cell != cells.end();
    const bool narrowed = inCell && cell->second.room < measures.restWidth;
    if (inCell) {
      const int indent = measures.firstWidth < measures.restWidth ? measures.restWidth - measures.firstWidth : 0;
      measures.restWidth = cell->second.room;
      measures.firstWidth =
          static_cast<std::uint16_t>(indent < cell->second.room ? cell->second.room - indent : cell->second.room);
    }
    epub::SegmentPicture sized;
    const auto found = block.pictureFirst ? sizes.find(block.picture) : sizes.end();
    if (found != sizes.end()) {
      sized = {.number = block.picture, .width = found->second.first, .height = found->second.second, .sized = true};
    }
    const layout::DeclaredPicture firstPicture{
        .width = block.pictureWidth, .height = block.pictureHeight, .file = found != sizes.end() ? &sized : nullptr};
    const auto pictureHeight = [&](layout::DeclaredPicture picture) {
      if (inCell) {
        picture.cellRoom = cell->second.room;
      }
      const auto measured = rules.MeasurePicture(head, picture);
      if (wide != nullptr && measured.widerThanCell) {
        wide->emplace(number, picture.firstLine);
      }
      return std::max<std::uint16_t>(measured.height, 1);
    };

    // The drop cap: as many of the block's first characters as its record
    // specifies, from what comes before `capitalEnd`. Where the rules drop
    // it, the lines beside it are narrower and the setter does not receive
    // its bytes.
    const unsigned wanted =
        inCell ? 0U
               : (std::uint32_t{block.style.breaking} & std::uint32_t{epub::kBreakDropped}) >> epub::kBreakDroppedShift;
    const std::string_view before =
        std::string_view(block.characters).substr(0, std::min(block.capitalEnd, block.characters.size()));
    std::size_t capital = 0;
    for (unsigned taken = 0; taken < wanted && capital < before.size(); ++taken) {
      const auto lead = static_cast<std::uint8_t>(before[capital]);
      std::size_t more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
      ++capital;
      for (; more != 0 && capital < before.size() && (static_cast<std::uint8_t>(before[capital]) & 0xC0U) == 0x80U;
           --more) {
        ++capital;
      }
    }
    layout::DroppedMeasures dropped;
    if (capital != 0) {
      rules.MeasureDropped(head, {.letters = before.substr(0, capital), .run = block.capitalRun}, dropped);
    }
    // A picture that comes before any character is the drop cap itself, and
    // is one character.
    const bool pictureCapital = wanted != 0 && block.pictureFirst;
    if (pictureCapital) {
      rules.MeasureDropped(head, {.picture = firstPicture}, dropped);
    }
    std::size_t beside = 0;
    if (dropped.lines != 0 && dropped.width < measures.restWidth) {
      beside = std::min<std::size_t>(dropped.lines, layout::LineBreaker::kMaxFirstLines);
    }
    const std::uint32_t droppedBytes = beside == 0 ? 0U : pictureCapital ? 1U : static_cast<std::uint32_t>(capital);
    // A block that is a picture has lines as high as its picture, unless the
    // picture is dropped.
    const bool pictureBlock =
        block.pictureFirst && block.kind == epub::SegmentBlockKind::kPicture && (!pictureCapital || beside == 0);
    if (pictureBlock) {
      lineHeight = pictureHeight(firstPicture);
    }
    std::vector<std::uint16_t> first;
    first.reserve(beside + 1);
    for (std::size_t i = 0; i < beside; ++i) {
      first.push_back(static_cast<std::uint16_t>(measures.restWidth - dropped.width));
    }
    if (beside == 0 && measures.firstWidth != measures.restWidth) {
      first.push_back(measures.firstWidth);
    }
    const layout::ParagraphSettings settings{.widths = {.first = first, .rest = measures.restWidth},
                                             .hyphenPenalty = 0,
                                             .hyphenCosts = {},
                                             .keepsIndent = asks(block.style, epub::kBreakSpaceAsWritten)};
    Gathered gathered;
    if (setter.Begin(settings, face, gathered) != layout::ParagraphStatus::kOk) {
      return false;
    }
    // The pictures among the words that stand on lines of their own, by where
    // each is, with the height of its line: as many of them as the pager
    // allows, in no block with a drop cap beside its lines, and not a block's
    // first picture where the block is a picture and its lines are as high
    // as that picture.
    std::map<std::size_t, std::uint16_t> lone;
    for (const HandPicture& picture : block.pictures) {
      if (beside != 0 || lone.size() == layout::ChapterPager::kMostLonePictures) {
        break;
      }
      if (picture.at == 0 && block.pictureFirst && block.kind == epub::SegmentBlockKind::kPicture) {
        continue;
      }
      epub::SegmentPicture itsSize;
      const auto known = sizes.find(picture.number);
      if (known != sizes.end()) {
        itsSize = {
            .number = picture.number, .width = known->second.first, .height = known->second.second, .sized = true};
      }
      const layout::DeclaredPicture declared{
          .width = picture.width,
          .height = picture.height,
          .file = known != sizes.end() ? &itsSize : nullptr,
          .firstLine = std::string_view(block.characters).find_first_not_of(" \t\r") == picture.at};
      if (layout::PictureStandsAlone(layout::BookPictureSize(declared))) {
        lone[picture.at] = pictureHeight(declared);
      }
    }
    // The other pictures among the words, by where each is: all but those
    // on lines of their own, a dropped capital, and the first picture of a
    // block that is a picture whose lines are as high as it. Each is in the
    // style that the rules return for it, in its run's style, where its size
    // is known.
    std::map<std::size_t, const HandPicture*> inlines;
    for (const HandPicture& picture : block.pictures) {
      const bool capitalOrBlock = picture.at == 0 && ((pictureCapital && beside != 0) || pictureBlock);
      if (!capitalOrBlock && !lone.contains(picture.at)) {
        inlines[picture.at] = &picture;
      }
    }
    const auto inlineStyle = [&](const HandPicture& picture, std::uint16_t style) {
      epub::SegmentPicture itsSize;
      const auto known = sizes.find(picture.number);
      if (known != sizes.end()) {
        itsSize = {
            .number = picture.number, .width = known->second.first, .height = known->second.second, .sized = true};
      }
      const layout::DeclaredPicture declared{.width = picture.width,
                                             .height = picture.height,
                                             .file = known != sizes.end() ? &itsSize : nullptr,
                                             .cellRoom = inCell ? cell->second.room : std::uint16_t{0},
                                             .besideRoom = beside != 0 ? first.front() : std::uint16_t{0}};
      const layout::InlinePicture measured = rules.MeasureInline(head, declared, style);
      return measured.drawn ? measured.style : style;
    };
    // Before a block's first style item, its text is in the style of no item.
    layout::RunMeasures run;
    rules.MeasureRun(head, epub::RunStyle{}, run);
    setter.UseHyphenator(run.hyphenator);
    // The setter receives the text in runs, and a picture that stands on a
    // line of its own with the line ended before it, unless nothing is on
    // that line yet, and after it, before the next byte that is neither a
    // space nor a line feed.
    const auto give = [&setter](std::string_view text, std::uint16_t style) {
      while (!text.empty()) {
        text.remove_prefix(setter.AddText(text, style));
      }
    };
    const auto endLine = [&setter] {
      while (!setter.EndLine()) {
      }
    };
    const std::string_view characters = block.characters;
    std::size_t from = droppedBytes;
    bool endDue = false;
    for (const auto& [end, style] : block.runs) {
      rules.MeasureRun(head, style, run);
      setter.UseHyphenator(run.hyphenator);
      while (from < end) {
        const auto next = lone.lower_bound(from);
        const auto nextInline = inlines.lower_bound(from);
        std::size_t stop = next != lone.end() && next->first < end ? next->first : end;
        if (nextInline != inlines.end() && nextInline->first < stop) {
          stop = nextInline->first;
        }
        for (std::size_t at = from; endDue && at < stop; ++at) {
          if (!layout::ParagraphSetter::IsSpace(characters[at])) {
            stop = at;
          }
        }
        give(characters.substr(from, stop - from), run.style);
        from = stop;
        if (from == end) {
          break;
        }
        if (endDue) {
          endDue = false;
          if (characters[from] != '\n') {
            endLine();
          }
        }
        if (next != lone.end() && next->first == from) {
          if (!setter.AtLineStart()) {
            endLine();
          }
          give(characters.substr(from, 1), run.style);
          ++from;
          endDue = true;
        } else if (nextInline != inlines.end() && nextInline->first == from) {
          give(characters.substr(from, 1), inlineStyle(*nextInline->second, run.style));
          ++from;
        }
      }
    }
    // A block that the next block continues ends no paragraph: the setter lays
    // out its last line as it lays out any other.
    while (!setter.Finish(block.carriedOn)) {
    }
    if (cut != nullptr && narrowed &&
        std::ranges::any_of(gathered.text, [](const layout::TextLine& line) { return line.cut; })) {
      cut->insert(number);
    }
    if (gathered.text.empty()) {
      gathered.text.push_back(layout::TextLine{.last = !block.carriedOn});
    }
    // A block that continues the one before belongs to its paragraph: there is
    // no space between them, and its first line is kept with the line before,
    // as a paragraph's lines are kept with each other.
    const bool carries = asks(block.style, epub::kBreakCarriesOn);
    // A block of a table's row after the row's first, as far as its record
    // shows where the row and the table begin.
    const epub::BlockStyle& style = block.style;
    const bool laterInRow = (style.has & epub::kBlockTable) != 0 && style.tableDepth != 0 &&
                            (style.has & epub::kBlockTableStart) != 0 && style.rowStart != 65535 &&
                            style.tableStart != 65535 && style.rowStart <= style.tableStart &&
                            style.tableStart <= number && style.rowStart != 0;
    // A heading, or a title marked only by being kept with the next block.
    const bool heading = block.kind == epub::SegmentBlockKind::kHeading || asks(block.style, epub::kBreakKeepWithNext);
    // Whether the block is kept with the one before it: one of them asks for
    // it, or it follows, in a row, a picture that is wider than its cell.
    const bool stays =
        keptWithBefore || asks(block.style, epub::kBreakKeepWithPrevious) ||
        (laterInRow && style.rowStart == 1 && wide != nullptr && wide->contains(number - 1) && wide->at(number - 1));
    // Whether the paragraph's last line, if this block has it, is kept with
    // the line before it.
    const bool endKept = !block.carriedOn && (heading || !lone.empty());
    for (std::size_t i = 0; i < gathered.text.size(); ++i) {
      const layout::TextLine& line = gathered.text[i];
      const bool last = i + 1 == gathered.text.size();
      layout::ChapterLine made;
      made.block = number;
      made.begin = i == 0 && beside != 0 ? 0 : line.begin + droppedBytes;
      made.end = static_cast<std::uint16_t>(line.end + droppedBytes);
      made.width = line.width;
      made.indent = line.indent;
      made.height = std::max<std::uint16_t>(lineHeight, 1);
      made.spaces = line.spaces;
      std::uint32_t flags = (line.hyphen ? std::uint32_t{layout::kLineHyphen} : 0U) |
                            (line.last ? std::uint32_t{layout::kLineLast} : 0U) |
                            (line.overfull ? std::uint32_t{layout::kLineOverfull} : 0U);
      const auto alone = lone.find(line.begin);
      const bool lonePicture = alone != lone.end() && line.end == line.begin + 1;
      if (lonePicture) {
        made.height = alone->second;
        flags |= std::uint32_t{layout::kLinePicture};
      }
      if (i == 0) {
        made.gap = carries
                       ? std::uint16_t{0}
                       : static_cast<std::uint16_t>(std::min<std::uint32_t>(measures.spaceBefore + spaceAbove, 65535));
        flags |= std::uint32_t{layout::kLineFirst};
        // A picture that begins a block of a row after the row's first is
        // kept with the end of the cell before it.
        const bool kept = (carries ? asks(block.style, epub::kBreakKeepTogether) : stays) ||
                          ((lonePicture || pictureBlock) && laterInRow);
        flags |= kept || (last && carries && endKept) ? std::uint32_t{layout::kLineKept} : 0U;
        flags |= number == 0 || asks(block.style, epub::kBreakPageBefore) ? std::uint32_t{layout::kLineStarts} : 0U;
      } else {
        // A heading's second line and its last are kept with the line
        // before, and so are the second line of a block that stays, a
        // picture under a caption of one line, and the last line of a block
        // with a picture on a line of its own. Where the block continues the
        // block before, or the next block continues it, these first and last
        // lines are its paragraph's, not the block's.
        const bool secondKept = !carries && (heading || stays || lonePicture);
        const bool caption = all.back().Is(layout::kLinePicture) && !lone.contains(line.begin);
        flags |= caption || asks(block.style, epub::kBreakKeepTogether) || i < beside || (i == 1 && secondKept) ||
                         (last && endKept)
                     ? std::uint32_t{layout::kLineKept}
                     : 0U;
      }
      if (i < beside) {
        made.beside = static_cast<std::uint8_t>(beside - i);
        if (last) {
          // The last line of a block with fewer lines than its drop cap
          // stands beside is also as high as the lines it lacks.
          made.height =
              static_cast<std::uint16_t>(std::min<std::size_t>(std::size_t{made.height} * (beside - i), 65535));
        }
      }
      made.flags = static_cast<std::uint8_t>(flags);
      if (inCell) {
        made.left = cell->second.left;
        made.room = cell->second.room;
      }
      all.push_back(made);
    }
    keptWithBefore = asks(block.style, epub::kBreakKeepWithNext);
    spaceAbove = measures.spaceAfter;
  }
  return true;
}

// ---- Pages, by summing heights over the whole chapter ----

using HandLines = std::vector<layout::ChapterLine>;

inline bool Starts(const layout::ChapterLine& line) { return line.Is(layout::kLineStarts); }
inline bool Kept(const layout::ChapterLine& line) { return line.Is(layout::kLineKept); }
inline bool MayBegin(const layout::ChapterLine& line) { return Starts(line) || !Kept(line); }

// Returns the height of the lines from `first` up to, and not including,
// `end`, on a page that begins with `first`.
inline std::uint32_t HeightOf(const HandLines& lines, std::size_t first, std::size_t end) {
  std::uint32_t height = lines[first].height;
  if (Starts(lines[first])) {
    height += lines[first].gap;
  }
  for (std::size_t i = first + 1; i < end; ++i) {
    height += std::uint32_t{lines[i].gap} + lines[i].height;
  }
  return height;
}

// Where a page that begins with `first` ends, with records for `most` lines.
// Sets `cutShort` to whether it would have held more lines with more records.
inline std::size_t DownByHand(const HandLines& lines, std::size_t first, std::uint32_t pageHeight, std::size_t most,
                              bool& cutShort) {
  cutShort = false;
  std::size_t end = first + 1;
  std::uint32_t height = HeightOf(lines, first, end);
  bool forced = false;
  while (end < lines.size() && !Starts(lines[end])) {
    const std::uint32_t with = height + lines[end].gap + lines[end].height;
    if (with > pageHeight) {
      break;
    }
    if (end - first == most) {
      forced = true;
      break;
    }
    height = with;
    ++end;
  }
  cutShort = forced;
  // The page stopped at a line that does not fit, or that has no record. If
  // that line is kept with the one above, the page ends at the last place
  // where it may end.
  if (end < lines.size() && !Starts(lines[end]) && Kept(lines[end])) {
    for (std::size_t place = end - 1; place > first; --place) {
      if (!Kept(lines[place])) {
        return place;
      }
    }
  }
  return end;
}

// The same, with a record for every line.
inline std::size_t DownByHand(const HandLines& lines, std::size_t first, std::uint32_t pageHeight) {
  bool cutShort = false;
  return DownByHand(lines, first, pageHeight, lines.size(), cutShort);
}

// Where a page that ends before `end` begins.
inline std::size_t UpByHand(const HandLines& lines, std::size_t end, std::uint32_t pageHeight) {
  std::size_t highest = end - 1;
  while (highest > 0 && !Starts(lines[highest]) && HeightOf(lines, highest - 1, end) <= pageHeight) {
    --highest;
  }
  for (std::size_t place = highest; place < end; ++place) {
    if (MayBegin(lines[place])) {
      return place;
    }
  }
  return highest;
}

// Where the page that shows the line `asked` begins.
inline std::size_t HoldingByHand(const HandLines& lines, std::size_t asked, std::uint32_t pageHeight) {
  for (std::size_t place = asked;; --place) {
    if (place != asked && HeightOf(lines, place, asked + 1) > pageHeight) {
      return asked;
    }
    if (MayBegin(lines[place]) || place == 0) {
      return place;
    }
  }
}

// How many of the lines are above a place: those in a block before it, and
// those in its block that begin before it.
inline std::size_t LinesAbove(const HandLines& lines, layout::ChapterPlace place) {
  std::size_t above = 0;
  while (above < lines.size() &&
         (lines[above].block < place.block || (lines[above].block == place.block && lines[above].begin < place.into))) {
    ++above;
  }
  return above;
}

// The line that holds a place: the last line of its block that begins at or
// before the place, or the block's first line if none does.
inline std::size_t LineHolding(const HandLines& lines, layout::ChapterPlace place) {
  std::size_t holding = lines.size();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].block == place.block && (holding == lines.size() || lines[i].begin <= place.into)) {
      holding = i;
    }
  }
  return holding;
}

}  // namespace bn::test
