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

// ---- A chapter, as a test describes it ----

// An item of a block.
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
  // Whether its end records that the next block continues it
  // (epub::kEndCarriedOn).
  bool carriedOn = false;
};

using Chapter = std::vector<TestBlock>;
// The pictures whose sizes the chapter's directory records.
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

// Returns a style item that sets the size of the text after it, in thousandths
// of its block's size. The style of a drop cap is such an item.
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

// Some of the values that a block's style can specify, in whole pixels, which
// is the only unit that `Rules` reads.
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

// ---- A block's measures, by simple rules ----

// A setting with rules that the tests can compute by hand. It reads only the
// pixels of a block's lengths. A run's style number is its two lowest bits, and
// `hyphenator` breaks the words of a run in one of the chapter's languages.
//
// The number of lines beside a drop cap of letters is its run's size divided by
// the block's, if that is two or more. The drop cap is `droppedWidth` wide,
// plus 20 for each of its bytes. The number of lines beside a picture is its
// height divided by 100, and it is `droppedWidth` wide plus its own width. A
// picture whose size the chapter does not record is never a drop cap.
//
// The line of a large picture is as high as the picture's file, and the picture
// is too wide for a cell that is narrower than the file. Any other inline
// picture is as wide as its file, plus 10 for each step of its run's style, but
// no wider than its cell or than the lines beside a drop cap. If the chapter
// does not record its size, it is not drawn.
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

  std::uint32_t Uses() const noexcept override { return static_cast<std::uint32_t>(blocksAsked); }

  int width = 1200;  // The width of a page's text, in quarters of a pixel.
  std::uint16_t usualLineHeight = 20;
  std::uint16_t unknownPicture = 100;
  bn::layout::Hyphenator* hyphenator = nullptr;
  std::uint32_t hyphenPenalty = 0;
  std::uint16_t droppedWidth = 100;
  std::uint16_t columnGap = 20;
  std::uint16_t narrowestColumn = 100;
  std::uint16_t characterWidth = 0;  // 0 gives a table's columns the same width.
  bool badWidths = false;
  // Each drop cap of letters that the pager measured, the style item that
  // applies to it, and the number of runs measured before it.
  std::vector<std::string> capitals;
  std::vector<RunStyle> capitalRuns;
  std::vector<int> capitalsAfterRuns;
  int capitalsOutOfTurn = 0;
  int blocksAsked = 0;
  int runsAsked = 0;
  int picturesAsked = 0;
  int droppedPicturesAsked = 0;
  // The number of pictures that the pager measured in their lines of text, and,
  // for each, the style of the text around it and the width of its cell.
  int inlinesAsked = 0;
  std::vector<std::uint16_t> inlineRuns;
  std::vector<std::uint16_t> inlineRooms;
  // If every block of the chapter has this many characters, `blocksMisplaced`
  // counts the blocks measured with a wrong number of characters before them.
  std::uint32_t charactersABlock = 0;
  int blocksMisplaced = 0;
  // `runsOutOfTurn` counts the runs measured for a block other than the last
  // block measured.
  std::uint32_t lastBlockAsked = 0xFFFFFFFFU;
  int runsOutOfTurn = 0;
};

// Stores the lines that it receives.
class Gathered final : public ChapterLineSink {
 public:
  void OnChapterLine(const ChapterLine& line) noexcept override { lines.push_back(line); }
  std::vector<ChapterLine> lines;
};

// ---- Lines and pages, computed from the whole chapter ----

// The reference (tests/support/pager_reference.h) computes every line of a
// chapter without the pager, and each page from the heights of all the lines.

using Cells = bn::test::HandCells;
using Lines = std::vector<ChapterLine>;

// Converts a block to the reference's form: the characters in runs, one for
// each piece of text and each picture, the picture that comes before any
// character, the place where a drop cap must end at the latest, and the style
// item that applies to the drop cap. The reference ignores links.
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
      // An empty run makes the reference measure the style at the item, even if
      // no text follows.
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

// Returns every line of a chapter, as the reference computes them. A block in
// `cells` is as wide as its cell, and has no drop cap. `wide` receives each
// block in `cells` that holds a picture wider than its cell. `cut` receives
// each block whose lines are narrower than on the page and cut a word.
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

// ---- Random numbers, the same on every run ----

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

// Returns a random chapter of `blocks` blocks, with every property that affects
// the choice of a page. Each random number is drawn in its own statement,
// because compilers evaluate the arguments of a call in different orders.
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
      // A block has a maximum length. This leaves room for the extra bytes of
      // SomeWords(), a picture in each run, and a drop cap.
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
        // Cuts the words at a space if they do not fit in the block. The random
        // numbers drawn do not depend on this.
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
      // The record of one block in four states a drop cap of one to three
      // characters. Most of these blocks begin with such characters, beside
      // none to nine lines. The drop caps use no random numbers, so the rest of
      // the chapter is the same as without them.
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
          // The others begin with a picture: beside two lines, beside more
          // lines than the pager allows, too small for a drop cap, and of
          // unknown size.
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

// Returns the style of a block that continues a block of `style`, as the
// importer writes it: without the values that apply only to a paragraph's first
// block.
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

// Returns the chapter with some of its paragraphs split into two or three
// blocks at a space, as the importer splits a long paragraph. Each block after
// the first begins with the style of its text.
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
      // The spaces at which the block can be split: the piece that holds each,
      // and its offset there. Each has text of its piece before and after it.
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
          next.pieces.push_back(rest.pieces[p]);  // The style of the text.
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

// Returns `chapter` with half of its blocks keeping their white space as
// written, as a `pre` does. In those blocks, a line end with spaces and tabs
// after it follows some of the spaces, unless the block would become too long.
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

// ---- The rows and tables of cells ----

// Records in each block of a cell how many blocks back its row and its table
// begin, as the importer does. A row is the consecutive blocks of one row of
// the outermost table. A block of a table inside a cell belongs to the row
// around it: the previous row or, at a table's start, the next row. A block
// outside any cell ends the row and the table. A block after the table's first
// row also records the number of columns that the first row reaches, counting
// spans.
void MarkStarts(Chapter& chapter) {
  bool open = false;
  bool keyed = false;
  std::uint16_t table = 0;
  std::uint16_t row = 0;
  std::uint32_t rowFirst = 0;
  std::uint32_t tableFirst = 0;
  std::uint32_t firstRow = 0;  // The columns that the table's first row reaches so far.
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

// ---- A bundle that holds the chapter, and a pager for it ----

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

  // Writes the chapter into a new bundle, and opens it for reading. Calls
  // MarkStarts() unless `markStarts` is false.
  void Write(const Chapter& written, const Sizes& pictureSizes = {}) {
    chapter = written;
    if (markStarts) {
      MarkStarts(chapter);
    }
    sizes = pictureSizes;
    MakeBundle();
    ASSERT_EQ(writer.Begin(file, bundle.DataEnd()), SegmentStatus::kOk);
    // The only language that the runs of these chapters use.
    ASSERT_EQ(writer.Language("fr"), 1);
    std::uint32_t source = 0;
    for (const TestBlock& block : chapter) {
      source += 100;
      ASSERT_EQ(writer.BeginBlock(block.kind, block.kind == SegmentBlockKind::kHeading ? 2 : 0, block.style, source),
                SegmentStatus::kOk);
      for (const Piece& piece : block.pieces) {
        switch (piece.what) {
          case Piece::What::kText:
            // Splits the text at arbitrary character boundaries, because the
            // text of a document also arrives in pieces.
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

  // Ends the chapter, commits it, and opens it.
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

  // Runs the work to its end, and checks that each step stays within its
  // limits.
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

// Compares everything but `top`, which only a line on a page has.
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

// Checks that the page is the chapter's lines from `first` up to `end`, each at
// the height computed from the lines above it.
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

// Checks the page above a place. If the page's first line starts a page, the
// page must be filled down from that line. Otherwise it must be filled up to
// the place.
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

// ---- Table rows, computed from the whole chapter ----

// Returns how deeply a block is nested in tables: 0 outside tables, 1 in a cell
// of an outermost table, and 2 in any deeper table.
int DepthOf(const TestBlock& block) {
  if ((block.style.has & bn::epub::kBlockTable) == 0 || block.style.tableDepth == 0) {
    return 0;
  }
  return block.style.tableDepth == 1 ? 1 : 2;
}

// Returns whether a block records where its row and its table begin.
bool Marked(const TestBlock& block) {
  return DepthOf(block) != 0 && (std::uint32_t{block.style.has} & std::uint32_t{bn::epub::kBlockTableStart}) != 0;
}

struct HandRow {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
  std::uint32_t table = 0;  // The first block of its table.
  bool deeper = false;      // Whether a cell contains another table.
};

// Returns the rows of a chapter: the consecutive blocks that record the same
// first block of a row.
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

// Returns the number of columns of a table: the furthest column that a cell of
// its first row reaches, counting spans.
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

// The units of a chapter's pages, computed from the whole chapter. A unit is a
// line as the page chooser sees it: a line of text, or a row laid out side by
// side, which is as high as its highest cell. Each unit has its records, whose
// tops in a row are relative to the row.
struct ByHand {
  Lines units;
  std::vector<Lines> records;
  std::vector<std::uint32_t> lastBlocks;  // The last block of each unit.
  Lines all;                              // Every line, as the pager passes a block's lines to a sink.
  std::size_t wideRows = 0;               // The rows in order because of a picture wider than its cell.
  std::size_t cutRows = 0;                // The rows in order only because a cell cuts a word.

  // Returns the unit that holds a place.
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
  // The rows that can be laid out side by side as far as their blocks' records
  // show, and the position of each block.
  std::vector<bool> side(rows.size(), false);
  Cells cells;
  for (std::size_t r = 0; r < rows.size(); ++r) {
    const HandRow& row = rows[r];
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
      // The block's own margins are inside its cell. On a side that faces
      // another column, a margin is at most two gaps. Together, the margins
      // leave each column of the cell its least width.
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
  // Places the blocks of each cell one below another, and finds the height of
  // the highest cell. A row is laid out in order if it is higher than the page,
  // if it has more lines than there are records, if it has a picture wider than
  // its cell, or if a cell cuts a word.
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
    // A cell past the table's last column is in the last column.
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

// Checks that the page is the units from `first` up to `end`, each at the
// height computed from the units above it.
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
  // Checks that the chapter has kept lines, last lines, several lines that
  // start a page, and blocks of several lines.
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
  // The space is only above a block's first line.
  const Lines long4 = f.LinesOf(3);
  ASSERT_GT(long4.size(), 2U);
  EXPECT_EQ(long4[0].gap, 6);
  EXPECT_EQ(long4[1].gap, 0);
  // The first line of the chapter starts a page, so its space is on the page.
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

  // A page holds three lines. Blocks 1, 2, and 3 are kept together, so the
  // first page ends above all of them.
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

// Returns a block of `lines` lines on a page 1,200 wide. "abcd " is 162 wide,
// so a line holds seven words.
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

  // A page holds four lines. The first page ends with the first line of the
  // paragraph of two lines, and the second page begins with its last line.
  f.pageHeight = 80;
  PagerFixture::Got page = f.Down({0, 0});
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(page.page.next, two[1].Place());
  page = f.Down(two[1].Place());
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(page.page.next, four[3].Place());

  // A page filled up to that place, and a page for a chapter opened there, are
  // also full.
  page = f.Up(four[3].Place());
  EXPECT_EQ(page.page.first, two[1].Place());
  EXPECT_EQ(page.page.lines, 4U);
  EXPECT_EQ(f.About(two[1].Place()).page.first, two[1].Place());
  EXPECT_EQ(f.About(four[3].Place()).page.first, four[3].Place());
}

TEST(ChapterPager, KeepsAHeadingsLinesAndTheFirstTwoUnderItTogether) {
  // The first heading is a heading by its kind, and the second only because it
  // is kept with the next block.
  const BlockStyle withNext = StyleThat({.breaking = bn::epub::kBreakKeepWithNext});
  for (const SegmentBlockKind kind : {SegmentBlockKind::kHeading, SegmentBlockKind::kParagraph}) {
    SCOPED_TRACE(static_cast<int>(kind));
    PagerFixture f;
    f.Write({BlockOfLines(2), BlockOfLines(3, kind, withNext), BlockOfLines(4), BlockOfLines(2)});
    EXPECT_EQ(KeptLines(f, 1), (std::vector<bool>{false, true, true}));
    EXPECT_EQ(KeptLines(f, 2), (std::vector<bool>{true, true, false, false}));
    // Six lines fit, but the sixth would leave only one line under the heading.
    f.pageHeight = 120;
    PagerFixture::Got page = f.Down({0, 0});
    EXPECT_EQ(page.page.lines, 2U);
    EXPECT_EQ(page.page.next, (ChapterPlace{1, 0}));
    f.pageHeight = 140;
    page = f.Down({0, 0});
    EXPECT_EQ(page.page.lines, 7U);
    // A chapter opened at the heading's last line shows the whole heading.
    EXPECT_EQ(f.About(f.LinesOf(1)[2].Place()).page.first, (ChapterPlace{1, 0}));
  }
  // A heading that is not kept with the next block still keeps its own lines
  // together.
  PagerFixture alone;
  alone.Write({BlockOfLines(4, SegmentBlockKind::kHeading), BlockOfLines(2)});
  EXPECT_EQ(KeptLines(alone, 0), (std::vector<bool>{false, true, false, true}));
  EXPECT_EQ(KeptLines(alone, 1), (std::vector<bool>{false, false}));

  // If the heading continues in the next block, the last line of its first
  // block is not the heading's last line, even if a line feed ends it.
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
  EXPECT_EQ(f.LinesOf(0)[0].height, 333);  // The height of the file.
  EXPECT_EQ(f.LinesOf(1)[0].height, 55);   // The height that the document declares.
  EXPECT_EQ(f.LinesOf(2)[0].height, 100);  // The setting's height for a picture of unknown size.
  EXPECT_EQ(f.rules.picturesAsked, 3);
  // The picture sets the height only if it comes before any text, and only in a
  // block that is a picture.
  EXPECT_EQ(f.LinesOf(3)[0].height, 20);
  EXPECT_EQ(f.LinesOf(4)[0].height, 20);
  EXPECT_EQ(f.rules.picturesAsked, 3);
  // A style item before the picture is not text.
  EXPECT_EQ(f.LinesOf(5)[0].height, 333);
  // A picture at the start of a paragraph is an inline picture.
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
  EXPECT_EQ(lines[0].end, 7U);  // Three bytes, the picture, and three bytes.
  EXPECT_EQ(lines[0].spaces, 2);
  const std::uint32_t picture = MadeUpFace::CharacterWidth(ChapterPager::kPictureByte, 0);
  EXPECT_EQ(lines[0].width, (4U * 36U) + (2U * 18U) + picture);
  // A block that holds only a picture has one character.
  const Lines one = f.LinesOf(1);
  ASSERT_EQ(one.size(), 1U);
  EXPECT_EQ(one[0].end, 1U);
  EXPECT_EQ(one[0].width, picture);
}

// Returns a paragraph of these pieces.
TestBlock ParagraphOf(std::vector<Piece> pieces) {
  TestBlock block;
  block.pieces = std::move(pieces);
  return block;
}

TEST(ChapterPager, GivesALargeInlinePictureALineOfItsOwn) {
  PagerFixture f;
  // Picture 1 is large: it is 300 wide, more than ten times a book's text size.
  // Picture 7, 10 by 10, is small.
  f.Write({ParagraphOf({Words("Before the picture, "), Picture(1), Words(" and a caption after it.")}),
           ParagraphOf({Picture(1), Words(" A caption.")}), ParagraphOf({Words("Words, then"), Picture(1)}),
           ParagraphOf({Picture(1), Words("\nA caption")}), ParagraphOf({Picture(1), Picture(1)}),
           ParagraphOf({Words("word"), Picture(1), Words("word")}), ParagraphOf({Words("a "), Picture(7), Words(" b")}),
           ParagraphOf({Picture(1), Picture(7), Words(" after")})},
          {{1, {300, 200}}, {7, {10, 10}}});
  // A line's first and last characters, its height, whether it holds only a
  // picture, and whether it is marked as last.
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
  // Between words: the line above the picture ends there, without its space,
  // and is not justified. The caption begins a new line.
  EXPECT_EQ(seen(0),
            (std::vector<Seen>{{0, 19, 20, false, true}, {20, 21, 200, true, true}, {22, 45, 20, false, true}}));
  // At the start and at the end of a paragraph, there is no empty line around
  // the picture.
  EXPECT_EQ(seen(1), (std::vector<Seen>{{0, 1, 200, true, true}, {2, 12, 20, false, true}}));
  EXPECT_EQ(seen(2), (std::vector<Seen>{{0, 11, 20, false, true}, {11, 12, 200, true, true}}));
  // The picture is before a line feed, which itself ends the line, and before
  // another large picture.
  EXPECT_EQ(seen(3), (std::vector<Seen>{{0, 1, 200, true, true}, {2, 11, 20, false, true}}));
  EXPECT_EQ(seen(4), (std::vector<Seen>{{0, 1, 200, true, true}, {1, 2, 200, true, true}}));
  // The picture is inside a word, and divides it.
  EXPECT_EQ(seen(5), (std::vector<Seen>{{0, 4, 20, false, true}, {4, 5, 200, true, true}, {5, 9, 20, false, true}}));
  // A small picture stays in its line of text, even directly after a large
  // picture.
  EXPECT_EQ(seen(6), (std::vector<Seen>{{0, 5, 20, false, true}}));
  EXPECT_EQ(seen(7), (std::vector<Seen>{{0, 1, 200, true, true}, {1, 8, 20, false, true}}));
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
  // Seven words fill a line, as in BlockOfLines().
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
  // The chapter is long enough that the picture directory and the text are
  // never in the file buffer together. Reading the directory therefore costs
  // another read of the text.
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

  // The next chapter uses the same picture number for another file.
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
  // The ninth picture, the block's 44th character, is in the last line of text,
  // after the eighth picture's line.
  ASSERT_EQ(lines.size(), 17U);
  EXPECT_EQ(lines.back().begin, 40U);
  EXPECT_EQ(lines.back().end, 47U);
  EXPECT_EQ(lines.back().height, 20);
  EXPECT_FALSE(lines.back().Is(bn::layout::kLinePicture));
  // `Rules` makes the ninth picture 300 wide.
  EXPECT_EQ(lines.back().width, (4U * 36U) + (2U * 18U) + 300U);
}

TEST(ChapterPager, LaysOutASmallInlinePictureAsWideAsTheSettingReturnsForItsText) {
  PagerFixture f;
  // Picture 7, 10 by 10, is small, and the chapter records no size for picture
  // 2. `Rules` makes an inline picture as wide as its file, plus 10 for each
  // step of its run's style.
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
  // Two words of two letters, and the two spaces around the picture.
  constexpr std::uint32_t kWords = (4U * 36U) + (2U * 18U);
  f.rules.inlineRuns.clear();
  EXPECT_EQ(only(0).width, kWords + 10U);
  EXPECT_EQ(f.rules.inlineRuns, (std::vector<std::uint16_t>{0}));
  f.rules.inlineRuns.clear();
  EXPECT_EQ(only(1).width, kWords + 20U);
  EXPECT_EQ(f.rules.inlineRuns, (std::vector<std::uint16_t>{1}));
  // Two pictures are side by side inside a word. Each is still one character of
  // the block.
  const ChapterLine inside = only(2);
  EXPECT_EQ(inside.width, (4U * 36U) + (2U * 40U));
  EXPECT_EQ(inside.end, 6U);
  EXPECT_EQ(inside.spaces, 0);
  // A picture of unknown size is as wide as its byte in the style of the text
  // around it.
  EXPECT_EQ(only(3).width, kWords + MadeUpFace::CharacterWidth(ChapterPager::kPictureByte, 0));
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
  // In the made-up face, every character is 4 wider in each style after the
  // first, so the line is wider than it would be in one style.
  const Lines want = f.ByHand();
  EXPECT_EQ(lines[0].width, want[0].width);
  EXPECT_GT(lines[0].width, (6U * 36U) + (2U * 18U));
  // The pager measures a run where the block's text begins, and at each style
  // item.
  EXPECT_EQ(f.rules.runsAsked, 3);
  // Every block begins in the default style, regardless of the previous block's
  // last style.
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
  // Reaches pages from places in the middle of blocks in every way. The pager
  // then reads previous blocks, lays out blocks from partway down, and fills
  // pages both down and up.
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
  // Each line holds one long word and part of the next. Only the second half of
  // the block is in a language that has a hyphenator.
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
  // This penalty is higher than the cost of any gap, so the setter breaks no
  // word, although it still calls the hyphenator.
  f.rules.hyphenPenalty = 90'000'000;
  const Lines dear = f.LinesOf(0);
  EXPECT_EQ(f.setter.WordsAsked(), 6U);
  EXPECT_TRUE(std::ranges::none_of(dear, [](const ChapterLine& line) { return line.Is(bn::layout::kLineHyphen); }));
  f.rules.hyphenPenalty = 0;
  f.rules.hyphenator = nullptr;
  const Lines plain = f.LinesOf(0);
  EXPECT_EQ(f.setter.WordsAsked(), 0U);
  EXPECT_TRUE(std::ranges::none_of(plain, [](const ChapterLine& line) { return line.Is(bn::layout::kLineHyphen); }));
}

TEST(ChapterPager, MarksALineThatIsWiderThanItsBlocksLinesMayBe) {
  PagerFixture f;
  f.rules.width = 160;  // The first block's lines are 40 wide, and a capital M is 54 wide.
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
  // Whether some paragraphs are split into several blocks.
  bool carried = false;
  // Whether half of the blocks keep their white space as written, with lines
  // that begin with spaces.
  bool listings = false;
  // The least number of table rows that the chapter must have of two kinds:
  // rows laid out in order because a picture is wider than its cell, and rows
  // laid out in order only because a cell cuts a word.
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

  // Walks the pages down from the chapter's first line. Every line must be on
  // exactly one page.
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
  const PagerFixture::Got atEnd = f.Down(f.pager.End());
  EXPECT_EQ(atEnd.status, PagerStatus::kOk);
  EXPECT_FALSE(atEnd.page.found);
  EXPECT_EQ(atEnd.page.next, f.pager.End());

  // Checks the page above each of those pages, above the chapter's end, and
  // above lines that begin no page.
  for (std::size_t i = 0; i <= firsts.size(); ++i) {
    const ChapterPlace before = PlaceOf(all, i < firsts.size() ? firsts[i] : all.size(), blocks);
    ExpectPageAbove(f.Up(before), all, before, given.pageHeight, blocks);
    if (testing::Test::HasFailure()) {
      return;
    }
  }
  for (int i = 0; i < 60; ++i) {
    // The place is the start of a line, inside a line, or past its block's end.
    const ChapterLine& line = all[dice.Below(static_cast<std::uint32_t>(all.size()))];
    const std::uint32_t further = dice.Below(3) != 0 ? 0 : dice.Below(line.end - line.begin + 2);
    const std::uint32_t past = dice.OneIn(10) ? 100000 : 0;
    const ChapterPlace before{.block = line.block, .into = line.begin + further + past};
    ExpectPageAbove(f.Up(before), all, before, given.pageHeight, blocks);
    if (testing::Test::HasFailure()) {
      return;
    }
  }

  // Checks the page for a chapter opened at a line's first character, in the
  // middle of a line, and past a block's end.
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

// ---- Table rows ----

// Puts a block in a cell of a table. `depth` is how deeply the block is nested
// in tables.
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

// Returns the chapter with some of its blocks in the cells of tables. The rows
// have up to four columns, and some cells span two columns, have two blocks, or
// contain another table.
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
  // A page of rows needs a record for every line of every cell. 512 records are
  // enough that no page is cut short.
  PagerFixture f(512);
  f.rules.width = given.width;
  f.pageHeight = given.pageHeight;
  // Pictures 1 and 4 are large, so each has a separate line, but low enough
  // that their rows fit on a page. Picture 7 stays in its line of text. Picture
  // 4 is wider than most cells, and picture 1 is wider than the narrowest
  // cells, so some rows are laid out in order.
  Chapter made = MadeUpChapter(given.seed, given.blocks);
  if (given.listings) {
    made = WithListings(std::move(made), given.seed);
  }
  f.Write(WithTables(std::move(made), given.seed), {{1, {300, 60}}, {4, {800, 80}}, {7, {10, 10}}});
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, given.pageHeight, f.records.size());
  const Lines& units = hand.units;
  const std::uint32_t blocks = f.Blocks();
  Dice dice(given.seed * 7);
  // Checks that the chapter has rows of each kind.
  std::size_t sideBySide = 0;
  for (const Lines& records : hand.records) {
    sideBySide += records.size() > 1 || records.front().room != 0 ? 1 : 0;
  }
  ASSERT_GT(sideBySide, 3U);
  ASSERT_GE(hand.wideRows, given.wideRows);
  ASSERT_GE(hand.cutRows, given.cutRows);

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

  // Walks the pages down from the chapter's first line.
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

  // Checks the page above a place: the start of each of those pages, the
  // chapter's end, and places at and inside lines, in rows and outside them.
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
    // If the place is in a row, the page holds the whole row and ends after it.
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

  // Checks the page for a chapter opened at a place, and the page down from the
  // same place.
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
  // A heading, a row of three cells whose second cell has two blocks, and a row
  // whose first cell spans two columns.
  f.Write({Paragraph("Above."), Cell("one", 0, 0), Cell("two", 0, 1), Cell("three", 0, 1, 1, StyleThat({.before = 6})),
           Cell("four", 0, 2), Cell("wide", 1, 0, 2), Cell("narrow", 1, 2), Paragraph("Below.")});
  const PagerFixture::Got got = f.Down({.block = 0, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  ASSERT_EQ(got.lines.size(), 8U);
  // The block, `left`, `room`, `top`, and whether the record is in the same row
  // as the previous record.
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
                                     {3, 410, 400, 46, true},  // Below "two", with the space above it.
                                     {4, 820, 400, 20, true},
                                     {5, 0, 810, 66, false},  // Below the highest cell of the previous row.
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
    // The indentation changes none of these values, so a place in the text is
    // on the same line in both blocks.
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
  // Three tables of two columns. A column's least width is one and a half times
  // the width of its longest word, and at least 320.
  //
  // In the first table, the second column's longest block is far wider than the
  // page. The columns get their least widths, 576 (a word of 12 characters) and
  // 320, and the second column also gets the remaining 2976.
  //
  // In the second table, both columns fit at their greatest widths, 320 and
  // 672. The remaining 2880 is divided in proportion to those widths, into 929
  // and 1950.
  //
  // In the third table, a word of 90 characters needs more than the page. The
  // columns first get the widths of 9 and of 5 characters, 324 and 180. Their
  // least widths are larger by 3996 and 140, and the remaining 3368 is divided
  // in that proportion, into 3253 and 114. The word needs 3240, and gets 3577.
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
  // Every cell has the quotation's margins, 150 on each side. The number is 234
  // wide in the made-up face, and its column is 336 wide, which is one and a
  // half times 7 characters of 32.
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
  // The row ends at the quotation's right margin.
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
  // The cells of these rows have one line or several.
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
    // A page begins with the first cell of a row, and holds every line of its
    // rows.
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
  // The first row is laid out in order, each block as wide as outside a table.
  // The second row is laid out side by side.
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
  // The pager reaches the row first through its second cell. The row begins at
  // the block of the inner table.
  const PagerFixture::Got got = f.Down({.block = 3, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 3, .into = 0}));
  ASSERT_FALSE(got.lines.empty());
  EXPECT_EQ(got.lines.front().room, 0);
  EXPECT_EQ(f.pager.RowsInOrder(), 1U);
  EXPECT_EQ(f.LinesOf(2).front().room, 0);
}

TEST(ChapterPager, FillsAPageUpWithOnlyTheWholeRowsThatTheRecordsHold) {
  // There are eight records, and ten rows of two cells. A page is high enough
  // for eight rows, but the records hold only the last four.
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
  // There are eight records, and a page is high enough for the whole chapter
  // but one line. The records hold only the last three rows and the two
  // paragraphs.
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

// Damages the index of the chapter that `f` wrote: copies the offset of `other`
// into the entry of `block`, corrects the checksums of the index page and of
// the directory, and opens the chapter again. The chapter must have only one
// index page. The offsets below are from docs/segment.md. The directory has a
// 24-byte head, whose first two bytes are the number of index pages, and then a
// 12-byte entry for each page: its offset, its length, and its checksum. An
// index page has 16 bytes for each block, of which the first four are the
// block's offset.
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
  // The index gives the long third block the offset of the first block, which
  // has one line. The first pass reaches the third block through the index, and
  // counts one line. The second pass reads the third block after the second
  // block, and gets more lines than fit on a page.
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
  // The page holds the five lines above the requested place.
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
  // Three columns of 320 and their gaps of 20 fit, but four columns would be
  // only 235 wide.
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
  // The columns are 590 wide, with a gap of 20. Picture 1 is 800 wide, so its
  // cell would show it smaller than the page does. Picture 2 is 400 wide, and
  // fits. Each picture appears once as an inline picture and once as a block
  // that is a picture.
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
  // The first two rows are in order, with the picture at its full height. The
  // other two are side by side.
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
  const ByHand hand = PagesByHand(f.chapter, f.sizes, f.rules, f.pageHeight, f.records.size());
  EXPECT_EQ(hand.wideRows, 2U);
  ExpectRowPage(got, hand, 0, hand.units.size(), true, f.Blocks(), "the page");
}

TEST(ChapterPager, LaysOutARowInOrderWhereACellIsTooNarrowForAWord) {
  PagerFixture f;
  f.rules.width = 1220;
  f.pageHeight = 1000;
  // The columns are 600 wide, with a gap of 20. A word of 17 letters is 612
  // wide, and a word of 16 letters is 576 wide. Both fit on the page. 40
  // Chinese characters, 1600 wide, can break between any two characters.
  std::string chinese;
  for (int i = 0; i < 40; ++i) {
    chinese += "\xE6\xBC\xA2";
  }
  const Chapter chapter = {Cell("one", 0, 0), Cell("before " + std::string(17, 'a') + " after", 0, 1),
                           Cell("two", 1, 0), Cell("before " + std::string(16, 'a') + " after", 1, 1),
                           Cell("three", 2, 0), Cell(chinese, 2, 1), Cell(std::string(17, 'a'), 3, 0),
                           Cell("four", 3, 1),
                           // A cell across both columns is as wide as the page,
                           // so the page would cut the word too.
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
  // Compares the rows with the reference, from the start of every block.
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
  // Each table has one row: a caption, and a picture 800 wide and 150 high,
  // which is wider than its cell, so the row is laid out in order. The first
  // picture is a block, and the second is an inline picture. Each caption would
  // fit at the bottom of a page on which its picture does not fit, and moves to
  // the next page with the picture.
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
  // The first request starts at the caption, before the pager remembers any
  // row.
  const std::size_t first = HoldingByHand(hand.units, 3, f.pageHeight);
  ExpectRowPage(f.About({.block = 3, .into = 0}), hand, first, 4, true, f.Blocks(), "about the caption");
  ExpectRowPage(f.Down({.block = 0, .into = 0}), hand, 0, 2, true, f.Blocks(), "before the plate");
  ExpectRowPage(f.Up(f.pager.End()), hand, 1, 4, false, f.Blocks(), "above the end");
}

TEST(ChapterPager, MeasuresASmallInlinePictureInACellAgainstTheCellsRoom) {
  PagerFixture f;
  f.pageHeight = 1000;
  // The columns are 590 wide, with a gap of 20. Picture 7, 10 by 10, is a small
  // inline picture in the second column.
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
  // Older bundles do not record it.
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
  // The columns are 600 wide. The second row's third cell is in the last
  // column.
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
  // The text of a play often has this form: a first row with a cell only in the
  // second column, and then rows of a name with padding on its right and a
  // speech with padding on its left.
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
  // A paragraph, and twenty rows of two cells. The pager forgets everything
  // before each request.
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
  // The table's second row has a short cell and a cell of sixty blocks, and is
  // higher than the page. The pager reaches it through a block far into it,
  // begins it side by side, and then starts again in order from that block. By
  // then it has read the heads of more blocks than it remembers
  // (kBlocksRemembered), but it must not look in the index again.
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
  // Twenty rows of two cells. The pager reads the first row's two blocks once
  // to count the columns. On the way up, it has forgotten the first row, but
  // still remembers the number of columns.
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
  // The table's second row has a short cell and a cell of two hundred blocks,
  // and is far higher than the page. In every direction, the pager must lay out
  // only a small part of the row side by side.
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
    EXPECT_EQ(got.lines.front().room, 0) << way;  // Laid out in order.
    EXPECT_EQ(f.pager.RowsInOrder(), 1U) << way;
    EXPECT_LT(f.pager.CharactersSet(), rowCharacters / 4) << way;
  }
}

TEST(ChapterPager, ReadsNoFurtherThanThePageInAChapterThatStandsInsideOneCell) {
  // Books made from web pages can have a whole chapter in one cell. The same
  // three hundred paragraphs are in one cell and outside any table, and must
  // give the same pages.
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
      // The pager goes to the row's first block, lays out more of the row than
      // fits on the page, and returns to lay it out in order.
      EXPECT_LE(cellReads, plainReads + 12) << which;
    }
  }
}

TEST(ChapterPager, ReadsNoMoreBlocksToCountATablesColumnsThanAPageHasRecordsForLines) {
  // The first row has a short cell and a cell of three hundred blocks, more
  // than there are records. The first cell is a word, or a picture too wide for
  // its column, which is kept with the next block.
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
    // Requests each page down from its first line, and the pages about the
    // row's second block and a block far into it, in both orders.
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
  // The first cell holds a plate as wide as the page, its caption, and text.
  // The row is higher than the page. Its second cell spans two columns, so the
  // plate is wider than its cell. The chapter has no columns page, so the
  // pager cannot know in advance that the table has several columns.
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
  // The chapter has no columns page for such a table. The first row reaches
  // three columns, which are 400 wide with gaps of 20, or five columns.
  struct Case {
    Chapter chapter;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> cells;  // The left edge and width of the first row's cells.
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
  // From a place in the row's third block, the page begins with the row.
  PagerFixture::Got got = f.Down({.block = 4, .into = 1});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 2, .into = 0}));
  // The page above the line after the row ends with the row.
  got = f.Up({.block = 6, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.next, (ChapterPlace{.block = 6, .into = 0}));
  EXPECT_EQ(got.lines.back().block, 5U);
  // The row is 40 high, because "b" and "c" are in one cell, so "One." does not
  // fit on the page.
  EXPECT_EQ(got.page.first, (ChapterPlace{.block = 1, .into = 0}));
  // The page above a place inside the row holds the whole row, and ends after
  // it.
  got = f.Up({.block = 3, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.page.next, (ChapterPlace{.block = 6, .into = 0}));
  // The page above the row's first line does not hold the row.
  got = f.Up({.block = 2, .into = 0});
  ASSERT_EQ(got.status, PagerStatus::kOk);
  EXPECT_EQ(got.lines.back().block, 1U);
  // A chapter opened at the row's last block shows the whole row.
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
  ASSERT_GT(lines[0].begin, 0U);  // No line holds the block's leading spaces.
  // The place is in the middle of a line, and then at the space after its last
  // character.
  EXPECT_EQ(f.Down({1, lines[2].begin + 3}).page.first, lines[2].Place());
  EXPECT_EQ(f.Down({1, lines[3].begin - 1}).page.first, lines[2].Place());
  EXPECT_EQ(f.Down({1, lines[3].begin}).page.first, lines[3].Place());
  // A place before the block's first line gives the first line, and a place
  // past the block's end gives the last line.
  EXPECT_EQ(f.Down({1, 0}).page.first, lines[0].Place());
  EXPECT_EQ(f.Down({1, 1'000'000}).page.first, lines.back().Place());
  EXPECT_EQ(f.About({1, 1'000'000}).page.first, lines.back().Place());
  // The page above a place ends with the last line that begins before the
  // place. This page is two lines high.
  f.pageHeight = 40;
  const PagerFixture::Got above = f.Up({1, lines[4].begin});
  ASSERT_EQ(above.lines.size(), 2U);
  EXPECT_EQ(above.lines[0].begin, lines[2].begin);
  EXPECT_EQ(above.lines[1].begin, lines[3].begin);
  EXPECT_EQ(above.page.next, (ChapterPlace{.block = 1, .into = lines[4].begin}));
  // If the place is inside a line, that line is on the page above the place.
  const PagerFixture::Got inside = f.Up({1, lines[4].begin + 1});
  ASSERT_EQ(inside.lines.size(), 2U);
  EXPECT_EQ(inside.lines[1].begin, lines[4].begin);
  EXPECT_EQ(inside.page.next, (ChapterPlace{.block = 1, .into = lines[4].begin + 1}));
  // All of a block's lines are above a place past the block's end, so the page
  // above that place ends with the block's last line.
  const PagerFixture::Got past = f.Up({1, 1'000'000});
  ASSERT_EQ(past.lines.size(), 2U);
  EXPECT_EQ(past.lines[1].begin, lines.back().begin);
  EXPECT_EQ(past.lines[1].block, 1U);
  EXPECT_EQ(past.page.next, (ChapterPlace{.block = 1, .into = 1'000'000}));
  // The page above a block's first line ends with the previous block.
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
  // Any place past the chapter's end counts as the end.
  for (const ChapterPlace end : {f.pager.End(), ChapterPlace{.block = 99, .into = 7}}) {
    const PagerFixture::Got last = f.Up(end);
    ASSERT_TRUE(last.page.found);
    EXPECT_FALSE(last.page.filledDown);
    EXPECT_EQ(last.page.lines, 3U);
    EXPECT_EQ(last.page.first, (ChapterPlace{.block = 2, .into = 0}));
    EXPECT_EQ(last.page.next, end);
  }
  // The page above reaches the chapter's first line, which starts a page, so
  // the pager fills the page down from that line.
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
  // Twenty lines would fit, but there are only eight records. Every line must
  // still be on exactly one page.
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
    // Like a full page, this page ends between lines kept together only if it
    // cannot end above them.
    if (end < all.size() && all[end].Is(bn::layout::kLineKept) && got.page.lines < 8) {
      EXPECT_FALSE(all[end - 1].Is(bn::layout::kLineKept) && end - 1 > at);
    }
    at = end;
  }

  // The eighth line fills this page, so the page is not cut short, although the
  // records are also full.
  f.pageHeight = 160;
  const PagerFixture::Got full = f.Down(all[0].Place());
  ASSERT_EQ(full.page.lines, 8U);
  EXPECT_FALSE(full.page.cutShort);
  EXPECT_EQ(full.page.next, all[8].Place());
  f.pageHeight = 400;

  // A page filled up begins with the first line that has a record.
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

// ---- Reading the segment ----

TEST(ChapterPager, RemembersWhatABlockPassesToTheNextBlock) {
  PagerFixture f;
  f.pageHeight = 760;
  Chapter chapter;
  for (int i = 0; i < 60; ++i) {
    chapter.push_back(Paragraph("A line of a few words.", StyleThat({.after = 5})));
  }
  f.Write(chapter);
  // On the way down, the pager reads each block's head once, for the block
  // itself.
  const PagerFixture::Got page = f.Down({10, 0});
  ASSERT_EQ(page.page.lines, 30U);     // Each is 20 high, with 5 above all but the first.
  EXPECT_EQ(f.pager.HeadsRead(), 1U);  // Block 9's head, for what it passes to block 10.
  // The pager looked up block 9 in the index, and got the location of block 10
  // from the same lookup.
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_EQ(f.pager.BlocksKnown(), 1U);
  EXPECT_EQ(f.pager.BlocksSet(), 31U);  // The page's 30 blocks, and the next block, which does not fit.
  // Other code uses the segment reader, so the next page cannot continue from
  // this page. The pager remembers what the previous block passes on, and the
  // location of the first block.
  ASSERT_EQ(f.reader.SeekStart(), SegmentStatus::kOk);
  (void)f.Down(page.page.next);
  EXPECT_EQ(f.pager.HeadsRead(), 1U);
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_EQ(f.pager.BlocksKnown(), 2U);
  // That page reached the chapter's end, so the pager remembers the last four
  // blocks. For a page from the second-to-last block, it therefore reads no
  // extra head. After Forget(), it must read one.
  (void)f.Down({58, 0});
  EXPECT_EQ(f.pager.HeadsRead(), 1U);
  f.pager.Forget();
  (void)f.Down({58, 0});
  EXPECT_EQ(f.pager.HeadsRead(), 2U);
  // The chapter's first block has no previous block.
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
  // The page above the chapter's end has thirty blocks of one line. The pager
  // goes to each of them twice, and to the block above them once. The first
  // lookup also returns the locations of the previous sixty-two blocks.
  const std::size_t readsBefore = f.storage.reads.size();
  const PagerFixture::Got last = f.Up(f.pager.End());
  ASSERT_EQ(last.page.lines, 30U);
  EXPECT_EQ(last.page.first, (ChapterPlace{.block = 170, .into = 0}));
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_GE(f.pager.BlocksKnown(), 60U);
  // The chapter's 200 blocks are in three blocks of the file, so the page needs
  // only a few reads. With a lookup for every block, it would need many more.
  EXPECT_LE(f.storage.reads.size() - readsBefore, 12U);

  // The previous page needs no lookup, because the first lookup also returned
  // the locations of its blocks.
  const std::size_t readsBetween = f.storage.reads.size();
  const PagerFixture::Got above = f.Up(last.page.first);
  ASSERT_EQ(above.page.lines, 30U);
  EXPECT_EQ(above.page.first, (ChapterPlace{.block = 140, .into = 0}));
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  EXPECT_LE(f.storage.reads.size() - readsBetween, 12U);

  // On the way down, the pager can return to a block whose head it has read.
  // The second page here begins at the start of a block that the pager reached
  // by reading on.
  f.pager.Forget();
  const std::uint32_t foundBefore = f.pager.BlocksFound();
  const PagerFixture::Got first = f.Down({0, 0});
  EXPECT_EQ(f.pager.BlocksFound(), foundBefore + 1);
  (void)f.Down(first.page.next);
  (void)f.Down(first.page.next);
  EXPECT_EQ(f.pager.BlocksFound(), foundBefore + 1);

  // After Forget(), the pager needs the index again.
  f.pager.Forget();
  (void)f.Down(first.page.next);
  EXPECT_EQ(f.pager.BlocksFound(), foundBefore + 2);

  // The pages do not depend on how the pager reaches a block.
  f.pager.Forget();
  const PagerFixture::Got again = f.Up(f.pager.End());
  EXPECT_EQ(again.page.first, last.page.first);
  ASSERT_EQ(again.lines.size(), last.lines.size());
  for (std::size_t i = 0; i < last.lines.size(); ++i) {
    ExpectSameLine(again.lines[i], last.lines[i], "line " + std::to_string(i));
    EXPECT_EQ(again.lines[i].top, last.lines[i].top);
  }
  // The number of characters before a block must also be right if the pager
  // uses a location that it kept.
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
  // To find the page, the pager lays out blocks 9 and 8, and 7, which does not
  // fit. It then lays out 8 and 9 again for the page's lines. It does not lay
  // out block 10, which is below the page.
  EXPECT_EQ(f.pager.BlocksSet(), 5U);
  // Each block has one line of 22 characters.
  EXPECT_EQ(f.pager.CharactersSet(), 5U * 22U);
}

TEST(ChapterPager, LaysOutOnlyAsMuchOfABlockAsAPageNeeds) {
  PagerFixture f;
  f.pageHeight = 100;
  f.Write({Paragraph(WordsFrom(8, bn::epub::kSegmentMostBlockCharacters - 16))});
  const std::uint64_t before = f.face.BytesMeasured();
  const PagerFixture::Got page = f.Down({0, 0});
  ASSERT_EQ(page.page.lines, 5U);
  // The page has five lines of about thirty characters. The pager also lays out
  // what the breaker holds beyond them, but far less than the block's 8,000
  // characters.
  EXPECT_LT(f.face.BytesMeasured() - before, 4000U);
  EXPECT_LT(f.pager.CharactersSet(), 4000U);
  EXPECT_GE(f.pager.CharactersSet(), page.page.next.into);
}

// Returns a paragraph split into blocks at the last space that fits in each
// block, as the importer splits a long paragraph. The blocks do not include
// that space.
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
  // A paragraph of three blocks. It has an indent, space above and below it,
  // and is kept with the next block. The second block also has space above it,
  // which the importer never writes.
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
  // The first block's last line does not end the paragraph, so it is about as
  // wide as the other lines, and a page may end after it.
  EXPECT_FALSE(first.back().Is(bn::layout::kLineLast));
  EXPECT_FALSE(first.back().Is(bn::layout::kLineKept));
  EXPECT_GT(first.back().width * 4, 1200U * 3);
  // The second block's first line has no space above it, although both blocks
  // specify space there. A page may break above it, although the first block is
  // kept with the next block, and also above its second line.
  EXPECT_TRUE(second.front().Is(bn::layout::kLineFirst));
  EXPECT_EQ(second.front().gap, 0U);
  EXPECT_FALSE(second.front().Is(bn::layout::kLineKept));
  EXPECT_FALSE(second[1].Is(bn::layout::kLineKept));
  EXPECT_FALSE(second.back().Is(bn::layout::kLineLast));
  EXPECT_FALSE(second.back().Is(bn::layout::kLineKept));
  // The third block holds only the paragraph's last line, which is kept with
  // the previous line, in the second block.
  ASSERT_EQ(third.size(), 1U);
  EXPECT_EQ(third[0].gap, 0U);
  EXPECT_TRUE(third[0].Is(bn::layout::kLineLast));
  EXPECT_TRUE(third[0].Is(bn::layout::kLineKept));
  // The space below the paragraph comes from its last block.
  EXPECT_EQ(f.LinesOf(3).front().gap, 30U);
}

TEST(ChapterPager, BoundsWhatItLaysOutForAPageByTheBlockSizeLimitHoweverLongTheParagraph) {
  // A paragraph of 120,000 characters, in blocks of nearly the maximum
  // length. Each page opened in it must stay within
  // ChapterPager::kMostUnshownDown or kMostUnshown.
  PagerFixture f;
  f.Write(ParagraphCarriedOn(WordsFrom(41, 120000)));
  ASSERT_GT(f.Blocks(), 14U);
  const Lines all = f.ByHand();
  std::vector<std::uint64_t> before(f.Blocks() + 1, 0);
  for (std::uint32_t block = 0; block < f.Blocks(); ++block) {
    before[block + 1] = before[block] + f.chapter[block].pieces.front().text.size();
  }
  // Returns the number of the paragraph's characters from the start of a page's
  // first line to the end of its last line.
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
  // Deep in the paragraph, a page costs about as much as at its start: one or
  // two blocks more than the page shows, which is far less than the paragraph.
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

  // Each block is one line 20 high, so a page holds five.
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
  // The pager read block 65549 for its head, continued into block 65550, and
  // read the 14 blocks above them only to get there.
  EXPECT_EQ(f.pager.BlocksPassed(), 15U);
  EXPECT_EQ(f.pager.BlocksFound(), 1U);
  const PagerFixture::Got up = f.Up(f.pager.End());
  ASSERT_EQ(up.status, PagerStatus::kOk);
  EXPECT_EQ(begins(up), std::vector<std::uint32_t>({65571, 65572, 65573, 65574, 65575}));
  const PagerFixture::Got about = f.About({65540, 2});
  ASSERT_EQ(about.status, PagerStatus::kOk);
  EXPECT_EQ(begins(about), std::vector<std::uint32_t>({65540, 65541, 65542, 65543, 65544}));
  // This page includes the last block in the index.
  EXPECT_EQ(begins(f.Up({65538, 0})), std::vector<std::uint32_t>({65533, 65534, 65535, 65536, 65537}));
}

TEST(ChapterPager, LetsOtherCodeUseTheSegmentReaderBetweenOnePageAndTheNext) {
  PagerFixture f;
  f.Write(MadeUpChapter(31, 30));
  const Lines all = f.ByHand();
  const std::size_t second = DownByHand(all, 0, f.pageHeight);
  ExpectPage(f.Down({0, 0}), all, 0, second, true, f.Blocks(), "the first page");
  // Other code reads half of a block, and looks up a place.
  ASSERT_EQ(f.reader.FindBlock(17), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.Seek(f.reader.Place()), SegmentStatus::kOk);
  SegmentBlock head;
  ASSERT_EQ(f.reader.ReadBlock(head), SegmentStatus::kOk);
  ASSERT_EQ(f.reader.FindCharacters(40), SegmentStatus::kOk);
  const std::size_t third = DownByHand(all, second, f.pageHeight);
  ExpectPage(f.Down(all[second].Place()), all, second, third, true, f.Blocks(), "the second page");

  // If nothing else had used the segment reader after this block, the pager
  // would continue from the block's end.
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

// ---- A page that continues from the previous page ----

TEST(ChapterPager, LaysOutEachCharacterOnceIfEachPageBeginsWhereTheLastEnds) {
  // Some paragraphs are several pages long, and some pages have several
  // paragraphs.
  Chapter chapter;
  std::size_t characters = 0;
  for (std::uint32_t i = 0; i < 40; ++i) {
    const std::string text = WordsFrom(i, i % 8 == 0 ? 3000 : 150);
    characters += text.size();
    chapter.push_back(Paragraph(text));
  }
  PagerFixture f;
  f.pageHeight = 200;
  f.Write(chapter);
  const Lines all = f.ByHand();
  std::size_t pages = 0;
  for (std::size_t first = 0; first < all.size(); ++pages) {
    const std::size_t end = DownByHand(all, first, f.pageHeight);
    const ChapterPlace place = all[first].Place();
    ExpectPage(f.Down(place), all, first, end, true, f.Blocks(), Named("the page from", place));
    if (testing::Test::HasFailure()) {
      return;
    }
    first = end;
  }
  ASSERT_GT(pages, 40U);
  EXPECT_EQ(f.pager.CharactersSet(), characters);
  EXPECT_EQ(f.pager.BlocksSet(), f.Blocks());
}

TEST(ChapterPager, LaysOutABlockAgainOnlyIfItCannotContinueFromThePreviousPage) {
  class Ignored final : public bn::layout::TextLineSink {
   public:
    void OnLine(const bn::layout::TextLine& /*line*/) noexcept override {}
  };
  struct Case {
    const char* between = "";  // The event between the first page and the second.
    bool again = false;        // Whether the pager must then lay out the block again from its start.
    void (*act)(PagerFixture& f) = nullptr;
  };
  const std::array<Case, 8> cases{{
      {.between = "nothing", .again = false, .act = [](PagerFixture&) {}},
      {.between = "GiveUp() with no work under way", .again = false, .act = [](PagerFixture& f) { f.pager.GiveUp(); }},
      {.between = "a search with the segment reader",
       .again = true,
       .act = [](PagerFixture& f) { EXPECT_EQ(f.reader.FindBlock(1), SegmentStatus::kOk); }},
      {.between = "another paragraph in the setter",
       .again = true,
       .act =
           [](PagerFixture& f) {
             Ignored sink;
             bn::layout::ParagraphSettings settings;
             settings.widths.rest = 500;
             EXPECT_EQ(f.setter.Begin(settings, f.face, sink), ParagraphStatus::kOk);
           }},
      {.between = "another block in the setting",
       .again = true,
       .act =
           [](PagerFixture& f) {
             BlockMeasures measures;
             f.rules.MeasureBlock({}, measures);
           }},
      {.between = "Forget()", .again = true, .act = [](PagerFixture& f) { f.pager.Forget(); }},
      {.between = "UseParagraphSource()",
       .again = true,
       .act = [](PagerFixture& f) { f.pager.UseParagraphSource(nullptr); }},
      {.between = "another page height", .again = true, .act = [](PagerFixture& f) { f.pageHeight = 300; }},
  }};
  for (const Case& given : cases) {
    SCOPED_TRACE(given.between);
    PagerFixture f;
    f.pageHeight = 200;
    f.Write({Paragraph(WordsFrom(3, 3000)), Paragraph("After.")});
    const Lines all = f.ByHand();
    const std::size_t second = DownByHand(all, 0, f.pageHeight);
    ExpectPage(f.Down({0, 0}), all, 0, second, true, f.Blocks(), "the first page");
    EXPECT_EQ(f.pager.BlocksSet(), 1U);
    given.act(f);
    const std::size_t third = DownByHand(all, second, f.pageHeight);
    ExpectPage(f.Down(all[second].Place()), all, second, third, true, f.Blocks(), "the second page");
    EXPECT_EQ(f.pager.BlocksSet(), given.again ? 2U : 1U);
  }
}

TEST(ChapterPager, NeedsNoStepForAPageThatTheLinesBelowThePreviousPageFill) {
  // A page has one line, and the setter often returns several lines at once.
  PagerFixture f;
  f.pageHeight = 20;
  f.Write({Paragraph(WordsFrom(3, 3000))});
  const Lines all = f.ByHand();
  std::size_t inHand = 0;
  for (std::size_t i = 0; i < all.size(); ++i) {
    const std::size_t steps = f.stepsTaken;
    const PagerFixture::Got got = f.Down(all[i].Place());
    ASSERT_EQ(got.lines.size(), 1U);
    ExpectSameLine(got.lines[0], all[i], "line " + std::to_string(i));
    // The fixture counts the call that returns false.
    inHand += f.stepsTaken == steps + 1 ? 1 : 0;
  }
  EXPECT_GT(inHand, all.size() / 2);
}

TEST(ChapterPager, LaysOutARowAgainOnTheNextPageAndThenContinuesFromThatPage) {
  // Three rows fill a page. Either the fourth row does not fit, or the paragraph
  // below the third row does not fit and is kept with that row.
  for (const std::uint16_t rows : {std::uint16_t{4}, std::uint16_t{3}}) {
    SCOPED_TRACE(rows);
    PagerFixture f;
    f.pageHeight = 60;
    Chapter chapter;
    for (std::uint16_t row = 0; row < rows; ++row) {
      chapter.push_back(Cell("left", row, 0));
      chapter.push_back(Cell("right", row, 1));
    }
    chapter.push_back(Paragraph("Below.", StyleThat({.breaking = bn::epub::kBreakKeepWithPrevious})));
    chapter.push_back(Paragraph(WordsFrom(3, 600)));
    f.Write(chapter);
    const PagerFixture::Got first = f.Down({});
    ASSERT_EQ(first.status, PagerStatus::kOk);
    const std::uint32_t lastRow = (rows - 1U) * 2;
    EXPECT_EQ(first.page.next, (ChapterPlace{.block = lastRow, .into = 0}));

    const PagerFixture::Got second = f.Down(first.page.next);
    ASSERT_EQ(second.status, PagerStatus::kOk);
    ASSERT_EQ(second.lines.size(), 4U);
    // The cells are side by side, above the paragraphs.
    EXPECT_EQ(second.lines[0].top, 0U);
    EXPECT_EQ(second.lines[1].top, 0U);
    EXPECT_GT(second.lines[1].left, second.lines[0].left);
    EXPECT_EQ(second.lines[2].top, 20U);
    EXPECT_EQ(second.lines[3].top, 40U);

    const auto blocksSet = f.pager.BlocksSet();
    const PagerFixture::Got third = f.Down(second.page.next);
    ASSERT_EQ(third.status, PagerStatus::kOk);
    EXPECT_EQ(third.page.first, second.page.next);
    EXPECT_EQ(third.page.first.block, lastRow + 3);
    EXPECT_EQ(f.pager.BlocksSet(), blocksSet);
  }
}

TEST(ChapterPager, SharesItsSetterAndItsRecordsWithAnotherPager) {
  PagerFixture f;
  f.pageHeight = 200;
  f.Write({Paragraph(WordsFrom(1, 3000)), Paragraph(WordsFrom(2, 3000)), Paragraph(WordsFrom(3, 3000))});
  // The other pager has its own segment reader and setting, so only the setter's
  // count shows that it has used the records.
  alignas(4) std::array<std::uint8_t, 4096> page{};
  SegmentReader reader{page};
  const std::expected<BundleChapter, BundleStatus> record = f.bundle.ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  ASSERT_EQ(reader.Open(f.file, *record), SegmentStatus::kOk);
  Rules rules;
  ChapterPager other{reader, f.setter, f.face, rules, f.entries, f.records};
  const auto downOther = [&other, &f](ChapterPlace first) {
    PagerFixture::Got got;
    got.status = other.BeginDown(first, f.pageHeight);
    while (other.Step()) {
    }
    got.page = other.Page();
    got.lines.assign(other.Lines().begin(), other.Lines().end());
    return got;
  };
  const Lines all = f.ByHand();
  // One pager starts at the chapter's first line, and the other at block 1.
  std::array<std::size_t, 2> firsts{0, LinesAbove(all, {.block = 1, .into = 0})};
  for (int i = 0; i < 16; ++i) {
    std::size_t& first = firsts[static_cast<std::size_t>(i % 2)];
    const std::size_t end = DownByHand(all, first, f.pageHeight);
    const ChapterPlace place = all[first].Place();
    ExpectPage(i % 2 == 0 ? f.Down(place) : downOther(place), all, first, end, true, f.Blocks(),
               Named("the page from", place));
    first = end;
  }
}

TEST(ChapterPager, LaysOutTheNextPageAgainAfterGivingItUpPartway) {
  PagerFixture f;
  f.pageHeight = 100;
  f.Write({Paragraph(WordsFrom(3, 200)), Paragraph(WordsFrom(4, 900))});
  const Lines all = f.ByHand();
  const std::size_t second = DownByHand(all, 0, f.pageHeight);
  const std::size_t third = DownByHand(all, second, f.pageHeight);
  bool more = true;
  // Most steps pass one word or one space to the setter.
  for (int steps = 0; more; steps += 5) {
    ASSERT_LT(steps, 5000);
    SCOPED_TRACE(steps);
    ExpectPage(f.Down({0, 0}), all, 0, second, true, f.Blocks(), "the first page");
    ASSERT_EQ(f.pager.BeginDown(all[second].Place(), f.pageHeight), PagerStatus::kOk);
    for (int step = 0; step < steps && more; ++step) {
      more = f.pager.Step();
    }
    f.pager.GiveUp();
    ExpectPage(f.Down(all[second].Place()), all, second, third, true, f.Blocks(), "the second page");
    if (testing::Test::HasFailure()) {
      return;
    }
  }
}

TEST(ChapterPager, OffersAParagraphToItsSourceOnceForAllItsPages) {
  class Source final : public bn::layout::ParagraphSource {
   public:
    bn::layout::TextMeasure* Prepare(std::string_view /*text*/, std::uint16_t /*style*/) noexcept override {
      ++offers;
      return &measure;
    }
    int offers = 0;
    MadeUpFace measure;
  };
  Source source;
  PagerFixture f;
  f.pageHeight = 200;
  f.Write({Paragraph(WordsFrom(3, 3000))});
  f.pager.UseParagraphSource(&source);
  const Lines all = f.ByHand();
  for (std::size_t first = 0; first < all.size();) {
    const std::size_t end = DownByHand(all, first, f.pageHeight);
    const ChapterPlace place = all[first].Place();
    ExpectPage(f.Down(place), all, first, end, true, f.Blocks(), Named("the page from", place));
    first = end;
  }
  EXPECT_EQ(source.offers, 1);
  // The pager measured all the text with the source's measure.
  EXPECT_EQ(f.face.BytesMeasured(), 0U);
}

// ---- Drop caps ----

// Returns a paragraph whose record states that its first `characters`
// characters are a drop cap.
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
  // The pager measures the drop cap once, after the default run and the drop
  // cap's style item, and before the next run.
  ASSERT_EQ(f.rules.capitals.size(), 1U);
  EXPECT_EQ(f.rules.capitals[0], "T");
  EXPECT_EQ(f.rules.capitalRuns[0].size, 3000);
  EXPECT_EQ(f.rules.capitalsAfterRuns[0], 2);
  EXPECT_EQ(f.rules.capitalsOutOfTurn, 0);
  EXPECT_EQ(f.pager.CapitalsDropped(), 1U);
  // Three lines are beside the drop cap. They are 120 narrower than the other
  // lines, and each is kept with the line above it. The block's first line
  // begins with the drop cap's character.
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
  // The lines hold the rest of the text as the setter lays it out alone, in
  // lines of that width.
  const Lines all = f.ByHand();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    ExpectSameLine(lines[i], all[i], "line " + std::to_string(i));
  }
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
  // The spaces between the drop cap and the first word indent the first line
  // from the drop cap.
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
  // The block has an indent of 200. The pager does not indent the first
  // line, which can be 1,080 wide like the other lines beside the drop cap.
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
           // Only the drop cap.
           Dropping(1, {Sized(3000), Words("A")}),
           // Two lines of text, and a drop cap of four bytes beside four lines.
           Dropping(2, {Sized(4000), Words("\xE2\x80\x9CO"), InStyle(0),
                        Words("ne and another and another and another row")}),
           Paragraph("Last.")});
  const Lines one = f.LinesOf(0);
  ASSERT_EQ(one.size(), 1U);
  EXPECT_EQ(one[0].begin, 0U);
  EXPECT_EQ(one[0].end, 8U);
  EXPECT_EQ(one[0].width, 216U);  // "he end." in the made-up face, without the drop cap.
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

  // On a page, each block begins below the previous block's drop cap.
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
  f.rules.droppedWidth = 280;  // 300 with the 20 for the drop cap's one byte.
  const std::string rest = "he " + WordsFrom(9, 600);
  const std::vector<Piece> pieces = {Sized(1500, 1), Words("T"), InStyle(0), Words(rest)};
  const std::vector<Piece> large = {Sized(3000, 1), Words("T"), InStyle(0), Words(rest)};
  TestBlock plain;
  plain.pieces = pieces;
  TestBlock narrow;
  narrow.style = StyleThat({.left = 950});
  narrow.pieces = large;
  // The setting returns no lines beside the first block's drop cap, and the
  // third block's drop cap is as wide as the block's lines. The pager must lay
  // out each of the two like the block after it, whose record states no drop
  // cap.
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
    // The first line includes the drop cap's character, in its own style.
    EXPECT_EQ(with[0].begin, 0U);
  }
  EXPECT_EQ(f.rules.capitals, (std::vector<std::string>{"T", "T"}));
  EXPECT_EQ(f.pager.CapitalsDropped(), 0U);
}

TEST(ChapterPager, DropsAPictureThatComesBeforeAnyCharacterOfABlockThatBeginsWithADropCap) {
  PagerFixture f;
  const std::string rest = "LICE " + WordsFrom(7, 900);
  // Picture 3 is 60 wide and 300 high, so `Rules` puts three lines beside it
  // that are 160 narrower.
  f.Write({Dropping(1, {Picture(3), Words(rest)}), Paragraph("After.")}, {{3, {60, 300}}});
  f.rules.runsAsked = 0;
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), 5U);
  // The pager measures the picture once as a drop cap, after the block's
  // default run and before any other run. It measures no letters as a
  // drop cap, and does not measure the picture for a separate line.
  EXPECT_EQ(f.rules.droppedPicturesAsked, 1);
  ASSERT_EQ(f.rules.capitalsAfterRuns.size(), 1U);
  EXPECT_EQ(f.rules.capitalsAfterRuns[0], 1);
  EXPECT_TRUE(f.rules.capitals.empty());
  EXPECT_EQ(f.rules.picturesAsked, 0);
  EXPECT_EQ(f.rules.capitalsOutOfTurn, 0);
  EXPECT_EQ(f.pager.CapitalsDropped(), 1U);
  // The picture is the first character of the block's first line.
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
  // The picture does not count in the first line's width.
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
    // In a block that is a picture, a drop cap leaves the lines as high as
    // text.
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
  // `Rules` puts no lines beside a picture less than 100 high or of unknown
  // size. A picture 1,100 wide would leave no width for the lines beside it.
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
  // In a block that is a picture, the lines are as high as the picture. In a
  // paragraph, a large picture gets a separate line, and a picture of unknown
  // size stays in its line of text.
  EXPECT_EQ(f.LinesOf(6)[0].height, 300);
  const Lines wide = f.LinesOf(4);
  EXPECT_EQ(wide[0].height, 300);
  EXPECT_TRUE(wide[0].Is(bn::layout::kLinePicture));
  // The pager measures a picture as a drop cap only if the block's record
  // states a drop cap.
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
  // The letter is the drop cap, so the pager does not measure the picture as
  // one.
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
      // A quotation mark and a letter, which are four bytes.
      Dropping(2, {Sized(3000), Words("\xE2\x80\x9CT"), InStyle(0), Words("he one.")}),
      // The record states three characters, but the style changes after two.
      Dropping(3, {Sized(2000, 2), Words("\xC2\xABT"), InStyle(0), Words("he two.")}),
      // The drop cap has no style item.
      Dropping(1, {Words("Then three.")}),
      // The drop cap's characters are in two pieces of text.
      Dropping(2, {Words("A"), Words("b four.")}),
      // A picture of unknown size comes first, so there is no drop cap.
      Dropping(1, {Picture(3), Words("five.")}),
      // A picture comes after one of the two characters.
      Dropping(2, {Words("S"), Picture(3), Words("ix.")}),
      // The block is empty.
      rule,
      // The drop cap is in a link.
      Dropping(1, {link, Words("S"), linkEnd, Words("even.")}),
      // Two style items come before the drop cap, and the second applies to it.
      Dropping(1, {InStyle(1), Sized(2500), Words("\xC3\x89ight.")}),
      // The block ends before the third character.
      Dropping(3, {Words("N")}),
      // The first byte requires a continuation byte, but none follows.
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
  // Four lines of 20 come before a block with three lines beside its drop cap.
  // Only one of the three fits on the page, so the page holds none of them.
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
  // The page above the fourth line has room for the three lines and two more.
  const PagerFixture::Got above = f.Up(five[3].Place());
  EXPECT_EQ(above.page.first, (ChapterPlace{2, 0}));
  EXPECT_EQ(above.page.lines, 5U);
  // This page has room for only one of the three lines, so it begins below all
  // of them.
  const PagerFixture::Got below = f.Up(five[7].Place());
  EXPECT_EQ(below.page.first, five[3].Place());
  // A chapter opened at the third line beside the drop cap shows all three.
  const PagerFixture::Got about = f.About({4, five[2].begin + 1});
  EXPECT_EQ(about.page.first, (ChapterPlace{4, 0}));
}

TEST(ChapterPager, CountsALineThatTheTextEndsAmongTheLinesBesideACapital) {
  PagerFixture f;
  // Every word is four letters and a space, 162 wide. A line 1,080 wide holds
  // six words, and a line 1,200 wide holds seven.
  std::string even;
  for (int i = 0; i < 60; ++i) {
    even += i == 0 ? "abcd" : " abcd";
  }
  f.Write({Dropping(1, {Sized(3000), Words("T"), InStyle(0), Words("he\n" + even)})});
  const Lines lines = f.LinesOf(0);
  ASSERT_GT(lines.size(), 5U);
  // The first line is the drop cap and two letters, and ends at a forced line
  // end. The next two lines are still beside the drop cap. The fourth is not.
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
  // The pager begins the setter for such a block only once it has the whole
  // drop cap: in the block's text, at a style item, at a picture, or at the
  // block's end.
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
  // The pager can begin other work afterward.
  f.rules.badWidths = false;
  EXPECT_EQ(f.Down({0, 0}).page.lines, 4U);
  EXPECT_EQ(f.pager.CapitalsDropped(), 4U);
}

TEST(ChapterPager, AddsNoLineOfABlockThatCouldNotBeReadToTheNextBlock) {
  PagerFixture f;
  // Eight lines are beside a drop cap, and hold one word with no place to
  // break, in pieces of sixty bytes with a style item after each. The word
  // fills the breaker's nodes, so the breaker returns its lines a few at a
  // time. The pager is therefore holding back a line when it reaches an item
  // that it cannot read.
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
    // Changes the top bit of a byte of the block. If the byte is the high byte
    // of an item's length, the item is longer than any valid item, and reading
    // ends there.
    bytes = sound;
    bytes[record->segmentOffset + at] = static_cast<std::uint8_t>(bytes[record->segmentOffset + at] ^ 0x80U);
    open();
    Gathered gathered;
    const PagerStatus begun = f.pager.BeginLines(0, gathered, f.pageHeight);
    const PagerStatus status = begun == PagerStatus::kOk ? f.Run() : begun;
    failed += status != PagerStatus::kOk ? 1 : 0;
    // With the chapter restored, the next block must have only its own line.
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
  // A place among the drop cap's characters is on the block's first line.
  const PagerFixture::Got page = f.Down({0, 3});
  EXPECT_EQ(page.page.first, (ChapterPlace{0, 0}));
  EXPECT_EQ(page.lines[0].begin, 0U);
  EXPECT_GT(page.lines[0].end, 4U);
}

// ---- Failures ----

TEST(ChapterPager, EndsInAStatusWhereverStorageFails) {
  PagerFixture f;
  f.pageHeight = 200;
  f.Write(MadeUpChapter(41, 24));
  const Lines all = f.ByHand();
  const ChapterPlace middle = all[all.size() / 2].Place();
  // Counts the reads of each piece of work, and then does the same work with
  // storage failing from each of those reads on.
  const auto work = [&f, middle](int which) {
    f.pager.Forget();
    return which == 0 ? f.Down(middle) : which == 1 ? f.Up(middle) : f.About(middle);
  };
  for (int which = 0; which < 3; ++which) {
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
        continue;  // The file's buffer held everything that the work needed.
      }
      EXPECT_EQ(status, PagerStatus::kReadFailed) << which << " at read " << failAt;
      EXPECT_EQ(f.pager.ReaderStatus(), SegmentStatus::kStoreFailed);
      // The work succeeds once storage works again and the file is open again.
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
    // Changes one bit before the directory, so that the chapter still opens.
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
    // The page may not read the changed block, or may not read it to its end.
    // Reading every block to its end detects the change.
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
  EXPECT_EQ(f.pager.BeginDown({0, 0}, 0), PagerStatus::kBadHeight);
  EXPECT_EQ(f.pager.BeginUp({1, 0}, 0), PagerStatus::kBadHeight);
  EXPECT_EQ(f.pager.BeginAbout({0, 0}, 0), PagerStatus::kBadHeight);
  EXPECT_EQ(f.pager.BeginAbout({2, 0}, 100), PagerStatus::kNoSuchBlock);
  EXPECT_EQ(f.pager.BeginLines(2, sink, f.pageHeight), PagerStatus::kNoSuchBlock);
  EXPECT_EQ(f.pager.Status(), PagerStatus::kNoSuchBlock);
  EXPECT_FALSE(f.pager.Step());
  EXPECT_EQ(f.pager.Status(), PagerStatus::kNoSuchBlock);

  // The pager rejects other work while work is under way, and continues the
  // work under way unchanged.
  ASSERT_EQ(f.pager.BeginDown({0, 0}, 100), PagerStatus::kOk);
  ASSERT_TRUE(f.pager.Step());
  ASSERT_TRUE(f.pager.Step());
  EXPECT_EQ(f.pager.BeginUp({1, 0}, 100), PagerStatus::kMisused);
  EXPECT_EQ(f.pager.BeginLines(0, sink, f.pageHeight), PagerStatus::kMisused);
  EXPECT_EQ(f.Run(), PagerStatus::kOk);
  EXPECT_EQ(f.pager.Page().lines, 5U);
  EXPECT_TRUE(sink.lines.empty());
  // GiveUp() does nothing if no work is under way.
  f.pager.GiveUp();
  EXPECT_EQ(f.pager.Status(), PagerStatus::kOk);
  EXPECT_EQ(f.pager.Page().lines, 5U);

  // GiveUp() does not affect the result of the next piece of work.
  ASSERT_EQ(f.pager.BeginDown({1, 0}, 100), PagerStatus::kOk);
  ASSERT_TRUE(f.pager.Step());
  ASSERT_TRUE(f.pager.Step());
  f.pager.GiveUp();
  EXPECT_EQ(f.pager.Status(), PagerStatus::kGivenUp);
  EXPECT_FALSE(f.pager.Step());
  EXPECT_EQ(f.pager.Status(), PagerStatus::kGivenUp);
  EXPECT_EQ(f.Down({0, 0}).page.lines, 5U);
  // GiveUp() also works while the segment reader is looking up a block in the
  // index.
  for (int steps = 0; steps < 2; ++steps) {
    f.pager.Forget();
    ASSERT_EQ(f.pager.BeginDown({1, 0}, 100), PagerStatus::kOk);
    for (int step = 0; step < steps; ++step) {
      ASSERT_TRUE(f.pager.Step());
    }
    f.pager.GiveUp();
    EXPECT_EQ(f.Down({0, 0}).page.lines, 5U) << "given up after " << steps << " steps";
  }

  // The setter rejects these widths.
  f.rules.badWidths = true;
  ASSERT_EQ(f.pager.BeginDown({0, 0}, 100), PagerStatus::kOk);
  EXPECT_EQ(f.Run(), PagerStatus::kSetFailed);
  EXPECT_EQ(f.pager.SetterStatus(), ParagraphStatus::kBadWidths);
  f.rules.badWidths = false;
  EXPECT_EQ(f.Down({0, 0}).page.lines, 5U);

  f.reader.Close();
  EXPECT_EQ(f.pager.BeginDown({0, 0}, 100), PagerStatus::kMisused);
  EXPECT_EQ(f.pager.BeginLines(0, sink, f.pageHeight), PagerStatus::kMisused);
}

TEST(ChapterPager, BeginsAnotherPageAfterGivingOneUpAtAnyStep) {
  // The chapter has far more blocks than the pager keeps locations for, so the
  // pager looks up each page's blocks in the index.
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

  // The pager needs the entries only to fill a page up.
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
