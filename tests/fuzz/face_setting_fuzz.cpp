// The fuzz target for layout::FaceSetting (layout/face_setting.h), which
// measures the blocks of a chapter in the faces of a fonts image, and for
// layout::ChapterHyphenators, which finds the hyphenator of each run's
// language. The input holds records of blocks and styles of runs, with
// arbitrary contents. The target builds the image, and passes the records and
// styles to the setting in the order that the pager does.
//
// The input:
//
//   byte 0   bit 0: the reader chose the sans instead of the serif
//            bits 1, 2: the class of the book's body font: undetermined, serif,
//                   or sans
//            bits 3, 4: one of four images (FacesOf())
//            bit 5: read the image one face at a time, with limited room for
//                   faces
//            bits 6, 7: the room that the panel has beside the page's text:
//                   enough for any marker, none, 8 pixels, or 24
//   byte 1   the size that the reader chose, in pixels
//   2 bytes  the width of the page's text, in pixels
//   byte 4   the height of the page's text: eight times this byte
//   byte 5   the room for faces if bit 5 of byte 0 is set: 256 bytes times this
//            byte
//
//   then queries to the setting. The low two bits of a query's first byte
//   select its kind, and the bytes that the kind needs follow. A number in
//   parentheses is the number of bytes of a value.
//
//     0  the record of a block:
//          - its size (2)
//          - bits (1): it has a line height, it has a multiple as its line
//            height, it is a heading, its marker (four bits: 0 for none, or the
//            marker's number plus one), and it is read from right to left
//          - the multiple, if it has one (2)
//          - six lengths (3 each): the line height, the indent, the left and
//            right margins, and the spaces before and after
//          - if it has a marker, the item's number (4), the number of outer
//            markers in the low two bits of a byte (1), and for each its marker
//            in the low four bits of a byte (1), its number (2), and its offset
//            (3)
//        In the query's first byte, bit 2 makes the book center the block, with
//        its space after as its width. Bit 3 makes the book justify the block,
//        and bit 4 marks a drop cap. After each record, the target measures the
//        run whose style specifies nothing, as the pager does. It then requests
//        the block's markers and its rule line.
//     1  a run of the block: its bits (1), its class in the low three bits of a
//        byte and its letter spacing in the other five (1), and its size (2).
//        The upper six bits of the query's first byte are its language. The
//        letter spacing, in thousandths of the reader's size, is eight times
//        the cube of its five bits as a signed number
//     2  a picture: the width and the height that the book declares (3 each),
//        the width and the height of its file (2 each), and bits (1): the
//        setting receives the file's record, and that record has the file's
//        size
//     3  one of these, selected by other bits of the query's first byte:
//          - bit 2: release the faces, and make the setting forget them
//          - bit 3 without bit 2: a drop cap of the block: its style, as for a
//            run (4), its length (1, at most kMostCapitalBytes), and its bytes
//          - bit 4 without bits 2 and 3: the languages of a chapter: the number
//            of its tags (1, at most 31), and then the tags. First come the
//            tags of the two hyphenators' tables, of the application's default
//            language, and of the book, and then those of the chapter. Each tag
//            is its length (1, at most 31) and its bytes
//          - bits 5, 6, and 7 without bits 2 to 4: the reader's other choices
//            (1), two bits each: the limits on spacing (kSpacings), the costs
//            of hyphens in ragged lines and in justified lines
//            (kOtherHyphenGaps), and the justification. Until such a query, the
//            defaults apply
//          - otherwise: a length to convert to pixels (3)
//
// Before the first query, the target measures a block whose record specifies
// nothing.
//
// The target computes the expected results with its own simple implementation
// of the rules. From the code under test, that implementation uses only simpler
// results, such as lengths in pixels (FaceSetting::Pixels(), which a query
// checks separately) and the list of language codes. The target checks:
//
//   - The steps are the smallest sizes at which the image has a regular face of
//     the reader's kind, at most FaceSetting::kMostSteps. The reader's size is
//     the step nearest to the size that the reader chose, or the smaller of two
//     equally near steps. The setting rejects an image without such a face.
//     Each run then receives the style number 0, which has no face.
//   - A block's lines are as wide as the page minus the block's margins and
//     indent, each clamped to its limit, and never narrower than a tenth of the
//     page. For a block that the book centers, the setting first adds half of
//     the remaining width to each margin. If a marker of a list item would
//     extend past the room beside the page's text, the lines are narrower by
//     the excess.
//   - A block's lines are at least one pixel high. Their height is the record's
//     multiple or length, clamped to limits that are multiples of the block's
//     step. If the record has no line height, or zero, their height is that of
//     the reader's regular face at the step.
//   - The spaces above and below a block are those of its record, clamped to a
//     share of the page's height.
//   - A block's lines are justified if the book justifies them, unless the
//     reader chose ragged lines. They are also justified if the reader chose
//     justified lines and the block is not a heading.
//   - The costs of hyphens are the squares of the gaps that the reader chose
//     for the alignment of the block's lines, in quarters of a pixel at the
//     block's step.
//   - A length in pixels is the sum of its three amounts, rounded to the
//     nearest pixel.
//   - A run receives one of the measure's style numbers
//     (layout/face_measure.h). The number has the face that the rules select
//     for the run, and the image's fallback face of the same size. If the block
//     already uses FaceSetting::kMostFaces other faces, the run has the block's
//     own face, and the setting counts the run. A face counts once for each
//     combination of height above the baseline, small capitals, old-style
//     figures, and letter spacing that the block uses.
//   - Raised text is above the baseline by a third of the block's step plus one
//     pixel. Lowered text is below it by a fifth of the step plus one pixel.
//     Letter spacing is proportional to the run's step, not to the size that
//     the run requests. It is a whole number of pixels, clamped to shares of
//     the run's step.
//   - A run receives the first hyphenator whose table has the primary subtag of
//     the run's language, or none. A run without a language has the book's, or
//     else the default language. Letter case does not matter, and a
//     three-letter ISO 639-2 code matches its two-letter code. The setting
//     gives no hyphenator to a run in a heading, or to any run before the
//     target passes the languages of a chapter.
//   - A picture is at least one pixel high, and no higher than the page. If the
//     setting knows the size of its file, it is also no wider than the block's
//     first line, unless it is one pixel high.
//   - If the image has steps, the setting returns each marker of the block's
//     record that has text. The marker of the item itself ends a space before
//     the start of the first line, or of the later lines if it is beside a drop
//     cap. An outer marker ends a space before the start of its own item, or
//     before the previous marker if that is further out. In a right-to-left
//     block, the sides are reversed. A marker has the style number of the run
//     whose style specifies nothing, and is as wide as its text. If the
//     block's own face has no glyph for a disc, a circle, or a square, the
//     setting returns a picture of it instead of text, even if the fallback
//     face has the glyph. A marker never extends past the room beside the page,
//     unless the lines are already as narrow as they may be.
//   - Only a horizontal rule has a rule line. The target also passes a copy of
//     each block as a rule, which has a line if the line's width is not zero.
//     The line is in the middle between the sides of the block or of its table
//     cell. If the book centers the rule, the line has the rule's width,
//     clamped to the width between the sides. Otherwise it is a quarter of the
//     width between the sides. It is one CSS pixel thick, and within the height
//     of its text line.
//   - A style number has the underline and the strike-through line that the
//     image records for its face. If the image records none, the underline is a
//     tenth of the face's size below the baseline, and the strike-through line
//     is at three fifths of the x-height. Each is then one CSS pixel thick. The
//     setting clamps the thickness of a line to between one pixel and a quarter
//     of the face's size, and its distance from the baseline to the size. A
//     number without a face has no lines.
//   - The setting accepts a drop cap only if its size is large enough relative
//     to the block's. It must also have at most three characters, each with an
//     outline in the face of its style. The ink of a drop cap begins at its pen
//     position, and its baseline is that of the last of the lines that its size
//     requires. The drop cap is beside those lines, and beside one more for
//     each line that its tail reaches into. Those lines are narrower by the
//     width of its ink plus a third of the block's step, but never narrower
//     than a tenth of the page.
//   - A combining mark of a drop cap is on the middle of its letter, and clear
//     of the letter and of the other marks on that side.
//   - A picture can be a drop cap too, and the lines beside it follow the same
//     rules. Its size in the book decides their number, and it keeps its
//     proportions.
//   - For a drop cap of either kind, MeasureDropped() reports the same lines
//     and width to the pager as Dropped() returns. The two calls leave the
//     measure's style numbers unchanged.
//   - If the target reads the image one face at a time, each style number has a
//     face that the image holds in memory, or none. The image holds at most
//     FontImage::kMostHeld faces.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "byte_map_fakes.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "fuzz_support.h"
#include "hyphen_patterns.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/list_marker.h"
#include "outline_image.h"

namespace {

using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::epub::StyleLength;
using bn::layout::BlockMeasures;
using bn::layout::BodyClass;
using bn::layout::FaceMeasure;
using bn::layout::FaceSetting;
using bn::layout::HyphenGaps;
using bn::layout::Justification;
using bn::layout::ListMarker;
using bn::layout::ReadingChoices;
using bn::layout::RunMeasures;
using bn::layout::SpacingLimits;

// The most queries that the target makes for an input.
constexpr std::size_t kMostThings = 2048;

// A face of an image that the target builds.
struct Made {
  std::uint8_t kind = 0;  // 0 serif, 1 sans, 2 monospace, 3 fallback.
  std::uint8_t style = 0;
  std::uint16_t size = 0;

  bool operator==(const Made&) const = default;
};

// Returns the line height that the image records for the face.
constexpr std::uint16_t LineOf(const Made& face) { return static_cast<std::uint16_t>(face.size + 10 + face.kind); }

using Faces = std::vector<Made>;

// Returns the faces of each image:
//
//   0  a serif in four styles at three sizes, a sans in two styles and a
//      monospace face at two of those sizes, and a fallback face at the same
//      two. The image also has outlines of a few characters (ImageOf()).
//   1  a few faces without a regular serif. The image also records underline
//      and strike-through lines.
//   2  a serif at more sizes than the setting keeps as steps, a sans, and a
//      monospace face.
//   3  only a fallback face.
Faces FacesOf(unsigned which) {
  Faces faces;
  faces.reserve(24);
  switch (which) {
    case 0:
      for (const std::uint16_t size : {std::uint16_t{30}, std::uint16_t{20}, std::uint16_t{24}}) {
        for (std::uint8_t style = 0; style < 4; ++style) {
          faces.push_back({.kind = 0, .style = style, .size = size});
        }
      }
      for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
        faces.push_back({.kind = 1, .style = 0, .size = size});
        faces.push_back({.kind = 1, .style = 1, .size = size});
        faces.push_back({.kind = 2, .style = 0, .size = size});
        faces.push_back({.kind = 3, .style = 0, .size = size});
      }
      break;
    case 1:
      faces = {{.kind = 1, .style = 0, .size = 30},
               {.kind = 1, .style = 0, .size = 20},
               {.kind = 0, .style = 2, .size = 20},
               {.kind = 3, .style = 0, .size = 30}};
      break;
    case 2:
      for (std::uint16_t size = 59; size >= 21; size = static_cast<std::uint16_t>(size - 2)) {
        faces.push_back({.kind = 0, .style = 0, .size = size});
      }
      faces.push_back({.kind = 1, .style = 0, .size = 21});
      faces.push_back({.kind = 2, .style = 3, .size = 59});
      break;
    default:
      faces = {{.kind = 3, .style = 0, .size = 20}};
      break;
  }
  return faces;
}

// The characters besides T, W, and Q whose outlines the first image has: the
// opening quotation mark, an acute above, and a dot below.
constexpr std::uint32_t kQuote = 0x201C;
constexpr std::uint32_t kAcute = 0x0301;
constexpr std::uint32_t kDotBelow = 0x0323;

std::vector<std::uint8_t> BoxOutline(int left, int bottom, int right, int top) {
  return bn::test::OutlineOf({bn::test::BoxContour(left, bottom, right, top)});
}

// Returns a fonts image of `faces`. `outlines` adds the outlines of T, W, Q, the
// quotation mark, and the two combining marks for the regular and the italic
// serif and the regular sans.
// `lines` adds underline and strike-through lines.
std::vector<std::uint8_t> ImageOf(const Faces& faces, bool outlines, bool lines = false) {
  std::vector<bn::test::ImageFace> made;
  made.reserve(faces.size());
  for (const Made& face : faces) {
    bn::test::ImageFace one = bn::test::EmptyFace(face.kind, face.style, face.size);
    one.lineHeight = LineOf(face);
    one.glyphs['a'] = bn::test::Block(static_cast<std::uint16_t>(face.size * 2), 4, 4);
    made.push_back(one);
  }
  if (lines) {
    // Gives each face different lines. Some have a thickness of zero, which
    // means that the image records no line. Others are far too thick, or, from
    // the fifth face on, too far from the baseline.
    std::vector<bn::test::ImageLines> said;
    for (std::size_t i = 0; i < faces.size(); ++i) {
      const auto n = static_cast<std::int32_t>(i);
      said.push_back({.underline = static_cast<std::int16_t>(i % 9 == 4 ? -900 : -1 - (n % 6)),
                      .underlineThickness = static_cast<std::uint16_t>(i % 7 == 3 ? 300 : 1 + (i % 3)),
                      .strikeout = static_cast<std::int16_t>(i % 9 == 5 ? 700 : 3 + (n % 11)),
                      .strikeoutThickness = static_cast<std::uint16_t>(i % 5 == 2 ? 0 : 1 + (i % 2))});
    }
    return bn::test::WithLines(bn::test::FontImageBytes(made), said);
  }
  if (!outlines) {
    return bn::test::FontImageBytes(made);
  }
  std::vector<bn::test::ImageOutlines> faces2;
  for (const auto& [kind, style] : {std::pair<std::uint8_t, std::uint8_t>{0, 0}, {0, 2}, {1, 0}}) {
    bn::test::ImageOutlines face;
    face.role = kind;
    face.style = style;
    const int wider = (kind * 50) + (style * 20);
    face.glyphs['T'] = {.advance = 700, .bytes = BoxOutline(100, 0, 600 + wider, 700)};
    face.glyphs['W'] = {.advance = 1000, .bytes = BoxOutline(20, 0, 980 + wider, 700)};
    face.glyphs[kQuote] = {.advance = 400, .bytes = BoxOutline(50, 400, 350, 720)};
    // A capital with a tail, which reaches 300 units below the baseline.
    face.glyphs['Q'] = {.advance = 700, .bytes = BoxOutline(100, -300, 600 + wider, 700)};
    // The acute is in the top rows of a capital, and is wider than a T in the
    // sans. The dot is in the rows of the Q's tail.
    face.glyphs[kAcute] = {.advance = 0, .bytes = BoxOutline(-300 - (kind * 400), 560, -150, 740)};
    face.glyphs[kDotBelow] = {.advance = 0, .bytes = BoxOutline(-250, -220, -150, -120)};
    faces2.push_back(face);
  }
  return bn::test::WithOutlines(bn::test::FontImageBytes(made), faces2);
}

bool Has(const Faces& faces, const Made& face) { return std::ranges::find(faces, face) != faces.end(); }

// Returns the characters in `bytes`, or none if the first image has no outline
// for one of them.
std::vector<std::uint32_t> CharactersWithOutlines(std::span<const std::uint8_t> bytes) {
  std::vector<std::uint32_t> characters;
  while (!bytes.empty()) {
    if (bytes.size() >= 3 && bytes[0] == 0xE2 && bytes[1] == 0x80 && bytes[2] == 0x9C) {
      characters.push_back(kQuote);
      bytes = bytes.subspan(3);
    } else if (bytes.size() >= 2 && bytes[0] == 0xCC && (bytes[1] == 0x81 || bytes[1] == 0xA3)) {
      characters.push_back(bytes[1] == 0x81 ? kAcute : kDotBelow);
      bytes = bytes.subspan(2);
    } else if (bytes[0] == 'T' || bytes[0] == 'W' || bytes[0] == 'Q') {
      characters.push_back(bytes[0]);
      bytes = bytes.subspan(1);
    } else {
      return {};
    }
  }
  return characters;
}

// ---- A simple implementation of the rules ----

// The rules for sizes and faces.
struct Plain {
  const Faces* faces = nullptr;
  std::uint8_t reader = 0;
  int body = 0;  // 0 not known, 1 serif, 2 sans.
  std::vector<std::uint16_t> steps;
  std::uint16_t size = 0;

  void FindSteps(std::uint16_t asked) {
    for (const Made& face : *faces) {
      if (face.kind == reader && face.style == 0) {
        steps.push_back(face.size);
      }
    }
    std::ranges::sort(steps);
    steps.erase(std::ranges::unique(steps).begin(), steps.end());
    steps.resize(std::min(steps.size(), FaceSetting::kMostSteps));
    size = steps.empty() ? 0 : Nearest(static_cast<double>(asked));
  }

  // Returns the step nearest to `wanted` pixels, or the smaller of two equally
  // near steps.
  std::uint16_t Nearest(double wanted) const {
    std::uint16_t best = steps.front();
    for (const std::uint16_t step : steps) {
      const double apart = step > wanted ? step - wanted : wanted - step;
      const double least = best > wanted ? best - wanted : wanted - best;
      if (apart < least) {
        best = step;
      }
    }
    return best;
  }

  // Returns the step for a run. Computes the size in whole thousandths of a
  // pixel, as layout/face_setting.h specifies.
  std::uint16_t StepFor(std::uint16_t blockSize, std::uint16_t runSize) const {
    const std::uint64_t thousandths = (std::uint64_t{size} * blockSize * runSize) / 1000U;
    return Nearest(static_cast<double>(thousandths) / 1000.0);
  }

  // Returns how far a run is above the baseline, in pixels. Rounds the third and
  // the fifth of the block's step to the nearest pixel.
  std::int32_t RiseFor(std::uint16_t blockSize, const RunStyle& run) const {
    const double step = StepFor(blockSize, 1000);
    std::int32_t rise = 0;
    if ((run.bits & 32U) != 0) {
      rise += static_cast<std::int32_t>(std::lround(step / 3.0)) + 1;
    }
    if ((run.bits & 64U) != 0) {
      rise -= static_cast<std::int32_t>(std::lround(step / 5.0)) + 1;
    }
    return rise;
  }

  Made FaceFor(std::uint16_t blockSize, const RunStyle& run) const {
    bool italic = (run.bits & 2U) != 0;
    const bool bold = (run.bits & 1U) != 0;
    std::uint8_t kind = reader;
    if (run.familyClass == 3) {
      kind = 2;
    } else if (run.familyClass == 4) {
      italic = !italic;
    } else if (body != 0 && run.familyClass <= 2) {
      const std::uint8_t named = run.familyClass == 2 ? 1 : 0;
      kind = (body == 2 ? 1 : 0) == reader ? named : static_cast<std::uint8_t>(1 - named);
    }
    const std::uint16_t step = StepFor(blockSize, run.size);
    const auto style = static_cast<std::uint8_t>((bold ? 1U : 0U) | (italic ? 2U : 0U));
    for (const std::uint8_t tried : {kind, reader}) {
      for (const std::uint8_t as :
           {style, static_cast<std::uint8_t>(style & 1U), static_cast<std::uint8_t>(style & 2U), std::uint8_t{0}}) {
        const Made face{.kind = tried, .style = as, .size = step};
        if (Has(*faces, face)) {
          return face;
        }
      }
    }
    return {};
  }
};

// The limits on a book's spacing that a query can select: the defaults, no
// limits, limits whose least line height is greater than the most, and limits
// that apply only to some amounts and allow no indent.
constexpr std::array<SpacingLimits, 4> kSpacings = {SpacingLimits{}, bn::layout::kNoSpacingLimits,
                                                    SpacingLimits{.mostMargin = 80,
                                                                  .mostIndent = 30,
                                                                  .mostSpace = 100,
                                                                  .leastLineHeight = 1300,
                                                                  .mostLineHeight = 1200,
                                                                  .mostLetterSpacing = 80,
                                                                  .mostLetterTightening = bn::layout::kNoSpacingLimit},
                                                    SpacingLimits{.mostMargin = bn::layout::kNoSpacingLimit,
                                                                  .mostIndent = 0,
                                                                  .mostSpace = 900,
                                                                  .leastLineHeight = 0,
                                                                  .mostLineHeight = 3000,
                                                                  .mostLetterSpacing = bn::layout::kNoSpacingLimit,
                                                                  .mostLetterTightening = 0}};

// The costs of hyphens that the same query can select instead of the defaults:
// zero, and two sets that mix small and large gaps. The square of the largest
// gap fits in 32 bits at every step of the images.
constexpr std::array<HyphenGaps, 3> kOtherHyphenGaps = {
    HyphenGaps{}, HyphenGaps{.hyphen = 1, .inARow = 65535, .beforeLastLine = 2000},
    HyphenGaps{.hyphen = 30000, .inARow = 0, .beforeLastLine = 500}};

// Returns the square of a gap of `thousandths` of `size` pixels, in quarters of
// a pixel, clamped to 32 bits.
std::uint32_t SquareOfGap(std::uint16_t thousandths, std::uint16_t size) {
  const std::uint64_t quarters = (std::uint64_t{size} * 4U * thousandths) / 1000U;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(quarters * quarters, UINT32_MAX));
}

// Returns `thousandths` thousandths of `whole`, rounded down, or `none` if the
// limit is off.
std::int64_t Share(std::uint16_t thousandths, std::int64_t whole, std::int64_t none) {
  return thousandths == bn::layout::kNoSpacingLimit ? none : (whole * thousandths) / 1000;
}

// Returns the letter spacing, in pixels, of a run that declares `thousandths`
// of the reader's size and is laid out at `step`. `blockSize` and `runSize` are
// in thousandths. Rounds each amount to the nearest pixel, and a half up. The
// function uses only integers, because a double is inexact for these sizes, and
// could round an exact half down.
std::int32_t LetterSpacingFor(std::int16_t thousandths, std::uint16_t blockSize, std::uint16_t runSize,
                              std::uint16_t step, const SpacingLimits& limits) {
  // Returns `over` divided by `under`, which must be positive, rounded to the
  // nearest integer, and a half up.
  const auto nearest = [](std::int64_t over, std::int64_t under) {
    std::int64_t quotient = over / under;
    std::int64_t remainder = over % under;
    if (remainder < 0) {
      --quotient;
      remainder += under;
    }
    return quotient + (2 * remainder >= under ? 1 : 0);
  };
  const auto limit = [&nearest, step](std::uint16_t share) {
    return share == bn::layout::kNoSpacingLimit
               ? std::int64_t{32767}
               : std::min<std::int64_t>(nearest(std::int64_t{share} * step, 1000), 32767);
  };
  // The size that the run requests, in millionths of the reader's size.
  const std::int64_t asked = std::max<std::int64_t>(std::int64_t{blockSize} * runSize, 1);
  const std::int64_t pixels = nearest(std::int64_t{thousandths} * step * 1000, asked);
  return static_cast<std::int32_t>(
      std::clamp(pixels, -limit(limits.mostLetterTightening), limit(limits.mostLetterSpacing)));
}

// The widths and the left sides of a block's first line and of its other lines,
// in pixels.
struct PlainSides {
  std::int64_t rest = 0;
  std::int64_t first = 0;
  std::int64_t restLeft = 0;
  std::int64_t firstLeft = 0;
};

// Returns the sides of a block's lines on a page `page` pixels wide. Clamps each
// margin and the indent to its limit, and adds the indent to the margin on the
// side where lines start. A negative indent reaches back at most to the edge of
// the page. If the lines would be narrower than a tenth of the page, the
// function reduces the right margin and the first line's indent.
PlainSides SidesOf(std::int64_t page, std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight,
                   const SpacingLimits& limits) {
  const std::int64_t room = page - (page / 10);
  const std::int64_t most = std::min(Share(limits.mostMargin, page, page), room);
  const std::int64_t heldLeft = std::clamp<std::int64_t>(left, 0, most);
  const std::int64_t heldRight = std::clamp<std::int64_t>(right, 0, std::min(most, room - heldLeft));
  const std::int64_t mostIndent = Share(limits.mostIndent, page, page);
  const std::int64_t heldIndent = std::clamp<std::int64_t>(indent, -mostIndent, mostIndent);
  const std::int64_t start = std::clamp<std::int64_t>((fromRight ? heldRight : heldLeft) + heldIndent, 0,
                                                      room - (fromRight ? heldLeft : heldRight));
  return {.rest = page - heldLeft - heldRight,
          .first = page - start - (fromRight ? heldLeft : heldRight),
          .restLeft = heldLeft,
          .firstLeft = fromRight ? heldLeft : start};
}

std::int16_t Amount(std::uint8_t byte) {
  return static_cast<std::int16_t>(std::clamp(static_cast<int>(static_cast<std::int8_t>(byte)) * 257, -32768, 32767));
}

// Reads the style of a run or of a drop cap.
RunStyle RunFrom(bn::fuzz::Input& input) {
  RunStyle run;
  run.bits = static_cast<std::uint16_t>(input.Byte() & bn::epub::kTextBits);
  const std::uint32_t family = input.Byte();
  run.familyClass = static_cast<std::uint8_t>(family & 7U);
  const int spacing = static_cast<int>(family >> 3U) - (family >= 128 ? 32 : 0);
  run.letterSpacing = static_cast<std::int16_t>(8 * spacing * spacing * spacing);
  run.size = static_cast<std::uint16_t>(input.Number16());
  return run;
}

StyleLength LengthFrom(bn::fuzz::Input& input) {
  StyleLength length;
  length.em = Amount(input.Byte());
  length.px = Amount(input.Byte());
  length.percent = Amount(input.Byte());
  return length;
}

// The rules for the hyphenator of a run, and the languages that the target
// passed.
struct PlainLanguages {
  bool told = false;
  std::array<std::string, 2> tables;  // The tags that the hyphenators' tables name.
  std::string fallback;
  std::string book;
  std::vector<std::string> chapter;

  // Returns the primary subtag of a tag, which is the part before the first
  // hyphen or underscore, in lowercase. Converts a three-letter code to its
  // two-letter code if it has one.
  static std::string PrimaryOf(const std::string& tag) {
    std::string primary;
    for (const char ch : tag) {
      if (ch == '-' || ch == '_') {
        break;
      }
      primary += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
    }
    for (std::size_t i = 0; i < bn::layout::LanguageCodeCount(); ++i) {
      const bn::layout::LanguageCode code = bn::layout::LanguageCodeAt(i);
      if (primary == code.three) {
        return std::string(code.two);
      }
    }
    return primary;
  }

  // Returns the index of the hyphenator for a run, or 2 for none.
  std::size_t Which(std::uint8_t language) const {
    if (!told) {
      return 2;
    }
    std::string tag;
    if (language == 0) {
      tag = book.empty() ? fallback : book;
    } else if (language <= chapter.size() && language <= bn::epub::kSegmentLanguages) {
      tag = chapter[language - 1U];
    }
    const std::string primary = PrimaryOf(tag);
    for (std::size_t i = 0; i < tables.size(); ++i) {
      if (!primary.empty() && primary == PrimaryOf(tables[i])) {
        return i;
      }
    }
    return 2;
  }
};

std::string TagFrom(bn::fuzz::Input& input) {
  const std::span<const std::uint8_t> bytes = input.Take(input.Byte() & 31U);
  return {bytes.begin(), bytes.end()};
}

bool Is(const bn::draw::Face& face, const Made& made) {
  return face.Valid() && std::to_underlying(face.Role()) == made.kind && face.Style() == made.style &&
         face.Size() == made.size;
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static const std::array<Faces, 4> kFaces = {FacesOf(0), FacesOf(1), FacesOf(2), FacesOf(3)};
  static const std::array<std::vector<std::uint8_t>, 4> kImages = {
      ImageOf(kFaces[0], true), ImageOf(kFaces[1], false, true), ImageOf(kFaces[2], false), ImageOf(kFaces[3], false)};
  bn::fuzz::Input input(data, size);
  const std::uint32_t choices = input.Byte();
  const std::size_t which = (choices >> 3U) & 3U;
  const bool aFaceAtATime = (choices & 0x20U) != 0;
  // The defaults, until a query selects other limits.
  SpacingLimits spacing = kSpacings[0];
  const std::uint16_t asked = input.Byte();
  const auto pageWidth = static_cast<std::uint16_t>(input.Number16());
  const auto pageHeight = static_cast<std::uint16_t>(input.Byte() * 8U);
  const std::size_t room = std::size_t{input.Byte()} * 256U;
  const std::uint16_t margin = std::array<std::uint16_t, 4>{bn::layout::kAnyMargin, 0, 8, 24}.at((choices >> 6U) & 3U);

  Plain plain;
  plain.faces = &kFaces[which];
  plain.reader = (choices & 1U) != 0 ? 1 : 0;
  plain.body = ((choices >> 1U) & 3U) == 3U ? 0 : static_cast<int>((choices >> 1U) & 3U);
  plain.FindSteps(asked);

  bn::test::CopyingByteMap map(kImages[which], room);
  FontImage fonts;
  const bn::draw::FontStatus opened = aFaceAtATime ? fonts.Open(map) : fonts.Open(kImages[which]);
  if (opened != bn::draw::FontStatus::kOk) {
    // No room for the image's table of faces.
    BN_FUZZ_CHECK(aFaceAtATime && opened == bn::draw::FontStatus::kNoRoom, "the image made here would not open");
    return 0;
  }
  FaceMeasure measure;
  FaceSetting setting(fonts, measure);
  // The hyphenators have no tables until the target passes the languages of a
  // chapter.
  std::array<std::vector<std::uint8_t>, 2> tables;
  std::array<bn::layout::Hyphenator, 2> hyphenators;
  ReadingChoices chosen{.kind = plain.reader == 1 ? FaceRole::kSans : FaceRole::kSerif,
                        .size = asked,
                        .body = plain.body == 0   ? BodyClass::kUndetermined
                                : plain.body == 1 ? BodyClass::kSerif
                                                  : BodyClass::kSans,
                        .pageWidth = pageWidth,
                        .pageHeight = pageHeight,
                        .pageMargin = margin,
                        .spacing = spacing,
                        .raggedHyphens = bn::layout::kRaggedHyphens,
                        .justifiedHyphens = bn::layout::kJustifiedHyphens};
  const bool any = setting.Choose(chosen);
  BN_FUZZ_CHECK(any == !plain.steps.empty(), "an image was refused that has a face to read in, or the other way");
  BN_FUZZ_CHECK(setting.Steps().size() == plain.steps.size() &&
                    std::equal(plain.steps.begin(), plain.steps.end(), setting.Steps().begin()),
                "the steps are not the smallest sizes of the reader's kind of face");
  BN_FUZZ_CHECK(setting.Size() == plain.size, "the reader's size is not the nearest step");
  const std::int64_t page = std::min<std::uint16_t>(pageWidth, FaceMeasure::kMostPixels);

  SegmentBlock block;
  std::uint16_t lineHeight = 0;  // The block's line height.
  // The face and the settings of a style number in the measure.
  struct Taken {
    Made face;
    std::int32_t rise = 0;
    bool smallCapitals = false;
    bool oldstyleFigures = false;
    std::int32_t letterSpacing = 0;

    bool operator==(const Taken&) const = default;
  };
  std::vector<Taken> taken;
  bool known = !aFaceAtATime;  // Whether the target can compute the face of each number.
  bool counted = known;
  std::uint32_t givenUp = 0;

  PlainLanguages languages;
  std::uint16_t lastStyle = 0;  // The number of the last run that the target queried.
  const auto askRun = [&](const RunStyle& run) {
    RunMeasures measures;
    measures.style = 0xFFFF;
    setting.MeasureRun(block, run, measures);
    lastStyle = measures.style;
    BN_FUZZ_CHECK(measures.style < FaceSetting::kMostFaces, "a run has a number the measure has not");
    const bool heading = block.kind == std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
    const std::size_t wanted = heading ? 2 : languages.Which(run.language);
    BN_FUZZ_CHECK(measures.hyphenator == (wanted == 2 ? nullptr : &hyphenators.at(wanted)),
                  "a run was not given the hyphenator of its language, or a heading's was given one");
    const bn::draw::Face face = measure.FaceOf(measures.style);
    const bn::draw::FaceLines textLines = setting.Lines(measures.style);
    if (face.Valid()) {
      const std::int32_t sized = face.Size();
      const std::int32_t thickest = std::max<std::int32_t>(sized / 4, 1);
      const bn::draw::FaceLines fromImage = fonts.Lines(face);
      const auto check = [&](std::int16_t top, std::uint16_t thickness, std::int16_t saidTop,
                             std::uint16_t saidThickness, std::int32_t workedOut) {
        const std::int32_t wantedTop =
            std::clamp<std::int32_t>(saidThickness != 0 ? saidTop : workedOut, -sized, sized);
        const std::int32_t wantedThickness =
            std::clamp<std::int32_t>(saidThickness != 0 ? saidThickness : (sized + 8) / 16, 1, thickest);
        BN_FUZZ_CHECK(top == wantedTop && thickness == wantedThickness,
                      "a line under or through text is not its face's, or not held within its size");
      };
      check(textLines.underline, textLines.underlineThickness, fromImage.underline, fromImage.underlineThickness,
            -((sized + 5) / 10));
      check(textLines.strikeout, textLines.strikeoutThickness, fromImage.strikeout, fromImage.strikeoutThickness,
            ((face.XHeight() * 3) + 2) / 5);
    } else {
      BN_FUZZ_CHECK(textLines.underlineThickness == 0 && textLines.strikeoutThickness == 0,
                    "text with no face has a line under or through it");
    }
    if (!any) {
      BN_FUZZ_CHECK(measures.style == 0 && !face.Valid(), "a run has a face in an image with none to read in");
      return;
    }
    if (!known) {
      BN_FUZZ_CHECK(!face.Valid() || face.Held(), "a number has a face that is not held");
      BN_FUZZ_CHECK(fonts.Held() <= FontImage::kMostHeld, "more faces are held than may be");
      return;
    }
    const std::int32_t letterSpacing = LetterSpacingFor(run.letterSpacing, block.style.size, run.size,
                                                        plain.StepFor(block.style.size, run.size), spacing);
    Taken want{.face = plain.FaceFor(block.style.size, run),
               .rise = plain.RiseFor(block.style.size, run),
               .smallCapitals = (run.bits & bn::epub::kTextSmallCaps) != 0,
               .oldstyleFigures = (run.bits & bn::epub::kTextOldstyleFigures) != 0,
               .letterSpacing = letterSpacing};
    if (std::ranges::find(taken, want) == taken.end()) {
      if (taken.size() < FaceSetting::kMostFaces) {
        taken.push_back(want);
      } else {
        want = taken.front();
        ++givenUp;
      }
    }
    BN_FUZZ_CHECK(Is(face, want.face), "a run is not in the face the rules give it");
    BN_FUZZ_CHECK(measure.RiseOf(measures.style) == want.rise, "a run does not stand where the rules have it");
    BN_FUZZ_CHECK(measure.SmallCapitalsOf(measures.style) == want.smallCapitals,
                  "a run is in small capitals, or is not, against what its style says");
    BN_FUZZ_CHECK(measure.OldstyleFiguresOf(measures.style) == want.oldstyleFigures,
                  "a run has old-style figures, or has not, against what its style says");
    BN_FUZZ_CHECK(measure.LetterSpacingOf(measures.style) == want.letterSpacing,
                  "a run has other letter spacing than its style and the limits say");
    const Made fallback{.kind = 3, .style = 0, .size = want.face.size};
    const bn::draw::Face had = measure.FallbackOf(measures.style);
    BN_FUZZ_CHECK(Has(*plain.faces, fallback) ? Is(had, fallback) : !had.Valid(),
                  "a number's fallback is not the image's fallback face at its size");
    const FaceSetting::Which said = setting.FaceFor(block, run);
    const Made rule = plain.FaceFor(block.style.size, run);
    BN_FUZZ_CHECK(std::to_underlying(said.face.family.kind) == rule.kind && said.face.family.number == 0 &&
                      said.face.style == rule.style && said.size == rule.size &&
                      said.rise == plain.RiseFor(block.style.size, run) &&
                      said.smallCapitals == ((run.bits & bn::epub::kTextSmallCaps) != 0) &&
                      said.oldstyleFigures == ((run.bits & bn::epub::kTextOldstyleFigures) != 0) &&
                      said.letterSpacing == letterSpacing,
                  "the face a run is said to be wanted in is not the rules'");
  };

  // A marker that the setting should return. `own` is whether the marker
  // belongs to the item itself. For an outer marker, `side` is the start side
  // of its item, before the setting moves the lines in.
  struct WantedMarker {
    bn::epub::StyleMarker kind = bn::epub::StyleMarker::kNone;
    std::string text;
    bool own = false;
    std::int64_t side = 0;
  };
  // Returns the markers of the current block that have text, from the item's own
  // outward. `marginLeft` and `marginRight` are the block's margins before the
  // setting clamps them.
  const auto wantedMarkers = [&](std::int64_t marginLeft, std::int64_t marginRight) {
    std::vector<WantedMarker> wanted;
    if ((block.style.has & bn::epub::kBlockMarker) == 0 || !any) {
      return wanted;
    }
    const bool fromRight = block.style.direction != 0;
    const std::size_t outer = std::min<std::size_t>(block.style.outerMarkers, bn::epub::kMostOuterMarkers);
    for (std::size_t entry = 0; entry <= outer; ++entry) {
      const bool own = entry == 0;
      const std::uint8_t kind = own ? block.style.marker : block.style.outer.at(entry - 1).marker;
      std::array<char, bn::layout::kMostMarkerBytes> textRoom{};
      const std::string_view text = bn::layout::MarkerText(
          kind, own ? block.style.markerNumber : block.style.outer.at(entry - 1).number, textRoom);
      if (text.empty()) {
        continue;
      }
      WantedMarker one{.kind = static_cast<bn::epub::StyleMarker>(kind), .text = std::string(text), .own = own};
      if (!own) {
        const std::int64_t out = setting.Pixels(block.style.outer.at(entry - 1).offset);
        const PlainSides item = SidesOf(page, marginLeft - (fromRight ? 0 : out), marginRight - (fromRight ? out : 0),
                                        0, fromRight, spacing);
        one.side = fromRight ? item.restLeft + item.rest : item.restLeft;
      }
      wanted.push_back(one);
    }
    return wanted;
  };

  // Returns the pen positions of the markers in `wanted`. Uses the widths in
  // `got`, and lines at `sides` that are moved in by `in`. Each marker is a
  // space outside the first line (or the later lines if it is beside a drop
  // cap), the previous marker, or its item, whichever is furthest out.
  const auto plainPens = [&](const std::vector<WantedMarker>& wanted, std::span<const ListMarker> got,
                             const PlainSides& sides, std::int64_t in, bool besideCapital) {
    const bool fromRight = block.style.direction != 0;
    const std::int64_t space = measure.SpaceWidth(lastStyle) / FaceMeasure::kUnitsToAPixel;
    const std::int64_t left = besideCapital ? sides.restLeft : sides.firstLeft;
    const std::int64_t width = besideCapital ? sides.rest : sides.first;
    std::int64_t side = fromRight ? left + width - in : left + in;
    std::vector<std::int64_t> pens;
    for (std::size_t i = 0; i < wanted.size() && i < got.size(); ++i) {
      if (!wanted[i].own) {
        const std::int64_t item = wanted[i].side + (fromRight ? -in : in);
        side = fromRight ? std::max(side, item) : std::min(side, item);
      }
      const std::int64_t pen = fromRight ? side + space : side - space - got[i].advance;
      pens.push_back(pen);
      side = fromRight ? pen + got[i].advance : pen;
    }
    return pens;
  };

  // Returns how far the setting should move the lines of the current block in,
  // so that each marker fits in the room beside the page. The lines keep at
  // least a tenth of the page. If the record marks a drop cap, the markers must
  // fit both in the first line and beside the drop cap. Call it directly after
  // askRun() with a style that specifies nothing, because the markers have that
  // run's style number.
  const auto movedIn = [&](const PlainSides& sides, std::int64_t marginLeft, std::int64_t marginRight) {
    std::array<ListMarker, bn::layout::kMostMarkers> got;
    const std::size_t count = setting.Markers(block, lastStyle, false, got);
    const std::vector<WantedMarker> wanted = wantedMarkers(marginLeft, marginRight);
    if (margin == bn::layout::kAnyMargin || count == 0 || count != wanted.size()) {
      return std::int64_t{0};
    }
    const bool fromRight = block.style.direction != 0;
    std::int64_t lacks = 0;
    for (const bool besideCapital : {false, true}) {
      if (besideCapital && (block.style.breaking & bn::epub::kBreakDropped) == 0) {
        continue;
      }
      const std::vector<std::int64_t> pens =
          plainPens(wanted, std::span<const ListMarker>(got).first(count), sides, 0, besideCapital);
      for (std::size_t i = 0; i < count; ++i) {
        lacks = std::max(lacks, fromRight ? pens[i] + got.at(i).advance - page - margin : -pens[i] - margin);
      }
    }
    return std::clamp<std::int64_t>(std::min(lacks, std::min(sides.rest, sides.first) - (page / 10)), 0, page);
  };

  // Checks the markers of the current block, whose lines are at `sides`, moved
  // in by `in`. Like movedIn(), call it directly after askRun().
  const auto askMarkers = [&](const PlainSides& sides, std::int64_t marginLeft, std::int64_t marginRight,
                              std::int64_t in, bool besideCapital) {
    std::array<ListMarker, bn::layout::kMostMarkers> got;
    const std::size_t count = setting.Markers(block, lastStyle, besideCapital, got);
    const std::vector<WantedMarker> wanted = wantedMarkers(marginLeft, marginRight);
    BN_FUZZ_CHECK(count == wanted.size(), "a block has markers otherwise than its record and the image say");
    if (count == 0 || count != wanted.size()) {
      return;
    }
    const std::vector<std::int64_t> pens =
        plainPens(wanted, std::span<const ListMarker>(got).first(count), sides, in, besideCapital);
    const bn::layout::BlockPlace place = setting.PlaceOf(block);
    for (std::size_t i = 0; i < count; ++i) {
      const ListMarker& marker = got.at(i);
      BN_FUZZ_CHECK(marker.Text() == wanted[i].text && marker.style == lastStyle,
                    "a marker is not its record's, or not in the block's own face");
      BN_FUZZ_CHECK(marker.pen == pens[i],
                    "a marker does not stand a space beyond the first line or the drop cap, the marker before it or "
                    "its item");
      if (margin != bn::layout::kAnyMargin) {
        const std::int64_t past =
            block.style.direction != 0 ? std::int64_t{marker.pen} + marker.advance - page : -std::int64_t{marker.pen};
        BN_FUZZ_CHECK(past <= margin || std::min(place.firstWidth, place.restWidth) == page / 10,
                      "a marker reaches past the room beside the page, and its lines could be moved further in");
      }
      // A disc, a circle, or a square is text only if the block's own face has a
      // glyph for it. The fallback face does not matter.
      const bn::epub::StyleMarker kind = wanted[i].kind;
      const std::uint32_t symbol = kind == bn::epub::StyleMarker::kDisc     ? 0x2022U
                                   : kind == bn::epub::StyleMarker::kCircle ? 0x25E6U
                                   : kind == bn::epub::StyleMarker::kSquare ? 0x25AAU
                                                                            : 0U;
      bn::draw::Glyph glyph;
      const bool hasGlyph = measure.FaceOf(lastStyle).Find(symbol, glyph) && glyph.index != 0 && glyph.width != 0;
      if (!marker.picture) {
        BN_FUZZ_CHECK(symbol == 0 || hasGlyph, "a marker's shape is text that its face has no glyph for");
        const std::array<std::uint8_t, 1> ends{marker.size};
        std::array<std::uint16_t, 1> widths{};
        std::array<std::uint16_t, 1> hyphens{};
        measure.Measure(wanted[i].text, lastStyle, ends, widths, hyphens);
        BN_FUZZ_CHECK(marker.advance == widths[0] / FaceMeasure::kUnitsToAPixel, "a marker's text is not its width");
        continue;
      }
      BN_FUZZ_CHECK(symbol != 0 && !hasGlyph && marker.width != 0 && marker.height != 0,
                    "a marker is drawn as a picture that should not be, or of nothing");
    }
  };

  // Checks that the current block has no rule line. Then turns a copy of the
  // block into a rule, and checks its line. The function takes the rule's other
  // values from the block, so that the input needs no bytes for them. A
  // right-to-left block becomes a rule that the book centers, with the block's
  // space after as its width. Two amounts of the block's space before are the
  // position and the width of the rule's table cell.
  const auto askRule = [&]() {
    bn::layout::RuleLine line;
    BN_FUZZ_CHECK(!setting.Rule(block, lineHeight, 0, 0, line), "a block that is no rule has a rule's line");
    SegmentBlock rule = block;
    rule.kind = std::to_underlying(bn::epub::SegmentBlockKind::kRule);
    rule.style.breaking = bn::epub::kBreakRuleLine;
    const bool centred = block.style.direction != 0;
    if (centred) {
      rule.style.has = static_cast<std::uint16_t>(rule.style.has | bn::epub::kBlockWidth);
      rule.style.breaking = static_cast<std::uint16_t>(rule.style.breaking | bn::epub::kBreakCentred);
      rule.style.width = block.style.spaceAfter;
    }
    const bn::layout::BlockPlace place = setting.PlaceOf(rule);
    for (const bool inRow : {false, true}) {
      const auto columnsAt = static_cast<std::uint16_t>(inRow ? block.style.spaceBefore.px : 0);
      const auto columns = static_cast<std::uint16_t>(inRow ? block.style.spaceBefore.em : 0);
      constexpr std::int64_t kUnit = bn::layout::FaceMeasure::kUnitsToAPixel;
      const std::int64_t from = columns != 0 ? columnsAt / kUnit : place.restLeft;
      const std::int64_t between = columns != 0 ? columns / kUnit : place.restWidth;
      const std::int64_t wide =
          centred ? std::min<std::int64_t>(setting.Pixels(rule.style.width), between) : between / 4;
      const bool shown = setting.Rule(rule, lineHeight, columnsAt, columns, line);
      BN_FUZZ_CHECK(shown == (wide > 0), "a rule shown as a line has none, or one of no width");
      if (!shown) {
        continue;
      }
      const std::int64_t left = std::int64_t{line.left} - from;
      const std::int64_t right = between - left - line.width;
      BN_FUZZ_CHECK(line.width == wide && left >= 0 && right >= 0 && (right - left == 0 || right - left == 1),
                    "a rule's line is not as wide as it should be, or not in the middle of its sides or its cell's");
      const std::int64_t thick = std::clamp<std::int64_t>(setting.Pixels({.em = 0, .px = 8, .percent = 0}), 1, 255);
      BN_FUZZ_CHECK(line.thickness == thick, "a rule's line is not a CSS pixel thick");
      BN_FUZZ_CHECK(lineHeight < line.thickness ? line.top == 0 : line.top + line.thickness <= lineHeight,
                    "a rule's line is not within its line");
    }
  };

  // The block for queries before the input's first record. Its record specifies
  // nothing.
  BlockMeasures before;
  setting.MeasureBlock(block, before);
  lineHeight = before.lineHeight;
  askRun(RunStyle{});

  // Checks the picture as a drop cap of the current block.
  const auto askDroppedPicture = [&](const bn::layout::DeclaredPicture& said) {
    const std::uint32_t set = setting.FacesSet();
    const std::uint32_t givenUpBefore = setting.RunsGivenUp();
    bn::layout::DroppedCapital capital;
    const bool dropped = setting.Dropped(block, {.picture = said}, capital);
    bn::layout::DroppedMeasures told;
    setting.MeasureDropped(block, {.picture = said}, told);
    BN_FUZZ_CHECK(setting.FacesSet() == set && setting.RunsGivenUp() == givenUpBefore,
                  "asking of a picture that may be dropped changed the measure's numbers");
    BN_FUZZ_CHECK(
        told.lines == capital.lines &&
            told.width == std::min<std::uint32_t>(std::uint32_t{capital.width} * FaceMeasure::kUnitsToAPixel, 65535),
        "the pager is told otherwise than what the picture comes to");
    if (!dropped) {
      BN_FUZZ_CHECK(capital.lines == 0 && capital.width == 0, "a picture that is not dropped stands beside lines");
      return;
    }
    const bn::epub::SegmentPicture* const picture = said.file;
    BN_FUZZ_CHECK(picture != nullptr && picture->sized && picture->width != 0 && picture->height != 0,
                  "a picture of no size was dropped");
    // The size at which the book shows the picture, in CSS pixels. A length is in
    // 64ths of an em, here of 16 pixels, and in 8ths of a pixel.
    const auto declared = [](const StyleLength& length) {
      const std::int64_t eighths = (std::int64_t{length.em} * 2) + length.px;
      return eighths >= 4 ? (eighths + 4) / 8 : std::int64_t{0};
    };
    const std::int64_t own = picture->height;
    const std::int64_t across = picture->width;
    std::int64_t shownHigh = declared(said.height) > 0 ? declared(said.height) : own;
    if (declared(said.width) > 0) {
      const std::int64_t fromWidth = ((own * declared(said.width)) + (across / 2)) / across;
      shownHigh = declared(said.height) > 0 ? std::min(fromWidth, declared(said.height)) : fromWidth;
    }
    shownHigh = std::max<std::int64_t>(shownHigh, 1);
    const std::int64_t shownWide = std::max<std::int64_t>(((across * shownHigh) + (own / 2)) / own, 1);
    const std::int64_t asLetter = (shownHigh * 1000) / 16;
    const int lines = shownWide > 160 || asLetter < 1800 ? 0 : asLetter <= 4000 ? 2 : 3;
    BN_FUZZ_CHECK(lines != 0 && capital.lines == lines,
                  "a picture stands beside other lines than its size in the book calls for");
    BN_FUZZ_CHECK(capital.below == std::int32_t{lines - 1} * lineHeight && capital.down > capital.below,
                  "a picture does not stand on the last of its lines, or does not reach above the first baseline");
    BN_FUZZ_CHECK(capital.glyphs == 0, "a picture has glyphs");
    BN_FUZZ_CHECK(capital.across == std::max<std::int64_t>(((across * capital.down) + (own / 2)) / own, 1),
                  "a picture that is dropped does not keep its shape");
    const std::int64_t step = plain.StepFor(block.style.size, 1000);
    BN_FUZZ_CHECK(capital.width == capital.across + ((step + 1) / 3),
                  "the lines beside a picture are not narrower by it and a third of the step");
    const std::int64_t rest = SidesOf(page, setting.Pixels(block.style.marginLeft),
                                      setting.Pixels(block.style.marginRight), 0, false, spacing)
                                  .rest;
    BN_FUZZ_CHECK(rest >= (page / 10) + capital.width,
                  "the lines beside a picture are narrower than a tenth of the page");
  };

  // Checks `bytes` in the style `run` as a drop cap of the current block.
  const auto askCapital = [&](const RunStyle& run, std::span<const std::uint8_t> bytes) {
    const std::string_view capital(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const std::uint32_t set = setting.FacesSet();
    const std::uint32_t givenUpBefore = setting.RunsGivenUp();
    bn::layout::DroppedCapital letter;
    const bool dropped = setting.Dropped(block, {.letters = capital, .run = run}, letter);
    bn::layout::DroppedMeasures told;
    setting.MeasureDropped(block, {.letters = capital, .run = run}, told);
    BN_FUZZ_CHECK(setting.FacesSet() == set && setting.RunsGivenUp() == givenUpBefore,
                  "asking of a capital changed the measure's numbers");
    BN_FUZZ_CHECK(fonts.Held() <= FontImage::kMostHeld, "more faces are held than may be");
    BN_FUZZ_CHECK(told.lines == letter.lines && told.width == letter.width * FaceMeasure::kUnitsToAPixel,
                  "the pager is told otherwise than what the capital comes to");
    if (!dropped) {
      BN_FUZZ_CHECK(letter.lines == 0, "a capital that is not dropped stands beside lines");
      return;
    }
    const std::vector<std::uint32_t> characters = CharactersWithOutlines(bytes);
    const Made face = plain.FaceFor(block.style.size, run);
    const std::uint8_t lines = run.size < 1800 ? 0 : run.size <= 4000 ? 2 : 3;
    BN_FUZZ_CHECK(which == 0 && any && (face.kind == 0 || face.kind == 1) && !characters.empty() &&
                      characters.size() <= 3 && lines != 0,
                  "a capital was dropped that the rules do not allow");
    BN_FUZZ_CHECK(letter.glyphs == characters.size() && letter.down == 0,
                  "a capital has other glyphs than its characters");
    BN_FUZZ_CHECK(letter.below == std::int32_t{lines - 1} * lineHeight,
                  "a capital does not stand on the last line that its size calls for");
    const std::int64_t step = plain.StepFor(block.style.size, 1000);
    BN_FUZZ_CHECK(letter.across > 0 && letter.width == letter.across + ((step + 1) / 3),
                  "the lines beside a capital are not narrower by its ink and a third of the step");
    const std::int64_t narrowest = page / 10;
    const std::int64_t rest = SidesOf(page, setting.Pixels(block.style.marginLeft),
                                      setting.Pixels(block.style.marginRight), 0, false, spacing)
                                  .rest;
    BN_FUZZ_CHECK(rest >= narrowest + letter.width, "the lines beside a capital are narrower than a tenth of the page");
    BN_FUZZ_CHECK(letter.size > 0 && letter.size <= bn::draw::LetterPainter::kMostSize && letter.face.Valid(),
                  "a capital has no size, or no face");
    std::int64_t tail = 0;  // The distance from the baseline to the bottom of the ink.
    std::int64_t leftmost = letter.across;
    // The rows of the letter and of the marks on it, and its middle, doubled.
    std::int64_t top = 0;
    std::int64_t bottom = 0;
    std::int64_t middle = 0;
    bool onLetter = false;
    for (std::size_t i = 0; i < letter.glyphs; ++i) {
      const std::expected<bn::draw::LetterMeasures, bn::draw::LetterStatus> measured =
          bn::draw::LetterPainter::Measure(letter.glyph.at(i), letter.face.Units(), letter.size);
      BN_FUZZ_CHECK(measured.has_value(), "a capital's glyph cannot be drawn at its size");
      const bn::draw::LetterMeasures& glyph = *measured;
      const std::int64_t left = std::int64_t{letter.pen.at(i)} + glyph.left;
      const std::int64_t up = letter.up.at(i);
      const bool mark = characters[i] == kAcute || characters[i] == kDotBelow;
      BN_FUZZ_CHECK(mark || up == 0, "a letter of a capital is off its baseline");
      BN_FUZZ_CHECK(left + glyph.width <= letter.across, "a capital's ink goes further than it is said to");
      if (glyph.width == 0) {
        continue;
      }
      leftmost = std::min(leftmost, left);
      tail = std::max(tail, std::int64_t{glyph.height} - glyph.top - up);
      if (!mark) {
        top = glyph.top;
        bottom = top - glyph.height;
        middle = (2 * left) + glyph.width;
        onLetter = true;
      } else if (onLetter) {
        const std::int64_t markTop = glyph.top + up;
        const std::int64_t markBottom = markTop - glyph.height;
        BN_FUZZ_CHECK(characters[i] == kAcute ? markBottom >= top : markTop <= bottom,
                      "a mark of a capital overlaps its letter, or a mark on the same side");
        // An italic's marks are to the side of the middle.
        BN_FUZZ_CHECK(
            (letter.face.Style() & bn::draw::kItalic) != 0 || std::abs((2 * left) + glyph.width - middle) <= 1,
            "a mark of a capital is not on the middle of its letter");
        top = std::max(top, markTop);
        bottom = std::min(bottom, markBottom);
      }
    }
    BN_FUZZ_CHECK(leftmost == 0 || leftmost == letter.across, "a capital's ink does not begin where it stands");
    // Adds a line for each line that the tail reaches into. The text of the
    // next line begins below the drop cap's baseline. The distance is the line
    // height minus the face's ascent, or the face's descent if that is more.
    // Every face from ImageOf() has the default ascent and descent of an
    // ImageFace.
    const bn::test::ImageFace text;
    const std::int64_t clearance = std::max<std::int64_t>({std::int64_t{lineHeight} - text.ascent, text.descent, 0});
    std::int64_t beside = lines;
    while (beside < 255 && tail > clearance + ((beside - lines) * std::int64_t{lineHeight})) {
      ++beside;
    }
    BN_FUZZ_CHECK(letter.lines == beside, "a capital stands beside other lines than its size and its tail call for");
  };

  for (std::size_t things = 0; things < kMostThings && !input.Empty(); ++things) {
    const std::uint8_t what = input.Byte();
    switch (what & 3U) {
      case 0: {
        block = SegmentBlock{};
        block.style.size = static_cast<std::uint16_t>(input.Number16());
        const std::uint8_t form = input.Byte();
        block.style.has =
            static_cast<std::uint16_t>(bn::epub::kBlockSize | ((form & 1U) != 0 ? bn::epub::kBlockLineHeight : 0U));
        block.style.lineMultiple = (form & 2U) != 0 ? static_cast<std::uint16_t>(input.Number16()) : 0;
        if ((form & 4U) != 0) {
          block.kind = std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
          block.level = 1;
        }
        block.style.lineHeight = LengthFrom(input);
        block.style.indent = LengthFrom(input);
        block.style.marginLeft = LengthFrom(input);
        block.style.marginRight = LengthFrom(input);
        block.style.spaceBefore = LengthFrom(input);
        block.style.spaceAfter = LengthFrom(input);
        const std::uint32_t formBits = form;
        block.style.direction = static_cast<std::uint8_t>(formBits >> 7U);
        const bool centered = (what & 4U) != 0;
        const bool bookJustifies = (what & 8U) != 0;
        if (bookJustifies) {
          block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockAlign);
          block.style.align = bn::epub::AlignNumber(bn::epub::StyleAlign::kJustify);
        }
        if (centered) {
          block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockWidth);
          block.style.breaking = bn::epub::kBreakCentred;
          block.style.width = block.style.spaceAfter;
        }
        const bool dropCap = (what & 16U) != 0;
        if (dropCap) {
          block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockBreaking);
          block.style.breaking =
              static_cast<std::uint16_t>(std::uint32_t{block.style.breaking} | (1U << bn::epub::kBreakDroppedShift));
        }
        if (((formBits >> 3U) & 15U) != 0) {
          block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockMarker);
          block.style.marker = static_cast<std::uint8_t>(((formBits >> 3U) & 15U) - 1U);
          block.style.markerNumber = input.Number16() | (input.Number16() << 16U);
          block.style.outerMarkers =
              static_cast<std::uint8_t>(std::min<std::size_t>(input.Byte() & 3U, bn::epub::kMostOuterMarkers));
          for (std::size_t i = 0; i < block.style.outerMarkers; ++i) {
            bn::epub::OuterMarker& outer = block.style.outer.at(i);
            outer.marker = static_cast<std::uint8_t>(input.Byte() & 15U);
            outer.number = input.Number16();
            outer.offset = LengthFrom(input);
          }
        }
        BlockMeasures measures;
        setting.MeasureBlock(block, measures);
        lineHeight = measures.lineHeight;
        taken.clear();
        known = !aFaceAtATime;

        // For a centered block, the setting adds half of the remaining width to
        // each margin, and the odd pixel to the right margin. It then clamps
        // the margins.
        std::int64_t marginLeft = setting.Pixels(block.style.marginLeft);
        std::int64_t marginRight = setting.Pixels(block.style.marginRight);
        const std::int64_t spare = page - marginLeft - marginRight - setting.Pixels(block.style.width);
        if (centered && spare > 0) {
          marginLeft += spare / 2;
          marginRight += spare - (spare / 2);
        }
        const PlainSides sides = SidesOf(page, marginLeft, marginRight, setting.Pixels(block.style.indent),
                                         block.style.direction != 0, spacing);
        // If the least line height is greater than the most, the least applies.
        // A line height of zero in the record means `normal`.
        const std::uint16_t step = any ? plain.StepFor(block.style.size, 1000) : 0;
        const auto ofStep = [step](std::int64_t thousandths) {
          return ((std::int64_t{step} * thousandths) + 500) / 1000;
        };
        std::int64_t high = any ? LineOf({.kind = plain.reader, .style = 0, .size = step}) : 0;
        if ((form & 1U) != 0 && (block.style.lineMultiple != 0 || !block.style.lineHeight.IsZero())) {
          high = block.style.lineMultiple != 0 ? ofStep(block.style.lineMultiple)
                                               : std::int64_t{setting.Pixels(block.style.lineHeight)};
          if (spacing.mostLineHeight != bn::layout::kNoSpacingLimit) {
            high = std::min(high, ofStep(spacing.mostLineHeight));
          }
          high = std::max(high, ofStep(spacing.leastLineHeight));
        }
        BN_FUZZ_CHECK(measures.lineHeight >= 1 && measures.lineHeight == std::clamp<std::int64_t>(high, 1, 65535),
                      "a block's lines are not as high as its record, the reader's face and the limits say");
        const std::int64_t mostSpace = std::min<std::int64_t>(Share(spacing.mostSpace, pageHeight, 65535), 65535);
        BN_FUZZ_CHECK(
            measures.spaceBefore == std::clamp<std::int64_t>(setting.Pixels(block.style.spaceBefore), 0, mostSpace) &&
                measures.spaceAfter == std::clamp<std::int64_t>(setting.Pixels(block.style.spaceAfter), 0, mostSpace),
            "the space above or below a block is not its length, held to its limit");
        askRun(RunStyle{});
        const std::int64_t in = movedIn(sides, marginLeft, marginRight);
        const std::int64_t leftIn = block.style.direction != 0 ? 0 : in;
        BN_FUZZ_CHECK(measures.restWidth == (sides.rest - in) * 4 && measures.firstWidth == (sides.first - in) * 4 &&
                          measures.left == (sides.restLeft + leftIn) * 4,
                      "a block's lines are not as wide as the page less its margins and indent, as they are held, "
                      "and less what an item's marker lacks of the room beside it");
        const bn::layout::BlockPlace place = setting.PlaceOf(block);
        BN_FUZZ_CHECK(place.restLeft == sides.restLeft + leftIn && place.firstLeft == sides.firstLeft + leftIn &&
                          place.restWidth == sides.rest - in && place.firstWidth == sides.first - in,
                      "a block's lines do not stand where its margins and indent, as they are held, and its marker "
                      "say");
        const bool heading = block.kind == std::to_underlying(bn::epub::SegmentBlockKind::kHeading);
        const bool justified = chosen.justification != Justification::kRagged &&
                               (bookJustifies || (chosen.justification == Justification::kJustified && !heading));
        BN_FUZZ_CHECK((place.align == bn::layout::LineAlign::kJustified) == justified,
                      "a block's lines are justified other than as the book and the reader's choice say");
        const HyphenGaps& gaps = justified ? chosen.justifiedHyphens : chosen.raggedHyphens;
        BN_FUZZ_CHECK(measures.hyphenPenalty == SquareOfGap(gaps.hyphen, step) &&
                          measures.hyphenCosts.inARow == SquareOfGap(gaps.inARow, step) &&
                          measures.hyphenCosts.beforeLastLine == SquareOfGap(gaps.beforeLastLine, step),
                      "a block's costs of hyphens are not the squares of the gaps chosen for its alignment, at its "
                      "step");
        askMarkers(sides, marginLeft, marginRight, in, false);
        if (dropCap) {
          askMarkers(sides, marginLeft, marginRight, in, true);
        }
        askRule();
        break;
      }
      case 1: {
        RunStyle run = RunFrom(input);
        run.language = static_cast<std::uint8_t>(what >> 2U);
        askRun(run);
        break;
      }
      case 2: {
        const StyleLength width = LengthFrom(input);
        const StyleLength height = LengthFrom(input);
        bn::epub::SegmentPicture picture;
        picture.width = static_cast<std::uint16_t>(input.Number16());
        picture.height = static_cast<std::uint16_t>(input.Number16());
        const std::uint8_t of = input.Byte();
        picture.sized = (of & 2U) != 0;
        const bool given = (of & 1U) != 0;
        const bn::layout::DeclaredPicture said{.width = width, .height = height, .file = given ? &picture : nullptr};
        const std::uint16_t high = setting.PictureHeight(block, said);
        BN_FUZZ_CHECK(high >= 1 && high <= std::max<std::uint16_t>(pageHeight, 1),
                      "a picture is higher than the page, or has no height");
        // At this height, a picture of a known size is no wider than the
        // block's first line, unless it is so wide that the setting made it one
        // pixel high.
        if (given && picture.sized && picture.width != 0 && picture.height != 0 && high > 1) {
          const std::uint32_t wide = ((std::uint32_t{picture.width} * high) + (picture.height / 2U)) / picture.height;
          BN_FUZZ_CHECK(wide <= std::max<std::uint32_t>(setting.PlaceOf(block).firstWidth, 1),
                        "a picture is wider than its block's first line");
        }
        askDroppedPicture(said);
        break;
      }
      default:
        if ((what & 0x0CU) == 8U) {
          const RunStyle run = RunFrom(input);
          const std::span<const std::uint8_t> capital =
              input.Take(std::min<std::size_t>(input.Byte(), bn::layout::ChapterPager::kMostCapitalBytes));
          askCapital(run, capital);
        } else if ((what & 0x14U) == 0x10U) {
          const std::size_t count = input.Byte() & 31U;
          languages.told = true;
          for (std::size_t i = 0; i < tables.size(); ++i) {
            languages.tables.at(i) = TagFrom(input);
            tables.at(i) = bn::test::PlainHyphenTable({"1a"}, 1, 1, {}, languages.tables.at(i));
            BN_FUZZ_CHECK(hyphenators.at(i).Open(tables.at(i)) == bn::layout::HyphenStatus::kOk &&
                              hyphenators.at(i).Language() == languages.tables.at(i),
                          "a table made here would not open, or says another language");
          }
          languages.fallback = TagFrom(input);
          languages.book = TagFrom(input);
          languages.chapter.clear();
          for (std::size_t i = 0; i < count; ++i) {
            languages.chapter.push_back(TagFrom(input));
          }
          const std::vector<std::string_view> tags(languages.chapter.begin(), languages.chapter.end());
          setting.HyphenateIn(bn::layout::ChapterHyphenators(hyphenators, languages.fallback, languages.book, tags));
        } else if ((what & 4U) != 0) {
          fonts.ReleaseFaces();
          setting.Forget();
          for (std::uint16_t number = 0; number < FaceSetting::kMostFaces; ++number) {
            BN_FUZZ_CHECK(!measure.FaceOf(number).Valid(), "a number has a face after they were forgotten");
          }
          // After this, the setting can reuse the style numbers of the block's
          // earlier runs. The target does not track them.
          known = false;
          counted = false;
        } else if ((what & 0xE0U) == 0xE0U) {
          // Choose() also forgets the faces, and the target does not track the
          // style numbers that the setting assigns after that.
          const std::uint32_t limits = input.Byte();
          spacing = kSpacings.at(limits & 3U);
          chosen.spacing = spacing;
          const auto costs = [](std::uint32_t at, const HyphenGaps& reader) {
            return at == 0 ? reader : kOtherHyphenGaps.at(at - 1);
          };
          chosen.raggedHyphens = costs((limits >> 2U) & 3U, bn::layout::kRaggedHyphens);
          chosen.justifiedHyphens = costs((limits >> 4U) & 3U, bn::layout::kJustifiedHyphens);
          chosen.justification = std::array<Justification, 4>{Justification::kAsTheBook, Justification::kRagged,
                                                              Justification::kJustified, Justification::kAsTheBook}
                                     .at(limits >> 6U);
          fonts.ReleaseFaces();
          BN_FUZZ_CHECK(setting.Choose(chosen) == any, "choosing other limits changed what could be read");
          // Measures the block again, as the pager does after the reader makes
          // a choice, because the new limits can change its line height.
          BlockMeasures again;
          setting.MeasureBlock(block, again);
          lineHeight = again.lineHeight;
          known = false;
          counted = false;
        } else {
          const StyleLength length = LengthFrom(input);
          const std::int64_t parts = (std::int64_t{length.em} * plain.size * 100) +
                                     (std::int64_t{length.px} * plain.size * 50) +
                                     (std::int64_t{length.percent} * page);
          const std::int64_t pixels = setting.Pixels(length);
          BN_FUZZ_CHECK((pixels * 6400) - parts <= 3200 && parts - (pixels * 6400) < 3200,
                        "a length is not its three amounts added, to the nearest pixel");
        }
        break;
    }
  }
  if (counted && any) {
    BN_FUZZ_CHECK(setting.RunsGivenUp() == givenUp, "the runs set in their block's own face are miscounted");
    BN_FUZZ_CHECK(setting.RunsNotHeld() == 0, "a face could not be held in an image that is all held");
    BN_FUZZ_CHECK(setting.FacesSet() >= (givenUp != 0 ? FaceSetting::kMostFaces : 0U),
                  "numbers given faces are miscounted");
  }
  return 0;
}
