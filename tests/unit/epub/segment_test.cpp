#include "epub/segment.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "book_paths.h"
#include "core/block_file.h"
#include "core/checksum.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "storage_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::BlockStyle;
using bn::epub::Bundle;
using bn::epub::BundleBook;
using bn::epub::BundleChapter;
using bn::epub::BundleFile;
using bn::epub::BundleMaker;
using bn::epub::BundleStatus;
using bn::epub::BundleTable;
using bn::epub::ChapterState;
using bn::epub::ItemKind;
using bn::epub::LinkKind;
using bn::epub::RunStyle;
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
using Bytes = FakeStorage::Bytes;

const char* const kPath = "/book.bundle";

// Read numbers from a file's bytes at the offsets that the format assigns them,
// without any of the code under test.
std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes.at(at) | (std::uint32_t{bytes.at(at + 1)} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }
std::uint32_t Crc(const Bytes& bytes, std::size_t from, std::size_t to) {
  return bn::core::Crc32(std::span(bytes).subspan(from, to - from));
}
std::string Text(const Bytes& bytes, std::size_t from, std::size_t count) {
  return {bytes.begin() + static_cast<std::ptrdiff_t>(from), bytes.begin() + static_cast<std::ptrdiff_t>(from + count)};
}

// A generator that returns the same numbers on every run.
class Random {
 public:
  explicit Random(std::uint32_t seed) : state_(seed) {}
  std::uint32_t Next() {
    state_ = (state_ * 1664525U) + 1013904223U;
    return state_ >> 8U;
  }
  std::uint32_t Below(std::uint32_t limit) { return Next() % limit; }
  bool OneIn(std::uint32_t n) { return Below(n) == 0; }

 private:
  std::uint32_t state_;
};

// Text of about `bytes` bytes, in whole characters of one to four bytes.
std::string Words(Random& random, std::size_t bytes) {
  static const std::array<std::string_view, 12> kPieces = {"the ",
                                                           "quick ",
                                                           "brown ",
                                                           "fox ",
                                                           "caf\xC3\xA9 ",
                                                           "na\xC3\xAFve ",
                                                           "\xE2\x80\x94 ",
                                                           "\xE6\xBC\xA2\xE5\xAD\x97 ",
                                                           "\xF0\x9F\x98\x80 ",
                                                           "jumps ",
                                                           "\xCE\xB1\xCE\xB2\xCE\xB3 ",
                                                           "over "};
  std::string text;
  while (text.size() < bytes) {
    text += kPieces.at(random.Below(static_cast<std::uint32_t>(kPieces.size())));
  }
  return text;
}

// One operation passed to a writer.
struct Op {
  enum class What : std::uint8_t { kBegin, kText, kStyle, kLinkStart, kLinkEnd, kPicture, kEnd, kAnchor };
  What what = What::kText;
  SegmentBlockKind kind = SegmentBlockKind::kParagraph;
  std::uint8_t level = 0;
  BlockStyle style;
  std::uint32_t source = 0;
  std::string text;  // The text; a link's fragment; a picture's alt; an id's name.
  RunStyle run;
  LinkKind link = LinkKind::kInside;
  std::uint16_t chapter = 0;
  std::uint16_t picture = 0;
  std::uint16_t bits = 0;
  StyleLength width;
  StyleLength height;
};

Op Begin(SegmentBlockKind kind, std::uint32_t source, const BlockStyle& style = {}, std::uint8_t level = 0) {
  Op op;
  op.what = Op::What::kBegin;
  op.kind = kind;
  op.level = kind == SegmentBlockKind::kHeading && level == 0 ? std::uint8_t{2} : level;
  op.style = style;
  op.source = source;
  return op;
}
Op TextOp(std::string text) {
  Op op;
  op.what = Op::What::kText;
  op.text = std::move(text);
  return op;
}
Op StyleOp(const RunStyle& run) {
  Op op;
  op.what = Op::What::kStyle;
  op.run = run;
  return op;
}
Op LinkOp(LinkKind kind, std::uint16_t chapter, std::string fragment) {
  Op op;
  op.what = Op::What::kLinkStart;
  op.link = kind;
  op.chapter = chapter;
  op.text = std::move(fragment);
  return op;
}
Op Simple(Op::What what) {
  Op op;
  op.what = what;
  return op;
}
Op PictureOp(std::uint16_t number, std::uint16_t bits, StyleLength width, StyleLength height, std::string alt) {
  Op op;
  op.what = Op::What::kPicture;
  op.picture = number;
  op.bits = bits;
  op.width = width;
  op.height = height;
  op.text = std::move(alt);
  return op;
}
Op AnchorOp(std::string name) {
  Op op;
  op.what = Op::What::kAnchor;
  op.text = std::move(name);
  return op;
}

// What a chapter should hold, computed from what the test passed to the writer,
// without any of the code under test.
struct WantItem {
  ItemKind kind = ItemKind::kText;
  std::string text;
  RunStyle run;
  LinkKind link = LinkKind::kInside;
  std::uint16_t chapter = 0;
  std::uint16_t picture = 0;
  std::uint16_t bits = 0;
  StyleLength width;
  StyleLength height;

  bool operator==(const WantItem&) const = default;
};
struct WantBlock {
  std::uint8_t kind = 0;
  std::uint8_t level = 0;
  BlockStyle style;
  std::uint32_t source = 0;
  std::uint32_t charactersBefore = 0;
  std::uint32_t characters = 0;
  std::vector<WantItem> items;  // Text passed in several pieces is one item here.

  bool operator==(const WantBlock&) const = default;
};
struct WantAnchor {
  std::string name;
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const WantAnchor&) const = default;
};
// A table's columns page: its first block, and each column's longest word
// and longest block.
struct WantTable {
  std::uint32_t first = 0;
  std::vector<SegmentColumn> columns;

  bool operator==(const WantTable&) const = default;
};
struct Want {
  std::vector<WantBlock> blocks;
  std::vector<WantAnchor> anchors;
  std::set<std::uint16_t> pictures;
  std::uint32_t characters = 0;
  std::vector<WantTable> tables;
  std::uint32_t tablesLeftOut = 0;
};

WantItem ItemOf(ItemKind kind, std::string text = {}) {
  WantItem item;
  item.kind = kind;
  item.text = std::move(text);
  return item;
}

// The characters of a chapter's text, decoded here: UTF-8 read strictly, where
// a byte that does not begin a valid character counts as no character.
std::set<std::uint32_t> CharactersOf(const Want& want) {
  std::set<std::uint32_t> characters;
  for (const WantBlock& block : want.blocks) {
    for (const WantItem& item : block.items) {
      if (item.kind != ItemKind::kText) {
        continue;
      }
      const std::string& text = item.text;
      for (std::size_t at = 0; at < text.size();) {
        const auto lead = static_cast<std::uint8_t>(text[at]);
        const std::size_t length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 0;
        std::uint32_t value = length == 1 ? std::uint32_t{lead} : std::uint32_t{lead} & (0x7FU >> length);
        bool good = length != 0 && at + length <= text.size();
        for (std::size_t i = 1; good && i < length; ++i) {
          const auto next = static_cast<std::uint8_t>(text[at + i]);
          good = (next & 0xC0U) == 0x80U;
          value = (value << 6U) | (next & 0x3FU);
        }
        const std::uint32_t least = length == 2 ? 0x80 : length == 3 ? 0x800 : length == 4 ? 0x10000 : 0;
        good = good && value >= least && value <= 0x10FFFF && (value < 0xD800 || value > 0xDFFF);
        if (good) {
          characters.insert(value);
        }
        at += good ? length : 1;
      }
    }
  }
  return characters;
}

// What a set holds, character by character.
std::set<std::uint32_t> Listed(const bn::epub::CharacterSet& set) {
  std::set<std::uint32_t> characters;
  for (std::size_t row = 0; row < set.Rows(); ++row) {
    for (std::uint32_t i = 0; i < 256; ++i) {
      if (((std::uint32_t{set.RowBits(row)[i / 8]} >> (i % 8)) & 1U) != 0) {
        characters.insert((set.RowNumber(row) << 8U) + i);
      }
    }
  }
  return characters;
}

// Returns whether text ends where a character ends, and does not begin inside
// one.
bool IsWholeCharacters(std::string_view text) {
  if (text.empty() || (static_cast<std::uint8_t>(text.front()) & 0xC0U) == 0x80U) {
    return false;
  }
  std::size_t lead = text.size() - 1;
  while (lead > 0 && text.size() - lead < 4 && (static_cast<std::uint8_t>(text[lead]) & 0xC0U) == 0x80U) {
    --lead;
  }
  const auto first = static_cast<std::uint8_t>(text[lead]);
  const std::size_t length = first < 0x80 ? 1 : first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 0;
  return length == text.size() - lead;
}

// A table is the blocks from one whose style records that it is in a cell and
// begins its table, to the next block whose style records that it is in no cell
// or begins another table. The test measures each of its columns over its
// blocks that are one table deep and span one column, and counts a column past
// the sixteenth as the last. A table whose measured columns reach past its
// first column has a page, with as many columns as they reach, and a chapter
// has at most sixty-four such pages.
struct TableKept {
  bool open = false;
  std::uint32_t first = 0;
  std::map<std::size_t, SegmentColumn> columns;
  // The current block, if it is measured: its column, its characters, its
  // longest word and the current word.
  bool measured = false;
  std::size_t column = 0;
  std::uint32_t letters = 0;
  std::uint32_t longest = 0;
  std::uint32_t run = 0;

  void End(Want& want) {
    if (open && !columns.empty() && columns.rbegin()->first >= 1) {
      if (want.tables.size() == 64) {
        ++want.tablesLeftOut;
      } else {
        WantTable table{.first = first, .columns = {}};
        table.columns.resize(columns.rbegin()->first + 1);
        for (const auto& [at, measuredColumn] : columns) {
          table.columns.at(at) = measuredColumn;
        }
        want.tables.push_back(table);
      }
    }
    open = false;
    columns.clear();
  }
  void Begin(Want& want, const BlockStyle& style) {
    const bool inCell = (style.has & bn::epub::kBlockTable) != 0 && (style.has & bn::epub::kBlockTableStart) != 0;
    const bool begins = inCell && style.tableStart == 0;
    if (open && (!inCell || begins)) {
      End(want);
    }
    if (begins) {
      open = true;
      first = static_cast<std::uint32_t>(want.blocks.size());
    }
    measured = open && inCell && style.tableDepth == 1 && style.columnSpan <= 1;
    column = std::min<std::size_t>(style.column, 15);
    letters = 0;
    longest = 0;
    run = 0;
  }
  void Text(std::string_view text) {
    for (const char byte : text) {
      if (!measured || (static_cast<std::uint8_t>(byte) & 0xC0U) == 0x80U) {
        continue;
      }
      ++letters;
      if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r') {
        longest = std::max(longest, run);
        run = 0;
      } else {
        ++run;
      }
    }
  }
  void Picture() {
    letters += measured ? 1 : 0;
    run += measured ? 1 : 0;
  }
  void EndBlock() {
    if (measured) {
      SegmentColumn& said = columns[column];
      said.word = static_cast<std::uint16_t>(
          std::max<std::uint32_t>(said.word, std::min<std::uint32_t>(std::max(longest, run), 65535)));
      said.line =
          static_cast<std::uint16_t>(std::max<std::uint32_t>(said.line, std::min<std::uint32_t>(letters, 65535)));
    }
    measured = false;
  }
};

Want Expected(const std::vector<Op>& ops) {
  Want want;
  bool inBlock = false;
  std::uint32_t lastSource = 0;
  TableKept table;
  for (const Op& op : ops) {
    switch (op.what) {
      case Op::What::kBegin: {
        table.Begin(want, op.style);
        WantBlock block;
        block.kind = std::to_underlying(op.kind);
        block.level = op.level;
        block.style = op.style;
        block.style.fromBook &= block.style.has;
        block.source = std::max(op.source, lastSource);
        lastSource = block.source;
        block.charactersBefore = want.characters;
        want.blocks.push_back(block);
        inBlock = true;
        break;
      }
      case Op::What::kText: {
        WantBlock& block = want.blocks.back();
        if (!block.items.empty() && block.items.back().kind == ItemKind::kText) {
          block.items.back().text += op.text;
        } else if (!op.text.empty()) {
          block.items.push_back(ItemOf(ItemKind::kText, op.text));
        }
        block.characters += static_cast<std::uint32_t>(op.text.size());
        table.Text(op.text);
        break;
      }
      case Op::What::kStyle: {
        WantItem item = ItemOf(ItemKind::kStyle);
        item.run = op.run;
        want.blocks.back().items.push_back(item);
        break;
      }
      case Op::What::kLinkStart: {
        WantItem item = ItemOf(ItemKind::kLinkStart, op.text);
        item.link = op.link;
        item.chapter = op.chapter;
        want.blocks.back().items.push_back(item);
        break;
      }
      case Op::What::kLinkEnd:
        want.blocks.back().items.push_back(ItemOf(ItemKind::kLinkEnd));
        break;
      case Op::What::kPicture: {
        WantItem item = ItemOf(ItemKind::kPicture, op.text);
        item.picture = op.picture;
        item.bits = op.bits;
        item.width = op.width;
        item.height = op.height;
        want.blocks.back().items.push_back(item);
        ++want.blocks.back().characters;
        table.Picture();
        if (op.picture != bn::epub::kSegmentNoPicture) {
          want.pictures.insert(op.picture);
        }
        break;
      }
      case Op::What::kEnd: {
        WantBlock& block = want.blocks.back();
        block.characters = std::max<std::uint32_t>(block.characters, 1);
        want.characters += block.characters;
        inBlock = false;
        table.EndBlock();
        break;
      }
      case Op::What::kAnchor:
        if (!op.text.empty()) {
          want.anchors.push_back(
              {.name = op.text,
               .block = static_cast<std::uint32_t>(inBlock ? want.blocks.size() - 1 : want.blocks.size()),
               .into = inBlock ? want.blocks.back().characters : 0});
        }
        break;
    }
  }
  table.End(want);
  return want;
}

StyleLength Length(Random& random) {
  return {.em = static_cast<std::int16_t>(static_cast<int>(random.Below(400)) - 100),
          .px = static_cast<std::int16_t>(random.Below(300)),
          .percent = static_cast<std::int16_t>(random.Below(6400))};
}

// A style with some of the fields that a block may have, each with its own
// value.
BlockStyle SomeStyle(Random& random) {
  BlockStyle style;
  if (random.OneIn(3)) {
    return style;
  }
  const std::uint32_t some = random.Next();
  style.has = static_cast<std::uint16_t>(some & random.Next() & bn::epub::kBlockFields);
  style.fromBook = static_cast<std::uint16_t>(random.Next() & style.has);
  const auto has = [&style](std::uint16_t field) { return (style.has & field) != 0; };
  style.align = has(bn::epub::kBlockAlign) ? static_cast<std::uint8_t>(random.Below(6)) : std::uint8_t{0};
  style.direction = has(bn::epub::kBlockDirection) ? static_cast<std::uint8_t>(random.Below(2)) : std::uint8_t{0};
  style.size = has(bn::epub::kBlockSize) ? static_cast<std::uint16_t>(500 + random.Below(2000)) : std::uint16_t{1000};
  if (has(bn::epub::kBlockLineHeight)) {
    style.lineMultiple = static_cast<std::uint16_t>(random.Below(3) * 600);
    style.lineHeight = Length(random);
  }
  style.indent = has(bn::epub::kBlockIndent) ? Length(random) : StyleLength{};
  style.marginLeft = has(bn::epub::kBlockMarginLeft) ? Length(random) : StyleLength{};
  style.marginRight = has(bn::epub::kBlockMarginRight) ? Length(random) : StyleLength{};
  style.spaceBefore = has(bn::epub::kBlockSpaceBefore) ? Length(random) : StyleLength{};
  style.spaceAfter = has(bn::epub::kBlockSpaceAfter) ? Length(random) : StyleLength{};
  style.breaking = has(bn::epub::kBlockBreaking) ? static_cast<std::uint16_t>(random.Below(512)) : std::uint16_t{0};
  if (has(bn::epub::kBlockDepths)) {
    style.quoteDepth = static_cast<std::uint8_t>(random.Below(4));
    style.listDepth = static_cast<std::uint8_t>(random.Below(5));
  }
  if (has(bn::epub::kBlockMarker)) {
    style.marker = static_cast<std::uint8_t>(random.Below(10));
    style.markerNumber = random.Next();
    style.outerMarkers = static_cast<std::uint8_t>(random.Below(bn::epub::kMostOuterMarkers + 1));
    for (std::size_t i = 0; i < style.outerMarkers; ++i) {
      bn::epub::OuterMarker& outer = style.outer.at(i);
      outer.marker = static_cast<std::uint8_t>(random.Below(10));
      outer.number = random.Next();
      outer.offset = Length(random);
    }
  }
  if (has(bn::epub::kBlockTable)) {
    style.table = static_cast<std::uint16_t>(random.Below(9));
    style.row = static_cast<std::uint16_t>(random.Below(700));
    style.column = static_cast<std::uint16_t>(random.Below(30));
    style.rowSpan = static_cast<std::uint8_t>(1 + random.Below(3));
    style.columnSpan = static_cast<std::uint8_t>(1 + random.Below(4));
    style.tableBits = static_cast<std::uint8_t>(random.Below(2));
    style.tableDepth = static_cast<std::uint8_t>(1 + random.Below(3));
  }
  style.width = has(bn::epub::kBlockWidth) ? Length(random) : StyleLength{};
  style.height = has(bn::epub::kBlockHeight) ? Length(random) : StyleLength{};
  if (has(bn::epub::kBlockTableStart)) {
    style.rowStart = static_cast<std::uint16_t>(random.Below(40));
    style.tableStart = static_cast<std::uint16_t>(style.rowStart + random.Below(400));
    style.tableColumns = static_cast<std::uint8_t>(random.Below(256));
  }
  return style;
}

// Adds text to a block, a piece at a time as a document's text arrives, and
// returns how many bytes it added.
std::size_t AddText(std::vector<Op>& ops, Random& random, std::size_t bytes) {
  const std::string text = Words(random, bytes);
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = std::min(text.size(), at + 1 + random.Below(1500));
    while (end < text.size() && (static_cast<std::uint8_t>(text[end]) & 0xC0U) == 0x80U) {
      ++end;
    }
    ops.push_back(TextOp(text.substr(at, end - at)));
    at = end;
  }
  return text.size();
}

// A chapter of `blocks` blocks, of every kind and with everything that a block
// may have. It is the same for the same seed whatever compiler builds it: each
// number is drawn in its own statement, because the compiler chooses the order
// in which it evaluates the arguments of one call. `languages` is how many
// languages its style items may name. With `longText`, one block in every few
// has pages of text; without it, no block has more than a few sentences.
std::vector<Op> MakeChapter(std::uint32_t seed, std::size_t blocks, std::uint8_t languages = 0, bool longText = true) {
  Random random(seed);
  std::vector<Op> ops;
  std::uint32_t source = 40;
  std::uint32_t ids = 0;
  const auto anchor = [&ops, &ids, &random] {
    std::string name = "id-";
    name.append(std::to_string(ids++));
    if (random.OneIn(4)) {
      name.append(random.Below(200), 'x');
    }
    ops.push_back(AnchorOp(name));
  };
  for (std::size_t i = 0; i < blocks; ++i) {
    const std::uint32_t before = random.Below(8);
    for (std::uint32_t n = 6; n <= before; ++n) {
      anchor();  // One or two ids on something that makes no block.
    }
    const std::uint32_t pick = random.Below(20);
    const SegmentBlockKind kind = pick < 12   ? SegmentBlockKind::kParagraph
                                  : pick < 14 ? SegmentBlockKind::kHeading
                                  : pick < 16 ? SegmentBlockKind::kListItem
                                  : pick < 17 ? SegmentBlockKind::kPicture
                                  : pick < 18 ? SegmentBlockKind::kRule
                                              : SegmentBlockKind::kTableCell;
    source += random.Below(900);
    const BlockStyle blockStyle = SomeStyle(random);
    const std::uint8_t level =
        kind == SegmentBlockKind::kHeading ? static_cast<std::uint8_t>(1 + random.Below(6)) : std::uint8_t{0};
    ops.push_back(Begin(kind, source, blockStyle, level));
    if (kind == SegmentBlockKind::kPicture) {
      const auto number = static_cast<std::uint16_t>(random.Below(40));
      const StyleLength width = Length(random);
      const StyleLength height = Length(random);
      const std::uint32_t altBytes = random.OneIn(2) ? random.Below(200) : 0;
      ops.push_back(PictureOp(number, 0, width, height, altBytes == 0 ? std::string() : Words(random, altBytes)));
    } else if (kind != SegmentBlockKind::kRule) {
      // No more than a block may hold: `room` leaves space for the bytes by
      // which Words() overshoots the length requested, and for a picture in
      // each run.
      std::size_t room = bn::epub::kSegmentMostBlockCharacters - 16;
      const std::uint32_t runs = 1 + random.Below(5);
      for (std::uint32_t run = 0; run < runs; ++run) {
        if (random.OneIn(2)) {
          RunStyle style;
          style.bits = static_cast<std::uint16_t>(random.Below(128));
          style.fromBook = static_cast<std::uint16_t>(random.Below(128));
          style.familyClass = static_cast<std::uint8_t>(random.Below(6));
          style.familyFromBook = random.OneIn(2);
          style.language = languages == 0 ? std::uint8_t{0} : static_cast<std::uint8_t>(random.Below(languages + 1U));
          style.size = static_cast<std::uint16_t>(600 + random.Below(900));
          style.letterSpacing = static_cast<std::int16_t>(static_cast<int>(random.Below(65536)) - 32768);
          ops.push_back(StyleOp(style));
        }
        const bool link = random.OneIn(5);
        if (link) {
          const auto linkKind = static_cast<LinkKind>(random.Below(3));
          const auto chapter = static_cast<std::uint16_t>(random.Below(60));
          const bool named = !random.OneIn(3);
          ops.push_back(LinkOp(linkKind, chapter, named ? "to-" + std::to_string(random.Below(900)) : std::string()));
        }
        // Mostly a sentence or two; now and then pages of it.
        const std::uint32_t size = longText ? random.Below(30) : 9;
        const std::size_t wanted = size == 0  ? 9000 + random.Below(9000)
                                   : size < 3 ? 1500 + random.Below(3000)
                                              : random.Below(300);
        const std::size_t added = AddText(ops, random, std::min(wanted, room));
        room -= std::min(added, room);
        if (random.OneIn(6)) {
          anchor();
        }
        if (random.OneIn(9)) {
          const std::uint16_t number =
              random.OneIn(8) ? bn::epub::kSegmentNoPicture : static_cast<std::uint16_t>(random.Below(40));
          const StyleLength width = Length(random);
          const StyleLength height = Length(random);
          ops.push_back(PictureOp(number, bn::epub::kPictureInLine, width, height, "a picture"));
        }
        if (link) {
          ops.push_back(Simple(Op::What::kLinkEnd));
        }
      }
    }
    ops.push_back(Simple(Op::What::kEnd));
  }
  if (random.OneIn(2)) {
    anchor();  // An id after the last block.
  }
  return ops;
}

// A chapter of `blocks` blocks of a few words each, with ids of long names
// among them: every kind of record in few bytes.
std::vector<Op> MakeSmallChapter(std::uint32_t seed, std::size_t blocks) {
  Random random(seed);
  std::vector<Op> ops;
  for (std::size_t i = 0; i < blocks; ++i) {
    const SegmentBlockKind kind = random.OneIn(9) ? SegmentBlockKind::kListItem : SegmentBlockKind::kParagraph;
    const BlockStyle blockStyle = random.OneIn(4) ? SomeStyle(random) : BlockStyle{};
    ops.push_back(Begin(kind, static_cast<std::uint32_t>(i * 30), blockStyle));
    ops.push_back(TextOp(Words(random, 1 + random.Below(12))));
    if (random.OneIn(6)) {
      RunStyle run;
      run.bits = static_cast<std::uint16_t>(random.Below(128));
      run.familyClass = static_cast<std::uint8_t>(random.Below(6));
      run.language = static_cast<std::uint8_t>(random.Below(3));
      ops.push_back(StyleOp(run));
      ops.push_back(LinkOp(LinkKind::kInside, 3, "f"));
      ops.push_back(TextOp(Words(random, 1 + random.Below(12))));
      ops.push_back(Simple(Op::What::kLinkEnd));
    }
    if (random.OneIn(5)) {
      std::string name = "id-";
      name.append(std::to_string(i)).append(100, 'q');
      ops.push_back(AnchorOp(name));
    }
    if (random.OneIn(12)) {
      const auto number = static_cast<std::uint16_t>(random.Below(9));
      const StyleLength width = Length(random);
      const StyleLength height = Length(random);
      ops.push_back(PictureOp(number, bn::epub::kPictureInLine, width, height, "alt"));
    }
    ops.push_back(Simple(Op::What::kEnd));
  }
  return ops;
}

// A segment as its bytes describe it, read here at the offsets that the format
// specifies, without any of the code under test.
struct Walked {
  std::vector<WantBlock> blocks;
  std::vector<std::uint32_t> blockOffsets;
  std::vector<std::size_t> textItems;  // The length of each text item, in order.
  std::vector<WantAnchor> anchors;
  std::vector<std::array<std::uint32_t, 5>> index;     // Offset, characters, source, kind, breaking.
  std::vector<std::array<std::uint32_t, 4>> pictures;  // Number, width, height, sized.
  std::vector<std::string> languages;
  std::uint32_t blocksSaid = 0;
  std::uint32_t charactersSaid = 0;
  std::uint32_t sourceBytes = 0;
  std::size_t indexPages = 0;
  std::size_t anchorPages = 0;
  std::vector<WantTable> tables;
  std::set<std::uint32_t> characters;  // As the page of characters lists them,
  bool charactersWhole = true;         // and whether the directory records that is all.
  std::vector<std::string> wrong;      // Everything that does not match the format.
};

StyleLength LengthIn(const Bytes& bytes, std::size_t at) {
  return {.em = static_cast<std::int16_t>(U16(bytes, at)),
          .px = static_cast<std::int16_t>(U16(bytes, at + 2)),
          .percent = static_cast<std::int16_t>(U16(bytes, at + 4))};
}

Walked Walk(const Bytes& file, const BundleChapter& record) {
  Walked walked;
  const auto wrong = [&walked](const std::string& what) { walked.wrong.push_back(what); };
  const Bytes bytes(file.begin() + record.segmentOffset, file.begin() + record.segmentOffset + record.segmentBytes);
  const std::size_t directory = record.directoryOffset;
  if (directory + record.directoryBytes != bytes.size()) {
    wrong("the directory does not end where the segment does");
  }
  if (Crc(bytes, directory, bytes.size()) != record.directoryChecksum) {
    wrong("the directory's checksum");
  }
  walked.indexPages = U16(bytes, directory);
  walked.anchorPages = U16(bytes, directory + 2);
  const std::size_t pictures = U16(bytes, directory + 4);
  const std::size_t languages = U16(bytes, directory + 6);
  walked.blocksSaid = U32(bytes, directory + 8);
  walked.charactersSaid = U32(bytes, directory + 12);
  walked.sourceBytes = U32(bytes, directory + 16);
  const std::size_t tables = U16(bytes, directory + 20);
  const std::size_t rows = U16(bytes, directory + 22) & 0x7FFFU;
  walked.charactersWhole = (U16(bytes, directory + 22) & 0x8000U) == 0;
  if (tables > 64 || rows > 120) {
    wrong("the directory's count of tables, or of rows of characters");
  }
  std::size_t at = directory + 24;
  std::set<std::size_t> pageOffsets;  // Where the directory records pages.
  const std::size_t indexed = std::min<std::size_t>(walked.blocksSaid, 65536);
  for (std::size_t page = 0; page < walked.indexPages; ++page, at += 12) {
    const std::size_t where = U32(bytes, at);
    const std::size_t records = std::min<std::size_t>(256, indexed - (page * 256));
    pageOffsets.insert(where);
    if (Crc(bytes, where, where + (records * 16)) != U32(bytes, at + 8)) {
      wrong("an index page's checksum");
    }
    for (std::size_t i = 0; i < records; ++i) {
      const std::size_t entry = where + (i * 16);
      walked.index.push_back({U32(bytes, entry), U32(bytes, entry + 4), U32(bytes, entry + 8), bytes.at(entry + 12),
                              bytes.at(entry + 13)});
      if (U16(bytes, entry + 14) != 0) {
        wrong("an index record's spare bytes");
      }
    }
    if (U32(bytes, at + 4) != walked.index.at(page * 256).at(1)) {
      wrong("the characters before an index page's first block");
    }
  }
  for (std::size_t page = 0; page < walked.anchorPages; ++page, at += 12) {
    const std::size_t where = U32(bytes, at);
    const std::size_t length = U16(bytes, at + 4);
    pageOffsets.insert(where);
    if (Crc(bytes, where, where + length) != U32(bytes, at + 8)) {
      wrong("an anchor page's checksum");
    }
    std::size_t ids = 0;
    for (std::size_t in = where; in < where + length; ++ids) {
      const std::size_t name = bytes.at(in);
      walked.anchors.push_back(
          {.name = Text(bytes, in + 1, name), .block = U16(bytes, in + 1 + name), .into = U32(bytes, in + 3 + name)});
      in += name + 7;
      if (in > where + length) {
        wrong("an id runs out of its page");
      }
    }
    if (ids != U16(bytes, at + 6) || length > 4096 || length == 0) {
      wrong("an anchor page's count or length");
    }
  }
  for (std::size_t i = 0; i < pictures; ++i, at += 8) {
    walked.pictures.push_back({U16(bytes, at), U16(bytes, at + 2), U16(bytes, at + 4), bytes.at(at + 6)});
    if (bytes.at(at + 7) != 0) {
      wrong("a picture's spare byte");
    }
  }
  std::set<std::size_t> tablePages;
  for (std::size_t i = 0; i < tables; ++i, at += 12) {
    const std::size_t where = U32(bytes, at + 4);
    const std::size_t count = bytes.at(where - 3);
    tablePages.insert(where);
    if (bytes.at(where - 4) != 0xF2 || count < 2 || count > 16 || U16(bytes, where - 2) != count * 4 ||
        Crc(bytes, where, where + (count * 4)) != U32(bytes, at + 8)) {
      wrong("a table's columns page");
    }
    WantTable table{.first = U32(bytes, at), .columns = {}};
    for (std::size_t column = 0; column < count; ++column) {
      table.columns.push_back({.word = static_cast<std::uint16_t>(U16(bytes, where + (column * 4))),
                               .line = static_cast<std::uint16_t>(U16(bytes, where + (column * 4) + 2))});
    }
    if (!walked.tables.empty() && walked.tables.back().first >= table.first) {
      wrong("the tables are not in the chapter's order");
    }
    walked.tables.push_back(table);
  }
  std::size_t charactersPage = 0;
  if (rows > 0) {
    // The page of characters: for each row its number and a bit for each
    // of its 256 characters, in the order of the rows' numbers.
    charactersPage = U32(bytes, at);
    if (bytes.at(charactersPage - 4) != 0xF3 || bytes.at(charactersPage - 3) != rows ||
        U16(bytes, charactersPage - 2) != rows * 34 ||
        Crc(bytes, charactersPage, charactersPage + (rows * 34)) != U32(bytes, at + 4)) {
      wrong("the page of characters");
    }
    for (std::size_t row = 0; row < rows; ++row) {
      const std::size_t where = charactersPage + (row * 34);
      const std::uint32_t number = U16(bytes, where);
      if (row > 0 && number <= U16(bytes, where - 34)) {
        wrong("the rows of characters are not in order");
      }
      bool any = false;
      for (std::uint32_t i = 0; i < 256; ++i) {
        if (((std::uint32_t{bytes.at(where + 2 + (i / 8))} >> (i % 8)) & 1U) != 0) {
          walked.characters.insert((number << 8U) + i);
          any = true;
        }
      }
      if (!any) {
        wrong("a row of no characters");
      }
    }
    at += 8;
  }
  for (std::size_t i = 0; i < languages; ++i) {
    walked.languages.push_back(Text(bytes, at + 1, bytes.at(at)));
    at += 1 + bytes.at(at);
  }
  if (at != bytes.size()) {
    wrong("the directory is not as long as what it holds");
  }

  // The records, from the first to the directory.
  std::size_t pagesMet = 0;
  bool inBlock = false;
  std::uint32_t chapterCharacters = 0;
  for (at = 0; at < directory;) {
    const std::uint32_t kind = bytes.at(at);
    const std::size_t length = U16(bytes, at + 2);
    if (kind == 0xF0 || kind == 0xF1) {
      if (!pageOffsets.contains(at + 4) || bytes.at(at + 1) != 0) {
        wrong("a page is not where the directory says one is");
      }
      ++pagesMet;
      at += 4 + length;
      continue;
    }
    if (kind == 0xF2) {
      if (!tablePages.contains(at + 4) || inBlock) {
        wrong("a columns page is not where the directory says one is, or is inside a block");
      }
      ++pagesMet;
      at += 4 + length;
      continue;
    }
    if (kind == 0xF3) {
      if (charactersPage != at + 4 || inBlock) {
        wrong("a page of characters is not where the directory says it is, or is inside a block");
      }
      ++pagesMet;
      at += 4 + length;
      continue;
    }
    if (!inBlock) {
      WantBlock block;
      block.kind = static_cast<std::uint8_t>(kind);
      block.level = bytes.at(at + 1);
      block.charactersBefore = chapterCharacters;
      BlockStyle& style = block.style;
      std::size_t in = at + 4;
      if (length != 0) {
        style.has = static_cast<std::uint16_t>(U16(bytes, in));
        style.fromBook = static_cast<std::uint16_t>(U16(bytes, in + 2));
        in += 4;
        const auto has = [&style](std::uint16_t field) { return (style.has & field) != 0; };
        const auto length6 = [&bytes, &in] {
          in += 6;
          return LengthIn(bytes, in - 6);
        };
        if (has(1U << 0U)) {
          style.align = bytes.at(in++);
        }
        if (has(1U << 1U)) {
          style.direction = bytes.at(in++);
        }
        if (has(1U << 2U)) {
          style.size = static_cast<std::uint16_t>(U16(bytes, in));
          in += 2;
        }
        if (has(1U << 3U)) {
          style.lineMultiple = static_cast<std::uint16_t>(U16(bytes, in));
          in += 2;
          style.lineHeight = length6();
        }
        style.indent = has(1U << 4U) ? length6() : StyleLength{};
        style.marginLeft = has(1U << 5U) ? length6() : StyleLength{};
        style.marginRight = has(1U << 6U) ? length6() : StyleLength{};
        style.spaceBefore = has(1U << 7U) ? length6() : StyleLength{};
        style.spaceAfter = has(1U << 8U) ? length6() : StyleLength{};
        if (has(1U << 9U)) {
          style.breaking = static_cast<std::uint16_t>(U16(bytes, in));
          in += 2;
        }
        if (has(1U << 10U)) {
          style.quoteDepth = bytes.at(in++);
          style.listDepth = bytes.at(in++);
        }
        if (has(1U << 11U)) {
          // The marker in the first byte's low six bits, and how many outer
          // markers follow the number in its high two.
          style.marker = static_cast<std::uint8_t>(bytes.at(in) & 63U);
          style.outerMarkers = static_cast<std::uint8_t>(bytes.at(in) >> 6U);
          style.markerNumber = U32(bytes, in + 1);
          in += 5;
          for (std::size_t i = 0; i < style.outerMarkers; ++i) {
            bn::epub::OuterMarker& outer = style.outer.at(i);
            outer.marker = bytes.at(in);
            outer.number = U32(bytes, in + 1);
            in += 5;
            outer.offset = length6();
          }
        }
        if (has(1U << 12U)) {
          style.table = static_cast<std::uint16_t>(U16(bytes, in));
          style.row = static_cast<std::uint16_t>(U16(bytes, in + 2));
          style.column = static_cast<std::uint16_t>(U16(bytes, in + 4));
          style.rowSpan = bytes.at(in + 6);
          style.columnSpan = bytes.at(in + 7);
          style.tableBits = bytes.at(in + 8);
          style.tableDepth = bytes.at(in + 9);
          in += 10;
        }
        style.width = has(1U << 13U) ? length6() : StyleLength{};
        style.height = has(1U << 14U) ? length6() : StyleLength{};
        if (has(1U << 15U)) {
          style.rowStart = static_cast<std::uint16_t>(U16(bytes, in));
          style.tableStart = static_cast<std::uint16_t>(U16(bytes, in + 2));
          style.tableColumns = bytes.at(in + 4);
          in += 5;
        }
      }
      if (in != at + 4 + length) {
        wrong("a style record is not as long as its fields");
      }
      walked.blocks.push_back(block);
      walked.blockOffsets.push_back(static_cast<std::uint32_t>(at));
      inBlock = true;
      at += 4 + length;
      continue;
    }
    WantBlock& block = walked.blocks.back();
    const std::size_t in = at + 4;
    if (length > 4088) {
      wrong("an item is longer than an item may be");
    }
    switch (kind) {
      case 1:
        walked.textItems.push_back(length);
        if (!IsWholeCharacters(Text(bytes, in, length))) {
          wrong("a text item is empty, or begins or ends part way through a character");
        }
        if (!block.items.empty() && block.items.back().kind == ItemKind::kText) {
          block.items.back().text += Text(bytes, in, length);
        } else {
          block.items.push_back(ItemOf(ItemKind::kText, Text(bytes, in, length)));
        }
        block.characters += static_cast<std::uint32_t>(length);
        break;
      case 2: {
        RunStyle run;
        run.bits = static_cast<std::uint16_t>(U16(bytes, in));
        run.fromBook = static_cast<std::uint16_t>(U16(bytes, in + 2));
        run.familyClass = bytes.at(in + 4) & 7U;
        run.familyFromBook = (bytes.at(in + 4) & 8U) != 0;
        run.language = bytes.at(in + 5);
        run.size = static_cast<std::uint16_t>(U16(bytes, in + 6));
        run.letterSpacing = static_cast<std::int16_t>(U16(bytes, in + 8));
        WantItem item = ItemOf(ItemKind::kStyle);
        item.run = run;
        block.items.push_back(item);
        if (length != 10 || (bytes.at(in + 4) & 0xF0U) != 0) {
          wrong("a style item");
        }
        break;
      }
      case 3: {
        WantItem item = ItemOf(ItemKind::kLinkStart, Text(bytes, in + 3, bytes.at(in + 2)));
        item.link = static_cast<LinkKind>(bytes.at(at + 1));
        item.chapter = static_cast<std::uint16_t>(U16(bytes, in));
        block.items.push_back(item);
        if (length != 3U + bytes.at(in + 2)) {
          wrong("a link's length");
        }
        break;
      }
      case 4:
        block.items.push_back(ItemOf(ItemKind::kLinkEnd));
        if (length != 0) {
          wrong("a link's end has bytes");
        }
        break;
      case 5: {
        WantItem item = ItemOf(ItemKind::kPicture, Text(bytes, in + 16, length - 16));
        item.picture = static_cast<std::uint16_t>(U16(bytes, in));
        item.bits = static_cast<std::uint16_t>(U16(bytes, in + 2));
        item.width = LengthIn(bytes, in + 4);
        item.height = LengthIn(bytes, in + 10);
        block.items.push_back(item);
        ++block.characters;
        break;
      }
      case 6: {
        block.characters = std::max<std::uint32_t>(block.characters, 1);
        if (length != 8 || U32(bytes, in) != block.characters) {
          wrong("a block's end does not say how many characters the block is");
        }
        // The checksum covers the block's own bytes and leaves out the pages
        // that lie among them, so it covers the block as the walk has met it.
        chapterCharacters += block.characters;
        inBlock = false;
        break;
      }
      default:
        wrong("an item of a kind there is none of");
        break;
    }
    at += 4 + length;
  }
  if (inBlock || at != directory) {
    wrong("the records do not end at the directory, between two blocks");
  }
  if (pagesMet != walked.indexPages + walked.anchorPages + walked.tables.size() + (charactersPage != 0 ? 1 : 0)) {
    wrong("not as many pages among the records as the directory has");
  }
  // The index records where the walk met each block, and how many characters
  // came before it.
  for (std::size_t i = 0; i < walked.index.size() && i < walked.blocks.size(); ++i) {
    if (walked.index.at(i).at(0) != walked.blockOffsets.at(i) ||
        walked.index.at(i).at(1) != walked.blocks.at(i).charactersBefore ||
        walked.index.at(i).at(3) != walked.blocks.at(i).kind) {
      wrong("the index's record of block " + std::to_string(i));
    }
    walked.blocks.at(i).source = walked.index.at(i).at(2);
  }
  return walked;
}

// Returns whether every block holds its checksum, computed here over its bytes
// from its head to the character count in its end, leaving out the pages that
// lie among its items.
bool BlockChecksumsHold(const Bytes& file, const BundleChapter& record) {
  const Bytes bytes(file.begin() + record.segmentOffset, file.begin() + record.segmentOffset + record.segmentBytes);
  bool inBlock = false;
  std::uint32_t checksum = 0;
  for (std::size_t at = 0; at < record.directoryOffset;) {
    const std::uint32_t kind = bytes.at(at);
    const std::size_t length = U16(bytes, at + 2);
    if (kind == 0xF0 || kind == 0xF1 || kind == 0xF2 || kind == 0xF3) {
      at += 4 + length;
      continue;
    }
    if (inBlock && kind == 6) {
      checksum = bn::core::Crc32(std::span(bytes).subspan(at, 8), checksum);
      if (checksum != U32(bytes, at + 8)) {
        return false;
      }
      inBlock = false;
      checksum = 0;
    } else {
      checksum = bn::core::Crc32(std::span(bytes).subspan(at, 4 + length), checksum);
      inBlock = true;
    }
    at += 4 + length;
  }
  return !inBlock;
}

// Counts the blocks, index pages and anchor pages among a segment's records,
// from the four bytes that each record begins with.
std::array<std::size_t, 3> CountRecords(const Bytes& file, const BundleChapter& record) {
  std::array<std::size_t, 3> counts{};
  bool inBlock = false;
  for (std::size_t at = record.segmentOffset; at < std::size_t{record.segmentOffset} + record.directoryOffset;) {
    const std::uint32_t kind = file[at];
    if (kind == 0xF0 || kind == 0xF1) {
      ++counts.at(kind == 0xF0 ? 1 : 2);
    } else if (kind == 0xF2 || kind == 0xF3) {
      // A table's columns page, or the page of characters: no block.
    } else if (!inBlock) {
      ++counts[0];
      inBlock = true;
    } else if (kind == 6) {
      inBlock = false;
    }
    at += 4 + (file[at + 2] | (std::size_t{file[at + 3]} << 8U));
  }
  return counts;
}

struct SegmentFixture {
  // A writer that keeps the characters that the text uses, unless the test
  // passes `keepCharacters` false.
  explicit SegmentFixture(bool keepCharacters = true)
      : writer(memory, keepCharacters ? std::span<std::uint8_t>(characters) : std::span<std::uint8_t>()) {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
  }

  // Makes a bundle of a book of `documents` documents, and opens it for update.
  void MakeBundle(std::uint16_t documents) {
    BundleMaker maker(page);
    ASSERT_EQ(file.Open(storage, kPath, OpenMode::kCreate), StorageStatus::kOk);
    ASSERT_EQ(maker.Begin(file), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kOk);
    for (std::uint32_t n = 0; n < documents; ++n) {
      ASSERT_EQ(maker.WriteFile(BundleFile{}), BundleStatus::kOk);
    }
    ASSERT_EQ(maker.BeginTable(BundleTable::kPictures), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kContents), BundleStatus::kOk);
    ASSERT_EQ(bn::test::WriteBlankPaths(maker, documents), BundleStatus::kOk);
    BundleBook book;
    book.documents = documents;
    ASSERT_EQ(maker.Finish(book), BundleStatus::kOk);
    while (maker.Step()) {
    }
    ASSERT_EQ(maker.Status(), BundleStatus::kOk);
    file.Close();
    ASSERT_EQ(OpenBundle(), BundleStatus::kOk);
  }

  BundleStatus OpenBundle() {
    bundle.Close();
    if (file.Open(storage, kPath, OpenMode::kUpdate) != StorageStatus::kOk) {
      return BundleStatus::kStoreFailed;
    }
    return bundle.Open(file);
  }

  // Passes one operation to the writer, and checks the call against what a call
  // may write: two pages, each whole and each beginning where the previous one
  // ended.
  SegmentStatus Give(const Op& op) {
    const std::size_t before = storage.written.size();
    SegmentStatus status = SegmentStatus::kOk;
    switch (op.what) {
      case Op::What::kBegin:
        status = writer.BeginBlock(op.kind, op.level, op.style, op.source);
        break;
      case Op::What::kText:
        status = writer.Text(op.text);
        break;
      case Op::What::kStyle:
        status = writer.Style(op.run);
        break;
      case Op::What::kLinkStart:
        status = writer.LinkStart(op.link, op.chapter, op.text);
        break;
      case Op::What::kLinkEnd:
        status = writer.LinkEnd();
        break;
      case Op::What::kPicture:
        status = writer.Picture(op.picture, op.bits, op.width, op.height, op.text);
        break;
      case Op::What::kEnd:
        status = writer.EndBlock();
        break;
      case Op::What::kAnchor:
        status = writer.Anchor(op.text);
        break;
    }
    CheckWrites(before, 2);
    return status;
  }

  void CheckWrites(std::size_t before, std::size_t most) {
    EXPECT_LE(storage.written.size(), before + most) << "a call wrote more pages than it may";
    mostWrites = std::max(mostWrites, storage.written.size() - before);
    for (std::size_t i = before; i < storage.written.size(); ++i) {
      EXPECT_EQ(storage.written[i].offset, segmentBegin + (pagesWritten * 4096)) << "a page written out of order";
      EXPECT_TRUE(storage.written[i].size == 4096 || lastPage) << "a write that is not a whole page";
      ++pagesWritten;
    }
  }

  // Writes a chapter's segment where the segments end, to its last byte.
  // `sizes` holds the size of each picture that has one.
  SegmentStatus Write(const std::vector<Op>& ops, std::uint32_t sourceBytes = 0,
                      const std::map<std::uint16_t, std::pair<std::uint16_t, std::uint16_t>>& sizes = {},
                      ChapterState state = ChapterState::kWhole) {
    segmentBegin = bundle.DataEnd();
    pagesWritten = 0;
    lastPage = false;
    SegmentStatus status = writer.Begin(file, bundle.DataEnd());
    for (std::size_t i = 0; i < ops.size() && status == SegmentStatus::kOk; ++i) {
      status = Give(ops[i]);
    }
    if (status != SegmentStatus::kOk) {
      return status;
    }
    std::size_t before = storage.written.size();
    status = writer.BeginEndBlocks();
    CheckWrites(before, 2);
    const auto steps = [this] {
      for (bool more = true; more;) {
        const std::size_t mark = storage.written.size();
        more = writer.Step();
        CheckWrites(mark, 1);
      }
      return writer.Status();
    };
    status = status == SegmentStatus::kOk ? steps() : status;
    for (std::size_t i = 0; i < writer.Pictures() && status == SegmentStatus::kOk; ++i) {
      if (const auto found = sizes.find(writer.PictureNumber(i)); found != sizes.end()) {
        status = writer.SetPictureSize(i, found->second.first, found->second.second);
      }
    }
    // Beginning the directory is a call like any other: its first bytes
    // may be the ones that fill a page.
    before = storage.written.size();
    status = status == SegmentStatus::kOk ? writer.BeginFinish(state, 0, sourceBytes) : status;
    CheckWrites(before, 2);
    lastPage = true;
    return status == SegmentStatus::kOk ? steps() : status;
  }

  // Writes a chapter and commits it as the chapter of that number.
  void WriteAndCommit(std::size_t chapter, const std::vector<Op>& ops, std::uint32_t sourceBytes = 0) {
    ASSERT_EQ(Write(ops, sourceBytes), SegmentStatus::kOk);
    ASSERT_EQ(bundle.Commit(chapter, writer.Chapter()), BundleStatus::kOk);
  }

  // Opens the chapter of that number to be read.
  SegmentStatus OpenChapter(std::size_t chapter) {
    BundleChapter record;
    if (bundle.ReadChapter(chapter, record) != BundleStatus::kOk) {
      return SegmentStatus::kStoreFailed;
    }
    return reader.Open(file, record);
  }

  // Reads the next block to its end with the segment reader, and fills in
  // `block`. Returns the status that the reading ended with. Checks every call
  // against what it may request from the file.
  SegmentStatus ReadWholeBlock(WantBlock& block) {
    block = WantBlock{};
    SegmentBlock head;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      const std::size_t before = storage.reads.size();
      status = reader.ReadBlock(head);
      CheckReads(before);
    }
    if (status != SegmentStatus::kOk) {
      return status;
    }
    block.kind = head.kind;
    block.level = head.level;
    block.style = head.style;
    block.charactersBefore = head.charactersBefore;
    lastBlockIndex = head.index;
    lastBlockOffset = head.offset;
    for (;;) {
      SegmentItem item;
      const std::size_t before = storage.reads.size();
      status = reader.NextItem(item);
      CheckReads(before);
      if (status == SegmentStatus::kMore) {
        continue;
      }
      if (status != SegmentStatus::kOk) {
        return status;
      }
      if (item.kind == ItemKind::kEnd) {
        block.characters = item.characters;
        return SegmentStatus::kOk;
      }
      if (item.kind == ItemKind::kText && !block.items.empty() && block.items.back().kind == ItemKind::kText) {
        block.items.back().text += item.text;
        continue;
      }
      block.items.push_back({.kind = item.kind,
                             .text = std::string(item.text),
                             .run = item.style,
                             .link = item.link,
                             .chapter = item.chapter,
                             .picture = item.picture,
                             .bits = item.pictureBits,
                             .width = item.width,
                             .height = item.height});
    }
  }

  void CheckReads(std::size_t before) {
    std::size_t bytes = 0;
    for (std::size_t i = before; i < storage.reads.size(); ++i) {
      bytes += storage.reads[i].size;
    }
    EXPECT_LE(storage.reads.size() - before, 2U) << "more than two reads of storage in one call";
    EXPECT_LE(bytes, 8192U);
  }

  // Runs a piece of the segment reader's work a step at a time, and checks each
  // step against what a step may request from the file. Returns how many
  // steps it took, including the last, which returned that there was no more.
  int Steps() {
    int steps = 0;
    for (bool more = true; more; ++steps) {
      const std::size_t before = storage.reads.size();
      more = reader.Step();
      CheckReads(before);
    }
    return steps;
  }

  const Bytes& OnCard() const { return storage.Contents(kPath); }

  FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> readerPage{};
  std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(bn::epub::kSegmentWriterBytes, 0xEE);
  std::vector<std::uint8_t> characters = std::vector<std::uint8_t>(bn::epub::kCharacterSetBytes, 0xEE);
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  SegmentWriter writer;
  SegmentReader reader{readerPage};
  std::uint32_t segmentBegin = 0;
  std::size_t pagesWritten = 0;
  bool lastPage = false;
  std::size_t mostWrites = 0;
  std::uint32_t lastBlockIndex = 0;
  std::uint32_t lastBlockOffset = 0;
};

// Expects the block that the segment reader returns, with what the index
// recorded of it, to match what was written.
void ExpectSameBlock(const WantBlock& got, const WantBlock& want, std::size_t number) {
  EXPECT_EQ(got.kind, want.kind) << "block " << number;
  EXPECT_EQ(got.level, want.level) << "block " << number;
  EXPECT_TRUE(got.style == want.style) << "the style of block " << number;
  EXPECT_EQ(got.charactersBefore, want.charactersBefore) << "block " << number;
  EXPECT_EQ(got.characters, want.characters) << "block " << number;
  ASSERT_EQ(got.items.size(), want.items.size()) << "block " << number;
  for (std::size_t i = 0; i < got.items.size(); ++i) {
    EXPECT_TRUE(got.items[i] == want.items[i]) << "item " << i << " of block " << number;
  }
}

// A two-byte number in a style record.
std::uint32_t Pair(std::span<const std::uint8_t> bytes, std::size_t at) {
  return bytes[at] | (std::uint32_t{bytes[at + 1]} << 8U);
}

TEST(BlockStyle, StoresOnlyItsPresentFieldsAndLoadsBackUnchanged) {
  // A style with no fields writes no bytes.
  std::array<std::uint8_t, bn::epub::kBlockStyleMostBytes> bytes{};
  EXPECT_EQ(bn::epub::StoreBlockStyle(BlockStyle{}, bytes), 0U);
  BlockStyle read;
  read.has = 5;
  ASSERT_TRUE(bn::epub::LoadBlockStyle({}, read));
  EXPECT_TRUE(read == BlockStyle{});

  // Each field alone is as long as the format specifies, after the two masks:
  // the marker's with no outer markers.
  const std::array<std::size_t, 16> lengths = {1, 1, 2, 8, 6, 6, 6, 6, 6, 2, 2, 5, 10, 6, 6, 5};
  Random random(7);
  for (std::size_t field = 0; field < lengths.size(); ++field) {
    BlockStyle style = SomeStyle(random);
    style.has = static_cast<std::uint16_t>(1U << field);
    style.outerMarkers = 0;
    style.fromBook = 0xFFFF;  // And a field that is not there cannot be the book's.
    const std::size_t length = bn::epub::StoreBlockStyle(style, bytes);
    EXPECT_EQ(length, 4 + lengths.at(field)) << field;
    EXPECT_EQ(Pair(bytes, 0), 1U << field);
    EXPECT_EQ(Pair(bytes, 2), 1U << field);
    ASSERT_TRUE(bn::epub::LoadBlockStyle(std::span(bytes).first(length), read)) << field;
    EXPECT_EQ(read.has, style.has);
    // Cut short, or with one byte too many, it is not a valid record.
    EXPECT_FALSE(bn::epub::LoadBlockStyle(std::span(bytes).first(length - 1), read)) << field;
    EXPECT_FALSE(bn::epub::LoadBlockStyle(std::span(bytes).first(length + 1), read)) << field;
  }

  // Every field at once makes the longest record, and it reads back unchanged;
  // and so do a few hundred mixtures.
  BlockStyle all = SomeStyle(random);
  all.has = bn::epub::kBlockFields;
  all.fromBook = 0x5A5A;
  all.align = 5;
  all.direction = 1;
  all.size = 1234;
  all.lineMultiple = 1500;
  all.lineHeight = {.em = -64, .px = 80, .percent = 640};
  all.indent = {.em = -96, .px = 0, .percent = 0};
  all.marginLeft = {.em = 128, .px = 16, .percent = 320};
  all.marginRight = {.em = 1, .px = 2, .percent = 3};
  all.spaceBefore = {.em = 32, .px = 0, .percent = 0};
  all.spaceAfter = {.em = 0, .px = 96, .percent = 0};
  all.breaking = 0x01FF;
  all.quoteDepth = 2;
  all.listDepth = 3;
  all.marker = 4;
  all.markerNumber = 0x12345678;
  all.outerMarkers = 3;
  all.outer = {bn::epub::OuterMarker{.marker = 2, .number = 7, .offset = {.em = 0, .px = 320, .percent = 0}},
               bn::epub::OuterMarker{.marker = 9, .number = 0xFFFFFFFF, .offset = {.em = -64, .px = 8, .percent = 1}},
               bn::epub::OuterMarker{.marker = 1, .number = 1, .offset = {}}};
  all.table = 2;
  all.row = 300;
  all.column = 4;
  all.rowSpan = 2;
  all.columnSpan = 3;
  all.tableBits = 1;
  all.tableDepth = 1;
  all.width = {.em = 0, .px = 2400, .percent = 0};
  all.height = {.em = 640, .px = 0, .percent = 0};
  all.rowStart = 3;
  all.tableStart = 700;
  all.tableColumns = 9;
  ASSERT_EQ(bn::epub::StoreBlockStyle(all, bytes), bn::epub::kBlockStyleMostBytes);
  ASSERT_TRUE(bn::epub::LoadBlockStyle(bytes, read));
  EXPECT_TRUE(read == all);
  // The fields are in the order the format specifies: the alignment first,
  // then the height, and where a cell's row and table begin last.
  EXPECT_EQ(bytes[4], 5);
  EXPECT_EQ(bytes[5], 1);
  EXPECT_EQ(Pair(bytes, 6), 1234U);
  EXPECT_EQ(Pair(bytes, 8), 1500U);
  EXPECT_EQ(bytes[50], 4U | (3U << 6U)) << "the marker, and how many outer markers follow its number";
  EXPECT_EQ(bytes[55], 2) << "the first outer marker";
  EXPECT_EQ(Pair(bytes, 62), 320U) << "the first outer marker's offset in pixels";
  EXPECT_EQ(Pair(bytes, 104), 640U) << "the height's first amount";
  EXPECT_EQ(Pair(bytes, 110), 3U) << "where the row begins";
  EXPECT_EQ(Pair(bytes, 112), 700U) << "where the table begins";
  EXPECT_EQ(bytes[114], 9) << "how many columns its first row reaches";
  for (int i = 0; i < 400; ++i) {
    BlockStyle style = SomeStyle(random);
    const std::size_t length = bn::epub::StoreBlockStyle(style, bytes);
    ASSERT_TRUE(bn::epub::LoadBlockStyle(std::span(bytes).first(length), read)) << i;
    style.fromBook &= style.has;
    EXPECT_TRUE(read == style) << i;
  }

  // What is not a valid record: a field marked as the book's that is not
  // present, an alignment or a direction that does not exist, and masks with no
  // field.
  ASSERT_EQ(bn::epub::StoreBlockStyle(all, bytes), bn::epub::kBlockStyleMostBytes);
  const auto spoiled = [&bytes, &read](std::size_t at, std::uint8_t value, std::size_t length) {
    std::array<std::uint8_t, bn::epub::kBlockStyleMostBytes + 4> copy{};
    std::copy(bytes.begin(), bytes.end(), copy.begin());
    copy.at(at) = value;
    return !bn::epub::LoadBlockStyle(std::span(copy).first(length), read);
  };
  EXPECT_TRUE(spoiled(4, 6, bn::epub::kBlockStyleMostBytes)) << "an alignment that does not exist";
  EXPECT_TRUE(spoiled(5, 2, bn::epub::kBlockStyleMostBytes)) << "a direction that does not exist";
  EXPECT_TRUE(spoiled(50, 4U | (2U << 6U), bn::epub::kBlockStyleMostBytes)) << "fewer outer markers than it holds";
  EXPECT_TRUE(spoiled(50, 4, bn::epub::kBlockStyleMostBytes)) << "outer markers that it does not count";
  // The marker's byte keeps only a marker below 64: a record cannot hold
  // more outer markers than it counts.
  BlockStyle large;
  large.has = bn::epub::kBlockMarker;
  large.marker = 0xC4;
  ASSERT_EQ(bn::epub::StoreBlockStyle(large, bytes), 4U + 5U);
  ASSERT_TRUE(bn::epub::LoadBlockStyle(std::span(bytes).first(9), read));
  EXPECT_EQ(read.marker, 4);
  EXPECT_EQ(read.outerMarkers, 0);
  BlockStyle one;
  one.has = bn::epub::kBlockSize;
  ASSERT_EQ(bn::epub::StoreBlockStyle(one, bytes), 6U);
  EXPECT_TRUE(spoiled(2, 5, 6)) << "marked as the book's, and not present";
  EXPECT_TRUE(spoiled(0, 0, 4)) << "masks with no field";
  EXPECT_FALSE(spoiled(4, 9, 6)) << "(any number is a valid size)";
}

TEST(Segment, IsLaidOutAsTheFormatDefines) {
  // A chapter small enough to list its bytes here one by one.
  SegmentFixture f;
  f.MakeBundle(3);
  BlockStyle style;
  style.has = bn::epub::kBlockAlign | bn::epub::kBlockBreaking;
  style.fromBook = bn::epub::kBlockAlign;
  style.align = 3;
  style.breaking = bn::epub::kBreakKeepWithNext | 0x0100U;
  RunStyle run;
  run.bits = bn::epub::kTextItalic;
  run.fromBook = bn::epub::kTextItalic;
  run.familyClass = 2;
  run.familyFromBook = true;
  run.size = 900;
  run.letterSpacing = -20;
  const std::vector<Op> ops = {
      AnchorOp("top"),
      Begin(SegmentBlockKind::kHeading, 100, style, 2),
      TextOp("On"),
      TextOp("e"),
      Simple(Op::What::kEnd),
      Begin(SegmentBlockKind::kParagraph, 180),
      TextOp("ab"),
      StyleOp(run),
      LinkOp(LinkKind::kNote, 7, "n1"),
      TextOp("c"),
      AnchorOp("mid"),
      Simple(Op::What::kLinkEnd),
      PictureOp(9, bn::epub::kPictureInLine, {.em = 64, .px = 0, .percent = 0}, {.em = 0, .px = 80, .percent = 0}, "x"),
      Simple(Op::What::kEnd),
      Begin(SegmentBlockKind::kRule, 260),
      Simple(Op::What::kEnd),
  };
  const std::uint32_t begin = f.bundle.DataEnd();
  ASSERT_EQ(f.Write(ops, 4321, {{9, {640, 480}}}), SegmentStatus::kOk);
  const BundleChapter record = f.writer.Chapter();
  const Bytes& card = f.OnCard();
  const Bytes bytes(card.begin() + begin, card.end());
  const Bytes blocks = {
      // The heading: its head, its style record, its text in one item, its end.
      2, 2, 7, 0, /**/ 0x01, 0x02, 0x01, 0x00, 3, 0x02, 0x01,  //
      1, 0, 3, 0, 'O',       'n',  'e',                        //
      6, 0, 8, 0, 3,         0,    0,    0,
  };
  ASSERT_GE(bytes.size(), blocks.size() + 4);
  EXPECT_EQ(Bytes(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(blocks.size())), blocks);
  std::size_t at = blocks.size();
  EXPECT_EQ(U32(bytes, at), Crc(bytes, 0, at)) << "the heading's checksum, over every byte of the heading before it";
  at += 4;
  const std::size_t second = at;
  const Bytes paragraph = {
      1,
      0,
      0,
      0,  // No style record.
      1,
      0,
      2,
      0,
      'a',
      'b',  //
      // Italic, the book's; sans, the book's; 900; closer together by 20.
      2,
      0,
      10,
      0,
      0x02,
      0x00,
      0x02,
      0x00,
      0x0A,
      0,
      0x84,
      0x03,
      0xEC,
      0xFF,  //
      3,
      1,
      5,
      0,
      7,
      0,
      2,
      'n',
      '1',  // A note's link, to chapter 7.
      1,
      0,
      1,
      0,
      'c',  //
      4,
      0,
      0,
      0,  //
      5,
      0,
      17,
      0,
      9,
      0,
      1,
      0,
      64,
      0,
      0,
      0,
      0,
      0,
      0,
      0,
      80,
      0,
      0,
      0,
      'x',  //
      6,
      0,
      8,
      0,
      4,
      0,
      0,
      0,
  };
  EXPECT_EQ(Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                  bytes.begin() + static_cast<std::ptrdiff_t>(at + paragraph.size())),
            paragraph);
  at += paragraph.size();
  EXPECT_EQ(U32(bytes, at), Crc(bytes, second, at));
  at += 4;
  const std::size_t third = at;
  const Bytes rule = {5, 0, 0, 0, 6, 0, 8, 0, 1, 0, 0, 0};  // A rule counts one character.
  EXPECT_EQ(Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                  bytes.begin() + static_cast<std::ptrdiff_t>(at + rule.size())),
            rule);
  at += rule.size();
  EXPECT_EQ(U32(bytes, at), Crc(bytes, third, at));
  at += 4;

  // The one index page: its head, and a record for each block.
  EXPECT_EQ(Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(at + 4)),
            (Bytes{0xF0, 0, 48, 0}));
  const std::size_t index = at + 4;
  const std::array<std::array<std::uint32_t, 5>, 3> records = {{{0, 0, 100, 2, 2},
                                                                {static_cast<std::uint32_t>(second), 3, 180, 1, 0},
                                                                {static_cast<std::uint32_t>(third), 7, 260, 5, 0}}};
  for (std::size_t i = 0; i < 3; ++i) {
    const std::size_t entry = index + (i * 16);
    EXPECT_EQ(U32(bytes, entry), records.at(i).at(0)) << i;
    EXPECT_EQ(U32(bytes, entry + 4), records.at(i).at(1)) << i;
    EXPECT_EQ(U32(bytes, entry + 8), records.at(i).at(2)) << i;
    EXPECT_EQ(bytes.at(entry + 12), records.at(i).at(3)) << i;
    EXPECT_EQ(bytes.at(entry + 13), records.at(i).at(4)) << "the low byte of its breaking bits";
    EXPECT_EQ(U16(bytes, entry + 14), 0U);
  }
  at = index + 48;
  // The one anchor page: an id before the first block, and one three
  // characters into the second.
  const Bytes anchors = {0xF1, 0, 20, 0, 3, 't', 'o', 'p', 0, 0, 0, 0, 0, 0, 3, 'm', 'i', 'd', 1, 0, 3, 0, 0, 0};
  EXPECT_EQ(Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                  bytes.begin() + static_cast<std::ptrdiff_t>(at + anchors.size())),
            anchors);
  const std::size_t anchorPage = at + 4;
  at += anchors.size();
  // The page of characters: one row, the first, with O, a, b, c, e and n
  // of the text, and not the x that stands for the picture.
  Bytes characters = {0xF3, 1, 34, 0, 0, 0};
  characters.resize(characters.size() + 32);
  const auto bit = [](char letter) { return 1U << (static_cast<unsigned>(letter) % 8U); };
  const auto byteOf = [](char letter) { return 6 + (static_cast<std::size_t>(letter) / 8); };
  characters.at(byteOf('O')) = static_cast<std::uint8_t>(bit('O'));
  characters.at(byteOf('a')) = static_cast<std::uint8_t>(bit('a') | bit('b') | bit('c') | bit('e'));
  characters.at(byteOf('n')) = static_cast<std::uint8_t>(bit('n'));
  EXPECT_EQ(Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                  bytes.begin() + static_cast<std::ptrdiff_t>(at + characters.size())),
            characters);
  const std::size_t charactersPage = at + 4;
  at += characters.size();

  // The directory.
  EXPECT_EQ(record.directoryOffset, at);
  EXPECT_EQ(record.directoryBytes, 24U + 12 + 12 + 8 + 8);
  EXPECT_EQ(record.segmentBytes, at + 64);
  EXPECT_EQ(record.segmentOffset, begin);
  ASSERT_EQ(bytes.size(), at + 64);
  EXPECT_EQ(record.directoryChecksum, Crc(bytes, at, at + 64));
  EXPECT_EQ(U16(bytes, at), 1U);
  EXPECT_EQ(U16(bytes, at + 2), 1U);
  EXPECT_EQ(U16(bytes, at + 4), 1U);
  EXPECT_EQ(U16(bytes, at + 6), 0U);
  EXPECT_EQ(U32(bytes, at + 8), 3U);
  EXPECT_EQ(U32(bytes, at + 12), 8U);
  EXPECT_EQ(U32(bytes, at + 16), 4321U);
  EXPECT_EQ(U16(bytes, at + 20), 0U) << "no table";
  EXPECT_EQ(U16(bytes, at + 22), 1U) << "a row of characters, all of them kept";
  EXPECT_EQ(U32(bytes, at + 24), index);
  EXPECT_EQ(U32(bytes, at + 28), 0U);
  EXPECT_EQ(U32(bytes, at + 32), Crc(bytes, index, index + 48));
  EXPECT_EQ(U32(bytes, at + 36), anchorPage);
  EXPECT_EQ(U16(bytes, at + 40), 20U);
  EXPECT_EQ(U16(bytes, at + 42), 2U);
  EXPECT_EQ(U32(bytes, at + 44), Crc(bytes, anchorPage, anchorPage + 20));
  EXPECT_EQ(
      Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(at + 48), bytes.begin() + static_cast<std::ptrdiff_t>(at + 56)),
      (Bytes{9, 0, 0x80, 0x02, 0xE0, 0x01, 1, 0}));
  EXPECT_EQ(U32(bytes, at + 56), charactersPage);
  EXPECT_EQ(U32(bytes, at + 60), Crc(bytes, charactersPage, charactersPage + 34));

  // And the chapter's record.
  EXPECT_EQ(record.state, ChapterState::kWhole);
  EXPECT_EQ(record.blocks, 3U);
  EXPECT_EQ(record.characters, 8U);
  EXPECT_EQ(record.leftOut, 0U);
  // Its running text by class: the heading's text is left out, "ab" has no
  // class, and "c" is sans.
  EXPECT_EQ(record.classCharacters, (std::array<std::uint32_t, 6>{2, 0, 1, 0, 0, 0}));
  // Every character is in the first row of 256.
  std::array<std::uint8_t, 32> rows{};
  rows[0] = 1;
  EXPECT_EQ(record.characterRows, rows);
}

TEST(Segment, KeepsTheCharactersItsTextUsesAndReportsWhenSomeHadNoRoom) {
  SegmentFixture f;
  f.MakeBundle(3);
  // Text in three rows, one of them past the first 65,536 characters; a byte
  // that is not a character; and a picture whose text is not among them.
  f.WriteAndCommit(
      0, {Begin(SegmentBlockKind::kParagraph, 0), TextOp("ba\xC3\xA9\xE4\xB8\xAD"), TextOp("\xF0\x9D\x90\x80\xFF"),
          PictureOp(1, 0, {}, {}, "\xE2\x82\xAC"), Simple(Op::What::kEnd)});
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.CharacterRows(), 3U);
  EXPECT_TRUE(f.reader.CharactersWhole());
  std::array<std::uint8_t, bn::epub::kCharacterSetBytes> memory{};
  bn::epub::CharacterSet set(memory);
  ASSERT_EQ(f.reader.ReadCharacters(set), SegmentStatus::kOk);
  EXPECT_EQ(Listed(set), (std::set<std::uint32_t>{'a', 'b', 0x00E9, 0x4E2D, 0x1D400}));
  EXPECT_TRUE(set.Whole());
  EXPECT_EQ(f.reader.ReadCharacters(set), SegmentStatus::kOk) << "it may be read again";

  // A character in each of 121 rows: the last one has no room, which counts as
  // one thing left out, and the directory records that.
  std::string text;
  for (std::uint32_t row = 1; row <= bn::epub::kCharacterSetRows + 1; ++row) {
    const std::uint32_t character = row << 8U;  // U+0100 to U+7900, each of three bytes or two.
    if (character < 0x800) {
      text += static_cast<char>(0xC0U | (character >> 6U));
    } else {
      text += static_cast<char>(0xE0U | (character >> 12U));
      text += static_cast<char>(0x80U | ((character >> 6U) & 0x3FU));
    }
    text += static_cast<char>(0x80U | (character & 0x3FU));
  }
  f.WriteAndCommit(1, {Begin(SegmentBlockKind::kParagraph, 0), TextOp(text), Simple(Op::What::kEnd)});
  BundleChapter record;
  ASSERT_EQ(f.bundle.ReadChapter(1, record), BundleStatus::kOk);
  EXPECT_EQ(record.leftOut, 1U);
  ASSERT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.CharacterRows(), bn::epub::kCharacterSetRows);
  EXPECT_FALSE(f.reader.CharactersWhole());
  set.Clear();
  ASSERT_EQ(f.reader.ReadCharacters(set), SegmentStatus::kOk);
  EXPECT_EQ(set.Count(), bn::epub::kCharacterSetRows);
  EXPECT_FALSE(set.Has(static_cast<std::uint32_t>(bn::epub::kCharacterSetRows + 1) << 8U)) << "the row with no room";
  EXPECT_FALSE(set.Whole());

  // A chapter with no text has no page, and reading its characters reads
  // nothing.
  f.WriteAndCommit(2, {Begin(SegmentBlockKind::kRule, 0), Simple(Op::What::kEnd)});
  ASSERT_EQ(f.OpenChapter(2), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.CharacterRows(), 0U);
  EXPECT_TRUE(f.reader.CharactersWhole());
  set.Clear();
  const std::size_t reads = f.storage.reads.size();
  ASSERT_EQ(f.reader.ReadCharacters(set), SegmentStatus::kOk);
  EXPECT_EQ(f.storage.reads.size(), reads);
  EXPECT_EQ(set.Rows(), 0U);
}

TEST(Segment, KeepsNoCharactersWhenTheWriterHasNoMemoryForThem) {
  SegmentFixture f(false);
  f.MakeBundle(2);
  // Text: the directory records that its characters were not kept, which does
  // not count as something left out of the chapter, and there is no page of
  // them.
  f.WriteAndCommit(0,
                   {Begin(SegmentBlockKind::kParagraph, 0), TextOp("ba\xC3\xA9\xE4\xB8\xAD"), Simple(Op::What::kEnd)});
  BundleChapter record;
  ASSERT_EQ(f.bundle.ReadChapter(0, record), BundleStatus::kOk);
  EXPECT_EQ(record.leftOut, 0U);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.CharacterRows(), 0U);
  EXPECT_FALSE(f.reader.CharactersWhole());
  EXPECT_FALSE(f.reader.CharactersKept());
  std::array<std::uint8_t, bn::epub::kCharacterSetBytes> memory{};
  bn::epub::CharacterSet set(memory);
  const std::size_t reads = f.storage.reads.size();
  ASSERT_EQ(f.reader.ReadCharacters(set), SegmentStatus::kOk);
  EXPECT_EQ(f.storage.reads.size(), reads);
  EXPECT_EQ(set.Rows(), 0U);
  EXPECT_FALSE(set.Whole());

  // No text: the directory records that there are no characters, as a writer
  // that keeps them would.
  f.WriteAndCommit(1, {Begin(SegmentBlockKind::kRule, 0), Simple(Op::What::kEnd)});
  ASSERT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.CharacterRows(), 0U);
  EXPECT_TRUE(f.reader.CharactersWhole());
  EXPECT_TRUE(f.reader.CharactersKept());
}

TEST(Segment, ContainsWhatWasWrittenForAnyChapter) {
  for (const std::uint32_t seed : {1U, 2U, 3U, 6U}) {
    SegmentFixture f;
    f.MakeBundle(4);
    // The languages that a style item may name, numbered in the order that the
    // writer received them.
    ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
    const std::size_t blocks = seed == 6 ? 0 : 60 + (seed * 90);
    const std::vector<Op> ops = MakeChapter(seed, blocks, 3);
    const Want want = Expected(ops);
    f.segmentBegin = f.bundle.DataEnd();
    for (const std::string_view tag : {"fr", "grc", "en-GB", "fr"}) {
      const std::uint8_t number = f.writer.Language(tag);
      EXPECT_EQ(number, tag == "fr" ? 1 : tag == "grc" ? 2 : 3);
    }
    SegmentStatus status = SegmentStatus::kOk;
    for (std::size_t i = 0; i < ops.size() && status == SegmentStatus::kOk; ++i) {
      status = f.Give(ops[i]);
    }
    ASSERT_EQ(status, SegmentStatus::kOk) << seed;
    EXPECT_EQ(f.writer.Blocks(), want.blocks.size());
    EXPECT_EQ(f.writer.Characters(), want.characters);
    ASSERT_EQ(f.writer.BeginEndBlocks(), SegmentStatus::kOk);
    while (f.writer.Step()) {
    }
    ASSERT_EQ(f.writer.Pictures(), want.pictures.size());
    std::size_t place = 0;
    for (const std::uint16_t number : want.pictures) {
      EXPECT_EQ(f.writer.PictureNumber(place), number) << "the pictures in the order of their numbers";
      if (number % 3 != 0) {
        ASSERT_EQ(f.writer.SetPictureSize(place, static_cast<std::uint16_t>(100 + number),
                                          static_cast<std::uint16_t>(200 + number)),
                  SegmentStatus::kOk);
      }
      ++place;
    }
    ASSERT_EQ(f.writer.BeginFinish(ChapterState::kCutShort, 9, 777'000), SegmentStatus::kOk);
    while (f.writer.Step()) {
    }
    ASSERT_EQ(f.writer.Status(), SegmentStatus::kOk);
    const BundleChapter record = f.writer.Chapter();
    EXPECT_EQ(record.state, ChapterState::kCutShort);
    EXPECT_EQ(record.reason, 9);
    EXPECT_EQ(record.blocks, want.blocks.size());
    EXPECT_EQ(record.characters, want.characters);
    EXPECT_EQ(record.leftOut, 0U);
    EXPECT_EQ(record.segmentOffset + record.segmentBytes, f.OnCard().size());

    // The bytes, read here by the format alone.
    const Walked walked = Walk(f.OnCard(), record);
    EXPECT_TRUE(walked.wrong.empty()) << seed << ": " << (walked.wrong.empty() ? "" : walked.wrong.front());
    EXPECT_TRUE(BlockChecksumsHold(f.OnCard(), record)) << seed;
    EXPECT_EQ(walked.blocksSaid, want.blocks.size());
    EXPECT_EQ(walked.charactersSaid, want.characters);
    EXPECT_EQ(walked.sourceBytes, 777'000U);
    EXPECT_EQ(walked.indexPages, (want.blocks.size() + 255) / 256);
    ASSERT_EQ(walked.blocks.size(), want.blocks.size());
    for (std::size_t i = 0; i < want.blocks.size(); ++i) {
      ExpectSameBlock(walked.blocks[i], want.blocks[i], i);
      EXPECT_EQ(walked.blocks[i].source, want.blocks[i].source) << i;
      EXPECT_EQ(walked.index.at(i).at(4),
                (want.blocks[i].style.has & bn::epub::kBlockBreaking) != 0 ? want.blocks[i].style.breaking & 0xFFU : 0U)
          << i;
    }
    EXPECT_TRUE(walked.anchors == want.anchors) << seed;
    EXPECT_TRUE(walked.tables == want.tables) << seed;
    EXPECT_EQ(walked.languages, (std::vector<std::string>{"fr", "grc", "en-GB"}));
    ASSERT_EQ(walked.pictures.size(), want.pictures.size());
    place = 0;
    for (const std::uint16_t number : want.pictures) {
      const bool sized = number % 3 != 0;
      EXPECT_EQ(walked.pictures.at(place), (std::array<std::uint32_t, 4>{number, sized ? 100U + number : 0U,
                                                                         sized ? 200U + number : 0U, sized ? 1U : 0U}))
          << number;
      ++place;
    }
    // The writer joins text passed in several pieces into items of at most a
    // kilobyte.
    for (const std::size_t length : walked.textItems) {
      EXPECT_LE(length, 1020U);
    }
    EXPECT_LE(f.mostWrites, 2U);

    // Once committed, it is a chapter of the bundle, and the segment reader
    // returns the same blocks, one after another from the first.
    ASSERT_EQ(f.bundle.Commit(2, record), BundleStatus::kOk);
    ASSERT_EQ(f.OpenBundle(), BundleStatus::kOk);
    ASSERT_EQ(f.OpenChapter(2), SegmentStatus::kOk);
    EXPECT_EQ(f.reader.Blocks(), want.blocks.size());
    EXPECT_EQ(f.reader.Characters(), want.characters);
    EXPECT_EQ(f.reader.SourceBytes(), 777'000U);
    EXPECT_EQ(f.reader.IndexedBlocks(), want.blocks.size());
    EXPECT_EQ(f.reader.Languages(), 3U);
    EXPECT_EQ(f.reader.Language(0), "");
    EXPECT_EQ(f.reader.Language(1), "fr");
    EXPECT_EQ(f.reader.Language(2), "grc");
    EXPECT_EQ(f.reader.Language(3), "en-GB");
    EXPECT_EQ(f.reader.Language(4), "");
    ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
    for (std::size_t i = 0; i < want.blocks.size(); ++i) {
      WantBlock got;
      ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk) << "block " << i << " of chapter " << seed;
      ExpectSameBlock(got, want.blocks[i], i);
      EXPECT_EQ(f.lastBlockIndex, i);
      EXPECT_EQ(f.lastBlockOffset, walked.blockOffsets.at(i));
    }
    WantBlock none;
    EXPECT_EQ(f.ReadWholeBlock(none), SegmentStatus::kEnd);
    EXPECT_EQ(f.reader.UnknownItems(), 0U);

    // Each picture, by its number and by its place.
    place = 0;
    for (const std::uint16_t number : want.pictures) {
      SegmentPicture picture;
      bool found = false;
      ASSERT_EQ(f.reader.ReadPicture(number, picture, found), SegmentStatus::kOk);
      ASSERT_TRUE(found) << number;
      EXPECT_EQ(picture.number, number);
      EXPECT_EQ(picture.sized, number % 3 != 0);
      EXPECT_EQ(picture.width, number % 3 != 0 ? 100 + number : 0);
      EXPECT_EQ(picture.height, number % 3 != 0 ? 200 + number : 0);
      SegmentPicture byPlace;
      ASSERT_EQ(f.reader.ReadPictureAt(place, byPlace), SegmentStatus::kOk);
      EXPECT_EQ(byPlace.number, number);
      EXPECT_EQ(byPlace.width, picture.width);
      ++place;
    }
    SegmentPicture picture;
    bool found = true;
    ASSERT_EQ(f.reader.ReadPicture(50, picture, found), SegmentStatus::kOk);
    EXPECT_FALSE(found) << "a picture the chapter does not show";
  }
}

TEST(SegmentReader, FindsAPlaceByItsBlockItsCharactersItsSourceAndItsId) {
  SegmentFixture f;
  f.MakeBundle(2);
  const std::vector<Op> ops = MakeChapter(11, 900, 0, false);
  const Want want = Expected(ops);
  f.WriteAndCommit(1, ops, 5'000'000);
  ASSERT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.IndexPages(), 4U);
  const Walked walked = Walk(f.OnCard(), f.writer.Chapter());
  ASSERT_TRUE(walked.wrong.empty());

  const auto expectPlace = [&](std::size_t block, const std::string& what) {
    const SegmentPlace& place = f.reader.Place();
    ASSERT_TRUE(place.found) << what;
    EXPECT_FALSE(place.atEnd) << what;
    EXPECT_EQ(place.block, block) << what;
    EXPECT_EQ(place.offset, walked.blockOffsets.at(block)) << what;
    EXPECT_EQ(place.charactersBefore, want.blocks.at(block).charactersBefore) << what;
    EXPECT_EQ(place.source, want.blocks.at(block).source) << what;
    EXPECT_EQ(place.kind, want.blocks.at(block).kind) << what;
  };

  // By its number: two steps, one for the page's entry and one for the page.
  for (const std::size_t block : {0U, 1U, 255U, 256U, 257U, 511U, 640U, 899U}) {
    ASSERT_EQ(f.reader.BeginFindBlock(static_cast<std::uint32_t>(block)), SegmentStatus::kOk);
    EXPECT_EQ(f.Steps(), 2);
    ASSERT_EQ(f.reader.Status(), SegmentStatus::kOk);
    expectPlace(block, "block " + std::to_string(block));
    EXPECT_EQ(f.reader.Place().into, 0U);
    // And the segment reader reads the block from there.
    ASSERT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kOk);
    WantBlock got;
    ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
    ExpectSameBlock(got, want.blocks.at(block), block);
  }
  ASSERT_EQ(f.reader.FindBlock(900), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found) << "a block the chapter does not have";

  // By its characters: the first and the last of every block, and what is
  // past the end.
  for (std::size_t block = 0; block < want.blocks.size(); block += 7) {
    const WantBlock& wanted = want.blocks[block];
    for (const std::uint32_t into : {0U, wanted.characters / 2, wanted.characters - 1}) {
      ASSERT_EQ(f.reader.BeginFindCharacters(wanted.charactersBefore + into), SegmentStatus::kOk);
      EXPECT_EQ(f.Steps(), 2);
      ASSERT_EQ(f.reader.Status(), SegmentStatus::kOk);
      expectPlace(block, "the characters of block " + std::to_string(block));
      EXPECT_EQ(f.reader.Place().into, into);
    }
  }
  for (const std::uint32_t past : {want.characters, want.characters + 1, 0xFFFFFFFFU}) {
    ASSERT_EQ(f.reader.FindCharacters(past), SegmentStatus::kOk);
    EXPECT_TRUE(f.reader.Place().found);
    EXPECT_TRUE(f.reader.Place().atEnd);
    EXPECT_EQ(f.reader.Place().block, 900U);
    EXPECT_EQ(f.reader.Place().charactersBefore, want.characters);
    EXPECT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kMisused) << "there is no block at the end";
  }

  // By where the block began in the source: the last block that began at or
  // before the position. At most nine steps for four pages.
  int mostSteps = 0;
  std::vector<std::size_t> looked = {256, 257, 512, 768};  // The first block of each page, which the search turns on.
  for (std::size_t block = 0; block < want.blocks.size(); block += 5) {
    looked.push_back(block);
  }
  for (const std::size_t block : looked) {
    // The last block with this one's source, where several have the same.
    std::size_t last = block;
    while (last + 1 < want.blocks.size() && want.blocks[last + 1].source == want.blocks[block].source) {
      ++last;
    }
    const std::uint32_t next =
        last + 1 < want.blocks.size() ? want.blocks[last + 1].source : want.blocks[last].source + 1000;
    for (const std::uint32_t source : {want.blocks[block].source, next - 1}) {
      ASSERT_EQ(f.reader.BeginFindSource(source), SegmentStatus::kOk);
      mostSteps = std::max(mostSteps, f.Steps());
      ASSERT_EQ(f.reader.Status(), SegmentStatus::kOk);
      expectPlace(last, "the source of block " + std::to_string(block));
    }
  }
  EXPECT_LE(mostSteps, 6);
  EXPECT_GE(mostSteps, 4);
  ASSERT_EQ(f.reader.FindSource(0), SegmentStatus::kOk);
  expectPlace(0, "a place before the first block");
  ASSERT_EQ(f.reader.FindSource(0xFFFFFFFFU), SegmentStatus::kOk);
  expectPlace(899, "a place after the last");

  // By its id: each, and the first where a name comes twice.
  ASSERT_GT(want.anchors.size(), 100U);
  ASSERT_GT(f.reader.AnchorPages(), 1U);
  for (std::size_t i = 0; i < want.anchors.size(); i += 3) {
    const WantAnchor& anchor = want.anchors[i];
    ASSERT_EQ(f.reader.BeginFindAnchor(anchor.name), SegmentStatus::kOk);
    f.Steps();
    ASSERT_EQ(f.reader.Status(), SegmentStatus::kOk);
    if (anchor.block == want.blocks.size()) {
      EXPECT_TRUE(f.reader.Place().atEnd) << anchor.name;
      EXPECT_EQ(f.reader.Place().charactersBefore, want.characters);
      continue;
    }
    expectPlace(anchor.block, anchor.name);
    EXPECT_EQ(f.reader.Place().into, anchor.into) << anchor.name;
  }
  ASSERT_EQ(f.reader.FindAnchor("no-such-id"), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found);
  ASSERT_EQ(f.reader.FindAnchor(""), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found);
  ASSERT_EQ(f.reader.FindAnchor(std::string(256, 'x')), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found);
}

TEST(SegmentReader, BeginsAnotherSearchOnceItHasGivenOneUpBetweenAnyTwoSteps) {
  SegmentFixture f;
  f.MakeBundle(2);
  f.WriteAndCommit(1, MakeChapter(11, 900, 0, false), 5'000'000);
  for (int given = 0; given < 2; ++given) {
    ASSERT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
    ASSERT_EQ(f.reader.BeginFindBlock(640), SegmentStatus::kOk);
    for (int step = 0; step < given; ++step) {
      ASSERT_TRUE(f.reader.Step());
    }
    EXPECT_EQ(f.reader.BeginFindBlock(257), SegmentStatus::kMisused) << "one is under way";
    f.reader.GiveUp();
    EXPECT_EQ(f.reader.Status(), SegmentStatus::kMisused);
    EXPECT_FALSE(f.reader.Step());
    EXPECT_TRUE(f.reader.IsOpen());
    ASSERT_EQ(f.reader.FindBlock(257), SegmentStatus::kOk);
    EXPECT_EQ(f.reader.Place().block, 257U);
    // With nothing under way, it changes nothing.
    f.reader.GiveUp();
    EXPECT_EQ(f.reader.Status(), SegmentStatus::kOk);
    EXPECT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kOk);
    WantBlock got;
    EXPECT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  }
  // An opening that is given up leaves the segment closed.
  BundleChapter record;
  ASSERT_EQ(f.bundle.ReadChapter(1, record), BundleStatus::kOk);
  ASSERT_EQ(f.reader.BeginOpen(f.file, record), SegmentStatus::kOk);
  f.reader.GiveUp();
  EXPECT_FALSE(f.reader.Step());
  EXPECT_FALSE(f.reader.IsOpen());
  EXPECT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
}

TEST(SegmentReader, ReturnsThePlacesOfOtherBlocksFromTheIndexPageItHolds) {
  SegmentFixture f;
  f.MakeBundle(2);
  const std::vector<Op> ops = MakeChapter(12, 900, 0, false);
  const Want want = Expected(ops);
  f.WriteAndCommit(1, ops, 5'000'000);
  ASSERT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.IndexPages(), 4U);
  const Walked walked = Walk(f.OnCard(), f.writer.Chapter());
  ASSERT_TRUE(walked.wrong.empty());

  // The segment reader holds no index page until a search has found a block.
  SegmentPlace place;
  EXPECT_FALSE(f.reader.PlaceInHand(0, place));

  // Block 300 is in the index's second page, which has blocks 256 to 511:
  // `PlaceInHand()` returns the place of each of those as a search for it
  // would, and reads nothing.
  ASSERT_EQ(f.reader.FindBlock(300), SegmentStatus::kOk);
  const std::size_t reads = f.storage.reads.size();
  for (std::uint32_t block = 256; block < 512; ++block) {
    ASSERT_TRUE(f.reader.PlaceInHand(block, place)) << block;
    EXPECT_TRUE(place.found) << block;
    EXPECT_FALSE(place.atEnd) << block;
    EXPECT_EQ(place.block, block);
    EXPECT_EQ(place.into, 0U) << block;
    EXPECT_EQ(place.offset, walked.blockOffsets.at(block)) << block;
    EXPECT_EQ(place.charactersBefore, want.blocks.at(block).charactersBefore) << block;
    EXPECT_EQ(place.source, want.blocks.at(block).source) << block;
    EXPECT_EQ(place.kind, want.blocks.at(block).kind) << block;
  }
  EXPECT_EQ(f.storage.reads.size(), reads);
  // Not a block of another page, nor one that the chapter does not have.
  for (const std::uint32_t block : {0U, 255U, 512U, 899U, 900U, 70000U}) {
    EXPECT_FALSE(f.reader.PlaceInHand(block, place)) << block;
    EXPECT_FALSE(place.found) << block;
  }
  // The place it returns is one that the segment reader can read a block from.
  ASSERT_TRUE(f.reader.PlaceInHand(511, place));
  ASSERT_EQ(f.reader.Seek(place), SegmentStatus::kOk);
  // Seeking reads nothing, and the segment reader still holds the page.
  EXPECT_TRUE(f.reader.PlaceInHand(256, place));
  WantBlock got;
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  ExpectSameBlock(got, want.blocks.at(511), 511);
  // Once it has read anything, it no longer holds the page.
  EXPECT_FALSE(f.reader.PlaceInHand(300, place));

  // The last page of the index has fewer blocks than a page holds.
  ASSERT_EQ(f.reader.FindBlock(899), SegmentStatus::kOk);
  EXPECT_TRUE(f.reader.PlaceInHand(768, place));
  EXPECT_EQ(place.offset, walked.blockOffsets.at(768));
  EXPECT_FALSE(f.reader.PlaceInHand(900, place));
  EXPECT_FALSE(f.reader.PlaceInHand(767, place));
  // A search that found no block leaves no page held, and nor does a search
  // that is still under way.
  ASSERT_EQ(f.reader.FindBlock(900), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.PlaceInHand(899, place));
  ASSERT_EQ(f.reader.BeginFindBlock(10), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.PlaceInHand(10, place));
  EXPECT_EQ(f.Steps(), 2);
  EXPECT_TRUE(f.reader.PlaceInHand(11, place));
  // A search for a block by the chapter's characters also finds it in a page of
  // the index, and holds that page.
  ASSERT_EQ(f.reader.FindCharacters(want.blocks.at(600).charactersBefore), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.Place().block, 600U);
  ASSERT_TRUE(f.reader.PlaceInHand(601, place));
  EXPECT_EQ(place.offset, walked.blockOffsets.at(601));
  // And it holds nothing once the chapter has been closed.
  f.reader.Close();
  EXPECT_FALSE(f.reader.PlaceInHand(601, place));
}

TEST(SegmentReader, FindsTheFirstOfTwoIdsWithOneNameAndPlacesAnIdBetweenBlocksAtTheNext) {
  SegmentFixture f;
  f.MakeBundle(1);
  const std::vector<Op> ops = {
      Begin(SegmentBlockKind::kParagraph, 10),
      TextOp("first"),
      AnchorOp("twice"),
      Simple(Op::What::kEnd),
      AnchorOp("between"),
      AnchorOp(""),
      AnchorOp("twice"),
      Begin(SegmentBlockKind::kParagraph, 20),
      TextOp("second"),
      Simple(Op::What::kEnd),
      AnchorOp("after"),
  };
  f.WriteAndCommit(0, ops);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.FindAnchor("twice"), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().block, 0U);
  EXPECT_EQ(f.reader.Place().into, 5U);
  ASSERT_EQ(f.reader.FindAnchor("between"), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().block, 1U);
  EXPECT_EQ(f.reader.Place().into, 0U);
  EXPECT_EQ(f.reader.Place().charactersBefore, 5U);
  ASSERT_EQ(f.reader.FindAnchor("after"), SegmentStatus::kOk);
  EXPECT_TRUE(f.reader.Place().found);
  EXPECT_TRUE(f.reader.Place().atEnd);
  EXPECT_EQ(f.reader.Place().block, 2U);
  EXPECT_EQ(f.reader.Place().charactersBefore, 11U);
  // A name of no bytes was no id: three were kept.
  const Walked walked = Walk(f.OnCard(), f.writer.Chapter());
  EXPECT_EQ(walked.anchors.size(), 4U);
}

TEST(SegmentReader, GathersOnlyAdjacentTextThatFitsAndLeavesTheNextItemForTheCaller) {
  const std::string full(bn::epub::kSegmentMostText, 'a');
  for (const bool overflow : {false, true}) {
    SegmentFixture f;
    f.MakeBundle(1);
    std::vector<Op> ops{Begin(SegmentBlockKind::kParagraph, 0), TextOp(full)};
    if (overflow) {
      ops.push_back(TextOp("b"));
    }
    ops.push_back(Simple(Op::What::kEnd));
    f.WriteAndCommit(0, ops);
    ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
    ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
    SegmentBlock head;
    ASSERT_EQ(f.reader.ReadBlock(head), SegmentStatus::kOk);
    SegmentItem item;
    ASSERT_EQ(f.reader.NextItem(item), SegmentStatus::kOk);
    ASSERT_EQ(item.kind, ItemKind::kText);
    ASSERT_LT(item.text.size(), full.size());
    bool ends = false;
    for (;;) {
      const auto length = item.text.size();
      const auto before = f.storage.reads.size();
      const auto status = f.reader.GatherText(item.text, ends);
      f.CheckReads(before);
      if (status == SegmentStatus::kOk) {
        break;
      }
      ASSERT_EQ(status, SegmentStatus::kMore);
      ASSERT_GT(item.text.size(), length);
      ASSERT_LE(item.text.size(), full.size());
      EXPECT_FALSE(ends);
    }
    EXPECT_EQ(ends, !overflow);
    std::string text(item.text);
    ASSERT_EQ(f.reader.NextItem(item), SegmentStatus::kOk);
    if (overflow) {
      ASSERT_EQ(item.kind, ItemKind::kText);
      text.append(item.text);
      ASSERT_EQ(f.reader.NextItem(item), SegmentStatus::kOk);
    }
    EXPECT_EQ(item.kind, ItemKind::kEnd);
    EXPECT_EQ(text, overflow ? full + "b" : full);
    EXPECT_EQ(item.characters, text.size());
  }
}

TEST(SegmentWriter, SplitsLongTextIntoItemsBetweenCharactersAndRecordsTheRowsTheTextUses) {
  SegmentFixture f;
  f.MakeBundle(1);
  // Characters of three bytes, passed so that the room left in an item is one
  // or two bytes short of a character; then text that is not characters.
  std::string text;
  for (int i = 0; i < 2000; ++i) {
    text += "\xE6\xBC\xA2";
  }
  std::vector<Op> ops = {Begin(SegmentBlockKind::kParagraph, 0), TextOp("a")};
  for (std::size_t at = 0; at < text.size(); at += 3000) {
    ops.push_back(TextOp(text.substr(at, 3000)));
  }
  ops.push_back(Simple(Op::What::kEnd));
  ops.push_back(Begin(SegmentBlockKind::kParagraph, 1));
  ops.push_back(TextOp(std::string(3000, '\x80')));
  ops.push_back(TextOp("\xF0\x9F\x98\x80 \xCE\xB1 z"));
  ops.push_back(Simple(Op::What::kEnd));
  ASSERT_EQ(f.Write(ops), SegmentStatus::kOk);
  const Walked walked = Walk(f.OnCard(), f.writer.Chapter());
  // No cut of the second block's first text can be right: the walk reports
  // that, and nothing else.
  for (const std::string& wrong : walked.wrong) {
    EXPECT_EQ(wrong, "a text item is empty, or begins or ends part way through a character");
  }
  ASSERT_EQ(walked.blocks.size(), 2U);
  ASSERT_EQ(walked.blocks[0].items.size(), 1U);
  EXPECT_EQ(walked.blocks[0].items[0].text, "a" + text);
  EXPECT_EQ(walked.blocks[0].characters, 6001U);
  // One byte and 339 characters of three bytes are 1,018 bytes: the first item
  // ends there, two bytes short, and the others end at 1,020.
  ASSERT_GE(walked.textItems.size(), 6U);
  EXPECT_EQ(walked.textItems[0], 1018U);
  EXPECT_EQ(walked.textItems[1], 1020U);
  EXPECT_EQ(walked.blocks[1].characters, 3000U + 9);

  // The rows of 256 that hold its characters: 'a', ' ' and 'z' in the first,
  // alpha in the fourth, the Chinese character in row 0x6F, and the face, which
  // is past the first 65,536, in the last.
  std::array<std::uint8_t, 32> rows{};
  rows[0] = 0x09;
  rows[0x6F / 8] = static_cast<std::uint8_t>(1U << (0x6FU % 8U));
  rows[31] = 0x80;
  EXPECT_EQ(f.writer.Chapter().characterRows, rows);

  // The writer rejects more text in one call than an item may hold.
  ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kOk);
  EXPECT_EQ(f.writer.Text(std::string(4088, 'x')), SegmentStatus::kOk);
  EXPECT_EQ(f.writer.Text(std::string(4089, 'x')), SegmentStatus::kMisused);
}

TEST(SegmentWriter, WritesAPageFromWhicheverCallFillsOne) {
  // A chapter of one block, of each length that leaves from 0 to 40 bytes short
  // of a page before its directory, so that the text, the block's end, the
  // index page, the first bytes of the directory, or none of them fills the
  // page. Each is a segment that reads back, written in pages that follow one
  // another.
  for (std::size_t bytes = 4010; bytes <= 4060; ++bytes) {
    SegmentFixture f;
    f.MakeBundle(1);
    const std::vector<Op> ops = {Begin(SegmentBlockKind::kParagraph, 7), TextOp(std::string(bytes, 'x')),
                                 Simple(Op::What::kEnd)};
    ASSERT_EQ(f.Write(ops, 99), SegmentStatus::kOk) << bytes;
    const BundleChapter record = f.writer.Chapter();
    // The block's head, four text items with their heads, and its end; then the
    // index page with its head, and the page of characters, of one row, with
    // its head.
    EXPECT_EQ(record.directoryOffset, 4 + (4 * 4) + bytes + 12 + 4 + 16 + 4 + 34) << bytes;
    EXPECT_EQ(f.OnCard().size(), record.segmentOffset + record.segmentBytes) << bytes;
    const Walked walked = Walk(f.OnCard(), record);
    EXPECT_TRUE(walked.wrong.empty()) << bytes << ": " << (walked.wrong.empty() ? "" : walked.wrong.front());
    ASSERT_EQ(f.bundle.Commit(0, record), BundleStatus::kOk) << bytes;
    ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk) << bytes;
    ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
    WantBlock got;
    ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk) << bytes;
    EXPECT_EQ(got.characters, bytes);
  }
}

// A block's style in a table cell: its column, how many columns it spans, how
// deeply it is nested in tables, and how far back its table begins.
BlockStyle CellStyle(std::uint16_t column, std::uint8_t span, std::uint8_t depth, std::uint16_t tableStart) {
  BlockStyle style;
  style.has = bn::epub::kBlockTable | bn::epub::kBlockTableStart;
  style.column = column;
  style.columnSpan = span;
  style.tableDepth = depth;
  style.tableStart = tableStart;
  return style;
}

TEST(SegmentWriter, MeasuresEachTablesColumnsSoThatTheSegmentReaderReturnsThem) {
  SegmentFixture f;
  f.MakeBundle(2);
  const auto cell = [](std::vector<Op>& ops, std::uint16_t column, std::uint8_t span, std::uint8_t depth,
                       std::uint16_t tableStart, const std::vector<std::string>& pieces, bool picture = false) {
    ops.push_back(Begin(SegmentBlockKind::kTableCell, 0, CellStyle(column, span, depth, tableStart)));
    for (const std::string& piece : pieces) {
      ops.push_back(TextOp(piece));
    }
    if (picture) {
      ops.push_back(PictureOp(3, bn::epub::kPictureInLine, {}, {}, "alt"));
    }
    ops.push_back(Simple(Op::What::kEnd));
  };
  std::vector<Op> ops;
  ops.push_back(Begin(SegmentBlockKind::kParagraph, 0));
  ops.push_back(TextOp("before the tables"));
  ops.push_back(Simple(Op::What::kEnd));
  // A table from block 1: a word passed in two pieces; a tab between words, and
  // a picture that continues the word before it; a cell that spans two columns
  // and a block one table deeper, which are not measured; a column past the
  // sixteenth, which counts as the last; and a character of two bytes, which
  // counts as one.
  cell(ops, 0, 1, 1, 0, {"GUILD", "ENSTERN speaks"});
  cell(ops, 1, 1, 1, 1, {"a b c\tdef"}, true);
  cell(ops, 1, 2, 1, 2, {"a cell across two columns of the table"});
  cell(ops, 0, 1, 2, 3, {"a block in a table inside a cell"});
  cell(ops, 20, 1, 1, 4, {"xy"});
  cell(ops, 1, 0, 1, 5, {"na\xC3\xAFve"});
  ops.push_back(Begin(SegmentBlockKind::kParagraph, 0));
  ops.push_back(TextOp("between them"));
  ops.push_back(Simple(Op::What::kEnd));
  // A table of one column, which has no page; and one that begins immediately
  // after it and ends with the chapter.
  cell(ops, 0, 1, 1, 0, {"one column"});
  cell(ops, 0, 1, 1, 1, {"only"});
  cell(ops, 0, 1, 1, 0, {"left"});
  cell(ops, 1, 1, 1, 1, {"right side"});
  const Want want = Expected(ops);
  ASSERT_EQ(want.tables.size(), 2U);
  // The expected columns, computed here by hand.
  std::vector<SegmentColumn> first(16);
  first[0] = {.word = 12, .line = 19};
  first[1] = {.word = 5, .line = 10};
  first[15] = {.word = 2, .line = 2};
  EXPECT_TRUE(want.tables[0] == (WantTable{.first = 1, .columns = first}));
  EXPECT_TRUE(want.tables[1] == (WantTable{.first = 10, .columns = {{.word = 4, .line = 4}, {.word = 5, .line = 10}}}));

  f.WriteAndCommit(0, ops);
  EXPECT_EQ(f.writer.Tables(), 2U);
  EXPECT_EQ(f.writer.Chapter().leftOut, 0U);
  const Walked walked = Walk(f.OnCard(), f.writer.Chapter());
  EXPECT_TRUE(walked.wrong.empty()) << (walked.wrong.empty() ? "" : walked.wrong.front());
  EXPECT_TRUE(walked.tables == want.tables);
  EXPECT_TRUE(BlockChecksumsHold(f.OnCard(), f.writer.Chapter()));

  // The segment reader returns each table's columns by the table's first block,
  // and none for a block that does not begin a table with a page; and it skips
  // the pages as it reads the blocks.
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Tables(), 2U);
  std::array<SegmentColumn, 16> columns{};
  std::size_t count = 99;
  for (const WantTable& table : want.tables) {
    ASSERT_EQ(f.reader.ReadColumns(table.first, columns, count), SegmentStatus::kOk);
    ASSERT_EQ(count, table.columns.size());
    EXPECT_TRUE(std::equal(table.columns.begin(), table.columns.end(), columns.begin()));
    EXPECT_TRUE(f.reader.MayHaveColumns(table.first)) << table.first;
  }
  for (const std::uint32_t none : {0U, 2U, 8U, 11U, 400U}) {
    ASSERT_EQ(f.reader.ReadColumns(none, columns, count), SegmentStatus::kOk);
    EXPECT_EQ(count, 0U) << none;
    EXPECT_FALSE(f.reader.MayHaveColumns(none)) << none;
  }
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  for (const WantBlock& block : want.blocks) {
    WantBlock read;
    ASSERT_EQ(f.ReadWholeBlock(read), SegmentStatus::kOk);
    EXPECT_EQ(read.items, block.items);
  }

  // A chapter of seventy tables has pages for the first sixty-four, and the
  // others are counted as left out.
  std::vector<Op> many;
  for (std::uint16_t table = 0; table < 70; ++table) {
    cell(many, 0, 1, 1, 0, {"a"});
    cell(many, 1, 1, 1, 1, {"bb"});
  }
  const Want wantMany = Expected(many);
  EXPECT_EQ(wantMany.tables.size(), 64U);
  EXPECT_EQ(wantMany.tablesLeftOut, 6U);
  f.WriteAndCommit(1, many);
  EXPECT_EQ(f.writer.Chapter().leftOut, 6U);
  const Walked walkedMany = Walk(f.OnCard(), f.writer.Chapter());
  EXPECT_TRUE(walkedMany.wrong.empty()) << (walkedMany.wrong.empty() ? "" : walkedMany.wrong.front());
  EXPECT_TRUE(walkedMany.tables == wantMany.tables);
  ASSERT_EQ(f.OpenChapter(1), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.ReadColumns(126, columns, count), SegmentStatus::kOk);
  EXPECT_EQ(count, 2U);
  ASSERT_EQ(f.reader.ReadColumns(128, columns, count), SegmentStatus::kOk);
  EXPECT_EQ(count, 0U) << "the sixty-fifth table";
  EXPECT_TRUE(f.reader.MayHaveColumns(128)) << "its page is among those left out";
}

TEST(SegmentWriter, WritesAnIndexPageAfterEvery256BlocksAndLeavesBlocksPast65536OutOfTheIndex) {
  SegmentFixture f;
  f.MakeBundle(1);
  // The file already has bytes where the segment will go, as it does after a
  // chapter that was abandoned: the writer writes over them. (And the fake
  // storage is slow to make a file longer.)
  ASSERT_TRUE(f.file.Seek(f.bundle.DataEnd()));
  ASSERT_TRUE(f.file.Write(Bytes(3'000'000, 0xDD)));
  ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
  f.segmentBegin = f.bundle.DataEnd();
  const std::uint32_t blocks = 65536 + 300;
  for (std::uint32_t i = 0; i < blocks; ++i) {
    const std::size_t before = f.storage.written.size();
    ASSERT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, i * 10), SegmentStatus::kOk);
    ASSERT_EQ(f.writer.Text(std::to_string(i)), SegmentStatus::kOk);
    if (i == 65535 || i == 65536 || i == 65600) {
      ASSERT_EQ(f.writer.Anchor("in-" + std::to_string(i)), SegmentStatus::kOk);
    }
    ASSERT_EQ(f.writer.EndBlock(), SegmentStatus::kOk);
    f.CheckWrites(before, 2);
  }
  ASSERT_EQ(f.Give(AnchorOp("after-all")), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.BeginEndBlocks(), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.BeginFinish(ChapterState::kWhole, 0, 0), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.Status(), SegmentStatus::kOk);
  const BundleChapter record = f.writer.Chapter();
  EXPECT_EQ(record.blocks, blocks);
  // 300 blocks and three ids left out: the two in blocks that are not
  // indexed, and the one after them all.
  EXPECT_EQ(record.leftOut, 303U);
  // Every block is there, with 256 index pages among them, all full, and
  // the one page of ids.
  EXPECT_EQ(CountRecords(f.OnCard(), record), (std::array<std::size_t, 3>{blocks, 256, 1}));
  const std::size_t directory = record.segmentOffset + record.directoryOffset;
  EXPECT_EQ(U16(f.OnCard(), directory), 256U);
  EXPECT_EQ(U16(f.OnCard(), directory + 2), 1U);
  EXPECT_EQ(record.directoryBytes, 24U + (256 * 12) + 12 + 8);
  const std::size_t lastIndexPage = record.segmentOffset + U32(f.OnCard(), directory + 24 + (std::size_t{255} * 12));
  EXPECT_EQ(U16(f.OnCard(), lastIndexPage - 2), 4096U) << "the last index page is full";
  EXPECT_EQ(U32(f.OnCard(), lastIndexPage + (std::size_t{255} * 16) + 8), 655350U)
      << "and its last record is of block 65,535";

  // The segment reader reads the blocks past the index by continuing from the
  // last block in it.
  ASSERT_EQ(f.bundle.Commit(0, record), BundleStatus::kOk);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Blocks(), blocks);
  EXPECT_EQ(f.reader.IndexedBlocks(), 65536U);
  EXPECT_EQ(f.reader.IndexPages(), 256U);
  ASSERT_EQ(f.reader.FindBlock(65536), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found);
  ASSERT_EQ(f.reader.FindAnchor("in-65535"), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().block, 65535U);
  EXPECT_EQ(f.reader.Place().into, 5U);
  for (const std::string_view leftOut : {"in-65536", "in-65600", "after-all"}) {
    ASSERT_EQ(f.reader.FindAnchor(leftOut), SegmentStatus::kOk);
    EXPECT_FALSE(f.reader.Place().found) << leftOut;
  }
  ASSERT_EQ(f.reader.FindBlock(65535), SegmentStatus::kOk);
  ASSERT_TRUE(f.reader.Place().found);
  ASSERT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kOk);
  for (std::uint32_t i = 65535; i < blocks; ++i) {
    WantBlock got;
    ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk) << i;
    ASSERT_EQ(got.items.size(), 1U);
    EXPECT_EQ(got.items[0].text, std::to_string(i));
    EXPECT_EQ(f.lastBlockIndex, i);
  }
  WantBlock none;
  EXPECT_EQ(f.ReadWholeBlock(none), SegmentStatus::kEnd);
  // A search by characters for a block past the index finds the last block in
  // the index, and reports how far past that block's start the position is.
  const std::uint32_t characters = record.characters - 2;
  ASSERT_EQ(f.reader.FindCharacters(characters), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().block, 65535U);
  EXPECT_EQ(f.reader.Place().into, characters - f.reader.Place().charactersBefore);
  EXPECT_GT(f.reader.Place().into, 1000U);
  // A source place: the nine steps of 256 pages, twice over, and one.
  ASSERT_EQ(f.reader.BeginFindSource(123'456), SegmentStatus::kOk);
  EXPECT_LE(f.Steps(), 18);
  EXPECT_EQ(f.reader.Place().block, 12345U);
}

TEST(SegmentWriter, LeavesOutAndCountsWhatThereIsNoRoomFor) {
  SegmentFixture f;
  f.MakeBundle(1);
  ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
  f.segmentBegin = f.bundle.DataEnd();
  // Sixteen languages, one with a tag too long: fifteen are kept.
  EXPECT_EQ(f.writer.Language(std::string(24, 'x')), 0);
  EXPECT_EQ(f.writer.Language(""), 0);
  for (int i = 0; i < 15; ++i) {
    EXPECT_EQ(f.writer.Language("l" + std::to_string(i)), i + 1);
  }
  EXPECT_EQ(f.writer.Language("one-more"), 0);
  EXPECT_EQ(f.writer.Language(std::string(23, 'y')), 0) << "(a valid length for a tag, but fifteen are kept already)";
  EXPECT_EQ(f.writer.Language("l7"), 8);
  EXPECT_EQ(f.writer.LeftOut(), 3U);

  // An id with a name too long; and ids enough to fill every page there
  // may be: 128 pages of sixteen ids of 249 bytes each, in a block and
  // between blocks.
  ASSERT_EQ(f.Give(AnchorOp(std::string(256, 'n'))), SegmentStatus::kOk);
  EXPECT_EQ(f.writer.LeftOut(), 4U);
  ASSERT_EQ(f.Give(Begin(SegmentBlockKind::kParagraph, 0)), SegmentStatus::kOk);
  const auto name = [](int number) {
    std::string text = std::to_string(number);
    text.append(249 - text.size(), '.');
    return text;
  };
  for (int i = 0; i < 1000; ++i) {
    ASSERT_EQ(f.Give(TextOp("word ")), SegmentStatus::kOk);
    ASSERT_EQ(f.Give(AnchorOp(name(i))), SegmentStatus::kOk);
  }
  ASSERT_EQ(f.Give(Simple(Op::What::kEnd)), SegmentStatus::kOk);
  for (int i = 1000; i < 2100; ++i) {
    ASSERT_EQ(f.Give(AnchorOp(name(i))), SegmentStatus::kOk);
  }
  EXPECT_EQ(f.writer.LeftOut(), 4U + (2100 - (128 * 16)));

  // And 600 pictures in one block, of which the directory has 512.
  ASSERT_EQ(f.Give(Begin(SegmentBlockKind::kParagraph, 10)), SegmentStatus::kOk);
  for (int i = 0; i < 600; ++i) {
    ASSERT_EQ(f.Give(PictureOp(static_cast<std::uint16_t>(5000 - i), 0, {}, {}, "")), SegmentStatus::kOk);
    ASSERT_EQ(f.Give(PictureOp(bn::epub::kSegmentNoPicture, 0, {}, {}, "")), SegmentStatus::kOk);
  }
  ASSERT_EQ(f.Give(Simple(Op::What::kEnd)), SegmentStatus::kOk);
  f.writer.CountLeftOut(5);
  ASSERT_EQ(f.writer.BeginEndBlocks(), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  EXPECT_EQ(f.writer.Pictures(), 512U);
  ASSERT_EQ(f.writer.BeginFinish(ChapterState::kWhole, 0, 0), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.Status(), SegmentStatus::kOk);
  const BundleChapter record = f.writer.Chapter();
  EXPECT_EQ(record.leftOut, 4U + 52 + 88 + 5);
  const Walked walked = Walk(f.OnCard(), record);
  EXPECT_TRUE(walked.wrong.empty()) << (walked.wrong.empty() ? "" : walked.wrong.front());
  EXPECT_EQ(walked.anchorPages, 128U);
  ASSERT_EQ(walked.anchors.size(), 2048U);
  EXPECT_EQ(walked.anchors[999].block, 0U);
  EXPECT_EQ(walked.anchors[999].into, 5000U);
  EXPECT_EQ(walked.anchors[1000].block, 1U);
  EXPECT_EQ(walked.anchors[2047].name, name(2047));
  EXPECT_EQ(walked.languages.size(), 15U);
  // The pictures in the directory are the first 512 that the writer met, in the
  // order of their numbers.
  ASSERT_EQ(walked.pictures.size(), 512U);
  EXPECT_EQ(walked.pictures.front().at(0), 5000U - 511);
  EXPECT_EQ(walked.pictures.back().at(0), 5000U);
  // The block's 1,200 pictures are all there, and each counts as a character.
  EXPECT_EQ(walked.blocks.at(1).characters, 1200U);

  // A page of ids that fills partway through a block lies between two of the
  // block's items: the segment reader skips it, and the block is whole.
  ASSERT_EQ(f.bundle.Commit(0, record), BundleStatus::kOk);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  WantBlock got;
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  ASSERT_EQ(got.items.size(), 1U);
  EXPECT_EQ(got.items[0].text.size(), 5000U);
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  EXPECT_EQ(got.items.size(), 1200U);
  // The last id kept, and one that was left out.
  const std::string lastKept = name(2047);  // It must outlive the search for it.
  ASSERT_EQ(f.reader.BeginFindAnchor(lastKept), SegmentStatus::kOk);
  EXPECT_EQ(f.Steps(), (2 * 128) + 2) << "every page's entry and the page, and then the block's";
  EXPECT_EQ(f.reader.Place().block, 1U);
  ASSERT_EQ(f.reader.FindAnchor(name(2048)), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found);
}

TEST(SegmentWriter, RejectsCallsOutOfOrderAndKeepsRejecting) {
  SegmentFixture f;
  f.MakeBundle(1);
  const auto begun = [&f] {
    EXPECT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
    return &f.writer;
  };
  // Nothing before Begin(), and a position that is not the start of a sector or
  // is past the file's end.
  EXPECT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kMisused);
  EXPECT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd() + 100), SegmentStatus::kMisused);
  EXPECT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd() + 512), SegmentStatus::kMisused);
  // Too little memory.
  std::vector<std::uint8_t> little(bn::epub::kSegmentWriterBytes - 1);
  SegmentWriter cramped{std::span<std::uint8_t>(little)};
  EXPECT_EQ(cramped.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kMisused);

  EXPECT_EQ(begun()->Text("x"), SegmentStatus::kMisused) << "text outside a block";
  EXPECT_EQ(f.writer.Text("x"), SegmentStatus::kMisused) << "and the writer keeps rejecting";
  EXPECT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kMisused);
  EXPECT_EQ(begun()->EndBlock(), SegmentStatus::kMisused);
  EXPECT_EQ(begun()->BeginBlock(SegmentBlockKind::kHeading, 0, {}, 0), SegmentStatus::kMisused)
      << "a heading with no level";
  EXPECT_EQ(begun()->BeginBlock(SegmentBlockKind::kHeading, 7, {}, 0), SegmentStatus::kMisused);
  EXPECT_EQ(begun()->BeginBlock(SegmentBlockKind::kParagraph, 1, {}, 0), SegmentStatus::kMisused);
  EXPECT_EQ(begun()->BeginBlock(static_cast<SegmentBlockKind>(0), 0, {}, 0), SegmentStatus::kMisused);
  EXPECT_EQ(begun()->BeginBlock(static_cast<SegmentBlockKind>(0xF0), 0, {}, 0), SegmentStatus::kMisused);

  const auto inBlock = [&begun] {
    SegmentWriter* writer = begun();
    EXPECT_EQ(writer->BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kOk);
    return writer;
  };
  EXPECT_EQ(inBlock()->BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kMisused)
      << "a block in a block";
  EXPECT_EQ(inBlock()->LinkEnd(), SegmentStatus::kMisused) << "no link is open";
  EXPECT_EQ(inBlock()->LinkStart(LinkKind::kInside, 0, std::string(256, 'f')), SegmentStatus::kMisused);
  EXPECT_EQ(inBlock()->Picture(1, 0, {}, {}, std::string(256, 'a')), SegmentStatus::kMisused);
  EXPECT_EQ(inBlock()->BeginEndBlocks(), SegmentStatus::kMisused) << "a block is open";
  RunStyle run;
  run.language = 1;
  EXPECT_EQ(inBlock()->Style(run), SegmentStatus::kMisused) << "a language that the writer was never given";
  run.language = 0;
  run.familyClass = 8;
  EXPECT_EQ(inBlock()->Style(run), SegmentStatus::kMisused);
  SegmentWriter* writer = inBlock();
  ASSERT_EQ(writer->LinkStart(LinkKind::kInside, 0, ""), SegmentStatus::kOk);
  EXPECT_EQ(writer->LinkStart(LinkKind::kInside, 0, ""), SegmentStatus::kMisused) << "a link in a link";
  writer = inBlock();
  ASSERT_EQ(writer->LinkStart(LinkKind::kOutside, 0, ""), SegmentStatus::kOk);
  EXPECT_EQ(writer->EndBlock(), SegmentStatus::kMisused) << "a block ended with a link open";

  // The end in its order: the pictures' sizes only after the blocks are ended,
  // to their last step; and a state that a segment can have.
  writer = begun();
  EXPECT_EQ(writer->BeginFinish(ChapterState::kWhole, 0, 0), SegmentStatus::kMisused);
  writer = begun();
  ASSERT_EQ(writer->BeginEndBlocks(), SegmentStatus::kOk);
  EXPECT_EQ(writer->SetPictureSize(0, 1, 1), SegmentStatus::kMisused);
  writer = begun();
  ASSERT_EQ(writer->BeginEndBlocks(), SegmentStatus::kOk);
  while (writer->Step()) {
  }
  EXPECT_EQ(writer->SetPictureSize(0, 1, 1), SegmentStatus::kMisused) << "a picture that does not exist";
  writer = begun();
  ASSERT_EQ(writer->BeginEndBlocks(), SegmentStatus::kOk);
  while (writer->Step()) {
  }
  EXPECT_EQ(writer->BeginFinish(ChapterState::kRefused, 0, 0), SegmentStatus::kMisused);

  // An empty chapter is a segment: a directory, and nothing more.
  writer = begun();
  ASSERT_EQ(writer->BeginEndBlocks(), SegmentStatus::kOk);
  while (writer->Step()) {
  }
  ASSERT_EQ(writer->BeginFinish(ChapterState::kWhole, 0, 55), SegmentStatus::kOk);
  while (writer->Step()) {
  }
  ASSERT_EQ(writer->Status(), SegmentStatus::kOk);
  EXPECT_EQ(writer->Chapter().segmentBytes, 24U);
  EXPECT_EQ(writer->Chapter().directoryOffset, 0U);
  ASSERT_EQ(f.bundle.Commit(0, writer->Chapter()), BundleStatus::kOk);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Blocks(), 0U);
  EXPECT_EQ(f.reader.SourceBytes(), 55U);
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  SegmentBlock block;
  EXPECT_EQ(f.reader.ReadBlock(block), SegmentStatus::kEnd);
  ASSERT_EQ(f.reader.FindCharacters(0), SegmentStatus::kOk);
  EXPECT_TRUE(f.reader.Place().atEnd);
  ASSERT_EQ(f.reader.FindSource(0), SegmentStatus::kOk);
  EXPECT_FALSE(f.reader.Place().found);
}

TEST(SegmentWriter, EndsInAStatusWhenStorageFails) {
  // Storage failing at each of a chapter's writes in turn.
  const std::vector<Op> ops = MakeChapter(21, 50);
  std::size_t writes = 0;
  {
    SegmentFixture f;
    f.MakeBundle(1);
    const std::size_t before = f.storage.written.size();
    ASSERT_EQ(f.Write(ops), SegmentStatus::kOk);
    writes = f.storage.written.size() - before;
  }
  ASSERT_GT(writes, 10U);
  for (std::size_t failing = 0; failing < writes; ++failing) {
    SegmentFixture f;
    f.MakeBundle(1);
    const std::size_t before = f.storage.written.size();
    ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
    SegmentStatus status = SegmentStatus::kOk;
    const auto arm = [&f, before, failing] {
      f.storage.failWrites =
          f.storage.written.size() - before >= failing ? StorageStatus::kNoSpace : StorageStatus::kOk;
    };
    for (std::size_t i = 0; i < ops.size() && status == SegmentStatus::kOk; ++i) {
      arm();
      switch (ops[i].what) {
        case Op::What::kBegin:
          status = f.writer.BeginBlock(ops[i].kind, ops[i].level, ops[i].style, ops[i].source);
          break;
        case Op::What::kText:
          status = f.writer.Text(ops[i].text);
          break;
        case Op::What::kStyle:
          status = f.writer.Style(ops[i].run);
          break;
        case Op::What::kLinkStart:
          status = f.writer.LinkStart(ops[i].link, ops[i].chapter, ops[i].text);
          break;
        case Op::What::kLinkEnd:
          status = f.writer.LinkEnd();
          break;
        case Op::What::kPicture:
          status = f.writer.Picture(ops[i].picture, ops[i].bits, ops[i].width, ops[i].height, ops[i].text);
          break;
        case Op::What::kEnd:
          status = f.writer.EndBlock();
          break;
        case Op::What::kAnchor:
          status = f.writer.Anchor(ops[i].text);
          break;
      }
    }
    if (status == SegmentStatus::kOk) {
      status = f.writer.BeginEndBlocks();
      for (bool more = status == SegmentStatus::kOk; more;) {
        arm();
        more = f.writer.Step();
      }
      status = f.writer.Status();
    }
    if (status == SegmentStatus::kOk) {
      arm();
      status = f.writer.BeginFinish(ChapterState::kWhole, 0, 0);
      for (bool more = status == SegmentStatus::kOk; more;) {
        arm();
        more = f.writer.Step();
      }
      status = f.writer.Status();
    }
    EXPECT_EQ(status, SegmentStatus::kStoreFailed) << "with write " << failing << " failing";
    EXPECT_EQ(f.writer.Status(), SegmentStatus::kStoreFailed);
    EXPECT_EQ(f.writer.EndBlock(), SegmentStatus::kStoreFailed) << "and the writer accepts nothing more";
    // The bundle is unchanged: the chapter is not imported.
    f.storage.failWrites = StorageStatus::kOk;
    ASSERT_EQ(f.OpenBundle(), BundleStatus::kOk);
    EXPECT_EQ(f.bundle.DataEnd(), f.bundle.DataBegin());
  }
}

TEST(SegmentReader, ReportsDamageOrReadsAsWrittenWhicheverByteOfASegmentChanges) {
  // A chapter of a few pages, with two index pages and two anchor pages, and
  // every byte of it changed in turn. Every request then either ends in a
  // status that reports the damage, or returns what the chapter held: never
  // anything else.
  SegmentFixture f;
  f.MakeBundle(1);
  const std::vector<Op> ops = MakeSmallChapter(31, 260);
  const Want want = Expected(ops);
  ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.Language("fr"), 1);
  ASSERT_EQ(f.writer.Language("de"), 2);
  SegmentStatus written = SegmentStatus::kOk;
  f.segmentBegin = f.bundle.DataEnd();
  for (std::size_t i = 0; i < ops.size() && written == SegmentStatus::kOk; ++i) {
    written = f.Give(ops[i]);
  }
  ASSERT_EQ(written, SegmentStatus::kOk);
  ASSERT_EQ(f.writer.BeginEndBlocks(), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.BeginFinish(ChapterState::kWhole, 0, 99), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.Status(), SegmentStatus::kOk);
  const BundleChapter record = f.writer.Chapter();
  ASSERT_EQ(f.bundle.Commit(0, record), BundleStatus::kOk);
  const Bytes sound = f.OnCard();
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.IndexPages(), 2U);
  ASSERT_GE(f.reader.AnchorPages(), 2U);

  // Queries the segment reader for everything it can report about the
  // chapter. Returns true if every answer matches what the chapter held, and
  // false if something ended in a status that is not kOk. Anything else fails
  // the test.
  const std::set<std::uint32_t> characters = CharactersOf(want);
  const auto readsAsWritten = [&f, &want, &characters](const std::string& what) {
    if (f.OpenChapter(0) != SegmentStatus::kOk) {
      return false;
    }
    std::array<std::uint8_t, bn::epub::kCharacterSetBytes> memory{};
    bn::epub::CharacterSet set(memory);
    if (f.reader.ReadCharacters(set) != SegmentStatus::kOk) {
      return false;
    }
    if (Listed(set) != characters || !set.Whole()) {
      ADD_FAILURE() << what << ": the page of characters was accepted and holds something else";
      return false;
    }
    if (f.reader.Blocks() != want.blocks.size() || f.reader.Characters() != want.characters ||
        f.reader.SourceBytes() != 99 || f.reader.Language(1) != "fr" || f.reader.Language(2) != "de") {
      ADD_FAILURE() << what << ": the directory was accepted and records something else";
      return false;
    }
    if (f.reader.SeekStart() != SegmentStatus::kOk) {
      return false;
    }
    for (std::size_t i = 0; i < want.blocks.size(); ++i) {
      WantBlock got;
      if (f.ReadWholeBlock(got) != SegmentStatus::kOk) {
        return false;
      }
      if (got.kind != want.blocks[i].kind || got.level != want.blocks[i].level ||
          !(got.style == want.blocks[i].style) || got.items != want.blocks[i].items ||
          got.characters != want.blocks[i].characters) {
        ADD_FAILURE() << what << ": block " << i << " was returned, and is not what was written";
        return false;
      }
    }
    WantBlock none;
    if (f.ReadWholeBlock(none) != SegmentStatus::kEnd) {
      return false;
    }
    // A block of each index page; and the first id and the last, whose search
    // reads every anchor page.
    for (const std::size_t block : {std::size_t{7}, want.blocks.size() - 1}) {
      if (f.reader.FindBlock(static_cast<std::uint32_t>(block)) != SegmentStatus::kOk) {
        return false;
      }
      if (f.reader.Place().charactersBefore != want.blocks[block].charactersBefore ||
          f.reader.Place().source != want.blocks[block].source || f.reader.Place().kind != want.blocks[block].kind) {
        ADD_FAILURE() << what << ": the index's record of block " << block << " was returned, and is something else";
        return false;
      }
    }
    for (const std::size_t i : {std::size_t{0}, want.anchors.size() - 1}) {
      if (f.reader.FindAnchor(want.anchors[i].name) != SegmentStatus::kOk) {
        return false;
      }
      const SegmentPlace& place = f.reader.Place();
      if (!place.found || place.block != want.anchors[i].block ||
          (!place.atEnd && place.into != want.anchors[i].into)) {
        ADD_FAILURE() << what << ": the id " << want.anchors[i].name << " was found somewhere else";
        return false;
      }
    }
    for (std::size_t i = 0; i < f.reader.Pictures(); ++i) {
      SegmentPicture picture;
      if (f.reader.ReadPictureAt(i, picture) != SegmentStatus::kOk) {
        return false;
      }
    }
    return true;
  };
  ASSERT_TRUE(readsAsWritten("nothing changed"));

  std::size_t noticed = 0;
  std::size_t harmless = 0;
  const std::size_t begin = record.segmentOffset;
  const std::size_t end = begin + record.segmentBytes;
  // Every byte of the directory, and one byte in seventeen of what comes before
  // it, each with its own bit changed.
  for (std::size_t at = begin; at < end; at += (at >= begin + record.directoryOffset ? 1 : 17)) {
    Bytes changed = sound;
    changed[at] ^= static_cast<std::uint8_t>(1U << (at % 8));
    f.file.Close();
    f.storage.Put(kPath, changed);
    ASSERT_EQ(f.OpenBundle(), BundleStatus::kOk);
    if (readsAsWritten("byte " + std::to_string(at - begin) + " of the segment")) {
      ++harmless;
    } else {
      ++noticed;
    }
  }
  // The only bytes that can change and leave the chapter unchanged are among
  // the four bytes before a page, which no checksum covers: the byte that means
  // nothing, and all four where no block follows the page.
  EXPECT_GT(noticed, 1000U);
  EXPECT_LE(harmless, 4U);
}

// A chapter with a page of each kind that has blocks after it, in this order: a
// full anchor page between two blocks, another inside a block, a table's columns
// page and an index page. Most of its blocks are empty headings, which are 16 bytes long,
// so that a page passed over at a wrong length can lead to the start of another
// block. No heading has the level of the one 1, 2, 4 or any other power of two
// headings on.
std::vector<Op> ChapterOfPages() {
  std::vector<Op> ops;
  std::size_t blocks = 0;
  const auto headings = [&ops, &blocks](std::size_t count) {
    for (std::size_t i = 0; i < count; ++i, ++blocks) {
      ops.push_back(Begin(SegmentBlockKind::kHeading, 0, {}, static_cast<std::uint8_t>(1 + (blocks % 5))));
      ops.push_back(Simple(Op::What::kEnd));
    }
  };
  // Each id occupies 16 bytes of its page, which 256 of them fill.
  std::size_t ids = 0;
  const auto addIds = [&ops, &ids](std::size_t count) {
    for (std::size_t i = 0; i < count; ++i, ++ids) {
      const std::string number = std::to_string(ids);
      ops.push_back(AnchorOp("id" + std::string(7 - number.size(), '0') + number));
    }
  };
  headings(20);
  addIds(257);
  headings(40);
  ops.push_back(Begin(SegmentBlockKind::kParagraph, 0));
  ops.push_back(TextOp("one"));
  addIds(256);
  ops.push_back(TextOp("two"));
  ops.push_back(Simple(Op::What::kEnd));
  headings(40);
  for (const std::uint16_t column : {std::uint16_t{0}, std::uint16_t{1}}) {
    ops.push_back(Begin(SegmentBlockKind::kTableCell, 0, CellStyle(column, 1, 1, column)));
    ops.push_back(TextOp("cell"));
    ops.push_back(Simple(Op::What::kEnd));
  }
  headings(240);
  return ops;
}

TEST(SegmentReader, ReportsDamageOrReadsAsWrittenWhicheverBitOfTheFourBytesBeforeAPageChanges) {
  SegmentFixture f;
  f.MakeBundle(1);
  const std::vector<Op> ops = ChapterOfPages();
  const Want want = Expected(ops);
  f.WriteAndCommit(0, ops);
  BundleChapter record;
  ASSERT_EQ(f.bundle.ReadChapter(0, record), BundleStatus::kOk);
  const Bytes sound = f.OnCard();

  // Where each page begins that has a block or an item after it, which code that
  // moves from block to block passes over.
  std::vector<std::size_t> passed;
  std::vector<std::size_t> last;  // The pages since the last block.
  Bytes kinds;
  for (std::size_t at = record.segmentOffset; at < std::size_t{record.segmentOffset} + record.directoryOffset;
       at += 4 + U16(sound, at + 2)) {
    if (sound[at] >= 0xF0) {
      last.push_back(at);
    } else {
      passed.insert(passed.end(), last.begin(), last.end());
      last.clear();
    }
  }
  for (const std::size_t at : passed) {
    kinds.push_back(sound[at]);
  }
  ASSERT_EQ(kinds, (Bytes{0xF1, 0xF1, 0xF2, 0xF0}));

  // A block returned before the reader detects damage must still be the
  // block the writer gave it.
  const auto read = [&f, &want](const Bytes& bytes) {
    f.file.Close();
    f.storage.Put(kPath, bytes);
    EXPECT_EQ(f.OpenBundle(), BundleStatus::kOk);
    EXPECT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
    EXPECT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
    for (std::size_t i = 0; i < want.blocks.size(); ++i) {
      WantBlock got;
      const SegmentStatus status = f.ReadWholeBlock(got);
      if (status != SegmentStatus::kOk) {
        EXPECT_EQ(status, SegmentStatus::kDamaged);
        return status;
      }
      ExpectSameBlock(got, want.blocks[i], i);
    }
    WantBlock none;
    return f.ReadWholeBlock(none);
  };
  ASSERT_EQ(read(sound), SegmentStatus::kEnd);
  for (std::size_t page = 0; page < passed.size(); ++page) {
    for (std::size_t bit = 0; bit < 32; ++bit) {
      SCOPED_TRACE("bit " + std::to_string(bit) + " before page " + std::to_string(page));
      Bytes changed = sound;
      changed[passed[page] + (bit / 8)] ^= static_cast<std::uint8_t>(1U << (bit % 8));
      const SegmentStatus status = read(changed);
      // The last two bytes are the length. Some bits of the first two
      // bytes have no effect on a reader that skips the page.
      if (bit >= 16) {
        EXPECT_EQ(status, SegmentStatus::kDamaged);
      } else {
        EXPECT_TRUE(status == SegmentStatus::kDamaged || status == SegmentStatus::kEnd);
      }
    }
  }

  // Six columns in 24 bytes agree as well as two in eight, but the extra
  // 16 bytes are the whole of the following heading.
  const std::size_t columns = passed[2];
  ASSERT_EQ(sound[columns + 1], 2U);
  ASSERT_EQ(U16(sound, columns + 2), 8U);
  Bytes changed = sound;
  changed[columns + 1] = 6;
  changed[columns + 2] = 24;
  EXPECT_EQ(read(changed), SegmentStatus::kDamaged);
}

TEST(SegmentReader, GoesOnWithAnAnchorPageAfterStorageFailsAndLeavesItForAnotherBlock) {
  SegmentFixture f;
  f.MakeBundle(1);
  const std::vector<Op> ops = ChapterOfPages();
  const Want want = Expected(ops);
  f.WriteAndCommit(0, ops);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.FindBlock(2), SegmentStatus::kOk);
  const SegmentPlace third = f.reader.Place();
  ASSERT_EQ(f.reader.FindBlock(19), SegmentStatus::kOk);
  const SegmentPlace before = f.reader.Place();
  WantBlock got;
  SegmentBlock block;
  const auto toThePage = [&] {
    ASSERT_EQ(f.reader.Seek(before), SegmentStatus::kOk);
    ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
    // The page's first four bytes, which the segment reader has yet to check
    // against the directory.
    ASSERT_EQ(f.reader.ReadBlock(block), SegmentStatus::kMore);
  };
  toThePage();
  f.storage.failReads = true;
  EXPECT_EQ(f.reader.ReadBlock(block), SegmentStatus::kStoreFailed);
  f.storage.failReads = false;
  ASSERT_EQ(f.file.Reopen(f.storage, kPath), StorageStatus::kOk);
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  EXPECT_EQ(f.lastBlockIndex, 20U);
  ExpectSameBlock(got, want.blocks.at(20), 20);
  // Another block, with the page still to check.
  toThePage();
  ASSERT_EQ(f.reader.Seek(third), SegmentStatus::kOk);
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  ExpectSameBlock(got, want.blocks.at(2), 2);
  toThePage();
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  ExpectSameBlock(got, want.blocks.at(0), 0);
}

TEST(SegmentWriter, TreatsABlockThatBeginsBeforeTheLastAsBeginningWhereTheLastDid) {
  // The segment reader searches the index by where each block began, which
  // works only if those positions never decrease.
  SegmentFixture f;
  f.MakeBundle(1);
  const std::vector<Op> ops = {
      Begin(SegmentBlockKind::kParagraph, 50), TextOp("a"), Simple(Op::What::kEnd),
      Begin(SegmentBlockKind::kParagraph, 20), TextOp("b"), Simple(Op::What::kEnd),
      Begin(SegmentBlockKind::kParagraph, 70), TextOp("c"), Simple(Op::What::kEnd),
      Begin(SegmentBlockKind::kParagraph, 60), TextOp("d"), Simple(Op::What::kEnd),
  };
  f.WriteAndCommit(0, ops);
  const Walked walked = Walk(f.OnCard(), f.writer.Chapter());
  ASSERT_EQ(walked.index.size(), 4U);
  EXPECT_EQ(walked.index[0].at(2), 50U);
  EXPECT_EQ(walked.index[1].at(2), 50U);
  EXPECT_EQ(walked.index[2].at(2), 70U);
  EXPECT_EQ(walked.index[3].at(2), 70U);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.FindSource(60), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().block, 1U);
}

TEST(SegmentReader, ForgetsOneChapterWhenItOpensAnother) {
  SegmentFixture f;
  f.MakeBundle(2);
  const std::vector<Op> first = MakeChapter(71, 300, 0, false);
  const std::vector<Op> second = MakeChapter(72, 300, 0, false);
  const Want wantFirst = Expected(first);
  const Want wantSecond = Expected(second);
  f.WriteAndCommit(0, first);
  f.WriteAndCommit(1, second);
  // A block and an id of one chapter, then the same of the other: the segment
  // reader uses nothing from the first chapter's directory for the second's.
  for (const int round : {0, 1, 2}) {
    const Want& want = round == 1 ? wantSecond : wantFirst;
    ASSERT_EQ(f.OpenChapter(round == 1 ? 1 : 0), SegmentStatus::kOk);
    for (const std::size_t block : {std::size_t{290}, std::size_t{3}}) {
      ASSERT_EQ(f.reader.FindBlock(static_cast<std::uint32_t>(block)), SegmentStatus::kOk) << round;
      EXPECT_EQ(f.reader.Place().charactersBefore, want.blocks.at(block).charactersBefore) << round;
      EXPECT_EQ(f.reader.Place().source, want.blocks.at(block).source) << round;
    }
    const WantAnchor& anchor = want.anchors.at(want.anchors.size() / 2);
    ASSERT_EQ(f.reader.FindAnchor(anchor.name), SegmentStatus::kOk) << round;
    ASSERT_TRUE(f.reader.Place().found) << round;
    EXPECT_EQ(f.reader.Place().block, anchor.block) << round;
  }
}

// Writes a segment of one block made of the given bytes (its head, its style
// record and its items, but not its end), with the end, the checksum, an index
// page and a directory computed here, and commits it as the chapter.
// `characters` is the count that the block's end records, `languages` is how
// many languages the directory names, and `endByte` is the second byte of the
// block's end.
void CommitOneBlock(SegmentFixture& f, Bytes block, std::uint32_t characters, std::uint8_t languages = 0,
                    std::uint8_t endByte = 0) {
  const auto add32 = [](Bytes& to, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      to.push_back(static_cast<std::uint8_t>(value >> shift));
    }
  };
  const std::uint8_t kind = block.at(0);
  block.insert(block.end(), {6, endByte, 8, 0});
  add32(block, characters);
  add32(block, bn::core::Crc32(block));
  Bytes index;
  add32(index, 0);
  add32(index, 0);
  add32(index, 0);
  index.insert(index.end(), {kind, 0, 0, 0});
  Bytes segment = block;
  segment.insert(segment.end(), {0xF0, 0, 16, 0});
  const auto indexAt = static_cast<std::uint32_t>(segment.size());
  segment.insert(segment.end(), index.begin(), index.end());
  Bytes directory = {1, 0, 0, 0, 0, 0, languages, 0};
  add32(directory, 1);
  add32(directory, characters);
  add32(directory, 0);
  add32(directory, 0);  // No table.
  add32(directory, indexAt);
  add32(directory, 0);
  add32(directory, bn::core::Crc32(index));
  for (std::uint8_t language = 0; language < languages; ++language) {
    directory.insert(directory.end(), {2, 'l', static_cast<std::uint8_t>('a' + language)});
  }
  BundleChapter record;
  record.state = ChapterState::kWhole;
  record.segmentOffset = f.bundle.DataEnd();
  record.directoryOffset = static_cast<std::uint32_t>(segment.size());
  record.directoryBytes = static_cast<std::uint32_t>(directory.size());
  record.directoryChecksum = bn::core::Crc32(directory);
  record.blocks = 1;
  record.characters = characters;
  segment.insert(segment.end(), directory.begin(), directory.end());
  record.segmentBytes = static_cast<std::uint32_t>(segment.size());
  ASSERT_TRUE(f.file.Seek(f.bundle.DataEnd()));
  ASSERT_TRUE(f.file.Write(segment));
  ASSERT_EQ(f.bundle.Commit(0, record), BundleStatus::kOk);
}

TEST(SegmentReader, ReportsABlockWithInvalidValuesAsDamaged) {
  // Blocks written here a byte at a time, each with the correct checksum of its
  // bytes, so that the checksum is not what reveals the fault.
  struct Case {
    const char* what;
    Bytes block;
    std::uint32_t characters;
    std::uint8_t languages;
    SegmentStatus status;
  };
  Bytes longText = {1, 0, 0, 0, 1, 0, 0xF9, 0x0F};  // A text item of 4,089 bytes.
  longText.resize(longText.size() + 4089, 'x');
  Bytes mostText = {1, 0, 0, 0, 1, 0, 0xF8, 0x0F};  // And one of 4,088, which is the most.
  mostText.resize(mostText.size() + 4088, 'x');
  Bytes longAlt = {1, 0, 0, 0, 5, 0, 16, 1, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};  // An alt of 256 bytes.
  longAlt.resize(longAlt.size() + 256, 'a');
  Bytes longStyle = {1, 0, 78, 0};  // A style record of 78 bytes.
  longStyle.resize(longStyle.size() + 78, 1);
  const std::vector<Case> cases = {
      {"a block as it should be", {1, 0, 0, 0, 1, 0, 2, 0, 'o', 'k'}, 2, 0, SegmentStatus::kOk},
      {"more characters than its text is", {1, 0, 0, 0, 1, 0, 2, 0, 'o', 'k'}, 3, 0, SegmentStatus::kDamaged},
      {"fewer", {1, 0, 0, 0, 1, 0, 2, 0, 'o', 'k'}, 1, 0, SegmentStatus::kDamaged},
      {"a block of nothing that says it is no characters", {5, 0, 0, 0}, 0, 0, SegmentStatus::kDamaged},
      {"a block of nothing, which is one character", {5, 0, 0, 0}, 1, 0, SegmentStatus::kOk},
      {"a picture, which is one",
       {4, 0, 0, 0, 5, 0, 16, 0, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
       1,
       0,
       SegmentStatus::kOk},
      {"a picture cut short",
       {4, 0, 0, 0, 5, 0, 15, 0, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
       1,
       0,
       SegmentStatus::kDamaged},
      {"a picture's text longer than a name", longAlt, 1, 0, SegmentStatus::kDamaged},
      {"a style of the book's own language",
       {1, 0, 0, 0, 2, 0, 10, 0, 1, 0, 1, 0, 2, 0, 0x84, 3, 120, 0},
       1,
       0,
       SegmentStatus::kOk},
      {"a style of a language the chapter has",
       {1, 0, 0, 0, 2, 0, 10, 0, 1, 0, 1, 0, 2, 2, 0x84, 3, 120, 0},
       1,
       2,
       SegmentStatus::kOk},
      {"a style of a language it has not",
       {1, 0, 0, 0, 2, 0, 10, 0, 1, 0, 1, 0, 2, 3, 0x84, 3, 120, 0},
       1,
       2,
       SegmentStatus::kDamaged},
      {"a style a byte short", {1, 0, 0, 0, 2, 0, 9, 0, 1, 0, 1, 0, 2, 0, 0x84, 3, 120}, 1, 0, SegmentStatus::kDamaged},
      {"a style with no letter spacing in it, as the format once had",
       {1, 0, 0, 0, 2, 0, 8, 0, 1, 0, 1, 0, 2, 0, 0x84, 3},
       1,
       0,
       SegmentStatus::kDamaged},
      {"a link of no kind", {1, 0, 0, 0, 3, 3, 3, 0, 7, 0, 0, 4, 0, 0, 0}, 1, 0, SegmentStatus::kDamaged},
      {"a link whose name is not as long as it says",
       {1, 0, 0, 0, 3, 0, 5, 0, 7, 0, 4, 'a', 'b'},
       1,
       0,
       SegmentStatus::kDamaged},
      {"a link with no room for its start", {1, 0, 0, 0, 3, 0, 2, 0, 7, 0}, 1, 0, SegmentStatus::kDamaged},
      {"a link's end with something in it", {1, 0, 0, 0, 4, 0, 1, 0, 'x'}, 1, 0, SegmentStatus::kDamaged},
      {"an item of no kind at all", {1, 0, 0, 0, 0, 0, 0, 0}, 1, 0, SegmentStatus::kDamaged},
      {"an item longer than an item may be", longText, 4089, 0, SegmentStatus::kDamaged},
      {"an item as long as one may be", mostText, 4088, 0, SegmentStatus::kOk},
      {"a block of no kind", {0, 0, 0, 0, 1, 0, 1, 0, 'x'}, 1, 0, SegmentStatus::kDamaged},
      {"a style record too short to be one", {1, 0, 3, 0, 1, 0, 0}, 1, 0, SegmentStatus::kDamaged},
      {"a style record longer than any is", longStyle, 1, 0, SegmentStatus::kDamaged},
  };
  for (const Case& made : cases) {
    SegmentFixture f;
    f.MakeBundle(1);
    CommitOneBlock(f, made.block, made.characters, made.languages);
    ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk) << made.what;
    ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
    WantBlock got;
    EXPECT_EQ(f.ReadWholeBlock(got), made.status) << made.what;
    if (made.status == SegmentStatus::kOk) {
      EXPECT_EQ(got.characters, made.characters) << made.what;
      EXPECT_EQ(f.ReadWholeBlock(got), SegmentStatus::kEnd) << made.what;
    }
  }
}

TEST(SegmentReader, RejectsABlockOverTheCharacterLimitAndReportsWhetherOneIsCarriedOn) {
  // A block of text items of 4,088 bytes, the most that an item may hold, and
  // an item with the rest; each block with the correct checksum of its bytes.
  const auto blockOf = [](std::uint32_t characters) {
    Bytes block = {1, 0, 0, 0};
    for (std::uint32_t left = characters; left > 0;) {
      const std::uint32_t item = std::min<std::uint32_t>(left, 4088);
      block.insert(block.end(), {1, 0, static_cast<std::uint8_t>(item & 0xFFU), static_cast<std::uint8_t>(item >> 8U)});
      block.resize(block.size() + item, 'x');
      left -= item;
    }
    return block;
  };
  struct Case {
    const char* what;
    std::uint32_t characters;
    std::uint8_t endByte;
    SegmentStatus status;
  };
  const std::vector<Case> cases = {
      {"the most a block may have", bn::epub::kSegmentMostBlockCharacters, 0, SegmentStatus::kOk},
      {"one more", bn::epub::kSegmentMostBlockCharacters + 1, 0, SegmentStatus::kDamaged},
      {"far more", 3 * bn::epub::kSegmentMostBlockCharacters, 0, SegmentStatus::kDamaged},
      {"an end that says the next block carries it on", 5, bn::epub::kEndCarriedOn, SegmentStatus::kOk},
      {"an end that says what there is not", 5, 2, SegmentStatus::kDamaged},
  };
  for (const Case& made : cases) {
    SegmentFixture f;
    f.MakeBundle(1);
    CommitOneBlock(f, blockOf(made.characters), made.characters, 0, made.endByte);
    ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk) << made.what;
    ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
    SegmentBlock head;
    ASSERT_EQ(f.reader.ReadBlock(head), SegmentStatus::kOk) << made.what;
    SegmentItem item;
    SegmentStatus status = SegmentStatus::kOk;
    std::uint32_t read = 0;
    do {
      status = f.reader.NextItem(item);
      read += status == SegmentStatus::kOk && item.kind == ItemKind::kText
                  ? static_cast<std::uint32_t>(item.text.size())
                  : 0U;
    } while (status == SegmentStatus::kOk && item.kind != ItemKind::kEnd);
    EXPECT_EQ(status, made.status) << made.what;
    // The segment reader returns no more than a block may hold before it finds
    // the block damaged.
    EXPECT_LE(read, bn::epub::kSegmentMostBlockCharacters + 4088) << made.what;
    if (made.status == SegmentStatus::kOk) {
      EXPECT_EQ(item.characters, made.characters) << made.what;
      EXPECT_EQ(item.carriedOn, made.endByte == bn::epub::kEndCarriedOn) << made.what;
    }
  }
}

TEST(SegmentWriter, WritesNoBlockOfMoreCharactersThanABlockMayHaveAndRecordsWhereOneIsCarriedOn) {
  constexpr std::uint32_t kMost = bn::epub::kSegmentMostBlockCharacters;
  SegmentFixture f;
  f.MakeBundle(1);
  ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.Text(std::string(4000, 'x')), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.Text(std::string(4000, 'x')), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.Text(std::string(kMost - 8001, 'x')), SegmentStatus::kOk);
  EXPECT_EQ(f.writer.BlockCharacters(), kMost - 1);
  ASSERT_EQ(f.writer.Picture(bn::epub::kSegmentNoPicture, 0, {}, {}, ""), SegmentStatus::kOk);
  EXPECT_EQ(f.writer.BlockCharacters(), kMost);
  ASSERT_EQ(f.writer.EndBlock(true), SegmentStatus::kOk);
  EXPECT_EQ(f.writer.BlockCharacters(), 0U);
  BlockStyle carries;
  carries.has = bn::epub::kBlockBreaking;
  carries.breaking = bn::epub::kBreakCarriesOn;
  ASSERT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, carries, 0), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.Text("and on."), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.EndBlock(), SegmentStatus::kOk);
  ASSERT_EQ(f.writer.BeginEndBlocks(), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.BeginFinish(ChapterState::kWhole, 0, 0), SegmentStatus::kOk);
  while (f.writer.Step()) {
  }
  ASSERT_EQ(f.writer.Status(), SegmentStatus::kOk);
  ASSERT_EQ(f.bundle.Commit(0, f.writer.Chapter()), BundleStatus::kOk);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  WantBlock got;
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  EXPECT_EQ(got.characters, kMost);
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  EXPECT_EQ(got.characters, 7U);
  // The index's bit records that the second block carries on the first.
  ASSERT_EQ(f.reader.FindBlock(1), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().breaking, bn::epub::kBreakCarriesOn);
  // What each block's end records, read item by item.
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  for (const bool carriedOn : {true, false}) {
    SegmentBlock head;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      status = f.reader.ReadBlock(head);
    }
    ASSERT_EQ(status, SegmentStatus::kOk);
    SegmentItem item;
    do {
      status = f.reader.NextItem(item);
    } while ((status == SegmentStatus::kOk || status == SegmentStatus::kMore) && item.kind != ItemKind::kEnd);
    ASSERT_EQ(status, SegmentStatus::kOk);
    EXPECT_EQ(item.carriedOn, carriedOn);
  }

  // The writer rejects text, or a picture, that would take a block past the
  // most, and keeps rejecting.
  for (const bool picture : {false, true}) {
    SegmentFixture g;
    g.MakeBundle(1);
    ASSERT_EQ(g.writer.Begin(g.file, g.bundle.DataEnd()), SegmentStatus::kOk);
    ASSERT_EQ(g.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, 0), SegmentStatus::kOk);
    ASSERT_EQ(g.writer.Text(std::string(4088, 'x')), SegmentStatus::kOk);
    ASSERT_EQ(g.writer.Text(std::string(4088, 'x')), SegmentStatus::kOk);
    ASSERT_EQ(g.writer.Text(std::string(kMost - 8176, 'x')), SegmentStatus::kOk);
    EXPECT_EQ(picture ? g.writer.Picture(bn::epub::kSegmentNoPicture, 0, {}, {}, "") : g.writer.Text("x"),
              SegmentStatus::kMisused);
    EXPECT_EQ(g.writer.EndBlock(), SegmentStatus::kMisused);
  }
}

TEST(SegmentReader, SkipsAnItemOfAnUnknownKindAndReturnsABlockOfAnUnknownKindWithItsNumber) {
  SegmentFixture f;
  f.MakeBundle(1);
  // A block of kind 9, with an item of kind 12 between two text items: the item
  // is part of the block, and of its checksum.
  CommitOneBlock(f, {9, 0, 0, 0, 1, 0, 1, 0, 'a', 12, 7, 3, 0, '?', '?', '?', 1, 0, 1, 0, 'b'}, 2);
  ASSERT_EQ(f.OpenChapter(0), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.UnknownItems(), 0U);
  WantBlock got;
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  EXPECT_EQ(got.kind, 9);
  EXPECT_STREQ(bn::epub::SegmentBlockKindName(got.kind), "?");
  ASSERT_EQ(got.items.size(), 1U);
  EXPECT_EQ(got.items[0].text, "ab");
  EXPECT_EQ(got.characters, 2U);
  EXPECT_EQ(f.reader.UnknownItems(), 1U);
  // The index records the kind too.
  ASSERT_EQ(f.reader.FindBlock(0), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.Place().kind, 9);
}

TEST(SegmentReader, RejectsARecordThatDescribesNoSegmentAndRequestsOutOfOrder) {
  SegmentFixture f;
  f.MakeBundle(2);
  f.WriteAndCommit(0, MakeChapter(41, 20));
  BundleChapter record;
  ASSERT_EQ(f.bundle.ReadChapter(0, record), BundleStatus::kOk);
  // Nothing from a segment that is not open.
  SegmentBlock block;
  SegmentItem item;
  EXPECT_EQ(f.reader.SeekStart(), SegmentStatus::kMisused);
  EXPECT_EQ(f.reader.ReadBlock(block), SegmentStatus::kMisused);
  EXPECT_EQ(f.reader.FindBlock(0), SegmentStatus::kMisused);
  EXPECT_FALSE(f.reader.Step());
  EXPECT_EQ(f.reader.Language(1), "");

  // A chapter that was not imported has no segment to open.
  BundleChapter other;
  ASSERT_EQ(f.bundle.ReadChapter(1, other), BundleStatus::kOk);
  EXPECT_EQ(f.reader.Open(f.file, other), SegmentStatus::kMisused);
  // A record with values that cannot be right.
  const auto opens = [&f](BundleChapter changed) { return f.reader.Open(f.file, changed); };
  BundleChapter changed = record;
  changed.segmentOffset = static_cast<std::uint32_t>(f.OnCard().size());
  EXPECT_EQ(opens(changed), SegmentStatus::kDamaged) << "a segment past the file's end";
  changed = record;
  changed.directoryOffset = record.segmentBytes - 10;
  EXPECT_EQ(opens(changed), SegmentStatus::kDamaged) << "a directory that runs past the end of its segment";
  changed = record;
  changed.directoryBytes = 19;
  EXPECT_EQ(opens(changed), SegmentStatus::kDamaged) << "a directory too short to be one";
  changed = record;
  changed.directoryChecksum ^= 1U;
  EXPECT_EQ(opens(changed), SegmentStatus::kDamaged);
  changed = record;
  ++changed.blocks;
  EXPECT_EQ(opens(changed), SegmentStatus::kDamaged) << "a record and a directory that do not agree";
  changed = record;
  ++changed.characters;
  EXPECT_EQ(opens(changed), SegmentStatus::kDamaged);
  EXPECT_FALSE(f.reader.IsOpen());

  // Open: one request at a time, and an item only from a block whose head was
  // read.
  ASSERT_EQ(f.reader.BeginOpen(f.file, record), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.SeekStart(), SegmentStatus::kMisused) << "while it is being opened";
  while (f.reader.Step()) {
  }
  ASSERT_EQ(f.reader.Status(), SegmentStatus::kOk);
  ASSERT_TRUE(f.reader.IsOpen());
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.NextItem(item), SegmentStatus::kMisused);
  ASSERT_EQ(f.reader.ReadBlock(block), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.ReadBlock(block), SegmentStatus::kMisused) << "its items have not been read yet";
  ASSERT_EQ(f.reader.BeginFindBlock(3), SegmentStatus::kOk);
  EXPECT_EQ(f.reader.BeginFindBlock(4), SegmentStatus::kMisused) << "while a search is in progress";
  EXPECT_EQ(f.reader.NextItem(item), SegmentStatus::kMisused);
  SegmentPicture picture;
  bool found = false;
  EXPECT_EQ(f.reader.ReadPicture(1, picture, found), SegmentStatus::kMisused);
  while (f.reader.Step()) {
  }
  EXPECT_EQ(f.reader.Place().block, 3U);
  SegmentPlace nowhere;
  EXPECT_EQ(f.reader.Seek(nowhere), SegmentStatus::kMisused) << "a place that was not found";
  f.reader.Close();
  EXPECT_FALSE(f.reader.IsOpen());
}

TEST(SegmentReader, EndsInAStatusWhenStorageFails) {
  SegmentFixture f;
  f.MakeBundle(1);
  const std::vector<Op> ops = MakeChapter(51, 400);
  const Want want = Expected(ops);
  f.WriteAndCommit(0, ops);
  BundleChapter record;
  ASSERT_EQ(f.bundle.ReadChapter(0, record), BundleStatus::kOk);
  f.storage.failReads = true;
  // The file's own buffer may already hold the bytes requested, so each request
  // goes to a newly opened file.
  const auto fresh = [&f] {
    f.storage.failReads = false;
    EXPECT_EQ(f.OpenBundle(), BundleStatus::kOk);
  };
  fresh();
  f.storage.failReads = true;
  EXPECT_EQ(f.reader.Open(f.file, record), SegmentStatus::kStoreFailed);
  EXPECT_FALSE(f.reader.IsOpen());
  fresh();
  ASSERT_EQ(f.reader.Open(f.file, record), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.FindBlock(399), SegmentStatus::kOk);
  const SegmentPlace last = f.reader.Place();
  f.storage.failReads = true;
  EXPECT_EQ(f.reader.FindBlock(0), SegmentStatus::kStoreFailed);
  EXPECT_EQ(f.reader.FindCharacters(1), SegmentStatus::kStoreFailed);
  EXPECT_EQ(f.reader.FindSource(100), SegmentStatus::kStoreFailed);
  EXPECT_EQ(f.reader.FindAnchor(want.anchors.at(0).name), SegmentStatus::kStoreFailed);
  EXPECT_TRUE(f.reader.IsOpen()) << "the segment is still the one that was opened";
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  SegmentBlock block;
  EXPECT_EQ(f.reader.ReadBlock(block), SegmentStatus::kStoreFailed);
  // And once storage works again and the file is opened again, reading
  // continues from where it was.
  f.storage.failReads = false;
  ASSERT_EQ(f.file.Reopen(f.storage, kPath), StorageStatus::kOk);
  ASSERT_EQ(f.reader.Seek(last), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.ReadBlock(block), SegmentStatus::kOk);
  f.storage.failReads = false;
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  WantBlock got;
  ASSERT_EQ(f.ReadWholeBlock(got), SegmentStatus::kOk);
  ExpectSameBlock(got, want.blocks.at(0), 0);
}

TEST(Segment, LeavesAChapterWholeOrAbsentWheneverThePowerFails) {
  // Two chapters imported, with the power failing at every change of the card
  // while the second is written and committed. What is left opens as a bundle;
  // the first chapter reads as it was written; and the second is either not
  // imported or reads whole.
  const std::vector<Op> first = MakeChapter(61, 25);
  const std::vector<Op> second = MakeChapter(62, 35);
  const Want wantFirst = Expected(first);
  const Want wantSecond = Expected(second);
  int changes = 0;
  {
    SegmentFixture f;
    f.MakeBundle(3);
    f.WriteAndCommit(0, first);
    const int before = f.storage.syncs + static_cast<int>(f.storage.written.size());
    f.WriteAndCommit(2, second);
    changes = f.storage.syncs + static_cast<int>(f.storage.written.size()) - before;
  }
  ASSERT_GT(changes, 10);
  int imported = 0;
  for (int cut = 0; cut <= changes; ++cut) {
    for (const FakeStorage::Unsynced unsynced :
         {FakeStorage::Unsynced::kLost, FakeStorage::Unsynced::kKept, FakeStorage::Unsynced::kInPlace}) {
      SegmentFixture f;
      f.MakeBundle(3);
      f.WriteAndCommit(0, first);
      f.storage.unsynced = unsynced;
      f.storage.tornBytes = static_cast<std::size_t>(cut) * 97 % 4096;
      f.storage.tornSpoilsSectors = cut % 2 == 0;
      f.storage.changesUntilPowerOff = cut;
      if (f.Write(second) == SegmentStatus::kOk) {
        static_cast<void>(f.bundle.Commit(2, f.writer.Chapter()));
      }
      f.file.Close();
      f.storage.PowerOn();
      ASSERT_EQ(f.OpenBundle(), BundleStatus::kOk) << "cut " << cut;
      const auto readsAs = [&f](std::size_t chapter, const Want& want) {
        if (f.OpenChapter(chapter) != SegmentStatus::kOk || f.reader.SeekStart() != SegmentStatus::kOk) {
          return false;
        }
        for (const WantBlock& wanted : want.blocks) {
          WantBlock got;
          if (f.ReadWholeBlock(got) != SegmentStatus::kOk || got.items != wanted.items) {
            return false;
          }
        }
        return true;
      };
      EXPECT_TRUE(readsAs(0, wantFirst)) << "the chapter committed before was lost at cut " << cut;
      BundleChapter record;
      ASSERT_EQ(f.bundle.ReadChapter(2, record), BundleStatus::kOk);
      if (record.state == ChapterState::kNotImported) {
        continue;
      }
      ++imported;
      EXPECT_TRUE(readsAs(2, wantSecond)) << "a chapter that is present is not whole, at cut " << cut;
    }
  }
  EXPECT_GT(imported, 0);
}

}  // namespace
