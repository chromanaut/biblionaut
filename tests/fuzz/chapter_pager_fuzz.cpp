// The fuzz target for a chapter in pages (layout/chapter_pager.h): either a
// chapter that the target writes from what the input describes, or the
// input's own bytes as a chapter's segment, which the pager reads and lays
// out in pages.
//
// The input:
//
//   byte 0   bit 0: 0, the target writes the chapter; 1, the rest of the
//                   input is one
//            bits 1, 2: how many records a page's lines have: 8, 16, 64,
//                   or one for every line a page could hold
//            bit 3: the chooser that fills a page up has the fewest
//                   entries it works with, not one for every line
//            bits 4, 5: how many nodes the line breaker has: 32, 64 or 256
//            bit 6: a line whose block specifies no height has a height of
//                   zero; and, for a chapter that is the input's bytes, the
//                   target first corrects the checksum of each page that the
//                   directory names
//            bit 7: for a chapter that is the input's bytes, its record's
//                   checksum, blocks and characters are the directory's
//   byte 1   the height of a page: three times this byte, plus one
//   byte 2   the width of a page's text: eight times this byte, plus 200
//   2 bytes  the seed from which the target computes the places whose
//            pages it requests; and, for a chapter that the target writes,
//            the top bit specifies that the target changes one bit of the
//            chapter last, and then requests each block's lines again
//
//   then, for a chapter that the target writes, items for the writer, each
//   a byte whose low three bits select the kind, followed by what that kind
//   needs: the start of a block (its kind and its page-break requests,
//   whether it continues the block before, whose end then records that, and
//   which of six lengths it has, each a byte); text, from the bytes that
//   follow; text that the target generates to a length; a style; a picture;
//   the end of a block; a run of small blocks; and the start or end of a
//   link. The target passes nothing that would be out of order, and no more
//   than 300 blocks or 4,000 characters.
//
//   or, for a chapter that is the input's bytes: 2 bytes, the length of its
//   directory, which is the segment's last bytes; and the segment.
//
// What must hold for a chapter that the target writes:
//
//   - every piece of the pager's work ends kOk;
//   - a block's lines are the lines that the setter produces from the
//     block's whole text, each with the height, the space above and the
//     marks that the block's record and the block before it assign;
//   - the page down from a line, the page up to a line and the page around
//     a place consist of the lines that summing heights over the whole
//     chapter selects, each at the position that the sum yields. A page
//     with more lines than there are records ends, or begins, where the
//     records run out, and reports that it did. With the fewest entries, a
//     page filled up still consists of the chapter's lines in order, and
//     ends where the target requested;
//   - with one bit of the chapter changed, the pager either returns no lines
//     for a block (the segment reader reports why) or returns the lines it
//     returned before, except for what the first of them inherits from the
//     block before. The pager reads that block's head without the rest of
//     the block, and so without its checksum;
//   - paging down from the chapter's first line, each page begins where the
//     one before ended: for the first 80 pages, or as many as the work
//     allowed for an input permits (`kMostWork`, below), which in all but
//     the longest chapters covers every line.
//
// What must hold for any bytes, laid out with a table's rows sharing the
// page according to what the chapter records that their columns need (or
// evenly, for one seed in three): every piece of work ends kOk, or reports
// that the chapter could not be read or has no such block. A page
// that the pager returns has lines that follow one another down the page.
// The lines of a table row laid out side by side count as one line, each in
// a cell and none above the row's first line.
//
// For both: no step makes more than one call to the segment reader or the
// setter, requests more than a page of data from the file, or accepts more
// lines than the line breaker has nodes, and no piece of work takes more
// steps than the chapter's bytes allow.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "fuzz_support.h"
#include "layout/chapter_pager.h"
#include "layout/line_breaker.h"
#include "layout/made_up_face.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"
#include "storage_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::BlockStyle;
using bn::epub::BundleChapter;
using bn::epub::ChapterState;
using bn::epub::LinkKind;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::SegmentBlockKind;
using bn::epub::SegmentPicture;
using bn::epub::SegmentReader;
using bn::epub::SegmentStatus;
using bn::epub::SegmentWriter;
using bn::epub::StyleLength;
using bn::layout::BlockMeasures;
using bn::layout::BlockSetting;
using bn::layout::ChapterLine;
using bn::layout::ChapterLineSink;
using bn::layout::ChapterPage;
using bn::layout::ChapterPager;
using bn::layout::ChapterPlace;
using bn::layout::DroppedMeasures;
using bn::layout::LineBreaker;
using bn::layout::MadeUpFace;
using bn::layout::PageFromBottom;
using bn::layout::PagerStatus;
using bn::layout::ParagraphSetter;
using bn::layout::ParagraphSettings;
using bn::layout::ParagraphStatus;
using bn::layout::RunMeasures;
using bn::layout::TextLine;
using bn::layout::TextLineSink;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;
using Lines = std::vector<ChapterLine>;

const char* const kPath = "/s";
// The most that the target writes into a chapter.
constexpr std::size_t kMostBlocks = 300;
constexpr std::size_t kMostCharacters = 4000;
// How much work an input may cost: each byte of text measured costs
// `kByteIs`, and each read of storage `kReadIs`, which is roughly what each
// costs here relative to the other. For a page that begins far down a long
// block, the pager lays out the block from its start, and for a page filled
// up through blocks a pixel high, it finds hundreds of them through the
// index, at two reads each. So some pages cost a hundred times what others
// do, and the target must finish an input within a few seconds at the
// lowest priority the machine offers, where the engine at times gets almost
// no processor time. The target stops requesting pages down, pages up to
// places and around them, and pages of any bytes once each kind has cost
// `kMostWorkOfAKind`. At `kMostWork`, the target abandons the input where it
// stands, partway through a page if necessary.
constexpr std::uint64_t kByteIs = 3;
constexpr std::uint64_t kReadIs = 50;
constexpr std::uint64_t kMostWorkOfAKind = 8000;
constexpr std::uint64_t kMostWork = 60000;

std::uint32_t Get16(const Bytes& from, std::size_t at) { return from[at] | (std::uint32_t{from[at + 1]} << 8U); }
std::uint32_t Get32(const Bytes& from, std::size_t at) { return Get16(from, at) | (Get16(from, at + 2) << 16U); }
void Put32(Bytes& to, std::size_t at, std::uint32_t value) {
  for (std::size_t i = 0; i < 4; ++i) {
    to[at + i] = static_cast<std::uint8_t>(value >> (8U * i));
  }
}

// ---- A block's measures, by the target's own rules ----

// The rules read a block's lengths as whole pixels and a run's style as its
// two lowest bits, and make a picture as high as the chapter records its
// file, or as high as it is declared, or 100. A drop cap stands beside zero
// to ten lines, chosen by its first byte and its style's bits, and is five
// times its last byte wide. So some drop caps stand beside no line, some
// beside more lines than are allowed, and some are as wide as their block's
// lines. A drop cap that is a picture stands beside zero to ten lines, chosen
// by the height that the chapter records for its file, and is five times the
// low byte of that file's width wide; one with no recorded size is not dropped.
class Rules final : public BlockSetting {
 public:
  static std::uint16_t Pixels(const StyleLength& length) {
    return static_cast<std::uint16_t>(std::clamp<int>(length.px, 0, 30000));
  }

  void MeasureBlock(const SegmentBlock& block, BlockMeasures& measures) noexcept override {
    const int rest =
        std::clamp<int>(width - Pixels(block.style.marginLeft) - Pixels(block.style.marginRight), 40, width);
    measures.restWidth = static_cast<std::uint16_t>(rest);
    measures.firstWidth = static_cast<std::uint16_t>(std::clamp<int>(rest - Pixels(block.style.indent), 40, width));
    measures.lineHeight = Pixels(block.style.lineHeight) != 0 ? Pixels(block.style.lineHeight) : usualLineHeight;
    measures.spaceBefore = Pixels(block.style.spaceBefore);
    measures.spaceAfter = Pixels(block.style.spaceAfter);
    measures.hyphenPenalty = 0;
    measures.pageWidth = pageWidth;
    measures.columnGap = columnGap;
    measures.narrowestColumn = narrowestColumn;
    measures.characterWidth = characterWidth;
  }

  void MeasureRun(const SegmentBlock& /*block*/, const RunStyle& run, RunMeasures& measures) noexcept override {
    measures.style = static_cast<std::uint16_t>(run.bits & 3U);
    measures.hyphenator = nullptr;
  }

  void MeasureDropped(const SegmentBlock& /*block*/, const RunStyle& run, std::string_view capital,
                      DroppedMeasures& measures) noexcept override {
    BN_FUZZ_CHECK(!capital.empty() && capital.size() <= ChapterPager::kMostCapitalBytes,
                  "a capital of no bytes, or of more than three characters have");
    measures.lines = static_cast<std::uint8_t>((static_cast<std::uint8_t>(capital.front()) + run.bits) % 11U);
    measures.width = static_cast<std::uint16_t>(static_cast<std::uint8_t>(capital.back()) * 5U);
  }

  void MeasureDroppedPicture(const SegmentBlock& /*block*/, const StyleLength& /*width*/, const StyleLength& /*height*/,
                             const SegmentPicture* picture, DroppedMeasures& measures) noexcept override {
    if (picture != nullptr && picture->sized) {
      measures.lines = static_cast<std::uint8_t>(picture->height % 11U);
      measures.width = static_cast<std::uint16_t>((picture->width % 256U) * 5U);
    }
  }

  std::uint16_t PictureHeight(const SegmentBlock& /*block*/, const StyleLength& /*width*/, const StyleLength& height,
                              const SegmentPicture* picture) noexcept override {
    if (picture != nullptr && picture->sized) {
      return picture->height;
    }
    return Pixels(height) != 0 ? Pixels(height) : std::uint16_t{100};
  }

  int width = 1200;
  std::uint16_t usualLineHeight = 20;
  // What a table's rows share, which for a chapter that the target writes
  // is nothing: the pager lays out those rows in order.
  std::uint16_t pageWidth = 0;
  std::uint16_t columnGap = 0;
  std::uint16_t narrowestColumn = 0;
  std::uint16_t characterWidth = 0;
};

// ---- A chapter as the target passed it to the writer ----

struct Block {
  SegmentBlockKind kind = SegmentBlockKind::kParagraph;
  BlockStyle style;
  // Its characters, with the pager's byte for each picture, and where each
  // run of them ends, with the bits of its style.
  std::string characters;
  std::vector<std::pair<std::size_t, std::uint16_t>> runs;
  // The picture that comes before any text, if one does.
  bool pictureFirst = false;
  std::uint16_t picture = 0;
  StyleLength pictureHeight;
  // Where a drop cap at the block's start can extend no further: the first
  // picture, or the first style item that has characters before it. And the
  // bits of the last style item that has no characters before it.
  std::size_t capitalEnd = std::string::npos;
  std::uint16_t capitalBits = 0;
  // Its end records that the next block continues it.
  bool carriedOn = false;
};

using Sizes = std::map<std::uint16_t, std::pair<std::uint16_t, std::uint16_t>>;

class Gathered final : public TextLineSink, public ChapterLineSink {
 public:
  void OnLine(const TextLine& line) noexcept override { text.push_back(line); }
  void OnChapterLine(const ChapterLine& line) noexcept override { lines.push_back(line); }
  std::vector<TextLine> text;
  Lines lines;
};

bool Asks(const BlockStyle& style, std::uint16_t bit) { return (style.breaking & bit) != 0; }

// Every line of the chapter, computed one block at a time by passing the
// setter the block's whole text, without the pager.
Lines LinesByHand(const std::vector<Block>& chapter, const Sizes& sizes, Rules& rules, std::size_t nodeCount) {
  Lines all;
  std::vector<LineBreaker::Node> nodes(nodeCount);
  std::vector<ParagraphSetter::Record> records(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter(nodes, records);
  MadeUpFace face;
  bool keptWithBefore = false;
  std::uint32_t spaceAbove = 0;
  for (std::uint32_t number = 0; number < chapter.size(); ++number) {
    const Block& block = chapter[number];
    SegmentBlock head;
    head.kind = std::to_underlying(block.kind);
    head.style = block.style;
    BlockMeasures measures;
    rules.MeasureBlock(head, measures);
    std::uint16_t lineHeight = measures.lineHeight;
    SegmentPicture sized;
    const auto found = block.pictureFirst ? sizes.find(block.picture) : sizes.end();
    if (found != sizes.end()) {
      sized = {.number = block.picture, .width = found->second.first, .height = found->second.second, .sized = true};
    }
    // The drop cap: as many of the block's first characters as its record
    // specifies, from what comes before `capitalEnd`. Where the rules drop
    // it, the lines beside it are narrower and the setter does not receive
    // its bytes.
    const unsigned wanted =
        (std::uint32_t{block.style.breaking} & std::uint32_t{bn::epub::kBreakDropped}) >> bn::epub::kBreakDroppedShift;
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
    DroppedMeasures dropped;
    if (capital != 0) {
      RunStyle under;
      under.bits = block.capitalBits;
      rules.MeasureDropped(head, under, before.substr(0, capital), dropped);
    }
    // A picture that comes before any character is the drop cap itself, and
    // is one character.
    const bool pictureCapital = wanted != 0 && block.pictureFirst;
    if (pictureCapital) {
      rules.MeasureDroppedPicture(head, StyleLength{}, block.pictureHeight, found != sizes.end() ? &sized : nullptr,
                                  dropped);
    }
    std::size_t beside = 0;
    if (dropped.lines != 0 && dropped.width < measures.restWidth) {
      beside = std::min<std::size_t>(dropped.lines, LineBreaker::kMaxFirstLines);
    }
    const std::uint32_t droppedBytes = beside == 0 ? 0U : pictureCapital ? 1U : static_cast<std::uint32_t>(capital);
    // A block that is a picture has lines as high as its picture, unless the
    // picture is dropped.
    if (block.pictureFirst && block.kind == SegmentBlockKind::kPicture && (!pictureCapital || beside == 0)) {
      lineHeight =
          rules.PictureHeight(head, StyleLength{}, block.pictureHeight, found != sizes.end() ? &sized : nullptr);
    }
    std::vector<std::uint16_t> first;
    first.reserve(beside + 1);
    for (std::size_t i = 0; i < beside; ++i) {
      first.push_back(static_cast<std::uint16_t>(measures.restWidth - dropped.width));
    }
    if (beside == 0 && measures.firstWidth != measures.restWidth) {
      first.push_back(measures.firstWidth);
    }
    const ParagraphSettings settings{
        .widths = {.first = first, .rest = measures.restWidth}, .hyphenPenalty = 0, .hyphenCosts = {}};
    Gathered gathered;
    BN_FUZZ_CHECK(setter.Begin(settings, face, gathered) == ParagraphStatus::kOk, "the setter would not begin a block");
    setter.UseHyphenator(nullptr);
    std::size_t from = droppedBytes;
    for (const auto& [end, bits] : block.runs) {
      if (end <= from) {
        continue;
      }
      std::string_view text = std::string_view(block.characters).substr(from, end - from);
      while (!text.empty()) {
        text.remove_prefix(setter.AddText(text, static_cast<std::uint16_t>(bits & 3U)));
      }
      from = end;
    }
    // A block that the next block continues ends no paragraph.
    while (!setter.Finish(block.carriedOn)) {
    }
    if (gathered.text.empty()) {
      gathered.text.push_back(TextLine{.last = !block.carriedOn});
    }
    const bool carries = Asks(block.style, bn::epub::kBreakCarriesOn);
    for (std::size_t i = 0; i < gathered.text.size(); ++i) {
      const TextLine& line = gathered.text[i];
      const bool last = i + 1 == gathered.text.size();
      ChapterLine made;
      made.block = number;
      made.begin = i == 0 && beside != 0 ? 0 : line.begin + droppedBytes;
      made.end = line.end + droppedBytes;
      made.width = line.width;
      made.height = std::max<std::uint16_t>(lineHeight, 1);
      made.spaces = line.spaces;
      std::uint32_t flags = (line.hyphen ? std::uint32_t{bn::layout::kLineHyphen} : 0U) |
                            (line.last ? std::uint32_t{bn::layout::kLineLast} : 0U) |
                            (line.overfull ? std::uint32_t{bn::layout::kLineOverfull} : 0U);
      if (i == 0) {
        // A block that continues another has no space above it, and its
        // first line is kept with the line before, as a paragraph's lines
        // are kept with each other.
        made.gap = carries
                       ? std::uint16_t{0}
                       : static_cast<std::uint16_t>(std::min<std::uint32_t>(measures.spaceBefore + spaceAbove, 65535));
        flags |= std::uint32_t{bn::layout::kLineFirst};
        const bool kept = carries ? Asks(block.style, bn::epub::kBreakKeepTogether) : keptWithBefore;
        flags |= kept || (last && carries && !block.carriedOn) ? std::uint32_t{bn::layout::kLineKept} : 0U;
        flags |=
            number == 0 || Asks(block.style, bn::epub::kBreakPageBefore) ? std::uint32_t{bn::layout::kLineStarts} : 0U;
      } else {
        // The block's second line and its last are kept with the line
        // before, so that no page ends after its first line or begins with
        // its last. Where the block continues the block before, or the next
        // block continues it, these first and last lines are its
        // paragraph's, not the block's.
        flags |= Asks(block.style, bn::epub::kBreakKeepTogether) || i < beside || (i == 1 && !carries) ||
                         (last && !block.carriedOn)
                     ? std::uint32_t{bn::layout::kLineKept}
                     : 0U;
      }
      if (i < beside) {
        made.beside = static_cast<std::uint8_t>(beside - i);
        if (i + 1 == gathered.text.size()) {
          // The last line of a block with fewer lines than its drop cap
          // stands beside is also as high as the lines it lacks.
          made.height =
              static_cast<std::uint16_t>(std::min<std::size_t>(std::size_t{made.height} * (beside - i), 65535));
        }
      }
      made.flags = static_cast<std::uint8_t>(flags);
      all.push_back(made);
    }
    keptWithBefore = Asks(block.style, bn::epub::kBreakKeepWithNext);
    spaceAbove = measures.spaceAfter;
  }
  return all;
}

// ---- Pages, by summing heights over the whole chapter ----

bool Starts(const ChapterLine& line) { return line.Is(bn::layout::kLineStarts); }
bool Kept(const ChapterLine& line) { return line.Is(bn::layout::kLineKept); }
bool MayBegin(const ChapterLine& line) { return Starts(line) || !Kept(line); }

std::uint32_t HeightOf(const Lines& lines, std::size_t first, std::size_t end) {
  std::uint32_t height = lines[first].height;
  if (Starts(lines[first])) {
    height += lines[first].gap;
  }
  for (std::size_t i = first + 1; i < end; ++i) {
    height += std::uint32_t{lines[i].gap} + lines[i].height;
  }
  return height;
}

// Where a page that begins with `first` ends, with records for `most`
// lines. Sets `cutShort` to whether it would have held more lines with more
// records.
std::size_t DownByHand(const Lines& lines, std::size_t first, std::uint32_t pageHeight, std::size_t most,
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

std::size_t UpByHand(const Lines& lines, std::size_t end, std::uint32_t pageHeight) {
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

std::size_t HoldingByHand(const Lines& lines, std::size_t asked, std::uint32_t pageHeight) {
  for (std::size_t place = asked;; --place) {
    if (place != asked && HeightOf(lines, place, asked + 1) > pageHeight) {
      return asked;
    }
    if (MayBegin(lines[place]) || place == 0) {
      return place;
    }
  }
}

std::size_t LinesAbove(const Lines& lines, ChapterPlace place) {
  std::size_t above = 0;
  while (above < lines.size() &&
         (lines[above].block < place.block || (lines[above].block == place.block && lines[above].begin < place.into))) {
    ++above;
  }
  return above;
}

std::size_t LineHolding(const Lines& lines, ChapterPlace place) {
  std::size_t holding = lines.size();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].block == place.block && (holding == lines.size() || lines[i].begin <= place.into)) {
      holding = i;
    }
  }
  return holding;
}

bool SameLine(const ChapterLine& got, const ChapterLine& want) {
  return got.block == want.block && got.begin == want.begin && got.end == want.end && got.width == want.width &&
         got.height == want.height && got.gap == want.gap && got.spaces == want.spaces && got.flags == want.flags &&
         got.beside == want.beside;
}

// ---- A card with the chapter on it, and a pager over it ----

struct Choices {
  std::size_t lineRecords = 64;
  bool fewEntries = false;
  std::size_t nodes = 256;
  std::uint16_t pageHeight = 400;
};

struct Got {
  PagerStatus status = PagerStatus::kOk;
  ChapterPage page;
  Lines lines;
};

struct Desk {
  Desk(const Choices& choices, const Rules& given)
      : rules(given),
        nodes(choices.nodes),
        records(choices.lineRecords),
        entries(choices.fewEntries
                    ? PageFromBottom::kMinEntries
                    : std::max<std::size_t>(PageFromBottom::kUsualEntries, std::size_t{choices.pageHeight} + 1)),
        pageHeight(choices.pageHeight) {
    BN_FUZZ_CHECK(storage.Start() == StorageStatus::kOk, "the storage did not start");
  }

  void Open(OpenMode mode) {
    BN_FUZZ_CHECK(file.Open(storage, kPath, mode) == StorageStatus::kOk, "the chapter's file does not open");
  }

  // Runs the piece of work that was begun to its end, checking each step
  // against what a step may do; or runs it until the input has cost as much
  // work as it may, and records that it gave up.
  PagerStatus Run(PagerStatus begun) {
    if (begun != PagerStatus::kOk) {
      BN_FUZZ_CHECK(!pager.Step() && pager.Status() == begun, "work that did not begin went on");
      return begun;
    }
    std::size_t steps = 0;
    for (bool more = true; more; ++steps) {
      const std::size_t mark = storage.reads.size();
      more = pager.Step();
      std::size_t bytes = 0;
      for (std::size_t i = mark; i < storage.reads.size(); ++i) {
        bytes += storage.reads[i].size;
      }
      const ChapterPager::StepWork& work = pager.LastStep();
      BN_FUZZ_CHECK(storage.reads.size() - mark <= 2 && bytes <= 8192,
                    "one step asked the file for more than a page's worth");
      BN_FUZZ_CHECK(work.readerCalls + work.setterCalls <= 1, "a step called the reader and the setter, or one twice");
      BN_FUZZ_CHECK(work.readerCalls != 0 || storage.reads.size() == mark, "a read with no call of the reader");
      BN_FUZZ_CHECK(work.lines <= nodes.size(), "a step took in more lines than the breaker has nodes");
      BN_FUZZ_CHECK(steps <= mostSteps, "a piece of the pager's work took more steps than the chapter allows");
      if (more && Work() >= kMostWork) {
        gaveUp = true;
        return PagerStatus::kOk;
      }
    }
    BN_FUZZ_CHECK(!pager.Step(), "a piece of work that was over went on");
    return pager.Status();
  }

  Got Result(PagerStatus begun) {
    Got got;
    got.status = Run(begun);
    got.page = pager.Page();
    got.lines.assign(pager.Lines().begin(), pager.Lines().end());
    return got;
  }
  // How much work has been done.
  std::uint64_t Work() const { return (kByteIs * face.BytesMeasured()) + (kReadIs * storage.reads.size()); }
  // The pages that the target requests from here on may cost `work`, and
  // the target requests no more once they have.
  void Allow(std::uint64_t work) { allowed = Work() + work; }
  bool Spent() const { return Work() >= allowed; }

  Got Down(ChapterPlace first) { return Result(pager.BeginDown(first, pageHeight)); }
  Got Up(ChapterPlace before) { return Result(pager.BeginUp(before, pageHeight)); }
  Got About(ChapterPlace place) { return Result(pager.BeginAbout(place, pageHeight)); }
  PagerStatus LinesOf(std::uint32_t block, Lines& lines) {
    Gathered gathered;
    const PagerStatus status = Run(pager.BeginLines(block, gathered, pageHeight));
    lines = std::move(gathered.lines);
    return status;
  }

  Rules rules;
  FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> buffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file{buffer};
  SegmentReader reader{page};
  MadeUpFace face;
  std::vector<LineBreaker::Node> nodes;
  std::vector<ParagraphSetter::Record> setterRecords =
      std::vector<ParagraphSetter::Record>(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter{nodes, setterRecords};
  std::vector<ChapterLine> records;
  std::vector<PageFromBottom::Entry> entries;
  ChapterPager pager{reader, setter, face, rules, entries, records};
  std::uint16_t pageHeight;
  std::size_t mostSteps = 0;
  std::uint64_t allowed = 0;
  // The target abandoned a piece of work where it stood, because the input
  // had cost as much work as an input may: nothing that the work returned
  // may be checked.
  bool gaveUp = false;
};

// Checks what holds for any page that the pager returns, whatever the
// chapter.
void CheckAnyPage(const Desk& desk, const Got& got) {
  if (got.status != PagerStatus::kOk) {
    return;
  }
  BN_FUZZ_CHECK(got.page.lines == got.lines.size() && got.lines.size() <= desk.records.size(),
                "a page of more lines than there are records");
  BN_FUZZ_CHECK(got.page.found == !got.lines.empty(), "a page that is there with no lines, or not there with some");
  if (!got.page.found) {
    return;
  }
  BN_FUZZ_CHECK(got.page.first == got.lines[0].Place(), "a page that does not begin with its first line");
  BN_FUZZ_CHECK(!got.lines[0].Is(bn::layout::kLineSameRow), "a page that begins part of the way through a row");
  // A line follows the one before down the page. The lines of a table row
  // laid out side by side count as one line, from where the row's first
  // line begins to where the lowest of them ends, and each of them begins
  // within it.
  std::uint32_t bottom = 0;
  std::uint32_t top = 0;
  std::uint32_t lines = 0;
  for (const ChapterLine& line : got.lines) {
    BN_FUZZ_CHECK(line.begin <= line.end && line.height >= 1, "a line that ends before it begins, or of no height");
    if (line.Is(bn::layout::kLineSameRow)) {
      BN_FUZZ_CHECK(line.room != 0 && line.top >= top, "a line of a row that is in no cell, or above the row");
    } else {
      BN_FUZZ_CHECK(line.top >= bottom, "a line that begins above the bottom of the one before");
      top = line.top;
      ++lines;
    }
    bottom = std::max(bottom, line.top + line.height);
  }
  BN_FUZZ_CHECK(got.page.height == bottom, "a page whose height is not where its last line ends");
  BN_FUZZ_CHECK(bottom <= desk.pageHeight || lines == 1, "lines that stand higher than the page");
}

// ---- A chapter the target writes ----

StyleLength InPixels(std::uint8_t pixels) {
  StyleLength length;
  length.px = pixels;
  return length;
}

std::string MadeText(std::size_t bytes, std::uint32_t seed) {
  static const std::array<std::string_view, 10> kWords = {
      "the ", "quick ", "brown ", "caf\xC3\xA9 ", "well-known ", "a ", "immeasurably ", "it\nwas ", "WIDE  ", "i "};
  std::string text;
  std::uint32_t state = seed;
  while (text.size() < bytes) {
    state = (state * 1664525U) + 1013904223U;
    text += kWords.at((state >> 16U) % kWords.size());
  }
  return text;
}

// Passes the writer what the input describes, and keeps a copy of what it
// passed.
class Giver {
 public:
  Giver(SegmentWriter& writer, std::vector<Block>& chapter) : writer_(writer), chapter_(chapter) {}

  void Give(bn::fuzz::Input& input) {
    while (!input.Empty() && chapter_.size() < kMostBlocks && characters_ < kMostCharacters) {
      const std::uint32_t what = input.Byte();
      switch (what & 7U) {
        case 0:
          Begin(input);
          break;
        case 1: {
          const std::span<const std::uint8_t> bytes = input.Take(input.Byte());
          Text(std::string(bytes.begin(), bytes.end()));
          break;
        }
        case 2: {
          const std::uint8_t length = input.Byte();
          Text(MadeText(std::size_t{length} * 16, length));
          break;
        }
        case 3:
          Style(input.Byte());
          break;
        case 4: {
          const std::uint32_t number = input.Byte();
          const std::uint8_t height = input.Byte();
          Picture(number == 255 ? bn::epub::kSegmentNoPicture : static_cast<std::uint16_t>(number & 7U), height);
          break;
        }
        case 5:
          End();
          break;
        case 6: {
          const std::uint8_t count = input.Byte();
          End();
          for (std::uint32_t i = 0; i < count && chapter_.size() < kMostBlocks; ++i) {
            BeginWith(SegmentBlockKind::kParagraph, BlockStyle{});
            Text("w" + std::to_string(i));
            End();
          }
          break;
        }
        default:
          Link();
          break;
      }
    }
    End();
  }

 private:
  void Ok(SegmentStatus status) { BN_FUZZ_CHECK(status == SegmentStatus::kOk, "the writer refused what was in turn"); }

  void Begin(bn::fuzz::Input& input) {
    const std::uint32_t kind = input.Byte();
    const std::uint32_t has = input.Byte();
    BlockStyle style;
    const auto set = [&style, &input, has](std::uint32_t bit, std::uint16_t field, StyleLength& length) {
      if ((has & bit) != 0) {
        style.has = static_cast<std::uint16_t>(style.has | field);
        length = InPixels(input.Byte());
      }
    };
    set(1, bn::epub::kBlockLineHeight, style.lineHeight);
    set(2, bn::epub::kBlockSpaceBefore, style.spaceBefore);
    set(4, bn::epub::kBlockSpaceAfter, style.spaceAfter);
    set(8, bn::epub::kBlockIndent, style.indent);
    set(16, bn::epub::kBlockMarginLeft, style.marginLeft);
    set(32, bn::epub::kBlockMarginRight, style.marginRight);
    // Its page-break requests, and how many of its first characters form a
    // drop cap.
    // And whether it continues the block before.
    const bool carries = (kind & 0x40U) != 0;
    const auto breaking =
        static_cast<std::uint16_t>(((kind >> 3U) & 7U) | (((has >> 6U) & 3U) << bn::epub::kBreakDroppedShift) |
                                   (carries ? std::uint32_t{bn::epub::kBreakCarriesOn} : 0U));
    if (breaking != 0) {
      style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
      style.breaking = breaking;
    }
    End(carries);
    BeginWith(static_cast<SegmentBlockKind>(1 + ((kind & 7U) % 6)), style);
  }

  void BeginWith(SegmentBlockKind kind, const BlockStyle& style) {
    source_ += 10;
    Ok(writer_.BeginBlock(kind, kind == SegmentBlockKind::kHeading ? 2 : 0, style, source_));
    Block block;
    block.kind = kind;
    block.style = style;
    chapter_.push_back(std::move(block));
    inBlock_ = true;
    inLink_ = false;
    bits_ = 0;
  }

  void Add(std::string_view characters) {
    Block& block = chapter_.back();
    block.characters += characters;
    characters_ += characters.size();
    if (!block.runs.empty() && block.runs.back().second == bits_) {
      block.runs.back().first = block.characters.size();
    } else {
      block.runs.emplace_back(block.characters.size(), bits_);
    }
  }

  void Text(const std::string& text) {
    if (!inBlock_ || text.empty()) {
      return;
    }
    for (std::size_t at = 0; at < text.size(); at += 900) {
      Ok(writer_.Text(std::string_view(text).substr(at, 900)));
    }
    Add(text);
  }

  void Style(std::uint32_t bits) {
    if (!inBlock_) {
      return;
    }
    RunStyle run;
    run.bits = static_cast<std::uint16_t>(bits & 7U);
    Ok(writer_.Style(run));
    Block& block = chapter_.back();
    if (block.characters.empty()) {
      block.capitalBits = run.bits;
    } else if (block.capitalEnd == std::string::npos) {
      block.capitalEnd = block.characters.size();
    }
    bits_ = static_cast<std::uint16_t>(bits & 3U);
  }

  void Picture(std::uint16_t number, std::uint8_t height) {
    if (!inBlock_) {
      return;
    }
    Ok(writer_.Picture(number, 0, StyleLength{}, InPixels(height), "alt"));
    Block& block = chapter_.back();
    if (block.characters.empty()) {
      block.pictureFirst = true;
      block.picture = number;
      block.pictureHeight = InPixels(height);
    }
    if (block.capitalEnd == std::string::npos) {
      block.capitalEnd = block.characters.size();
    }
    Add(std::string_view(&ChapterPager::kPictureByte, 1));
  }

  void Link() {
    if (!inBlock_) {
      return;
    }
    Ok(inLink_ ? writer_.LinkEnd() : writer_.LinkStart(LinkKind::kInside, 0, "to"));
    inLink_ = !inLink_;
  }

  void End(bool carriedOn = false) {
    if (!inBlock_) {
      return;
    }
    if (inLink_) {
      Ok(writer_.LinkEnd());
    }
    Ok(writer_.EndBlock(carriedOn));
    chapter_.back().carriedOn = carriedOn;
    inBlock_ = false;
  }

  SegmentWriter& writer_;
  std::vector<Block>& chapter_;
  bool inBlock_ = false;
  bool inLink_ = false;
  std::uint16_t bits_ = 0;
  std::uint32_t source_ = 0;
  std::size_t characters_ = 0;
};

// Checks that the page consists of the chapter's lines from `first` up to
// `end`, each at the position that summing the heights yields.
void CheckPage(const Got& got, const Lines& all, std::size_t first, std::size_t end, bool filledDown, bool cutShort,
               ChapterPlace next) {
  BN_FUZZ_CHECK(got.status == PagerStatus::kOk && got.page.found, "a page that should be there is not");
  BN_FUZZ_CHECK(got.page.filledDown == filledDown, "a page filled the other way");
  BN_FUZZ_CHECK(got.page.cutShort == cutShort, "a page that says it was cut short and was not, or does not and was");
  BN_FUZZ_CHECK(got.lines.size() == end - first, "a page of other lines than adding up chooses");
  BN_FUZZ_CHECK(got.page.first == all[first].Place() && got.page.next == next,
                "a page that begins or ends at another line than adding up chooses");
  std::uint32_t y = 0;
  for (std::size_t i = first; i < end; ++i) {
    const ChapterLine& line = got.lines[i - first];
    BN_FUZZ_CHECK(SameLine(line, all[i]), "a line of a page that is not the chapter's line");
    const std::uint32_t top = i == first ? (Starts(all[i]) ? all[i].gap : 0U) : y + all[i].gap;
    BN_FUZZ_CHECK(line.top == top, "a line that is not where adding the heights up puts it");
    y = top + all[i].height;
  }
  BN_FUZZ_CHECK(got.page.height == y, "a page's height is not what its lines add up to");
}

void Written(bn::fuzz::Input& input, const Choices& choices, const Rules& rules, std::uint32_t seed) {
  Desk desk(choices, rules);
  desk.Open(OpenMode::kCreate);
  std::vector<std::uint8_t> memory(bn::epub::kSegmentWriterBytes);
  SegmentWriter writer(memory);
  std::vector<Block> chapter;
  BN_FUZZ_CHECK(writer.Begin(desk.file, 0) == SegmentStatus::kOk, "the writer would not begin");
  Giver(writer, chapter).Give(input);
  BN_FUZZ_CHECK(writer.BeginEndBlocks() == SegmentStatus::kOk, "the blocks would not end");
  while (writer.Step()) {
  }
  // Every other picture's size is known.
  Sizes sizes;
  for (std::size_t i = 0; i < writer.Pictures(); ++i) {
    const std::uint16_t number = writer.PictureNumber(i);
    if (number % 2 == 1) {
      const std::pair<std::uint16_t, std::uint16_t> size = {static_cast<std::uint16_t>(100 + (number * 50)),
                                                            static_cast<std::uint16_t>(40 + (number * 30))};
      BN_FUZZ_CHECK(writer.SetPictureSize(i, size.first, size.second) == SegmentStatus::kOk, "a size was refused");
      sizes[number] = size;
    }
  }
  BN_FUZZ_CHECK(writer.BeginFinish(ChapterState::kWhole, 0, 0) == SegmentStatus::kOk, "the chapter would not end");
  while (writer.Step()) {
  }
  BN_FUZZ_CHECK(writer.Status() == SegmentStatus::kOk, "the writer did not end kOk");
  const BundleChapter record = writer.Chapter();
  desk.file.Close();
  desk.Open(OpenMode::kRead);
  BN_FUZZ_CHECK(desk.reader.Open(desk.file, record) == SegmentStatus::kOk, "the chapter does not open");
  desk.mostSteps = (std::size_t{record.segmentBytes} * 100) + 100000;
  const auto blocks = static_cast<std::uint32_t>(chapter.size());
  BN_FUZZ_CHECK(desk.reader.Blocks() == blocks, "the chapter has other blocks than were given");
  if (blocks == 0) {
    const Got none = desk.Down({.block = 0, .into = 0});
    BN_FUZZ_CHECK(none.status == PagerStatus::kOk && !none.page.found, "a page of a chapter with no blocks");
    BN_FUZZ_CHECK(!desk.Up({.block = 0, .into = 0}).page.found, "a page above a chapter with no blocks");
    BN_FUZZ_CHECK(desk.pager.BeginAbout({.block = 0, .into = 0}, desk.pageHeight) == PagerStatus::kNoSuchBlock,
                  "a place in a chapter with no blocks");
    return;
  }

  const Lines all = LinesByHand(chapter, sizes, desk.rules, choices.nodes);
  const std::size_t most = desk.records.size();
  const std::uint32_t pageHeight = desk.pageHeight;
  const ChapterPlace chapterEnd = desk.pager.End();
  const auto placeOf = [&all, chapterEnd](std::size_t index) {
    return index < all.size() ? all[index].Place() : chapterEnd;
  };

  // Each block's lines.
  std::size_t at = 0;
  for (std::uint32_t block = 0; block < blocks; ++block) {
    Lines lines;
    const PagerStatus status = desk.LinesOf(block, lines);
    if (desk.gaveUp) {
      return;
    }
    BN_FUZZ_CHECK(status == PagerStatus::kOk && !lines.empty(), "a block's lines were not given");
    for (const ChapterLine& line : lines) {
      BN_FUZZ_CHECK(at < all.size() && SameLine(line, all[at]) && line.top == 0,
                    "a block's line is not the line the setter gives of its text");
      ++at;
    }
  }
  BN_FUZZ_CHECK(at == all.size(), "fewer lines than the setter gives of the chapter's text");

  // Paging down from the chapter's first line, each page begins where the
  // one before ended.
  desk.Allow(kMostWorkOfAKind);
  std::vector<std::size_t> firsts;
  for (std::size_t first = 0; first < all.size() && firsts.size() < 80 && (firsts.empty() || !desk.Spent());) {
    bool cutShort = false;
    const std::size_t end = DownByHand(all, first, pageHeight, most, cutShort);
    const Got got = desk.Down(all[first].Place());
    if (desk.gaveUp) {
      return;
    }
    CheckAnyPage(desk, got);
    CheckPage(got, all, first, end, true, cutShort, placeOf(end));
    firsts.push_back(first);
    first = end;
  }
  const Got atEnd = desk.Down(chapterEnd);
  if (desk.gaveUp) {
    return;
  }
  BN_FUZZ_CHECK(atEnd.status == PagerStatus::kOk && !atEnd.page.found, "a page that begins at the chapter's end");

  // Pages up to places, and around places, that the input's numbers choose.
  std::uint32_t state = seed;
  const auto next = [&state](std::uint32_t limit) {
    state = (state * 1664525U) + 1013904223U;
    return (state >> 12U) % limit;
  };
  desk.Allow(kMostWorkOfAKind);
  for (int trial = 0; trial < 6 && !desk.Spent(); ++trial) {
    const std::uint32_t pick = next(4);
    const std::size_t index = pick == 0 ? firsts[next(static_cast<std::uint32_t>(firsts.size()))]
                                        : next(static_cast<std::uint32_t>(all.size() + 1));
    if (next(8) == 0) {
      desk.pager.Forget();
    }
    if (next(8) == 0) {
      // Something else uses the segment reader between two pages.
      BN_FUZZ_CHECK(desk.reader.FindCharacters(next(1000)) == SegmentStatus::kOk, "a place was not looked for");
    }
    ChapterPlace before = placeOf(index);
    if (index < all.size() && next(3) == 0) {
      before.into += next(all[index].end - all[index].begin + 2);
    }
    const Got up = desk.Up(before);
    if (desk.gaveUp) {
      return;
    }
    CheckAnyPage(desk, up);
    const std::size_t end = LinesAbove(all, before);
    if (end == 0) {
      BN_FUZZ_CHECK(up.status == PagerStatus::kOk && !up.page.found, "a page above the chapter's first line");
    } else if (choices.fewEntries) {
      // The chooser may have run out of entries: the page still consists of
      // the chapter's lines in order, and ends where the target requested
      // unless it reached a line that starts a page.
      BN_FUZZ_CHECK(up.status == PagerStatus::kOk && up.page.found, "no page above a line that has lines above it");
      const std::size_t first = LinesAbove(all, up.page.first);
      BN_FUZZ_CHECK(first < all.size() && first + up.lines.size() <= all.size(), "a page of lines the chapter has not");
      for (std::size_t i = 0; i < up.lines.size(); ++i) {
        BN_FUZZ_CHECK(SameLine(up.lines[i], all[first + i]), "a line of a page that is not the chapter's line");
      }
      BN_FUZZ_CHECK(up.page.filledDown ? Starts(all[first]) : first + up.lines.size() == end && up.page.next == before,
                    "a page filled up that does not end where it was asked to");
    } else {
      const std::size_t first = UpByHand(all, end, pageHeight);
      if (Starts(all[first])) {
        bool cutShort = false;
        const std::size_t downEnd = DownByHand(all, first, pageHeight, most, cutShort);
        CheckPage(up, all, first, downEnd, true, cutShort, placeOf(downEnd));
      } else {
        const bool cutShort = end - first > most;
        CheckPage(up, all, cutShort ? end - most : first, end, false, cutShort, before);
      }
    }

    const ChapterLine& line = all[next(static_cast<std::uint32_t>(all.size()))];
    const ChapterPlace place{.block = line.block, .into = line.begin + next(line.end - line.begin + 3)};
    const std::size_t asked = LineHolding(all, place);
    const std::size_t first = HoldingByHand(all, asked, pageHeight);
    bool cutShort = false;
    const std::size_t downEnd = DownByHand(all, first, pageHeight, most, cutShort);
    const Got about = desk.About(place);
    if (desk.gaveUp) {
      return;
    }
    CheckAnyPage(desk, about);
    CheckPage(about, all, first, downEnd, true, cutShort, placeOf(downEnd));
  }
  BN_FUZZ_CHECK(desk.pager.BeginAbout({.block = blocks, .into = 0}, desk.pageHeight) == PagerStatus::kNoSuchBlock,
                "a place past the chapter's last block");
  if ((seed & 0x8000U) == 0 || record.directoryOffset == 0) {
    return;
  }

  // One bit changed, somewhere before the directory.
  Bytes& bytes = desk.storage.entries.at(kPath).data;
  const std::size_t changed = next(record.directoryOffset);
  bytes[changed] = static_cast<std::uint8_t>(bytes[changed] ^ (1U << next(8)));
  desk.file.Close();
  desk.Open(OpenMode::kRead);
  desk.reader.Close();
  BN_FUZZ_CHECK(desk.reader.Open(desk.file, record) == SegmentStatus::kOk, "the chapter does not open again");
  desk.pager.Forget();
  at = 0;
  const std::uint32_t fromBefore = std::uint32_t{bn::layout::kLineKept};
  for (std::uint32_t block = 0; block < blocks; ++block) {
    std::size_t count = 0;
    while (at + count < all.size() && all[at + count].block == block) {
      ++count;
    }
    Lines lines;
    const PagerStatus status = desk.LinesOf(block, lines);
    if (desk.gaveUp) {
      return;
    }
    BN_FUZZ_CHECK(status == PagerStatus::kOk ||
                      (status == PagerStatus::kReadFailed && desk.pager.ReaderStatus() != SegmentStatus::kOk),
                  "a block of a changed chapter ended in a status it should not");
    if (status == PagerStatus::kOk) {
      BN_FUZZ_CHECK(lines.size() == count, "a block of a changed chapter was read, and has other lines");
      for (std::size_t i = 0; i < count; ++i) {
        ChapterLine got = lines[i];
        ChapterLine want = all[at + i];
        if (i == 0) {
          got.gap = want.gap;
          got.flags = static_cast<std::uint8_t>(got.flags & ~fromBefore);
          want.flags = static_cast<std::uint8_t>(want.flags & ~fromBefore);
        }
        BN_FUZZ_CHECK(SameLine(got, want), "a block of a changed chapter was read, and has another line");
      }
    }
    at += count;
  }
}

// ---- Any bytes at all ----

// Corrects the checksum of each page that the directory names, as far as
// the function can follow the directory.
void Mend(Bytes& segment, std::size_t directory) {
  if (segment.size() < directory + 24) {
    return;
  }
  const std::size_t indexPages = Get16(segment, directory);
  const std::size_t anchorPages = Get16(segment, directory + 2);
  const std::size_t pictures = Get16(segment, directory + 4);
  const std::size_t blocks = std::min<std::size_t>(Get32(segment, directory + 8), 65536);
  const std::size_t tables = Get16(segment, directory + 20);
  std::size_t at = directory + 24;
  for (std::size_t page = 0; page < indexPages + anchorPages && at + 12 <= segment.size(); ++page, at += 12) {
    const std::size_t where = Get32(segment, at);
    std::size_t length = Get16(segment, at + 4);
    if (page < indexPages) {
      length = page + 1 < indexPages ? 4096 : 16 * (blocks - std::min(blocks, 256 * page));
    }
    if (where <= directory && length <= directory - where) {
      Put32(segment, at + 8, bn::core::Crc32(std::span(segment).subspan(where, length)));
    }
  }
  // A table's columns page: as many columns as the byte before its length
  // states.
  at += pictures * 8;
  for (std::size_t table = 0; table < tables && at + 12 <= segment.size(); ++table, at += 12) {
    const std::size_t where = Get32(segment, at + 4);
    if (where >= 4 && where <= directory) {
      const std::size_t length = std::size_t{segment[where - 3]} * 4;
      if (length <= directory - where) {
        Put32(segment, at + 8, bn::core::Crc32(std::span(segment).subspan(where, length)));
      }
    }
  }
}

void AnyBytes(bn::fuzz::Input& input, unsigned bits, const Choices& choices, const Rules& given, std::uint32_t seed) {
  // Here the pager shares out a table's rows: the page is as wide as a
  // block's lines, and a character is as wide as the seed specifies, or has
  // no width.
  Rules rules = given;
  rules.pageWidth = static_cast<std::uint16_t>(rules.width);
  rules.columnGap = 10;
  rules.narrowestColumn = 40;
  rules.characterWidth = static_cast<std::uint16_t>(seed % 3U == 0 ? 0U : 1U + (seed % 23U));
  const std::size_t directoryBytes = input.Number16();
  const std::span<const std::uint8_t> rest = input.Rest();
  Bytes segment(rest.begin(), rest.end());
  BundleChapter record;
  record.state = ChapterState::kWhole;
  record.segmentBytes = static_cast<std::uint32_t>(segment.size());
  record.directoryBytes = static_cast<std::uint32_t>(directoryBytes);
  record.directoryOffset = static_cast<std::uint32_t>(segment.size() - std::min(directoryBytes, segment.size()));
  if (directoryBytes >= 24 && directoryBytes <= segment.size()) {
    if ((bits & 0x40U) != 0) {
      Mend(segment, record.directoryOffset);
    }
    if ((bits & 0x80U) != 0) {
      record.directoryChecksum = bn::core::Crc32(std::span(segment).subspan(record.directoryOffset));
      record.blocks = Get32(segment, record.directoryOffset + 8U);
      record.characters = Get32(segment, record.directoryOffset + 12U);
    }
  }
  Desk desk(choices, rules);
  desk.storage.Put(kPath, segment);
  desk.Open(OpenMode::kRead);
  if (desk.reader.Open(desk.file, record) != SegmentStatus::kOk) {
    BN_FUZZ_CHECK(desk.pager.BeginDown({.block = 0, .into = 0}, desk.pageHeight) == PagerStatus::kMisused,
                  "work was begun on a chapter that did not open");
    return;
  }
  desk.mostSteps = (segment.size() * 100) + 100000;
  const std::uint32_t blocks = desk.reader.Blocks();
  const auto sound = [&desk](PagerStatus status) {
    BN_FUZZ_CHECK(status == PagerStatus::kOk || status == PagerStatus::kNoSuchBlock ||
                      (status == PagerStatus::kReadFailed && desk.pager.ReaderStatus() != SegmentStatus::kOk &&
                       desk.pager.ReaderStatus() != SegmentStatus::kStoreFailed),
                  "a piece of work ended in a status it should not");
  };
  std::uint32_t state = seed;
  const auto next = [&state](std::uint32_t limit) {
    state = (state * 1664525U) + 1013904223U;
    return (state >> 12U) % limit;
  };
  desk.Allow(kMostWorkOfAKind);
  for (int trial = 0; trial < 4 && !desk.Spent(); ++trial) {
    // Mostly among the first blocks, where a segment of a few bytes has its
    // blocks; occasionally anywhere, including past the end.
    const std::uint32_t block = next(4) == 0 ? next(blocks + 2) : next(8);
    const ChapterPlace place{.block = block, .into = next(4) == 0 ? next(5000) : 0};
    Lines lines;
    const PagerStatus status = desk.LinesOf(block, lines);
    if (desk.gaveUp) {
      return;
    }
    sound(status);
    for (int way = 0; way < 3 && !desk.Spent(); ++way) {
      const Got got = way == 0 ? desk.Down(place) : way == 1 ? desk.Up(place) : desk.About(place);
      if (desk.gaveUp) {
        return;
      }
      sound(got.status);
      CheckAnyPage(desk, got);
    }
  }
  const Got last = desk.Up(desk.pager.End());
  if (desk.gaveUp) {
    return;
  }
  sound(last.status);
  CheckAnyPage(desk, last);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned bits = input.Byte();
  Choices choices;
  choices.pageHeight = static_cast<std::uint16_t>(1U + (input.Byte() * 3U));
  Rules rules;
  rules.width = 200 + (input.Byte() * 8);
  rules.usualLineHeight = (bits & 0x40U) != 0 && (bits & 1U) == 0 ? std::uint16_t{0} : std::uint16_t{20};
  const std::uint32_t seed = input.Number16();
  static constexpr std::array<std::size_t, 4> kLineRecords = {8, 16, 64, 0};
  choices.lineRecords = kLineRecords.at((bits >> 1U) & 3U);
  if (choices.lineRecords == 0) {
    choices.lineRecords = std::size_t{choices.pageHeight} + 1;
  }
  choices.lineRecords = std::max(choices.lineRecords, ChapterPager::kMinLines);
  choices.fewEntries = (bits & 8U) != 0;
  static constexpr std::array<std::size_t, 4> kNodes = {32, 64, 256, 256};
  choices.nodes = kNodes.at((bits >> 4U) & 3U);
  if ((bits & 1U) == 0) {
    Written(input, choices, rules, seed);
  } else {
    AnyBytes(input, bits, choices, rules, seed);
  }
  return 0;
}
