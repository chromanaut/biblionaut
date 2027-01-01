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

// Computes a chapter's lines and pages in a second, simpler way, for comparison
// with what layout::ChapterPager returns (layout/chapter_pager.h).
//
// This code works from the whole chapter in memory, as a test wrote it. It
// passes each block's whole text to the setter and gathers the lines. It
// chooses a page by adding the heights of all the lines from the page's first.
// The pager reads the chapter from a segment a piece at a time, and holds only
// a few blocks' lines.
//
// The two share the ParagraphSetter, the made-up face, and the BlockSetting
// that the test passes to both. They share none of the code that reads a block,
// finds its drop cap, computes a line's height, the space above it, and its
// flags, or chooses where a page begins and ends.
//
// This code does not lay out a table's rows side by side. The unit tests
// compute those rows from the lines that this code returns for each cell.

namespace bn::test {

// A picture among a block's characters: its position, its number among the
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
  // The block's characters, with the pager's byte for each picture
  // (ChapterPager::kPictureByte), and the end and the style item of each run of
  // them. The setter receives each run in one piece, unless a picture divides
  // it.
  std::string characters;
  std::vector<std::pair<std::size_t, epub::RunStyle>> runs;
  // Whether a picture comes before any character, and, if one does, its number
  // among the book's pictures and the width and height that it declares.
  bool pictureFirst = false;
  std::uint16_t picture = 0;
  epub::StyleLength pictureWidth;
  epub::StyleLength pictureHeight;
  // Every picture among its characters, including the first one.
  std::vector<HandPicture> pictures;
  // The end of the characters that a drop cap may use: the first picture, or
  // the first style item that has characters before it. `capitalRun` is the
  // drop cap's style: the last style item that has no characters before it.
  std::size_t capitalEnd = std::string::npos;
  epub::RunStyle capitalRun;
  // Whether its end records that the next block continues it
  // (epub::kEndCarriedOn).
  bool carriedOn = false;
};

// The width and the height of each picture whose size the chapter's directory
// records, by the picture's number.
using HandSizes = std::map<std::uint16_t, std::pair<std::uint16_t, std::uint16_t>>;

// The place of a block in a table row that is laid out side by side: where its
// cell's columns begin, and how wide they are.
struct HandCell {
  std::uint16_t left = 0;
  std::uint16_t room = 0;
};
// The cell of each block that has one, by the block's number.
using HandCells = std::map<std::uint32_t, HandCell>;

// Computes every line of a chapter without the pager, and puts the lines in
// `all`. `rules` measures each block, run, and drop cap, as for the pager, and
// the line breaker has `nodes` nodes. A block in `cells` is as wide as its
// cell, and has no drop cap.
//
// `wide`, if given, receives each block in `cells` with a picture wider than
// its cell, either as the whole block or on a line of its own. Its value says
// whether the picture starts the block. Pass the same map again without that
// row's cells, and the row's next block is kept with the picture, as a caption.
// `cut`, if given, receives each block in `cells` that is narrower than on the
// page and has a line that cuts a word (layout::TextLine::cut).
//
// Returns false, with the lines so far, if the setter refuses to begin a block.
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
    // specifies, up to `capitalEnd`. If the rules make it a drop cap, the lines
    // beside it are narrower, and the setter does not receive its bytes.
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
    // counts as one character.
    const bool pictureCapital = wanted != 0 && block.pictureFirst;
    if (pictureCapital) {
      rules.MeasureDropped(head, {.picture = firstPicture}, dropped);
    }
    std::size_t beside = 0;
    if (dropped.lines != 0 && dropped.width < measures.restWidth) {
      beside = std::min<std::size_t>(dropped.lines, layout::LineBreaker::kMaxFirstLines);
    }
    const std::uint32_t droppedBytes = beside == 0 ? 0U : pictureCapital ? 1U : static_cast<std::uint32_t>(capital);
    // A block that is a picture has lines as high as that picture, unless the
    // picture is a drop cap.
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
    // The inline pictures that have a line of their own, by position, with the
    // height of that line. There are no more than the pager allows, and none in
    // a block with a drop cap beside its lines. The picture of a block that is
    // a picture is not one of them, because the block's lines already have its
    // height.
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
    // The other inline pictures, by position. These exclude a drop cap, and the
    // picture of a block whose lines are as high as it. Each has the style that
    // the rules return for it, or its run's style if the rules do not draw it.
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
    // The text before a block's first style item has the default style.
    layout::RunMeasures run;
    rules.MeasureRun(head, epub::RunStyle{}, run);
    setter.UseHyphenator(run.hyphenator);
    // The setter receives the text in runs. The line ends before a picture that
    // has a line of its own, unless that line is still empty. It also ends
    // after the picture, before the next byte that is neither a space nor a
    // line feed.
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
    // If the next block continues this one, the paragraph does not end here,
    // and the setter lays out the block's last line like any other.
    while (!setter.Finish(block.carriedOn)) {
    }
    if (cut != nullptr && narrowed &&
        std::ranges::any_of(gathered.text, [](const layout::TextLine& line) { return line.cut; })) {
      cut->insert(number);
    }
    if (gathered.text.empty()) {
      gathered.text.push_back(layout::TextLine{.last = !block.carriedOn});
    }
    // A block that continues the previous block belongs to the same paragraph,
    // so there is no space between them.
    const bool carries = asks(block.style, epub::kBreakCarriesOn);
    // Whether the block is in a table's row after the row's first block, if its
    // record states where the row and the table begin.
    const epub::BlockStyle& style = block.style;
    const bool laterInRow = (style.has & epub::kBlockTable) != 0 && style.tableDepth != 0 &&
                            (style.has & epub::kBlockTableStart) != 0 && style.rowStart != 65535 &&
                            style.tableStart != 65535 && style.rowStart <= style.tableStart &&
                            style.tableStart <= number && style.rowStart != 0;
    // Whether the block is a heading, or a title that only kBreakKeepWithNext
    // marks.
    const bool heading = block.kind == epub::SegmentBlockKind::kHeading || asks(block.style, epub::kBreakKeepWithNext);
    // Whether the block is kept with the previous block: one of the two
    // requires it, or the block is its row's second and the first starts with a
    // picture that is wider than its cell.
    const bool stays =
        keptWithBefore || asks(block.style, epub::kBreakKeepWithPrevious) ||
        (laterInRow && style.rowStart == 1 && wide != nullptr && wide->contains(number - 1) && wide->at(number - 1));
    // Whether the paragraph's last line, if this block has it, is kept with the
    // previous line.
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
        // A picture that begins a later block of a row is kept with the end of
        // the previous cell.
        const bool kept = (carries ? asks(block.style, epub::kBreakKeepTogether) : stays) ||
                          ((lonePicture || pictureBlock) && laterInRow);
        flags |= kept || (last && carries && endKept) ? std::uint32_t{layout::kLineKept} : 0U;
        flags |= number == 0 || asks(block.style, epub::kBreakPageBefore) ? std::uint32_t{layout::kLineStarts} : 0U;
      } else {
        // These lines are kept with the previous line: text directly after a
        // picture that has a line of its own, every line of a block that is
        // kept together, and every line beside a drop cap. So are the second
        // line of a heading or of a block that stays, a picture on the second
        // line, and the last line of a heading or of a block that has a picture
        // on a line of its own. If the block continues the previous block, its
        // second line is not its paragraph's second. If the next block
        // continues it, its last line is not its paragraph's last.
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
          // If a block has fewer lines than its drop cap, its last line is also
          // as high as the missing lines.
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

// Returns the height of the lines from `first` up to, but not including, `end`,
// on a page that begins with `first`.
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

// Returns where a page that begins with `first` ends, with records for `most`
// lines. Sets `cutShort` to whether the page would hold more lines if it had
// more records.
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
  // that line is kept with the previous line, the page ends at the last place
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

// Returns the same as the function above, with a record for every line.
inline std::size_t DownByHand(const HandLines& lines, std::size_t first, std::uint32_t pageHeight) {
  bool cutShort = false;
  return DownByHand(lines, first, pageHeight, lines.size(), cutShort);
}

// Returns where a page that ends before `end` begins.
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

// Returns where the page that shows the line `asked` begins.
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

// Returns the number of lines above a place: those in earlier blocks, and those
// in its own block that begin before it.
inline std::size_t LinesAbove(const HandLines& lines, layout::ChapterPlace place) {
  std::size_t above = 0;
  while (above < lines.size() &&
         (lines[above].block < place.block || (lines[above].block == place.block && lines[above].begin < place.into))) {
    ++above;
  }
  return above;
}

// Returns the line that holds a place: the last line of its block that begins
// at or before the place, or the block's first line if none does.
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
