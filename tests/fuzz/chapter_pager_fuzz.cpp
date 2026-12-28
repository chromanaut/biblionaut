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
//     returned before, except for what the first two of them inherit from the
//     block before: the space above the first, and whether each is kept with
//     the line before it. The pager reads that block's head without the rest
//     of the block, and so without its checksum;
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
// Where every block that a page can reach is where the chapter's index has it,
// and the blocks of each table row agree about where the row begins:
//
//   - the page's lines are in the chapter's order, each after the end of the
//     one before, with no block left out between them;
//   - a page filled down, or about a place, holds that place, and `next` is
//     past the page's last line: further into that line's block, or in the
//     block after it. The chapter's end is `next` only after its last block;
//   - a page filled up lies above the requested place, and its last line is in
//     that place's block or in the one before. `next` is the place, or, where
//     the page holds the whole of the place's row, the block after the row;
//   - the page down from a page's `next` begins there, for the first pages
//     from a place that the seed selects.
//
// For both: no step makes more than one call to the segment reader or the
// setter, requests more than a page of data from the file, or accepts more
// lines than the line breaker has nodes, and no piece of work takes more
// steps than the chapter's bytes allow.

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
// How many blocks of a chapter that is the input's bytes the target reads
// to find out how many are sound.
constexpr std::uint32_t kMostSoundBlocks = 1000;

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
// A picture among the words that does not stand on a line of its own is as
// wide as its file plus its run's style; one with no recorded size is not
// drawn.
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

// The target keeps each block as the reference takes one. The reference
// (tests/support/pager_reference.h) computes every line of the chapter
// without the pager, and each page by summing heights over all of the
// chapter's lines.

using Sizes = bn::test::HandSizes;

class Gathered final : public ChapterLineSink {
 public:
  void OnChapterLine(const ChapterLine& line) noexcept override { lines.push_back(line); }
  Lines lines;
};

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

// Lends some paragraphs a second measure with the same widths, so every
// line and page must be as it is without a source.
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
  std::uint64_t Work() const {
    return (kByteIs * (face.BytesMeasured() + lender.face.BytesMeasured())) + (kReadIs * storage.reads.size());
  }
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

// Whether `a` is before `b` in the chapter.
bool Before(const ChapterPlace& a, const ChapterPlace& b) {
  return a.block < b.block || (a.block == b.block && a.into < b.into);
}

// Whether the page's first line is the one that `place` is on, or before it.
// The characters before a block's first line, which are white space, belong to
// that line.
bool BeginsByThen(const Got& got, const ChapterPlace& place) {
  return !Before(place, got.page.first) ||
         (place.block == got.page.first.block && got.lines[0].Is(bn::layout::kLineFirst));
}

// Checks where a page that is there lies in the chapter, of `blocks` blocks:
// that its lines are in the chapter's order, and that it ends after the last
// of them. `asked` is the place that it was requested from, about, or, if
// `up`, up to. Every block that the page can reach must be sound
// (SoundBlocks()).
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

// How many of the chapter's first blocks are sound: the segment reader reads
// each to its end, where the index has it, and a block that is not the first
// of its table row follows one that names the same row of the same table.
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
  ChapterPlace cell{.block = UINT32_MAX, .into = 0};  // The row and the table of the block before.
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
  Giver(SegmentWriter& writer, std::vector<HandBlock>& chapter) : writer_(writer), chapter_(chapter) {}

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
    // And whether it continues the block before, or is kept with it.
    const bool carries = (kind & 0x40U) != 0;
    const bool withPrevious = (kind & 0x80U) != 0 && !carries;
    const auto breaking =
        static_cast<std::uint16_t>(((kind >> 3U) & 7U) | (((has >> 6U) & 3U) << bn::epub::kBreakDroppedShift) |
                                   (carries ? std::uint32_t{bn::epub::kBreakCarriesOn} : 0U) |
                                   (withPrevious ? std::uint32_t{bn::epub::kBreakKeepWithPrevious} : 0U));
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
  std::vector<HandBlock> chapter;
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

  Lines all;
  BN_FUZZ_CHECK(bn::test::LinesByHand(chapter, sizes, desk.rules, choices.nodes, {}, all),
                "the setter would not begin a block");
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
        }
        // The second line is kept with the first in a block that the block
        // before is kept with.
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
  const std::uint32_t soundBlocks = SoundBlocks(desk.file, record);
  // Whether every block that the page can reach is sound.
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
      if (isSound(got, place)) {
        CheckWhereItLies(got, place, way == 1, blocks);
      }
    }
  }
  // Pages down, each from where the one before ends.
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
      // The place of a row is its first block, whatever its first line's.
      BN_FUZZ_CHECK(pages == 0 || got.page.first == from ||
                        (got.page.first.block == from.block && got.lines[0].Is(bn::layout::kLineFirst)),
                    "a page does not begin where the one before it ended");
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
