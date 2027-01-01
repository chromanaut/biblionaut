// The fuzz target for layout::ChapterPager (layout/chapter_pager.h), which
// reads a chapter's segment and lays the chapter out in pages. The target
// either writes the chapter from the input's description, or passes the input's
// own bytes as the segment.
//
// The input:
//
//   byte 0   bit 0: 0 if the target writes the chapter, 1 if the rest of the
//                   input is the chapter
//            bits 1, 2: the number of line records, which limits the lines of a
//                   page: 8, 16, 64, or one for every line that a page could
//                   hold
//            bit 3: PageFromBottom, which chooses the first line of a page that
//                   the pager fills from the bottom up, has the fewest entries
//                   that it accepts, instead of one for every line
//            bits 4, 5: the number of nodes for the line breaker: 32, 64, or
//                   256
//            bit 6: in a chapter that the target writes, the measures give a
//                   block that specifies no line height a height of zero, which
//                   the pager raises to one. In the input's own bytes,
//                   the target repairs the checksum of each page that the
//                   directory names
//            bit 7: for the input's own bytes, the target sets the checksum,
//                   the blocks, and the characters of the chapter's record from
//                   the directory
//   byte 1   the height of a page: three times this byte, plus one
//   byte 2   the width of a page's text: eight times this byte, plus 200
//   2 bytes  the seed that chooses the places for which the target requests
//            pages. For a chapter that the target writes, if the top bit is
//            set, the target changes one bit of the chapter at the end, and
//            requests each block's lines again
//
//   then, for a chapter that the target writes, items for the writer. The low
//   three bits of an item's first byte select its kind, and the bytes that the
//   kind needs follow:
//
//     0  the start of a block: a byte for its kind, its requests for page
//        breaks, and whether it continues the previous block or is kept with
//        it, then a byte with a bit for each of its six lengths and the number
//        of characters in its drop cap, and then a byte for each length that it
//        has. Bit 3 of the first byte makes the block keep its white space as
//        written
//     1  text from the input
//     2  text that the target generates. Bit 3 of the first byte puts spaces
//        and tabs at the start of some of its lines
//     3  a style
//     4  a picture
//     5  the end of a block
//     6  a run of small blocks
//     7  the start or the end of a link
//
//   The target skips an item that would be out of order, and stops after the
//   item that reaches kMostBlocks or kMostCharacters.
//
//   or, for the input's own bytes: the length of the directory (2 bytes), and
//   then the segment, which ends with the directory.
//
// The target checks, for any input:
//
//   - A step makes at most one call to the segment reader or to
//     ParagraphSetter. It reads at most 8 KB from storage, in at most two
//     reads. It accepts at most as many lines as the line breaker has nodes.
//     The length of the chapter bounds the number of steps.
//   - The lines of a page follow one another down the page. The page is higher
//     than requested only if it has a single line. The lines of a table row
//     that the pager lays out side by side count as one line. Each of those
//     lines is in a cell, and none is above the row's first line.
//
// For a chapter that it writes, the target compares the pager with a reference,
// a second implementation that holds the whole chapter in memory
// (tests/support/pager_reference.h):
//
//   - All work ends with kOk.
//   - The lines of a block are those that ParagraphSetter produces from the
//     block's whole text, with the same indentation, height, space above, and
//     marks. They are the same although the pager measures some paragraphs with
//     a second measure, which has the same widths (Lender).
//   - The page down from a line, the page up to a line, and the page around a
//     place have the lines that the reference finds by adding heights, at the
//     same positions. If a page needs more lines than there are records, the
//     pager cuts it short and reports that. If PageFromBottom has the fewest
//     entries, a page up to a line may have different lines. They are still
//     lines of the chapter in order, and a page that the pager filled from the
//     bottom up ends at the requested place.
//   - From the chapter's first line, each page down begins where the previous
//     page ended, so the pager continues from that page. Before about one page
//     in four, the target uses an object that the pager uses too, so the pager
//     must begin the block again. The target stops after 80 pages, or once they
//     have cost kMostWorkOfAKind, so it covers all but the longest chapters.
//   - With one bit of the chapter changed, the pager either reports that it
//     could not read a block, or returns the same lines. Two things may differ:
//     the space above the first line, and whether either of the first two lines
//     is kept with the previous line. They depend on the previous block. The
//     pager reads only the head of that block, so it does not verify the
//     block's checksum.
//
// For the input's own bytes, all work ends with kOk, or with a status that
// means that the pager could not read the chapter or that the chapter has no
// such block. The pager divides the page's width among the columns of a table
// by the needs that the chapter records for them, or evenly for one seed in
// three. If every block that a page can reach is sound (SoundBlocks()), the
// target also checks:
//
//   - The lines of the page are in the chapter's order, without overlaps, and
//     include lines of every block between the first and the last.
//   - A page down from a place or around a place contains the place. Its
//     `next`, the place where the next page begins, is after its last line, in
//     the same block or at the start of the next block. It is the chapter's end
//     only after the last block.
//   - A page up to a place begins above the place. If the pager filled it from
//     the bottom up, its last line is in the block of the place or in the
//     previous block. Its `next` is then the place, or the block after a table
//     row if the page has the whole row that contains the place.
//   - The page down from a page's `next` begins there. It is the same page
//     whether the pager continues from the previous page or begins the block
//     again.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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
#include "fuzz_segment.h"
#include "fuzz_support.h"
#include "layout/chapter_pager.h"
#include "layout/line_breaker.h"
#include "layout/made_up_face.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"
#include "pager_reference.h"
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
using bn::layout::Capital;
using bn::layout::ChapterLine;
using bn::layout::ChapterLineSink;
using bn::layout::ChapterPage;
using bn::layout::ChapterPager;
using bn::layout::ChapterPlace;
using bn::layout::DeclaredPicture;
using bn::layout::DroppedMeasures;
using bn::layout::LineBreaker;
using bn::layout::MadeUpFace;
using bn::layout::PageFromBottom;
using bn::layout::PagerStatus;
using bn::layout::ParagraphSetter;
using bn::layout::RunMeasures;
using bn::test::DownByHand;
using bn::test::FakeStorage;
using bn::test::HandBlock;
using bn::test::HoldingByHand;
using bn::test::LineHolding;
using bn::test::LinesAbove;
using bn::test::Starts;
using bn::test::UpByHand;
using Bytes = std::vector<std::uint8_t>;
using Lines = std::vector<ChapterLine>;

const char* const kPath = "/s";
// The target stops writing items once the chapter reaches either of these
// limits.
constexpr std::size_t kMostBlocks = 300;
constexpr std::size_t kMostCharacters = 4000;
// The limits on the work for an input. A byte of measured text counts as
// kByteIs, and a read from storage as kReadIs, roughly in proportion to the
// time that each needs.
//
// Some pages cost a hundred times as much as others. For a page that begins far
// down a long block, the pager lays out the block from its start. If it fills a
// page from the bottom up with blocks that are one pixel high, it finds
// hundreds of blocks through the index, with two reads for each. The target
// must still finish an input within a few seconds at the machine's lowest
// priority, at which the engine sometimes gets almost no processor time.
//
// The target makes several series of requests, and ends each once it has cost
// kMostWorkOfAKind. At kMostWork, the target stops working on the input, even
// partway through a page.
constexpr std::uint64_t kByteIs = 3;
constexpr std::uint64_t kReadIs = 50;
constexpr std::uint64_t kMostWorkOfAKind = 8000;
constexpr std::uint64_t kMostWork = 60000;
// The most blocks that SoundBlocks() examines.
constexpr std::uint32_t kMostSoundBlocks = 1000;

// ---- The measures of a block ----

// Simple rules for the measures that the pager requests, which the reference
// uses too:
//
//   - A length of a block is its amount in pixels, and the style number of a
//     run is its two lowest bits.
//   - The height of a picture is the height that the chapter records for its
//     file, or else the height that the book declares, or else 100 pixels.
//   - A drop cap is beside zero to ten lines, depending on its first byte and
//     its style, and its width is five times its last byte. So some drop caps
//     are beside zero lines, some are beside more lines than the pager allows,
//     and some are as wide as the lines of their block.
//   - The number of lines and the width of a picture that is a drop cap depend
//     in the same way on the size that the chapter records for its file. The
//     pager does not drop a picture without a recorded size.
//   - An inline picture is as wide as its file plus the style of its run, so
//     that the style affects the width. The pager does not draw an inline
//     picture without a recorded size.
class Rules final : public BlockSetting {
 public:
  static std::uint16_t Pixels(const StyleLength& length) {
    return static_cast<std::uint16_t>(std::clamp<int>(length.px, 0, 30000));
  }

  void MeasureBlock(const SegmentBlock& block, BlockMeasures& measures) noexcept override {
    ++uses;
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

  void MeasureDropped(const SegmentBlock& /*block*/, const Capital& capital,
                      DroppedMeasures& measures) noexcept override {
    if (capital.picture) {
      BN_FUZZ_CHECK(capital.letters.empty(), "a capital that is a picture has characters");
      const SegmentPicture* const picture = capital.picture->file;
      if (picture != nullptr && picture->sized) {
        measures.lines = static_cast<std::uint8_t>(picture->height % 11U);
        measures.width = static_cast<std::uint16_t>((picture->width % 256U) * 5U);
      }
      return;
    }
    const std::string_view letters = capital.letters;
    BN_FUZZ_CHECK(!letters.empty() && letters.size() <= ChapterPager::kMostCapitalBytes,
                  "a capital of no bytes, or of more than three characters have");
    measures.lines = static_cast<std::uint8_t>((static_cast<std::uint8_t>(letters.front()) + capital.run.bits) % 11U);
    measures.width = static_cast<std::uint16_t>(static_cast<std::uint8_t>(letters.back()) * 5U);
  }

  bn::layout::PictureMeasures MeasurePicture(const SegmentBlock& /*block*/,
                                             const DeclaredPicture& picture) noexcept override {
    if (picture.file != nullptr && picture.file->sized) {
      return {.height = picture.file->height,
              .widerThanCell = picture.cellRoom != 0 && picture.file->width > picture.cellRoom};
    }
    return {.height = Pixels(picture.height) != 0 ? Pixels(picture.height) : std::uint16_t{100}};
  }

  bn::layout::InlinePicture MeasureInline(const SegmentBlock& /*block*/, const DeclaredPicture& picture,
                                          std::uint16_t style) noexcept override {
    if (picture.file == nullptr || !picture.file->sized) {
      return {};
    }
    const auto across = static_cast<std::uint16_t>(std::min<std::uint32_t>(picture.file->width + style, 65535U));
    return {.drawn = true, .style = bn::layout::PictureStyle(across), .width = across, .height = picture.file->height};
  }

  std::uint32_t Uses() const noexcept override { return uses; }

  std::uint32_t uses = 0;
  int width = 1200;
  std::uint16_t usualLineHeight = 20;
  // The measures for the columns of a table. They are zero for a chapter that
  // the target writes, because it has no tables.
  std::uint16_t pageWidth = 0;
  std::uint16_t columnGap = 0;
  std::uint16_t narrowestColumn = 0;
  std::uint16_t characterWidth = 0;
};

// ---- Choices that the seed makes ----

// Returns a number below `limit`, and advances `state` to the next one.
std::uint32_t Next(std::uint32_t& state, std::uint32_t limit) {
  state = (state * 1664525U) + 1013904223U;
  return (state >> 12U) % limit;
}

// ---- Lines ----

using Sizes = bn::test::HandSizes;

class Gathered final : public ChapterLineSink {
 public:
  void OnChapterLine(const ChapterLine& line) noexcept override { lines.push_back(line); }
  Lines lines;
};

bool SameLine(const ChapterLine& got, const ChapterLine& want) {
  return got.block == want.block && got.begin == want.begin && got.end == want.end && got.width == want.width &&
         got.indent == want.indent && got.height == want.height && got.gap == want.gap && got.spaces == want.spaces &&
         got.flags == want.flags && got.beside == want.beside;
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

bool SamePage(const Got& got, const Got& want) {
  const auto sameLine = [](const ChapterLine& line, const ChapterLine& other) {
    return SameLine(line, other) && line.top == other.top && line.left == other.left && line.room == other.room;
  };
  return got.status == want.status && got.page.found == want.page.found && got.page.first == want.page.first &&
         got.page.next == want.page.next && got.page.height == want.page.height &&
         got.page.cutShort == want.page.cutShort && std::ranges::equal(got.lines, want.lines, sameLine);
}

// Gives the pager a second measure with the same widths for some paragraphs,
// which must not change any line or page.
class Lender final : public bn::layout::ParagraphSource {
 public:
  bn::layout::TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept override {
    BN_FUZZ_CHECK(!text.empty() && text.size() <= bn::epub::kSegmentMostItem && style <= 3,
                  "an offer of no text, of more than an item holds, or of a style that the rules do not give");
    return text.size() % 2U == 0 ? nullptr : &face;
  }
  MadeUpFace face;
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
    pager.UseParagraphSource(&lender);
  }

  void Open(OpenMode mode) {
    BN_FUZZ_CHECK(file.Open(storage, kPath, mode) == StorageStatus::kOk, "the chapter's file does not open");
  }

  // Finishes the work that a call began with the status `begun`, and checks
  // that each step stays within its limits. Stops and sets `gaveUp` if the
  // input reaches kMostWork.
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
  // Returns the work so far (kMostWork).
  std::uint64_t Work() const {
    return (kByteIs * (face.BytesMeasured() + lender.face.BytesMeasured())) + (kReadIs * storage.reads.size());
  }
  // Sets the work that the next series of requests may cost. Spent() returns
  // whether the series has reached it.
  void Allow(std::uint64_t work) { allowed = Work() + work; }
  bool Spent() const { return Work() >= allowed; }

  // Depending on `pick`, uses the segment reader, the setter, or the setting, as
  // other code can between two pages, or makes the pager forget the chapter.
  void UseBetweenPages(std::uint32_t pick) {
    class Ignored final : public bn::layout::TextLineSink {
     public:
      void OnLine(const bn::layout::TextLine& /*line*/) noexcept override {}
    };
    switch (pick % 4U) {
      case 0:
        static_cast<void>(reader.FindCharacters(pick));
        break;
      case 1: {
        Ignored sink;
        bn::layout::ParagraphSettings settings;
        settings.widths.rest = 300;
        BN_FUZZ_CHECK(setter.Begin(settings, face, sink) == bn::layout::ParagraphStatus::kOk,
                      "the setter does not begin another paragraph");
        static_cast<void>(setter.AddText("the text of other code", 0));
        break;
      }
      case 2: {
        BlockMeasures measures;
        rules.MeasureBlock({}, measures);
        break;
      }
      default:
        pager.Forget();
        break;
    }
  }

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
  Lender lender;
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
  // Whether Run() stopped because the input reached kMostWork. The results are
  // then incomplete, and the target must not check them.
  bool gaveUp = false;
};

// Checks what is true of every page, including a page of a damaged chapter.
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
  // Each line begins below the previous one. The lines of a table row that are
  // side by side count as one line, which extends from the top of the row's
  // first line to the bottom of its lowest line.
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

// Returns whether `a` is before `b` in the chapter.
bool Before(const ChapterPlace& a, const ChapterPlace& b) {
  return a.block < b.block || (a.block == b.block && a.into < b.into);
}

// Returns whether the page's first line contains `place` or is before it. The
// white space before a block's first line belongs to that line.
bool BeginsByThen(const Got& got, const ChapterPlace& place) {
  return !Before(place, got.page.first) ||
         (place.block == got.page.first.block && got.lines[0].Is(bn::layout::kLineFirst));
}

// Checks the order of a page's lines, and where the page begins and ends, in a
// chapter of `blocks` blocks. `asked` is the place that the target requested,
// and `up` is whether it requested the page up to that place. The page must have
// lines, and every block that it can reach must be sound (SoundBlocks()).
void CheckWhereItLies(const Got& got, const ChapterPlace& asked, bool up, std::uint32_t blocks) {
  for (std::size_t i = 1; i < got.lines.size(); ++i) {
    const ChapterLine& before = got.lines[i - 1];
    const ChapterLine& line = got.lines[i];
    if (line.block == before.block) {
      BN_FUZZ_CHECK(line.begin >= before.end && line.begin > before.begin,
                    "a line that begins before the end of the one before it in its block");
    } else {
      BN_FUZZ_CHECK(line.block == before.block + 1 && line.Is(bn::layout::kLineFirst),
                    "a line that is not the first of the block after the one before it");
    }
  }
  const ChapterLine& last = got.lines.back();
  const ChapterPlace& next = got.page.next;
  if (up && asked.block < blocks) {
    BN_FUZZ_CHECK(Before(got.page.first, asked), "a page up to a place that begins at or after it");
  }
  if (got.page.filledDown) {
    BN_FUZZ_CHECK(
        next.block == last.block ? next.into >= last.end && next.into > last.begin : next.block == last.block + 1,
        "a page that ends before its last line, or further on than the line after it");
    if (!up && asked.block < blocks) {
      BN_FUZZ_CHECK(BeginsByThen(got, asked) && Before(asked, next), "a page that does not hold the place requested");
    }
    return;
  }
  const bool afterRow = last.room != 0 && next == ChapterPlace{.block = last.block + 1, .into = 0};
  BN_FUZZ_CHECK(next == asked || afterRow, "a page up to a place that ends somewhere else");
  BN_FUZZ_CHECK(Before(last.Place(), next) && last.block + 1 >= std::min(next.block, blocks),
                "a page up to a place that does not end with the line above it");
}

// Returns the number of sound blocks at the start of the chapter. A sound block
// meets three conditions. It is at the offset that the index gives, and the
// segment reader can read it to its end. If it continues a table row, the
// previous block names the same row of the same table.
std::uint32_t SoundBlocks(BlockFile& file, const BundleChapter& record) {
  alignas(4) std::array<std::uint8_t, 4096> page{};
  SegmentReader reader(page);
  if (reader.Open(file, record) != SegmentStatus::kOk) {
    return 0;
  }
  std::vector<std::uint32_t> offsets;
  for (std::uint32_t block = 0; block < std::min(reader.IndexedBlocks(), kMostSoundBlocks); ++block) {
    bn::epub::SegmentPlace place;
    if (!reader.PlaceInHand(block, place)) {
      if (reader.FindBlock(block) != SegmentStatus::kOk) {
        break;
      }
      place = reader.Place();
    }
    offsets.push_back(place.offset);
  }
  if (reader.SeekStart() != SegmentStatus::kOk) {
    return 0;
  }
  ChapterPlace cell{.block = UINT32_MAX, .into = 0};  // The row and the table of the previous block.
  for (std::uint32_t number = 0; number < offsets.size(); ++number) {
    SegmentBlock head;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      status = reader.ReadBlock(head);
    }
    if (status != SegmentStatus::kOk || head.index != number || head.offset != offsets[number]) {
      return number;
    }
    const BlockStyle& style = head.style;
    const std::uint32_t both = std::uint32_t{bn::epub::kBlockTable} | bn::epub::kBlockTableStart;
    const bool inRow = (style.has & both) == both && style.tableDepth != 0 && style.rowStart != 65535 &&
                       style.tableStart != 65535 && style.rowStart <= style.tableStart && style.tableStart <= number;
    const ChapterPlace names = inRow ? ChapterPlace{.block = number - style.rowStart, .into = number - style.tableStart}
                                     : ChapterPlace{.block = UINT32_MAX, .into = 0};
    if (inRow && names.block != number && names != cell) {
      return number;
    }
    cell = names;
    for (bool ended = false; !ended;) {
      bn::epub::SegmentItem item;
      status = reader.NextItem(item);
      if (status != SegmentStatus::kOk && status != SegmentStatus::kMore) {
        return number;
      }
      ended = status == SegmentStatus::kOk && item.kind == bn::epub::ItemKind::kEnd;
    }
  }
  return static_cast<std::uint32_t>(offsets.size());
}

// ---- A chapter that the target writes ----

StyleLength InPixels(std::uint8_t pixels) {
  StyleLength length;
  length.px = pixels;
  return length;
}

std::string MadeText(std::size_t bytes, std::uint32_t seed, bool listing) {
  static const std::array<std::string_view, 10> kWords = {
      "the ", "quick ", "brown ", "caf\xC3\xA9 ", "well-known ", "a ", "immeasurably ", "it\nwas ", "WIDE  ", "i "};
  static const std::array<std::string_view, 10> kListing = {
      "the ",          "well-known ",    "\n    if ", "\n\t",    "\n  \tcaf\xC3\xA9 ",
      "immeasurably ", "\n            ", "it\nwas ",  "\n   \n", "WIDE  "};
  std::string text;
  std::uint32_t state = seed;
  while (text.size() < bytes) {
    state = (state * 1664525U) + 1013904223U;
    text += (listing ? kListing : kWords).at((state >> 16U) % kWords.size());
  }
  return text;
}

// Writes the blocks that the input describes, and keeps a copy of them for the
// reference.
class Giver {
 public:
  Giver(SegmentWriter& writer, std::vector<HandBlock>& chapter) : writer_(writer), chapter_(chapter) {}

  void Give(bn::fuzz::Input& input) {
    while (!input.Empty() && chapter_.size() < kMostBlocks && characters_ < kMostCharacters) {
      const std::uint32_t what = input.Byte();
      switch (what & 7U) {
        case 0:
          Begin(input, (what & 8U) != 0);
          break;
        case 1: {
          const std::span<const std::uint8_t> bytes = input.Take(input.Byte());
          Text(std::string(bytes.begin(), bytes.end()));
          break;
        }
        case 2: {
          const std::uint8_t length = input.Byte();
          Text(MadeText(std::size_t{length} * 16, length, (what & 8U) != 0));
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

  void Begin(bn::fuzz::Input& input, bool asWritten) {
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
    // The requests for page breaks, the number of characters in the drop cap,
    // and whether the block continues the previous block or is kept with it.
    const bool carries = (kind & 0x40U) != 0;
    const bool withPrevious = (kind & 0x80U) != 0 && !carries;
    const auto breaking =
        static_cast<std::uint16_t>(((kind >> 3U) & 7U) | (((has >> 6U) & 3U) << bn::epub::kBreakDroppedShift) |
                                   (carries ? std::uint32_t{bn::epub::kBreakCarriesOn} : 0U) |
                                   (withPrevious ? std::uint32_t{bn::epub::kBreakKeepWithPrevious} : 0U) |
                                   (asWritten ? std::uint32_t{bn::epub::kBreakSpaceAsWritten} : 0U));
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
    HandBlock block;
    block.kind = kind;
    block.style = style;
    chapter_.push_back(std::move(block));
    inBlock_ = true;
    inLink_ = false;
    bits_ = 0;
  }

  void Add(std::string_view characters) {
    HandBlock& block = chapter_.back();
    block.characters += characters;
    characters_ += characters.size();
    if (!block.runs.empty() && block.runs.back().second.bits == bits_) {
      block.runs.back().first = block.characters.size();
    } else {
      RunStyle run;
      run.bits = bits_;
      block.runs.emplace_back(block.characters.size(), run);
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
    HandBlock& block = chapter_.back();
    if (block.characters.empty()) {
      block.capitalRun = run;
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
    HandBlock& block = chapter_.back();
    if (block.characters.empty()) {
      block.pictureFirst = true;
      block.picture = number;
      block.pictureHeight = InPixels(height);
    }
    if (block.capitalEnd == std::string::npos) {
      block.capitalEnd = block.characters.size();
    }
    block.pictures.push_back(
        {.at = block.characters.size(), .number = number, .width = StyleLength{}, .height = InPixels(height)});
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
  std::vector<HandBlock>& chapter_;
  bool inBlock_ = false;
  bool inLink_ = false;
  std::uint16_t bits_ = 0;
  std::uint32_t source_ = 0;
  std::size_t characters_ = 0;
};

// Checks that the page has the chapter's lines from `first` up to, but not
// including, `end`. Each line must be at the position that the heights of the
// previous lines add up to.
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
  std::vector<HandBlock> chapter;
  BN_FUZZ_CHECK(writer.Begin(desk.file, 0) == SegmentStatus::kOk, "the writer would not begin");
  Giver(writer, chapter).Give(input);
  BN_FUZZ_CHECK(writer.BeginEndBlocks() == SegmentStatus::kOk, "the blocks would not end");
  while (writer.Step()) {
  }
  // Records a size for the pictures with odd numbers.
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

  Lines all;
  BN_FUZZ_CHECK(bn::test::LinesByHand(chapter, sizes, desk.rules, choices.nodes, {}, all),
                "the setter would not begin a block");
  const std::size_t most = desk.records.size();
  const std::uint32_t pageHeight = desk.pageHeight;
  const ChapterPlace chapterEnd = desk.pager.End();
  const auto placeOf = [&all, chapterEnd](std::size_t index) {
    return index < all.size() ? all[index].Place() : chapterEnd;
  };

  // The lines of each block.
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

  // Requests pages down from the chapter's first line, each from the end of the
  // previous page.
  desk.Allow(kMostWorkOfAKind);
  std::vector<std::size_t> firsts;
  std::uint32_t between = ~seed;
  for (std::size_t first = 0; first < all.size() && firsts.size() < 80 && (firsts.empty() || !desk.Spent());) {
    if (Next(between, 4) == 0) {
      desk.UseBetweenPages(Next(between, 4000));
    }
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

  // Requests pages up to places and around places that the seed chooses.
  std::uint32_t state = seed;
  const auto next = [&state](std::uint32_t limit) { return Next(state, limit); };
  desk.Allow(kMostWorkOfAKind);
  for (int trial = 0; trial < 6 && !desk.Spent(); ++trial) {
    const std::uint32_t pick = next(4);
    const std::size_t index = pick == 0 ? firsts[next(static_cast<std::uint32_t>(firsts.size()))]
                                        : next(static_cast<std::uint32_t>(all.size() + 1));
    if (next(8) == 0) {
      desk.pager.Forget();
    }
    if (next(8) == 0) {
      // Other code may use the segment reader between two pages.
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
      // If PageFromBottom ran out of entries, the page can have different lines
      // from the reference's. They must still be lines of the chapter in order.
      // They must also end at the requested place, unless the page reached a
      // line that starts a page.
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

  // Changes one bit before the directory.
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
        }
        // If the previous block is kept with this block, the second line is kept
        // with the first.
        if (i < 2) {
          got.flags = static_cast<std::uint8_t>(got.flags & ~fromBefore);
          want.flags = static_cast<std::uint8_t>(want.flags & ~fromBefore);
        }
        BN_FUZZ_CHECK(SameLine(got, want), "a block of a changed chapter was read, and has another line");
      }
    }
    at += count;
  }
}

// ---- The input's own bytes as a segment ----

void AnyBytes(bn::fuzz::Input& input, unsigned bits, const Choices& choices, const Rules& given, std::uint32_t seed) {
  // With these measures, the pager lays out the cells of a table row side by
  // side. If a character has no width, the columns are equally wide.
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
      bn::fuzz::MendPages(segment, record.directoryOffset);
    }
    if ((bits & 0x80U) != 0) {
      record.directoryChecksum = bn::core::Crc32(std::span(segment).subspan(record.directoryOffset));
      record.blocks = bn::fuzz::Get32(segment, record.directoryOffset + 8U);
      record.characters = bn::fuzz::Get32(segment, record.directoryOffset + 12U);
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
  const std::uint32_t soundBlocks = SoundBlocks(desk.file, record);
  // Returns whether every block that the page can reach is sound.
  const auto isSound = [soundBlocks, blocks](const Got& got, const ChapterPlace& asked) {
    return got.status == PagerStatus::kOk && got.page.found && got.lines.back().block < soundBlocks &&
           (asked.block < soundBlocks || (asked.block >= blocks && soundBlocks == blocks));
  };
  const auto sound = [&desk](PagerStatus status) {
    BN_FUZZ_CHECK(status == PagerStatus::kOk || status == PagerStatus::kNoSuchBlock ||
                      (status == PagerStatus::kReadFailed && desk.pager.ReaderStatus() != SegmentStatus::kOk &&
                       desk.pager.ReaderStatus() != SegmentStatus::kStoreFailed),
                  "a piece of work ended in a status it should not");
  };
  std::uint32_t state = seed;
  const auto next = [&state](std::uint32_t limit) { return Next(state, limit); };
  desk.Allow(kMostWorkOfAKind);
  for (int trial = 0; trial < 4 && !desk.Spent(); ++trial) {
    // Usually chooses one of the first blocks, because a short segment has only
    // those. Sometimes chooses any block, or a number past the last block.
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
      if (isSound(got, place)) {
        CheckWhereItLies(got, place, way == 1, blocks);
      }
    }
  }
  // Requests pages down, each from the end of the previous page.
  desk.Allow(kMostWorkOfAKind);
  ChapterPlace from{.block = next(4) == 0 ? next(blocks + 1) : next(8), .into = 0};
  for (int pages = 0; pages < 12 && !desk.Spent(); ++pages) {
    const Got got = desk.Down(from);
    if (desk.gaveUp) {
      return;
    }
    sound(got.status);
    CheckAnyPage(desk, got);
    if (got.status != PagerStatus::kOk || !got.page.found) {
      BN_FUZZ_CHECK(got.status != PagerStatus::kOk || from.block >= blocks, "no page begins at a block that is there");
      break;
    }
    if (isSound(got, from)) {
      CheckWhereItLies(got, from, false, blocks);
      // If a page begins with a table row, its place can differ from that of
      // its first line, because the place of a row is its first block.
      BN_FUZZ_CHECK(pages == 0 || got.page.first == from ||
                        (got.page.first.block == from.block && got.lines[0].Is(bn::layout::kLineFirst)),
                    "a page does not begin where the one before it ended");
      desk.UseBetweenPages(next(4000));
      const Got again = desk.Down(from);
      if (desk.gaveUp) {
        return;
      }
      BN_FUZZ_CHECK(SamePage(got, again), "a page that continues differs from the page begun again");
    }
    from = got.page.next;
  }
  const Got last = desk.Up(desk.pager.End());
  if (desk.gaveUp) {
    return;
  }
  sound(last.status);
  CheckAnyPage(desk, last);
  if (isSound(last, desk.pager.End())) {
    CheckWhereItLies(last, desk.pager.End(), true, blocks);
  }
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
