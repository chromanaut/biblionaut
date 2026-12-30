// The fuzz target for a chapter's segment (epub/segment.h): either the
// target writes a segment from what the input describes and reads it back,
// or it reads the input's own bytes as a segment.
//
// The input:
//
//   byte 0   bit 0: 0, the target writes the segment; 1, the rest is one
//
//   then, for a segment the target writes:
//
//   byte 0   bit 1: once the target has read the segment back, it changes
//                   one byte of it and reads it again
//            bits 2 to 4: how many languages the chapter names, in units
//                   of three
//            bit 5: the target provides the writer no memory to keep the
//                   characters that the text uses, so it keeps none
//   2 bytes  which byte the target changes, and which of its bits
//   the rest calls to the writer, each a byte that names the call (its low
//            four bits) followed by what that call needs: begin a block,
//            with its kind, its style, how far on in the source it began
//            and, for a style that records both a cell and where its table
//            begins, a byte that names the cell's column, whether it spans
//            two, whether its table is inside another and whether the block
//            begins the table; text, of bytes that follow or of a length
//            that the target fills with text it generates; a style; begin a
//            link, and end one; a picture; an id; end a block; a run of small
//            blocks, which lets an input of a few bytes produce a chapter
//            of several index pages; and a run of ids, which lets one fill
//            every anchor page. The target skips a call that would be out of
//            turn (text outside a block, a link inside a link), and passes
//            no more than 3,000 blocks, 4,000 ids or 300,000 characters, and
//            no more characters in a block than a block may hold. The ends
//            of some blocks record that the next block continues them.
//
//   and for a segment that is the input's bytes:
//
//   byte 0   bit 1: the target sets the directory's checksum in the
//                   chapter's record to the checksum of the directory's
//                   bytes, and the record's blocks and characters to the
//                   directory's
//            bit 2: the target repairs the checksum, in the directory, of
//                   each index page and anchor page that the directory
//                   names, and then the directory's own
//   2 bytes  the directory's length: the directory is the segment's last
//            bytes
//   4 bytes  what the target looks for: a block, a count of characters, a
//            place in the source
//   1 byte   the length of the id that the target looks for; then the id
//   the rest the segment
//
// What must hold for a segment that the target writes:
//
//   - every call of the writer that is in turn ends in kOk, and writes at
//     most two pages (a step, one), each a whole page that starts where the
//     last one ended;
//   - the chapter's record matches what the target passed: its blocks, its
//     characters, and what was left out, which includes each id that no
//     anchor page has room for and each table past the last that a chapter
//     may have columns for. The segment fills the file;
//   - every block reads back as the target passed it, with its style, its
//     items (text passed in several pieces reads back as one run), its
//     characters, the characters before it, and whether its end records
//     that the next block continues it. No text item is longer than a
//     kilobyte, and where every piece of a block's text consisted of whole
//     characters, so does every text item of the block;
//   - SegmentReader finds a block, looked up by its number, by its
//     characters, or by where it began in the source, where it read the
//     block. It finds an id at the block and the place where the target
//     passed it, for the first id of that name;
//   - the ids, read page by page, are the ids passed, in order, and the
//     pictures and the languages are those passed;
//   - the tables that have a columns page, and each of those tables' columns,
//     are those that the target measures in the blocks it passed. The target
//     reads each table's columns by its position in the directory and by its
//     first block, in at most two steps, and finds none for a block that
//     begins no such table;
//   - the page of characters holds the characters of the text passed, or,
//     where it reports that not every row had room, as many rows of them as
//     it may hold and no other characters;
//   - with one byte changed, every query either ends in a status other than
//     kOk or returns what the chapter held.
//
// And of any bytes at all:
//
//   - opening ends in a status, reading a page of the directory per step;
//   - every query after that ends in a status, in no more steps than the
//     format allows (two to find a block or a count of characters, twenty
//     for a place in the source, two for each anchor page and two more for
//     an id), and no call requests more than a page of data from the file;
//   - walking from block to block ends, in no more calls than the segment
//     has records, and one more for each anchor page. A block read to its
//     end has no more characters than a block may have. An item's text is no
//     longer than an item may be, a link's name and a picture's text are no
//     longer than a name, and a style's language is one that the chapter has;
//   - a place that is found belongs to a block that begins before the
//     directory;
//   - reading a table's columns, by the table's position among the
//     directory's tables or by its first block, ends in a status, in at
//     most two steps for a lookup by first block, and finds 2 to 16
//     columns where it finds the table;
//   - reading the page of characters ends in a status in at most two
//     steps. Where it is read, its rows are as many as the directory
//     records, in the order of their numbers, each a valid row, none empty.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/storage.h"
#include "core/utf8.h"
#include "epub/bundle.h"
#include "epub/character_set.h"
#include "epub/segment.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::BlockStyle;
using bn::epub::BundleChapter;
using bn::epub::ChapterState;
using bn::epub::ItemKind;
using bn::epub::LinkKind;
using bn::epub::RunStyle;
using bn::epub::SegmentAnchor;
using bn::epub::SegmentBlock;
using bn::epub::SegmentBlockKind;
using bn::epub::SegmentColumn;
using bn::epub::SegmentItem;
using bn::epub::SegmentPicture;
using bn::epub::SegmentPlace;
using bn::epub::SegmentReader;
using bn::epub::SegmentStatus;
using bn::epub::SegmentWriter;
using bn::epub::StyleLength;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

const char* const kPath = "/s";
// The most that the target passes the writer for one chapter: an input of
// a few bytes can request a great deal.
constexpr std::size_t kMostBlocks = 3000;
constexpr std::uint32_t kMostCharacters = 300000;
// Enough long ids to fill every anchor page that a segment may have.
constexpr std::size_t kMostIds = 4000;

std::uint32_t Get16(const Bytes& from, std::size_t at) {
  return std::uint32_t{from[at]} | (std::uint32_t{from[at + 1]} << 8U);
}
std::uint32_t Get32(const Bytes& from, std::size_t at) { return Get16(from, at) | (Get16(from, at + 2) << 16U); }
void Put32(Bytes& to, std::size_t at, std::uint32_t value) {
  for (std::size_t byte = 0; byte < 4; ++byte) {
    to[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
  }
}

// An item, as the target passed it and as it reads back.
struct Item {
  ItemKind kind = ItemKind::kText;
  std::string text;
  RunStyle run;
  LinkKind link = LinkKind::kInside;
  std::uint16_t chapter = 0;
  std::uint16_t picture = 0;
  std::uint16_t bits = 0;
  StyleLength width;
  StyleLength height;

  bool operator==(const Item&) const = default;
};
struct Block {
  std::uint8_t kind = 0;
  std::uint8_t level = 0;
  BlockStyle style;
  std::uint32_t source = 0;
  std::uint32_t before = 0;
  std::uint32_t characters = 0;
  bool carriedOn = false;    // Its end records that the next block continues it.
  std::uint32_t offset = 0;  // Where it was read from.
  // Every piece of its text that the target passed, and every text item of
  // it that was read, consisted of whole characters.
  bool wholeText = true;
  std::vector<Item> items;
};
struct Anchor {
  std::string name;
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const Anchor&) const = default;
};
// A table that has a columns page: its first block, and its columns.
struct Table {
  std::uint32_t first = 0;
  std::vector<SegmentColumn> columns;
};
struct Chapter {
  std::vector<Block> blocks;
  std::vector<Anchor> anchors;
  std::map<std::uint16_t, bool> pictures;  // Each picture shown, and whether the target set its size.
  std::vector<Table> tables;               // Those that the directory has room for.
  std::size_t languages = 0;
  std::uint32_t characters = 0;
  std::uint32_t leftOut = 0;
  bool keepsCharacters = true;  // Whether the writer kept the characters the text uses.
};

Item ItemOf(ItemKind kind, std::string text = {}) {
  Item item;
  item.kind = kind;
  item.text = std::move(text);
  return item;
}

// A segment's file, and the SegmentReader that reads it.
struct Card {
  Card() { BN_FUZZ_CHECK(storage.Start() == StorageStatus::kOk, "the storage did not start"); }

  void Open(OpenMode mode) {
    BN_FUZZ_CHECK(file.Open(storage, kPath, mode) == StorageStatus::kOk, "the segment's file does not open");
  }

  // Checks how much was requested from storage since `mark`: a call may
  // request a page of data from the file, which is two of the file's blocks
  // where the page spans two.
  void HoldReads(std::size_t mark) const {
    std::size_t bytes = 0;
    for (std::size_t i = mark; i < storage.reads.size(); ++i) {
      bytes += storage.reads[i].size;
    }
    BN_FUZZ_CHECK(storage.reads.size() - mark <= 2 && bytes <= 8192,
                  "one call of the reader asked the file for more than a page's worth");
  }

  // Runs a piece of SegmentReader's work to its end, in at most `most` steps.
  SegmentStatus Steps(SegmentStatus begun, std::size_t most) {
    if (begun != SegmentStatus::kOk) {
      return begun;
    }
    std::size_t steps = 0;
    for (bool more = true; more; ++steps) {
      const std::size_t mark = storage.reads.size();
      more = reader.Step();
      HoldReads(mark);
      BN_FUZZ_CHECK(steps < most, "a piece of the reader's work took more steps than it may");
    }
    BN_FUZZ_CHECK(!reader.Step(), "a piece of work that was over went on");
    return reader.Status();
  }

  // Reads the next block to its end. Returns kEnd if there is none.
  SegmentStatus ReadBlock(Block& block, std::size_t& calls) {
    block = Block{};
    SegmentBlock head;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      const std::size_t mark = storage.reads.size();
      status = reader.ReadBlock(head);
      HoldReads(mark);
      BN_FUZZ_CHECK(++calls <= mostCalls, "going from block to block does not end");
    }
    if (status != SegmentStatus::kOk) {
      return status;
    }
    BN_FUZZ_CHECK(head.kind != 0 && head.kind < bn::epub::kSegmentIndexPage && head.offset < directoryOffset,
                  "a block of no kind, or that begins in the directory");
    block.kind = head.kind;
    block.level = head.level;
    block.style = head.style;
    block.before = head.charactersBefore;
    block.offset = head.offset;
    std::string_view text;  // The text item before this call, still in the reader's page.
    std::string kept;
    for (;;) {
      SegmentItem item;
      bool ends = false;
      std::size_t mark = storage.reads.size();
      const SegmentStatus peeked = reader.PeekEnd(ends);
      HoldReads(mark);
      BN_FUZZ_CHECK(text == kept, "looking for the block's end changed the text item before it");
      mark = storage.reads.size();
      status = reader.NextItem(item);
      HoldReads(mark);
      const bool ended = status == SegmentStatus::kOk && item.kind == ItemKind::kEnd && !item.carriedOn;
      BN_FUZZ_CHECK(peeked != SegmentStatus::kOk
                        ? !ends && status != SegmentStatus::kOk && status != SegmentStatus::kMore
                        : (ends ? ended || status == SegmentStatus::kDamaged : !ended),
                    "looking for the block's end disagreed with reading it");
      text = status == SegmentStatus::kOk && item.kind == ItemKind::kText ? item.text : std::string_view{};
      kept = text;
      BN_FUZZ_CHECK(++calls <= mostCalls, "the items of a block do not end");
      if (status == SegmentStatus::kMore) {
        continue;
      }
      if (status != SegmentStatus::kOk) {
        return status;
      }
      BN_FUZZ_CHECK(item.text.size() <= bn::epub::kSegmentMostItem, "an item longer than an item may be");
      switch (item.kind) {
        case ItemKind::kEnd:
          BN_FUZZ_CHECK(item.characters <= bn::epub::kSegmentMostBlockCharacters,
                        "a block of more characters than a block may have");
          block.characters = item.characters;
          block.carriedOn = item.carriedOn;
          return SegmentStatus::kOk;
        case ItemKind::kText:
          longestText = std::max(longestText, item.text.size());
          block.wholeText = block.wholeText && bn::fuzz::IsWholeCharacters(item.text);
          if (!block.items.empty() && block.items.back().kind == ItemKind::kText) {
            block.items.back().text += item.text;
          } else {
            block.items.push_back(ItemOf(ItemKind::kText, std::string(item.text)));
          }
          break;
        case ItemKind::kStyle: {
          BN_FUZZ_CHECK(item.style.language <= reader.Languages() && item.style.familyClass <= 7,
                        "a style of a language the chapter has not, or of no class");
          Item read = ItemOf(ItemKind::kStyle);
          read.run = item.style;
          block.items.push_back(read);
          break;
        }
        case ItemKind::kLinkStart: {
          BN_FUZZ_CHECK(item.text.size() <= bn::epub::kSegmentMostName && item.link <= LinkKind::kBacklink,
                        "a link's name longer than a name, or a link of no kind");
          Item read = ItemOf(ItemKind::kLinkStart, std::string(item.text));
          read.link = item.link;
          read.chapter = item.chapter;
          block.items.push_back(read);
          break;
        }
        case ItemKind::kLinkEnd:
          block.items.push_back(ItemOf(ItemKind::kLinkEnd));
          break;
        case ItemKind::kPicture: {
          BN_FUZZ_CHECK(item.text.size() <= bn::epub::kSegmentMostName, "a picture's text longer than a name");
          Item read = ItemOf(ItemKind::kPicture, std::string(item.text));
          read.picture = item.picture;
          read.bits = item.pictureBits;
          read.width = item.width;
          read.height = item.height;
          block.items.push_back(read);
          break;
        }
      }
    }
  }

  FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> buffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file{buffer};
  SegmentReader reader{page};
  std::uint32_t directoryOffset = 0;
  std::size_t mostCalls = 0;
  std::size_t longestText = 0;
};

// The steps that a piece of SegmentReader's work may take.
constexpr std::size_t kStepsToFindBlock = 2;
constexpr std::size_t kStepsToFindSource = 20;
std::size_t StepsToFindAnchor(const SegmentReader& reader) { return (2 * reader.AnchorPages()) + 2; }

StyleLength LengthFrom(std::uint32_t seed) {
  return {.em = static_cast<std::int16_t>(seed * 7U),
          .px = static_cast<std::int16_t>(seed * 13U),
          .percent = static_cast<std::int16_t>(seed * 29U)};
}

// A style with the fields that `mask` selects, each with a value derived
// from `seed`.
BlockStyle StyleFrom(std::uint32_t mask, std::uint32_t seed) {
  BlockStyle style;
  style.has = static_cast<std::uint16_t>(mask & bn::epub::kBlockFields);
  style.fromBook = static_cast<std::uint16_t>((seed * 2654435761U) >> 16U);
  const auto has = [&style](std::uint16_t field) { return (style.has & field) != 0; };
  style.align = has(bn::epub::kBlockAlign) ? static_cast<std::uint8_t>(seed % 6U) : std::uint8_t{0};
  style.direction = has(bn::epub::kBlockDirection) ? static_cast<std::uint8_t>(seed % 2U) : std::uint8_t{0};
  style.size = has(bn::epub::kBlockSize) ? static_cast<std::uint16_t>(seed * 3U) : std::uint16_t{1000};
  if (has(bn::epub::kBlockLineHeight)) {
    style.lineMultiple = static_cast<std::uint16_t>(seed * 5U);
    style.lineHeight = LengthFrom(seed + 1);
  }
  style.indent = has(bn::epub::kBlockIndent) ? LengthFrom(seed + 2) : StyleLength{};
  style.marginLeft = has(bn::epub::kBlockMarginLeft) ? LengthFrom(seed + 3) : StyleLength{};
  style.marginRight = has(bn::epub::kBlockMarginRight) ? LengthFrom(seed + 4) : StyleLength{};
  style.spaceBefore = has(bn::epub::kBlockSpaceBefore) ? LengthFrom(seed + 5) : StyleLength{};
  style.spaceAfter = has(bn::epub::kBlockSpaceAfter) ? LengthFrom(seed + 6) : StyleLength{};
  style.breaking = has(bn::epub::kBlockBreaking) ? static_cast<std::uint16_t>(seed * 11U) : std::uint16_t{0};
  if (has(bn::epub::kBlockDepths)) {
    style.quoteDepth = static_cast<std::uint8_t>(seed);
    style.listDepth = static_cast<std::uint8_t>(seed >> 3U);
  }
  if (has(bn::epub::kBlockMarker)) {
    // A marker is below 64, and the format keeps no more.
    style.marker = static_cast<std::uint8_t>((seed >> 1U) % 64U);
    style.markerNumber = seed * 40503U;
    style.outerMarkers = static_cast<std::uint8_t>((seed >> 7U) % (bn::epub::kMostOuterMarkers + 1));
    for (std::size_t i = 0; i < style.outerMarkers; ++i) {
      bn::epub::OuterMarker& outer = style.outer.at(i);
      outer.marker = static_cast<std::uint8_t>((seed + i) % 10U);
      outer.number = seed * static_cast<std::uint32_t>(i + 3);
      outer.offset = LengthFrom(seed + 9 + static_cast<std::uint32_t>(i));
    }
  }
  if (has(bn::epub::kBlockTable)) {
    style.table = static_cast<std::uint16_t>(seed);
    style.row = static_cast<std::uint16_t>(seed * 17U);
    style.column = static_cast<std::uint16_t>(seed * 19U);
    style.rowSpan = static_cast<std::uint8_t>(seed >> 2U);
    style.columnSpan = static_cast<std::uint8_t>(seed >> 4U);
    style.tableBits = static_cast<std::uint8_t>(seed & 1U);
    style.tableDepth = static_cast<std::uint8_t>(seed >> 5U);
  }
  style.width = has(bn::epub::kBlockWidth) ? LengthFrom(seed + 7) : StyleLength{};
  style.height = has(bn::epub::kBlockHeight) ? LengthFrom(seed + 8) : StyleLength{};
  if (has(bn::epub::kBlockTableStart)) {
    style.rowStart = static_cast<std::uint16_t>(seed * 23U);
    style.tableStart = static_cast<std::uint16_t>(seed * 31U);
    style.tableColumns = static_cast<std::uint8_t>(seed * 37U);
  }
  return style;
}

// Whether the style records both a cell and where its table begins: only
// such blocks make a table whose columns the writer measures.
bool IsInTable(const BlockStyle& style) {
  return (style.has & bn::epub::kBlockTable) != 0 && (style.has & bn::epub::kBlockTableStart) != 0;
}

// Puts a block of a table in the cell that `cell` describes. Values derived
// from the style's seed almost never make two columns of one table.
void PutInCell(BlockStyle& style, std::uint8_t cell) {
  style.column = cell & 31U;
  style.columnSpan = (cell & 32U) != 0 ? 2 : 1;
  style.tableDepth = (cell & 64U) != 0 ? 2 : 1;
  style.tableStart = (cell & 128U) != 0 ? std::uint16_t{0} : std::max<std::uint16_t>(style.tableStart, 1);
}

// The tables of a chapter that have a columns page, by the rules in
// epub/segment.h, measured over the whole chapter at once: the writer
// measures each piece of text as the target passes it.
std::vector<Table> TablesOf(const std::vector<Block>& blocks) {
  std::vector<Table> tables;
  Table open;
  bool isOpen = false;
  const auto close = [&tables, &open, &isOpen] {
    if (isOpen && open.columns.size() >= 2) {
      tables.push_back(open);
    }
    isOpen = false;
  };
  for (std::size_t i = 0; i < blocks.size(); ++i) {
    const Block& block = blocks[i];
    const bool begins = IsInTable(block.style) && block.style.tableStart == 0;
    if (begins || !IsInTable(block.style)) {
      close();
    }
    if (begins) {
      isOpen = true;
      open = {.first = static_cast<std::uint32_t>(i), .columns = {}};
    }
    if (!isOpen || block.style.tableDepth != 1 || block.style.columnSpan > 1) {
      continue;
    }
    // The block's characters, a picture as one that is not a space, and the
    // longest run of them with no space.
    std::string characters;
    for (const Item& item : block.items) {
      if (item.kind == ItemKind::kPicture) {
        characters += 'x';
      } else if (item.kind == ItemKind::kText) {
        std::ranges::copy_if(item.text, std::back_inserter(characters),
                             [](char byte) { return (static_cast<std::uint8_t>(byte) & 0xC0U) != 0x80U; });
      }
    }
    std::size_t longest = 0;
    for (std::size_t from = 0; from <= characters.size();) {
      const std::size_t space = std::min(characters.find_first_of(" \t\r\n", from), characters.size());
      longest = std::max(longest, space - from);
      from = space + 1;
    }
    const std::size_t place = std::min<std::size_t>(block.style.column, bn::epub::kSegmentTableColumns - 1);
    open.columns.resize(std::max(open.columns.size(), place + 1));
    SegmentColumn& column = open.columns[place];
    column.word = std::max(column.word, static_cast<std::uint16_t>(longest));
    column.line = std::max(column.line, static_cast<std::uint16_t>(characters.size()));
  }
  close();
  return tables;
}

std::string TextOf(std::span<const std::uint8_t> bytes) { return {bytes.begin(), bytes.end()}; }

// Text of `bytes` bytes, in characters of one to four bytes.
std::string MadeText(std::size_t bytes, std::uint32_t seed) {
  static const std::array<std::string_view, 5> kLetters = {"a", " ", "\xC3\xA9", "\xE6\xBC\xA2", "\xF0\x9F\x98\x80"};
  std::string text;
  while (text.size() < bytes) {
    seed = (seed * 1664525U) + 1013904223U;
    const std::string_view letter = kLetters.at((seed >> 24U) % kLetters.size());
    if (text.size() + letter.size() > bytes) {
      text += 'x';
    } else {
      text += letter;
    }
  }
  return text;
}

// Passes the writer what the input describes, and records what it passed.
class Giver {
 public:
  Giver(SegmentWriter& writer, FakeStorage& storage, Chapter& chapter)
      : writer_(writer), storage_(storage), chapter_(chapter) {}

  // Checks that the call just made wrote only what a call may write: at
  // most `most` pages, each whole and starting where the last one ended.
  void Held(SegmentStatus status, std::size_t most) {
    BN_FUZZ_CHECK(status == SegmentStatus::kOk, "a call of the writer that was in turn did not end kOk");
    BN_FUZZ_CHECK(storage_.written.size() - pages_ <= most, "one call of the writer wrote more pages than it may");
    for (; pages_ < storage_.written.size(); ++pages_) {
      BN_FUZZ_CHECK(
          storage_.written[pages_].offset == pages_ * 4096 && (storage_.written[pages_].size == 4096 || last_),
          "a write that is not a whole page, where the last one ended");
    }
  }

  void BeginBlock(std::uint8_t kind, std::uint8_t level, const BlockStyle& style, std::uint32_t step) {
    EndBlock();
    if (chapter_.blocks.size() >= kMostBlocks) {
      return;
    }
    source_ += step;
    Held(writer_.BeginBlock(static_cast<SegmentBlockKind>(kind), level, style, source_), 2);
    Block block;
    block.kind = kind;
    block.level = level;
    block.style = style;
    block.style.fromBook &= style.has;
    block.source = source_;
    block.before = chapter_.characters;
    chapter_.blocks.push_back(block);
    inBlock_ = true;
  }

  void Text(std::string text) {
    if (!inBlock_ || text.empty() || chapter_.characters + chapter_.blocks.back().characters > kMostCharacters) {
      return;
    }
    // No more than a block may hold, which may cut a character in two.
    text.resize(
        std::min<std::size_t>(text.size(), bn::epub::kSegmentMostBlockCharacters - chapter_.blocks.back().characters));
    if (text.empty()) {
      return;
    }
    Held(writer_.Text(text), 2);
    Block& block = chapter_.blocks.back();
    block.wholeText = block.wholeText && bn::fuzz::IsWholeCharacters(text);
    if (!block.items.empty() && block.items.back().kind == ItemKind::kText) {
      block.items.back().text += text;
    } else {
      block.items.push_back(ItemOf(ItemKind::kText, text));
    }
    block.characters += static_cast<std::uint32_t>(text.size());
  }

  void Style(const RunStyle& run) {
    if (!inBlock_) {
      return;
    }
    Held(writer_.Style(run), 2);
    Item item = ItemOf(ItemKind::kStyle);
    item.run = run;
    chapter_.blocks.back().items.push_back(item);
  }

  void LinkStart(LinkKind kind, std::uint16_t chapter, const std::string& fragment) {
    if (!inBlock_ || linkOpen_) {
      return;
    }
    Held(writer_.LinkStart(kind, chapter, fragment), 2);
    Item item = ItemOf(ItemKind::kLinkStart, fragment);
    item.link = kind;
    item.chapter = chapter;
    chapter_.blocks.back().items.push_back(item);
    linkOpen_ = true;
  }

  void LinkEnd() {
    if (!inBlock_ || !linkOpen_) {
      return;
    }
    Held(writer_.LinkEnd(), 2);
    chapter_.blocks.back().items.push_back(ItemOf(ItemKind::kLinkEnd));
    linkOpen_ = false;
  }

  void Picture(std::uint16_t number, std::uint16_t bits, const std::string& alt) {
    if (!inBlock_ || chapter_.blocks.back().characters >= bn::epub::kSegmentMostBlockCharacters) {
      return;
    }
    Item item = ItemOf(ItemKind::kPicture, alt);
    item.picture = number;
    item.bits = bits;
    item.width = LengthFrom(number);
    item.height = LengthFrom(bits + 1U);
    Held(writer_.Picture(number, bits, item.width, item.height, alt), 2);
    Block& block = chapter_.blocks.back();
    block.items.push_back(item);
    ++block.characters;
    if (number != bn::epub::kSegmentNoPicture) {
      if (chapter_.pictures.size() < bn::epub::kSegmentPictures || chapter_.pictures.contains(number)) {
        chapter_.pictures.emplace(number, false);
      } else {
        ++chapter_.leftOut;
      }
    }
  }

  void Anchor(const std::string& name) {
    if (ids_ == kMostIds) {
      return;
    }
    ++ids_;
    Held(writer_.Anchor(name), 2);
    if (name.empty()) {
      return;
    }
    // An id takes its name's bytes and seven more in an anchor page. It
    // begins a page where the last one has no room for it, and the writer
    // leaves it out where that would be a page too many. (No chapter that the
    // target writes has a block past the last that is indexed.)
    const std::size_t bytes = name.size() + 7;
    if (anchorFill_ + bytes > 4096) {
      if (anchorPages_ == bn::epub::kSegmentAnchorPages) {
        ++chapter_.leftOut;
        return;
      }
      ++anchorPages_;
      anchorFill_ = 0;
    }
    anchorFill_ += bytes;
    chapter_.anchors.push_back(
        {.name = name,
         .block = static_cast<std::uint32_t>(inBlock_ ? chapter_.blocks.size() - 1 : chapter_.blocks.size()),
         .into = inBlock_ ? chapter_.blocks.back().characters : 0});
  }

  void EndBlock() {
    if (!inBlock_) {
      return;
    }
    LinkEnd();
    // The target marks some blocks as continued in the next block, which to
    // the segment is only a bit of the block's end.
    Block& block = chapter_.blocks.back();
    block.carriedOn = (block.source % 3U) == 0;
    Held(writer_.EndBlock(block.carriedOn), 2);
    block.characters = std::max<std::uint32_t>(block.characters, 1);
    chapter_.characters += block.characters;
    inBlock_ = false;
  }

  // Runs one of the pieces of work at the end, and checks that each step
  // writes at most one page. Only the last piece's last write may be
  // shorter than a page.
  void Steps(SegmentStatus begun, bool last) {
    last_ = last;
    Held(begun, 1);
    for (bool more = true; more;) {
      more = writer_.Step();
      Held(writer_.Status(), 1);
    }
  }

 private:
  SegmentWriter& writer_;
  FakeStorage& storage_;
  Chapter& chapter_;
  bool inBlock_ = false;
  bool linkOpen_ = false;
  bool last_ = false;
  std::uint32_t source_ = 0;
  std::size_t pages_ = 0;
  std::size_t anchorPages_ = 1;  // With the page that the writer is filling.
  std::size_t anchorFill_ = 0;
  std::size_t ids_ = 0;
};

// Writes the chapter the input describes. Returns its record.
BundleChapter WriteChapter(bn::fuzz::Input& input, unsigned languages, Card& card, Chapter& chapter) {
  std::vector<std::uint8_t> memory(bn::epub::kSegmentWriterBytes, 0xEE);
  std::vector<std::uint8_t> characters(bn::epub::kCharacterSetBytes, 0xEE);
  SegmentWriter writer(memory,
                       chapter.keepsCharacters ? std::span<std::uint8_t>(characters) : std::span<std::uint8_t>());
  card.Open(OpenMode::kCreate);
  BN_FUZZ_CHECK(writer.Begin(card.file, 0) == SegmentStatus::kOk, "a segment could not be begun");
  for (unsigned i = 0; i < languages; ++i) {
    // The writer leaves out languages beyond the chapter's room, and assigns
    // a language passed twice the same number.
    const std::string tag = "l" + std::to_string(i % 17U);
    const std::uint8_t number = writer.Language(tag);
    const bool kept = i % 17U < bn::epub::kSegmentLanguages;
    BN_FUZZ_CHECK(number == (kept ? (i % 17U) + 1U : 0U), "a language was given a number that is not its own");
    chapter.leftOut += kept ? 0U : 1U;
  }
  chapter.languages = std::min<std::size_t>(languages, bn::epub::kSegmentLanguages);
  Giver giver(writer, card.storage, chapter);
  std::uint32_t seed = 1;
  for (;;) {
    const std::span<const std::uint8_t> what = input.Take(1);
    if (what.empty()) {
      break;
    }
    seed = (seed * 1664525U) + what[0];
    switch (what[0] & 0x0FU) {
      case 0:
      case 1: {
        const std::uint8_t kind = static_cast<std::uint8_t>(1U + (what[0] >> 4U) % 6U);
        BlockStyle style = StyleFrom(input.Number16(), seed);
        const std::uint8_t step = input.Byte();
        if (IsInTable(style)) {
          PutInCell(style, input.Byte());
        }
        giver.BeginBlock(kind, kind == 2 ? static_cast<std::uint8_t>(1U + seed % 6U) : std::uint8_t{0}, style, step);
        break;
      }
      case 2:
        giver.Text(TextOf(input.Take(input.Byte())));
        break;
      case 3:
        giver.Text(MadeText(input.Number16() % (bn::epub::kSegmentMostText + 1), seed));
        break;
      case 4: {
        RunStyle run;
        run.bits = static_cast<std::uint16_t>(input.Number16());
        run.fromBook = static_cast<std::uint16_t>(seed);
        run.familyClass = static_cast<std::uint8_t>((what[0] >> 4U) % 8U);
        run.familyFromBook = (seed & 1U) != 0;
        run.language = static_cast<std::uint8_t>(input.Byte() % (chapter.languages + 1));
        run.size = static_cast<std::uint16_t>(seed >> 8U);
        run.letterSpacing = static_cast<std::int16_t>(static_cast<std::uint16_t>(seed >> 16U));
        giver.Style(run);
        break;
      }
      case 5: {
        const auto chapterNumber = static_cast<std::uint16_t>(input.Number16());
        giver.LinkStart(static_cast<LinkKind>((what[0] >> 4U) % 5U), chapterNumber, TextOf(input.Take(input.Byte())));
        break;
      }
      case 6:
        giver.LinkEnd();
        break;
      case 7: {
        const auto number = static_cast<std::uint16_t>(input.Number16());
        giver.Picture(number, static_cast<std::uint16_t>(what[0] >> 4U), TextOf(input.Take(input.Byte())));
        break;
      }
      case 8:
      case 9:
        giver.Anchor(TextOf(input.Take(input.Byte())));
        break;
      case 10:
        giver.EndBlock();
        break;
      case 11: {
        // A run of small blocks, each with a word and some with an id.
        const std::uint32_t count = input.Number16() % 700U;
        for (std::uint32_t i = 0; i < count && chapter.blocks.size() < kMostBlocks; ++i) {
          giver.BeginBlock(1, 0, BlockStyle{}, i % 3U);
          giver.Text(std::to_string(i));
          if (i % 50U == 7U) {
            giver.Anchor("run-" + std::to_string(i));
          }
        }
        break;
      }
      case 12: {
        // A run of ids, with names of the same length but for the shortest.
        const std::uint32_t count = input.Byte();
        const std::size_t length = input.Byte();
        for (std::uint32_t i = 0; i < count; ++i) {
          std::string name = std::to_string(i);
          name.resize(std::max(name.size(), length), 'n');
          giver.Anchor(name);
        }
        break;
      }
      default:
        break;
    }
  }
  giver.EndBlock();
  chapter.tables = TablesOf(chapter.blocks);
  if (chapter.tables.size() > bn::epub::kSegmentTables) {
    chapter.leftOut += static_cast<std::uint32_t>(chapter.tables.size() - bn::epub::kSegmentTables);
    chapter.tables.resize(bn::epub::kSegmentTables);
  }
  giver.Steps(writer.BeginEndBlocks(), false);
  BN_FUZZ_CHECK(writer.Pictures() == chapter.pictures.size(), "not as many pictures as were shown");
  std::size_t place = 0;
  for (auto& [number, sized] : chapter.pictures) {
    BN_FUZZ_CHECK(writer.PictureNumber(place) == number, "the pictures are not in the order of their numbers");
    sized = number % 2U == 0;
    if (sized) {
      BN_FUZZ_CHECK(writer.SetPictureSize(place, static_cast<std::uint16_t>(number + 1U),
                                          static_cast<std::uint16_t>(number + 2U)) == SegmentStatus::kOk,
                    "a picture's size was not taken");
    }
    ++place;
  }
  giver.Steps(writer.BeginFinish(ChapterState::kWhole, 0, 123456), true);
  const BundleChapter record = writer.Chapter();
  card.file.Close();
  BN_FUZZ_CHECK(record.blocks == chapter.blocks.size() && record.characters == chapter.characters,
                "the record does not say how many blocks and characters were given");
  BN_FUZZ_CHECK(record.leftOut == std::min<std::uint32_t>(chapter.leftOut, 65535),
                "the record's count of what was left out");
  BN_FUZZ_CHECK(record.segmentOffset == 0 && record.segmentBytes == card.storage.Contents(kPath).size() &&
                    std::uint64_t{record.directoryOffset} + record.directoryBytes == record.segmentBytes,
                "the record does not say where the segment and its directory are");
  return record;
}

// Reads everything in a segment and compares it with what the target
// passed. Returns true if everything is there, and false if a query ended
// in a status other than kOk. A query that returns something other than
// what the target passed stops the program.
bool ReadsAsWritten(Card& card, const BundleChapter& record, const Chapter& chapter, bool changed) {
  card.Open(OpenMode::kRead);
  card.directoryOffset = record.directoryOffset;
  card.mostCalls = (record.segmentBytes / 4) + 16;
  SegmentReader& reader = card.reader;
  if (card.Steps(reader.BeginOpen(card.file, record), 4) != SegmentStatus::kOk) {
    return false;
  }
  BN_FUZZ_CHECK(reader.Blocks() == chapter.blocks.size() && reader.Characters() == chapter.characters &&
                    reader.SourceBytes() == 123456 && reader.Languages() == chapter.languages,
                "the directory was taken and says something else");
  for (std::size_t i = 1; i <= chapter.languages; ++i) {
    BN_FUZZ_CHECK(reader.Language(i) == "l" + std::to_string(i - 1), "a language's tag is not the one given");
  }
  if (reader.SeekStart() != SegmentStatus::kOk) {
    return false;
  }
  std::size_t calls = 0;
  std::vector<std::uint32_t> offsets;
  for (const Block& given : chapter.blocks) {
    Block read;
    if (card.ReadBlock(read, calls) != SegmentStatus::kOk) {
      return false;
    }
    BN_FUZZ_CHECK(read.kind == given.kind && read.level == given.level && read.style == given.style &&
                      read.before == given.before && read.characters == given.characters &&
                      read.carriedOn == given.carriedOn && read.items == given.items,
                  "a block was read, and is not what was given");
    BN_FUZZ_CHECK(changed || !given.wholeText || read.wholeText,
                  "text that was whole characters was cut part way through one");
    offsets.push_back(read.offset);
  }
  Block none;
  if (card.ReadBlock(none, calls) != SegmentStatus::kEnd) {
    return false;
  }
  BN_FUZZ_CHECK(changed || card.longestText <= 1020, "the writer made a text item of more than a kilobyte");

  // The characters of the text that the target passed: all of them, where
  // every row had room, and otherwise those of as many rows as there is
  // room for, and no others. The writer receives whole characters at each
  // call. Where a block's text was cut inside a character, what the writer
  // kept differs from the characters of the joined text, and the target
  // checks only the limits.
  std::set<std::uint32_t> written;
  bool whole = true;
  for (const Block& block : chapter.blocks) {
    whole = whole && block.wholeText;
    for (const Item& item : block.items) {
      for (std::size_t at = 0; item.kind == ItemKind::kText && at < item.text.size();) {
        const bn::core::Character character = bn::core::CharacterAt(item.text, at);
        at += character.bytes;
        if (character.good) {
          written.insert(character.codePoint);
        }
      }
    }
  }
  std::array<std::uint8_t, bn::epub::kCharacterRowBits> memory{};
  if (card.Steps(reader.BeginReadCharacters(), 2) != SegmentStatus::kOk) {
    return false;
  }
  std::uint32_t row = 0;
  std::span<const std::uint8_t, bn::epub::kCharacterRowBits> bits =
      std::span(memory).first<bn::epub::kCharacterRowBits>();
  std::set<std::uint32_t> kept;
  for (std::size_t i = 0; reader.CharacterRowAt(i, row, bits); ++i) {
    for (std::uint32_t n = 0; n < 256; ++n) {
      if (((std::uint32_t{bits[n / 8]} >> (n % 8)) & 1U) != 0) {
        kept.insert((row << 8U) + n);
      }
    }
  }
  BN_FUZZ_CHECK(changed || !whole || !chapter.keepsCharacters ||
                    (reader.CharactersWhole() ? kept == written
                                              : reader.CharacterRows() == bn::epub::kCharacterSetRows &&
                                                    std::ranges::includes(written, kept)),
                "the page of characters is not the characters of the text that was given");
  // Where the writer had no memory to keep them in: no rows, and the
  // directory records that they were not kept where the text had any.
  BN_FUZZ_CHECK(changed || !whole || chapter.keepsCharacters ||
                    (reader.CharacterRows() == 0 && reader.CharactersKept() == written.empty()),
                "a writer given nothing to keep characters in kept some, or did not say it had not");

  // Places: some blocks by their numbers, their characters and where they
  // began; the chapter's end; and a block that does not exist.
  const std::size_t blocks = chapter.blocks.size();
  for (std::size_t block = 0; block < blocks; block += 1 + (blocks / 7)) {
    const Block& given = chapter.blocks[block];
    const auto expectPlace = [&](std::size_t wanted, const char* what) {
      const SegmentPlace& place = reader.Place();
      const Block& at = chapter.blocks[wanted];
      BN_FUZZ_CHECK(place.found && !place.atEnd && place.block == wanted && place.offset == offsets[wanted] &&
                        place.charactersBefore == at.before && place.source == at.source && place.kind == at.kind &&
                        place.breaking == ((at.style.has & bn::epub::kBlockBreaking) != 0 ? at.style.breaking : 0U),
                    what);
    };
    if (card.Steps(reader.BeginFindBlock(static_cast<std::uint32_t>(block)), kStepsToFindBlock) != SegmentStatus::kOk) {
      return false;
    }
    expectPlace(block, "a block looked for by its number was found somewhere else");
    // The blocks beside it, from the index page that the lookup read:
    // SegmentReader returns them if they are on that page, as a lookup
    // would find them.
    for (const std::size_t other :
         {block + 1, block == 0 ? block : block - 1, block + bn::epub::kSegmentBlocksInPage}) {
      SegmentPlace near;
      const bool inHand = reader.PlaceInHand(static_cast<std::uint32_t>(other), near);
      const bool ofThePage =
          other < blocks && other / bn::epub::kSegmentBlocksInPage == block / bn::epub::kSegmentBlocksInPage;
      BN_FUZZ_CHECK(inHand == ofThePage, "the index page in hand gave a block it has not, or kept back one it has");
      if (inHand) {
        const Block& at = chapter.blocks[other];
        BN_FUZZ_CHECK(near.found && !near.atEnd && near.block == other && near.offset == offsets[other] &&
                          near.charactersBefore == at.before && near.source == at.source && near.kind == at.kind,
                      "the index page in hand gave a block somewhere else than looking for it does");
      }
    }
    // SegmentReader holds no block of that page once it has read anything
    // else, here the head of the block that was found.
    if (reader.Seek(reader.Place()) == SegmentStatus::kOk) {
      SegmentBlock head;
      SegmentStatus read = SegmentStatus::kMore;
      for (int tries = 0; read == SegmentStatus::kMore && tries < 600; ++tries) {
        read = reader.ReadBlock(head);
      }
      SegmentPlace gone;
      BN_FUZZ_CHECK(!reader.PlaceInHand(static_cast<std::uint32_t>(block), gone),
                    "the index page was still given as in hand after a block's head was read");
    }
    const std::uint32_t into = given.characters / 2;
    if (card.Steps(reader.BeginFindCharacters(given.before + into), kStepsToFindBlock) != SegmentStatus::kOk) {
      return false;
    }
    expectPlace(block, "a block looked for by its characters was found somewhere else");
    BN_FUZZ_CHECK(reader.Place().into == into, "not as far into the block as the characters asked for");
    std::size_t last = block;
    while (last + 1 < blocks && chapter.blocks[last + 1].source == given.source) {
      ++last;
    }
    if (card.Steps(reader.BeginFindSource(given.source), kStepsToFindSource) != SegmentStatus::kOk) {
      return false;
    }
    expectPlace(last, "the last block that began at a place in the source was not the one found");
  }
  // The first block of each index page, on which the search for a place in
  // the source depends.
  for (std::size_t block = 256; block < blocks; block += 256) {
    std::size_t last = block;
    while (last + 1 < blocks && chapter.blocks[last + 1].source == chapter.blocks[block].source) {
      ++last;
    }
    if (card.Steps(reader.BeginFindSource(chapter.blocks[block].source), kStepsToFindSource) != SegmentStatus::kOk) {
      return false;
    }
    BN_FUZZ_CHECK(reader.Place().found && reader.Place().block == last,
                  "the last block that began where a page's first did was not the one found");
  }
  if (card.Steps(reader.BeginFindCharacters(chapter.characters), kStepsToFindBlock) != SegmentStatus::kOk ||
      card.Steps(reader.BeginFindBlock(static_cast<std::uint32_t>(blocks)), kStepsToFindBlock) != SegmentStatus::kOk) {
    return false;
  }
  BN_FUZZ_CHECK(!reader.Place().found, "a block the chapter does not have was found");

  // The ids: each page read in turn, and a few looked up by name.
  std::size_t met = 0;
  for (std::size_t page = 0; page < reader.AnchorPages(); ++page) {
    if (card.Steps(reader.BeginReadAnchors(page), 2) != SegmentStatus::kOk) {
      return false;
    }
    SegmentAnchor anchor;
    while (reader.NextAnchor(anchor)) {
      BN_FUZZ_CHECK(met < chapter.anchors.size() && anchor.name == chapter.anchors[met].name &&
                        anchor.block == chapter.anchors[met].block && anchor.into == chapter.anchors[met].into,
                    "an id of a page is not the next that was given");
      ++met;
    }
  }
  BN_FUZZ_CHECK(met == chapter.anchors.size(), "not as many ids in the pages as were given");
  for (std::size_t i = 0; i < chapter.anchors.size(); i += 1 + (chapter.anchors.size() / 5)) {
    const std::string& name = chapter.anchors[i].name;
    if (card.Steps(reader.BeginFindAnchor(name), StepsToFindAnchor(reader)) != SegmentStatus::kOk) {
      return false;
    }
    // The first of that name.
    const auto first = std::find_if(chapter.anchors.begin(), chapter.anchors.end(),
                                    [&name](const Anchor& anchor) { return anchor.name == name; });
    const SegmentPlace& place = reader.Place();
    BN_FUZZ_CHECK(place.found && place.block == first->block && (place.atEnd || place.into == first->into) &&
                      place.atEnd == (first->block == blocks),
                  "an id was found at another place than the first of its name");
  }

  // The pictures.
  std::size_t place = 0;
  BN_FUZZ_CHECK(reader.Pictures() == chapter.pictures.size(), "the directory was taken and has other pictures");
  for (const auto& [number, sized] : chapter.pictures) {
    const std::size_t mark = card.storage.reads.size();
    const std::expected<std::optional<SegmentPicture>, SegmentStatus> read = reader.ReadPicture(number);
    if (!read) {
      return false;
    }
    card.HoldReads(mark);
    const std::expected<SegmentPicture, SegmentStatus> byPlace = reader.ReadPictureAt(place);
    if (!byPlace) {
      return false;
    }
    const std::optional<SegmentPicture>& picture = *read;
    BN_FUZZ_CHECK(picture && picture->number == number && byPlace->number == number && picture->sized == sized &&
                      picture->width == (sized ? static_cast<std::uint16_t>(number + 1U) : 0U) &&
                      picture->height == (sized ? static_cast<std::uint16_t>(number + 2U) : 0U),
                  "a picture's size is not the one given");
    ++place;
  }

  // The tables' columns.
  BN_FUZZ_CHECK(reader.Tables() == chapter.tables.size(), "the directory was taken and has other tables");
  for (std::size_t i = 0; i < chapter.tables.size(); ++i) {
    const Table& given = chapter.tables[i];
    std::uint32_t first = 0;
    std::array<SegmentColumn, bn::epub::kSegmentTableColumns> columns{};
    std::size_t count = 0;
    const std::size_t mark = card.storage.reads.size();
    if (reader.ReadColumnsAt(i, first, columns, count) != SegmentStatus::kOk) {
      return false;
    }
    card.HoldReads(mark);
    BN_FUZZ_CHECK(first == given.first && std::ranges::equal(std::span(columns).first(count), given.columns),
                  "a table's columns, by its place in the directory, are not those of the blocks given");
    if (card.Steps(reader.BeginReadColumns(given.first), 2) != SegmentStatus::kOk) {
      return false;
    }
    BN_FUZZ_CHECK(std::ranges::equal(reader.Columns(), given.columns),
                  "a table's columns, by its first block, are not those of the blocks given");
    if (i + 1 == chapter.tables.size() || chapter.tables[i + 1].first != given.first + 1) {
      if (card.Steps(reader.BeginReadColumns(given.first + 1), 2) != SegmentStatus::kOk) {
        return false;
      }
      BN_FUZZ_CHECK(reader.Columns().empty(), "a block that begins no table with columns has some");
    }
  }
  card.file.Close();
  return true;
}

void WrittenAndRead(bn::fuzz::Input& input, unsigned choices) {
  const std::uint32_t change = input.Number16();
  Card card;
  Chapter chapter;
  chapter.keepsCharacters = (choices & 32U) == 0;
  const BundleChapter record = WriteChapter(input, ((choices >> 2U) & 7U) * 3U, card, chapter);
  BN_FUZZ_CHECK(ReadsAsWritten(card, record, chapter, false), "a segment that was written does not read back");
  if ((choices & 2U) != 0) {
    Bytes bytes = card.storage.Contents(kPath);
    bytes[(change >> 3U) % bytes.size()] ^= static_cast<std::uint8_t>(1U << (change & 7U));
    Card again;
    again.storage.Put(kPath, bytes);
    static_cast<void>(ReadsAsWritten(again, record, chapter, true));
  }
}

// Corrects the checksums that a directory holds of its pages, at the
// offsets that the format specifies.
void Mend(Bytes& segment, std::size_t directory, bool pages) {
  if (!pages || segment.size() < directory + 24) {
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
  // The page of characters: as many rows as the directory records.
  const std::size_t rows = Get16(segment, directory + 22) & 0x7FFFU;
  if (rows > 0 && at + 8 <= segment.size()) {
    const std::size_t where = Get32(segment, at);
    const std::size_t length = rows * bn::epub::kCharacterRowBytes;
    if (where <= directory && length <= directory - where) {
      Put32(segment, at + 4, bn::core::Crc32(std::span(segment).subspan(where, length)));
    }
  }
}

void AnyBytes(bn::fuzz::Input& input, unsigned choices) {
  const std::size_t directoryBytes = input.Number16();
  const std::uint32_t block = input.Number16();
  const std::uint32_t place = input.Number16();
  const std::span<const std::uint8_t> named = input.Take(input.Byte());
  const std::string name(named.begin(), named.end());
  const std::span<const std::uint8_t> rest = input.Rest();
  Bytes segment(rest.begin(), rest.end());
  BundleChapter record;
  record.state = ChapterState::kWhole;
  record.segmentBytes = static_cast<std::uint32_t>(segment.size());
  record.directoryBytes = static_cast<std::uint32_t>(directoryBytes);
  record.directoryOffset = static_cast<std::uint32_t>(segment.size() - std::min(directoryBytes, segment.size()));
  record.blocks = block;
  record.characters = place;
  if (directoryBytes >= 24 && directoryBytes <= segment.size()) {
    Mend(segment, record.directoryOffset, (choices & 4U) != 0);
    if ((choices & 2U) != 0) {
      record.directoryChecksum = bn::core::Crc32(std::span(segment).subspan(record.directoryOffset));
      record.blocks = Get32(segment, record.directoryOffset + 8U);
      record.characters = Get32(segment, record.directoryOffset + 12U);
    }
  }
  Card card;
  card.storage.Put(kPath, segment);
  card.Open(OpenMode::kRead);
  card.directoryOffset = record.directoryOffset;
  card.mostCalls = (segment.size() / 4) + 16;
  SegmentReader& reader = card.reader;
  const SegmentStatus opened = card.Steps(reader.BeginOpen(card.file, record), 4);
  BN_FUZZ_CHECK(opened == SegmentStatus::kOk || opened == SegmentStatus::kDamaged,
                "opening ended in a status it should not");
  BN_FUZZ_CHECK(reader.IsOpen() == (opened == SegmentStatus::kOk), "a segment is open that did not open, or not");
  if (opened != SegmentStatus::kOk) {
    SegmentBlock head;
    BN_FUZZ_CHECK(reader.ReadBlock(head) == SegmentStatus::kMisused && reader.SeekStart() == SegmentStatus::kMisused,
                  "something was read of a segment that did not open");
    return;
  }
  BN_FUZZ_CHECK(reader.Blocks() == record.blocks && reader.Characters() == record.characters &&
                    reader.IndexPages() <= bn::epub::kSegmentIndexPages &&
                    reader.AnchorPages() <= bn::epub::kSegmentAnchorPages &&
                    reader.Pictures() <= bn::epub::kSegmentPictures &&
                    reader.Languages() <= bn::epub::kSegmentLanguages && reader.Tables() <= bn::epub::kSegmentTables &&
                    reader.CharacterRows() <= bn::epub::kCharacterSetRows &&
                    reader.CharactersKept() == (reader.CharacterRows() > 0 || reader.CharactersWhole()) &&
                    reader.IndexedBlocks() == std::min<std::uint32_t>(reader.Blocks(), 65536),
                "a directory was taken that says what cannot be");
  // The page of characters: rows in the order of their numbers, each a valid
  // row with a character in it, as many as the directory records.
  const SegmentStatus charactersRead = card.Steps(reader.BeginReadCharacters(), 2);
  BN_FUZZ_CHECK(charactersRead == SegmentStatus::kOk || charactersRead == SegmentStatus::kDamaged,
                "reading the page of characters ended in a status it should not");
  if (charactersRead == SegmentStatus::kOk) {
    std::size_t rowsRead = 0;
    std::uint32_t row = 0;
    std::uint32_t last = 0;
    std::array<std::uint8_t, bn::epub::kCharacterRowBits> none{};
    std::span<const std::uint8_t, bn::epub::kCharacterRowBits> bits = none;
    for (; reader.CharacterRowAt(rowsRead, row, bits); ++rowsRead) {
      BN_FUZZ_CHECK(row <= bn::epub::kLastCharacterRow && (rowsRead == 0 || row > last) &&
                        std::ranges::any_of(bits, [](std::uint8_t byte) { return byte != 0; }),
                    "a row of characters was given that cannot be");
      last = row;
    }
    BN_FUZZ_CHECK(rowsRead == reader.CharacterRows(), "not as many rows of characters as the directory says");
  }
  // Each table's columns, by the table's position among the directory's
  // tables and by its first block, and a table looked up by a number that
  // the input specifies. SegmentReader kept the tables' entries when it opened
  // the segment, so beginning reads nothing, and the page takes one step.
  const auto readColumns = [&card, &reader](std::uint32_t table) {
    const std::size_t mark = card.storage.reads.size();
    const SegmentStatus begun = reader.BeginReadColumns(table);
    BN_FUZZ_CHECK(card.storage.reads.size() == mark, "beginning to read a table's columns read the card");
    return card.Steps(begun, 1);
  };
  for (std::size_t i = 0; i < reader.Tables(); ++i) {
    std::uint32_t first = 0;
    std::array<bn::epub::SegmentColumn, bn::epub::kSegmentTableColumns> columns{};
    std::size_t count = 0;
    const SegmentStatus atPlace = reader.ReadColumnsAt(i, first, columns, count);
    BN_FUZZ_CHECK((atPlace == SegmentStatus::kOk || atPlace == SegmentStatus::kDamaged) &&
                      (atPlace != SegmentStatus::kOk || (count >= 2 && count <= bn::epub::kSegmentTableColumns)),
                  "a table's columns page was read as what it cannot be");
    if (atPlace == SegmentStatus::kOk) {
      const SegmentStatus byFirst = readColumns(first);
      BN_FUZZ_CHECK(byFirst == SegmentStatus::kOk || byFirst == SegmentStatus::kDamaged,
                    "a table's columns, looked for by its first block, ended in a status it should not");
    }
  }
  const SegmentStatus looked = readColumns(block);
  BN_FUZZ_CHECK((looked == SegmentStatus::kOk || looked == SegmentStatus::kDamaged) &&
                    reader.Columns().size() <= bn::epub::kSegmentTableColumns,
                "a table's columns, looked for, ended in a status or a count they should not");
  BN_FUZZ_CHECK(
      looked != SegmentStatus::kOk ||
          reader.MayHaveColumns(block) == (!reader.Columns().empty() || reader.Tables() == bn::epub::kSegmentTables),
      "a table may have several columns otherwise than its page and the directory's room say");
  for (std::size_t i = 0; i <= reader.Languages() + 1; ++i) {
    const std::string_view tag = reader.Language(i);
    BN_FUZZ_CHECK(tag.empty() == (i == 0 || i > reader.Languages()) && tag.size() <= bn::epub::kSegmentMostLanguage,
                  "a language's tag is not one a tag may be");
  }
  const auto sound = [](SegmentStatus status) {
    return status == SegmentStatus::kOk || status == SegmentStatus::kDamaged;
  };
  const auto placed = [&reader, &record] {
    const SegmentPlace& found = reader.Place();
    return !found.found || found.atEnd || (found.offset < record.directoryOffset && found.block < reader.Blocks());
  };

  // Every block from the first, to the end or to where it is damaged.
  BN_FUZZ_CHECK(reader.SeekStart() == SegmentStatus::kOk, "the start of an open segment could not be gone to");
  std::size_t calls = 0;
  std::uint32_t read = 0;
  SegmentStatus status = SegmentStatus::kOk;
  while (status == SegmentStatus::kOk) {
    Block got;
    status = card.ReadBlock(got, calls);
    read += status == SegmentStatus::kOk ? 1U : 0U;
  }
  BN_FUZZ_CHECK(status == SegmentStatus::kEnd || status == SegmentStatus::kDamaged,
                "going through the blocks ended in a status it should not");
  BN_FUZZ_CHECK(status != SegmentStatus::kEnd || read == reader.Blocks(),
                "the blocks ended with fewer read than the directory says there are");

  // Looks up places, and reads the block at each place that it finds.
  for (const std::uint32_t asked : {block, block % (reader.IndexedBlocks() + 1U), 0U}) {
    status = card.Steps(reader.BeginFindBlock(asked), kStepsToFindBlock);
    BN_FUZZ_CHECK(sound(status) && (status != SegmentStatus::kOk || placed()), "a block was found where none can be");
    BN_FUZZ_CHECK(status != SegmentStatus::kOk || reader.Place().found == (asked < reader.IndexedBlocks()),
                  "a block was found that is not indexed, or one that is was not");
    if (status == SegmentStatus::kOk && reader.Place().found) {
      BN_FUZZ_CHECK(reader.Seek(reader.Place()) == SegmentStatus::kOk, "a place that was found could not be gone to");
      Block got;
      BN_FUZZ_CHECK(card.ReadBlock(got, calls) != SegmentStatus::kMisused, "a block at a found place");
    }
  }
  // A directory may record the largest count of characters that 32 bits can
  // hold, and one more than that does not fit in 32 bits.
  const auto within = static_cast<std::uint32_t>(place % (std::uint64_t{reader.Characters()} + 1U));
  for (const std::uint32_t asked : {place, within, 0U}) {
    status = card.Steps(reader.BeginFindCharacters(asked), kStepsToFindBlock);
    BN_FUZZ_CHECK(sound(status) && (status != SegmentStatus::kOk || (reader.Place().found && placed())),
                  "a count of characters came to no place, or to one that cannot be");
    status = card.Steps(reader.BeginFindSource(asked), kStepsToFindSource);
    BN_FUZZ_CHECK(sound(status) && (status != SegmentStatus::kOk || placed()), "a place in the source");
  }
  status = card.Steps(reader.BeginFindAnchor(name), StepsToFindAnchor(reader));
  BN_FUZZ_CHECK(sound(status) && (status != SegmentStatus::kOk || placed()), "an id was found where none can be");
  for (std::size_t page = 0; page < reader.AnchorPages(); ++page) {
    status = card.Steps(reader.BeginReadAnchors(page), 2);
    BN_FUZZ_CHECK(sound(status), "an anchor page ended in a status it should not");
    SegmentAnchor anchor;
    std::size_t ids = 0;
    while (status == SegmentStatus::kOk && reader.NextAnchor(anchor)) {
      BN_FUZZ_CHECK(!anchor.name.empty() && anchor.name.size() <= bn::epub::kSegmentMostName &&
                        anchor.block <= reader.Blocks() && ++ids <= 4096 / 8,
                    "an id that is none: no name, or in a block there is not");
    }
  }
  BN_FUZZ_CHECK(reader.BeginReadAnchors(reader.AnchorPages()) == SegmentStatus::kMisused, "a page there is none of");
  for (std::size_t i = 0; i < reader.Pictures(); i += 1 + (reader.Pictures() / 4)) {
    const std::expected<SegmentPicture, SegmentStatus> picture = reader.ReadPictureAt(i);
    BN_FUZZ_CHECK(picture.has_value(), "a picture's entry could not be read");
    const std::size_t mark = card.storage.reads.size();
    BN_FUZZ_CHECK(reader.ReadPicture(picture->number).has_value(), "a picture could not be looked for");
    card.HoldReads(mark);
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  if ((choices & 1U) == 0) {
    WrittenAndRead(input, choices);
  } else {
    AnyBytes(input, choices);
  }
  return 0;
}
