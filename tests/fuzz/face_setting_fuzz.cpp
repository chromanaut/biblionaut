// The fuzz target for the face setting (layout/face_setting.h), which
// measures a chapter's blocks in the faces of a fonts image: records of
// blocks and run styles with arbitrary contents, which the target queries in
// the order that the pager does, in images built for the target.
//
// The input:
//
//   byte 0   bit 0: the reader chose the sans, not the serif
//            bits 1, 2: the book's body class: undetermined, serif, sans
//            bits 3, 4: which of four images: one with a serif in four
//                   styles at three sizes, a sans in two styles and a
//                   monospace face at two of those sizes, a fallback face at
//                   two, and outlines of a T, a W, a Q with a tail and an
//                   opening quotation mark for the serif in regular and
//                   italic and the sans in regular; one with no regular serif, which records the
//                   underline and strike-through lines of its faces, some of
//                   zero thickness and some far too thick or too far from
//                   the baseline; one with a serif at more sizes than the
//                   setting keeps as steps; and one with a fallback face and
//                   nothing else
//            bit 5: the target reads the image one face at a time, with
//                   limited room for faces
//            bits 6, 7: the room the panel has beside the page's text: as
//                   much as any marker needs, none, 8 pixels or 24
//   byte 1   the size the reader requested, in pixels
//   2 bytes  the width of the page's text, in pixels
//   byte 4   the height of the page's text: eight times this byte
//   byte 5   the room for faces, where the target reads the image one face
//            at a time: 256 bytes times this byte
//
//   then queries, each a byte whose low two bits select its kind, followed
//   by what that kind needs:
//     0  a block's record: its size (2 bytes); which of its line height's
//        two forms it has, or neither, whether it is a heading, its marker
//        as a number of four bits (0 for none, and otherwise one more than
//        the marker's), and whether it is read from right to left (1); the
//        multiple (2); six lengths of three bytes each (the line height, the
//        indent, the two margins, the spaces before and after); and, for a
//        block with a marker, the item's number (4), and the outer markers:
//        how many, in the low two bits of a byte (1), and for each its marker
//        in the low four bits of a byte (1), its number (2) and its offset
//        (3). When the query byte's third bit is set, the book centers the
//        block at the width of its space after, when its fourth bit is set,
//        the book justifies the block, and when its fifth bit is set, the
//        record marks a drop cap. Right after the record, the target queries
//        the run whose style specifies nothing, as the pager does, and then
//        the block's markers, both in the first line and beside a drop cap.
//        Before the first record, the target queries a block whose record
//        specifies nothing.
//     1  a run of the block: its bits (1), its class in the low three bits
//        of a byte and its letter spacing in the other five (1), its size
//        (2); and its language, the number in the query byte's upper six
//        bits. The letter spacing is eight times the cube of those five bits
//        read as a signed number, in thousandths of the reader's size
//     2  a picture: its declared height (3), the picture's width and height
//        (2 each), and whether the setting knows of the picture and whether
//        the picture is sized (1)
//     3  a length in pixels (3); or, if the query byte's third bit is set,
//        the target releases the image's faces and the setting forgets
//        them; or, if its fourth bit is set, a drop cap of the block: the
//        style it is in, given as a run's (4), its length in bytes (1, at
//        most twelve), and those bytes; or, if neither is set and the fifth
//        bit is, the target passes a chapter's languages: how many tags the
//        chapter has (1, at most 31), and then the tags of the languages of
//        two hyphenators' tables, of the application's default language, of
//        the book's language and of each of the chapter's, each as its
//        length (1, at most 31) and its bytes; or, if none of those three
//        bits is set and the top three are, new limits on a book's spacing
//        and costs of hyphens (1): in its two low bits, the reader's limits,
//        none, or one of two sets that the target defines; in the next two,
//        the costs in ragged lines, and in the two after them the costs in
//        justified lines, each the reader's own, none, or one of two sets
//        that the target defines; and in the top two, how the reader chose
//        to justify lines: as in the book, ragged, justified, or as in the
//        book. These replace the limits, costs and choice in force, which
//        are the reader's own until then.
//
// What must hold:
//
//   - the steps are the smallest sizes at which the image has a regular face
//     of the reader's kind, no more of them than the setting keeps, and the
//     reader's size is the step nearest to the size the reader requested,
//     the smaller of two equally near steps. The setting rejects an image
//     with no such face, and then every run receives the number 0, which
//     has no face;
//   - a block's lines are a whole number of pixels wide, no wider than the
//     page and no narrower than a tenth of it:
//       - as wide as the page less the block's margins and indent, each
//         clamped to its limit;
//       - for a block that the book centers, with the room that its width
//         leaves divided between its margins before the setting clamps
//         them;
//       - and, for a list item whose markers would reach further past the
//         page's text than the room beside it, narrower by the shortfall of
//         the marker that reaches furthest, but no narrower than a tenth of
//         the page, with the markers measured in the number that the block's
//         own run received;
//   - a block's lines are at least a pixel high, and as high as the block's
//     multiple of its step or its length, clamped to their limits, which
//     are multiples of the step. Where the record specifies nothing, or a
//     line height of zero, they are as high as the reader's kind of face
//     makes them at the step;
//   - the spaces above and below a block are its lengths, clamped to their
//     limit, which is a share of the page;
//   - a block's lines are justified where the book justifies them, unless
//     the reader chose ragged lines, and where the reader chose justified
//     lines for a block that is not a heading;
//   - a block's costs of hyphens are the squares of the gaps that the
//     reader's choices state for justified lines in a justified block, and
//     for ragged lines in any other, in quarters of a pixel, at the block's
//     step;
//   - a length in pixels is within half a pixel of the sum of its three
//     amounts;
//   - a run receives one of the measure's numbers;
//   - a run in a heading receives no hyphenator, and no run receives one
//     before the target passes a chapter's languages. Otherwise a run
//     receives the first of the two hyphenators whose table's tag has the
//     primary subtag of the run's tag, or none if neither does. A run in
//     the book's own language receives the book's tag, or the default
//     language's where the book names none. Letters of either case match,
//     and a three-letter ISO 639-2 code matches its two-letter code, as a
//     simple reference computation from the tags determines;
//   - the number's face is the face that a simple reference computation of
//     the rules assigns the run, or the block's own face for a run that
//     would be the block's ninth face, with the image's fallback face of
//     the same size;
//   - the number stands where the rules place the run: a third of the
//     block's step plus a pixel up for raised text, and a fifth of the step
//     plus a pixel down for lowered text. A face at two heights counts as
//     two of the block's faces, and so does a face used both in small
//     capitals and not, or with two amounts of letter spacing. The number is
//     in small capitals as the run's style specifies, and has the run's
//     letter spacing: in proportion to the step that the run is laid out at
//     rather than the size it asks for, clamped to its limits, which are
//     shares of that step, and in whole pixels;
//   - the setting counts the runs that fall back to the block's own face
//     this way;
//   - a picture is at least a pixel high and no higher than the page;
//   - a block has a marker for each known marker that its record specifies,
//     its item's own and then its outer ones, where the image has steps. A
//     marker is its text, in the number that the block's own run received.
//     The item's own ends a space of that face before the start of the
//     first line, and an outer one a space before the start of its item, as
//     a simple reference computation holds the item's margin, or of the
//     marker before it, whichever is further out; or each begins a space
//     after the same ends in a block read from right to left. A marker is as
//     wide as its text measures, or it is a picture with a box, of a disc, a
//     circle or a square, exactly where the face itself has no glyph for
//     the marker, whatever the face's fallback has. No marker reaches past
//     the page's text further than the room beside it, unless its lines are
//     as narrow as they may be;
//   - a block that is not a rule has no rule line. The target queries each
//     block again as a rule shown as a line, which the book centers at the
//     length of its space after where the block is read from right to
//     left. That rule has a line if the line has a width: centered between
//     the block's sides and within them, a quarter of the width between
//     them or the width at which the book centers it and no wider than the
//     sides allow, one CSS pixel thick, and within its line;
//   - a run's number has the underline and strike-through lines that its
//     face's font draws, where the image records them, and otherwise an
//     underline a tenth of the face's size below the baseline and a
//     strike-through line at three fifths of its x-height, each a CSS pixel
//     thick. Each line is clamped to between one pixel and a quarter of the
//     size thick, and to no further from the baseline than the size. A
//     number without a face has no lines;
//   - a block has a drop cap only where the rules allow one: its size is at
//     least twice its block's, and it has at most three characters, each
//     with an outline in the face that its style resolves to. The drop cap
//     then stands on the last of the lines that its size requires, with its
//     ink beginning where it stands. It stands beside those lines, and one
//     more for each line that its tail reaches into. The lines beside it are
//     narrower than the block's lines after its first by its ink and a
//     third of the block's step, and no narrower than a tenth of the page.
//     The setting reports the same to the pager, and querying a drop cap
//     changes none of the measure's numbers;
//   - in an image that the target reads one face at a time, a number's face
//     is one that the image holds, or none, and the image holds no more
//     faces than it may.
//
// The simple reference computations share no code with the code under test.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

// The most queries an input makes.
constexpr std::size_t kMostThings = 2048;

// A face of an image that the target builds.
struct Made {
  std::uint8_t kind = 0;  // 0 serif, 1 sans, 2 monospace, 3 fallback.
  std::uint8_t style = 0;
  std::uint16_t size = 0;

  bool operator==(const Made&) const = default;
};

// The distance between baselines that a face built here records.
constexpr std::uint16_t LineOf(const Made& face) { return static_cast<std::uint16_t>(face.size + 10 + face.kind); }

using Faces = std::vector<Made>;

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

// The characters the first image has outlines of.
constexpr std::uint32_t kQuote = 0x201C;

std::vector<std::uint8_t> BoxOutline(int left, int bottom, int right, int top) {
  return bn::test::OutlineOf({bn::test::BoxContour(left, bottom, right, top)});
}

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
    // Lines of every kind that a font may record: some specific to each
    // face, some of zero thickness, which the image treats as not recorded,
    // and some far too thick or far from the baseline.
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
    // A capital with a tail: its box reaches 300 units below the baseline.
    face.glyphs['Q'] = {.advance = 700, .bytes = BoxOutline(100, -300, 600 + wider, 700)};
    faces2.push_back(face);
  }
  return bn::test::WithOutlines(bn::test::FontImageBytes(made), faces2);
}

bool Has(const Faces& faces, const Made& face) { return std::find(faces.begin(), faces.end(), face) != faces.end(); }

// How many characters a drop cap has, where each has an outline in the
// first image; 0 if any does not.
std::size_t CharactersWithOutlines(std::span<const std::uint8_t> bytes) {
  std::size_t characters = 0;
  while (!bytes.empty()) {
    if (bytes.size() >= 3 && bytes[0] == 0xE2 && bytes[1] == 0x80 && bytes[2] == 0x9C) {
      bytes = bytes.subspan(3);
    } else if (bytes[0] == 'T' || bytes[0] == 'W' || bytes[0] == 'Q') {
      bytes = bytes.subspan(1);
    } else {
      return 0;
    }
    ++characters;
  }
  return characters;
}

// ---- A simple reference computation of the rules ----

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
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    steps.resize(std::min(steps.size(), FaceSetting::kMostSteps));
    size = steps.empty() ? 0 : Nearest(static_cast<double>(asked));
  }

  // The step nearest to `wanted` pixels, the smaller of two equally near.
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

  // In whole thousandths of a pixel, as layout/face_setting.h states that the
  // setting computes the size.
  std::uint16_t StepFor(std::uint16_t blockSize, std::uint16_t runSize) const {
    const std::uint64_t thousandths = (std::uint64_t{size} * blockSize * runSize) / 1000U;
    return Nearest(static_cast<double>(thousandths) / 1000.0);
  }

  // How far a run stands above the baseline: each third or fifth of the
  // block's step to the nearest pixel.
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

// The limits on a book's spacing, as byte 0 chooses them: the reader's own;
// none; limits whose lower limit on line height is greater than their upper
// limit; and limits that apply to some things and not others, and limit an
// indent to zero.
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

// What ending lines with hyphens costs, as the same byte chooses it where it
// does not choose the reader's own: nothing; and two sets of gaps from the
// smallest to the largest, some of whose squares are more than 32 bits hold
// at a large step.
constexpr std::array<HyphenGaps, 3> kOtherHyphenGaps = {
    HyphenGaps{}, HyphenGaps{.hyphen = 1, .inARow = 65535, .beforeLastLine = 2000},
    HyphenGaps{.hyphen = 30000, .inARow = 0, .beforeLastLine = 500}};

// The square of a gap of `thousandths` of `size` pixels, in quarters of a
// pixel, or the largest number 32 bits hold where it is larger.
std::uint32_t SquareOfGap(std::uint16_t thousandths, std::uint16_t size) {
  const std::uint64_t quarters = (std::uint64_t{size} * 4U * thousandths) / 1000U;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(quarters * quarters, UINT32_MAX));
}

// `thousandths` thousandths of `whole`, with the remainder dropped; or
// `none` for a limit that is switched off.
std::int64_t Share(std::uint16_t thousandths, std::int64_t whole, std::int64_t none) {
  return thousandths == bn::layout::kNoSpacingLimit ? none : (whole * thousandths) / 1000;
}

// The letter spacing, in pixels, of a run whose record declares `thousandths`
// of the reader's size, whose size and whose block's size are multiples in
// thousandths, and which is laid out at `step`. Each amount is rounded to the
// nearest pixel, halves up. The function works in whole numbers: a double
// holds the run's size in thousandths only approximately, so an amount of
// exactly a whole number of pixels and a half can come out just short of the
// half, and round down.
std::int32_t LetterSpacingFor(std::int16_t thousandths, std::uint16_t blockSize, std::uint16_t runSize,
                              std::uint16_t step, const SpacingLimits& limits) {
  // `over` divided by a positive `under`, rounded to the nearest whole number,
  // halves up: the quotient rounded down, and one more where the remainder is
  // at least half of `under`.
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
  // The run's size, in millionths of the reader's size.
  const std::int64_t asked = std::max<std::int64_t>(std::int64_t{blockSize} * runSize, 1);
  const std::int64_t pixels = nearest(std::int64_t{thousandths} * step * 1000, asked);
  return static_cast<std::int32_t>(
      std::clamp(pixels, -limit(limits.mostLetterTightening), limit(limits.mostLetterSpacing)));
}

// Where a block's lines lie on a page `page` pixels wide, given its margins
// and indent in pixels: each margin is between zero and its limit, and the
// indent is clamped to its own limit and added to the margin on the side
// where lines start, reaching back at most to the page's edge. No line is
// narrower than a tenth of the page, and the left margin and the first
// line's margin on its start side are kept as far as that allows.
struct PlainSides {
  std::int64_t rest = 0;
  std::int64_t first = 0;
  std::int64_t restLeft = 0;
  std::int64_t firstLeft = 0;
};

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

// A run's style, as the two queries that have one store it.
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

// Which hyphenator each run should receive, by a simple reference
// computation from the languages that the target passed.
struct PlainLanguages {
  bool told = false;
  std::array<std::string, 2> tables;  // The tags that the hyphenators' tables name.
  std::string fallback;
  std::string book;
  std::vector<std::string> chapter;

  // A tag's primary subtag in lowercase: what comes before its first hyphen
  // or underscore. A three-letter code that has a two-letter code becomes
  // that code, which the function finds by searching the list one code at a
  // time.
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

  // Which of the two hyphenators, or none (2).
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
  // The reader's own limits, until a query chooses others.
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
  // Two hyphenators, whose tables name their languages once the target
  // passes a chapter's languages.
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
  // The faces for which the block's runs have numbers, each with its
  // vertical position.
  struct Taken {
    Made face;
    std::int32_t rise = 0;
    bool smallCapitals = false;
    bool oldstyleFigures = false;
    std::int32_t letterSpacing = 0;

    bool operator==(const Taken&) const = default;
  };
  std::vector<Taken> taken;
  bool known = !aFaceAtATime;  // The target can compute which face each number has.
  bool counted = known;
  std::uint32_t givenUp = 0;

  PlainLanguages languages;
  std::uint16_t lastStyle = 0;  // The number that the last run queried received.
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
    // Its underline and strike-through lines: the face's, as the image
    // records them or as computed from its size and x-height, clamped within
    // its size; none without a face.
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
    if (std::find(taken.begin(), taken.end(), want) == taken.end()) {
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

  // The current block's markers that have text, from its item's own outward:
  // each with its marker, its text, and, for an outer one, the start side of
  // its item before the lines are moved in, from the block's margins
  // `marginLeft` and `marginRight` before they are held.
  struct WantedMarker {
    bn::epub::StyleMarker kind = bn::epub::StyleMarker::kNone;
    std::string text;
    bool own = false;
    std::int64_t side = 0;
  };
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

  // Where the setting places those markers, as wide as `got` says each is,
  // with the lines moved in by `in` from `sides`: each a space beyond the
  // start of the first line (or of the later lines, beside a drop cap), of the
  // marker before it, or of its item, whichever is furthest out.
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

  // How far the setting moves the current block's lines in for its markers,
  // where `sides` holds the widths (`rest` and `first`) that its margins and
  // indent leave them: by as much as the room beside the page falls short of
  // the marker that reaches furthest (measured in the number that the
  // block's run whose style specifies nothing received), but no further than
  // leaves the lines a tenth of the page. Where the record marks a drop cap, the
  // markers have room both in the first line and beside the capital.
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

  // Queries the current block's markers, in the number that the block's run
  // whose style specifies nothing received, where its lines were moved in by
  // `in` from `sides`: beside a drop cap, or in the first line.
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
      // A shape is text where the block's own face has a glyph for it,
      // whatever the fallback face has, and a picture with a box where the
      // face has none.
      const bn::epub::StyleMarker kind = wanted[i].kind;
      const std::uint32_t symbol = kind == bn::epub::StyleMarker::kDisc     ? 0x2022U
                                   : kind == bn::epub::StyleMarker::kCircle ? 0x25E6U
                                   : kind == bn::epub::StyleMarker::kSquare ? 0x25AAU
                                                                            : 0U;
      bn::draw::Glyph glyph;
      const bool hasGlyph = measure.FaceOf(lastStyle).Find(symbol, glyph) && glyph.index != 0 && glyph.width != 0;
      if (!marker.picture) {
        BN_FUZZ_CHECK(symbol == 0 || hasGlyph, "a marker's shape is text that its face has no glyph for");
        // As wide as its text measures.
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

  // Queries the rule line of the current block, which is never a rule, and
  // of the same block queried as a rule that the book shows as a line. The
  // book centers that rule at the length of the space after it where the
  // block is read from right to left. The target queries the line between
  // the block's sides, and in a row of a table, in the columns that the two
  // numbers of the space before it specify, whatever they are. So every
  // seed queries rules without needing any more bytes.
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

  // A block whose record specifies nothing, for whatever the target queries
  // before the input's first block.
  BlockMeasures before;
  setting.MeasureBlock(block, before);
  lineHeight = before.lineHeight;
  askRun(RunStyle{});

  // The same picture as a drop cap: what the setting promises of one that it
  // drops.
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
    // The size at which the book shows it, in CSS pixels, worked out again: a
    // length is 64ths of an em of 16 pixels and 8ths of a pixel.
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
    const std::size_t characters = CharactersWithOutlines(bytes);
    const Made face = plain.FaceFor(block.style.size, run);
    const std::uint8_t lines = run.size < 1800 ? 0 : run.size <= 4000 ? 2 : 3;
    BN_FUZZ_CHECK(
        which == 0 && any && (face.kind == 0 || face.kind == 1) && characters != 0 && characters <= 3 && lines != 0,
        "a capital was dropped that the rules do not allow");
    BN_FUZZ_CHECK(letter.glyphs == characters && letter.down == 0, "a capital has other glyphs than its characters");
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
    std::int64_t tail = 0;  // How far the capital's ink reaches below its baseline.
    for (std::size_t i = 0; i < letter.glyphs; ++i) {
      const std::expected<bn::draw::LetterMeasures, bn::draw::LetterStatus> measured =
          bn::draw::LetterPainter::Measure(letter.glyph.at(i), letter.face.Units(), letter.size);
      BN_FUZZ_CHECK(measured.has_value(), "a capital's glyph cannot be drawn at its size");
      const bn::draw::LetterMeasures& glyph = *measured;
      BN_FUZZ_CHECK(i != 0 || glyph.width == 0 || letter.pen[0] + glyph.left == 0,
                    "a capital's ink does not begin where it stands");
      BN_FUZZ_CHECK(letter.pen.at(i) + glyph.left + glyph.width <= letter.across,
                    "a capital's ink goes further than it is said to");
      if (glyph.width != 0) {
        tail = std::max<std::int64_t>(tail, std::int64_t{glyph.height} - glyph.top);
      }
    }
    // The lines that its size calls for, and one more for each line that its
    // tail reaches into. The next line's text begins the line height less
    // its face's ascent below the capital's baseline, and at least the
    // face's descent below it. Every face that ImageOf() builds has the
    // ascent and the descent of an ImageFace.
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

        // A centered block's margins receive the room that its width leaves,
        // half each, with any odd pixel on the right, before the setting
        // clamps them.
        std::int64_t marginLeft = setting.Pixels(block.style.marginLeft);
        std::int64_t marginRight = setting.Pixels(block.style.marginRight);
        const std::int64_t spare = page - marginLeft - marginRight - setting.Pixels(block.style.width);
        if (centered && spare > 0) {
          marginLeft += spare / 2;
          marginRight += spare - (spare / 2);
        }
        const PlainSides sides = SidesOf(page, marginLeft, marginRight, setting.Pixels(block.style.indent),
                                         block.style.direction != 0, spacing);
        // As the record specifies, clamped to its limits, which are multiples
        // of the step, with the lower limit winning where it is greater than
        // the upper; and the reader's face's own line height at the step
        // where the record specifies nothing, or a line height of zero,
        // which means normal.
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
        // Drawn as high as that, as the page drawer draws it, a picture of a
        // known size is no wider than its block's first line, unless the
        // setting made it a pixel high because it is too wide for one.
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
          // The numbers that the block's runs received become free partway
          // through the block, which the reference computation does not
          // track.
          known = false;
          counted = false;
        } else if ((what & 0xE0U) == 0xE0U) {
          // Other limits: the reader chooses again, which forgets the faces,
          // and the reference computation does not track that.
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
          // The target queries the block's record again, as the pager
          // queries every block again after the reader chooses: its lines
          // are as far apart as the new limits allow.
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
