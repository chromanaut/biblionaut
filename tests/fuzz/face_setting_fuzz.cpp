// The fuzz target for what a block of a chapter comes to in the faces of a
// fonts image (layout/face_setting.h): records of blocks and styles of runs
// that say anything at all, asked about in the order the pager asks, in
// images made for the target.
//
// What it is given:
//
//   byte 0   bit 0: the reader chose the sans, and not the serif
//            bits 1, 2: the book's body class: not known, serif, sans
//            bits 3, 4: which of four images: one with a serif in four
//                   styles at three sizes, a sans in two styles and a
//                   monospace face at two of them, and a fallback face at
//                   two, and outlines of a T, a W and an opening quotation
//                   mark for the serif in regular and italic and the sans
//                   in regular; one with no regular serif, whose faces'
//                   lines it says, some of them of no thickness and some
//                   far too thick or too far from the baseline; one with a
//                   serif at more sizes than are kept as steps; and one
//                   with a fallback face and nothing else
//            bit 5: the image is read a face at a time, with only so much
//                   room for faces
//            bits 6, 7: the room the panel has beside the page's text: as
//                   much as any marker takes, none, 8 pixels or 24
//   byte 1   the size the reader asked for, in pixels
//   2 bytes  how wide a page's text is, in pixels
//   byte 4   how high it is: eight times this
//   byte 5   the room for faces, where the image is read a face at a time:
//            256 bytes for each of this
//
//   then things asked, each a byte whose low two bits say what, and what
//   that kind needs:
//     0  a block's record: its size (2 bytes), which of its line height's
//        two forms it has or neither, whether it is a heading, its marker,
//        a number of four bits, 0 for none and the rest one more than the
//        marker's, and whether it is read from right to left (1), the
//        multiple (2), six lengths of three bytes each (the line height,
//        the indent, the two margins, the spaces before and after), and
//        for a block with a marker the item's number (4). When this
//        byte's third bit is set, the book centers the block at the width
//        of its space after. The run that
//        says nothing is asked of straight after it, as the pager asks,
//        and then its marker. A block that says nothing is asked of before
//        the first of these.
//     1  a run of the block: its bits (1), its class (1), its size (2);
//        and its language, the number the byte's upper six bits make
//     2  a picture: the height declared (3), the picture's width and
//        height (2 each), and whether it is known of and sized (1)
//     3  a length in pixels (3); or, if the byte's third bit is set, the
//        image's faces given up and forgotten; or, if its fourth is, a
//        capital of the block that is dropped: the style it stands under,
//        as a run's (4), how many bytes it is (1, twelve at the most), and
//        those bytes; or, if neither is and its fifth is, the languages of
//        a chapter told: how many tags it has (1, 31 at the most), and then
//        the tags of the languages of two hyphenators' tables, of the
//        reader's default language, of the book's and of each of the
//        chapter's, each its length (1, 31 at the most) and its bytes; or,
//        if none of those three is and its top three are, other limits for
//        a book's spacing, chosen again (1): the reader's own, none, and
//        two of the target's, which hold from then on in place of the
//        reader's own that hold until then
//
// What has to hold:
//
//   - the steps are the smallest sizes the image has a regular face of the
//     reader's kind at, no more than are kept, and the reader's size the
//     step nearest what was asked for, the smaller of two as near; an
//     image with none is refused, and then every run has the number 0,
//     which has no face;
//   - a block's lines are no wider than the page and no narrower than a
//     tenth of it, a whole number of pixels, and what the page less the
//     block's margins and indent comes to, each held to its limit, and
//     for a block that the book centers, the room its width leaves split
//     between its margins before they are held, and
//     less, for an item whose marker would reach further past the page's
//     text than the room beside it, what it lacks, as far as leaves them a
//     tenth of the page, the marker measured in the number its own run was
//     given; its lines are a pixel high at the least, and as high as the
//     block's multiple of its step, or its length, held to their limits of
//     the step, or what the reader's kind of face gives at the step where
//     it says nothing or that they are nothing apart; and the spaces above
//     and below it are its lengths, held to their limit of the page;
//   - a length in pixels is within half a pixel of its three amounts added;
//   - a run is given one of the measure's numbers, and no hyphenator in a
//     heading or before a chapter's languages are told; otherwise the first
//     of the two whose table's tag has the primary subtag of the run's
//     tag, the book's for the book's own language or the default one where
//     the book names none, in letters of either case and a three-letter
//     code of ISO 639-2 being its two-letter one, as a plain working-out of
//     the tags has it, or none if neither does; the
//     number's face is the face a plain working-out of the rules gives the
//     run, or the block's own for a run that would be the block's ninth
//     face, with the image's fallback face of the same size; the number
//     stands where the rules have the run stand, a third of the block's
//     step and a pixel up for text raised and a fifth and a pixel down for
//     text lowered, and a face that stands in two places is two faces of
//     the block, as is one in small capitals and not, its number being
//     set in small capitals as the run's style says; and the runs so given
//     up are counted;
//   - a picture is a pixel high at the least and no higher than the page;
//   - a block has a marker where its record says one that is known, and
//     there are steps: its text, in the number its own run was given, a
//     space of that face before where the first line begins, or after
//     where it ends from right to left; as wide as its text measures, or a
//     picture with a box, of a disc, a circle or a square exactly where
//     the face itself has no glyph for it, whatever its fallback has; and
//     reaching past the page's text no further than
//     the room beside it, unless its lines are as narrow as they may be;
//   - a block that is no rule has no rule's line; and each block asked
//     again as a rule shown as a line, centred by its length after where it
//     is read from right to left, has one if it has a width: within the
//     block's sides and in their middle, a quarter of their width or the
//     width the book centres it by and no more than theirs, a CSS pixel
//     thick, and within its line;
//   - a run's number has the lines its face's font draws under and through
//     text, where the image says them, and otherwise a tenth of the face's
//     size below the baseline and three fifths of its x-height up, a CSS
//     pixel thick; each held to a pixel thick at the least and a quarter of
//     the size at the most, and no further from the baseline than the size;
//     and none without a face;
//   - a capital is dropped only where the rules allow: its size twice its
//     block's or more, every character of it one with an outline in the
//     face its style comes to, three at the most; and then it stands beside
//     as many lines as its size says, on the last of them, its ink
//     beginning where it stands, the lines beside it narrower than the
//     block's lines after its first by its ink and a third of the block's
//     step and no narrower than a tenth of the page; what the pager is told
//     is the same; and nothing of the
//     measure's numbers is changed;
//   - in an image read a face at a time, a number's face is one that is
//     held, or none, and no more are held than may be.
//
// The plain working-out shares none of the code under test.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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
using bn::layout::ListMarker;
using bn::layout::ReadingChoices;
using bn::layout::RunMeasures;
using bn::layout::SpacingLimits;

// The most things an input asks.
constexpr std::size_t kMostThings = 2048;

// A face of an image made here.
struct Made {
  std::uint8_t kind = 0;  // 0 serif, 1 sans, 2 monospace, 3 fallback.
  std::uint8_t style = 0;
  std::uint16_t size = 0;

  bool operator==(const Made&) const = default;
};

// How far apart a face made here says its baselines are.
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
    // Lines of every kind a font may say: some each face's own, some of no
    // thickness, which the image does not say, and some far too thick or
    // far from the baseline.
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
    faces2.push_back(face);
  }
  return bn::test::WithOutlines(bn::test::FontImageBytes(made), faces2);
}

bool Has(const Faces& faces, const Made& face) { return std::find(faces.begin(), faces.end(), face) != faces.end(); }

// How many characters a capital is, each one with an outline in the first
// image: none if one is not.
std::size_t CharactersWithOutlines(std::span<const std::uint8_t> bytes) {
  std::size_t characters = 0;
  while (!bytes.empty()) {
    if (bytes.size() >= 3 && bytes[0] == 0xE2 && bytes[1] == 0x80 && bytes[2] == 0x9C) {
      bytes = bytes.subspan(3);
    } else if (bytes[0] == 'T' || bytes[0] == 'W') {
      bytes = bytes.subspan(1);
    } else {
      return 0;
    }
    ++characters;
  }
  return characters;
}

// ---- The rules, worked out the plain way ----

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

  // The step nearest so many pixels, the smaller of two as near.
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

  // In whole thousandths of a pixel, as the size is said to be worked out.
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

// The limits a book's spacing is held to, as byte 0 chooses: the reader's
// own; none; ones whose least line height is further apart than their most;
// and ones that hold some things and not others, an indent to nothing.
constexpr std::array<SpacingLimits, 4> kSpacings = {
    SpacingLimits{}, bn::layout::kNoSpacingLimits,
    SpacingLimits{
        .mostMargin = 80, .mostIndent = 30, .mostSpace = 100, .leastLineHeight = 1300, .mostLineHeight = 1200},
    SpacingLimits{.mostMargin = bn::layout::kNoSpacingLimit,
                  .mostIndent = 0,
                  .mostSpace = 900,
                  .leastLineHeight = 0,
                  .mostLineHeight = 3000}};

// So many thousandths of `whole`, what is left over dropped; or `none` for
// a limit that holds nothing.
std::int64_t Share(std::uint16_t thousandths, std::int64_t whole, std::int64_t none) {
  return thousandths == bn::layout::kNoSpacingLimit ? none : (whole * thousandths) / 1000;
}

// Where a block's lines stand on a page `page` pixels wide, its margins
// and indent in pixels: each margin between nothing and its limit, the
// indent held to its own and added to the margin on the side lines start
// from, back to the page's edge at the most; and no line narrower than a
// tenth of the page, the margin at the left and the first line's at the
// side it starts from kept as far as that allows.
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

StyleLength LengthFrom(bn::fuzz::Input& input) {
  StyleLength length;
  length.em = Amount(input.Byte());
  length.px = Amount(input.Byte());
  length.percent = Amount(input.Byte());
  return length;
}

// Which hyphenator each run is to have, by a plain working-out of the
// languages told.
struct PlainLanguages {
  bool told = false;
  std::array<std::string, 2> tables;  // The tags the hyphenators' tables say.
  std::string fallback;
  std::string book;
  std::vector<std::string> chapter;

  // A tag's primary subtag in small letters, what comes before its first
  // hyphen or underscore; as its two-letter code where it is a three-letter
  // one that has one, looked for in the list a code at a time.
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
  // The reader's own limits, until a thing asked chooses others.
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
  // Two hyphenators, whose tables say what languages they are of when a
  // chapter's languages are told.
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
                        .spacing = spacing};
  const bool any = setting.Choose(chosen);
  BN_FUZZ_CHECK(any == !plain.steps.empty(), "an image was refused that has a face to read in, or the other way");
  BN_FUZZ_CHECK(setting.Steps().size() == plain.steps.size() &&
                    std::equal(plain.steps.begin(), plain.steps.end(), setting.Steps().begin()),
                "the steps are not the smallest sizes of the reader's kind of face");
  BN_FUZZ_CHECK(setting.Size() == plain.size, "the reader's size is not the nearest step");
  const std::int64_t page = std::min<std::uint16_t>(pageWidth, FaceMeasure::kMostPixels);

  SegmentBlock block;
  std::uint16_t lineHeight = 0;  // The block's.
  // The faces the block's runs have numbers for, each with where it stands.
  struct Taken {
    Made face;
    std::int32_t rise = 0;
    bool smallCapitals = false;
    bool oldstyleFigures = false;

    bool operator==(const Taken&) const = default;
  };
  std::vector<Taken> taken;
  bool known = !aFaceAtATime;  // Which face each number has can be worked out.
  bool counted = known;
  std::uint32_t givenUp = 0;

  PlainLanguages languages;
  std::uint16_t lastStyle = 0;  // The number the last run asked of was given.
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
    // Its lines: the face's, as the image says them or worked out from its
    // size and x-height, held within its size; none without a face.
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
    Taken want{.face = plain.FaceFor(block.style.size, run),
               .rise = plain.RiseFor(block.style.size, run),
               .smallCapitals = (run.bits & bn::epub::kTextSmallCaps) != 0,
               .oldstyleFigures = (run.bits & bn::epub::kTextOldstyleFigures) != 0};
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
    const Made fallback{.kind = 3, .style = 0, .size = want.face.size};
    const bn::draw::Face had = measure.FallbackOf(measures.style);
    BN_FUZZ_CHECK(Has(*plain.faces, fallback) ? Is(had, fallback) : !had.Valid(),
                  "a number's fallback is not the image's fallback face at its size");
    const FaceSetting::Which said = setting.FaceFor(block, run);
    const Made rule = plain.FaceFor(block.style.size, run);
    BN_FUZZ_CHECK(std::to_underlying(said.kind) == rule.kind && said.style == rule.style && said.size == rule.size &&
                      said.rise == plain.RiseFor(block.style.size, run) &&
                      said.smallCapitals == ((run.bits & bn::epub::kTextSmallCaps) != 0) &&
                      said.oldstyleFigures == ((run.bits & bn::epub::kTextOldstyleFigures) != 0),
                  "the face a run is said to be wanted in is not the rules'");
  };

  // How far the lines of the block in hand are moved in for its marker,
  // `rest` and `first` wide as its margins and indent leave them: by what
  // the marker, measured in the number its run that says nothing was
  // given, lacks of the room beside the page, as far as leaves them a
  // tenth of the page.
  const auto movedIn = [&](const PlainSides& sides) -> std::int64_t {
    ListMarker marker;
    if (margin == bn::layout::kAnyMargin || (block.style.has & bn::epub::kBlockMarker) == 0 ||
        !setting.Marker(block, lastStyle, marker)) {
      return 0;
    }
    const std::int64_t space = measure.SpaceWidth(lastStyle) / FaceMeasure::kUnitsToAPixel;
    const bool fromRight = block.style.direction != 0;
    const std::int64_t lacks = fromRight ? sides.firstLeft + sides.first + space + marker.advance - page - margin
                                         : marker.advance + space - sides.firstLeft - margin;
    return std::clamp<std::int64_t>(std::min(lacks, std::min(sides.rest, sides.first) - (page / 10)), 0, page);
  };

  // The marker of the block in hand, in the number its run that says
  // nothing was given.
  const auto askMarker = [&]() {
    ListMarker marker;
    const bool shown = setting.Marker(block, lastStyle, marker);
    std::array<char, bn::layout::kMostMarkerBytes> textRoom{};
    const std::string_view text = bn::layout::MarkerText(block.style.marker, block.style.markerNumber, textRoom);
    BN_FUZZ_CHECK(shown == ((block.style.has & bn::epub::kBlockMarker) != 0 && !text.empty() && any),
                  "a block has a marker otherwise than its record and the image say");
    if (!shown) {
      return;
    }
    BN_FUZZ_CHECK(marker.Text() == text && marker.style == lastStyle,
                  "a marker is not its record's, or not in the block's own face");
    // It ends a space of that face before where the first line begins, or
    // begins a space after where the line ends.
    const std::int32_t space = measure.SpaceWidth(lastStyle) / FaceMeasure::kUnitsToAPixel;
    const bn::layout::BlockPlace place = setting.PlaceOf(block);
    BN_FUZZ_CHECK(block.style.direction != 0 ? marker.pen == std::int32_t{place.firstLeft} + place.firstWidth + space
                                             : marker.pen + marker.advance + space == std::int32_t{place.firstLeft},
                  "a marker does not stand a space from the block's first line");
    if (margin != bn::layout::kAnyMargin) {
      const std::int64_t past =
          block.style.direction != 0 ? std::int64_t{marker.pen} + marker.advance - page : -std::int64_t{marker.pen};
      BN_FUZZ_CHECK(past <= margin || std::min(place.firstWidth, place.restWidth) == page / 10,
                    "a marker reaches past the room beside the page, and its lines could be moved further in");
    }
    // A shape is text where the block's own face has a glyph for it, its
    // fallback's being no matter, and a picture with a box where it has
    // none.
    const auto kind = static_cast<bn::epub::StyleMarker>(block.style.marker);
    const std::uint32_t symbol = kind == bn::epub::StyleMarker::kDisc     ? 0x2022U
                                 : kind == bn::epub::StyleMarker::kCircle ? 0x25E6U
                                 : kind == bn::epub::StyleMarker::kSquare ? 0x25AAU
                                                                          : 0U;
    bn::draw::Glyph glyph;
    const bool hasGlyph = measure.FaceOf(lastStyle).Find(symbol, glyph) && glyph.index != 0 && glyph.width != 0;
    if (!marker.picture) {
      BN_FUZZ_CHECK(symbol == 0 || hasGlyph, "a marker's shape is text that its face has no glyph for");
      // As wide as its text is measured.
      const std::array<std::uint8_t, 1> ends{marker.size};
      std::array<std::uint16_t, 1> widths{};
      std::array<std::uint16_t, 1> hyphens{};
      measure.Measure(text, lastStyle, ends, widths, hyphens);
      BN_FUZZ_CHECK(marker.advance == widths[0] / FaceMeasure::kUnitsToAPixel, "a marker's text is not its width");
      return;
    }
    BN_FUZZ_CHECK(symbol != 0 && !hasGlyph && marker.width != 0 && marker.height != 0,
                  "a marker is drawn as a picture that should not be, or of nothing");
  };

  // The line of a rule, of the block in hand, which is never one, and of
  // the same block asked as a rule the book shows as a line: centred by the
  // length of the space after it where it is read from right to left; and
  // between its sides, and in a row of a table, in columns where the two
  // numbers of the space before it say, any at all. Each seed asks it so
  // without saying anything more.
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

  // A block that says nothing, for whatever is asked before the first the
  // input has.
  BlockMeasures before;
  setting.MeasureBlock(block, before);
  lineHeight = before.lineHeight;
  askRun(RunStyle{});

  const auto askCapital = [&](const RunStyle& run, std::span<const std::uint8_t> bytes) {
    const std::string_view capital(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const std::uint32_t set = setting.FacesSet();
    const std::uint32_t givenUpBefore = setting.RunsGivenUp();
    bn::layout::DroppedLetter letter;
    const bool dropped = setting.Dropped(block, run, capital, letter);
    bn::layout::DroppedMeasures told;
    setting.MeasureDropped(block, run, capital, told);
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
    BN_FUZZ_CHECK(letter.lines == lines && letter.glyphs == characters,
                  "a capital stands beside other lines than its size says, or has other glyphs");
    BN_FUZZ_CHECK(letter.below == std::int32_t{lines - 1} * lineHeight,
                  "a capital does not stand on the last line beside it");
    const std::int64_t step = plain.StepFor(block.style.size, 1000);
    BN_FUZZ_CHECK(letter.ink > 0 && letter.width == letter.ink + ((step + 1) / 3),
                  "the lines beside a capital are not narrower by its ink and a third of the step");
    const std::int64_t narrowest = page / 10;
    const std::int64_t rest = SidesOf(page, setting.Pixels(block.style.marginLeft),
                                      setting.Pixels(block.style.marginRight), 0, false, spacing)
                                  .rest;
    BN_FUZZ_CHECK(rest >= narrowest + letter.width, "the lines beside a capital are narrower than a tenth of the page");
    BN_FUZZ_CHECK(letter.size > 0 && letter.size <= bn::draw::LetterPainter::kMostSize && letter.face.Valid(),
                  "a capital has no size, or no face");
    for (std::size_t i = 0; i < letter.glyphs; ++i) {
      bn::draw::LetterMeasures glyph;
      BN_FUZZ_CHECK(bn::draw::LetterPainter::Measure(letter.glyph.at(i), letter.face.Units(), letter.size, glyph) ==
                        bn::draw::LetterStatus::kOk,
                    "a capital's glyph cannot be drawn at its size");
      BN_FUZZ_CHECK(i != 0 || glyph.width == 0 || letter.pen[0] + glyph.left == 0,
                    "a capital's ink does not begin where it stands");
      BN_FUZZ_CHECK(letter.pen.at(i) + glyph.left + glyph.width <= letter.ink,
                    "a capital's ink goes further than it is said to");
    }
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
        if (centered) {
          block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockWidth);
          block.style.breaking = bn::epub::kBreakCentred;
          block.style.width = block.style.spaceAfter;
        }
        if (((formBits >> 3U) & 15U) != 0) {
          block.style.has = static_cast<std::uint16_t>(block.style.has | bn::epub::kBlockMarker);
          block.style.marker = static_cast<std::uint8_t>(((formBits >> 3U) & 15U) - 1U);
          block.style.markerNumber = input.Number16() | (input.Number16() << 16U);
        }
        BlockMeasures measures;
        setting.MeasureBlock(block, measures);
        lineHeight = measures.lineHeight;
        taken.clear();
        known = !aFaceAtATime;

        // A centered block's margins get the room its width leaves, half
        // each, the odd pixel to the right, before they are held.
        std::int64_t marginLeft = setting.Pixels(block.style.marginLeft);
        std::int64_t marginRight = setting.Pixels(block.style.marginRight);
        const std::int64_t spare = page - marginLeft - marginRight - setting.Pixels(block.style.width);
        if (centered && spare > 0) {
          marginLeft += spare / 2;
          marginRight += spare - (spare / 2);
        }
        const PlainSides sides = SidesOf(page, marginLeft, marginRight, setting.Pixels(block.style.indent),
                                         block.style.direction != 0, spacing);
        // As the record says, held to its limits of the step, the least the
        // further apart where the two cross; and the reader's face's own at
        // the step where it says nothing, or nothing apart, which is normal.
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
        BN_FUZZ_CHECK(measures.hyphenPenalty == FaceSetting::kHyphenPenalty, "a block has another price for a hyphen");
        askRun(RunStyle{});
        const std::int64_t in = movedIn(sides);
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
        askMarker();
        askRule();
        break;
      }
      case 1: {
        RunStyle run;
        run.bits = static_cast<std::uint16_t>(input.Byte() & bn::epub::kTextBits);
        run.familyClass = input.Byte() & 7U;
        run.size = static_cast<std::uint16_t>(input.Number16());
        run.language = static_cast<std::uint8_t>(what >> 2U);
        askRun(run);
        break;
      }
      case 2: {
        const StyleLength height = LengthFrom(input);
        bn::epub::SegmentPicture picture;
        picture.width = static_cast<std::uint16_t>(input.Number16());
        picture.height = static_cast<std::uint16_t>(input.Number16());
        const std::uint8_t of = input.Byte();
        picture.sized = (of & 2U) != 0;
        const std::uint16_t high =
            setting.PictureHeight(block, StyleLength{}, height, (of & 1U) != 0 ? &picture : nullptr);
        BN_FUZZ_CHECK(high >= 1 && high <= std::max<std::uint16_t>(pageHeight, 1),
                      "a picture is higher than the page, or has no height");
        break;
      }
      default:
        if ((what & 0x0CU) == 8U) {
          RunStyle run;
          run.bits = static_cast<std::uint16_t>(input.Byte() & bn::epub::kTextBits);
          run.familyClass = input.Byte() & 7U;
          run.size = static_cast<std::uint16_t>(input.Number16());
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
          // The numbers a block's runs took are free again part of the
          // way through it, which the plain working-out does not follow.
          known = false;
          counted = false;
        } else if ((what & 0xE0U) == 0xE0U) {
          // Other limits: the reader chooses again, which forgets the
          // faces, as the plain working-out does not follow.
          spacing = kSpacings.at(input.Byte() & 3U);
          chosen.spacing = spacing;
          fonts.ReleaseFaces();
          BN_FUZZ_CHECK(setting.Choose(chosen) == any, "choosing other limits changed what could be read");
          // The block's record is asked of again, as the pager asks of every
          // block again once the reader has chosen: its lines are as far
          // apart as the new limits hold them.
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
