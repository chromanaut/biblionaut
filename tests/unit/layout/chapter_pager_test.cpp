#include "layout/chapter_pager.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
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
#include "core/endian.h"
#include "core/storage.h"
#include "dice.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "hyphenation/built_in.h"
#include "layout/hyphenator.h"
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
using bn::epub::Bundle;
using bn::epub::BundleBook;
using bn::epub::BundleChapter;
using bn::epub::BundleFile;
using bn::epub::BundleMaker;
using bn::epub::BundleStatus;
using bn::epub::BundleTable;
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
using bn::layout::ParagraphStatus;
using bn::layout::RunMeasures;
using bn::test::Dice;
using bn::test::DownByHand;
using bn::test::FakeStorage;
using bn::test::HandBlock;
using bn::test::HeightOf;
using bn::test::HoldingByHand;
using bn::test::LineHolding;
using bn::test::LinesAbove;
using bn::test::Starts;
using bn::test::UpByHand;

const char* const kPath = "/book.bundle";

// ---- A chapter, as a test writes one down ----

// One thing in a block.
struct Piece {
  enum class What : std::uint8_t { kText, kStyle, kPicture, kLink, kLinkEnd };
  What what = What::kText;
  std::string text;
  RunStyle run;
  std::uint16_t picture = 0;
  StyleLength width;
  StyleLength height;
};

struct TestBlock {
  SegmentBlockKind kind = SegmentBlockKind::kParagraph;
  BlockStyle style;
  std::vector<Piece> pieces;
  // Its end records that the next block continues it (epub::kEndCarriedOn).
  bool carriedOn = false;
};

using Chapter = std::vector<TestBlock>;
// The size of each picture that the chapter's directory records a size for.
using Sizes = bn::test::HandSizes;

Piece Words(std::string text) {
  Piece piece;
  piece.text = std::move(text);
  return piece;
}

Piece InStyle(std::uint16_t bits, std::uint8_t language = 0) {
  Piece piece;
  piece.what = Piece::What::kStyle;
  piece.run.bits = bits;
  piece.run.language = language;
  return piece;
}

// A style item that sets the size of the text under it, in thousandths of its
// block's size: the style item that a drop cap stands under.
Piece Sized(std::uint16_t size, std::uint16_t bits = 0) {
  Piece piece;
  piece.what = Piece::What::kStyle;
  piece.run.bits = bits;
  piece.run.size = size;
  return piece;
}

Piece Picture(std::uint16_t number, std::int16_t declaredHeight = 0) {
  Piece piece;
  piece.what = Piece::What::kPicture;
  piece.picture = number;
  piece.height.px = declaredHeight;
  return piece;
}

TestBlock Paragraph(std::string text, const BlockStyle& style = {}) {
  TestBlock block;
  block.style = style;
  block.pieces.push_back(Words(std::move(text)));
  return block;
}

// A style with some of the values that a block may specify, each in whole
// pixels, as the tests' own rules read them (below).
struct Says {
  std::int16_t lineHeight = 0;
  std::int16_t indent = 0;
  std::int16_t left = 0;
  std::int16_t right = 0;
  std::int16_t before = 0;
  std::int16_t after = 0;
  std::uint16_t breaking = 0;
};

BlockStyle StyleThat(const Says& says) {
  BlockStyle style;
  const auto set = [&style](std::uint16_t field, StyleLength& length, std::int16_t value) {
    if (value != 0) {
      style.has = static_cast<std::uint16_t>(style.has | field);
      length.px = value;
    }
  };
  set(bn::epub::kBlockLineHeight, style.lineHeight, says.lineHeight);
  set(bn::epub::kBlockIndent, style.indent, says.indent);
  set(bn::epub::kBlockMarginLeft, style.marginLeft, says.left);
  set(bn::epub::kBlockMarginRight, style.marginRight, says.right);
  set(bn::epub::kBlockSpaceBefore, style.spaceBefore, says.before);
  set(bn::epub::kBlockSpaceAfter, style.spaceAfter, says.after);
  if (says.breaking != 0) {
    style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
    style.breaking = says.breaking;
  }
  return style;
}

// ---- A block's measurements, by the tests' own rules ----

// The rules read only the pixels of a block's lengths, and a run's style is its
// two lowest bits. `hyphenator` breaks the words of a run in one of the
// chapter's languages. A drop cap stands beside as many lines as its run's size
// divided by the block's, where that is two or more, and is `droppedWidth` wide
// plus 20 for each of its bytes. A drop cap that is a picture stands beside as
// many lines as hundreds of pixels it is high, and is `droppedWidth` wide plus
// its own width; one whose size the chapter does not record is not dropped.
// A picture's line is as high as its file, scaled down in a cell narrower than
// the file is wide. An inline picture that does not stand on a line of
// its own is as wide as its file, plus 10 for each step of its run's style,
// and no wider than its cell's room; one whose size the chapter does not
// record is not drawn.
class Rules final : public BlockSetting {
 public:
  static std::uint16_t Pixels(const StyleLength& length) {
    return static_cast<std::uint16_t>(std::clamp<int>(length.px, 0, 30000));
  }

  void MeasureBlock(const SegmentBlock& block, BlockMeasures& measures) noexcept override {
    ++blocksAsked;
    lastBlockAsked = block.index;
    if (charactersABlock != 0 && block.charactersBefore != block.index * charactersABlock) {
      ++blocksMisplaced;
    }
    const int rest =
        std::clamp<int>(width - Pixels(block.style.marginLeft) - Pixels(block.style.marginRight), width / 4, width);
    measures.restWidth = static_cast<std::uint16_t>(rest);
    measures.firstWidth =
        static_cast<std::uint16_t>(std::clamp<int>(rest - Pixels(block.style.indent), width / 4, width));
    measures.lineHeight = Pixels(block.style.lineHeight) != 0 ? Pixels(block.style.lineHeight) : usualLineHeight;
    measures.spaceBefore = Pixels(block.style.spaceBefore);
    measures.spaceAfter = Pixels(block.style.spaceAfter);
    measures.hyphenPenalty = hyphenPenalty;
    measures.left = static_cast<std::uint16_t>(std::clamp<int>(Pixels(block.style.marginLeft), 0, width - rest));
    measures.columnGap = columnGap;
    measures.narrowestColumn = narrowestColumn;
    measures.pageWidth = static_cast<std::uint16_t>(width);
    measures.characterWidth = characterWidth;
    if (badWidths) {
      measures.restWidth = 0;
    }
  }

  void MeasureRun(const SegmentBlock& block, const RunStyle& run, RunMeasures& measures) noexcept override {
    ++runsAsked;
    runsOutOfTurn += block.index != lastBlockAsked ? 1 : 0;
    measures.style = static_cast<std::uint16_t>(run.bits & 3U);
    measures.hyphenator = run.language != 0 ? hyphenator : nullptr;
  }

  void MeasureDropped(const SegmentBlock& block, const Capital& capital, DroppedMeasures& measures) noexcept override {
    capitalsOutOfTurn += block.index != lastBlockAsked ? 1 : 0;
    capitalsAfterRuns.push_back(runsAsked);
    if (capital.picture) {
      ++droppedPicturesAsked;
      const SegmentPicture* const picture = capital.picture->file;
      if (picture != nullptr && picture->sized) {
        measures.lines = static_cast<std::uint8_t>(std::min(picture->height / 100, 255));
        measures.width = static_cast<std::uint16_t>(std::min(droppedWidth + picture->width, 65535));
      }
      return;
    }
    capitals.emplace_back(capital.letters);
    capitalRuns.push_back(capital.run);
    measures.lines = static_cast<std::uint8_t>(capital.run.size >= 2000 ? capital.run.size / 1000 : 0);
    measures.width = static_cast<std::uint16_t>(droppedWidth + (20 * capital.letters.size()));
  }

  bn::layout::PictureMeasures MeasurePicture(const SegmentBlock& /*block*/,
                                             const DeclaredPicture& picture) noexcept override {
    ++picturesAsked;
    if (picture.file != nullptr && picture.file->sized) {
      return {.height = picture.file->height,
              .widerThanCell = picture.cellRoom != 0 && picture.file->width > picture.cellRoom};
    }
    return {.height = Pixels(picture.height) != 0 ? Pixels(picture.height) : unknownPicture};
  }

  bn::layout::InlinePicture MeasureInline(const SegmentBlock& /*block*/, const DeclaredPicture& picture,
                                          std::uint16_t style) noexcept override {
    ++inlinesAsked;
    inlineRuns.push_back(style);
    inlineRooms.push_back(picture.cellRoom);
    if (picture.file == nullptr || !picture.file->sized) {
      return {};
    }
    int across = picture.file->width + (10 * style);
    if (picture.besideRoom != 0) {
      across = std::min<int>(across, picture.besideRoom);
    } else if (picture.cellRoom != 0) {
      across = std::min<int>(across, picture.cellRoom);
    }
    return {.drawn = true,
            .style = bn::layout::PictureStyle(static_cast<std::uint16_t>(std::min(across, 65535))),
            .width = static_cast<std::uint16_t>(std::min(across, 65535)),
            .height = picture.file->height};
  }

  int width = 1200;  // Of a page's text, in the made-up face's quarters of a pixel.
  std::uint16_t usualLineHeight = 20;
  std::uint16_t unknownPicture = 100;
  bn::layout::Hyphenator* hyphenator = nullptr;
  std::uint32_t hyphenPenalty = 0;
  std::uint16_t droppedWidth = 100;
  std::uint16_t columnGap = 20;
  std::uint16_t narrowestColumn = 100;
  std::uint16_t characterWidth = 0;  // None: a table's columns are even.
  bool badWidths = false;
  // Each capital whose measures the pager requested, the style item that the
  // pager reported it stands under, and how many runs the pager had requested
  // by then.
  std::vector<std::string> capitals;
  std::vector<RunStyle> capitalRuns;
  std::vector<int> capitalsAfterRuns;
  int capitalsOutOfTurn = 0;
  int blocksAsked = 0;
  int runsAsked = 0;
  int picturesAsked = 0;
  int droppedPicturesAsked = 0;
  // How many inline pictures the pager measured in their lines, the
  // style of the text around each, and the room of its cell.
  int inlinesAsked = 0;
  std::vector<std::uint16_t> inlineRuns;
  std::vector<std::uint16_t> inlineRooms;
  // Where every block of a chapter has this many characters, how many blocks
  // the pager requested that reported some other number of characters before
  // them.
  std::uint32_t charactersABlock = 0;
  int blocksMisplaced = 0;
  // The runs that the pager requested whose block was not the last block
  // whose record it requested.
  std::uint32_t lastBlockAsked = 0xFFFFFFFFU;
  int runsOutOfTurn = 0;
};

// Collects lines.
class Gathered final : public ChapterLineSink {
 public:
  void OnChapterLine(const ChapterLine& line) noexcept override { lines.push_back(line); }
  std::vector<ChapterLine> lines;
};

// ---- Lines and pages, worked out over the whole chapter ----

// The reference (tests/support/pager_reference.h) works out every line of a
// chapter without the pager, and each page by adding heights up over all of
// the chapter's lines.

using Cells = bn::test::HandCells;
using Lines = std::vector<ChapterLine>;

// A block as the reference takes one: its characters in runs, one for each
// piece of text and each picture; the picture that comes before any character;
// where a drop cap can extend no further; and the style item that a drop cap
// stands under. A link is nothing to the reference.
HandBlock HandBlockOf(const TestBlock& block) {
  HandBlock hand;
  hand.kind = block.kind;
  hand.style = block.style;
  hand.carriedOn = block.carriedOn;
  RunStyle run;
  for (const Piece& piece : block.pieces) {
    if (piece.what == Piece::What::kStyle) {
      if (hand.characters.empty()) {
        hand.capitalRun = piece.run;
      } else if (hand.capitalEnd == std::string::npos) {
        hand.capitalEnd = hand.characters.size();
      }
      run = piece.run;
      // A run of no characters, so that the reference requests the style's
      // measures where the item is, whether or not text follows it.
      hand.runs.emplace_back(hand.characters.size(), run);
    } else if (piece.what == Piece::What::kText) {
      hand.characters += piece.text;
      hand.runs.emplace_back(hand.characters.size(), run);
    } else if (piece.what == Piece::What::kPicture) {
      if (hand.characters.empty()) {
        hand.pictureFirst = true;
        hand.picture = piece.picture;
        hand.pictureWidth = piece.width;
        hand.pictureHeight = piece.height;
      }
      if (hand.capitalEnd == std::string::npos) {
        hand.capitalEnd = hand.characters.size();
      }
      hand.pictures.push_back(
          {.at = hand.characters.size(), .number = piece.picture, .width = piece.width, .height = piece.height});
      hand.characters += ChapterPager::kPictureByte;
      hand.runs.emplace_back(hand.characters.size(), run);
    }
  }
  return hand;
}

// Every line of a chapter, as the reference works them out. A block in `cells`
// is as wide as its cell, and has no drop cap. `wide` receives each block in
// `cells` that holds a picture wider than its cell, and `cut` each whose lines
// are narrower than on the page and cut a word.
Lines LinesByHand(const Chapter& chapter, const Sizes& sizes, Rules rules, const Cells& cells = {},
                  std::map<std::uint32_t, bool>* wide = nullptr, std::set<std::uint32_t>* cut = nullptr) {
  std::vector<HandBlock> blocks;
  blocks.reserve(chapter.size());
  for (const TestBlock& block : chapter) {
    blocks.push_back(HandBlockOf(block));
  }
  Lines all;
  EXPECT_TRUE(bn::test::LinesByHand(blocks, sizes, rules, LineBreaker::kUsualNodes, cells, all, wide, cut))
      << "the setter would not begin a block";
  return all;
}

ChapterPlace PlaceOf(const Lines& lines, std::size_t index, std::uint32_t blocks) {
  return index < lines.size() ? lines[index].Place() : ChapterPlace{.block = blocks, .into = 0};
}

// ---- Numbers that are the same on every run ----

std::string SomeWords(Dice& dice, std::size_t bytes) {
  static const std::array<std::string_view, 14> kWords = {
      "the ",   "quick ", "brown ",      "fox ", "caf\xC3\xA9 ",  "na\xC3\xAFve ", "\xE2\x80\x94 ",
      "jumps ", "over ",  "well-known ", "a ",   "immeasurably ", "it\nwas ",      "WIDE  "};
  std::string text;
  while (text.size() < bytes) {
    text += kWords.at(dice.Below(static_cast<std::uint32_t>(kWords.size())));
  }
  return text;
}

std::string WordsFrom(std::uint32_t seed, std::size_t bytes) {
  Dice dice(seed);
  return SomeWords(dice, bytes);
}

// A chapter of `blocks` blocks, with everything that the choice of a page
// depends on. Each number is drawn in a statement of its own.
Chapter MadeUpChapter(std::uint32_t seed, std::size_t blocks) {
  Dice dice(seed);
  Chapter chapter;
  for (std::size_t i = 0; i < blocks; ++i) {
    TestBlock block;
    Says says;
    if (dice.OneIn(3)) {
      says.lineHeight = static_cast<std::int16_t>(14 + dice.Below(30));
    }
    if (dice.OneIn(4)) {
      says.indent = static_cast<std::int16_t>(dice.Below(200));
    }
    if (dice.OneIn(5)) {
      says.left = static_cast<std::int16_t>(dice.Below(300));
    }
    if (dice.OneIn(5)) {
      says.right = static_cast<std::int16_t>(dice.Below(300));
    }
    if (dice.OneIn(3)) {
      says.before = static_cast<std::int16_t>(dice.Below(40));
    }
    if (dice.OneIn(3)) {
      says.after = static_cast<std::int16_t>(dice.Below(40));
    }
    const std::uint32_t breaks = dice.Below(24);
    says.breaking = static_cast<std::uint16_t>((breaks == 0 ? bn::epub::kBreakPageBefore : 0U) |
                                               (breaks < 4 ? bn::epub::kBreakKeepWithNext : 0U) |
                                               (breaks == 5 || breaks == 11 ? bn::epub::kBreakKeepWithPrevious : 0U) |
                                               (breaks % 5 == 1 ? bn::epub::kBreakKeepTogether : 0U));
    block.style = StyleThat(says);
    const std::uint32_t pick = dice.Below(20);
    if (pick == 0) {
      block.kind = SegmentBlockKind::kRule;
    } else if (pick == 1) {
      block.kind = SegmentBlockKind::kPicture;
      const auto number = static_cast<std::uint16_t>(dice.Below(12));
      const auto declared = static_cast<std::int16_t>(dice.OneIn(2) ? 0 : 30 + dice.Below(900));
      block.pieces.push_back(Picture(number, declared));
    } else if (pick == 2) {
      block.pieces.push_back(Words("   "));
    } else {
      block.kind = pick == 3 ? SegmentBlockKind::kHeading : SegmentBlockKind::kParagraph;
      // No more than a block may have, with room left for the bytes by which
      // SomeWords() exceeds the bytes requested, a picture in each run, and a
      // capital.
      std::size_t room = bn::epub::kSegmentMostBlockCharacters - 64;
      const std::uint32_t runs = 1 + dice.Below(4);
      for (std::uint32_t run = 0; run < runs; ++run) {
        if (dice.OneIn(2)) {
          block.pieces.push_back(InStyle(static_cast<std::uint16_t>(dice.Below(8))));
        }
        const std::uint32_t size = dice.Below(12);
        const std::size_t bytes = size == 0  ? 3000 + dice.Below(4000)
                                  : size < 3 ? 400 + dice.Below(900)
                                             : dice.Below(160);
        // Cut the words at a space where they would push the block past the
        // most. The numbers drawn are the same either way.
        std::string words = SomeWords(dice, bytes);
        if (words.size() > room) {
          const std::size_t space = room == 0 ? std::string::npos : words.rfind(' ', room - 1);
          words.resize(space == std::string::npos ? 0 : space + 1);
        }
        room -= words.size();
        block.pieces.push_back(Words(std::move(words)));
        if (dice.OneIn(8)) {
          block.pieces.push_back(Picture(static_cast<std::uint16_t>(dice.Below(12))));
        }
      }
      // One block in four records that it begins with a drop cap of one to
      // three characters, and most of those begin with one, under a style item
      // of some size, beside none to nine lines. The capitals draw no numbers
      // from the dice, so the rest of each chapter is the same as without them.
      if ((seed + i) % 4 == 0) {
        static const std::array<std::string_view, 5> kCapitals = {"T", "\xE2\x80\x9CI", "\xC3\x89", "A ",
                                                                  "\xC2\xAB\xC2\xBFQ"};
        static const std::array<std::uint16_t, 5> kSizes = {3000, 2000, 1000, 9000, 4000};
        block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockBreaking);
        block.style.breaking =
            static_cast<std::uint16_t>(block.style.breaking | ((1U + (i % 3)) << bn::epub::kBreakDroppedShift));
        std::vector<Piece> front;
        if (i % 5 != 4) {
          front.push_back(Sized(kSizes.at((i / 4) % kSizes.size()), static_cast<std::uint16_t>(i % 4)));
          front.push_back(Words(std::string(kCapitals.at((i / 2) % kCapitals.size()))));
          if (i % 3 != 2) {
            front.push_back(InStyle(0));
          }
        } else {
          // The others begin with a picture: one that the tests' rules drop
          // beside two lines, one beside more lines than the pager allows,
          // one that they do not drop, and one of no size.
          static const std::array<std::uint16_t, 4> kPictures = {1, 4, 7, 2};
          front.push_back(Picture(kPictures.at((i / 5) % kPictures.size())));
        }
        block.pieces.insert(block.pieces.begin(), front.begin(), front.end());
      }
    }
    chapter.push_back(std::move(block));
  }
  return chapter;
}

// The style of a block that continues another block of `style`, as the importer
// writes it: the paragraph's style, except for what only its first block has.
BlockStyle CarryingOn(BlockStyle style) {
  style.has =
      static_cast<std::uint16_t>((std::uint32_t{style.has} | bn::epub::kBlockIndent | bn::epub::kBlockBreaking) &
                                 ~(std::uint32_t{bn::epub::kBlockSpaceBefore} | bn::epub::kBlockMarker));
  style.indent = StyleLength{};
  style.spaceBefore = StyleLength{};
  style.breaking = static_cast<std::uint16_t>(
      (std::uint32_t{style.breaking} &
       ~(std::uint32_t{bn::epub::kBreakPageBefore} | bn::epub::kBreakDropped | bn::epub::kBreakKeepWithPrevious)) |
      bn::epub::kBreakCarriesOn);
  return style;
}

// A chapter made up as MadeUpChapter() makes one, with some of its paragraphs
// cut in two or three at a space, as the importer cuts a paragraph too long for
// a block. Each part after the first continues the one before, and begins in
// the style of the text that it continues. Each number is drawn in a statement
// of its own.
Chapter WithParagraphsCarriedOn(const Chapter& made, std::uint32_t seed) {
  Dice dice((seed * 29U) + 3U);
  Chapter chapter;
  for (const TestBlock& block : made) {
    if (block.kind != SegmentBlockKind::kParagraph || !dice.OneIn(3)) {
      chapter.push_back(block);
      continue;
    }
    TestBlock rest = block;
    const std::uint32_t cuts = 1 + dice.Below(2);
    for (std::uint32_t cut = 0; cut < cuts; ++cut) {
      // The spaces where the block may be cut, each with text of the block
      // before it.
      std::vector<std::pair<std::size_t, std::size_t>> spaces;
      for (std::size_t p = 0; p < rest.pieces.size(); ++p) {
        const std::string& text = rest.pieces[p].text;
        for (std::size_t at = 1; rest.pieces[p].what == Piece::What::kText && at + 1 < text.size(); ++at) {
          if (text[at] == ' ' && text[at - 1] != ' ' && text[at + 1] != ' ') {
            spaces.emplace_back(p, at);
          }
        }
      }
      if (spaces.empty()) {
        break;
      }
      const auto [piece, at] = spaces[dice.Below(static_cast<std::uint32_t>(spaces.size()))];
      TestBlock first = rest;
      first.pieces.resize(piece + 1);
      first.pieces[piece].text.resize(at);
      first.carriedOn = true;
      TestBlock next = rest;
      next.style = CarryingOn(rest.style);
      next.pieces.clear();
      for (std::size_t p = piece; p-- > 0;) {
        if (rest.pieces[p].what == Piece::What::kStyle) {
          next.pieces.push_back(rest.pieces[p]);  // The style the text is in.
          break;
        }
      }
      next.pieces.push_back(Words(rest.pieces[piece].text.substr(at + 1)));
      next.pieces.insert(next.pieces.end(), rest.pieces.begin() + static_cast<std::ptrdiff_t>(piece) + 1,
                         rest.pieces.end());
      chapter.push_back(std::move(first));
      rest = std::move(next);
    }
    chapter.push_back(std::move(rest));
  }
  return chapter;
}

// Returns `chapter` with half of its blocks kept as written, as the importer
// keeps a `pre`. In those blocks, a line end with spaces and tabs after it
// follows some of the spaces, unless the block would become longer than a block
// may be. Each number is drawn in a statement of its own.
Chapter WithListings(Chapter chapter, std::uint32_t seed) {
  Dice dice((seed * 17U) + 11U);
  for (TestBlock& block : chapter) {
    if (!dice.OneIn(2)) {
      continue;
    }
    block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockBreaking);
    block.style.breaking = static_cast<std::uint16_t>(block.style.breaking | bn::epub::kBreakSpaceAsWritten);
    std::size_t characters = 0;
    for (const Piece& piece : block.pieces) {
      characters += piece.what == Piece::What::kText ? piece.text.size() : 1;
    }
    for (Piece& piece : block.pieces) {
      if (piece.what != Piece::What::kText) {
        continue;
      }
      std::string text;
      for (const char ch : piece.text) {
        text += ch;
        if (ch != ' ' || characters + 32 > bn::epub::kSegmentMostBlockCharacters || !dice.OneIn(6)) {
          continue;
        }
        const std::uint32_t spaces = dice.Below(24);
        const std::uint32_t tabs = dice.OneIn(3) ? dice.Below(3) : 0;
        const std::string written = "\n" + std::string(spaces, ' ') + std::string(tabs, '\t');
        text += written;
        characters += written.size();
      }
      piece.text = std::move(text);
    }
  }
  return chapter;
}

// ---- Where cells' rows and tables begin ----

// Marks each block in a cell with how far back its row and its table begin, as
// the importer does. A row is the consecutive blocks of the same row of the
// same outermost table. A block in a table inside a cell belongs to the row
// that it appears in (the row before it, or, at a table's start, the row after
// it). A table is its consecutive rows, and a block in no cell ends both. A
// block after its table's first row also records how far that row's cells of
// the outermost table reach, counting spans.
void MarkStarts(Chapter& chapter) {
  bool open = false;
  bool keyed = false;
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint32_t rowFirst = 0;
  std::uint32_t tableFirst = 0;
  std::uint32_t firstRow = 0;  // How far the cells of the table's first row reach so far.
  for (std::uint32_t i = 0; i < chapter.size(); ++i) {
    BlockStyle& style = chapter[i].style;
    if ((style.has & bn::epub::kBlockTable) == 0 || style.tableDepth == 0) {
      open = false;
      continue;
    }
    const bool outer = style.tableDepth == 1;
    if (!open) {
      open = true;
      keyed = false;
      rowFirst = i;
      tableFirst = i;
      firstRow = 0;
    } else if (outer && keyed && style.table != table) {
      keyed = false;
      rowFirst = i;
      tableFirst = i;
      firstRow = 0;
    } else if (outer && keyed && style.row != row) {
      rowFirst = i;
    }
    if (outer) {
      keyed = true;
      table = style.table;
      row = style.row;
    }
    style.has = static_cast<std::uint16_t>(std::uint32_t{style.has} | std::uint32_t{bn::epub::kBlockTableStart});
    style.rowStart = static_cast<std::uint16_t>(i - rowFirst);
    style.tableStart = static_cast<std::uint16_t>(i - tableFirst);
    if (rowFirst == tableFirst) {
      if (outer) {
        firstRow = std::max<std::uint32_t>(firstRow, style.column + std::max<std::uint32_t>(style.columnSpan, 1));
      }
      style.tableColumns = 0;
    } else {
      style.tableColumns = static_cast<std::uint8_t>(std::min<std::uint32_t>(firstRow, 255));
    }
  }
}

// ---- A bundle with the chapter in it, and a pager over it ----

struct PagerFixture {
  explicit PagerFixture(std::size_t lineRecords = 64, std::size_t entryCount = PageFromBottom::kUsualEntries)
      : records(lineRecords), entries(entryCount) {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
  }

  void MakeBundle() {
    BundleMaker maker(page);
    ASSERT_EQ(file.Open(storage, kPath, OpenMode::kCreate), StorageStatus::kOk);
    ASSERT_EQ(maker.Begin(file), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kStrings), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kSpine), BundleStatus::kOk);
    ASSERT_EQ(maker.WriteFile(BundleFile{}), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kPictures), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(BundleTable::kContents), BundleStatus::kOk);
    ASSERT_EQ(bn::test::WriteBlankPaths(maker, 1), BundleStatus::kOk);
    BundleBook book;
    book.documents = 1;
    ASSERT_EQ(maker.Finish(book), BundleStatus::kOk);
    while (maker.Step()) {
    }
    ASSERT_EQ(maker.Status(), BundleStatus::kOk);
    file.Close();
    ASSERT_EQ(file.Open(storage, kPath, OpenMode::kUpdate), StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), BundleStatus::kOk);
  }

  // Writes the chapter into a new bundle, marking its cells with where their
  // rows and tables begin unless `markStarts` is false. Opens the chapter for
  // reading, and makes the pager.
  void Write(const Chapter& written, const Sizes& pictureSizes = {}) {
    chapter = written;
    if (markStarts) {
      MarkStarts(chapter);
    }
    sizes = pictureSizes;
    MakeBundle();
    ASSERT_EQ(writer.Begin(file, bundle.DataEnd()), SegmentStatus::kOk);
    // The one language a run of these chapters may be in.
    ASSERT_EQ(writer.Language("fr"), 1);
    std::uint32_t source = 0;
    for (const TestBlock& block : chapter) {
      source += 100;
      ASSERT_EQ(writer.BeginBlock(block.kind, block.kind == SegmentBlockKind::kHeading ? 2 : 0, block.style, source),
                SegmentStatus::kOk);
      for (const Piece& piece : block.pieces) {
        switch (piece.what) {
          case Piece::What::kText:
            // A piece at a time, each cut where a character ends, wherever that
            // falls, as a document's text arrives.
            for (std::size_t at = 0; at < piece.text.size();) {
              std::size_t end = std::min(piece.text.size(), at + 700);
              while (end < piece.text.size() && (static_cast<std::uint8_t>(piece.text[end]) & 0xC0U) == 0x80U) {
                ++end;
              }
              ASSERT_EQ(writer.Text(std::string_view(piece.text).substr(at, end - at)), SegmentStatus::kOk);
              at = end;
            }
            break;
          case Piece::What::kStyle:
            ASSERT_EQ(writer.Style(piece.run), SegmentStatus::kOk);
            break;
          case Piece::What::kPicture:
            ASSERT_EQ(writer.Picture(piece.picture, 0, piece.width, piece.height, "a picture"), SegmentStatus::kOk);
            break;
          case Piece::What::kLink:
            ASSERT_EQ(writer.LinkStart(LinkKind::kInside, 0, piece.text), SegmentStatus::kOk);
            break;
          case Piece::What::kLinkEnd:
            ASSERT_EQ(writer.LinkEnd(), SegmentStatus::kOk);
            break;
        }
      }
      ASSERT_EQ(writer.EndBlock(block.carriedOn), SegmentStatus::kOk);
    }
    Finish();
  }

  // Ends the chapter that the writer received, commits it and opens it.
  void Finish() {
    ASSERT_EQ(writer.BeginEndBlocks(), SegmentStatus::kOk);
    while (writer.Step()) {
    }
    ASSERT_EQ(writer.Status(), SegmentStatus::kOk);
    for (std::size_t i = 0; i < writer.Pictures(); ++i) {
      if (const auto found = sizes.find(writer.PictureNumber(i)); found != sizes.end()) {
        ASSERT_EQ(writer.SetPictureSize(i, found->second.first, found->second.second), SegmentStatus::kOk);
      }
    }
    ASSERT_EQ(writer.BeginFinish(ChapterState::kWhole, 0, 0), SegmentStatus::kOk);
    while (writer.Step()) {
    }
    ASSERT_EQ(writer.Status(), SegmentStatus::kOk);
    ASSERT_EQ(bundle.Commit(0, writer.Chapter()), BundleStatus::kOk);
    const std::expected<BundleChapter, BundleStatus> record = bundle.ReadChapter(0);
    ASSERT_TRUE(record.has_value());
    ASSERT_EQ(reader.Open(file, *record), SegmentStatus::kOk);
  }

  Lines ByHand() const { return LinesByHand(chapter, sizes, rules); }
  std::uint32_t Blocks() const { return static_cast<std::uint32_t>(chapter.size()); }

  // Runs the work that was begun to its end, and checks that each step stays
  // within what a step may do.
  PagerStatus Run() {
    std::size_t steps = 0;
    for (bool more = true; more; ++steps) {
      const std::size_t before = storage.reads.size();
      more = pager.Step();
      std::size_t bytes = 0;
      for (std::size_t i = before; i < storage.reads.size(); ++i) {
        bytes += storage.reads[i].size;
      }
      const ChapterPager::StepWork& work = pager.LastStep();
      EXPECT_LE(storage.reads.size() - before, 2U) << "more than two reads of storage in a step";
      EXPECT_LE(bytes, 8192U);
      EXPECT_LE(work.readerCalls + work.setterCalls, 1)
          << "a step that called both the segment reader and the setter, or one of them twice";
      EXPECT_LE(work.lines, nodes.size());
      EXPECT_TRUE(work.readerCalls != 0 || storage.reads.size() == before)
          << "a read of storage with no call of the segment reader";
      mostLines = std::max(mostLines, work.lines);
      if (steps > 4'000'000) {
        ADD_FAILURE() << "the work does not end";
        break;
      }
    }
    stepsTaken += steps;
    return pager.Status();
  }

  struct Got {
    PagerStatus status = PagerStatus::kOk;
    ChapterPage page;
    Lines lines;
  };

  Got Result(PagerStatus begun) {
    Got got;
    got.status = begun == PagerStatus::kOk ? Run() : begun;
    got.page = pager.Page();
    got.lines.assign(pager.Lines().begin(), pager.Lines().end());
    return got;
  }
  Got Down(ChapterPlace first) { return Result(pager.BeginDown(first, pageHeight)); }
  Got Up(ChapterPlace before) { return Result(pager.BeginUp(before, pageHeight)); }
  Got About(ChapterPlace place) { return Result(pager.BeginAbout(place, pageHeight)); }
  Lines LinesOf(std::uint32_t block) {
    Gathered gathered;
    const PagerStatus begun = pager.BeginLines(block, gathered, pageHeight);
    EXPECT_EQ(begun, PagerStatus::kOk);
    EXPECT_EQ(Run(), PagerStatus::kOk);
    return gathered.lines;
  }

  FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  alignas(4) std::array<std::uint8_t, 4096> readerPage{};
  std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(bn::epub::kSegmentWriterBytes, 0xEE);
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  SegmentWriter writer{memory};
  SegmentReader reader{readerPage};
  MadeUpFace face;
  Rules rules;
  std::vector<LineBreaker::Node> nodes = std::vector<LineBreaker::Node>(LineBreaker::kUsualNodes);
  std::vector<ParagraphSetter::Record> setterRecords =
      std::vector<ParagraphSetter::Record>(ParagraphSetter::kUsualRecords);
  ParagraphSetter setter{nodes, setterRecords};
  std::vector<ChapterLine> records;
  std::vector<PageFromBottom::Entry> entries;
  ChapterPager pager{reader, setter, face, rules, entries, records};
  Chapter chapter;
  Sizes sizes;
  bool markStarts = true;
  std::uint16_t pageHeight = 400;
  std::size_t stepsTaken = 0;
  std::uint32_t mostLines = 0;
};

// Checks what two lines must have in common; a line on a page also has a top.
void ExpectSameLine(const ChapterLine& got, const ChapterLine& want, const std::string& what) {
  EXPECT_EQ(got.block, want.block) << what;
  EXPECT_EQ(got.begin, want.begin) << what;
  EXPECT_EQ(got.end, want.end) << what;
  EXPECT_EQ(got.width, want.width) << what;
  EXPECT_EQ(got.indent, want.indent) << what;
  EXPECT_EQ(got.height, want.height) << what;
  EXPECT_EQ(got.gap, want.gap) << what;
  EXPECT_EQ(got.spaces, want.spaces) << what;
  EXPECT_EQ(int{got.flags}, int{want.flags}) << what;
  EXPECT_EQ(int{got.beside}, int{want.beside}) << what;
}

std::string Named(const char* what, ChapterPlace place) {
  return std::string(what) + " " + std::to_string(place.block) + "+" + std::to_string(place.into);
}

// Checks that the page is the chapter's lines from `first` up to `end`, each
// where adding up the heights puts it.
void ExpectPage(const PagerFixture::Got& got, const Lines& all, std::size_t first, std::size_t end, bool filledDown,
                std::uint32_t blocks, const std::string& what, const ChapterPlace* next = nullptr) {
  ASSERT_EQ(got.status, PagerStatus::kOk) << what;
  ASSERT_TRUE(got.page.found) << what;
  EXPECT_EQ(got.page.filledDown, filledDown) << what;
  EXPECT_FALSE(got.page.cutShort) << what;
  EXPECT_EQ(got.page.first, PlaceOf(all, first, blocks))
      << what << ": it begins at " << got.page.first.block << "+" << got.page.first.into;
  EXPECT_EQ(got.page.next, next != nullptr ? *next : PlaceOf(all, end, blocks))
      << what << ": it ends at " << got.page.next.block << "+" << got.page.next.into;
  ASSERT_EQ(got.page.lines, end - first) << what;
  ASSERT_EQ(got.lines.size(), end - first) << what;
  EXPECT_EQ(got.page.height, HeightOf(all, first, end)) << what;
  std::uint32_t y = 0;
  for (std::size_t i = first; i < end; ++i) {
    const std::string which = what + ", line " + std::to_string(i - first);
    ExpectSameLine(got.lines[i - first], all[i], which);
    const std::uint32_t top = i == first ? (Starts(all[i]) ? all[i].gap : 0U) : y + all[i].gap;
    EXPECT_EQ(got.lines[i - first].top, top) << which;
    y = top + all[i].height;
  }
}

// Checks the page above a place against adding up the heights: filled down from
// its first line if that line starts a page, and filled up to the place
// otherwise.
void ExpectPageAbove(const PagerFixture::Got& got, const Lines& all, ChapterPlace before, std::uint16_t pageHeight,
                     std::uint32_t blocks) {
  const std::string what = Named("the page above", before);
  const std::size_t end = LinesAbove(all, before);
  if (end == 0) {
    EXPECT_EQ(got.status, PagerStatus::kOk) << what;
    EXPECT_FALSE(got.page.found) << what;
    return;
  }
  const std::size_t first = UpByHand(all, end, pageHeight);
  if (Starts(all[first])) {
    ExpectPage(got, all, first, DownByHand(all, first, pageHeight), true, blocks, what);
  } else {
    ExpectPage(got, all, first, end, false, blocks, what, &before);
  }
}

// ---- Rows of tables, worked out over the whole chapter ----

// How deeply a block is nested in tables: 0 in none, 1 in a cell of a table
// that is in no cell, and 2 deeper.
int DepthOf(const TestBlock& block) {
  if ((block.style.has & bn::epub::kBlockTable) == 0 || block.style.tableDepth == 0) {
    return 0;
  }
  return block.style.tableDepth == 1 ? 1 : 2;
}

// Whether a block records where its row and its table begin.
bool Marked(const TestBlock& block) {
  return DepthOf(block) != 0 && (std::uint32_t{block.style.has} & std::uint32_t{bn::epub::kBlockTableStart}) != 0;
}

struct HandRow {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
  std::uint32_t table = 0;  // Its table's first block.
  bool deeper = false;      // A block of it is in a table inside a cell.
};

// The rows of a chapter: the consecutive blocks that record that their row
// begins at the same block.
std::vector<HandRow> RowsByHand(const Chapter& chapter) {
  std::vector<HandRow> rows;
  for (std::uint32_t i = 0; i < chapter.size(); ++i) {
    if (!Marked(chapter[i])) {
      continue;
    }
    const std::uint32_t first = i - chapter[i].style.rowStart;
    if (rows.empty() || rows.back().first != first || rows.back().last + 1 != i) {
      rows.push_back(HandRow{.first = first, .last = i, .table = i - chapter[i].style.tableStart});
    }
    rows.back().last = i;
    rows.back().deeper = rows.back().deeper || DepthOf(chapter[i]) == 2;
  }
  return rows;
}

// How many columns a table has: how far the cells of the outermost table in its
// first row reach, counting spans.
int ColumnsByHand(const Chapter& chapter, std::uint32_t first) {
  int columns = 0;
  for (std::uint32_t i = first; i < chapter.size(); ++i) {
    const BlockStyle& style = chapter[i].style;
    if (!Marked(chapter[i]) || style.rowStart != i - first || style.tableStart != i - first) {
      break;
    }
    if (DepthOf(chapter[i]) == 1) {
      const int span = style.columnSpan == 0 ? 1 : style.columnSpan;
      columns = std::max(columns, style.column + span);
    }
  }
  return columns;
}

// What a chapter's pages are made of, worked out over the whole chapter: its
// lines as the page chooser sees them, where a row laid out side by side is one
// line as high as its highest cell; and the records that each of those lines is
// on a page, where a row's records have their tops measured down the row.
struct ByHand {
  Lines units;
  std::vector<Lines> records;
  std::vector<std::uint32_t> lastBlocks;  // The last block of each.
  Lines all;                              // Every line, as the pager passes a block's lines.
  std::size_t wideRows = 0;               // Rows laid out in order for a picture wider than its cell,
  std::size_t cutRows = 0;                // and only because a cell cuts a word.

  // The line, as the page chooser sees lines, that holds a place.
  std::size_t Holding(ChapterPlace place) const {
    for (std::size_t i = 0; i < units.size(); ++i) {
      if (units[i].block < place.block && lastBlocks[i] >= place.block) {
        return i;  // A row.
      }
    }
    return LineHolding(units, place);
  }
};

ByHand PagesByHand(const Chapter& chapter, const Sizes& sizes, Rules rules, std::uint16_t pageHeight,
                   std::size_t recordCount) {
  const std::vector<HandRow> rows = RowsByHand(chapter);
  // Rows that can be laid out side by side as far as their blocks' records
  // show, and where each of their blocks goes.
  std::vector<bool> side(rows.size(), false);
  Cells cells;
  for (std::size_t r = 0; r < rows.size(); ++r) {
    const HandRow& row = rows[r];
    // The row's columns share the page's text.
    const int columns = ColumnsByHand(chapter, row.table);
    if (row.deeper || columns == 0) {
      continue;
    }
    SegmentBlock head;
    head.style = chapter[row.first].style;
    BlockMeasures first;
    rules.MeasureBlock(head, first);
    const int gaps = first.columnGap * (columns - 1);
    if (gaps >= rules.width) {
      continue;
    }
    const int column = (rules.width - gaps) / columns;
    if (column < std::max<int>(first.narrowestColumn, 1)) {
      continue;
    }
    side[r] = true;
    for (std::uint32_t b = row.first; b <= row.last; ++b) {
      const BlockStyle& style = chapter[b].style;
      const int at = std::min<int>(style.column, columns - 1);
      const int span = std::min<int>(style.columnSpan == 0 ? 1 : style.columnSpan, columns - at);
      const int cell = (span * column) + ((span - 1) * first.columnGap);
      const int from = at * (column + first.columnGap);
      const int cellLeft = head.style.direction != 0 ? rules.width - from - cell : from;
      // The block's own margins inside its cell: on a side where there is
      // another column, no more than two gaps, and together no more than what
      // each column the cell spans has beyond the narrowest it may be.
      SegmentBlock own;
      own.style = style;
      BlockMeasures measures;
      rules.MeasureBlock(own, measures);
      int left = std::min<int>(measures.left, rules.width - measures.restWidth);
      int right = rules.width - measures.restWidth - left;
      const bool leftmost = head.style.direction != 0 ? at + span == columns : at == 0;
      const bool rightmost = head.style.direction != 0 ? at == 0 : at + span == columns;
      left = leftmost ? left : std::min<int>(left, 2 * first.columnGap);
      right = rightmost ? right : std::min<int>(right, 2 * first.columnGap);
      const int spare = span * (column - std::max<int>(first.narrowestColumn, 1));
      if (left + right > spare) {
        left = left * spare / (left + right);
        right = spare - left;
      }
      cells[b] = {.left = static_cast<std::uint16_t>(cellLeft + left),
                  .room = static_cast<std::uint16_t>(cell - left - right)};
    }
  }
  // Each row's cells, with each cell's blocks one under another, and how high
  // the highest cell stands. A row higher than the page, with more lines than
  // a page has records for, with a picture wider than its cell, or with a cell
  // that cuts a word, is laid out in order.
  const auto rowOf = [&rows](std::uint32_t block) {
    for (std::size_t r = 0; r < rows.size(); ++r) {
      if (block >= rows[r].first && block <= rows[r].last) {
        return r;
      }
    }
    return rows.size();
  };
  struct Laid {
    Lines lines;
    std::uint32_t height = 0;
  };
  const auto lay = [&chapter](const Lines& all, const HandRow& row) {
    Laid laid;
    // A cell further over than the table's columns is in its last column.
    const int columns = std::max(ColumnsByHand(chapter, row.table), 1);
    std::uint32_t cell = 0;
    int column = -1;
    std::uint32_t block = 0xFFFFFFFFU;
    bool cellFirst = true;
    for (ChapterLine line : all) {
      if (line.block < row.first || line.block > row.last) {
        continue;
      }
      if (line.block != block) {
        block = line.block;
        const int now = std::min<int>(chapter[block].style.column, columns - 1);
        cellFirst = block == row.first || now != column;
        if (cellFirst) {
          column = now;
          cell = 0;
        }
      }
      const std::uint32_t above = line.Is(bn::layout::kLineFirst) && !cellFirst ? line.gap : 0U;
      line.top = cell + above;
      cell = line.top + line.height;
      laid.height = std::max(laid.height, cell);
      if (!laid.lines.empty()) {
        line.flags = static_cast<std::uint8_t>(
            (std::uint32_t{line.flags} & ~(std::uint32_t{bn::layout::kLineKept} | bn::layout::kLineStarts)) |
            bn::layout::kLineSameRow);
      }
      laid.lines.push_back(line);
    }
    return laid;
  };
  std::map<std::uint32_t, bool> wide;
  std::set<std::uint32_t> cut;
  Lines all = LinesByHand(chapter, sizes, rules, cells, &wide, &cut);
  bool changed = false;
  std::size_t wideRows = 0;
  std::size_t cutRows = 0;
  for (std::size_t r = 0; r < rows.size(); ++r) {
    if (!side[r]) {
      continue;
    }
    const Laid laid = lay(all, rows[r]);
    const auto widePicture = wide.lower_bound(rows[r].first);
    const bool holdsWide = widePicture != wide.end() && widePicture->first <= rows[r].last;
    wideRows += holdsWide ? 1U : 0U;
    const auto cutBlock = cut.lower_bound(rows[r].first);
    const bool cuts = cutBlock != cut.end() && *cutBlock <= rows[r].last;
    const bool high = laid.height > pageHeight || laid.lines.size() > recordCount;
    cutRows += cuts && !high && !holdsWide ? 1U : 0U;
    if (high || holdsWide || cuts) {
      side[r] = false;
      changed = true;
      for (std::uint32_t b = rows[r].first; b <= rows[r].last; ++b) {
        cells.erase(b);
      }
    }
  }
  if (changed) {
    all = LinesByHand(chapter, sizes, rules, cells, &wide);
  }

  ByHand made;
  made.all = all;
  made.wideRows = wideRows;
  made.cutRows = cutRows;
  for (std::size_t i = 0; i < all.size();) {
    const std::size_t r = rowOf(all[i].block);
    if (r == rows.size() || !side[r]) {
      made.units.push_back(all[i]);
      made.records.push_back({all[i]});
      made.lastBlocks.push_back(all[i].block);
      ++i;
      continue;
    }
    const Laid laid = lay(all, rows[r]);
    ChapterLine unit;
    unit.block = rows[r].first;
    unit.height = static_cast<std::uint16_t>(std::clamp<std::uint32_t>(laid.height, 1, 65535));
    unit.gap = laid.lines.front().gap;
    unit.flags = static_cast<std::uint8_t>(std::uint32_t{laid.lines.front().flags} &
                                           (std::uint32_t{bn::layout::kLineKept} | bn::layout::kLineStarts));
    made.units.push_back(unit);
    made.records.push_back(laid.lines);
    made.lastBlocks.push_back(rows[r].last);
    i += laid.lines.size();
  }
  return made;
}

// Checks that the page is the lines from `first` up to `end` of those that the
// page chooser sees, as their records, each where adding up the heights puts
// it.
void ExpectRowPage(const PagerFixture::Got& got, const ByHand& hand, std::size_t first, std::size_t end,
                   bool filledDown, std::uint32_t blocks, const std::string& what, const ChapterPlace* next = nullptr) {
  ASSERT_EQ(got.status, PagerStatus::kOk) << what;
  ASSERT_TRUE(got.page.found) << what;
  EXPECT_EQ(got.page.filledDown, filledDown) << what;
  EXPECT_FALSE(got.page.cutShort) << what;
  EXPECT_EQ(got.page.first, PlaceOf(hand.units, first, blocks))
      << what << ": it begins at " << got.page.first.block << "+" << got.page.first.into;
  EXPECT_EQ(got.page.next, next != nullptr ? *next : PlaceOf(hand.units, end, blocks))
      << what << ": it ends at " << got.page.next.block << "+" << got.page.next.into;
  EXPECT_EQ(got.page.height, HeightOf(hand.units, first, end)) << what;
  std::size_t at = 0;
  std::uint32_t y = 0;
  for (std::size_t i = first; i < end; ++i) {
    const ChapterLine& unit = hand.units[i];
    const std::uint32_t top = i == first ? (Starts(unit) ? unit.gap : 0U) : y + unit.gap;
    y = top + unit.height;
    for (const ChapterLine& want : hand.records[i]) {
      const std::string which = what + ", record " + std::to_string(at);
      ASSERT_LT(at, got.lines.size()) << which;
      const ChapterLine& line = got.lines[at];
      ExpectSameLine(line, want, which);
      EXPECT_EQ(line.left, want.left) << which;
      EXPECT_EQ(line.room, want.room) << which;
      EXPECT_EQ(line.top, top + want.top) << which;
      ++at;
    }
  }
  EXPECT_EQ(got.lines.size(), at) << what;
  EXPECT_EQ(got.page.lines, at) << what;
}

// ---- A block's lines ----

TEST(ChapterPager, OffersOnlyWholeParagraphsAndCanResumeAfterFallback) {
  class Source final : public bn::layout::ParagraphSource {
   public:
    bn::layout::TextMeasure* Prepare(std::string_view text, std::uint16_t style) noexcept override {
      offered.emplace_back(text, style);
      return text == "decline" ? nullptr : &measure;
    }
    std::vector<std::pair<std::string, std::uint16_t>> offered;
    MadeUpFace measure;
  };
  Source source;
  PagerFixture fixture;
  auto styled = Paragraph("styled");
  styled.pieces.insert(styled.pieces.begin(), InStyle(1));
  auto mixed = Paragraph("first");
  mixed.pieces.push_back(InStyle(2));
  mixed.pieces.push_back(Words("second"));
  auto picture = Paragraph("before");
  picture.pieces.push_back(Picture(0));
  auto continues = Paragraph("continued");
  continues.carriedOn = true;
  const auto rest = Paragraph("rest", CarryingOn({}));
  fixture.Write({styled, mixed, picture, continues, rest, Paragraph("decline"), Paragraph("again")});
  const auto control = fixture.Down({});
  ASSERT_EQ(control.status, PagerStatus::kOk);
  fixture.pager.UseParagraphSource(&source);
  const auto page = fixture.Down({});
  ASSERT_EQ(page.status, PagerStatus::kOk);
  ASSERT_EQ(control.lines.size(), page.lines.size());
  for (std::size_t i = 0; i < page.lines.size(); ++i) {
    ExpectSameLine(page.lines[i], control.lines[i], "with a paragraph source");
  }
  EXPECT_EQ(page.page.next, control.page.next);
  const std::vector<std::pair<std::string, std::uint16_t>> expected{{"styled", 1}, {"decline", 0}, {"again", 0}};
  EXPECT_EQ(source.offered, expected);
  EXPECT_EQ(source.measure.BytesMeasured(), 11U);
}

TEST(ChapterPager, OffersAdjacentTextOnceAndNeverOffersAPrefix) {
  class Source final : public bn::layout::ParagraphSource {
   public:
    bn::layout::TextMeasure* Prepare(std::string_view text, std::uint16_t) noexcept override {
      offered.emplace_back(text);
      return nullptr;
    }
    std::vector<std::string> offered;
  };
  Source source;
  const auto text = WordsFrom(1, 2300) + "\n\nend";
  auto styled = Paragraph(text);
  styled.pieces.push_back(InStyle(1));
  styled.pieces.push_back(Words("a change"));
  auto continued = Paragraph(text);
  continued.carriedOn = true;
  PagerFixture f;
  f.Write({Paragraph(text), styled, Paragraph(WordsFrom(2, 4200)), continued, Paragraph("rest", CarryingOn({}))});
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    f.pager.UseParagraphSource(nullptr);
    const auto control = f.LinesOf(block);
    f.pager.UseParagraphSource(&source);
    const auto lines = f.LinesOf(block);
    ASSERT_EQ(lines.size(), control.size());
    for (std::size_t i = 0; i < lines.size(); ++i) {
      ExpectSameLine(lines[i], control[i], "after gathering adjacent text");
    }
  }
  EXPECT_EQ(source.offered, std::vector<std::string>{text});
}

TEST(ChapterPager, ReturnsEachBlocksLinesAsTheSetterLaysOutTheBlocksText) {
  PagerFixture f;
  f.Write(MadeUpChapter(11, 70), {{1, {300, 200}}, {4, {800, 2000}}, {7, {10, 10}}});
  const Lines all = f.ByHand();
  std::size_t at = 0;
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    const Lines lines = f.LinesOf(block);
    ASSERT_FALSE(lines.empty()) << block;
    for (const ChapterLine& line : lines) {
      ASSERT_LT(at, all.size());
      ExpectSameLine(line, all[at], "block " + std::to_string(block) + ", line at " + std::to_string(line.begin));
      EXPECT_EQ(line.top, 0U);
      ++at;
    }
  }
  EXPECT_EQ(at, all.size());
  // The chapter had some of everything to lay out.
  const auto any = [&all](std::uint8_t flag) {
    return std::ranges::any_of(all, [flag](const ChapterLine& line) { return line.Is(flag); });
  };
  EXPECT_TRUE(any(bn::layout::kLineKept));
  EXPECT_TRUE(any(bn::layout::kLineLast));
  EXPECT_GT(std::count_if(all.begin(), all.end(), Starts), 1);
  EXPECT_GT(all.size(), f.Blocks() * 3U);
}

TEST(ChapterPager, MakesOneEmptyLineForABlockThatProducesNoLine) {
  PagerFixture f;
  TestBlock rule;
  rule.kind = SegmentBlockKind::kRule;
  rule.style = StyleThat({.lineHeight = 9, .before = 7});
  f.Write({Paragraph("One."), rule, Paragraph("    "), Paragraph("Two.")});
  for (const std::uint32_t block : {1U, 2U}) {
    const Lines lines = f.LinesOf(block);
    ASSERT_EQ(lines.size(), 1U) << block;
    EXPECT_EQ(lines[0].begin, 0U);
    EXPECT_EQ(lines[0].end, 0U);
    EXPECT_EQ(lines[0].width, 0U);
    EXPECT_TRUE(lines[0].Is(bn::layout::kLineLast));
  }
  EXPECT_EQ(f.LinesOf(1)[0].height, 9);
  EXPECT_EQ(f.LinesOf(1)[0].gap, 7);
  // And such a line is on a page like any other.
  const PagerFixture::Got page = f.Down({0, 0});
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(page.page.height, 20U + 7U + 9U + 20U + 20U);
}

TEST(ChapterPager, AddsTheSpaceAfterABlockToTheSpaceBeforeTheNext) {
  PagerFixture f;
  f.Write({Paragraph("One.", StyleThat({.before = 50, .after = 11})), Paragraph("Two.", StyleThat({.before = 5})),
           Paragraph("Three."), Paragraph(WordsFrom(3, 400), StyleThat({.before = 6}))});
  EXPECT_EQ(f.LinesOf(0)[0].gap, 50);
  EXPECT_EQ(f.LinesOf(1)[0].gap, 16);
  EXPECT_EQ(f.LinesOf(2)[0].gap, 0);
  // Only above a block's first line.
  const Lines long4 = f.LinesOf(3);
  ASSERT_GT(long4.size(), 2U);
  EXPECT_EQ(long4[0].gap, 6);
  EXPECT_EQ(long4[1].gap, 0);
  // The chapter's first line starts a page and brings its space with it. The
  // other lines' spaces are between them and the line before.
  const PagerFixture::Got page = f.Down({0, 0});
  ASSERT_GE(page.lines.size(), 4U);
  EXPECT_EQ(page.lines[0].top, 50U);
  EXPECT_EQ(page.lines[1].top, 50U + 20U + 16U);
  EXPECT_EQ(page.lines[2].top, 50U + 20U + 16U + 20U);
}

TEST(ChapterPager, MarksWhatIsKeptWithTheLineBeforeAndWhatStartsAPage) {
  PagerFixture f;
  const std::string longText = WordsFrom(5, 500);
  f.Write({Paragraph("A heading", StyleThat({.breaking = bn::epub::kBreakKeepWithNext})), Paragraph(longText),
           Paragraph(longText, StyleThat({.breaking = bn::epub::kBreakKeepTogether})),
           Paragraph(longText, StyleThat({.breaking = bn::epub::kBreakPageBefore})), Paragraph("Last.")});
  const auto flagsOf = [&f](std::uint32_t block) {
    std::vector<int> flags;
    for (const ChapterLine& line : f.LinesOf(block)) {
      flags.push_back(static_cast<int>(std::uint32_t{line.flags} &
                                       (std::uint32_t{bn::layout::kLineKept} | bn::layout::kLineStarts)));
    }
    return flags;
  };
  const int kept = bn::layout::kLineKept;
  const int starts = bn::layout::kLineStarts;
  EXPECT_EQ(flagsOf(0), std::vector<int>({starts}));
  // The line under the heading, and the paragraph's second line.
  const std::vector<int> under = flagsOf(1);
  ASSERT_GT(under.size(), 3U);
  EXPECT_EQ(under[0], kept);
  EXPECT_EQ(under[1], kept);
  EXPECT_EQ(std::count(under.begin(), under.end(), 0), static_cast<std::ptrdiff_t>(under.size() - 2));
  const std::vector<int> together = flagsOf(2);
  EXPECT_EQ(together[0], 0);
  EXPECT_EQ(std::count(together.begin(), together.end(), kept), static_cast<std::ptrdiff_t>(together.size() - 1));
  const std::vector<int> broken = flagsOf(3);
  EXPECT_EQ(broken[0], starts);
  EXPECT_EQ(std::count(broken.begin(), broken.end(), 0), static_cast<std::ptrdiff_t>(broken.size() - 1));
  EXPECT_EQ(flagsOf(4), std::vector<int>({0}));
}

TEST(ChapterPager, KeepsABlocksFirstLineWithTheLineBeforeIfEitherBlockIsKeptWithTheOther) {
  PagerFixture f;
  const BlockStyle withNext = StyleThat({.breaking = bn::epub::kBreakKeepWithNext});
  const BlockStyle withPrevious = StyleThat({.breaking = bn::epub::kBreakKeepWithPrevious});
  f.Write({Paragraph("One.", withPrevious), Paragraph("Two.", withPrevious), Paragraph("Three."),
           Paragraph("Four.", withNext), Paragraph("Five.", withPrevious), Paragraph("Six.")});
  std::vector<bool> kept;
  kept.reserve(6);
  for (std::uint32_t block = 0; block < 6; ++block) {
    kept.push_back(f.LinesOf(block).at(0).Is(bn::layout::kLineKept));
  }
  EXPECT_EQ(kept, (std::vector<bool>{true, true, false, false, true, false}));

  // Pages of 20-pixel lines, three to a page: a page that would end between
  // the second and the third of three lines that are kept with each other ends
  // before the first of them.
  PagerFixture g;
  g.Write({Paragraph("One."), Paragraph("Two."), Paragraph("Three.", withPrevious), Paragraph("Four.", withPrevious),
           Paragraph("Five.")});
  g.pageHeight = 60;
  PagerFixture::Got page = g.Down({0, 0});
  EXPECT_EQ(page.page.lines, 1U);
  EXPECT_EQ(page.page.next, (ChapterPlace{1, 0}));
  page = g.Down({1, 0});
  EXPECT_EQ(page.page.lines, 3U);
  EXPECT_EQ(page.page.next, (ChapterPlace{4, 0}));
}

// A block of `lines` lines on a page 1,200 wide. "abcd " is 162 wide, so a line
// holds seven words.
TestBlock BlockOfLines(int lines, SegmentBlockKind kind = SegmentBlockKind::kParagraph, const BlockStyle& style = {}) {
  std::string text;
  for (int i = 0; i < 7 * lines; ++i) {
    text += i == 0 ? "abcd" : " abcd";
  }
  TestBlock block = Paragraph(text, style);
  block.kind = kind;
  return block;
}

std::vector<bool> KeptLines(PagerFixture& fixture, std::uint32_t block) {
  std::vector<bool> kept;
  for (const ChapterLine& line : fixture.LinesOf(block)) {
    kept.push_back(line.Is(bn::layout::kLineKept));
  }
  return kept;
}

TEST(ChapterPager, FillsAPageEvenWhereThatLeavesOneLineOfAParagraph) {
  PagerFixture f;
  f.Write({BlockOfLines(3), BlockOfLines(2), BlockOfLines(4), BlockOfLines(1)});
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    const std::vector<bool> kept = KeptLines(f, block);
    EXPECT_EQ(std::count(kept.begin(), kept.end(), true), 0) << block;
  }
  const Lines two = f.LinesOf(1);
  const Lines four = f.LinesOf(2);
  ASSERT_EQ(two.size(), 2U);
  ASSERT_EQ(four.size(), 4U);

  // Pages of four 20-pixel lines. The first ends with the first line of the
  // paragraph of two, and the second begins with its last.
  f.pageHeight = 80;
  PagerFixture::Got page = f.Down({0, 0});
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(page.page.next, two[1].Place());
  page = f.Down(two[1].Place());
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(page.page.next, four[3].Place());

  // A page filled up from there is as full, and so is one that a chapter opens
  // at: it begins with the line it is opened at.
  page = f.Up(four[3].Place());
  EXPECT_EQ(page.page.first, two[1].Place());
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(f.About(two[1].Place()).page.first, two[1].Place());
  EXPECT_EQ(f.About(four[3].Place()).page.first, four[3].Place());
}

TEST(ChapterPager, KeepsAHeadingsLinesAndTheFirstTwoUnderItTogether) {
  // A heading by its kind, and a title that is one only by being kept with
  // what follows.
  const BlockStyle withNext = StyleThat({.breaking = bn::epub::kBreakKeepWithNext});
  for (const SegmentBlockKind kind : {SegmentBlockKind::kHeading, SegmentBlockKind::kParagraph}) {
    SCOPED_TRACE(static_cast<int>(kind));
    PagerFixture f;
    f.Write({BlockOfLines(2), BlockOfLines(3, kind, withNext), BlockOfLines(4), BlockOfLines(2)});
    EXPECT_EQ(KeptLines(f, 1), (std::vector<bool>{false, true, true}));
    EXPECT_EQ(KeptLines(f, 2), (std::vector<bool>{true, true, false, false}));
    // Six lines fill the page, but the sixth would leave the heading with one
    // line under it.
    f.pageHeight = 120;
    PagerFixture::Got page = f.Down({0, 0});
    EXPECT_EQ(page.page.lines, 2U);
    EXPECT_EQ(page.page.next, (ChapterPlace{1, 0}));
    f.pageHeight = 140;
    page = f.Down({0, 0});
    EXPECT_EQ(page.page.lines, 7U);
    // Opened at its last line, the heading is shown from its first.
    EXPECT_EQ(f.About(f.LinesOf(1)[2].Place()).page.first, (ChapterPlace{1, 0}));
  }
  // A heading that is not kept with what follows keeps its own lines together.
  PagerFixture alone;
  alone.Write({BlockOfLines(4, SegmentBlockKind::kHeading), BlockOfLines(2)});
  EXPECT_EQ(KeptLines(alone, 0), (std::vector<bool>{false, true, false, true}));
  EXPECT_EQ(KeptLines(alone, 1), (std::vector<bool>{false, false}));

  // Where the heading goes on in the next block, the last line of the first is
  // not the heading's last, even one that a line feed ends.
  TestBlock begun = BlockOfLines(3, SegmentBlockKind::kParagraph, withNext);
  begun.pieces.push_back(Words("\n"));
  begun.carriedOn = true;
  PagerFixture carried;
  carried.Write({begun, BlockOfLines(2, SegmentBlockKind::kParagraph, CarryingOn(withNext))});
  EXPECT_EQ(KeptLines(carried, 0), (std::vector<bool>{false, true, false}));
  EXPECT_EQ(KeptLines(carried, 1), (std::vector<bool>{false, true}));
}

TEST(ChapterPager, MakesTheLinesOfABlockThatIsAPictureAsHighAsThePicture) {
  PagerFixture f;
  TestBlock sized;
  sized.kind = SegmentBlockKind::kPicture;
  sized.pieces = {Picture(3, 55)};
  TestBlock declared;
  declared.kind = SegmentBlockKind::kPicture;
  declared.pieces = {Picture(4, 55)};
  TestBlock unknown;
  unknown.kind = SegmentBlockKind::kPicture;
  unknown.pieces = {Picture(bn::epub::kSegmentNoPicture)};
  TestBlock afterText;
  afterText.kind = SegmentBlockKind::kPicture;
  afterText.pieces = {Words("Seen first: "), Picture(3, 55)};
  TestBlock paragraph = Paragraph("Among ");
  paragraph.pieces.push_back(Picture(3, 55));
  paragraph.pieces.push_back(Words(" words."));
  TestBlock styled;
  styled.kind = SegmentBlockKind::kPicture;
  styled.pieces = {InStyle(1), Picture(3, 55), Words(" and a caption.")};
  TestBlock leading;
  leading.pieces = {Picture(3, 55), Words(" before the words of a paragraph.")};
  f.Write({sized, declared, unknown, afterText, paragraph, styled, leading}, {{3, {640, 333}}});
  EXPECT_EQ(f.LinesOf(0)[0].height, 333);  // As the chapter records the file,
  EXPECT_EQ(f.LinesOf(1)[0].height, 55);   // or as the document declares it,
  EXPECT_EQ(f.LinesOf(2)[0].height, 100);  // or as the setting sets one whose size is unknown.
  EXPECT_EQ(f.rules.picturesAsked, 3);
  // Only where the picture comes before any text, and only in a block
  // that is a picture.
  EXPECT_EQ(f.LinesOf(3)[0].height, 20);
  EXPECT_EQ(f.LinesOf(4)[0].height, 20);
  EXPECT_EQ(f.rules.picturesAsked, 3);
  // A style item before it is not text.
  EXPECT_EQ(f.LinesOf(5)[0].height, 333);
  // And a picture that a paragraph begins with is an inline picture.
  EXPECT_EQ(f.LinesOf(6)[0].height, 20);
  EXPECT_EQ(f.rules.picturesAsked, 4);
}

TEST(ChapterPager, PassesAnInlinePictureToTheSetterAsOneCharacter) {
  PagerFixture f;
  TestBlock block = Paragraph("ab ");
  block.pieces.push_back(Picture(1));
  block.pieces.push_back(Words(" cd"));
  TestBlock alone;
  alone.kind = SegmentBlockKind::kPicture;
  alone.pieces = {Picture(1)};
  f.Write({block, alone});
  const Lines lines = f.LinesOf(0);
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_EQ(lines[0].begin, 0U);
  EXPECT_EQ(lines[0].end, 7U);  // Three bytes, the picture, three more.
  EXPECT_EQ(lines[0].spaces, 2);
  const std::uint32_t picture = MadeUpFace::CharacterWidth(ChapterPager::kPictureByte, 0);
  EXPECT_EQ(lines[0].width, (4U * 36U) + (2U * 18U) + picture);
  // And a block that is nothing but a picture is one character.
  const Lines one = f.LinesOf(1);
  ASSERT_EQ(one.size(), 1U);
  EXPECT_EQ(one[0].end, 1U);
  EXPECT_EQ(one[0].width, picture);
}

// A paragraph of these pieces.
TestBlock ParagraphOf(std::vector<Piece> pieces) {
  TestBlock block;
  block.pieces = std::move(pieces);
  return block;
}

TEST(ChapterPager, GivesALargeInlinePictureALineOfItsOwn) {
  PagerFixture f;
  // Picture 1 is 300 wide, more than ten times a book's text, and as high as
  // its line is; picture 7 is 10 by 10, small.
  f.Write({ParagraphOf({Words("Before the picture, "), Picture(1), Words(" and a caption after it.")}),
           ParagraphOf({Picture(1), Words(" A caption.")}), ParagraphOf({Words("Words, then"), Picture(1)}),
           ParagraphOf({Picture(1), Words("\nA caption")}), ParagraphOf({Picture(1), Picture(1)}),
           ParagraphOf({Words("word"), Picture(1), Words("word")}), ParagraphOf({Words("a "), Picture(7), Words(" b")}),
           ParagraphOf({Picture(1), Picture(7), Words(" after")})},
          {{1, {300, 200}}, {7, {10, 10}}});
  // Each line as its first and last characters, its height, and whether it
  // holds nothing but a picture.
  struct Seen {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::uint16_t height = 0;
    bool picture = false;
    bool last = false;
    bool operator==(const Seen&) const = default;
  };
  const auto seen = [&f](std::uint32_t block) {
    std::vector<Seen> lines;
    for (const ChapterLine& line : f.LinesOf(block)) {
      lines.push_back({.begin = line.begin,
                       .end = line.end,
                       .height = line.height,
                       .picture = line.Is(bn::layout::kLinePicture),
                       .last = line.Is(bn::layout::kLineLast)});
    }
    return lines;
  };
  // Between words: the line before it ends at it, without its space, and is
  // not justified, as at a line feed; and the caption begins a line.
  EXPECT_EQ(seen(0),
            (std::vector<Seen>{{0, 19, 20, false, true}, {20, 21, 200, true, true}, {22, 45, 20, false, true}}));
  // At the start of a paragraph, and at its end: no empty line before or after.
  EXPECT_EQ(seen(1), (std::vector<Seen>{{0, 1, 200, true, true}, {2, 12, 20, false, true}}));
  EXPECT_EQ(seen(2), (std::vector<Seen>{{0, 11, 20, false, true}, {11, 12, 200, true, true}}));
  // Before a line feed, which ends its line anyway, and before another such
  // picture.
  EXPECT_EQ(seen(3), (std::vector<Seen>{{0, 1, 200, true, true}, {2, 11, 20, false, true}}));
  EXPECT_EQ(seen(4), (std::vector<Seen>{{0, 1, 200, true, true}, {1, 2, 200, true, true}}));
  // Inside a word, which it ends.
  EXPECT_EQ(seen(5), (std::vector<Seen>{{0, 4, 20, false, true}, {4, 5, 200, true, true}, {5, 9, 20, false, true}}));
  // A small picture stays in a line of text, also straight after a large one.
  EXPECT_EQ(seen(6), (std::vector<Seen>{{0, 5, 20, false, true}}));
  EXPECT_EQ(seen(7), (std::vector<Seen>{{0, 1, 200, true, true}, {1, 8, 20, false, true}}));
  // Each block's lines are those that the reference works out.
  const Lines hand = LinesByHand(f.chapter, f.sizes, f.rules);
  for (std::uint32_t block = 0; block < 8; ++block) {
    Lines want;
    for (const ChapterLine& line : hand) {
      if (line.block == block) {
        want.push_back(line);
      }
    }
    const Lines got = f.LinesOf(block);
    ASSERT_EQ(got.size(), want.size()) << "block " << block;
    for (std::size_t i = 0; i < got.size(); ++i) {
      const std::string which = "block " + std::to_string(block) + ", line " + std::to_string(i);
      EXPECT_EQ(got[i].begin, want[i].begin) << which;
      EXPECT_EQ(got[i].end, want[i].end) << which;
      EXPECT_EQ(got[i].width, want[i].width) << which;
      EXPECT_EQ(got[i].height, want[i].height) << which;
      EXPECT_EQ(got[i].flags, want[i].flags) << which;
    }
  }
}

TEST(ChapterPager, KeepsALargePictureWithTheTwoLinesOfItsCaption) {
  PagerFixture f;
  // Seven words to a line, as in BlockOfLines().
  const std::string line = "abcd abcd abcd abcd abcd abcd abcd";
  f.Write({ParagraphOf({Picture(1), Words(line + " " + line)}), ParagraphOf({Words(line), Picture(1)}),
           ParagraphOf({Words(line + " " + line + " " + line), Picture(1)}),
           ParagraphOf({Words(line + " " + line + " " + line), Picture(1), Words(line + " " + line)})},
          {{1, {300, 200}}});
  EXPECT_EQ(KeptLines(f, 0), (std::vector<bool>{false, true, true}));
  EXPECT_EQ(KeptLines(f, 1), (std::vector<bool>{false, true}));
  // The picture is the last line, and the lines above it are ordinary text.
  EXPECT_EQ(KeptLines(f, 2), (std::vector<bool>{false, false, false, true}));
  EXPECT_EQ(KeptLines(f, 3), (std::vector<bool>{false, false, false, false, true, true}));
}

TEST(ChapterPager, ReusesPictureSizesForRepeatedIconsUntilItForgetsTheChapter) {
  PagerFixture f;
  TestBlock icons;
  for (int i = 0; i < 100; ++i) {
    icons.pieces.push_back(Words("x "));
    icons.pieces.push_back(Picture(i % 2 == 0 ? 0 : 1));
  }
  // Keep the picture directory well outside the file buffer holding the
  // text. Each trip to the directory also costs a reread of the text.
  Chapter chapter{icons};
  for (int i = 0; i < 12; ++i) {
    chapter.push_back(Paragraph(std::string(1000, 'a')));
  }
  f.Write(chapter, {{0, {12, 12}}, {1, {12, 12}}});
  f.storage.reads.clear();
  const Lines lines = f.LinesOf(0);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(lines.back().end, 300U);
  EXPECT_LE(f.storage.reads.size(), 5U);

  // The next chapter uses the same picture number for a different file.
  f.reader.Close();
  f.bundle.Close();
  f.file.Close();
  f.pager.Forget();
  f.Write({ParagraphOf({Picture(0)})}, {{0, {300, 200}}});
  const Lines next = f.LinesOf(0);
  ASSERT_EQ(next.size(), 1U);
  EXPECT_TRUE(next.front().Is(bn::layout::kLinePicture));
  EXPECT_EQ(next.front().height, 200);
}

TEST(ChapterPager, GivesNoMoreThanEightPicturesOfABlockLinesOfTheirOwn) {
  PagerFixture f;
  std::vector<Piece> pieces;
  for (int picture = 0; picture < 9; ++picture) {
    pieces.push_back(Words("ab "));
    pieces.push_back(Picture(1));
    pieces.push_back(Words(" "));
  }
  pieces.push_back(Words("cd"));
  f.Write({ParagraphOf(pieces)}, {{1, {300, 200}}});
  const Lines lines = f.LinesOf(0);
  const auto alone =
      std::ranges::count_if(lines, [](const ChapterLine& line) { return line.Is(bn::layout::kLinePicture); });
  EXPECT_EQ(alone, static_cast<std::ptrdiff_t>(ChapterPager::kMostLonePictures));
  // The ninth, the block's 44th character, is in the block's last line of
  // text, which follows the eighth's line.
  ASSERT_EQ(lines.size(), 17U);
  EXPECT_EQ(lines.back().begin, 40U);
  EXPECT_EQ(lines.back().end, 47U);
  EXPECT_EQ(lines.back().height, 20);
  EXPECT_FALSE(lines.back().Is(bn::layout::kLinePicture));
  // It is as wide there as the setting makes it: by the tests' rules, 300.
  EXPECT_EQ(lines.back().width, (4U * 36U) + (2U * 18U) + 300U);
}

TEST(ChapterPager, LaysOutASmallInlinePictureAsWideAsTheSettingReturnsForItsText) {
  PagerFixture f;
  // Picture 7 is 10 by 10, small; the chapter records no size for picture 2.
  // By the tests' rules, an inline picture is as wide as its file,
  // plus 10 for each step of its run's style.
  f.Write({ParagraphOf({Words("ab "), Picture(7), Words(" cd")}),
           ParagraphOf({Words("ab "), InStyle(1), Picture(7), InStyle(0), Words(" cd")}),
           ParagraphOf({Words("ab"), InStyle(3), Picture(7), Picture(7), InStyle(0), Words("cd")}),
           ParagraphOf({Words("ab "), Picture(2), Words(" cd")})},
          {{7, {10, 10}}});
  const auto only = [&f](std::uint32_t block) {
    const Lines lines = f.LinesOf(block);
    EXPECT_EQ(lines.size(), 1U) << "block " << block;
    return lines.empty() ? ChapterLine{} : lines.front();
  };
  // Two words of two letters, two spaces between them and the picture, and
  // the picture.
  constexpr std::uint32_t kWords = (4U * 36U) + (2U * 18U);
  f.rules.inlineRuns.clear();
  EXPECT_EQ(only(0).width, kWords + 10U);
  EXPECT_EQ(f.rules.inlineRuns, (std::vector<std::uint16_t>{0}));
  // In the style of the text around it.
  f.rules.inlineRuns.clear();
  EXPECT_EQ(only(1).width, kWords + 20U);
  EXPECT_EQ(f.rules.inlineRuns, (std::vector<std::uint16_t>{1}));
  // Two side by side, inside a word: one word of four letters and two
  // pictures, still each a character of the block.
  const ChapterLine inside = only(2);
  EXPECT_EQ(inside.width, (4U * 36U) + (2U * 40U));
  EXPECT_EQ(inside.end, 6U);
  EXPECT_EQ(inside.spaces, 0);
  // A picture whose size is not recorded stays a character of its text.
  EXPECT_EQ(only(3).width, kWords + MadeUpFace::CharacterWidth(ChapterPager::kPictureByte, 0));
  // As the reference works the lines out.
  const Lines hand = LinesByHand(f.chapter, f.sizes, f.rules);
  for (std::uint32_t block = 0; block < 4; ++block) {
    const ChapterLine got = only(block);
    const auto want = std::ranges::find_if(hand, [block](const ChapterLine& line) { return line.block == block; });
    ASSERT_NE(want, hand.end());
    EXPECT_EQ(got.width, want->width) << "block " << block;
    EXPECT_EQ(got.end, want->end) << "block " << block;
  }
}

TEST(ChapterPager, AsksTheSettingToMeasureEachRunOfABlock) {
  PagerFixture f;
  TestBlock block = Paragraph("aa ");
  block.pieces.push_back(InStyle(1));
  block.pieces.push_back(Words("aa "));
  block.pieces.push_back(InStyle(2));
  block.pieces.push_back(Words("aa"));
  f.Write({block, Paragraph("aa")});
  f.rules.runsAsked = 0;
  const Lines lines = f.LinesOf(0);
  ASSERT_EQ(lines.size(), 1U);
  // In the made-up face, everything is 4 wider in each style after the first.
  // So the line is wider than it would be in one style, by as much as laying
  // out the same runs by hand produces.
  const Lines want = f.ByHand();
  EXPECT_EQ(lines[0].width, want[0].width);
  EXPECT_GT(lines[0].width, (6U * 36U) + (2U * 18U));
  // Once where the block's text begins, and once for each style item.
  EXPECT_EQ(f.rules.runsAsked, 3);
  // A block begins in the default style, whatever style the last block was in.
  EXPECT_EQ(f.LinesOf(1)[0].width, 72U);
}

TEST(ChapterPager, AsksAboutABlocksRecordBeforeItsRunsAndNoOtherRecordUntilItHasLaidOutTheBlock) {
  PagerFixture f;
  f.pageHeight = 60;
  Chapter chapter;
  for (int number = 0; number < 12; ++number) {
    TestBlock block = Paragraph("aa bb cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt uu vv ww xx yy zz ");
    block.pieces.push_back(InStyle(1));
    block.pieces.push_back(Words("aa bb cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt uu vv ww xx yy zz "));
    block.pieces.push_back(InStyle(2));
    block.pieces.push_back(Words("aa bb cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt uu vv ww xx yy zz"));
    chapter.push_back(block);
  }
  f.Write(chapter);
  f.rules.runsAsked = 0;
  // Every way of reaching a page, from places in the middle of blocks, so that
  // the pager reads the block before for what it passes on, lays out blocks
  // from part of the way down, and fills a page up as well as down.
  for (std::uint32_t block = 0; block < chapter.size(); ++block) {
    for (const std::uint32_t into : {0U, 40U, 200U}) {
      const ChapterPlace place{.block = block, .into = into};
      EXPECT_EQ(f.Down(place).status, PagerStatus::kOk);
      EXPECT_EQ(f.Up(place).status, PagerStatus::kOk);
      EXPECT_EQ(f.About(place).status, PagerStatus::kOk);
    }
    f.pager.Forget();
    EXPECT_FALSE(f.LinesOf(block).empty());
  }
  EXPECT_GT(f.rules.runsAsked, 300);
  EXPECT_EQ(f.rules.runsOutOfTurn, 0);
}

TEST(ChapterPager, BreaksAWordWithTheHyphenatorTheSettingChoosesForItsRun) {
  bn::layout::Hyphenator hyphenator;
  ASSERT_EQ(hyphenator.Open(bn::hyphenation::BuiltIn().front().table), bn::layout::HyphenStatus::kOk);
  // Lines that hold one long word and part of the next, in a block whose second
  // half is in one of the chapter's languages. Only that half's words go to the
  // hyphenator that the setting assigns to it.
  const std::string words = "immeasurably considerable representation ";
  TestBlock block = Paragraph(words + words);
  block.pieces.push_back(InStyle(0, 1));
  block.pieces.push_back(Words(words + words));
  PagerFixture f;
  f.rules.width = 640;
  f.rules.hyphenator = &hyphenator;
  f.Write({block});
  const Lines lines = f.LinesOf(0);
  EXPECT_EQ(f.setter.WordsAsked(), 6U);
  const std::size_t half = 2 * words.size();
  int hyphensBefore = 0;
  int hyphensAfter = 0;
  for (const ChapterLine& line : lines) {
    if (line.Is(bn::layout::kLineHyphen)) {
      ++(line.end <= half ? hyphensBefore : hyphensAfter);
    }
  }
  EXPECT_EQ(hyphensBefore, 0);
  EXPECT_GT(hyphensAfter, 0);
  // At the penalty that the setting puts on a hyphen, which here is more than
  // any gap costs, the setter breaks no word, though it queries the hyphenator.
  f.rules.hyphenPenalty = 90'000'000;
  const Lines dear = f.LinesOf(0);
  EXPECT_EQ(f.setter.WordsAsked(), 6U);
  EXPECT_TRUE(std::ranges::none_of(dear, [](const ChapterLine& line) { return line.Is(bn::layout::kLineHyphen); }));
  f.rules.hyphenPenalty = 0;
  // And with no hyphenator for the run, the setter breaks no word.
  f.rules.hyphenator = nullptr;
  const Lines plain = f.LinesOf(0);
  EXPECT_EQ(f.setter.WordsAsked(), 0U);
  EXPECT_TRUE(std::ranges::none_of(plain, [](const ChapterLine& line) { return line.Is(bn::layout::kLineHyphen); }));
}

TEST(ChapterPager, MarksALineThatIsWiderThanItsBlocksLinesMayBe) {
  PagerFixture f;
  f.rules.width = 160;  // Lines of 40 at the narrowest: a capital M is 54.
  f.Write({Paragraph("i M i", StyleThat({.left = 100, .right = 100})), Paragraph("i l i")});
  const Lines wide = f.LinesOf(0);
  ASSERT_EQ(wide.size(), 3U);
  EXPECT_FALSE(wide[0].Is(bn::layout::kLineOverfull));
  EXPECT_TRUE(wide[1].Is(bn::layout::kLineOverfull));
  EXPECT_EQ(wide[1].width, 54U);
  EXPECT_FALSE(wide[2].Is(bn::layout::kLineOverfull));
  for (const ChapterLine& line : f.LinesOf(1)) {
    EXPECT_FALSE(line.Is(bn::layout::kLineOverfull));
  }
}

// ---- Pages ----

struct PagesCase {
  std::uint32_t seed;
  std::size_t blocks;
  std::uint16_t pageHeight;
  int width;
  // Some of its paragraphs cut into blocks that continue them.
  bool carried = false;
  // Half of its blocks keep their white space as written, and have lines that
  // begin with spaces.
  bool listings = false;
  // In a chapter with tables, the least number of rows laid out in order for
  // a picture wider than its cell, and only because a cell cuts a word.
  std::size_t wideRows = 0;
  std::size_t cutRows = 0;
};

class ChapterPagerPages : public testing::TestWithParam<PagesCase> {};

TEST_P(ChapterPagerPages, MatchThePagesChosenByAddingUpTheLinesHeights) {
  const PagesCase& given = GetParam();
  PagerFixture f;
  f.rules.width = given.width;
  f.pageHeight = given.pageHeight;
  Chapter made = MadeUpChapter(given.seed, given.blocks);
  if (given.listings) {
    made = WithListings(std::move(made), given.seed);
  }
  f.Write(given.carried ? WithParagraphsCarriedOn(made, given.seed) : made,
          {{1, {300, 200}}, {4, {800, 2000}}, {7, {10, 10}}});
  const Lines all = f.ByHand();
  const std::uint32_t blocks = f.Blocks();
  Dice dice(given.seed * 7);
  const auto indented = std::ranges::count_if(all, [](const ChapterLine& line) { return line.indent != 0; });
  EXPECT_EQ(indented > 20, given.listings) << indented;

  // Down from the chapter's first line, one page after another: every line is
  // on one page.
  std::vector<std::size_t> firsts;
  for (std::size_t first = 0; first < all.size();) {
    const std::size_t end = DownByHand(all, first, given.pageHeight);
    const ChapterPlace place = all[first].Place();
    ExpectPage(f.Down(place), all, first, end, true, blocks, Named("the page from", place));
    if (testing::Test::HasFailure()) {
      return;
    }
    firsts.push_back(first);
    first = end;
  }
  ASSERT_GT(firsts.size(), 4U);
  // And no page begins at the chapter's end.
  const PagerFixture::Got atEnd = f.Down(f.pager.End());
  EXPECT_EQ(atEnd.status, PagerStatus::kOk);
  EXPECT_FALSE(atEnd.page.found);
  EXPECT_EQ(atEnd.page.next, f.pager.End());

  // The page above each of those, above the chapter's end, and above
  // lines that begin no page.
  for (std::size_t i = 0; i <= firsts.size(); ++i) {
    const ChapterPlace before = PlaceOf(all, i < firsts.size() ? firsts[i] : all.size(), blocks);
    ExpectPageAbove(f.Up(before), all, before, given.pageHeight, blocks);
    if (testing::Test::HasFailure()) {
      return;
    }
  }
  for (int i = 0; i < 60; ++i) {
    // Where a line begins, inside one, and past its block's end.
    const ChapterLine& line = all[dice.Below(static_cast<std::uint32_t>(all.size()))];
    const std::uint32_t further = dice.Below(3) != 0 ? 0 : dice.Below(line.end - line.begin + 2);
    const std::uint32_t past = dice.OneIn(10) ? 100000 : 0;
    const ChapterPlace before{.block = line.block, .into = line.begin + further + past};
    ExpectPageAbove(f.Up(before), all, before, given.pageHeight, blocks);
    if (testing::Test::HasFailure()) {
      return;
    }
  }

  // The page that the chapter opens at for a place: a line's first character, a
  // character in the middle of the line, and a place past its block's end.
  for (int i = 0; i < 120; ++i) {
    const ChapterLine& line = all[dice.Below(static_cast<std::uint32_t>(all.size()))];
    const std::uint32_t further = dice.Below(3) == 0 ? 0 : dice.Below(line.end - line.begin + 1);
    const std::uint32_t past = dice.OneIn(15) ? 100000 : 0;
    const ChapterPlace place{.block = line.block, .into = line.begin + further + past};
    const std::size_t asked = LineHolding(all, place);
    const std::size_t first = HoldingByHand(all, asked, given.pageHeight);
    const std::size_t end = DownByHand(all, first, given.pageHeight);
    const PagerFixture::Got got = f.About(place);
    ExpectPage(got, all, first, end, true, blocks, Named("the page about", place));
    if (testing::Test::HasFailure()) {
      return;
    }
    // And the page down from the same place begins with its line.
    ExpectPage(f.Down(place), all, asked, DownByHand(all, asked, given.pageHeight), true, blocks,
               Named("the page from the line holding", place));
    if (testing::Test::HasFailure()) {
      return;
    }
  }
}

INSTANTIATE_TEST_SUITE_P(MadeUp, ChapterPagerPages,
                         testing::Values(PagesCase{.seed = 1, .blocks = 60, .pageHeight = 400, .width = 1200},
                                         PagesCase{.seed = 2, .blocks = 90, .pageHeight = 760, .width = 1760},
                                         PagesCase{.seed = 3, .blocks = 30, .pageHeight = 130, .width = 700},
                                         PagesCase{.seed = 4, .blocks = 14, .pageHeight = 33, .width = 1000}));
INSTANTIATE_TEST_SUITE_P(
    CarriedOn, ChapterPagerPages,
    testing::Values(PagesCase{.seed = 5, .blocks = 60, .pageHeight = 400, .width = 1200, .carried = true},
                    PagesCase{.seed = 6, .blocks = 40, .pageHeight = 130, .width = 700, .carried = true}));
INSTANTIATE_TEST_SUITE_P(
    Listings, ChapterPagerPages,
    testing::Values(PagesCase{.seed = 7, .blocks = 60, .pageHeight = 400, .width = 1200, .listings = true},
                    PagesCase{
                        .seed = 8, .blocks = 40, .pageHeight = 130, .width = 700, .carried = true, .listings = true}));

// ---- Rows of tables ----

// Puts a block in a cell: of a table, with its row and column, how many columns
// it spans, and how deeply it is nested in tables.
void InCell(TestBlock& block, std::uint16_t table, std::uint16_t row, std::uint16_t column, std::uint8_t columnSpan = 1,
            std::uint8_t depth = 1) {
  block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockTable);
  block.style.table = table;
  block.style.row = row;
  block.style.column = column;
  block.style.rowSpan = 1;
  block.style.columnSpan = columnSpan;
  block.style.tableDepth = depth;
}

TestBlock Cell(std::string text, std::uint16_t row, std::uint16_t column, std::uint8_t columnSpan = 1,
               const BlockStyle& style = {}) {
  TestBlock block = Paragraph(std::move(text), style);
  InCell(block, 0, row, column, columnSpan);
  return block;
}

// A chapter made up as MadeUpChapter() makes one, with some runs of its blocks
// turned into the cells of tables: rows of up to four columns, with sometimes a
// cell that spans two columns, a cell of two blocks, or a block in a table
// inside a cell. Each number is drawn in a statement of its own.
Chapter WithTables(Chapter chapter, std::uint32_t seed) {
  Dice dice((seed * 13U) + 5U);
  std::uint16_t table = 0;
  for (std::size_t i = 0; i < chapter.size();) {
    if (!dice.OneIn(3)) {
      ++i;
      continue;
    }
    const std::uint32_t rows = 1 + dice.Below(4);
    const std::uint32_t columns = 1 + dice.Below(4);
    for (std::uint32_t row = 0; row < rows && i < chapter.size(); ++row) {
      for (std::uint32_t column = 0; column < columns && i < chapter.size();) {
        const std::uint32_t span = dice.OneIn(5) ? 2 : 1;
        const std::uint32_t blocks = dice.OneIn(4) ? 2 : 1;
        for (std::uint32_t b = 0; b < blocks && i < chapter.size(); ++b, ++i) {
          const std::uint8_t depth = dice.OneIn(15) ? 2 : 1;
          InCell(chapter[i], table, static_cast<std::uint16_t>(row), static_cast<std::uint16_t>(column),
                 static_cast<std::uint8_t>(span), depth);
        }
        column += span;
      }
    }
    ++table;
  }
  return chapter;
}

class ChapterPagerTables : public testing::TestWithParam<PagesCase> {};

TEST_P(ChapterPagerTables, MatchThePagesChosenByAddingUpTheLinesAndRowsHeights) {
  const PagesCase& given = GetParam();
  // Enough records that no page is cut short for lack of them: a page of rows
  // has a record for every line of every cell.
  PagerFixture f(512);
  f.rules.width = given.width;
  f.pageHeight = given.pageHeight;
  // Pictures 1 and 4 are wider than ten times a book's text, so they stand on
  // lines of their own, and low enough that the rows that hold them fit a
  // page; picture 7 stays in a line of text. Picture 4 is wider than most
  // cells, and picture 1 than the narrowest, so a row that holds either in
  // such a cell is laid out in order.
  Chapter made = MadeUpChapter(given.seed, given.blocks);
  if (given.listings) {
    made = WithListings(std::move(made), given.seed);
  }
  f.Write(WithTables(std::move(made), given.seed), {{1, {300, 60}}, {4, {800, 80}}, {7, {10, 10}}});
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, given.pageHeight, f.records.size());
  const Lines& units = hand.units;
  const std::uint32_t blocks = f.Blocks();
  Dice dice(given.seed * 7);
  // Some rows of each kind, or the chapter does not test what it is for.
  std::size_t sideBySide = 0;
  for (const Lines& records : hand.records) {
    sideBySide += records.size() > 1 || records.front().room != 0 ? 1 : 0;
  }
  ASSERT_GT(sideBySide, 3U);
  ASSERT_GE(hand.wideRows, given.wideRows);
  ASSERT_GE(hand.cutRows, given.cutRows);

  // Every block's lines, as the pager passes them a block at a time.
  for (std::uint32_t block = 0; block < blocks; ++block) {
    const Lines got = f.LinesOf(block);
    std::vector<ChapterLine> want;
    for (const ChapterLine& line : hand.all) {
      if (line.block == block) {
        want.push_back(line);
      }
    }
    ASSERT_EQ(got.size(), want.size()) << "block " << block;
    for (std::size_t i = 0; i < got.size(); ++i) {
      const std::string which = "block " + std::to_string(block) + ", line " + std::to_string(i);
      EXPECT_EQ(got[i].begin, want[i].begin) << which;
      EXPECT_EQ(got[i].end, want[i].end) << which;
      EXPECT_EQ(got[i].width, want[i].width) << which;
      EXPECT_EQ(got[i].left, want[i].left) << which;
      EXPECT_EQ(got[i].room, want[i].room) << which;
    }
    if (testing::Test::HasFailure()) {
      return;
    }
  }

  // Down from the chapter's first line, a page after another.
  std::vector<std::size_t> firsts;
  for (std::size_t first = 0; first < units.size();) {
    const std::size_t end = DownByHand(units, first, given.pageHeight);
    const ChapterPlace place = units[first].Place();
    ExpectRowPage(f.Down(place), hand, first, end, true, blocks, Named("the page from", place));
    if (testing::Test::HasFailure()) {
      return;
    }
    firsts.push_back(first);
    first = end;
  }
  ASSERT_GT(firsts.size(), 4U);

  // The page above a place: where each of those begins, the chapter's end,
  // and where a line begins or is part of the way through, in a row or not.
  const auto above = [&](ChapterPlace before) {
    const std::string what = Named("the page above", before);
    const PagerFixture::Got got = f.Up(before);
    const std::size_t end = LinesAbove(units, before);
    if (end == 0) {
      EXPECT_EQ(got.status, PagerStatus::kOk) << what;
      EXPECT_FALSE(got.page.found) << what;
      return;
    }
    const std::size_t first = UpByHand(units, end, given.pageHeight);
    if (Starts(units[first])) {
      ExpectRowPage(got, hand, first, DownByHand(units, first, given.pageHeight), true, blocks, what);
      return;
    }
    // A row that holds the place is whole on the page, and the page ends after
    // it.
    const bool row = hand.records[end - 1].front().room != 0;
    const bool inRow = row && before.block <= hand.lastBlocks[end - 1] && before != units[end - 1].Place();
    const ChapterPlace after = PlaceOf(units, end, blocks);
    ExpectRowPage(got, hand, first, end, false, blocks, what, inRow ? &after : &before);
  };
  for (std::size_t i = 0; i <= firsts.size(); ++i) {
    above(PlaceOf(units, i < firsts.size() ? firsts[i] : units.size(), blocks));
    if (testing::Test::HasFailure()) {
      return;
    }
  }
  for (int i = 0; i < 80; ++i) {
    const ChapterLine& line = hand.all[dice.Below(static_cast<std::uint32_t>(hand.all.size()))];
    const std::uint32_t further = dice.Below(3) != 0 ? 0 : dice.Below(line.end - line.begin + 2);
    above({.block = line.block, .into = line.begin + further});
    if (testing::Test::HasFailure()) {
      return;
    }
  }

  // The page that the chapter opens at for a place, and the page down from it.
  for (int i = 0; i < 120; ++i) {
    const ChapterLine& line = hand.all[dice.Below(static_cast<std::uint32_t>(hand.all.size()))];
    const std::uint32_t further = dice.Below(3) == 0 ? 0 : dice.Below(line.end - line.begin + 1);
    const ChapterPlace place{.block = line.block, .into = line.begin + further};
    const std::size_t asked = hand.Holding(place);
    const std::size_t first = HoldingByHand(units, asked, given.pageHeight);
    ExpectRowPage(f.About(place), hand, first, DownByHand(units, first, given.pageHeight), true, blocks,
                  Named("the page about", place));
    if (testing::Test::HasFailure()) {
      return;
    }
    ExpectRowPage(f.Down(place), hand, asked, DownByHand(units, asked, given.pageHeight), true, blocks,
                  Named("the page from the line holding", place));
    if (testing::Test::HasFailure()) {
      return;
    }
  }
}

INSTANTIATE_TEST_SUITE_P(
    MadeUp, ChapterPagerTables,
    testing::Values(PagesCase{.seed = 21, .blocks = 80, .pageHeight = 400, .width = 1200},
                    PagesCase{.seed = 22, .blocks = 120, .pageHeight = 760, .width = 1760, .wideRows = 1, .cutRows = 1},
                    PagesCase{.seed = 23, .blocks = 60, .pageHeight = 300, .width = 900, .wideRows = 2}));
INSTANTIATE_TEST_SUITE_P(Listings, ChapterPagerTables,
                         testing::Values(PagesCase{
                             .seed = 25, .blocks = 120, .pageHeight = 400, .width = 1200, .listings = true}));

TEST(ChapterPager, LaysOutTheCellsOfARowSideBySide) {
  PagerFixture f;
  f.rules.width = 1220;  // Three columns of 400 and two gaps of 10.
  f.rules.columnGap = 10;
  // A heading, a row of three cells, the second of two blocks, and a row
  // whose first cell spans two columns.
  f.Write({Paragraph("Above."), Cell("one", 0, 0), Cell("two", 0, 1), Cell("three", 0, 1, 1, StyleThat({.before = 6})),
           Cell("four", 0, 2), Cell("wide", 1, 0, 2), Cell("narrow", 1, 2), Paragraph("Below.")});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_EQ(got.lines.size(), 8U);
  // Block, left, room, top, and whether it is one line with the one before.
  struct Want {
    std::uint32_t block;
    std::uint16_t left;
    std::uint16_t room;
    std::uint32_t top;
    bool sameRow;
  };
  const std::array<Want, 8> want = {{{0, 0, 0, 0, false},
                                     {1, 0, 400, 20, false},
                                     {2, 410, 400, 20, true},
                                     {3, 410, 400, 46, true},  // Below "two", with its space before it.
                                     {4, 820, 400, 20, true},
                                     {5, 0, 810, 66, false},  // Below the highest cell of the row above.
                                     {6, 820, 400, 66, true},
                                     {7, 0, 0, 86, false}}};
  for (std::size_t i = 0; i < want.size(); ++i) {
    EXPECT_EQ(got.lines[i].block, want[i].block) << i;
    EXPECT_EQ(got.lines[i].left, want[i].left) << i;
    EXPECT_EQ(got.lines[i].room, want[i].room) << i;
    EXPECT_EQ(got.lines[i].top, want[i].top) << i;
    EXPECT_EQ(got.lines[i].Is(bn::layout::kLineSameRow), want[i].sameRow) << i;
  }
  EXPECT_EQ(got.page.lines, 8U);
  EXPECT_EQ(got.page.height, 106U);
  EXPECT_EQ(f.pager.RowsSideBySide(), 2U);
  EXPECT_EQ(f.pager.RowsInOrder(), 0U);
}

TEST(ChapterPager, IndentsTheLinesOfABlockThatKeepsItsSpacesAsWritten) {
  PagerFixture f;
  const std::string text = "  a\n    bb cc\n    \n\tdd";
  f.Write({Paragraph(text, StyleThat({.breaking = bn::epub::kBreakSpaceAsWritten})), Paragraph(text)});
  const Lines kept = f.LinesOf(0);
  const Lines plain = f.LinesOf(1);
  const std::array<std::uint16_t, 4> want = {2 * 18, 4 * 18, 0, 8 * 18};
  ASSERT_EQ(kept.size(), want.size());
  ASSERT_EQ(plain.size(), want.size());
  for (std::size_t i = 0; i < want.size(); ++i) {
    EXPECT_EQ(kept[i].indent, want[i]) << i;
    EXPECT_EQ(plain[i].indent, 0U) << i;
    // The indentation changes none of these, so a place in the text is on the
    // same line in both blocks.
    EXPECT_EQ(kept[i].begin, plain[i].begin) << i;
    EXPECT_EQ(kept[i].end, plain[i].end) << i;
    EXPECT_EQ(kept[i].width, plain[i].width) << i;
    EXPECT_EQ(kept[i].spaces, plain[i].spaces) << i;
  }
}

TEST(ChapterPager, IndentsALineInACellFromWhereTheCellBegins) {
  PagerFixture f;
  f.rules.width = 1220;  // Three columns of 400 and two gaps of 10.
  f.rules.columnGap = 10;
  const BlockStyle listing = StyleThat({.breaking = bn::epub::kBreakSpaceAsWritten});
  f.Write({Cell("one", 0, 0), Cell("a\n  b\n" + std::string(40, ' ') + "c", 0, 1, 1, listing), Cell("two", 0, 2)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 5U);
  // The third line's 40 spaces are 720 wide, but an indentation is at most half
  // of the cell's 400.
  const std::array<std::uint16_t, 3> want = {0, 36, 200};
  for (std::size_t i = 0; i < want.size(); ++i) {
    EXPECT_EQ(got.lines[1 + i].left, 410U) << i;
    EXPECT_EQ(got.lines[1 + i].room, 400U) << i;
    EXPECT_EQ(got.lines[1 + i].indent, want[i]) << i;
  }
  EXPECT_EQ(f.pager.RowsSideBySide(), 1U);
}

TEST(ChapterPager, IndentsAPictureThatStandsOnALineOfItsOwn) {
  PagerFixture f;
  TestBlock block = Paragraph("a\n    ", StyleThat({.breaking = bn::epub::kBreakSpaceAsWritten}));
  block.pieces.push_back(Picture(1));
  // The spaces after the picture do not indent the next line, because no line
  // end comes before them in the text. `block` has them in the same item as the
  // next word, and `apart` has them in a separate item.
  TestBlock apart = block;
  block.pieces.push_back(Words("  b\n  c"));
  apart.pieces.push_back(Words("  "));
  apart.pieces.push_back(InStyle(1));
  apart.pieces.push_back(Words("b\n"));
  apart.pieces.push_back(InStyle(0));
  apart.pieces.push_back(Words("  c"));
  f.Write({block, apart}, {{1, {300, 200}}});
  for (const std::uint32_t which : {0U, 1U}) {
    const Lines lines = f.LinesOf(which);
    ASSERT_EQ(lines.size(), 4U) << which;
    EXPECT_TRUE(lines[1].Is(bn::layout::kLinePicture)) << which;
    EXPECT_EQ(lines[1].indent, 72U) << which;
    EXPECT_EQ(lines[2].indent, 0U) << which;
    EXPECT_EQ(lines[3].indent, 36U) << which;
  }
}

TEST(ChapterPager, OffersTheCellsOfARowOnlyWhereItLaysThemOutInOrder) {
  class Offers final : public bn::layout::ParagraphSource {
   public:
    bn::layout::TextMeasure* Prepare(std::string_view text, std::uint16_t /*style*/) noexcept override {
      texts.emplace_back(text);
      return nullptr;
    }
    std::vector<std::string> texts;
  };
  Offers offers;
  PagerFixture f;
  f.rules.width = 1220;
  f.rules.columnGap = 10;
  f.pager.UseParagraphSource(&offers);
  f.Write({Paragraph("Above."), Cell("one", 0, 0), Cell("two", 0, 1), Paragraph("Below.")});
  ASSERT_EQ(f.Down({}).status, PagerStatus::kOk);
  EXPECT_EQ(f.pager.RowsSideBySide(), 1U);
  EXPECT_EQ(offers.texts, (std::vector<std::string>{"Above.", "Below."}));
  offers.texts.clear();
  f.rules.narrowestColumn = 1000;
  ASSERT_EQ(f.Down({}).status, PagerStatus::kOk);
  EXPECT_EQ(offers.texts, (std::vector<std::string>{"Above.", "one", "two", "Below."}));
}

TEST(ChapterPager, SharesATablesColumnsByWhatTheirCellsNeed) {
  PagerFixture f;
  f.rules.width = 3904;  // 3872 for the columns, and a gap of 32.
  f.rules.columnGap = 32;
  f.rules.narrowestColumn = 320;
  f.rules.characterWidth = 32;
  // Three tables of two columns, where the pager counts a word as one and a
  // half times as wide as its characters. In the first, the second column's
  // longest block is far wider than there is room for. Each column receives its
  // least width, its longest word (12 characters, 576) or the narrowest a
  // column may be (320), and the second column receives the rest, 2976 more. In
  // the second table, both columns fit at their widest: the first at 320 (its
  // longest block, of 2 characters, is narrower than the narrowest column) and
  // the second at 672. The 2880 left over goes in proportion to those, giving
  // 929 and 1950. In the third, a word of 90 characters would need more than
  // the page. The columns have what 9 characters and 5 need, 324 and 180. Their
  // least widths are 3996 and 140 more than that, and the 3368 left over goes in
  // proportion to those, 3253 and 114. The word needs 3240, and has 3577.
  std::string speech;
  for (int i = 0; i < 40; ++i) {
    speech += "words ";
  }
  f.Write({Cell("GUILDENSTERN", 0, 0), Cell(speech, 0, 1), Paragraph("Between."), Cell("ab", 0, 0),
           Cell("abcdefghij klmnopqrst", 0, 1), Paragraph("Between."), Cell(std::string(90, 'a'), 0, 0),
           Cell("short", 0, 1)});
  struct Want {
    std::uint32_t block;
    std::uint16_t left;
    std::uint16_t room;
  };
  const std::array<Want, 6> want = {
      {{0, 0, 576}, {1, 608, 3296}, {3, 0, 1249}, {4, 1281, 2622}, {6, 0, 3577}, {7, 3609, 294}}};
  for (const Want& cell : want) {
    PagerFixture::Got got = f.Down({.block = cell.block, .into = 0});
    ASSERT_EQ(got.status, PagerStatus::kOk) << cell.block;
    const auto line =
        std::ranges::find_if(got.lines, [&cell](const ChapterLine& one) { return one.block == cell.block; });
    ASSERT_NE(line, got.lines.end()) << cell.block;
    EXPECT_EQ(line->left, cell.left) << cell.block;
    EXPECT_EQ(line->room, cell.room) << cell.block;
  }
  EXPECT_EQ(f.pager.RowsInOrder(), 0U);
}

TEST(ChapterPager, KeepsANumberOnOneLineInATableInsideAQuotation) {
  PagerFixture f;
  f.rules.width = 1220;
  f.rules.columnGap = 10;
  f.rules.characterWidth = 32;
  // Every cell has the margins of the quotation around the table, 150 on each
  // side. The number needs 234 in the made-up face, and its column has 336: one
  // and a half times 7 characters of 32.
  const BlockStyle quoted = StyleThat({.left = 150, .right = 150});
  std::string goods;
  for (int i = 0; i < 8; ++i) {
    goods += "pounds of beef ";
  }
  f.Write({Cell("400,000", 0, 0, 1, quoted), Cell(goods, 0, 1, 1, quoted), Cell("60,000", 1, 0, 1, quoted),
           Cell(goods, 1, 1, 1, quoted)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(f.pager.RowsSideBySide(), 2U);
  for (const std::uint32_t number : {0U, 2U}) {
    EXPECT_EQ(std::count_if(got.lines.begin(), got.lines.end(),
                            [number](const ChapterLine& line) { return line.block == number; }),
              1)
        << number;
  }
  // The row ends where the quotation does.
  const auto beside = std::ranges::find_if(got.lines, [](const ChapterLine& line) { return line.block == 1; });
  ASSERT_NE(beside, got.lines.end());
  EXPECT_EQ(beside->left, 336 + 10 + 20);
  EXPECT_EQ(beside->left + beside->room, 1220 - 150);
}

TEST(ChapterPager, SharesATablesColumnsEvenlyWithNoCharacterWidthFromTheSetting) {
  PagerFixture f;
  f.rules.width = 1220;
  f.rules.columnGap = 10;
  f.Write({Cell("GUILDENSTERN", 0, 0), Cell("a speech of words and then of more words", 0, 1)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_GE(got.lines.size(), 2U);
  EXPECT_EQ(got.lines[0].room, 605U);
  EXPECT_EQ(got.lines[1].left, 615U);
  EXPECT_EQ(got.lines[1].room, 605U);
}

TEST(ChapterPager, PlacesTheColumnsOfARightToLeftRowFromTheRight) {
  PagerFixture f;
  f.rules.width = 1220;
  f.rules.columnGap = 10;
  BlockStyle fromRight;
  fromRight.has = bn::epub::kBlockDirection;
  fromRight.direction = 1;
  f.Write({Cell("one", 0, 0, 1, fromRight), Cell("two", 0, 1, 1, fromRight), Cell("three", 0, 2, 1, fromRight)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 3U);
  EXPECT_EQ(got.lines[0].left, 820);
  EXPECT_EQ(got.lines[1].left, 410);
  EXPECT_EQ(got.lines[2].left, 0);
}

TEST(ChapterPager, BreaksAPageBetweenRowsAndNeverInsideOne) {
  PagerFixture f;
  f.pageHeight = 100;
  const std::string text = WordsFrom(3, 50);
  // Rows whose cells have one line or several.
  Chapter chapter;
  for (std::uint16_t row = 0; row < 6; ++row) {
    chapter.push_back(Cell("short", row, 0));
    chapter.push_back(Cell(text, row, 1));
  }
  f.Write(chapter);
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
  ChapterPlace first{};
  for (int pages = 0; first.block < f.Blocks(); ++pages) {
    const PagerFixture::Got got = f.Down(first);
    ASSERT_EQ(got.status, PagerStatus::kOk);
    ASSERT_FALSE(got.lines.empty());
    // A page begins with a row's first cell, and holds every line of each
    // row on it.
    EXPECT_EQ(got.page.first.into, 0U);
    EXPECT_EQ(got.page.first.block % 2, 0U);
    EXPECT_EQ(got.page.next.block % 2, 0U);
    EXPECT_FALSE(got.lines.front().Is(bn::layout::kLineSameRow));
    EXPECT_LE(got.page.height, f.pageHeight);
    first = got.page.next;
    ASSERT_LT(pages, 12);
  }
  EXPECT_EQ(hand.units.size(), 6U);
}

TEST(ChapterPager, LaysOutARowInOrderWhereATableIsInsideACell) {
  PagerFixture f;
  TestBlock inner = Paragraph("inner");
  InCell(inner, 1, 0, 0, 1, 2);
  f.Write({Cell("one", 0, 0), inner, Cell("two", 0, 1), Cell("three", 1, 0), Cell("four", 1, 1)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 5U);
  // The first row has one block below another, each as wide as any block; the
  // second row is side by side.
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(got.lines[i].room, 0) << i;
    EXPECT_EQ(got.lines[i].top, 20U * i) << i;
  }
  EXPECT_NE(got.lines[3].room, 0);
  EXPECT_EQ(got.lines[4].top, got.lines[3].top);
  EXPECT_EQ(f.pager.RowsInOrder(), 1U);
}

TEST(ChapterPager, LaysOutARowInOrderWhereATableInsideACellComesBeforeTheRowsFirstCell) {
  PagerFixture f;
  TestBlock inner = Paragraph("inner");
  InCell(inner, 1, 0, 0, 1, 2);
  f.Write({Paragraph("Above."), inner, Cell("one", 0, 0), Cell("two", 0, 1)});
  // Reached first through its second cell: the row begins at the block inside
  // the inner table, and the pager lays it out in order.
  const PagerFixture::Got got = f.Down({.block = 3, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 3, .into = 0}));
  ASSERT_FALSE(got.lines.empty());
  EXPECT_EQ(got.lines.front().room, 0);
  EXPECT_EQ(f.pager.RowsInOrder(), 1U);
  EXPECT_EQ(f.LinesOf(2).front().room, 0);
}

TEST(ChapterPager, FillsAPageUpWithOnlyTheWholeRowsThatTheRecordsHold) {
  // Eight records, and ten rows of two cells each, of which a page holds eight.
  // The page above the chapter's end holds the last four rows whole, leaves out
  // the rows above them, and ends at the chapter's end.
  PagerFixture f(8);
  f.pageHeight = 160;
  Chapter chapter;
  for (std::uint16_t row = 0; row < 10; ++row) {
    chapter.push_back(Cell("a", row, 0));
    chapter.push_back(Cell("b", row, 1));
  }
  f.Write(chapter);
  const PagerFixture::Got got = f.Up(f.pager.End());
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_TRUE(got.page.found);
  EXPECT_FALSE(got.page.filledDown);
  EXPECT_TRUE(got.page.cutShort);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 12, .into = 0}));
  EXPECT_EQ(got.page.next, f.pager.End());
  ASSERT_EQ(got.lines.size(), 8U);
  for (std::size_t i = 0; i < got.lines.size(); ++i) {
    EXPECT_EQ(got.lines[i].block, 12 + i) << i;
    EXPECT_EQ(got.lines[i].top, 20 * (i / 2)) << i;
  }
  EXPECT_EQ(got.page.height, 80U);
}

TEST(ChapterPager, FillsAPageUpWithTheLinesBelowRowsAndOnlyTheRowsThatTheRecordsStillHold) {
  // A paragraph, six rows of two cells, and two paragraphs, of which a page
  // holds eight, and eight records. The page above the chapter's end is the
  // last three rows and the two paragraphs.
  PagerFixture f(8);
  f.pageHeight = 160;
  Chapter chapter = {Paragraph("Above.")};
  for (std::uint16_t row = 0; row < 6; ++row) {
    chapter.push_back(Cell("a", row, 0));
    chapter.push_back(Cell("b", row, 1));
  }
  chapter.push_back(Paragraph("One."));
  chapter.push_back(Paragraph("Two."));
  f.Write(chapter);
  const PagerFixture::Got got = f.Up(f.pager.End());
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_TRUE(got.page.found);
  EXPECT_TRUE(got.page.cutShort);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 7, .into = 0}));
  EXPECT_EQ(got.page.next, f.pager.End());
  ASSERT_EQ(got.lines.size(), 8U);
  EXPECT_EQ(got.lines[6].block, 13U);
  EXPECT_EQ(got.lines[7].block, 14U);
  EXPECT_EQ(got.lines[7].top, 80U);
}

// Damages the index of the chapter that `f` wrote: copies `other`'s offset
// into `block`'s entry, recomputes the checksums of the index page and of
// the directory, and reopens the chapter. The chapter must have one index
// page. The numbers come from the segment's format (docs/segment.md). A
// directory begins with a 24-byte head, whose first two bytes hold the
// number of index pages. Each page has a 12-byte entry after the head: the
// page's offset, its length and its checksum. An index page holds 16 bytes
// for each block, and the first four are the block's offset.
void PointBlockAt(PagerFixture& f, std::uint32_t block, std::uint32_t other) {
  std::expected<BundleChapter, BundleStatus> record = f.bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  f.file.Close();
  std::vector<std::uint8_t>& bytes = f.storage.entries.at(kPath).data;
  const std::span<std::uint8_t> segment = std::span<std::uint8_t>(bytes).subspan(record->segmentOffset);
  const std::span<std::uint8_t> directory = segment.subspan(record->directoryOffset, record->directoryBytes);
  ASSERT_EQ(bn::core::LoadLe16(directory.subspan<0, 2>()), 1);
  const std::span<std::uint8_t> entry = directory.subspan(24, 12);
  const std::span<std::uint8_t> index =
      segment.subspan(bn::core::LoadLe32(entry.subspan<0, 4>()), std::size_t{16} * record->blocks);
  std::copy_n(index.subspan(std::size_t{16} * other).begin(), 4, index.subspan(std::size_t{16} * block).begin());
  bn::core::StoreLe32(entry.subspan<8, 4>(), bn::core::Crc32(index));
  record->directoryChecksum = bn::core::Crc32(directory);
  ASSERT_EQ(f.file.Open(f.storage, kPath, OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(f.reader.Open(f.file, *record), SegmentStatus::kOk);
}

TEST(ChapterPager, FillsAPageUpNoHigherThanThePageWhereTheIndexAndTheBlocksDisagree) {
  // The index records for the long third block the offset of the one-line first
  // block. The pass that finds where the page begins seeks the third block
  // through the index, and counts one line for it. The pass that fills the
  // page reads the third block in sequence after the second, and gets more
  // lines than a page holds. The pager drops lines from the top of the page.
  PagerFixture f;
  f.pageHeight = 100;
  f.Write({Paragraph("Short."), Paragraph(WordsFrom(1, 300)), Paragraph(WordsFrom(2, 900)), Paragraph("Below.")});
  const Lines hand = f.ByHand();
  const ChapterPlace below{.block = 3, .into = 0};
  const std::size_t end = LinesAbove(hand, below);
  ASSERT_GT(end - LinesAbove(hand, {.block = 2, .into = 0}), 5U) << "the third block fits on a page";
  PointBlockAt(f, 2, 0);
  const PagerFixture::Got got = f.Up(below);
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_TRUE(got.page.found);
  EXPECT_FALSE(got.page.filledDown);
  EXPECT_TRUE(got.page.cutShort);
  EXPECT_EQ(got.page.next, below);
  // The page holds the five lines above the requested position.
  ASSERT_EQ(got.lines.size(), 5U);
  std::uint32_t top = 0;
  for (std::size_t i = 0; i < got.lines.size(); ++i) {
    ExpectSameLine(got.lines[i], hand[end - got.lines.size() + i], "line " + std::to_string(i));
    EXPECT_EQ(got.lines[i].top, top);
    top += got.lines[i].height;
  }
  EXPECT_EQ(got.page.first, got.lines.front().Place());
  EXPECT_EQ(got.page.height, 100U);
}

TEST(ChapterPager, LaysOutARowInOrderWhereItsColumnsWouldBeTooNarrow) {
  PagerFixture f;
  f.rules.width = 1000;
  f.rules.narrowestColumn = 300;
  // Three columns of 320 fit, with their gaps of 20; four of 235 do not.
  f.Write({Cell("a", 0, 0), Cell("b", 0, 1), Cell("c", 0, 2), Paragraph("Between."), Cell("a", 0, 0), Cell("b", 0, 1),
           Cell("c", 0, 2), Cell("d", 0, 3)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 8U);
  EXPECT_EQ(got.lines[0].room, 320);
  for (std::size_t i = 4; i < 8; ++i) {
    EXPECT_EQ(got.lines[i].room, 0) << i;
  }
}

TEST(ChapterPager, LaysOutARowInOrderWhereACellHoldsAPictureWiderThanTheCell) {
  PagerFixture f;
  f.pageHeight = 1000;
  // Two even columns of 590, with their gap of 20. Picture 1 is 800 wide, so
  // its cell would show it lower than the page would; picture 2 is 400 wide,
  // fits its cell, and is as high there as on the page. Each is an inline
  // picture on a line of its own, and then a block that is a picture.
  const auto inlinePicture = [](std::uint16_t picture, std::uint16_t row) {
    TestBlock block = ParagraphOf({Picture(picture), Words(" A caption.")});
    InCell(block, 0, row, 1);
    return block;
  };
  const auto alone = [](std::uint16_t picture, std::uint16_t row) {
    TestBlock block;
    block.kind = SegmentBlockKind::kPicture;
    block.pieces = {Picture(picture)};
    InCell(block, 0, row, 1);
    return block;
  };
  f.Write({Cell("Beside", 0, 0), inlinePicture(1, 0), Cell("Beside", 1, 0), alone(1, 1), Cell("Beside", 2, 0),
           inlinePicture(2, 2), Cell("Beside", 3, 0), alone(2, 3)},
          {{1, {800, 120}}, {2, {400, 60}}});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  struct Seen {
    std::uint32_t block = 0;
    std::uint32_t begin = 0;
    std::uint16_t height = 0;
    std::uint16_t room = 0;
    bool operator==(const Seen&) const = default;
  };
  std::vector<Seen> seen;
  for (const ChapterLine& line : got.lines) {
    seen.push_back({.block = line.block, .begin = line.begin, .height = line.height, .room = line.room});
  }
  // The first two rows in order, with each picture as high as the page shows
  // it; the other two side by side.
  EXPECT_EQ(seen, (std::vector<Seen>{{0, 0, 20, 0},
                                     {1, 0, 120, 0},
                                     {1, 2, 20, 0},
                                     {2, 0, 20, 0},
                                     {3, 0, 120, 0},
                                     {4, 0, 20, 590},
                                     {5, 0, 60, 590},
                                     {5, 2, 20, 590},
                                     {6, 0, 20, 590},
                                     {7, 0, 60, 590}}));
  EXPECT_EQ(f.pager.RowsInOrder(), 2U);
  // As the reference works the rows out.
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
  EXPECT_EQ(hand.wideRows, 2U);
  ExpectRowPage(got, hand, 0, hand.units.size(), true, f.Blocks(), "the page");
}

TEST(ChapterPager, LaysOutARowInOrderWhereACellIsTooNarrowForAWord) {
  PagerFixture f;
  f.rules.width = 1220;
  f.pageHeight = 1000;
  // Two even columns of 600, with their gap of 20. A word of 17 letters is 612
  // wide, and one of 16 is 576. A page is wide enough for either, and 40
  // Chinese characters, 1600 wide, run over lines of the cell or the page.
  std::string chinese;
  for (int i = 0; i < 40; ++i) {
    chinese += "\xE6\xBC\xA2";
  }
  const Chapter chapter = {Cell("one", 0, 0), Cell("before " + std::string(17, 'a') + " after", 0, 1),
                           Cell("two", 1, 0), Cell("before " + std::string(16, 'a') + " after", 1, 1),
                           Cell("three", 2, 0), Cell(chinese, 2, 1), Cell(std::string(17, 'a'), 3, 0),
                           Cell("four", 3, 1),
                           // A cell across both columns is as wide as the page, so the word is
                           // in two pieces either way.
                           Cell(std::string(40, 'a'), 4, 0, 2)};
  f.Write(chapter);
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  std::map<std::uint32_t, std::uint16_t> rooms;
  std::map<std::uint32_t, int> lines;
  for (const ChapterLine& line : got.lines) {
    rooms[line.block] = line.room;
    ++lines[line.block];
  }
  EXPECT_EQ(rooms, (std::map<std::uint32_t, std::uint16_t>{
                       {0, 0}, {1, 0}, {2, 600}, {3, 600}, {4, 600}, {5, 600}, {6, 0}, {7, 0}, {8, 1220}}));
  EXPECT_EQ(lines[1], 1);
  EXPECT_EQ(lines[6], 1);
  EXPECT_EQ(lines[8], 2);
  EXPECT_EQ(f.pager.RowsInOrder(), 2U);
  EXPECT_EQ(f.pager.RowsSideBySide(), 3U);
  // As the reference works the rows out, from every place in them.
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
  EXPECT_EQ(hand.cutRows, 2U);
  ExpectRowPage(got, hand, 0, hand.units.size(), true, f.Blocks(), "the page");
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    const std::size_t asked = hand.Holding({.block = block, .into = 0});
    PagerFixture fresh;
    fresh.rules.width = 1220;
    fresh.pageHeight = 1000;
    fresh.Write(chapter);
    ExpectRowPage(fresh.Down({.block = block, .into = 0}), hand, asked, hand.units.size(), true, f.Blocks(),
                  "the page from block " + std::to_string(block));
  }
}

TEST(ChapterPager, KeepsAPictureThatBeginsALaterCellOfARowLaidOutInOrderWithTheCellBefore) {
  PagerFixture f;
  f.pageHeight = 200;
  // Two tables of one row each: a caption, and beside it a picture 800 wide
  // and 150 high, wider than its cell, so the row is laid out in order. The
  // first picture is a block, the second is an inline picture. Each caption
  // would fit at the foot of a page where its picture does not, and goes to
  // the next page with the picture instead.
  TestBlock plate;
  plate.kind = SegmentBlockKind::kPicture;
  plate.pieces = {Picture(1)};
  InCell(plate, 0, 0, 1);
  TestBlock caption = Paragraph("A caption");
  InCell(caption, 1, 0, 0);
  TestBlock inlinePlate = ParagraphOf({Picture(1), Words(" ")});
  InCell(inlinePlate, 1, 0, 1);
  f.Write({Paragraph("One."), Paragraph("Two."), Paragraph("Three."), Cell("A caption", 0, 0), plate,
           Paragraph("Four."), Paragraph("Five."), Paragraph("Six."), caption, inlinePlate},
          {{1, {800, 150}}});
  EXPECT_TRUE(f.LinesOf(4).front().Is(bn::layout::kLineKept));
  EXPECT_TRUE(f.LinesOf(9).front().Is(bn::layout::kLineKept));
  EXPECT_EQ(f.pager.RowsInOrder(), 2U);
  // Each page down, as the reference chooses it.
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
  const std::vector<ChapterPlace> firsts = {
      {.block = 0, .into = 0}, {.block = 3, .into = 0}, {.block = 6, .into = 0}, {.block = 8, .into = 0}};
  std::vector<ChapterPlace> got;
  for (std::size_t first = 0; first < hand.units.size();) {
    const std::size_t end = DownByHand(hand.units, first, f.pageHeight);
    const ChapterPlace place = hand.units[first].Place();
    got.push_back(place);
    ExpectRowPage(f.Down(place), hand, first, end, true, f.Blocks(), Named("the page from", place));
    first = end;
  }
  EXPECT_EQ(got, firsts);
}

TEST(ChapterPager, KeepsACaptionWithAWidePlateEvenWhenOpeningAtTheCaption) {
  PagerFixture f;
  f.pageHeight = 200;
  TestBlock plate = ParagraphOf({Picture(1), Words(" ")});
  InCell(plate, 0, 0, 0);
  f.Write({Paragraph("One."), Paragraph("Two."), plate, Cell("A caption", 0, 1)}, {{1, {800, 150}}});
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
  ASSERT_EQ(hand.units.size(), 4U);
  ASSERT_TRUE(hand.units[3].Is(bn::layout::kLineKept));
  // The first request starts at the caption, before any row is remembered.
  const std::size_t first = HoldingByHand(hand.units, 3, f.pageHeight);
  ExpectRowPage(f.About({.block = 3, .into = 0}), hand, first, 4, true, f.Blocks(), "about the caption");
  ExpectRowPage(f.Down({.block = 0, .into = 0}), hand, 0, 2, true, f.Blocks(), "before the plate");
  ExpectRowPage(f.Up(f.pager.End()), hand, 1, 4, false, f.Blocks(), "above the end");
}

TEST(ChapterPager, MeasuresASmallInlinePictureInACellAgainstTheCellsRoom) {
  PagerFixture f;
  f.pageHeight = 1000;
  // Two even columns of 590, with their gap of 20. Picture 7, 10 by 10, is a
  // small inline picture in the second.
  TestBlock paragraph = ParagraphOf({Words("a "), Picture(7), Words(" b")});
  InCell(paragraph, 0, 0, 1);
  f.Write({Cell("Beside", 0, 0), paragraph}, {{7, {10, 10}}});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 2U);
  EXPECT_EQ(got.lines[1].room, 590);
  EXPECT_EQ(got.lines[1].width, 36U + 18U + 10U + 18U + 36U);
  ASSERT_FALSE(f.rules.inlineRooms.empty());
  EXPECT_TRUE(std::ranges::all_of(f.rules.inlineRooms, [](std::uint16_t room) { return room == 590; }));
}

TEST(ChapterPager, LaysOutInOrderACellThatDoesNotRecordWhereItsRowBegins) {
  // As in a bundle made before cells recorded it.
  PagerFixture f;
  f.markStarts = false;
  f.Write({Cell("a", 0, 0), Cell("b", 0, 1), Cell("c", 1, 0), Cell("d", 1, 1)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 4U);
  for (std::size_t i = 0; i < got.lines.size(); ++i) {
    EXPECT_EQ(got.lines[i].room, 0) << i;
    EXPECT_EQ(got.lines[i].top, 20U * i) << i;
  }
  EXPECT_EQ(f.pager.RowsSideBySide(), 0U);
}

TEST(ChapterPager, CountsATablesColumnsFromItsFirstRow) {
  PagerFixture f;
  f.rules.width = 1220;
  f.rules.columnGap = 20;
  // Two columns of 600; the second row's third cell is in the last column.
  f.Write({Cell("a", 0, 0), Cell("b", 0, 1), Cell("c", 1, 0), Cell("d", 1, 1), Cell("e", 1, 2)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.lines.size(), 5U);
  EXPECT_EQ(got.lines[1].left, 620);
  EXPECT_EQ(got.lines[1].room, 600);
  EXPECT_EQ(got.lines[4].left, 620);
  EXPECT_EQ(got.lines[4].room, 600);
  EXPECT_EQ(got.lines[4].top, got.lines[3].top + 20);
}

TEST(ChapterPager, AppliesABlocksMarginsInsideItsCellSoThatColumnsLineUp) {
  // As in a play: a first row with a cell in the second column only, padded
  // on its left, and then rows of a name padded on its right and a speech
  // padded on its left. The columns share the page's text whatever cell a
  // row begins with, and each block's padding is inside its cell.
  PagerFixture f;
  f.rules.width = 1220;  // Two columns of 600 and a gap of 20.
  const BlockStyle speech = StyleThat({.left = 32});
  const BlockStyle name = StyleThat({.right = 32});
  f.Write({Cell("Enter.", 0, 1, 1, speech), Cell("Olga", 1, 0, 1, name), Cell("A year.", 1, 1, 1, speech)});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_EQ(got.lines.size(), 3U);
  EXPECT_EQ(got.lines[0].left, 652);
  EXPECT_EQ(got.lines[0].room, 568);
  EXPECT_EQ(got.lines[1].left, 0);
  EXPECT_EQ(got.lines[1].room, 568);
  EXPECT_EQ(got.lines[2].left, 652);
  EXPECT_EQ(got.lines[2].room, 568);
}

TEST(ChapterPager, EntersAPageInATableWithoutGoingBackToItsFirstRow) {
  // A paragraph, then twenty rows of two cells. For a page opened in any row
  // after the first, with everything remembered forgotten, the pager reads no
  // block through on the way, and lays out each row side by side.
  PagerFixture f;
  f.pageHeight = 100;
  Chapter chapter = {Paragraph("Above.")};
  for (std::uint16_t row = 0; row < 20; ++row) {
    chapter.push_back(Cell("name", row, 0));
    chapter.push_back(Cell(WordsFrom(row, 12), row, 1));
  }
  f.Write(chapter);
  for (std::uint32_t block = 3; block < f.Blocks(); ++block) {
    f.pager.Forget();
    const PagerFixture::Got got = f.About({.block = block, .into = 0});
    ASSERT_EQ(got.status, PagerStatus::kOk) << block;
    EXPECT_NE(got.lines.front().room, 0) << block;
  }
  EXPECT_EQ(f.pager.BlocksPassed(), 0U);
  EXPECT_EQ(f.pager.RowsInOrder(), 0U);
}

TEST(ChapterPager, LaysOutARowAgainInOrderFromTheBlockItWasReachedThroughWithoutTheIndex) {
  // A table's first row of two cells, then a row of a short cell and a cell of
  // sixty blocks, higher than the page. Reached through a block far into it,
  // the second row is laid out side by side, found too high, and laid out again
  // in order from that block. The pager goes to that block as it did the first
  // time, though it has read more heads since than it keeps places for.
  PagerFixture f;
  f.pageHeight = 200;
  Chapter chapter = {Paragraph("Above."), Cell("a", 0, 0), Cell("b", 0, 1), Cell("short", 1, 0)};
  for (int i = 0; i < 60; ++i) {
    chapter.push_back(Cell("a line of the long cell", 1, 1));
  }
  chapter.push_back(Paragraph("Below."));
  f.Write(chapter);
  const PagerFixture::Got got = f.Down({.block = 32, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 32, .into = 0}));
  EXPECT_EQ(got.lines.front().room, 0);
  EXPECT_EQ(f.pager.RowsInOrder(), 1U);
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
}

TEST(ChapterPager, FindsEachRowReadingThroughOnlyTheFirstRowsBlocks) {
  // Twenty rows of two cells, walked down and up. The pager reads the two
  // blocks of the table's first row through once, for its columns, before it
  // lays out that row, and reads nothing else through. (Going up, the pager no
  // longer remembers the row, but remembers how many columns it reaches.)
  PagerFixture f;
  f.pageHeight = 100;
  Chapter chapter = {Paragraph("Above.")};
  for (std::uint16_t row = 0; row < 20; ++row) {
    chapter.push_back(Cell("name", row, 0));
    chapter.push_back(Cell(WordsFrom(row, 12), row, 1));
  }
  chapter.push_back(Paragraph("Below."));
  f.Write(chapter);
  std::vector<ChapterPlace> starts;
  for (ChapterPlace first{}; first.block < f.Blocks();) {
    const PagerFixture::Got got = f.Down(first);
    ASSERT_EQ(got.status, PagerStatus::kOk);
    starts.push_back(first);
    first = got.page.next;
    ASSERT_LT(starts.size(), 40U);
  }
  EXPECT_EQ(f.pager.BlocksPassed(), 2U);
  EXPECT_EQ(f.pager.RowsInOrder(), 0U);
  for (ChapterPlace before = f.pager.End(); before.block != 0 || before.into != 0;) {
    const PagerFixture::Got got = f.Up(before);
    ASSERT_EQ(got.status, PagerStatus::kOk);
    before = got.page.first;
  }
  EXPECT_EQ(f.pager.BlocksPassed(), 2U);
}

TEST(ChapterPager, LaysOutARowInOrderWhereItIsHigherThanThePageOrHasMoreLinesThanThereAreRecords) {
  const std::string text = WordsFrom(5, 900);
  {
    PagerFixture f;
    f.pageHeight = 120;
    f.Write({Cell("short", 0, 0), Cell(text, 0, 1), Paragraph("After.")});
    const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
    const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
    ASSERT_EQ(got.status, PagerStatus::kOk);
    EXPECT_EQ(got.lines.front().room, 0);
    EXPECT_FALSE(got.lines[1].Is(bn::layout::kLineSameRow));
    EXPECT_EQ(hand.units.size(), hand.all.size());
    EXPECT_EQ(f.pager.RowsInOrder(), 1U);
  }
  {
    PagerFixture f(8);
    f.pageHeight = 2000;
    f.Write({Cell("short", 0, 0), Cell(text, 0, 1), Paragraph("After.")});
    const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
    ASSERT_EQ(got.status, PagerStatus::kOk);
    EXPECT_EQ(got.lines.front().room, 0);
    EXPECT_EQ(f.pager.RowsInOrder(), 1U);
  }
}

TEST(ChapterPager, StopsLayingOutARowSideBySideOnceItIsHigherThanThePage) {
  // A table's first row of two cells, then a row of a short cell and a cell of
  // two hundred blocks, far higher than the page. However the pager reaches a
  // place far into that row, it stops laying the row out side by side at the
  // line that makes it higher than the page, and lays it out in order: what it
  // sets is a small part of the row.
  Chapter chapter = {Paragraph("Above."), Cell("a", 0, 0), Cell("b", 0, 1), Cell("short", 1, 0)};
  std::size_t rowCharacters = 0;
  for (std::uint32_t i = 0; i < 200; ++i) {
    const std::string text = WordsFrom(i, 60);
    rowCharacters += text.size();
    chapter.push_back(Cell(text, 1, 1));
  }
  chapter.push_back(Paragraph("Below."));
  const ChapterPlace place = {.block = 104, .into = 0};
  for (const int way : {0, 1, 2}) {
    PagerFixture f;
    f.pageHeight = 200;
    f.Write(chapter);
    const PagerFixture::Got got = way == 0 ? f.Down(place) : way == 1 ? f.Up(place) : f.About(place);
    ASSERT_EQ(got.status, PagerStatus::kOk) << way;
    EXPECT_EQ(got.lines.front().room, 0) << way;  // Laid out in order: no cell's width.
    EXPECT_EQ(f.pager.RowsInOrder(), 1U) << way;
    EXPECT_LT(f.pager.CharactersSet(), rowCharacters / 4) << way;
  }
}

TEST(ChapterPager, ReadsNoFurtherThanThePageInAChapterThatStandsInsideOneCell) {
  // Three hundred paragraphs in the one cell of a table, as a book made from a
  // web page can have them, and the same paragraphs in no table. A page of
  // either is the same lines, and the pager reads through none of the cell to
  // find that the table has one column.
  Chapter bare;
  Chapter wrapped;
  for (std::uint32_t i = 0; i < 300; ++i) {
    const std::string text = WordsFrom(i, 200);
    bare.push_back(Paragraph(text));
    wrapped.push_back(Cell(text, 0, 0));
  }
  for (const std::uint32_t block : {0U, 150U}) {
    for (const int way : {0, 1, 2}) {
      const std::string which = "block " + std::to_string(block) + ", way " + std::to_string(way);
      const auto page = [&](PagerFixture& f, const Chapter& chapter) {
        f.Write(chapter);
        const std::size_t before = f.storage.reads.size();
        const ChapterPlace place = {.block = block, .into = 0};
        PagerFixture::Got got = way == 0 ? f.Down(place) : way == 1 ? f.About(place) : f.Up({block + 20, 0});
        EXPECT_EQ(got.status, PagerStatus::kOk) << which;
        return std::pair(std::move(got), f.storage.reads.size() - before);
      };
      PagerFixture plain;
      const auto [want, plainReads] = page(plain, bare);
      PagerFixture inCell;
      const auto [got, cellReads] = page(inCell, wrapped);
      EXPECT_EQ(got.page.first, want.page.first) << which;
      EXPECT_EQ(got.page.next, want.page.next) << which;
      ASSERT_EQ(got.lines.size(), want.lines.size()) << which;
      for (std::size_t i = 0; i < got.lines.size(); ++i) {
        ExpectSameLine(got.lines[i], want.lines[i], which + ", line " + std::to_string(i));
        EXPECT_EQ(got.lines[i].top, want.lines[i].top) << which;
        EXPECT_EQ(got.lines[i].room, 0) << which;
      }
      EXPECT_EQ(inCell.pager.BlocksPassed(), 0U) << which;
      // It goes to the row's first block, lays out as much of the row as is
      // higher than the page, and comes back to lay the row out in order.
      EXPECT_LE(cellReads, plainReads + 12) << which;
    }
  }
}

TEST(ChapterPager, ReadsNoMoreBlocksToCountATablesColumnsThanAPageHasRecordsForLines) {
  // A table whose first row has a short cell and a cell of three hundred
  // blocks, more than a page has records for lines, so the row is laid out in
  // order however many columns it has. The first cell is a word, or a picture
  // too wide for its column, which the next block then stays with.
  for (const bool plate : {false, true}) {
    TestBlock first = plate ? ParagraphOf({Picture(1), Words(" ")}) : Paragraph("Aside");
    InCell(first, 0, 0, 0);
    Chapter chapter = {Paragraph("One."), Paragraph("Two."), first};
    for (std::uint32_t i = 0; i < 300; ++i) {
      chapter.push_back(Cell(WordsFrom(i, 40), 0, 1));
    }
    chapter.push_back(Paragraph("Below."));
    const auto written = [&chapter](PagerFixture& f) {
      f.pageHeight = 200;
      f.Write(chapter, {{1, {800, 150}}});
    };
    PagerFixture f;
    written(f);
    const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
    ASSERT_EQ(hand.wideRows, plate ? 1U : 0U);
    // Down from each page's first line; and about the row's second block and a
    // block far into it, whichever of the two the pager comes to first.
    std::size_t pages = 0;
    for (std::size_t at = 0; at < hand.units.size() && pages < 12; ++pages) {
      const std::size_t end = DownByHand(hand.units, at, f.pageHeight);
      const ChapterPlace place = hand.units[at].Place();
      ExpectRowPage(f.Down(place), hand, at, end, true, f.Blocks(), Named("the page from", place));
      at = end;
    }
    EXPECT_LE(f.pager.BlocksPassed(), f.records.size() + 1) << plate;
    using Two = std::array<std::uint32_t, 2>;
    for (const Two& blocks : {Two{3, 200}, Two{200, 3}}) {
      PagerFixture g;
      written(g);
      for (const std::uint32_t block : blocks) {
        const ChapterPlace place = {.block = block, .into = 0};
        const std::size_t at = HoldingByHand(hand.units, hand.Holding(place), g.pageHeight);
        ExpectRowPage(g.About(place), hand, at, DownByHand(hand.units, at, g.pageHeight), true, g.Blocks(),
                      Named("the page about", place));
      }
      EXPECT_LE(g.pager.BlocksPassed(), g.records.size() + 1) << plate << ", " << blocks[0];
    }
  }
}

TEST(ChapterPager, KeepsACaptionWithAWidePlateWhereOnlyACellThatSpansColumnsShowsThatItIsWide) {
  // A plate as wide as the page, its caption and text below them, all in the
  // first cell of a row that is higher than the page, and then a cell that spans
  // two columns. The plate is wider than its cell, but the chapter has no
  // columns page to show that the table has more columns than one.
  for (const bool isInline : {false, true}) {
    TestBlock plate = ParagraphOf({Picture(1), Words(" ")});
    if (!isInline) {
      plate.kind = SegmentBlockKind::kPicture;
      plate.pieces = {Picture(1)};
    }
    InCell(plate, 0, 0, 0);
    Chapter chapter = {Paragraph("One."), plate, Cell("The caption.", 0, 0)};
    for (std::uint32_t i = 0; i < 8; ++i) {
      chapter.push_back(Cell(WordsFrom(i, 200), 0, 0));
    }
    chapter.push_back(Cell("wide", 0, 1, 2));
    chapter.push_back(Paragraph("Below."));
    const auto written = [&chapter](PagerFixture& f) {
      f.pageHeight = 200;
      f.Write(chapter, {{1, {800, 150}}});
      ASSERT_EQ(f.reader.Tables(), 0U);
    };
    PagerFixture f;
    written(f);
    const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
    ASSERT_EQ(hand.wideRows, 1U);
    for (std::size_t at = 0; at < hand.units.size();) {
      const std::size_t end = DownByHand(hand.units, at, f.pageHeight);
      const ChapterPlace place = hand.units[at].Place();
      ExpectRowPage(f.Down(place), hand, at, end, true, f.Blocks(), Named("the page from", place));
      at = end;
    }
    for (const std::uint32_t block : {1U, 2U, 6U, 11U}) {
      PagerFixture g;
      written(g);
      const ChapterPlace place = {.block = block, .into = 0};
      const std::size_t at = HoldingByHand(hand.units, hand.Holding(place), g.pageHeight);
      ExpectRowPage(g.About(place), hand, at, DownByHand(hand.units, at, g.pageHeight), true, g.Blocks(),
                    Named("the page about", place));
    }
  }
}

TEST(ChapterPager, CountsTheColumnsOfATableWhoseCellsPastTheFirstColumnAllSpanColumns) {
  // The chapter has no columns page for such a table, as it has none for a
  // table of one column. Here the first row reaches three columns, 400 wide with
  // gaps of 20 between them, or five.
  struct Case {
    Chapter chapter;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> cells;  // Where the first row's cells are, and how wide.
  };
  const std::vector<Case> cases = {
      {.chapter = {Cell("name", 0, 0), Cell("what is said of it", 0, 1, 2), Cell("next", 1, 0), Cell("more", 1, 1, 2)},
       .cells = {{0, 400}, {420, 820}}},
      {.chapter = {Cell("a title", 0, 0, 3), Cell("of one column", 1, 0)}, .cells = {{0, 1240}}},
      {.chapter = {Cell("one", 0, 0), Cell("two", 0, 0), Cell("wide", 0, 1, 2), Cell("last", 0, 3, 2)},
       .cells = {{0, 232}, {0, 232}, {252, 484}, {756, 484}}}};
  for (std::size_t which = 0; which < cases.size(); ++which) {
    const auto& [chapter, cells] = cases[which];
    for (std::uint32_t block = 0; block < cells.size(); ++block) {
      for (const int way : {0, 1, 2}) {
        PagerFixture f;
        f.rules.width = 1240;
        f.rules.columnGap = 20;
        f.Write(chapter);
        const ChapterPlace place = {.block = block, .into = 0};
        const PagerFixture::Got got = way == 0 ? f.Down(place) : way == 1 ? f.About(place) : f.Up(f.pager.End());
        ASSERT_EQ(got.status, PagerStatus::kOk);
        ASSERT_EQ(f.reader.Tables(), 0U);
        ASSERT_GE(got.lines.size(), cells.size());
        for (std::size_t i = 0; i < cells.size(); ++i) {
          EXPECT_EQ(got.lines[i].block, i) << which << ", " << block << ", " << way;
          EXPECT_EQ(got.lines[i].left, cells[i].first) << which << ", " << block << ", " << way << ", " << i;
          EXPECT_EQ(got.lines[i].room, cells[i].second) << which << ", " << block << ", " << way << ", " << i;
        }
        EXPECT_EQ(f.pager.RowsInOrder(), 0U);
      }
    }
  }
}

TEST(ChapterPager, ReachesARowFromAnyOfItsBlocksAndGoesUpPastIt) {
  PagerFixture f;
  f.pageHeight = 60;
  f.Write({Paragraph("One."), Paragraph("Two."), Cell("a", 0, 0), Cell("b", 0, 1), Cell("c", 0, 1), Cell("d", 0, 2),
           Paragraph("Three."), Paragraph("Four.")});
  // Down from a place in the row's third block: the page begins with the
  // row.
  PagerFixture::Got got = f.Down({.block = 4, .into = 1});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 2, .into = 0}));
  // Up from the line after the row: the row is the page's last line.
  got = f.Up({.block = 6, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.next, (ChapterPlace{.block = 6, .into = 0}));
  EXPECT_EQ(got.lines.back().block, 5U);
  // The row is 40 high, because "b" and "c" are one cell, so "One." is not on
  // the page.
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 1, .into = 0}));
  // Up from a place inside the row: the row is whole on the page, and the page
  // ends after it.
  got = f.Up({.block = 3, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.next, (ChapterPlace{.block = 6, .into = 0}));
  // Up from the row's first line: the row is below the page.
  got = f.Up({.block = 2, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.lines.back().block, 1U);
  // Opened at the row's last block: the row's page.
  got = f.About({.block = 5, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 2, .into = 0}));
  EXPECT_EQ(f.pager.RowsFound(), 1U);
}

TEST(ChapterPager, BeginsAPageWithTheLineThatHoldsAPlace) {
  PagerFixture f;
  const std::string text = WordsFrom(9, 900);
  f.Write({Paragraph("First."), Paragraph("   " + text), Paragraph("Last.")});
  const Lines lines = f.LinesOf(1);
  ASSERT_GT(lines.size(), 4U);
  ASSERT_GT(lines[0].begin, 0U);  // The spaces it begins with are on no line.
  // A character in the middle of a line, and the space after its last
  // character.
  EXPECT_EQ(f.Down({1, lines[2].begin + 3}).page.first, lines[2].Place());
  EXPECT_EQ(f.Down({1, lines[3].begin - 1}).page.first, lines[2].Place());
  EXPECT_EQ(f.Down({1, lines[3].begin}).page.first, lines[3].Place());
  // Before the block's first line begins, the page begins with the first line;
  // past the block's end, with the last.
  EXPECT_EQ(f.Down({1, 0}).page.first, lines[0].Place());
  EXPECT_EQ(f.Down({1, 1'000'000}).page.first, lines.back().Place());
  // Opened there, the page begins with the last line.
  EXPECT_EQ(f.About({1, 1'000'000}).page.first, lines.back().Place());
  // The page above a place ends with the last line that begins before it:
  // on a page two lines high, the two above.
  f.pageHeight = 40;
  const PagerFixture::Got above = f.Up({1, lines[4].begin});
  ASSERT_EQ(above.lines.size(), 2U);
  EXPECT_EQ(above.lines[0].begin, lines[2].begin);
  EXPECT_EQ(above.lines[1].begin, lines[3].begin);
  EXPECT_EQ(above.page.next, (ChapterPlace{.block = 1, .into = lines[4].begin}));
  // A place inside a line is below where the line begins: the line is on
  // the page above it.
  const PagerFixture::Got inside = f.Up({1, lines[4].begin + 1});
  ASSERT_EQ(inside.lines.size(), 2U);
  EXPECT_EQ(inside.lines[1].begin, lines[4].begin);
  EXPECT_EQ(inside.page.next, (ChapterPlace{.block = 1, .into = lines[4].begin + 1}));
  // A place past a block's end has every line of the block above it, and
  // none of the block after.
  const PagerFixture::Got past = f.Up({1, 1'000'000});
  ASSERT_EQ(past.lines.size(), 2U);
  EXPECT_EQ(past.lines[1].begin, lines.back().begin);
  EXPECT_EQ(past.lines[1].block, 1U);
  EXPECT_EQ(past.page.next, (ChapterPlace{.block = 1, .into = 1'000'000}));
  // And above a block's first line is the block before.
  const PagerFixture::Got before = f.Up({2, 0});
  ASSERT_EQ(before.lines.size(), 2U);
  EXPECT_EQ(before.lines[1].begin, lines.back().begin);
  EXPECT_EQ(before.lines[1].block, 1U);
}

TEST(ChapterPager, ReportsNoPageAboveAChaptersFirstLineAndReturnsItsLastPageFromItsEnd) {
  PagerFixture f;
  f.pageHeight = 60;
  f.Write({Paragraph("One."), Paragraph("Two."), Paragraph("Three."), Paragraph("Four."), Paragraph("Five.")});
  const PagerFixture::Got none = f.Up({0, 0});
  EXPECT_EQ(none.status, PagerStatus::kOk);
  EXPECT_FALSE(none.page.found);
  EXPECT_FALSE(none.page.filledDown);
  EXPECT_EQ(none.page.lines, 0U);
  // From the chapter's end, and from any place past it.
  for (const ChapterPlace end : {f.pager.End(), ChapterPlace{.block = 99, .into = 7}}) {
    const PagerFixture::Got last = f.Up(end);
    ASSERT_TRUE(last.page.found);
    EXPECT_FALSE(last.page.filledDown);
    EXPECT_EQ(last.page.lines, 3U);
    EXPECT_EQ(last.page.first, (ChapterPlace{.block = 2, .into = 0}));
    EXPECT_EQ(last.page.next, end);
  }
  // Going up reaches the chapter's first line, which starts a page, so the
  // result is that page, filled down.
  const PagerFixture::Got first = f.Up({2, 0});
  ASSERT_TRUE(first.page.found);
  EXPECT_TRUE(first.page.filledDown);
  EXPECT_EQ(first.page.first, (ChapterPlace{.block = 0, .into = 0}));
  EXPECT_EQ(first.page.next, (ChapterPlace{.block = 3, .into = 0}));
}

TEST(ChapterPager, EndsAPageWhereTheRecordsRunOutAndContinuesFromThere) {
  PagerFixture f(8);
  f.pageHeight = 400;
  const std::string text = WordsFrom(21, 2500);
  f.Write({Paragraph(text), Paragraph(text, StyleThat({.breaking = bn::epub::kBreakKeepTogether})), Paragraph(text)});
  const Lines all = f.ByHand();
  ASSERT_GT(all.size(), 40U);
  // Twenty lines would fit, and there are records for eight: every line
  // is still on one page, eight at a time.
  std::size_t at = 0;
  while (at < all.size()) {
    const PagerFixture::Got got = f.Down(all[at].Place());
    ASSERT_EQ(got.status, PagerStatus::kOk);
    ASSERT_TRUE(got.page.found);
    ASSERT_LE(got.page.lines, 8U);
    for (std::uint32_t i = 0; i < got.page.lines; ++i) {
      ExpectSameLine(got.lines[i], all[at + i], "line " + std::to_string(at + i));
    }
    const std::size_t end = at + got.page.lines;
    EXPECT_EQ(got.page.next, PlaceOf(all, end, 3));
    EXPECT_EQ(got.page.cutShort, end < all.size()) << at;
    // It ends as a full page would: not between lines kept together, where
    // a place above them will do.
    if (end < all.size() && all[end].Is(bn::layout::kLineKept) && got.page.lines < 8) {
      EXPECT_FALSE(all[end - 1].Is(bn::layout::kLineKept) && end - 1 > at);
    }
    at = end;
  }

  // A page that is full with its eighth line was not cut short: there was
  // no room for a ninth, whatever records there were.
  f.pageHeight = 160;
  const PagerFixture::Got full = f.Down(all[0].Place());
  ASSERT_EQ(full.page.lines, 8U);
  EXPECT_FALSE(full.page.cutShort);
  EXPECT_EQ(full.page.next, all[8].Place());
  f.pageHeight = 400;

  // Filled up, a page begins with the first line that has a record.
  const ChapterPlace before = all[30].Place();
  const PagerFixture::Got up = f.Up(before);
  ASSERT_EQ(up.status, PagerStatus::kOk);
  ASSERT_TRUE(up.page.found);
  EXPECT_TRUE(up.page.cutShort);
  EXPECT_FALSE(up.page.filledDown);
  ASSERT_EQ(up.page.lines, 8U);
  EXPECT_EQ(up.page.next, before);
  EXPECT_EQ(up.page.first, all[22].Place());
  EXPECT_EQ(up.lines[0].top, 0U);
  EXPECT_EQ(up.lines[7].top, 7U * 20U);
  EXPECT_EQ(up.page.height, 160U);
}

TEST(ChapterPager, FillsAPageUpWithTheFewestEntriesTheChooserWorksWith) {
  PagerFixture f(64, PageFromBottom::kMinEntries);
  f.pageHeight = 300;
  f.Write({Paragraph(WordsFrom(4, 3000))});
  const Lines all = f.ByHand();
  const PagerFixture::Got up = f.Up(all[25].Place());
  ASSERT_EQ(up.status, PagerStatus::kOk);
  EXPECT_TRUE(up.page.cutShort);
  EXPECT_EQ(up.page.lines, PageFromBottom::kMinEntries);
  EXPECT_EQ(up.page.next, all[25].Place());
}

// ---- How the pager reads ----

TEST(ChapterPager, RemembersWhatABlockPassesToTheNextBlock) {
  PagerFixture f;
  f.pageHeight = 760;
  Chapter chapter;
  for (int i = 0; i < 60; ++i) {
    chapter.push_back(Paragraph("A line of a few words.", StyleThat({.after = 5})));
  }
  f.Write(chapter);
  // Going down, the pager reads each block's head once, for the block itself.
  const PagerFixture::Got page = f.Down({10, 0});
  ASSERT_EQ(page.page.lines, 30U);     // 20 high, with 5 above each but the first.
  EXPECT_EQ(f.pager.HeadsRead(), 1U);  // Block 9's, for what it passes to block 10.
  // The pager looked up block 9 in the index, and found block 10's place in the
  // same lookup.
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_EQ(f.pager.BlocksKnown(), 1U);
  EXPECT_EQ(f.pager.BlocksSet(), 31U);  // The 30, and the one that did not fit.
  // The next page begins where that one stopped. The pager reads nothing again
  // for what the block before passes on, and does not look in the index for a
  // block whose head it has read.
  (void)f.Down(page.page.next);
  EXPECT_EQ(f.pager.HeadsRead(), 1U);
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_EQ(f.pager.BlocksKnown(), 2U);
  // That page continued to the chapter's end, and the pager remembers the last
  // four blocks: a page from the last but one reads no head for it. After
  // Forget(), the pager reads the head of the block before.
  (void)f.Down({58, 0});
  EXPECT_EQ(f.pager.HeadsRead(), 1U);
  f.pager.Forget();
  (void)f.Down({58, 0});
  EXPECT_EQ(f.pager.HeadsRead(), 2U);
  // The chapter's first block has none before it.
  f.pager.Forget();
  (void)f.Down({0, 0});
  EXPECT_EQ(f.pager.HeadsRead(), 2U);
}

TEST(ChapterPager, GoesToABlockWhoseLocationItKeptWithoutLookingInTheIndex) {
  PagerFixture f;
  f.pageHeight = 760;
  Chapter chapter;
  for (int i = 0; i < 200; ++i) {
    chapter.push_back(Paragraph("A line of a few words.", StyleThat({.after = 5})));
  }
  f.Write(chapter);
  f.rules.charactersABlock = 22;
  // A page filled up from the chapter's end: thirty blocks of a line each. The
  // pager goes to each of them twice, and to the block before them once. It
  // looks in the index for the first, and that lookup returns the places of the
  // sixty-two blocks before it.
  const std::size_t readsBefore = f.storage.reads.size();
  const PagerFixture::Got last = f.Up(f.pager.End());
  ASSERT_EQ(last.page.lines, 30U);
  EXPECT_EQ(last.page.first, (ChapterPlace{.block = 170, .into = 0}));
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_GE(f.pager.BlocksKnown(), 60U);
  // The chapter's 200 blocks are in three of the file's blocks: a page
  // reads a few of them, where it read the index for every block.
  EXPECT_LE(f.storage.reads.size() - readsBefore, 12U);

  // The page above it needs no further lookup, because the first lookup also
  // gave the places of its blocks.
  const std::size_t readsBetween = f.storage.reads.size();
  const PagerFixture::Got above = f.Up(last.page.first);
  ASSERT_EQ(above.page.lines, 30U);
  EXPECT_EQ(above.page.first, (ChapterPlace{.block = 140, .into = 0}));
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_LE(f.storage.reads.size() - readsBetween, 12U);

  // Going down, the pager returns to a block whose head it has read by that
  // block's place. Here the page after the first begins not partway into a
  // block, but at a block whose place the pager found by reading on.
  f.pager.Forget();
  const std::uint32_t foundBefore = f.pager.BlocksFound();
  const PagerFixture::Got first = f.Down({0, 0});
  EXPECT_EQ(f.pager.BlocksFound(), foundBefore + 1);
  (void)f.Down(first.page.next);
  (void)f.Down(first.page.next);
  EXPECT_EQ(f.pager.BlocksFound(), foundBefore + 1);

  // After Forget(), the pager looks in the index again.
  f.pager.Forget();
  (void)f.Down(first.page.next);
  EXPECT_EQ(f.pager.BlocksFound(), foundBefore + 2);

  // And the pages are the same however the pager reached a block.
  f.pager.Forget();
  const PagerFixture::Got again = f.Up(f.pager.End());
  EXPECT_EQ(again.page.first, last.page.first);
  ASSERT_EQ(again.lines.size(), last.lines.size());
  for (std::size_t i = 0; i < last.lines.size(); ++i) {
    ExpectSameLine(again.lines[i], last.lines[i], "line " + std::to_string(i));
    EXPECT_EQ(again.lines[i].top, last.lines[i].top);
  }
  // A block that the pager reaches by a place that it kept is read as the block
  // it is, with the right count of the chapter's characters before it.
  EXPECT_EQ(f.rules.blocksMisplaced, 0);
  EXPECT_GT(f.rules.blocksAsked, 300);
}

TEST(ChapterPager, LaysOutNoBlockBelowThePageItFillsUp) {
  PagerFixture f;
  f.pageHeight = 45;  // Two lines of 20, with 5 between them.
  Chapter chapter;
  for (int i = 0; i < 20; ++i) {
    chapter.push_back(Paragraph("A line of a few words.", StyleThat({.after = 5})));
  }
  f.Write(chapter);
  const PagerFixture::Got above = f.Up({10, 0});
  ASSERT_EQ(above.page.lines, 2U);
  EXPECT_EQ(above.page.first, (ChapterPlace{.block = 8, .into = 0}));
  // Going up: blocks 9 and 8, and 7, which did not fit. Then 8 and 9 again
  // for the page's lines, and not block 10, which the page ends above.
  EXPECT_EQ(f.pager.BlocksSet(), 5U);
  // Each of them is the 22 characters of its one line.
  EXPECT_EQ(f.pager.CharactersSet(), 5U * 22U);
}

TEST(ChapterPager, LaysOutOnlyAsMuchOfABlockAsAPageNeeds) {
  PagerFixture f;
  f.pageHeight = 100;
  f.Write({Paragraph(WordsFrom(8, bn::epub::kSegmentMostBlockCharacters - 16))});
  const std::uint64_t before = f.face.BytesMeasured();
  const PagerFixture::Got page = f.Down({0, 0});
  ASSERT_EQ(page.page.lines, 5U);
  // Five lines of about thirty characters, and what the breaker held beyond
  // them: far less than the block's 8,000.
  EXPECT_LT(f.face.BytesMeasured() - before, 4000U);
  EXPECT_LT(f.pager.CharactersSet(), 4000U);
  EXPECT_GE(f.pager.CharactersSet(), page.page.next.into);
}

// A paragraph cut as the importer cuts one too long for a block: at the last
// space before the most a block may have, leaving the space out. Each block
// after the first continues the one before.
Chapter ParagraphCarriedOn(const std::string& text, const BlockStyle& style = {}) {
  Chapter chapter;
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = text.size();
    if (end - at > bn::epub::kSegmentMostBlockCharacters - 1) {
      end = text.rfind(' ', at + bn::epub::kSegmentMostBlockCharacters - 1);
    }
    chapter.push_back(Paragraph(text.substr(at, end - at), chapter.empty() ? style : CarryingOn(style)));
    at = end < text.size() ? end + 1 : end;
  }
  for (std::size_t i = 0; i + 1 < chapter.size(); ++i) {
    chapter[i].carriedOn = true;
  }
  return chapter;
}

TEST(ChapterPager, LaysOutAParagraphCarriedOnInBlocksAsOneParagraph) {
  PagerFixture f;
  // A paragraph of three blocks: indented, with space before it and after, and
  // kept with what follows. The second block's record also has space before
  // it, which no block that the importer writes has.
  const BlockStyle style =
      StyleThat({.indent = 60, .before = 12, .after = 30, .breaking = bn::epub::kBreakKeepWithNext});
  BlockStyle spaced = CarryingOn(style);
  spaced.has = static_cast<std::uint16_t>(spaced.has | bn::epub::kBlockSpaceBefore);
  spaced.spaceBefore.px = 25;
  Chapter chapter = {Paragraph(WordsFrom(31, 900), style), Paragraph(WordsFrom(32, 900), spaced),
                     Paragraph("the end.", CarryingOn(style)), Paragraph("After.")};
  chapter[0].carriedOn = true;
  chapter[1].carriedOn = true;
  f.Write(chapter);
  const Lines all = f.ByHand();
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    const Lines lines = f.LinesOf(block);
    std::size_t at = 0;
    while (all[at].block != block) {
      ++at;
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
      ExpectSameLine(lines[i], all.at(at + i), "block " + std::to_string(block) + ", line " + std::to_string(i));
    }
  }
  const Lines first = f.LinesOf(0);
  const Lines second = f.LinesOf(1);
  const Lines third = f.LinesOf(2);
  ASSERT_GT(first.size(), 3U);
  ASSERT_GT(second.size(), 3U);
  // The first block's last line ends no paragraph: the setter lays it out as it
  // lays out the others, about as wide, and a page may end after it.
  EXPECT_FALSE(first.back().Is(bn::layout::kLineLast));
  EXPECT_FALSE(first.back().Is(bn::layout::kLineKept));
  EXPECT_GT(first.back().width * 4, 1200U * 3);
  // The second block's first line has no space above it, though the block
  // before has space after it and the second block has space before. It is kept
  // with the line before only as the paragraph's other lines are, though the
  // block before requests to be kept with the next, and so is its second line.
  EXPECT_TRUE(second.front().Is(bn::layout::kLineFirst));
  EXPECT_EQ(second.front().gap, 0U);
  EXPECT_FALSE(second.front().Is(bn::layout::kLineKept));
  EXPECT_FALSE(second[1].Is(bn::layout::kLineKept));
  EXPECT_FALSE(second.back().Is(bn::layout::kLineLast));
  EXPECT_FALSE(second.back().Is(bn::layout::kLineKept));
  // The third block holds only the paragraph's last line, which is kept with
  // the line before it, in the block before.
  ASSERT_EQ(third.size(), 1U);
  EXPECT_EQ(third[0].gap, 0U);
  EXPECT_TRUE(third[0].Is(bn::layout::kLineLast));
  EXPECT_TRUE(third[0].Is(bn::layout::kLineKept));
  // After the paragraph, the space after it, which its last block has.
  EXPECT_EQ(f.LinesOf(3).front().gap, 30U);
}

TEST(ChapterPager, BoundsWhatItLaysOutForAPageByTheBlockSizeLimitHoweverLongTheParagraph) {
  // A paragraph of 120,000 characters, in blocks of no more than a block may
  // have, opened at many places. What the pager lays out for a page and does
  // not show is no more than ChapterPager states, however far into the
  // paragraph the page is.
  PagerFixture f;
  f.Write(ParagraphCarriedOn(WordsFrom(41, 120000)));
  ASSERT_GT(f.Blocks(), 14U);
  const Lines all = f.ByHand();
  std::vector<std::uint64_t> before(f.Blocks() + 1, 0);
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    before[block + 1] = before[block] + f.chapter[block].pieces.front().text.size();
  }
  // The characters from the first character of a page's first line to the last
  // character of its last line, counting the paragraph's characters between
  // them.
  const auto shown = [&before](const PagerFixture::Got& got) -> std::uint64_t {
    if (got.lines.empty()) {
      return 0;
    }
    return (before[got.lines.back().block] + got.lines.back().end) -
           (before[got.lines.front().block] + got.lines.front().begin);
  };
  std::array<std::uint64_t, 3> most{};
  for (std::size_t i = 0; i < all.size(); i += 5) {
    const ChapterPlace place{.block = all[i].block, .into = all[i].begin + static_cast<std::uint32_t>((i / 5) % 3)};
    std::uint64_t set = f.pager.CharactersSet();
    const PagerFixture::Got down = f.Down(place);
    ASSERT_EQ(down.status, PagerStatus::kOk);
    set = f.pager.CharactersSet() - set;
    EXPECT_LE(set, shown(down) + ChapterPager::kMostUnshownDown) << Named("down from", place);
    most[0] = std::max(most[0], set - std::min(set, shown(down)));

    f.pager.Forget();
    set = f.pager.CharactersSet();
    const PagerFixture::Got up = f.Up(place);
    ASSERT_EQ(up.status, PagerStatus::kOk);
    set = f.pager.CharactersSet() - set;
    EXPECT_LE(set, (2 * shown(up)) + ChapterPager::kMostUnshown) << Named("up to", place);
    most[1] = std::max(most[1], set - std::min(set, 2 * shown(up)));

    f.pager.Forget();
    set = f.pager.CharactersSet();
    const PagerFixture::Got about = f.About(place);
    ASSERT_EQ(about.status, PagerStatus::kOk);
    set = f.pager.CharactersSet() - set;
    EXPECT_LE(set, (2 * shown(about)) + ChapterPager::kMostUnshown) << Named("about", place);
    most[2] = std::max(most[2], set - std::min(set, 2 * shown(about)));
    if (testing::Test::HasFailure()) {
      return;
    }
  }
  // Deep in the paragraph, the pager lays out about as much for a page as for
  // one at its start: a block's worth or two more than the page shows, and far
  // less than the paragraph.
  EXPECT_GT(most[0], bn::epub::kSegmentMostBlockCharacters / 2);
  EXPECT_LT(most[2], 120000U / 4);
}

TEST(ChapterPager, ReachesABlockPastTheIndexByReadingOnFromTheLastIndexedBlock) {
  PagerFixture f;
  f.pageHeight = 100;
  f.MakeBundle();
  ASSERT_TRUE(f.file.Seek(f.bundle.DataEnd()));
  ASSERT_TRUE(f.file.Write(FakeStorage::Bytes(3'000'000, 0xDD)));
  ASSERT_EQ(f.writer.Begin(f.file, f.bundle.DataEnd()), SegmentStatus::kOk);
  const std::uint32_t blocks = 65536 + 40;
  for (std::uint32_t i = 0; i < blocks; ++i) {
    ASSERT_EQ(f.writer.BeginBlock(SegmentBlockKind::kParagraph, 0, {}, i * 10), SegmentStatus::kOk);
    ASSERT_EQ(f.writer.Text(std::to_string(i)), SegmentStatus::kOk);
    ASSERT_EQ(f.writer.EndBlock(), SegmentStatus::kOk);
  }
  f.Finish();
  ASSERT_EQ(f.reader.Blocks(), blocks);
  ASSERT_EQ(f.reader.IndexedBlocks(), 65536U);

  // Each block is one line, 20 high: five to a page.
  const auto begins = [](const PagerFixture::Got& got) {
    std::vector<std::uint32_t> at;
    for (const ChapterLine& line : got.lines) {
      at.push_back(line.block);
    }
    return at;
  };
  const PagerFixture::Got down = f.Down({65550, 0});
  ASSERT_EQ(down.status, PagerStatus::kOk);
  EXPECT_EQ(begins(down), std::vector<std::uint32_t>({65550, 65551, 65552, 65553, 65554}));
  EXPECT_EQ(down.lines[2].end, 5U);  // "65552"
  // The pager read through block 65549 for its head and then on into 65550, and
  // only passed the 14 blocks before it.
  EXPECT_EQ(f.pager.BlocksPassed(), 15U);
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  const PagerFixture::Got up = f.Up(f.pager.End());
  ASSERT_EQ(up.status, PagerStatus::kOk);
  EXPECT_EQ(begins(up), std::vector<std::uint32_t>({65571, 65572, 65573, 65574, 65575}));
  const PagerFixture::Got about = f.About({65540, 2});
  ASSERT_EQ(about.status, PagerStatus::kOk);
  EXPECT_EQ(begins(about), std::vector<std::uint32_t>({65540, 65541, 65542, 65543, 65544}));
  // And across the last block the index has.
  EXPECT_EQ(begins(f.Up({65538, 0})), std::vector<std::uint32_t>({65533, 65534, 65535, 65536, 65537}));
}

TEST(ChapterPager, LetsOtherCodeUseTheSegmentReaderBetweenOnePageAndTheNext) {
  PagerFixture f;
  f.Write(MadeUpChapter(31, 30));
  const Lines all = f.ByHand();
  const std::size_t second = DownByHand(all, 0, f.pageHeight);
  ExpectPage(f.Down({0, 0}), all, 0, second, true, f.Blocks(), "the first page");
  // Other code reads a block halfway, and looks up a place.
  ASSERT_EQ(f.reader.FindBlock(17), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kOk);
  SegmentBlock head;
  ASSERT_EQ(f.reader.ReadBlock(head), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.FindCharacters(40), SegmentStatus::kOk);
  const std::size_t third = DownByHand(all, second, f.pageHeight);
  ExpectPage(f.Down(all[second].Place()), all, second, third, true, f.Blocks(), "the second page");

  // And where the pager had read a block to its end, and would have found the
  // segment reader at the next block if nothing else had used it.
  (void)f.LinesOf(5);
  ASSERT_EQ(f.reader.FindBlock(17), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kOk);
  const Lines six = f.LinesOf(6);
  const std::size_t at = LinesAbove(all, {.block = 6, .into = 0});
  ASSERT_FALSE(six.empty());
  for (std::size_t i = 0; i < six.size(); ++i) {
    ExpectSameLine(six[i], all[at + i], "block 6, line " + std::to_string(i));
  }
}

// ---- A drop cap ----

// A paragraph whose record states that its first `characters` characters are a
// drop cap.
TestBlock Dropping(unsigned characters, std::vector<Piece> pieces, Says says = {}) {
  TestBlock block;
  says.breaking = static_cast<std::uint16_t>(says.breaking | (characters << bn::epub::kBreakDroppedShift));
  block.style = StyleThat(says);
  block.pieces = std::move(pieces);
  return block;
}

TEST(ChapterPager, NarrowsTheLinesBesideADropCapAndKeepsThemTogether) {
  PagerFixture f;
  const std::string rest = "he " + WordsFrom(7, 900);
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words(rest)}), Paragraph("After.")});
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), 5U);
  // The pager requested its measures from the setting once: after the default
  // run and the style item that it stands under, and before the run after it.
  ASSERT_EQ(f.rules.capitals.size(), 1U);
  EXPECT_EQ(f.rules.capitals[0], "T");
  EXPECT_EQ(f.rules.capitalRuns[0].size, 3000);
  EXPECT_EQ(f.rules.capitalsAfterRuns[0], 2);
  EXPECT_EQ(f.rules.capitalsOutOfTurn, 0);
  EXPECT_EQ(f.pager.CapitalsDropped(), 1U);
  // Three lines stand beside it, 120 narrower than the block's other lines,
  // each kept with the one above, and the block's first line begins with the
  // capital's own character.
  EXPECT_EQ(lines[0].begin, 0U);
  EXPECT_GT(lines[0].end, 1U);
  bool wider = false;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string what = "line " + std::to_string(i);
    EXPECT_EQ(int{lines[i].beside}, i < 3 ? static_cast<int>(3 - i) : 0) << what;
    EXPECT_LE(lines[i].width, i < 3 ? 1080U : 1200U) << what;
    EXPECT_EQ(lines[i].height, 20) << what;
    if (i > 0) {
      EXPECT_EQ(lines[i].Is(bn::layout::kLineKept), i < 3) << what;
      EXPECT_GE(lines[i].begin, lines[i - 1].end) << what;
    }
    wider = wider || lines[i].width > 1080U;
  }
  EXPECT_TRUE(wider) << "no line below the capital is wider than those beside it may be";
  // The rest of the text is on them as the setter lays it out by itself, in
  // lines of that width.
  const Lines all = f.ByHand();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    ExpectSameLine(lines[i], all[i], "line " + std::to_string(i));
  }
  // The block after begins below it like any other.
  EXPECT_EQ(int{f.LinesOf(1)[0].beside}, 0);
  EXPECT_FALSE(f.LinesOf(1)[0].Is(bn::layout::kLineKept));
}

TEST(ChapterPager, IndentsTheLinesBesideADropCapFromWhereTheCapitalEnds) {
  PagerFixture f;
  Says says;
  says.breaking = bn::epub::kBreakSpaceAsWritten;
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words("  he\n    ab\ncd\n  ef")}, says)});
  const Lines lines = f.LinesOf(0);
  ASSERT_EQ(lines.size(), 4U);
  EXPECT_EQ(f.pager.CapitalsDropped(), 1U);
  // The spaces between the capital and the first word indent the first line
  // from the capital.
  const std::array<std::uint16_t, 4> want = {36, 72, 0, 36};
  for (std::size_t i = 0; i < want.size(); ++i) {
    EXPECT_EQ(lines[i].indent, want[i]) << i;
    EXPECT_EQ(int{lines[i].beside}, i < 3 ? static_cast<int>(3 - i) : 0) << i;
  }
  EXPECT_EQ(lines[0].begin, 0U);
  EXPECT_EQ(lines[0].width, 72U);
}

TEST(ChapterPager, LaysOutTheFirstLineBesideADropCapWithoutItsIndent) {
  PagerFixture f;
  const std::string rest = "he " + WordsFrom(7, 900);
  // A first line indented by 200, which the lines beside the capital do not
  // keep: each is as wide as the block's later lines minus the capital, 1,080.
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words(rest)}, {.indent = 200})});
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), 5U);
  EXPECT_EQ(int{lines[0].beside}, 3);
  EXPECT_GT(lines[0].width, 1080U - 200U);
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_LE(lines[i].width, 1080U) << i;
  }
  const Lines all = f.ByHand();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    ExpectSameLine(lines[i], all[i], "line " + std::to_string(i));
  }
}

TEST(ChapterPager, MakesABlockWithFewerLinesThanItsCapitalStandsBesideAsHighAsTheCapital) {
  PagerFixture f;
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words("he end.")}), Paragraph("After."),
           // Nothing but the capital.
           Dropping(1, {Sized(3000), Words("A")}),
           // Two lines, and a capital of four bytes beside four.
           Dropping(2, {Sized(4000), Words("\xE2\x80\x9CO"), InStyle(0),
                        Words("ne and another and another and another row")}),
           Paragraph("Last.")});
  const Lines one = f.LinesOf(0);
  ASSERT_EQ(one.size(), 1U);
  EXPECT_EQ(one[0].begin, 0U);
  EXPECT_EQ(one[0].end, 8U);
  EXPECT_EQ(one[0].width, 216U);  // "he end." in the made-up face, without the capital.
  EXPECT_EQ(one[0].height, 60);
  EXPECT_EQ(int{one[0].beside}, 3);
  EXPECT_TRUE(one[0].Is(bn::layout::kLineLast));

  const Lines alone = f.LinesOf(2);
  ASSERT_EQ(alone.size(), 1U);
  EXPECT_EQ(alone[0].begin, 0U);
  EXPECT_EQ(alone[0].end, 1U);
  EXPECT_EQ(alone[0].width, 0U);
  EXPECT_EQ(alone[0].height, 60);
  EXPECT_EQ(int{alone[0].beside}, 3);

  const Lines two = f.LinesOf(3);
  ASSERT_EQ(two.size(), 2U);
  EXPECT_EQ(two[0].height, 20);
  EXPECT_EQ(int{two[0].beside}, 4);
  EXPECT_EQ(two[1].height, 60);
  EXPECT_EQ(int{two[1].beside}, 3);
  EXPECT_TRUE(two[1].Is(bn::layout::kLineKept));
  EXPECT_EQ(two[1].begin, two[0].end + 1);

  // And on a page each block begins below the capital of the one before.
  const PagerFixture::Got page = f.Down({0, 0});
  ASSERT_EQ(page.lines.size(), 6U);
  const std::array<std::uint32_t, 6> tops = {0, 60, 80, 140, 160, 220};
  for (std::size_t i = 0; i < tops.size(); ++i) {
    EXPECT_EQ(page.lines[i].top, tops.at(i)) << i;
  }
  EXPECT_EQ(page.page.height, 240U);
}

TEST(ChapterPager, LeavesACapitalInItsLineWhereItIsNotDropped) {
  PagerFixture f;
  f.rules.droppedWidth = 280;  // And 20 for the capital's one byte: 300.
  const std::string rest = "he " + WordsFrom(9, 600);
  const std::vector<Piece> pieces = {Sized(1500, 1), Words("T"), InStyle(0), Words(rest)};
  const std::vector<Piece> large = {Sized(3000, 1), Words("T"), InStyle(0), Words(rest)};
  TestBlock plain;
  plain.pieces = pieces;
  TestBlock narrow;
  narrow.style = StyleThat({.left = 950});
  narrow.pieces = large;
  // The setting reports that the first capital stands beside no line, and the
  // third is as wide as its block's lines, which are 300. The pager lays out
  // each block as it lays out the block after it, which has no capital.
  f.Write({Dropping(1, pieces), plain, Dropping(1, large, {.left = 950}), narrow});
  for (const std::uint32_t block : {0U, 2U}) {
    const Lines with = f.LinesOf(block);
    const Lines without = f.LinesOf(block + 1);
    ASSERT_EQ(with.size(), without.size()) << block;
    ASSERT_GT(with.size(), 3U) << block;
    for (std::size_t i = 0; i < with.size(); ++i) {
      const std::string what = "block " + std::to_string(block) + ", line " + std::to_string(i);
      EXPECT_EQ(with[i].begin, without[i].begin) << what;
      EXPECT_EQ(with[i].end, without[i].end) << what;
      EXPECT_EQ(with[i].width, without[i].width) << what;
      EXPECT_EQ(with[i].height, without[i].height) << what;
      EXPECT_EQ(with[i].spaces, without[i].spaces) << what;
      EXPECT_EQ(with[i].Is(bn::layout::kLineKept), without[i].Is(bn::layout::kLineKept)) << what;
      EXPECT_EQ(int{with[i].beside}, 0) << what;
    }
    // The first line has the capital on it, as wide as its own style makes it.
    EXPECT_EQ(with[0].begin, 0U);
  }
  EXPECT_EQ(f.rules.capitals, (std::vector<std::string>{"T", "T"}));
  EXPECT_EQ(f.pager.CapitalsDropped(), 0U);
}

TEST(ChapterPager, DropsAPictureThatComesBeforeAnyCharacterOfABlockThatBeginsWithADropCap) {
  PagerFixture f;
  const std::string rest = "LICE " + WordsFrom(7, 900);
  // The tests' rules drop picture 3, which is 60 wide and 300 high, beside
  // three lines that are 160 narrower.
  f.Write({Dropping(1, {Picture(3), Words(rest)}), Paragraph("After.")}, {{3, {60, 300}}});
  f.rules.runsAsked = 0;
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), 5U);
  // The pager asked the setting about the picture once, after the block's
  // default run and before any other, and about no letter and no picture's
  // height.
  EXPECT_EQ(f.rules.droppedPicturesAsked, 1);
  ASSERT_EQ(f.rules.capitalsAfterRuns.size(), 1U);
  EXPECT_EQ(f.rules.capitalsAfterRuns[0], 1);
  EXPECT_TRUE(f.rules.capitals.empty());
  EXPECT_EQ(f.rules.picturesAsked, 0);
  EXPECT_EQ(f.rules.capitalsOutOfTurn, 0);
  EXPECT_EQ(f.pager.CapitalsDropped(), 1U);
  // The block's first line begins with the picture, which is one character.
  EXPECT_EQ(lines[0].begin, 0U);
  EXPECT_GT(lines[0].end, 1U);
  bool wider = false;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string what = "line " + std::to_string(i);
    EXPECT_EQ(int{lines[i].beside}, i < 3 ? static_cast<int>(3 - i) : 0) << what;
    EXPECT_LE(lines[i].width, i < 3 ? 1040U : 1200U) << what;
    EXPECT_EQ(lines[i].height, 20) << what;
    if (i > 0) {
      EXPECT_EQ(lines[i].Is(bn::layout::kLineKept), i < 3) << what;
    }
    wider = wider || lines[i].width > 1040U;
  }
  EXPECT_TRUE(wider) << "no line below the picture is wider than those beside it may be";
  // The text after the picture is on them as the setter lays it out by itself:
  // the picture is not in the first line's width.
  const Lines all = f.ByHand();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    ExpectSameLine(lines[i], all[i], "line " + std::to_string(i));
  }
  EXPECT_EQ(int{f.LinesOf(1)[0].beside}, 0);
}

TEST(ChapterPager, DropsAPictureUnderAStyleItemAndInABlockThatIsAPicture) {
  PagerFixture f;
  const std::string rest = "LICE " + WordsFrom(7, 400);
  TestBlock picture = Dropping(1, {Picture(3), Words(rest)});
  picture.kind = SegmentBlockKind::kPicture;
  f.Write({Dropping(1, {Sized(3000), Picture(3), InStyle(0), Words(rest)}), picture}, {{3, {60, 200}}});
  for (const std::uint32_t block : {0U, 1U}) {
    const Lines lines = f.LinesOf(block);
    ASSERT_GT(lines.size(), 3U) << block;
    EXPECT_EQ(int{lines[0].beside}, 2) << block;
    EXPECT_EQ(int{lines[1].beside}, 1) << block;
    EXPECT_EQ(int{lines[2].beside}, 0) << block;
    // The lines of a block that is a picture are as high as text where the
    // picture is dropped.
    EXPECT_EQ(lines[0].height, 20) << block;
  }
  EXPECT_EQ(f.rules.droppedPicturesAsked, 2);
  EXPECT_EQ(f.rules.picturesAsked, 0);
  EXPECT_TRUE(f.rules.capitals.empty());
  EXPECT_EQ(f.pager.CapitalsDropped(), 2U);
}

TEST(ChapterPager, LaysOutAPictureThatIsNotDroppedAsAnyOtherPicture) {
  PagerFixture f;
  const std::string rest = "LICE " + WordsFrom(9, 600);
  // The tests' rules drop no picture under 100 high, and none of no size. One
  // that is 1,100 wide would leave the lines beside it no width.
  const auto block = [&rest](std::uint16_t number, bool dropping, SegmentBlockKind kind) {
    TestBlock made = dropping ? Dropping(1, {Picture(number), Words(rest)}) : TestBlock{};
    if (!dropping) {
      made.pieces = {Picture(number), Words(rest)};
    }
    made.kind = kind;
    return made;
  };
  const SegmentBlockKind paragraph = SegmentBlockKind::kParagraph;
  const SegmentBlockKind picture = SegmentBlockKind::kPicture;
  f.Write({block(3, true, paragraph), block(3, false, paragraph), block(4, true, paragraph), block(4, false, paragraph),
           block(5, true, paragraph), block(5, false, paragraph), block(5, true, picture), block(5, false, picture)},
          {{3, {60, 90}}, {5, {1100, 300}}});
  for (const std::uint32_t first : {0U, 2U, 4U, 6U}) {
    const Lines with = f.LinesOf(first);
    const Lines without = f.LinesOf(first + 1);
    ASSERT_EQ(with.size(), without.size()) << first;
    ASSERT_GT(with.size(), 3U) << first;
    for (std::size_t i = 0; i < with.size(); ++i) {
      const std::string what = "block " + std::to_string(first) + ", line " + std::to_string(i);
      EXPECT_EQ(with[i].begin, without[i].begin) << what;
      EXPECT_EQ(with[i].end, without[i].end) << what;
      EXPECT_EQ(with[i].width, without[i].width) << what;
      EXPECT_EQ(with[i].height, without[i].height) << what;
      EXPECT_EQ(with[i].Is(bn::layout::kLineKept), without[i].Is(bn::layout::kLineKept)) << what;
      EXPECT_EQ(int{with[i].beside}, 0) << what;
    }
  }
  // In a block that is a picture, the lines are as high as the picture; in a
  // paragraph, a picture that is not dropped and is large enough stands on a
  // line of its own, as high as itself, and one of no size stays in a line of
  // text.
  EXPECT_EQ(f.LinesOf(6)[0].height, 300);
  const Lines wide = f.LinesOf(4);
  EXPECT_EQ(wide[0].height, 300);
  EXPECT_TRUE(wide[0].Is(bn::layout::kLinePicture));
  // The pager asks about a picture only in a block whose record states a drop
  // cap.
  EXPECT_EQ(f.rules.droppedPicturesAsked, 6);
  EXPECT_EQ(f.pager.CapitalsDropped(), 0U);
  EXPECT_EQ(f.LinesOf(1)[0].height, 90);
  const Lines unknown = f.LinesOf(3);
  EXPECT_EQ(unknown[0].height, 20);
  EXPECT_FALSE(unknown[0].Is(bn::layout::kLinePicture));
}

TEST(ChapterPager, LeavesALargeInlinePictureInItsLineInABlockWithADropCap) {
  PagerFixture f;
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words("he start "), Picture(1), Words(" and the end.")})},
          {{1, {300, 200}}});
  const Lines lines = f.LinesOf(0);
  ASSERT_FALSE(lines.empty());
  EXPECT_EQ(int{lines[0].beside}, 3);
  EXPECT_TRUE(std::ranges::none_of(lines, [](const ChapterLine& line) { return line.Is(bn::layout::kLinePicture); }));
  // The setting measures it in its line, as the reference does.
  EXPECT_GT(f.rules.inlinesAsked, 0);
  const Lines hand = LinesByHand(f.chapter, f.sizes, f.rules);
  ASSERT_EQ(hand.size(), lines.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    EXPECT_EQ(lines[i].width, hand[i].width) << "line " << i;
    EXPECT_EQ(lines[i].end, hand[i].end) << "line " << i;
  }
}

TEST(ChapterPager, LeavesAPictureThatComesAfterACharacterInItsLine) {
  PagerFixture f;
  f.Write({Dropping(1, {Words("T"), Picture(3), Words("he " + WordsFrom(9, 300))}),
           Dropping(2, {Sized(3000), Words("A"), Picture(3), Words("nd " + WordsFrom(9, 300))})},
          {{3, {60, 300}}});
  EXPECT_FALSE(f.LinesOf(0).empty());
  EXPECT_FALSE(f.LinesOf(1).empty());
  // The letter is the capital, and the pager does not ask about the picture.
  EXPECT_EQ(f.rules.capitals, (std::vector<std::string>{"T", "A"}));
  EXPECT_EQ(f.rules.droppedPicturesAsked, 0);
}

TEST(ChapterPager, GathersABlocksFirstCharactersAsItsCapitalInAnyItemsTheyArriveIn) {
  PagerFixture f;
  Piece link;
  link.what = Piece::What::kLink;
  link.text = "to";
  Piece linkEnd;
  linkEnd.what = Piece::What::kLinkEnd;
  TestBlock rule = Dropping(1, {});
  rule.kind = SegmentBlockKind::kRule;
  f.Write({
      // A quotation mark and a letter, of four bytes.
      Dropping(2, {Sized(3000), Words("\xE2\x80\x9CT"), InStyle(0), Words("he one.")}),
      // The record states three, and the style changes after two.
      Dropping(3, {Sized(2000, 2), Words("\xC2\xABT"), InStyle(0), Words("he two.")}),
      // No style item of its own: the first character of the text.
      Dropping(1, {Words("Then three.")}),
      // In two pieces of text.
      Dropping(2, {Words("A"), Words("b four.")}),
      // A picture first, whose size the chapter does not record: no capital.
      Dropping(1, {Picture(3), Words("five.")}),
      // A picture after one character of two.
      Dropping(2, {Words("S"), Picture(3), Words("ix.")}),
      // Nothing in the block.
      rule,
      // Inside a link.
      Dropping(1, {link, Words("S"), linkEnd, Words("even.")}),
      // Two style items before it: the later is the one it stands under.
      Dropping(1, {InStyle(1), Sized(2500), Words("\xC3\x89ight.")}),
      // The block ends before there are three.
      Dropping(3, {Words("N")}),
      // A byte that indicates a continuation byte follows it, where none does.
      Dropping(1, {Words("\xC3"
                         "bc.")}),
  });
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    EXPECT_FALSE(f.LinesOf(block).empty()) << block;
  }
  EXPECT_EQ(f.rules.capitals,
            (std::vector<std::string>{"\xE2\x80\x9CT", "\xC2\xABT", "T", "Ab", "S", "S", "\xC3\x89", "N", "\xC3"}));
  std::vector<int> sizes;
  sizes.reserve(f.rules.capitalRuns.size());
  for (const RunStyle& run : f.rules.capitalRuns) {
    sizes.push_back(run.size);
  }
  EXPECT_EQ(sizes, (std::vector<int>{3000, 2000, 1000, 1000, 1000, 1000, 2500, 1000, 1000}));
  EXPECT_EQ(f.rules.capitalRuns[1].bits, 2);
  EXPECT_EQ(f.rules.capitalsOutOfTurn, 0);
  EXPECT_EQ(f.rules.runsOutOfTurn, 0);
  // The capitals that were dropped, and those left in their lines, produce
  // the lines that the chapter has by hand.
  const Lines all = f.ByHand();
  std::size_t at = 0;
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    for (const ChapterLine& line : f.LinesOf(block)) {
      ASSERT_LT(at, all.size());
      ExpectSameLine(line, all[at], "block " + std::to_string(block));
      ++at;
    }
  }
  EXPECT_EQ(at, all.size());
}

TEST(ChapterPager, KeepsTheLinesBesideACapitalOnOnePage) {
  PagerFixture f;
  f.pageHeight = 100;
  // Four lines of 20, and then a block whose first three stand beside its
  // capital: the page has room for one of them, and takes none.
  f.Write({Paragraph("One."), Paragraph("Two."), Paragraph("Three."), Paragraph("Four."),
           Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words("he " + WordsFrom(13, 700))})});
  const Lines five = f.LinesOf(4);
  ASSERT_GT(five.size(), 5U);
  const PagerFixture::Got first = f.Down({0, 0});
  EXPECT_EQ(first.page.lines, 4U);
  EXPECT_EQ(first.page.next, (ChapterPlace{4, 0}));
  const PagerFixture::Got second = f.Down({4, 0});
  ASSERT_EQ(second.page.lines, 5U);
  EXPECT_EQ(int{second.lines[0].beside}, 3);
  EXPECT_EQ(int{second.lines[2].beside}, 1);
  EXPECT_EQ(int{second.lines[3].beside}, 0);
  // Filled up from below them, a page holds all three or none: with room
  // for the three and two lines more, it begins two blocks above.
  const PagerFixture::Got above = f.Up(five[3].Place());
  EXPECT_EQ(above.page.first, (ChapterPlace{2, 0}));
  EXPECT_EQ(above.page.lines, 5U);
  // And with room above for only two of them, it begins below them all.
  const PagerFixture::Got below = f.Up(five[7].Place());
  EXPECT_EQ(below.page.first, five[3].Place());
  // A chapter opened at the capital's third line shows the page that begins
  // with its first.
  const PagerFixture::Got about = f.About({4, five[2].begin + 1});
  EXPECT_EQ(about.page.first, (ChapterPlace{4, 0}));
}

TEST(ChapterPager, CountsALineThatTheTextEndsAmongTheLinesBesideACapital) {
  PagerFixture f;
  // Words all one width: four letters and the space before them are 162,
  // so lines 1,080 wide hold six of them and lines 1,200 wide seven.
  std::string even;
  for (int i = 0; i < 60; ++i) {
    even += i == 0 ? "abcd" : " abcd";
  }
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words("he\n" + even)})});
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), 5U);
  // The first line is the capital and the two letters after it, ending at a
  // forced line end. The two lines after it are still beside the capital, and
  // narrower, and the fourth is not.
  EXPECT_EQ(lines[0].begin, 0U);
  EXPECT_EQ(lines[0].end, 3U);
  EXPECT_EQ(lines[0].width, 72U);
  EXPECT_TRUE(lines[0].Is(bn::layout::kLineLast));
  const std::array<std::uint32_t, 5> widths = {72, 954, 954, 1116, 1116};
  const std::array<int, 5> beside = {3, 2, 1, 0, 0};
  for (std::size_t i = 0; i < widths.size(); ++i) {
    EXPECT_EQ(lines[i].width, widths.at(i)) << i;
    EXPECT_EQ(int{lines[i].beside}, beside.at(i)) << i;
  }
  EXPECT_EQ(lines[1].begin, 4U);
}

TEST(ChapterPager, EndsInAStatusWhereTheSetterRejectsABlockThatHasACapital) {
  PagerFixture f;
  // The pager begins laying out such a block once it knows the capital: where
  // the block's text contains all of it, at a style item, at a picture, and at
  // the block's end.
  f.Write({Dropping(1, {Sized(3000), Words("The first.")}),
           Dropping(2, {Sized(3000), Words("T"), InStyle(0), Words("he second.")}),
           Dropping(2, {Sized(3000), Words("T"), Picture(3), Words("he third.")}),
           Dropping(3, {Sized(3000), Words("T")})});
  f.rules.badWidths = true;
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    Gathered gathered;
    ASSERT_EQ(f.pager.BeginLines(block, gathered, f.pageHeight), PagerStatus::kOk) << block;
    EXPECT_EQ(f.Run(), PagerStatus::kSetFailed) << block;
    EXPECT_EQ(f.pager.SetterStatus(), ParagraphStatus::kBadWidths) << block;
    EXPECT_TRUE(gathered.lines.empty()) << block;
  }
  // And the pager goes on from there.
  f.rules.badWidths = false;
  EXPECT_EQ(f.Down({0, 0}).page.lines, 4U);
  EXPECT_EQ(f.pager.CapitalsDropped(), 4U);
}

TEST(ChapterPager, AddsNoLineOfABlockThatCouldNotBeReadToTheNextBlock) {
  PagerFixture f;
  // A capital beside eight lines of a word with nowhere to end a line, in
  // pieces of sixty bytes with a style item after each. Such a word fills the
  // breaker's nodes, so the breaker emits its lines a few at a time, and the
  // pager is holding back one of the lines beside the capital when an item
  // further on cannot be read.
  std::vector<Piece> pieces = {Sized(8000), Words("T"), InStyle(0)};
  for (std::uint16_t i = 0; i < 10; ++i) {
    pieces.push_back(Words(std::string(60, 'a')));
    pieces.push_back(InStyle(i % 2U));
  }
  f.Write({Dropping(1, pieces), Paragraph("After.")});
  const Lines all = f.ByHand();
  ASSERT_GT(all.size(), 12U);
  const std::expected<BundleChapter, BundleStatus> record = f.bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  FakeStorage::Bytes& bytes = f.storage.entries.at(kPath).data;
  const FakeStorage::Bytes sound = bytes;
  const auto open = [&f, &record] {
    f.file.Close();
    ASSERT_EQ(f.file.Open(f.storage, kPath, OpenMode::kUpdate), StorageStatus::kOk);
    ASSERT_EQ(f.reader.Open(f.file, *record), SegmentStatus::kOk);
    f.pager.Forget();
  };
  int failed = 0;
  for (std::size_t at = 0; at < 800 && at < record->directoryOffset; ++at) {
    // The top bit of a byte of the block changed: where that is an item's
    // length, the item is longer than any may be, and the block's lines
    // end there.
    bytes = sound;
    bytes[record->segmentOffset + at] = static_cast<std::uint8_t>(bytes[record->segmentOffset + at] ^ 0x80U);
    open();
    Gathered gathered;
    const PagerStatus begun = f.pager.BeginLines(0, gathered, f.pageHeight);
    const PagerStatus status = begun == PagerStatus::kOk ? f.Run() : begun;
    failed += status != PagerStatus::kOk ? 1 : 0;
    // With the chapter restored, the block after has its own line and no other.
    bytes = sound;
    open();
    const Lines after = f.LinesOf(1);
    ASSERT_EQ(after.size(), 1U) << at;
    ExpectSameLine(after[0], all.back(), "after a change at " + std::to_string(at));
  }
  EXPECT_GT(failed, 20);
}

TEST(ChapterPager, HasNoMoreLinesBesideACapitalThanTheBreakerHasWidthsFor) {
  PagerFixture f;
  f.Write({Dropping(2, {Sized(9000), Words("\xE2\x80\x9CT"), InStyle(0), Words("he " + WordsFrom(17, 2500))})});
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), ChapterPager::kMostBeside + 2);
  for (std::size_t i = 0; i < lines.size(); ++i) {
    EXPECT_EQ(int{lines[i].beside}, i < ChapterPager::kMostBeside ? static_cast<int>(ChapterPager::kMostBeside - i) : 0)
        << i;
  }
  // A place among the capital's own characters is in the block's first
  // line.
  const PagerFixture::Got page = f.Down({0, 3});
  EXPECT_EQ(page.page.first, (ChapterPlace{0, 0}));
  EXPECT_EQ(page.lines[0].begin, 0U);
  EXPECT_GT(page.lines[0].end, 4U);
}

// ---- When things go wrong ----

TEST(ChapterPager, EndsInAStatusWhereverStorageFails) {
  PagerFixture f;
  f.pageHeight = 200;
  f.Write(MadeUpChapter(41, 24));
  const Lines all = f.ByHand();
  const ChapterPlace middle = all[all.size() / 2].Place();
  // How many reads each piece of work makes, and then the same work with
  // storage failing from each of those reads on.
  const auto work = [&f, middle](int which) {
    f.pager.Forget();
    return which == 0 ? f.Down(middle) : which == 1 ? f.Up(middle) : f.About(middle);
  };
  for (int which = 0; which < 3; ++which) {
    // The file's own buffer may hold what is wanted: it is emptied by
    // reading from somewhere else first.
    std::size_t before = f.storage.reads.size();
    const PagerFixture::Got whole = work(which);
    ASSERT_EQ(whole.status, PagerStatus::kOk);
    const std::size_t reads = f.storage.reads.size() - before;
    ASSERT_GE(reads, 2U) << which;
    for (std::size_t failAt = 0; failAt < reads; ++failAt) {
      f.pager.Forget();
      const PagerStatus begun = which == 0   ? f.pager.BeginDown(middle, f.pageHeight)
                                : which == 1 ? f.pager.BeginUp(middle, f.pageHeight)
                                             : f.pager.BeginAbout(middle, f.pageHeight);
      ASSERT_EQ(begun, PagerStatus::kOk);
      before = f.storage.reads.size();
      PagerStatus status = PagerStatus::kOk;
      for (bool more = true; more;) {
        f.storage.failReads = f.storage.reads.size() - before >= failAt;
        more = f.pager.Step();
        status = f.pager.Status();
      }
      f.storage.failReads = false;
      ASSERT_EQ(f.file.Reopen(f.storage, kPath), StorageStatus::kOk);
      if (status == PagerStatus::kOk) {
        continue;  // What it wanted from there on was in the file's buffer.
      }
      EXPECT_EQ(status, PagerStatus::kReadFailed) << which << " at read " << failAt;
      EXPECT_EQ(f.pager.ReaderStatus(), SegmentStatus::kStoreFailed);
      // And it works again once storage does and the file is opened again.
      const PagerFixture::Got again = work(which);
      EXPECT_EQ(again.status, PagerStatus::kOk);
      EXPECT_EQ(again.page.first, whole.page.first);
      EXPECT_EQ(again.page.lines, whole.page.lines);
    }
  }
}

TEST(ChapterPager, EndsInAStatusForAnyBytesInAChapter) {
  PagerFixture f;
  f.pageHeight = 150;
  f.Write(MadeUpChapter(51, 12));
  const std::expected<BundleChapter, BundleStatus> record = f.bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  FakeStorage::Bytes& bytes = f.storage.entries.at(kPath).data;
  const FakeStorage::Bytes sound = bytes;
  Dice dice(77);
  int found = 0;
  for (int trial = 0; trial < 60; ++trial) {
    bytes = sound;
    // A bit changed somewhere before the directory, which is left as it
    // was so that the chapter still opens.
    const std::size_t at = record->segmentOffset + dice.Below(record->directoryOffset);
    const auto change = static_cast<std::uint8_t>(1U << dice.Below(8));
    bytes[at] = static_cast<std::uint8_t>(bytes[at] ^ change);
    f.file.Close();
    ASSERT_EQ(f.file.Open(f.storage, kPath, OpenMode::kUpdate), StorageStatus::kOk);
    ASSERT_EQ(f.reader.Open(f.file, *record), SegmentStatus::kOk);
    f.pager.Forget();
    const std::uint32_t block = dice.Below(12);
    const ChapterPlace place{.block = block, .into = dice.Below(200)};
    const std::uint32_t which = dice.Below(3);
    const PagerFixture::Got got = which == 0 ? f.Down(place) : which == 1 ? f.Up(place) : f.About(place);
    if (got.status != PagerStatus::kOk) {
      EXPECT_EQ(got.status, PagerStatus::kReadFailed);
      EXPECT_NE(f.pager.ReaderStatus(), SegmentStatus::kOk);
    }
    // A page may not read the block that the bit is in, or may not read it to
    // its end. Reading every block whole finds a bit changed in any block.
    bool failed = got.status != PagerStatus::kOk;
    for (std::uint32_t each = 0; each < 12; ++each) {
      Gathered gathered;
      const PagerStatus begun = f.pager.BeginLines(each, gathered, f.pageHeight);
      const PagerStatus status = begun == PagerStatus::kOk ? f.Run() : begun;
      EXPECT_TRUE(status == PagerStatus::kOk || status == PagerStatus::kReadFailed);
      failed = failed || status != PagerStatus::kOk;
    }
    found += failed ? 1 : 0;
  }
  EXPECT_EQ(found, 60);
}

TEST(ChapterPager, RejectsWorkThatCannotBeDoneAndEndsWorkThatFailsOrIsGivenUp) {
  PagerFixture f;
  f.pageHeight = 100;
  f.Write({Paragraph(WordsFrom(2, 2000)), Paragraph("Two.")});
  Gathered sink;
  // A page of no height, and a block that the chapter does not have.
  EXPECT_EQ(f.pager.BeginDown({0, 0}, 0), PagerStatus::kBadHeight);
  EXPECT_EQ(f.pager.BeginUp({1, 0}, 0), PagerStatus::kBadHeight);
  EXPECT_EQ(f.pager.BeginAbout({0, 0}, 0), PagerStatus::kBadHeight);
  EXPECT_EQ(f.pager.BeginAbout({2, 0}, 100), PagerStatus::kNoSuchBlock);
  EXPECT_EQ(f.pager.BeginLines(2, sink, f.pageHeight), PagerStatus::kNoSuchBlock);
  EXPECT_EQ(f.pager.Status(), PagerStatus::kNoSuchBlock);
  EXPECT_FALSE(f.pager.Step());
  EXPECT_EQ(f.pager.Status(), PagerStatus::kNoSuchBlock);

  // Another piece of work while one is under way: the pager rejects it, and the
  // piece under way continues unchanged.
  ASSERT_EQ(f.pager.BeginDown({0, 0}, 100), PagerStatus::kOk);
  ASSERT_TRUE(f.pager.Step());
  ASSERT_TRUE(f.pager.Step());
  EXPECT_EQ(f.pager.BeginUp({1, 0}, 100), PagerStatus::kMisused);
  EXPECT_EQ(f.pager.BeginLines(0, sink, f.pageHeight), PagerStatus::kMisused);
  EXPECT_EQ(f.Run(), PagerStatus::kOk);
  EXPECT_EQ(f.pager.Page().lines, 5U);
  EXPECT_TRUE(sink.lines.empty());
  // With no work under way, GiveUp() changes nothing.
  f.pager.GiveUp();
  EXPECT_EQ(f.pager.Status(), PagerStatus::kOk);
  EXPECT_EQ(f.pager.Page().lines, 5U);

  // Work given up partway ends with kGivenUp. The caller may then begin
  // another piece of work, which produces the same result as with nothing given
  // up before it.
  ASSERT_EQ(f.pager.BeginDown({1, 0}, 100), PagerStatus::kOk);
  ASSERT_TRUE(f.pager.Step());
  ASSERT_TRUE(f.pager.Step());
  f.pager.GiveUp();
  EXPECT_EQ(f.pager.Status(), PagerStatus::kGivenUp);
  EXPECT_FALSE(f.pager.Step());
  EXPECT_EQ(f.pager.Status(), PagerStatus::kGivenUp);
  EXPECT_EQ(f.Down({0, 0}).page.lines, 5U);
  // Also where the segment reader was looking a block up for it, in the index.
  for (int steps = 0; steps < 2; ++steps) {
    f.pager.Forget();
    ASSERT_EQ(f.pager.BeginDown({1, 0}, 100), PagerStatus::kOk);
    for (int step = 0; step < steps; ++step) {
      ASSERT_TRUE(f.pager.Step());
    }
    f.pager.GiveUp();
    EXPECT_EQ(f.Down({0, 0}).page.lines, 5U) << "given up after " << steps << " steps";
  }

  // Lines that no setter will lay out.
  f.rules.badWidths = true;
  ASSERT_EQ(f.pager.BeginDown({0, 0}, 100), PagerStatus::kOk);
  EXPECT_EQ(f.Run(), PagerStatus::kSetFailed);
  EXPECT_EQ(f.pager.SetterStatus(), ParagraphStatus::kBadWidths);
  f.rules.badWidths = false;
  EXPECT_EQ(f.Down({0, 0}).page.lines, 5U);

  // A segment reader with no chapter open.
  f.reader.Close();
  EXPECT_EQ(f.pager.BeginDown({0, 0}, 100), PagerStatus::kMisused);
  EXPECT_EQ(f.pager.BeginLines(0, sink, f.pageHeight), PagerStatus::kMisused);
}

TEST(ChapterPager, BeginsAnotherPageAfterGivingOneUpAtAnyStep) {
  // Far more blocks than the pager keeps places for, so it looks each page's
  // blocks up in the index.
  PagerFixture f;
  f.pageHeight = 200;
  Chapter chapter;
  for (int i = 0; i < 400; ++i) {
    chapter.push_back(Paragraph("A line of a few words."));
  }
  f.Write(chapter);
  const PagerFixture::Got want = f.Down({300, 0});
  ASSERT_EQ(want.status, PagerStatus::kOk);
  const auto begin = [&f](int work) {
    switch (work) {
      case 0:
        return f.pager.BeginDown({100, 0}, f.pageHeight);
      case 1:
        return f.pager.BeginUp({100, 0}, f.pageHeight);
      default:
        return f.pager.BeginAbout({100, 0}, f.pageHeight);
    }
  };
  for (int work = 0; work < 3; ++work) {
    SCOPED_TRACE(work);
    bool more = true;
    for (int steps = 0; more; ++steps) {
      ASSERT_LT(steps, 1000);
      f.pager.Forget();
      ASSERT_EQ(begin(work), PagerStatus::kOk);
      for (int step = 0; step < steps && more; ++step) {
        more = f.pager.Step();
      }
      f.pager.GiveUp();
      const PagerFixture::Got got = f.Down({300, 0});
      ASSERT_EQ(got.status, PagerStatus::kOk) << "after " << steps << " steps";
      ASSERT_EQ(got.page.first, want.page.first);
      ASSERT_EQ(got.page.next, want.page.next);
    }
  }
}

TEST(ChapterPager, RejectsTooFewRecordsAndTooFewEntries) {
  PagerFixture few(ChapterPager::kMinLines - 1);
  few.Write({Paragraph("One.")});
  Gathered sink;
  EXPECT_EQ(few.pager.BeginDown({0, 0}, 100), PagerStatus::kNoMemory);
  EXPECT_EQ(few.pager.BeginUp({0, 0}, 100), PagerStatus::kNoMemory);
  EXPECT_EQ(few.pager.BeginAbout({0, 0}, 100), PagerStatus::kNoMemory);
  EXPECT_EQ(few.pager.BeginLines(0, sink, few.pageHeight), PagerStatus::kNoMemory);
  EXPECT_FALSE(few.pager.Step());

  // The pager needs entries only to fill a page up.
  PagerFixture fewEntries(ChapterPager::kMinLines, PageFromBottom::kMinEntries - 1);
  fewEntries.Write({Paragraph("One."), Paragraph("Two.")});
  EXPECT_EQ(fewEntries.pager.BeginUp({1, 0}, 100), PagerStatus::kNoMemory);
  EXPECT_EQ(fewEntries.Down({0, 0}).page.lines, 2U);
  EXPECT_EQ(fewEntries.About({1, 0}).page.lines, 1U);
}

TEST(ChapterPager, MakesALineOfNoHeightOnePixelHigh) {
  PagerFixture f(16);
  f.rules.usualLineHeight = 0;
  f.pageHeight = 10;
  Chapter chapter;
  for (int i = 0; i < 60; ++i) {
    chapter.push_back(Paragraph("x"));
  }
  f.Write(chapter);
  const PagerFixture::Got page = f.Down({0, 0});
  EXPECT_EQ(page.page.lines, 10U);
  EXPECT_EQ(page.page.height, 10U);
  EXPECT_EQ(page.lines[9].height, 1);
  EXPECT_FALSE(page.page.cutShort);
}

TEST(PagerStatus, HasANameForEachStatus) {
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kOk), "ok");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kMisused), "misused");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kNoMemory), "no memory");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kBadHeight), "bad height");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kNoSuchBlock), "no such block");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kReadFailed), "read failed");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kSetFailed), "set failed");
  EXPECT_STREQ(bn::layout::PagerStatusName(PagerStatus::kGivenUp), "given up");
  EXPECT_STREQ(bn::layout::PagerStatusName(static_cast<PagerStatus>(200)), "unknown");
}

}  // namespace
