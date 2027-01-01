#include "draw/svg_render.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/svg_transform.h"

// These tests draw small SVG files that they contain as text. A test either
// states the expected value of each pixel, or compares two drawings that must
// be identical, such as a circle and the four arcs that form it.

namespace {

using bn::draw::Coefficient;
using bn::draw::Filler;
using bn::draw::FillRule;
using bn::draw::Fixed;
using bn::draw::kCoefficientOne;
using bn::draw::kFixedOne;
using bn::draw::Matrix;
using bn::draw::PathFlattener;
using bn::draw::SvgLeftOut;
using bn::draw::SvgPathReader;
using bn::draw::SvgRenderer;
using bn::draw::SvgReport;
using bn::draw::SvgSize;
using bn::draw::SvgStatus;

constexpr std::uint8_t kWhite = 255;
constexpr std::uint8_t kBlack = 0;

// A random generator that returns the same numbers on every run, so that a
// failure can be reproduced.
std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

constexpr Fixed Pixels(std::size_t count) { return static_cast<Fixed>(count * kFixedOne); }

// The result of drawing a file.
struct Drawing {
  std::size_t width = 0;
  std::size_t height = 0;
  std::vector<std::uint8_t> gray;
  SvgStatus status = SvgStatus::kOk;
  SvgReport report;
  std::uint32_t errorOffset = 0;
  std::size_t calls = 0;
  std::uint32_t mostLooksInACall = 0;  // The most searches of the kept records.

  std::uint8_t At(std::size_t x, std::size_t y) const { return gray[(y * width) + x]; }
  // Returns whether all pixels from (left, top) to (right, bottom), exclusive,
  // are `inside`, and all other pixels are `outside`.
  bool IsBox(std::size_t left, std::size_t top, std::size_t right, std::size_t bottom, std::uint8_t inside,
             std::uint8_t outside = kWhite) const {
    for (std::size_t y = 0; y < height; ++y) {
      for (std::size_t x = 0; x < width; ++x) {
        const bool in = x >= left && x < right && y >= top && y < bottom;
        if (At(x, y) != (in ? inside : outside)) {
          ADD_FAILURE() << "the pixel at " << x << "," << y << " is " << static_cast<int>(At(x, y));
          return false;
        }
      }
    }
    return true;
  }
  // Returns the area that a black drawing covers on white, in pixels.
  double Covered() const {
    double covered = 0;
    for (const std::uint8_t pixel : gray) {
      covered += (255.0 - pixel) / 255.0;
    }
    return covered;
  }
};

// Draws `file` into a white picture in strips of `stripRows` rows (0 for one
// strip). Passes the file to the renderer `piece` bytes at a time, and provides
// `definitions` bytes of memory for definitions.
Drawing Draw(std::string_view file, std::size_t width, std::size_t height, std::size_t stripRows = 0,
             std::size_t piece = SIZE_MAX, std::size_t definitions = 8192) {
  Drawing drawing;
  drawing.width = width;
  drawing.height = height;
  drawing.gray.assign(width * height, kWhite);
  stripRows = stripRows == 0 ? height : stripRows;
  std::vector<std::int16_t> cells(Filler::CellsFor(width, stripRows));
  std::vector<std::uint8_t> kept(definitions);
  SvgRenderer renderer;
  renderer.KeepDefinitionsIn(kept);
  for (std::size_t top = 0; top < height; top += stripRows) {
    const std::size_t rows = std::min(stripRows, height - top);
    Filler filler;
    EXPECT_TRUE(filler.Begin(std::span(drawing.gray).subspan(top * width, rows * width), width,
                             static_cast<std::int32_t>(top), cells));
    renderer.Begin(&filler, Pixels(width), Pixels(height));
    for (std::size_t at = 0; at < file.size();) {
      std::string_view bytes = file.substr(at, piece);
      at += bytes.size();
      while (!bytes.empty() || (at == file.size() && renderer.Pending())) {
        const std::uint32_t looked = renderer.Report().looked;
        const std::size_t taken = renderer.Step(bytes);
        EXPECT_LE(taken, bytes.size());
        EXPECT_LE(renderer.Report().looked - looked, SvgRenderer::kMostLooksPerStep);
        drawing.mostLooksInACall = std::max(drawing.mostLooksInACall, renderer.Report().looked - looked);
        bytes.remove_prefix(std::min(taken, bytes.size()));
        ++drawing.calls;
      }
    }
    drawing.status = renderer.Finish();
    drawing.report = renderer.Report();
    drawing.errorOffset = renderer.ErrorOffset();
  }
  return drawing;
}

// Returns a file whose drawing is `width` by `height` and contains `body`.
std::string Svg(std::size_t width, std::size_t height, std::string_view body) {
  return "<svg xmlns='http://www.w3.org/2000/svg' width='" + std::to_string(width) + "' height='" +
         std::to_string(height) + "'>" + std::string(body) + "</svg>";
}

// Joins `pieces` in order. The order in which C++ evaluates the operands of `+`
// depends on the compiler, but that of a braced list does not. So a test that
// builds text from several random numbers must use this.
std::string Joined(std::initializer_list<std::string_view> pieces) {
  std::string text;
  for (const std::string_view piece : pieces) {
    text += piece;
  }
  return text;
}

// Returns `text` with DATA replaced by `data`.
std::string WithData(std::string_view text, std::string_view data) {
  constexpr std::string_view kWord = "DATA";
  std::string body(text);
  for (std::size_t at = body.find(kWord); at != std::string::npos; at = body.find(kWord, at + data.size())) {
    body.replace(at, kWord.size(), data);
  }
  return body;
}

// Draws `body` at the size that the drawing specifies.
Drawing DrawBody(std::string_view body, std::size_t width = 40, std::size_t height = 20) {
  const Drawing drawing = Draw(Svg(width, height, body), width, height);
  EXPECT_EQ(drawing.status, SvgStatus::kOk) << body;
  return drawing;
}

std::uint32_t Bits(std::initializer_list<SvgLeftOut> all) {
  std::uint32_t bits = 0;
  for (const SvgLeftOut what : all) {
    bits |= std::to_underlying(what);
  }
  return bits;
}

// Draws path data by passing it directly to the flattener and the filler.
std::vector<std::uint8_t> Filled(std::string_view data, std::string_view transform, FillRule rule, std::uint8_t gray,
                                 std::size_t width, std::size_t height) {
  std::vector<std::uint8_t> picture(width * height, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(width, height));
  Filler filler;
  EXPECT_TRUE(filler.Begin(picture, width, 0, cells));
  Matrix matrix;
  bool clamped = false;
  EXPECT_TRUE(bn::draw::ParseSvgTransform(transform, matrix, clamped));
  PathFlattener flattener(filler, matrix, SvgRenderer::kDefaultTolerance);
  SvgPathReader reader(flattener);
  reader.Feed(data);
  reader.Finish();
  filler.Fill(rule, gray);
  return picture;
}

// ---- Where a drawing goes ----

TEST(SvgRender, DrawsAShapeAtItsPositionInItsGray) {
  const Drawing drawing = DrawBody("<rect x='2' y='3' width='5' height='4' fill='#808080'/>", 20, 10);
  EXPECT_TRUE(drawing.IsBox(2, 3, 7, 7, 128));
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.elements, 2u);
  EXPECT_EQ(drawing.report.shapes, 1u);
  EXPECT_EQ(drawing.report.deepest, 1u);
  // The default color is black.
  EXPECT_TRUE(DrawBody("<rect x='2' y='3' width='5' height='4'/>", 20, 10).IsBox(2, 3, 7, 7, kBlack));
}

TEST(SvgRender, FitsItsViewBoxToThePicture) {
  // The drawing is a black square, and the picture is twice as wide as it is
  // high.
  const auto drawn = [](std::string_view attributes) {
    const std::string file =
        "<svg viewBox='0 0 10 10' " + std::string(attributes) + "><rect width='10' height='10'/></svg>";
    const Drawing drawing = Draw(file, 40, 20);
    EXPECT_EQ(drawing.status, SvgStatus::kOk);
    return drawing;
  };
  // By default, the drawing is as large as possible, and centered.
  EXPECT_TRUE(drawn("").IsBox(10, 0, 30, 20, kBlack));
  EXPECT_TRUE(drawn("preserveAspectRatio='xMidYMid meet'").IsBox(10, 0, 30, 20, kBlack));
  EXPECT_TRUE(drawn("preserveAspectRatio='xMinYMin'").IsBox(0, 0, 20, 20, kBlack));
  EXPECT_TRUE(drawn("preserveAspectRatio='xMaxYMax'").IsBox(20, 0, 40, 20, kBlack));
  EXPECT_TRUE(drawn("preserveAspectRatio='none'").IsBox(0, 0, 40, 20, kBlack));
  EXPECT_TRUE(drawn("preserveAspectRatio='xMidYMid slice'").IsBox(0, 0, 40, 20, kBlack));
  // With a view box, the drawing's own width and height do not affect its
  // position.
  EXPECT_TRUE(drawn("width='500' height='7'").IsBox(10, 0, 30, 20, kBlack));

  const Drawing moved =
      Draw("<svg viewBox='100 -50 20 10'><rect x='105' y='-48' width='10' height='5'/></svg>", 40, 20);
  EXPECT_TRUE(moved.IsBox(10, 4, 30, 14, kBlack));
}

TEST(SvgRender, StretchesTheDrawingsOwnSizeToThePictureWithNoViewBox) {
  const Drawing drawing = Draw("<svg width='10' height='10'><rect width='5' height='5'/></svg>", 40, 20);
  EXPECT_TRUE(drawing.IsBox(0, 0, 20, 10, kBlack));
  // An inch is 96 pixels, and a point is 1/72 of an inch.
  const Drawing inches = Draw("<svg width='2in' height='1in'><rect width='1in' height='36pt'/></svg>", 192, 96);
  EXPECT_TRUE(inches.IsBox(0, 0, 96, 48, kBlack));
}

TEST(SvgRender, AGroupTransformsAndPaintsWhatIsInIt) {
  const Drawing drawing = DrawBody(
      "<g transform='translate(4 2)' fill='#404040'>"
      "  <rect width='2' height='2'/>"
      "  <g transform='scale(2)'><rect x='2' y='1' width='1' height='1' fill='#c0c0c0'/></g>"
      "  <a><rect x='10' width='2' height='2' fill='#fff' style='fill: inherit'/></a>"
      "</g>"
      "<rect y='8' width='2' height='2'/>");
  EXPECT_EQ(drawing.At(4, 2), 0x40);
  EXPECT_EQ(drawing.At(5, 3), 0x40);
  // The inner group scales first, and then the outer group translates.
  EXPECT_EQ(drawing.At(8, 4), 0xC0);
  EXPECT_EQ(drawing.At(9, 5), 0xC0);
  EXPECT_EQ(drawing.At(10, 4), kWhite);
  EXPECT_EQ(drawing.At(14, 2), 0x40);
  EXPECT_EQ(drawing.At(0, 8), kBlack);
  EXPECT_EQ(drawing.At(4, 10), kWhite);
  EXPECT_EQ(drawing.report.shapes, 4u);
  EXPECT_EQ(drawing.report.deepest, 3u);
  EXPECT_EQ(drawing.report.leftOut, 0u);
}

TEST(SvgRender, ResolvesCurrentColorToTheColorProperty) {
  const Drawing drawing = DrawBody(
      "<g color='#808080'><rect width='4' height='4' fill='currentColor'/>"
      "<rect x='10' width='4' height='4' fill='currentColor' color='#404040'/></g>"
      "<rect x='20' width='4' height='4' fill='currentColor'/>");
  EXPECT_EQ(drawing.At(1, 1), 128);
  EXPECT_EQ(drawing.At(11, 1), 0x40);
  EXPECT_EQ(drawing.At(21, 1), kBlack);
}

TEST(SvgRender, AppliesStyleOverAttributesWhereverItIsWritten) {
  EXPECT_EQ(DrawBody("<rect width='4' height='4' fill='#000' style='fill:#808080'/>").At(1, 1), 128);
  EXPECT_EQ(DrawBody("<rect width='4' height='4' style='fill:#808080' fill='#000'/>").At(1, 1), 128);
  // This `style` has several declarations, white space, a final semicolon, and
  // properties that the renderer does not know.
  const Drawing drawing = DrawBody(
      "<path d='M0 0h10v10h-10zM2 2h6v6h-6z' fill-rule='nonzero'"
      " style=' fill : rgb(64, 64, 64) !important ;font-family:\"a;b\"; fill-rule:evenodd;; -inkscape-thing: x(1;2) "
      ";'/>");
  EXPECT_EQ(drawing.At(1, 1), 0x40);
  EXPECT_EQ(drawing.At(5, 5), kWhite);
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(DrawBody("<g style='fill:#808080'><rect width='4' height='4'/></g>").At(1, 1), 128);
  // A semicolon inside parentheses does not end a value. The renderer counts at
  // most 255 open parentheses. The first value ends at the last `)`, so the
  // renderer ignores the `fill` inside it.
  const Drawing bracketed = DrawBody("<rect width='4' height='4' style='-x:" + std::string(256, '(') + ";fill:#fff" +
                                     std::string(256, ')') + ";fill-opacity:0.5'/>");
  EXPECT_NEAR(bracketed.At(1, 1), 128, 1);
  EXPECT_EQ(bracketed.report.leftOut, 0u);
}

TEST(SvgRender, ReadsAStylePropertysNameInAnyCase) {
  EXPECT_EQ(DrawBody("<rect width='4' height='4' style='FILL: #808080'/>").At(1, 1), 128);
  const Drawing mixed = DrawBody("<rect width='4' height='4' style='Fill:#808080;Fill-Opacity:.5'/>");
  EXPECT_NEAR(mixed.At(1, 1), 191, 1);
  EXPECT_EQ(mixed.report.leftOut, 0u);
  // CSS property names are case-insensitive, but XML attribute names are
  // case-sensitive, so `FILL` is not an SVG attribute.
  EXPECT_EQ(DrawBody("<style>.a{FILL:#808080}</style><rect width='4' height='4' class='a'/>").At(1, 1), 128);
  EXPECT_EQ(DrawBody("<rect width='4' height='4' FILL='#808080'/>").At(1, 1), kBlack);
}

TEST(SvgRender, LeavesOutTheCommentsInAStyle) {
  for (const std::string_view style :
       {"fill: /* a gray */ #808080", "/* first */fill/* odd */:#808080/* last */", "fill:/***/#808080/**/",
        // The renderer ignores declarations inside a comment.
        "/* fill:#000; x:y */ fill:#808080; /* fill:#000 */", "fill:#808080;/*;fill:#000;*/",
        // A comment without an end continues to the end of the value.
        "fill:#808080; /* fill:#000", "fill:#808080 /* * / fill:#000"}) {
    const Drawing drawing = DrawBody("<rect width='4' height='4' style='" + std::string(style) + "'/>");
    EXPECT_EQ(drawing.At(1, 1), 128) << style;
    EXPECT_EQ(drawing.report.leftOut, 0u) << style;
  }
  // A slash that begins no comment is part of the value. It does not harm the
  // unknown property here, but it makes the color after it invalid.
  const Drawing slashed = DrawBody("<rect width='4' height='4' style='-x: a/b//c; fill:#808080; fill-opacity:.5'/>");
  EXPECT_NEAR(slashed.At(1, 1), 191, 1);
  EXPECT_EQ(slashed.report.leftOut, 0u);
  for (const std::string_view style : {"fill:#808080/", "fill:#80/8080", "fill:#808080//**/"}) {
    const Drawing spoiled = DrawBody("<rect width='4' height='4' style='" + std::string(style) + "'/>");
    EXPECT_EQ(spoiled.At(1, 1), kBlack) << style;
    EXPECT_EQ(spoiled.report.leftOut, Bits({SvgLeftOut::kBadValue})) << style;
  }
  const std::string file =
      Svg(40, 20, "<rect width='4' height='4' style='fill:/* a;b:c */#808080;/**/fill-opacity/* d */:.5/'/>");
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{2}, std::size_t{3}}) {
    const Drawing drawing = Draw(file, 40, 20, 0, piece);
    EXPECT_EQ(drawing.At(1, 1), 128) << piece;
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << piece;
  }
}

TEST(SvgRender, ReadsADeclarationTheSameInAStyleAndInASheet) {
  // The value contains a lot of white space, and the block hides its contents.
  const std::string padded = "fill:" + std::string(150, ' ') + "#808080";
  for (const std::string_view declarations :
       {std::string_view(padded), std::string_view("fill:#808080;x:{a;fill:#fff;b:c}"),
        std::string_view("x:{a}fill:#808080"), std::string_view("fi ll:#fff;fill:#808080")}) {
    const std::string text(declarations);
    const Drawing style = DrawBody("<rect width='4' height='4' style='" + text + "'/>");
    const Drawing sheet = DrawBody("<style>rect{" + text + "}</style><rect width='4' height='4'/>");
    EXPECT_EQ(style.At(1, 1), 128) << text;
    EXPECT_EQ(sheet.At(1, 1), 128) << text;
    EXPECT_EQ(style.report.leftOut, 0u) << text;
    EXPECT_EQ(sheet.report.leftOut, 0u) << text;
  }
}

TEST(SvgRender, KeepsCommentMarkersAndDelimitersInsideQuotedStyleValues) {
  for (const std::string_view style :
       {R"(style="font-family:'a/*';fill:#808080")", R"(style='font-family:"a/*";fill:#808080')",
        R"(style="font-family:'a\'/*;(';/* real */fill:#808080")",
        R"(style="font-family:'a\\';/* real */fill:#808080")"}) {
    const std::string file = Svg(40, 20, "<rect width='4' height='4' " + std::string(style) + "/>");
    for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
      const Drawing drawing = Draw(file, 40, 20, 0, piece);
      EXPECT_EQ(drawing.status, SvgStatus::kOk) << style;
      EXPECT_EQ(drawing.At(1, 1), 128) << style;
      EXPECT_EQ(drawing.report.leftOut, 0u) << style;
    }
  }
}

TEST(SvgRender, AStyleDeclarationThatIsNotValidDoesNotHideTheAttribute) {
  // Each shape sets one property twice: in `style`, with a value that is not
  // valid, and as an attribute. The attribute must apply in either order. The
  // tested pixel distinguishes the attribute's value from the default. For the
  // join, it is at the corner that a bevel removes.
  struct Case {
    std::string_view bad;
    std::string_view attribute;
    std::string_view rest;
    std::size_t x;
    std::size_t y;
    std::uint8_t gray;
  };
  const std::array<Case, 10> cases = {{
      {.bad = "display:bogus", .attribute = "display='none'", .rest = "", .x = 10, .y = 8, .gray = kWhite},
      {.bad = "visibility:bogus", .attribute = "visibility='hidden'", .rest = "", .x = 10, .y = 8, .gray = kWhite},
      {.bad = "fill:bogus", .attribute = "fill='#808080'", .rest = "", .x = 10, .y = 8, .gray = 128},
      {.bad = "fill-opacity:much", .attribute = "fill-opacity='0'", .rest = "", .x = 10, .y = 8, .gray = kWhite},
      {.bad = "opacity:much", .attribute = "opacity='0'", .rest = "", .x = 10, .y = 8, .gray = kWhite},
      {.bad = "color:bogus",
       .attribute = "color='#808080'",
       .rest = "fill='currentColor'",
       .x = 10,
       .y = 8,
       .gray = 128},
      {.bad = "stroke:bogus",
       .attribute = "stroke='#808080'",
       .rest = "fill='none' stroke-width='4'",
       .x = 4,
       .y = 8,
       .gray = 128},
      {.bad = "stroke-width:wide",
       .attribute = "stroke-width='4'",
       .rest = "fill='none' stroke='#808080'",
       .x = 2,
       .y = 8,
       .gray = 128},
      {.bad = "stroke-opacity:much",
       .attribute = "stroke-opacity='0'",
       .rest = "fill='none' stroke='#808080' stroke-width='4'",
       .x = 4,
       .y = 8,
       .gray = kWhite},
      {.bad = "stroke-linejoin:sharp",
       .attribute = "stroke-linejoin='bevel'",
       .rest = "fill='none' stroke='#808080' stroke-width='4'",
       .x = 2,
       .y = 2,
       .gray = kWhite},
  }};
  for (const Case& c : cases) {
    const std::string style = "style='" + std::string(c.bad) + "'";
    for (const std::string& both : {style + " " + std::string(c.attribute), std::string(c.attribute) + " " + style}) {
      const std::string file =
          Svg(40, 20, "<rect x='4' y='4' width='20' height='10' " + both + " " + std::string(c.rest) + "/>");
      for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
        const Drawing drawing = Draw(file, 40, 20, 0, piece);
        EXPECT_EQ(drawing.status, SvgStatus::kOk) << both;
        EXPECT_EQ(drawing.At(c.x, c.y), c.gray) << both;
        EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << both;
      }
    }
  }
  // With `overflow='visible'`, the contents of a nested `svg` show outside its
  // edges.
  for (const std::string_view both :
       {"style='overflow:bogus' overflow='visible'", "overflow='visible' style='overflow:bogus'"}) {
    const Drawing drawing =
        DrawBody("<svg width='4' height='4' " + std::string(both) + "><rect width='10' height='10'/></svg>");
    EXPECT_EQ(drawing.At(8, 8), kBlack) << both;
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << both;
  }
  // A rule also applies if the declaration is not valid, and the rule overrides
  // the attribute.
  const Drawing ruled =
      DrawBody("<style>rect{fill:#808080}</style><rect width='20' height='10' style='fill:bogus' fill='white'/>");
  EXPECT_EQ(ruled.At(10, 5), 128);
  EXPECT_EQ(ruled.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  // A valid declaration overrides the attribute.
  const Drawing valid = DrawBody("<rect width='20' height='10' style='fill:#808080' fill='white'/>");
  EXPECT_EQ(valid.At(10, 5), 128);
  EXPECT_EQ(valid.report.leftOut, 0u);
  // The exception is a `stroke-dasharray` that is not valid. It makes the
  // stroke solid, and overrides the attribute.
  const Drawing dashed = DrawBody(
      "<path d='M2 10h36' stroke='#000' stroke-width='4' style='stroke-dasharray:bogus' "
      "stroke-dasharray='2 6'/>");
  EXPECT_EQ(dashed.At(6, 10), kBlack);
  EXPECT_EQ(dashed.report.leftOut, Bits({SvgLeftOut::kBadValue}));
}

TEST(SvgRender, OnlyValidKeywordsOverrideTheRulesThatHideShapes) {
  const Drawing drawing = DrawBody(
      "<style>.a{display:none}.b{visibility:hidden}</style>"
      "<rect class='a' width='4' height='4' style='display:bogus'/>"
      "<rect class='b' x='4' width='4' height='4' style='visibility:bogus'/>"
      "<rect class='a b' x='8' width='4' height='4' style='display:BLOCK;visibility:Visible'/>");
  EXPECT_TRUE(drawing.IsBox(8, 0, 12, 4, kBlack));
  EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue}));
}

TEST(SvgRender, ReadsADisplayOfSeveralKeywords) {
  // Each `display` is in `style`, and a rule hides the shape. A value that CSS
  // defines shows the shape. Any other value leaves the rule in effect.
  for (const std::string_view display : {"inline flow-root", "block flow list-item", "list-item", "INLINE  FLEX",
                                         "flow-root list-item run-in", "ruby", "math", "table-cell"}) {
    const Drawing drawing = DrawBody(
        "<style>rect{display:none}</style><rect width='4' height='4' style='display:" + std::string(display) + "'/>");
    EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, kBlack)) << display;
    EXPECT_EQ(drawing.report.leftOut, 0u) << display;
  }
  for (const std::string_view display : {"block inline", "flex grid", "list-item flex", "inline none", "contents block",
                                         "block contents", "block flow list-item table", "inherit inherit"}) {
    const Drawing drawing = DrawBody(
        "<style>rect{display:none}</style><rect width='4' height='4' style='display:" + std::string(display) + "'/>");
    EXPECT_EQ(drawing.Covered(), 0.0) << display;
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << display;
  }
}

TEST(SvgRender, DisplayContentsShowsOnlyTheChildrenOfContainers) {
  for (const std::string_view body :
       {"<rect width='4' height='4' display='contents'/>", "<style>path{display:contents}</style><path d='M0 0h4v4z'/>",
        "<g display='contents'><rect width='4' height='4' display='inherit'/></g>"}) {
    const Drawing drawing = DrawBody(body);
    EXPECT_EQ(drawing.Covered(), 0.0) << body;
    EXPECT_EQ(drawing.report.leftOut, 0u) << body;
  }
  const Drawing root =
      Draw("<svg width='40' height='20' display='contents'><rect width='4' height='4'/></svg>", 40, 20);
  EXPECT_EQ(root.Covered(), 0.0);
  EXPECT_EQ(root.report.leftOut, 0u);
  // The children inherit the paint, but the container does not place,
  // transform, or clip them.
  for (const std::string_view body :
       {"<g style='display:CONTENTS' transform='translate(8)' fill='#888' opacity='0'><rect width='4' height='4'/></g>",
        "<svg display='contents' x='8' width='2' height='2' fill='#888'><rect width='4' height='4'/></svg>",
        "<defs><rect id='r' width='4' height='4'/></defs><use href='#r' display='contents' x='8' fill='#888'/>"}) {
    const Drawing drawing = DrawBody(body);
    EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, 136)) << body;
    EXPECT_EQ(drawing.report.leftOut, 0u) << body;
  }
}

TEST(SvgRender, CommentsKeepAdjacentCssTokensSeparate) {
  for (const std::string_view words : {"inline/**/flex", "inline/*x*//**/flex", "in/**/line"}) {
    const bool valid = words != "in/**/line";
    for (const std::string& body :
         {"<rect width='4' height='4' display='none' style='display:" + std::string(words) + "'/>",
          "<style>rect{display:" + std::string(words) + "}</style><rect width='4' height='4' display='none'/>"}) {
      for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
        const Drawing drawing = Draw(Svg(40, 20, body), 40, 20, 0, piece);
        EXPECT_EQ(drawing.At(1, 1), valid ? kBlack : kWhite) << body;
        EXPECT_EQ(drawing.report.leftOut, valid ? 0u : Bits({SvgLeftOut::kBadValue})) << body;
      }
    }
  }
  const Drawing split = DrawBody("<rect width='4' height='4' style='fi/**/ll:white'/>");
  EXPECT_EQ(split.At(1, 1), kBlack);
  const Drawing clipped = DrawBody(
      "<svg width='4' height='4' overflow='visible' style='overflow:visible/**/hidden'>"
      "<rect width='8' height='8'/></svg>");
  EXPECT_TRUE(clipped.IsBox(0, 0, 4, 4, kBlack));
  EXPECT_EQ(clipped.report.leftOut, 0u);
}

TEST(SvgRender, ReadsAnOverflowForEachDirection) {
  // The renderer clips a nested `svg` to all four edges unless both values let
  // the contents show.
  const auto nested = [](std::string_view overflow) {
    return DrawBody("<svg width='8' height='6' overflow='" + std::string(overflow) +
                    "'><rect width='40' height='20'/></svg>");
  };
  for (const std::string_view overflow : {"visible visible", "auto VISIBLE", "visible", "initial", "unset"}) {
    EXPECT_TRUE(nested(overflow).IsBox(0, 0, 40, 20, kBlack)) << overflow;
    EXPECT_EQ(nested(overflow).report.leftOut, 0u) << overflow;
  }
  for (const std::string_view overflow : {"visible hidden", "hidden auto", "clip scroll", "hidden"}) {
    EXPECT_TRUE(nested(overflow).IsBox(0, 0, 8, 6, kBlack)) << overflow;
    EXPECT_EQ(nested(overflow).report.leftOut, 0u) << overflow;
  }
  for (const std::string_view overflow : {"visible bogus", "hidden hidden hidden", "initial hidden", "hidden unset"}) {
    EXPECT_TRUE(nested(overflow).IsBox(0, 0, 8, 6, kBlack)) << overflow;
    EXPECT_EQ(nested(overflow).report.leftOut, Bits({SvgLeftOut::kBadValue})) << overflow;
  }
}

TEST(SvgRender, RevertStandsForWhatAPropertyIsWhereTheFileStylesNothing) {
  // For a property that SVG inherits, `revert` means the parent's value.
  const Drawing filled =
      DrawBody("<g fill='#808080'><rect width='4' height='4' fill='white' style='fill:revert'/></g>");
  EXPECT_TRUE(filled.IsBox(0, 0, 4, 4, 128));
  EXPECT_EQ(filled.report.leftOut, 0u);
  const Drawing hidden = DrawBody(
      "<g visibility='hidden'><rect width='4' height='4' visibility='visible' style='visibility:REVERT'/></g>");
  EXPECT_EQ(hidden.Covered(), 0.0);
  EXPECT_EQ(hidden.report.leftOut, 0u);
  // For any other property, it means the initial value, and overrides the
  // attribute and the rule.
  const Drawing opaque = DrawBody("<rect width='4' height='4' opacity='0' style='opacity:revert'/>");
  EXPECT_TRUE(opaque.IsBox(0, 0, 4, 4, kBlack));
  EXPECT_EQ(opaque.report.leftOut, 0u);
  const Drawing shown =
      DrawBody("<style>rect{display:none}</style><rect width='4' height='4' style='display:revert'/>");
  EXPECT_TRUE(shown.IsBox(0, 0, 4, 4, kBlack));
  EXPECT_EQ(shown.report.leftOut, 0u);
  const Drawing stop = DrawBody(
      "<defs><linearGradient id='g'><stop stop-color='white' stop-opacity='0' "
      "style='stop-color:revert;stop-opacity:revert'/></linearGradient></defs>"
      "<rect width='40' height='4' fill='url(#g)'/>");
  EXPECT_EQ(stop.At(1, 1), kBlack);
  EXPECT_EQ(stop.report.leftOut, 0u);
  // A nested `svg` clips its contents by default.
  const Drawing clipped = DrawBody(
      "<svg width='8' height='6' overflow='visible' style='overflow:revert'>"
      "<rect width='40' height='20'/></svg>");
  EXPECT_TRUE(clipped.IsBox(0, 0, 8, 6, kBlack));
  EXPECT_EQ(clipped.report.leftOut, 0u);
}

TEST(SvgRender, InitialAndUnsetStandForThePropertysInitialValueOrItsParents) {
  struct Case {
    std::string_view property;
    std::string_view other;    // The value on the group around the shape.
    std::string_view initial;  // The property's initial value.
    bool inherited;
  };
  const Case cases[] = {
      {.property = "fill", .other = "#777", .initial = "black", .inherited = true},
      {.property = "fill-rule", .other = "evenodd", .initial = "nonzero", .inherited = true},
      {.property = "fill-opacity", .other = ".4", .initial = "1", .inherited = true},
      {.property = "color", .other = "#777", .initial = "black", .inherited = true},
      {.property = "visibility", .other = "hidden", .initial = "visible", .inherited = true},
      {.property = "stroke", .other = "#777", .initial = "none", .inherited = true},
      {.property = "stroke-width", .other = "4", .initial = "1", .inherited = true},
      {.property = "stroke-opacity", .other = ".4", .initial = "1", .inherited = true},
      {.property = "stroke-linejoin", .other = "round", .initial = "miter", .inherited = true},
      {.property = "stroke-linecap", .other = "square", .initial = "butt", .inherited = true},
      {.property = "stroke-miterlimit", .other = "1", .initial = "4", .inherited = true},
      {.property = "stroke-dasharray", .other = "3 2", .initial = "none", .inherited = true},
      {.property = "stroke-dashoffset", .other = "3", .initial = "0", .inherited = true},
      {.property = "opacity", .other = ".4", .initial = "1", .inherited = false},
      {.property = "display", .other = "inline", .initial = "inline", .inherited = false},
      {.property = "clip-path", .other = "none", .initial = "none", .inherited = false},
      {.property = "marker-end", .other = "none", .initial = "none", .inherited = true},
      {.property = "paint-order", .other = "normal", .initial = "normal", .inherited = true},
  };
  for (const Case& one : cases) {
    const std::string_view property = one.property;
    // The shape has an area that depends on its fill rule, a corner, and two
    // ends. The group around it sets the property.
    const auto draw = [&](const std::string& attributes, std::string_view sheet = "") {
      const Drawing drawing = DrawBody(
          Joined({sheet, "<g fill='currentColor' stroke='#222' stroke-width='2' stroke-dasharray='9 1'><g ", property,
                  "='", one.other, "'><path d='M4 4h20l-9 12h-9v-9h12v5' ", attributes, "/></g></g>"}));
      // The renderer reports an opacity below 1 on a group.
      EXPECT_EQ(drawing.report.leftOut & ~Bits({SvgLeftOut::kGroupOpacity}), 0u) << property << " " << attributes;
      return drawing.gray;
    };
    const std::vector<std::uint8_t> initial = draw(Joined({property, "='", one.initial, "'"}));
    const std::vector<std::uint8_t> parents = draw(Joined({property, "='inherit'"}));
    if (one.inherited && one.other != one.initial) {
      ASSERT_NE(initial, parents) << property;
    }
    const std::vector<std::uint8_t>& unset = one.inherited ? parents : initial;
    // Test the keyword as an attribute, in `style` over an attribute with
    // another value, and in a rule over such an attribute.
    const std::string other = Joined({" ", property, "='", property == "display" ? "none" : "inherit", "'"});
    for (const auto& [word, wanted] :
         {std::pair(std::string("initial"), initial), std::pair(std::string("UNSET"), unset),
          std::pair(std::string("revert"), unset)}) {
      EXPECT_EQ(draw(Joined({property, "='", word, "'"})), wanted) << property << " " << word;
      EXPECT_EQ(draw(Joined({"style='", property, ":", word, "'", other})), wanted) << property << " " << word;
      EXPECT_EQ(draw(Joined({"style='", property, ":", word, "!important'", other})), wanted)
          << property << " " << word;
      EXPECT_EQ(draw(Joined({"class='a'", other}), Joined({"<style>.a{", property, ":", word, "}</style>"})), wanted)
          << property << " " << word;
    }
    // The value must be only that word.
    EXPECT_EQ(DrawBody(Joined({"<path d='M0 0h4' style='", property, ":initial initial'/>"})).report.leftOut,
              one.property == "clip-path" || one.property == "marker-end"
                  ? Bits({one.property == "clip-path" ? SvgLeftOut::kClip : SvgLeftOut::kMarker})
                  : (one.property == "paint-order" ? 0u : Bits({SvgLeftOut::kBadValue})))
        << property;
  }
  // A stop inherits only `color`.
  const auto stop = [](std::string_view attributes) {
    const Drawing drawing = DrawBody("<g color='#777'><linearGradient id='g'><stop " + std::string(attributes) +
                                     "/></linearGradient><rect width='40' height='4' fill='url(#g)'/></g>");
    EXPECT_EQ(drawing.report.leftOut, 0u) << attributes;
    return drawing.At(1, 1);
  };
  for (const std::string_view word : {"initial", "unset"}) {
    const std::string value(word);
    EXPECT_EQ(stop("stop-color='white' style='stop-color:" + value + "'"), kBlack) << word;
    EXPECT_EQ(stop("stop-opacity='0' style='stop-opacity:" + value + "'"), kBlack) << word;
    EXPECT_EQ(stop("color='white' stop-color='currentColor' style='color:" + value + "'"), word == "initial" ? 0 : 0x77)
        << word;
  }
}

TEST(SvgRender, RevertLayerInAStyleLeavesTheAttributeOrTheRuleInEffect) {
  for (const std::string_view both :
       {"style='fill:revert-layer' fill='#808080'", "fill='#808080' style='fill:Revert-Layer !important'"}) {
    const Drawing drawing = DrawBody("<rect width='4' height='4' " + std::string(both) + "/>");
    EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, 128)) << both;
    EXPECT_EQ(drawing.report.leftOut, 0u) << both;
  }
  const Drawing ruled = DrawBody(
      "<style>rect{fill:#808080;display:none}.shown{display:inline}</style>"
      "<rect class='shown' width='4' height='4' fill='white' "
      "style='fill:revert-layer;display:revert-layer'/>");
  EXPECT_TRUE(ruled.IsBox(0, 0, 4, 4, 128));
  EXPECT_EQ(ruled.report.leftOut, 0u);
}

TEST(SvgRender, RevertLayerUndoesEarlierInlineDeclarationsOfJustThatProperty) {
  for (const std::string_view both :
       {"fill='#888' style='fill:black;fill:revert-layer'", "style='fill:black;fill:revert-layer' fill='#888'"}) {
    const Drawing drawing = DrawBody("<rect width='4' height='4' " + std::string(both) + "/>");
    EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, 136)) << both;
    EXPECT_EQ(drawing.report.leftOut, 0u);
  }
  const Drawing ruled = DrawBody(
      "<style>rect{fill:#888}</style><rect width='4' height='4' fill='white' "
      "style='fill:black;display:none;fill:revert-layer;display:revert-layer;fill-opacity:.5'/>");
  EXPECT_NEAR(ruled.At(1, 1), 195, 1);
  EXPECT_EQ(ruled.report.leftOut, 0u);
  const Drawing stroke =
      DrawBody("<path d='M0 5h20' stroke-width='4' style='stroke-width:0;stroke:#888;stroke-width:revert-layer'/>");
  EXPECT_EQ(stroke.At(5, 3), 136);
  EXPECT_EQ(stroke.report.leftOut, 0u);
  const std::string file =
      Svg(40, 20,
          "<linearGradient id='g'><stop stop-color='currentColor' color='#888' "
          "style='stop-color:black;color:white;stop-opacity:0;stop-opacity:revert-layer;"
          "color:revert-layer;stop-color:revert-layer'/></linearGradient>"
          "<rect width='4' height='4' fill='url(#g)' style='fill:url(#other);fill:revert-layer'/>");
  const Drawing gradient = Draw(file, 40, 20, 0, 1);
  EXPECT_EQ(gradient.At(1, 1), 136);
  EXPECT_EQ(gradient.report.leftOut, 0u);
}

TEST(SvgRender, ReportsOnlyMarkersThatRemainAfterTheCascade) {
  for (const std::string_view attributes :
       {"style='marker-start:revert'", "marker='revert'", "marker-start='url(#m)' style='marker-start:revert'",
        "style='marker-end:url(#m);marker-end:revert-layer'"}) {
    const Drawing drawing = DrawBody("<path d='M0 0h4v4z' " + std::string(attributes) + "/>");
    EXPECT_EQ(drawing.report.leftOut, 0u) << attributes;
  }
  for (const std::string_view attributes : {"marker-start='url(#m)' style='marker-end:revert'",
                                            "marker='url(#m)' style='marker:none;marker:revert-layer'"}) {
    const Drawing drawing = DrawBody("<path d='M0 0h4v4z' " + std::string(attributes) + "/>");
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kMarker})) << attributes;
  }
}

TEST(SvgRender, CurrentColorOnColorTakesTheParentsColorAndAlpha) {
  for (const std::string_view both :
       {"style='color:currentColor' color='white'", "color='white' style='color:CURRENTCOLOR'"}) {
    const Drawing drawing = DrawBody("<g color='rgba(64,64,64,.5)'><rect width='4' height='4' fill='currentColor' " +
                                     std::string(both) + "/></g>");
    EXPECT_NEAR(drawing.At(1, 1), 160, 1) << both;
    EXPECT_EQ(drawing.report.leftOut, 0u) << both;
  }
}

TEST(SvgRender, ExplicitlyInheritsOnlyTheImmediateParentsOwnOpacity) {
  for (const std::string_view attributes :
       {"opacity='inherit'", "style='opacity:inherit' opacity='0'", "opacity='0' style='opacity:inherit'"}) {
    const std::string rect = "<rect width='4' height='4' " + std::string(attributes) + "/>";
    const Drawing opaque = DrawBody(rect);
    EXPECT_TRUE(opaque.IsBox(0, 0, 4, 4, kBlack)) << attributes;
    EXPECT_EQ(opaque.report.leftOut, 0u) << attributes;
    // The shape inherits the 0.5 of the inner group and has the opacity of all
    // three, so it is black at an eighth.
    const Drawing nested = DrawBody("<g opacity='.5'><g opacity='.5'>" + rect + "</g></g>");
    EXPECT_NEAR(nested.At(1, 1), 223, 1) << attributes;
    EXPECT_EQ(nested.report.leftOut, Bits({SvgLeftOut::kGroupOpacity})) << attributes;
    const Drawing reset = DrawBody("<g opacity='.5'><g>" + rect + "</g></g>");
    EXPECT_NEAR(reset.At(1, 1), 127, 1) << attributes;
  }
}

TEST(SvgRender, ResolvesInheritToTheEnclosingElementsValue) {
  // In each case, `inherit` in `style` overrides an attribute with another
  // value, so the picture shows the effect of `inherit`.
  const Drawing rule = DrawBody(
      "<g fill-rule='evenodd'>"
      "<path d='M0 0h10v10h-10zM2 2h6v6h-6z' fill-rule='nonzero' style='fill-rule:inherit'/></g>");
  EXPECT_EQ(rule.At(1, 1), kBlack);
  EXPECT_EQ(rule.At(5, 5), kWhite);
  EXPECT_EQ(rule.report.leftOut, 0u);
  const Drawing solid =
      DrawBody("<g fill-opacity='.5'><rect width='4' height='4' fill-opacity='1' style='fill-opacity:inherit'/></g>");
  EXPECT_NEAR(solid.At(1, 1), 128, 1);
  EXPECT_EQ(solid.report.leftOut, 0u);
  const Drawing colour = DrawBody(
      "<g color='#808080'>"
      "<rect width='4' height='4' fill='currentColor' color='#000' style='color:inherit'/></g>");
  EXPECT_EQ(colour.At(1, 1), 128);
  EXPECT_EQ(colour.report.leftOut, 0u);
  const Drawing hidden = DrawBody(
      "<g visibility='hidden'>"
      "<rect width='4' height='4' visibility='visible' style='visibility:inherit'/></g>");
  EXPECT_EQ(hidden.Covered(), 0.0);
  EXPECT_EQ(hidden.report.leftOut, 0u);
  // The stroke is a ring, 1 pixel wide, around a square of 4 by 4. Its outer
  // edges are at 2 and 7.
  const Drawing stroked = DrawBody(
      "<g stroke='#000' stroke-width='1'><rect x='2.5' y='2.5' width='4' height='4' fill='none' stroke='none' "
      "stroke-width='3' style='stroke:inherit;stroke-width:inherit'/></g>");
  EXPECT_NEAR(stroked.Covered(), 16, 0.01);
  EXPECT_EQ(stroked.report.leftOut, 0u);
  EXPECT_EQ(stroked.report.strokes, 1u);
  const Drawing unstroked = DrawBody(
      "<g stroke='none'><rect x='2' y='2' width='4' height='4' fill='none' stroke='#000' style='stroke:inherit'/></g>");
  EXPECT_EQ(unstroked.Covered(), 0.0);
  EXPECT_EQ(unstroked.report.strokes, 0u);
}

// ---- Shapes ----

TEST(SvgRender, DrawsEachShapeAsItsEquivalentPath) {
  const auto same = [](std::string_view shape, std::string_view data) {
    const std::string open = "<g transform='translate(1.5 0.25) scale(2.5)' fill='#333'>";
    const Drawing asShape = DrawBody(open + std::string(shape) + "</g>", 48, 30);
    const Drawing asPath = DrawBody(open + "<path d='" + std::string(data) + "'/></g>", 48, 30);
    EXPECT_EQ(asShape.gray, asPath.gray) << shape;
    EXPECT_GT(asPath.Covered(), 20.0) << shape;
    EXPECT_EQ(asShape.report.shapes, 1u) << shape;
    EXPECT_EQ(asShape.report.leftOut, 0u) << shape;
  };
  same("<rect x='3' y='2' width='10' height='6'/>", "M3 2H13V8H3Z");
  // Each rounded corner is a quarter ellipse.
  same("<rect x='3' y='2' width='10' height='6' rx='2' ry='1'/>",
       "M5 2H11A2 1 0 0 1 13 3V7A2 1 0 0 1 11 8H5A2 1 0 0 1 3 7V3A2 1 0 0 1 5 2Z");
  // A radius in only one direction applies to both.
  same("<rect x='3' y='2' width='10' height='6' rx='2'/>",
       "M5 2H11A2 2 0 0 1 13 4V6A2 2 0 0 1 11 8H5A2 2 0 0 1 3 6V4A2 2 0 0 1 5 2Z");
  same("<rect x='3' y='2' width='10' height='6' ry='1.5'/>",
       "M4.5 2H11.5A1.5 1.5 0 0 1 13 3.5V6.5A1.5 1.5 0 0 1 11.5 8H4.5A1.5 1.5 0 0 1 3 6.5V3.5A1.5 1.5 0 0 1 4.5 2Z");
  // A negative radius, which SVG does not allow, counts as missing.
  same("<rect x='3' y='2' width='10' height='6' rx='2' ry='-1'/>",
       "M5 2H11A2 2 0 0 1 13 4V6A2 2 0 0 1 11 8H5A2 2 0 0 1 3 6V4A2 2 0 0 1 5 2Z");
  same("<rect x='3' y='2' width='10' height='6' ry='1.5' rx='-3'/>",
       "M4.5 2H11.5A1.5 1.5 0 0 1 13 3.5V6.5A1.5 1.5 0 0 1 11.5 8H4.5A1.5 1.5 0 0 1 3 6.5V3.5A1.5 1.5 0 0 1 4.5 2Z");
  same("<rect x='3' y='2' width='10' height='6' rx='0' ry='2'/>", "M3 2H13V8H3Z");
  same("<rect x='3' y='2' width='10' height='6' rx='-2' ry='-2'/>", "M3 2H13V8H3Z");
  // SVG limits each radius to half of its side.
  same("<rect x='3' y='2' width='10' height='6' rx='50'/>",
       "M8 2H8A5 3 0 0 1 13 5V5A5 3 0 0 1 8 8H8A5 3 0 0 1 3 5V5A5 3 0 0 1 8 2Z");
  same("<circle cx='8' cy='5' r='4'/>", "M12 5A4 4 0 0 1 8 9A4 4 0 0 1 4 5A4 4 0 0 1 8 1A4 4 0 0 1 12 5Z");
  same("<ellipse cx='9' cy='5' rx='6' ry='3'/>", "M15 5A6 3 0 0 1 9 8A6 3 0 0 1 3 5A6 3 0 0 1 9 2A6 3 0 0 1 15 5Z");
  // An ellipse with only one valid radius is a circle.
  for (const std::string_view radii : {"rx='4'", "ry='4'", "rx='4' ry='-9'", "ry='4' rx='-1'", "ry='-1' rx='4'"}) {
    same("<ellipse cx='8' cy='5' " + std::string(radii) + "/>",
         "M12 5A4 4 0 0 1 8 9A4 4 0 0 1 4 5A4 4 0 0 1 8 1A4 4 0 0 1 12 5Z");
  }
  same("<polygon points='1,1 9,2 5,8'/>", "M1,1 9,2 5,8Z");
  same("<polygon points=' 1 1 9 2\n5 8 '/>", "M1,1 9,2 5,8Z");
  // SVG closes an open outline to fill it.
  same("<polyline points='1,1 9,2 5,8 12,9'/>", "M1,1 9,2 5,8 12,9");
}

TEST(SvgRender, AShapeCoversItsGeometricArea) {
  // The area of a circle is pi * r^2, and that of an ellipse pi * rx * ry. The
  // lines that approximate the edge leave out a little of it.
  const double circle = DrawBody("<circle cx='15' cy='12' r='10'/>", 30, 24).Covered();
  EXPECT_NEAR(circle, std::numbers::pi * 100, 1.5);
  const double ellipse = DrawBody("<ellipse cx='20' cy='10' rx='16' ry='7'/>", 40, 20).Covered();
  EXPECT_NEAR(ellipse, std::numbers::pi * 16 * 7, 1.5);
  // Each rounded corner removes the area outside its quarter circle.
  const double rounded = DrawBody("<rect x='2' y='2' width='30' height='16' rx='4'/>", 40, 20).Covered();
  EXPECT_NEAR(rounded, (30 * 16) - ((4 - std::numbers::pi) * 16), 1.0);
  EXPECT_NEAR(DrawBody("<polygon points='2,2 22,2 2,18'/>", 40, 20).Covered(), 160, 0.5);
}

TEST(SvgRender, DrawsNothingForAShapeWithNoSize) {
  for (const std::string_view shape :
       {"<rect x='2' y='2' width='0' height='5'/>", "<rect x='2' y='2' width='5' height='-5'/>", "<rect x='2' y='2'/>",
        "<circle cx='5' cy='5' r='0'/>", "<circle cx='5' cy='5'/>", "<ellipse cx='5' cy='5' rx='4' ry='0'/>",
        "<ellipse cx='5' cy='5' rx='0' ry='3'/>", "<ellipse cx='5' cy='5' rx='-4' ry='-3'/>",
        "<ellipse cx='5' cy='5' rx='-4' ry='0'/>", "<ellipse cx='5' cy='5' ry='-3'/>", "<ellipse cx='5' cy='5'/>",
        "<ellipse cx='5' cy='5' r='4'/>", "<line x1='0' y1='0' x2='20' y2='10'/>", "<path/>", "<path d=''/>",
        "<path d='  '/>", "<polygon/>", "<polygon points=''/>", "<polyline points=' '/>"}) {
    const Drawing drawing = DrawBody(shape);
    EXPECT_EQ(drawing.Covered(), 0.0) << shape;
    EXPECT_EQ(drawing.report.shapes, 0u) << shape;
    EXPECT_EQ(drawing.report.leftOut, 0u) << shape;
  }
}

TEST(SvgRender, PassesAPathToTheFillerAsItsDataSpecifies) {
  const std::string_view data =
      "M5 3C12-4 30 28 38 6S20 2 14 17Q2 24 6 8T19 14M24 4a6 5 30 1 1 8 9 3 3 0 0 0-8-9zM30 12h6v6h-6z";
  for (const std::string_view transform : {"", "translate(3 2) scale(1.5)", "rotate(20 20 10) skewX(10)"}) {
    for (const bool evenOdd : {false, true}) {
      const std::string file = Svg(48, 30,
                                   "<path fill='#404040' transform='" + std::string(transform) + "' fill-rule='" +
                                       (evenOdd ? "evenodd" : "nonzero") + "' d='" + std::string(data) + "'/>");
      const Drawing drawing = Draw(file, 48, 30);
      EXPECT_EQ(drawing.gray, Filled(data, transform, evenOdd ? FillRule::kEvenOdd : FillRule::kNonZero, 0x40, 48, 30))
          << transform;
      EXPECT_EQ(drawing.report.leftOut, 0u);
      EXPECT_GT(drawing.Covered(), 30.0);
    }
  }
}

// ---- Paint ----

TEST(SvgRender, FillsByEitherRuleAndAtTheGivenOpacity) {
  const std::string_view rings = "d='M0 0h20v20h-20zM4 4h12v12h-12zM8 8h4v4h-4z'";
  const Drawing nonZero = DrawBody("<path " + std::string(rings) + "/>", 20, 20);
  EXPECT_TRUE(nonZero.IsBox(0, 0, 20, 20, kBlack));
  const Drawing evenOdd = DrawBody("<path fill-rule='evenodd' " + std::string(rings) + "/>", 20, 20);
  EXPECT_EQ(evenOdd.At(1, 1), kBlack);
  EXPECT_EQ(evenOdd.At(5, 5), kWhite);
  EXPECT_EQ(evenOdd.At(9, 9), kBlack);

  EXPECT_NEAR(DrawBody("<rect width='4' height='4' opacity='0.5'/>").At(1, 1), 128, 1);
  EXPECT_NEAR(DrawBody("<rect width='4' height='4' fill-opacity='50%'/>").At(1, 1), 128, 1);
  EXPECT_NEAR(DrawBody("<rect width='4' height='4' fill='rgba(0,0,0,0.5)'/>").At(1, 1), 128, 1);
  // The three opacities multiply.
  EXPECT_NEAR(DrawBody("<rect width='4' height='4' opacity='.5' fill-opacity='.5' fill='#00000080'/>").At(1, 1), 223,
              1);
  // The upper shape lets the lower shape show through.
  const Drawing over = DrawBody(
      "<rect width='8' height='4' fill='#404040'/>"
      "<rect x='4' width='8' height='4' fill='#c0c0c0' fill-opacity='0.5'/>");
  EXPECT_EQ(over.At(1, 1), 0x40);
  EXPECT_NEAR(over.At(5, 1), 0x80, 1);
  EXPECT_NEAR(over.At(9, 1), 223, 1);

  // The contents of a group inherit its `fill-opacity`, but not its `opacity`.
  // The renderer applies the group's `opacity` to each shape separately, and
  // reports that.
  const Drawing handedOn = DrawBody("<g fill-opacity='.5'><rect width='4' height='4'/></g>");
  EXPECT_NEAR(handedOn.At(1, 1), 128, 1);
  EXPECT_EQ(handedOn.report.leftOut, 0u);
  const Drawing group = DrawBody("<g opacity='.5'><g opacity='.5'><rect width='4' height='4'/></g></g>");
  EXPECT_NEAR(group.At(1, 1), 191, 1);
  EXPECT_EQ(group.report.leftOut, Bits({SvgLeftOut::kGroupOpacity}));
}

TEST(SvgRender, DrawsNothingThatIsHidden) {
  for (const std::string_view body :
       {"<rect width='9' height='9' display='none'/>", "<rect width='9' height='9' style='display:none'/>",
        "<g display='none'><rect width='9' height='9'/><g display='inline'><rect width='9' height='9'/></g></g>",
        "<rect width='9' height='9' visibility='hidden'/>", "<g visibility='collapse'><rect width='9' height='9'/></g>",
        "<rect width='9' height='9' fill='none'/>", "<g fill='none'><rect width='9' height='9'/></g>",
        "<rect width='9' height='9' opacity='0'/>", "<rect width='9' height='9' fill-opacity='0'/>",
        "<rect width='9' height='9' fill='transparent'/>", "<g opacity='0'><rect width='9' height='9'/></g>",
        "<path d='M0 0h9v9h-9z' fill='none'/>", "<path fill='none' d='M0 0h9v9h-9z'/>",
        "<defs><rect width='9' height='9'/></defs>", "<symbol><rect width='9' height='9'/></symbol>",
        "<clipPath><rect width='9' height='9'/></clipPath>",
        "<pattern><g><rect width='9' height='9'/></g></pattern>"}) {
    const Drawing drawing = DrawBody(body);
    EXPECT_EQ(drawing.Covered(), 0.0) << body;
    EXPECT_EQ(drawing.report.shapes, 0u) << body;
    EXPECT_EQ(drawing.report.leftOut & ~Bits({SvgLeftOut::kGroupOpacity}), 0u) << body;
  }
  // A child can set `visibility` to make itself visible, but it cannot override
  // its parent's `display:none`.
  const Drawing shown = DrawBody(
      "<g visibility='hidden'><rect width='4' height='4'/>"
      "<rect x='10' width='4' height='4' visibility='visible'/></g>");
  EXPECT_TRUE(shown.IsBox(10, 0, 14, 4, kBlack));
  const Drawing after =
      DrawBody("<g display='none'><g><rect width='9' height='9'/></g></g><rect width='4' height='4'/>");
  EXPECT_TRUE(after.IsBox(0, 0, 4, 4, kBlack));
  // The renderer skips the contents of a shape, but not the next element.
  const Drawing inside = DrawBody(
      "<rect width='4' height='4'><title>A square</title><rect width='20' height='20'/>"
      "</rect><rect x='10' width='4' height='4'><desc>Another</desc></rect>");
  EXPECT_EQ(inside.report.shapes, 2u);
  EXPECT_EQ(inside.Covered(), 32.0);
}

// ---- Boxes within boxes ----

TEST(SvgRender, PlacesANestedSvgByItsOwnPositionAndViewBox) {
  // The view box is 2 by 1, so the scale is 10.
  const Drawing boxed = DrawBody(
      "<svg x='10' y='5' width='20' height='10' viewBox='0 0 2 1'>"
      "<rect width='1' height='1'/></svg>");
  EXPECT_TRUE(boxed.IsBox(10, 5, 20, 15, kBlack));
  EXPECT_EQ(boxed.report.leftOut, 0u);
  // The renderer fits a view box with another aspect ratio, as it does for the
  // outermost `svg`.
  const Drawing fitted = DrawBody(
      "<svg x='10' y='5' width='20' height='10' viewBox='0 0 1 1'>"
      "<rect width='1' height='1'/></svg>");
  EXPECT_TRUE(fitted.IsBox(15, 5, 25, 15, kBlack));
  const Drawing stretched = DrawBody(
      "<svg x='10' y='5' width='20' height='10' viewBox='0 0 1 1'"
      " preserveAspectRatio='none'><rect width='1' height='1'/></svg>");
  EXPECT_TRUE(stretched.IsBox(10, 5, 30, 15, kBlack));
  const Drawing moved = DrawBody(
      "<g transform='translate(1 1)'><svg x='10' y='5' width='20' height='10'>"
      "<rect width='3' height='2'/></svg></g>");
  EXPECT_TRUE(moved.IsBox(11, 6, 14, 8, kBlack));
  // Without a position and a size, a nested `svg` is as large as its parent's
  // view. A percentage inside it refers to its own view box.
  const Drawing whole = DrawBody("<svg viewBox='0 0 4 2'><rect width='50%' height='50%'/></svg>");
  EXPECT_TRUE(whole.IsBox(0, 0, 20, 10, kBlack));
  // An `svg` without a size hides its contents.
  for (const std::string_view attributes : {"width='0' height='5'", "width='5' height='5' viewBox='0 0 0 5'"}) {
    EXPECT_EQ(DrawBody("<svg " + std::string(attributes) + "><rect width='9' height='9'/></svg>").Covered(), 0.0);
  }
}

TEST(SvgRender, FitsAViewBoxWhenOnlyTheUnusedScaleIsTooLarge) {
  // The scale to fit the width would be 2,560. The default fit uses the scale
  // for the height, which is 640 at the root and 320 inside the drawing.
  const std::string box = "viewBox='0 0 .015625 .0625'";
  const std::string contents = "><rect width='.015625' height='.0625'/></svg>";
  const Drawing root = Draw("<svg " + box + contents, 40, 40);
  EXPECT_TRUE(root.IsBox(15, 0, 25, 40, kBlack));
  EXPECT_EQ(root.report.leftOut, 0u);
  const Drawing nested = DrawBody("<svg width='40' height='20' preserveAspectRatio='xMinYMin meet' " + box + contents);
  EXPECT_TRUE(nested.IsBox(0, 0, 5, 20, kBlack));
  EXPECT_EQ(nested.report.leftOut, 0u);

  // Both of these fits use the larger scale.
  const auto fitted = [&box, &contents](std::string_view how) {
    return "<svg preserveAspectRatio='" + std::string(how) + "' " + box + contents;
  };
  for (const std::string_view fit : {"xMidYMid slice", "none"}) {
    const Drawing beyond = Draw(fitted(fit), 40, 40);
    EXPECT_EQ(beyond.Covered(), 0.0) << fit;
    EXPECT_EQ(beyond.report.leftOut, Bits({SvgLeftOut::kHeldNumber})) << fit;
  }
}

TEST(SvgRender, DrawsNothingOfADrawingThatNeedsAScaleBeyondWhatAMatrixHolds) {
  const auto boxed = [](std::string_view box, std::string_view width) {
    return "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 " + std::string(box) + " " + std::string(box) +
           "'><rect width='" + std::string(width) + "' height='" + std::string(box) + "'/></svg>";
  };
  // This view box needs a scale of 2,000, which a matrix can hold.
  const Drawing within = Draw(boxed(".02", ".01"), 40, 40);
  EXPECT_NEAR(within.Covered(), 800, 0.5);
  EXPECT_EQ(within.report.leftOut, 0u);
  // This view box needs a scale of 4,000. The largest scale that fits would
  // draw it at half the size, so the renderer leaves the drawing out.
  const Drawing beyond = Draw(boxed(".01", ".005"), 40, 40);
  EXPECT_EQ(beyond.status, SvgStatus::kOk);
  EXPECT_EQ(beyond.Covered(), 0.0);
  EXPECT_EQ(beyond.report.shapes, 0u);
  EXPECT_EQ(beyond.report.leftOut, Bits({SvgLeftOut::kHeldNumber}));
  // Without a view box, the drawing's own size determines the scale.
  const Drawing sized = Draw(
      "<svg xmlns='http://www.w3.org/2000/svg' width='.01' height='.01'><rect width='1' height='1'/></svg>", 40, 40);
  EXPECT_EQ(sized.Covered(), 0.0);
  EXPECT_EQ(sized.report.leftOut, Bits({SvgLeftOut::kHeldNumber}));
  // The renderer leaves out only the nested `svg`.
  const Drawing nested = DrawBody(
      "<rect width='4' height='4'/>"
      "<svg x='10' width='20' height='20' viewBox='0 0 .005 .005'><rect width='1' height='1'/></svg>");
  EXPECT_TRUE(nested.IsBox(0, 0, 4, 4, kBlack));
  EXPECT_EQ(nested.report.shapes, 1u);
  EXPECT_EQ(nested.report.leftOut, Bits({SvgLeftOut::kHeldNumber}));
}

TEST(SvgRender, ResolvesAPercentageAgainstTheViewBoxOrTheDrawingsSize) {
  const Drawing drawing =
      Draw("<svg viewBox='0 0 400 100'><rect x='25%' y='50%' width='50%' height='30%'/></svg>", 40, 10);
  EXPECT_TRUE(drawing.IsBox(10, 5, 30, 8, kBlack));
  // Without a view box, a percentage refers to the drawing's own size.
  EXPECT_TRUE(DrawBody("<rect x='10%' width='10%' height='100%'/>").IsBox(4, 0, 8, 20, kBlack));
  // The percentage of a circle's radius refers to the diagonal divided by the
  // square root of two.
  const double radius = 0.25 * std::sqrt(((40.0 * 40.0) + (20.0 * 20.0)) / 2);
  EXPECT_NEAR(DrawBody("<circle cx='50%' cy='50%' r='25%'/>").Covered(), std::numbers::pi * radius * radius, 1.5);
}

// ---- What is left out ----

TEST(SvgRender, ReportsWhatItLeftOut) {
  struct Case {
    std::string_view body;
    std::uint32_t leftOut;
    double covered;  // The area in pixels that is still black, or -1 to skip the comparison.
  };
  const Case cases[] = {
      {"<rect width='4' height='4'/>", 0, 16},
      {"<text x='5' y='5'>Words <tspan>and more</tspan></text><rect width='4' height='4'/>", Bits({SvgLeftOut::kText}),
       16},
      {"<image href='a.png' width='9' height='9'/>", Bits({SvgLeftOut::kImage}), 0},
      {"<defs><path id='a' d='M0 0h4v4z'/><text>x</text></defs><use href='#a'/>", 0, 8},
      {"<use href='#a'/><rect width='4' height='4'/>", Bits({SvgLeftOut::kUse}), 16},
      {"<style>g rect { fill: none }</style><rect width='4' height='4'/>", Bits({SvgLeftOut::kStyleSheet}), 16},
      {"<style>rect { fill: none }</style><rect width='4' height='4'/>", 0, 0},
      // Half of a stroke's width is outside the outline.
      {"<rect x='2.5' y='2.5' width='4' height='4' stroke='#000'/>", 0, 25},
      {"<rect x='2' y='2' width='4' height='4' fill='none' style='stroke:#000;stroke-width:2'/>", 0, 32},
      {"<g stroke='#000'><rect x='2.5' y='2.5' width='4' height='4'/></g>", 0, 25},
      {"<line x1='2' y1='5.5' x2='22' y2='5.5' stroke='#000'/>", 0, 20},
      // The renderer does not draw a stroke that refers to a gradient or a
      // pattern, but draws its fallback paint.
      {"<rect x='2.5' y='2.5' width='4' height='4' fill='none' stroke='url(#g) #000'/>", Bits({SvgLeftOut::kStroke}),
       16},
      {"<rect x='2' y='2' width='4' height='4' fill='none' stroke='url(#g)'/>", Bits({SvgLeftOut::kStroke}), 0},
      // A stroke without width or paint, or on a hidden element, is not
      // visible.
      {"<rect width='4' height='4' stroke='#000' stroke-width='0'/>", 0, 16},
      {"<g stroke='currentColor' stroke-width='0'><rect width='4' height='4'/></g>", 0, 16},
      {"<g stroke='#000'><rect width='4' height='4' stroke='none'/></g>", 0, 16},
      {"<g stroke='#000' stroke-width='0'><rect width='4' height='4' stroke-width='inherit'/></g>", 0, 16},
      {"<rect width='4' height='4' stroke='#000' display='none'/>", 0, 0},
      // The renderer draws the fallback paint for a reference that it cannot
      // resolve.
      {"<rect width='4' height='4' fill='url(#g)'/>", Bits({SvgLeftOut::kPaintServer}), 0},
      {"<rect width='4' height='4' fill='url(#g) #000'/>", Bits({SvgLeftOut::kPaintServer}), 16},
      {"<linearGradient id='g'><stop offset='0'/></linearGradient><rect width='4' height='4'/>", 0, 16},
      {"<rect width='4' height='4' clip-path='url(#c)'/>", Bits({SvgLeftOut::kClip}), 16},
      {"<g style='clip-path: url(#c)'><rect width='4' height='4'/></g>", Bits({SvgLeftOut::kClip}), 16},
      {"<rect width='4' height='4' mask='url(#m)'/>", Bits({SvgLeftOut::kMask}), 16},
      {"<rect width='4' height='4' filter='url(#f)'/>", Bits({SvgLeftOut::kFilter}), 16},
      {"<path d='M0 0h4v4z' marker-end='url(#m)'/>", Bits({SvgLeftOut::kMarker}), 8},
      {"<rect width='4' height='4' clip-path='none' mask='none' filter='none' marker='none'/>", 0, 16},
      {"<foreignObject width='9' height='9'><p>Words</p><rect width='4' height='4'/></foreignObject>",
       Bits({SvgLeftOut::kForeign}), 0},
      {"<rect width='4' height='4'><animate attributeName='x' to='9'/></rect>", Bits({SvgLeftOut::kAnimation}), 16},
      {"<script>draw()</script><rect width='4' height='4'/>", Bits({SvgLeftOut::kAnimation}), 16},
      {"<blink><rect width='4' height='4'/></blink>", Bits({SvgLeftOut::kUnknownElement}), 0},
      // The renderer ignores elements from other vocabularies.
      {"<sodipodi:namedview pagecolor='#fff'/><metadata><rdf:RDF><cc:Work/></rdf:RDF></metadata><rect width='4' "
       "height='4'/>",
       0, 16},
      {"<switch><rect width='4' height='4'/></switch>", Bits({SvgLeftOut::kSwitch}), 16},
      {"<g opacity='0.9'><rect width='4' height='4'/></g>", Bits({SvgLeftOut::kGroupOpacity}), -1},
      {"<svg><rect width='4' height='4'/></svg>", 0, 16},
      {"<g transform='translate(10 5) rotate(10)'><svg><rect width='4' height='4'/></svg></g>",
       Bits({SvgLeftOut::kViewportClip}), 16},
      // An attribute that is not valid has no effect.
      {"<g transform='rotate(bad)'><rect width='4' height='4'/></g>", Bits({SvgLeftOut::kBadValue}), 16},
      {"<rect width='4' height='4' transform='matrix(1 2 3)'/>", Bits({SvgLeftOut::kBadValue}), 16},
      {"<rect width='4' height='4' transform='translate(9 9) turn(2)'/>", Bits({SvgLeftOut::kBadValue}), 16},
      {"<rect width='four' height='4'/>", Bits({SvgLeftOut::kBadValue}), 0},
      {"<rect width='4' height='4' fill='blurple'/>", Bits({SvgLeftOut::kBadValue}), 16},
      {"<rect width='4' height='4' fill-rule='oddeven' fill-opacity='lots' style='opacity:some;color:#12;'/>",
       Bits({SvgLeftOut::kBadValue}), 16},
      {"<svg viewBox='0 0 4'><rect width='4' height='4'/></svg>", Bits({SvgLeftOut::kBadValue}), 16},
      {"<svg preserveAspectRatio='sideways'><rect width='4' height='4'/></svg>", Bits({SvgLeftOut::kBadValue}), 16},
      // The renderer draws path data up to the error.
      {"<path d='M0 0h4v4h-4z M10 0h4v4 K'/>", Bits({SvgLeftOut::kBadPath}), 24},
      {"<polygon points='0,0 4,0 4,4 0,4 7'/>", Bits({SvgLeftOut::kBadPath}), 16},
      {"<path d='M0 0h99999999v4h-4z'/>", Bits({SvgLeftOut::kHeldNumber}), -1},
      {"<rect width='4' height='4' fill='&mine;#000'/>", Bits({SvgLeftOut::kUnknownEntity}), 16},
  };
  for (const Case& one : cases) {
    const Drawing drawing = DrawBody(one.body);
    EXPECT_EQ(drawing.report.leftOut, one.leftOut) << one.body;
    if (one.covered >= 0) {
      EXPECT_NEAR(drawing.Covered(), one.covered, 0.01) << one.body;
    }
  }

  // Each bit has a different name.
  std::vector<std::string> names;
  for (unsigned bit = 0; bit < 25; ++bit) {
    names.emplace_back(bn::draw::SvgLeftOutName(static_cast<SvgLeftOut>(1U << bit)));
    EXPECT_NE(names.back(), "unknown") << bit;
  }
  std::ranges::sort(names);
  EXPECT_EQ(std::ranges::adjacent_find(names), names.end());
  EXPECT_STREQ(bn::draw::SvgLeftOutName(SvgLeftOut::kStroke), "a stroke");
}

TEST(SvgRender, SkipsAnAttributeTooLongToHold) {
  const std::string spaces(300, ' ');
  // With a transform that is too long, the renderer leaves the element out.
  // With a color that is too long, it draws the element in the inherited color.
  const Drawing moved = DrawBody("<rect width='4' height='4' transform='" + spaces + "translate(5)'/>");
  EXPECT_EQ(moved.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  EXPECT_EQ(moved.Covered(), 0.0);
  const Drawing painted = DrawBody("<rect width='4' height='4' fill='" + spaces + "#fff'/>");
  EXPECT_EQ(painted.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  EXPECT_EQ(painted.Covered(), 16.0);
  // In `style`, the renderer ignores only the declaration that is too long.
  const Drawing styled = DrawBody("<rect width='4' height='4' style='fill:" + spaces + "#fff;fill-opacity:0.5'/>");
  EXPECT_EQ(styled.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  EXPECT_NEAR(styled.At(1, 1), 128, 1);
  // An attribute that the renderer does not use can have any length. An
  // embedded picture is an attribute of megabytes.
  const Drawing ignored = DrawBody("<rect width='4' height='4' id='" + std::string(100000, 'x') + "'/>");
  EXPECT_EQ(ignored.report.leftOut, 0u);
  EXPECT_EQ(ignored.Covered(), 16.0);
}

TEST(SvgRender, SkipsGroupsNestedTooDeep) {
  const auto nested = [](std::size_t groups) {
    std::string body;
    for (std::size_t i = 0; i < groups; ++i) {
      body += "<g>";
    }
    body += "<rect width='4' height='4'/>";
    for (std::size_t i = 0; i < groups; ++i) {
      body += "</g>";
    }
    return body + "<rect x='10' width='4' height='4'/>";
  };
  // The outermost `svg` counts toward kDeepest.
  const Drawing fits = DrawBody(nested(SvgRenderer::kDeepest - 1));
  EXPECT_EQ(fits.report.leftOut, 0u);
  EXPECT_EQ(fits.report.deepest, SvgRenderer::kDeepest);
  EXPECT_EQ(fits.Covered(), 32.0);
  for (const std::size_t groups : {SvgRenderer::kDeepest, SvgRenderer::kDeepest + 1, std::size_t{500}}) {
    const Drawing drawing = DrawBody(nested(groups));
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kTooDeep})) << groups;
    // The renderer skips the groups that are too deep, but not the next
    // element.
    EXPECT_TRUE(drawing.IsBox(10, 0, 14, 4, kBlack)) << groups;
  }
}

// ---- The order attributes come in ----

TEST(SvgRender, UsesATransformWrittenAfterPathDataThatItCanHold) {
  const std::string_view square = "M0 0h4v4h-4z";
  const Drawing before = DrawBody("<path transform='translate(10 2)' d='" + std::string(square) + "'/>");
  ASSERT_TRUE(before.IsBox(10, 2, 14, 6, kBlack));
  const Drawing after = DrawBody("<path d='" + std::string(square) + "' transform='translate(10 2)'/>");
  EXPECT_EQ(after.gray, before.gray);
  EXPECT_EQ(after.report.leftOut, 0u);

  // Without memory for definitions, the renderer can hold kHeldPathData bytes.
  // Test data of that length, and data that is one byte longer.
  const auto alone = [](const std::string& body) { return Draw(Svg(40, 20, body), 40, 20, 0, SIZE_MAX, 0); };
  const std::string held = std::string(square) + std::string(SvgRenderer::kHeldPathData - square.size(), ' ');
  const std::string twice = held + held;
  const Drawing longest = alone("<path d='" + held + "' transform='translate(10 2)'/>");
  EXPECT_EQ(longest.gray, before.gray);
  EXPECT_EQ(longest.report.leftOut, 0u);
  const std::string late = "<path d='" + held + " ' transform='translate(10 2)'/><rect width='2' height='2'/>";
  const Drawing tooLong = alone(late);
  EXPECT_EQ(tooLong.report.leftOut, Bits({SvgLeftOut::kLateTransform}));
  // The renderer leaves the shape out, because it would be in the wrong place,
  // and draws the next shape.
  EXPECT_TRUE(tooLong.IsBox(0, 0, 2, 2, kBlack));
  EXPECT_EQ(tooLong.report.shapes, 1u);
  const Drawing roomy = DrawBody(late);
  EXPECT_EQ(roomy.report.leftOut, 0u);
  EXPECT_EQ(roomy.report.shapes, 2u);
  EXPECT_EQ(roomy.At(10, 2), kBlack);
  EXPECT_DOUBLE_EQ(roomy.Covered(), 20);

  // The same limits apply to a polygon's points.
  const std::string points = "0,0 4,0 4,4 0,4" + std::string(SvgRenderer::kHeldPathData, ' ');
  const std::string polygon = "<polygon points='" + points + "' transform='translate(10 2)'/>";
  EXPECT_EQ(DrawBody("<polygon points='0,0 4,0 4,4 0,4' transform='translate(10 2)'/>").gray, before.gray);
  EXPECT_EQ(DrawBody(polygon).gray, before.gray);
  EXPECT_EQ(alone(polygon).report.leftOut, Bits({SvgLeftOut::kLateTransform}));

  // A transform before the data, a transform on a group, and a paint after the
  // data apply to data of any length.
  EXPECT_EQ(alone("<path transform='translate(10 2)' d='" + twice + "'/>").gray, before.gray);
  EXPECT_EQ(alone("<g transform='translate(10 2)'><path d='" + twice + "'/></g>").gray, before.gray);
  EXPECT_EQ(alone("<polygon transform='translate(10 2)' points='" + points + "'/>").gray, before.gray);
  const Drawing painted = alone("<path transform='translate(10 2)' d='" + twice + "' fill='#808080'/>");
  EXPECT_TRUE(painted.IsBox(10, 2, 14, 6, 128));
  const Drawing unpainted = alone("<path d='" + twice + "' fill='none'/><rect x='10' width='2' height='2'/>");
  EXPECT_TRUE(unpainted.IsBox(10, 0, 12, 2, kBlack));
  EXPECT_EQ(unpainted.report.shapes, 1u);
}

TEST(SvgRender, DrawsAnElementUntransformedIfItsTransformCannotBeParsed) {
  const std::string_view square = "M0 0h4v4h-4z";
  const std::string longer = std::string(square) + std::string(2 * SvgRenderer::kHeldPathData, ' ');
  for (const std::string_view tag : {"<path transform='rotate(' d='DATA'/>", "<path d='DATA' transform='rotate('/>",
                                     "<g transform='rotate('><path d='DATA'/></g>"}) {
    for (const std::string_view data : {square, std::string_view(longer)}) {
      for (const std::size_t definitions : {std::size_t{0}, std::size_t{8192}}) {
        const Drawing drawing = Draw(Svg(40, 20, WithData(tag, data)), 40, 20, 0, SIZE_MAX, definitions);
        EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, kBlack)) << tag << data.size() << " " << definitions;
        EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << tag << data.size() << " " << definitions;
      }
    }
  }
  // The transforms of the groups around the element still apply.
  const Drawing within =
      DrawBody("<g transform='translate(5 3)'><rect width='4' height='4' transform='scale(2) skew(3)'/></g>");
  EXPECT_TRUE(within.IsBox(5, 3, 9, 7, kBlack));
}

// The attributes of a shape, and two shapes that together look the same: one
// with only the fill, and one with only the stroke.
struct FillAndStroke {
  std::string_view attributes;
  std::string_view fill;
  std::string_view stroke;
};
constexpr FillAndStroke kFillAndStroke[] = {
    {.attributes = "fill='#ccc' stroke='#000' stroke-width='2'",
     .fill = "<path fill='#ccc' d='DATA'/>",
     .stroke = "<path fill='none' stroke='#000' stroke-width='2' d='DATA'/>"},
    {.attributes = "style='fill:none;stroke:#444;stroke-width:3;stroke-dasharray:4 2'",
     .fill = "",
     .stroke = "<path fill='none' stroke='#444' stroke-width='3' stroke-dasharray='4 2' d='DATA'/>"},
    {.attributes = "transform='translate(5 1) scale(.8)' stroke='#888'",
     .fill = "<path transform='translate(5 1) scale(.8)' d='DATA'/>",
     .stroke = "<path transform='translate(5 1) scale(.8)' fill='none' stroke='#888' d='DATA'/>"},
    {.attributes = "class='a'",
     .fill = "<path fill='#ddd' d='DATA'/>",
     .stroke = "<path fill='none' stroke='#222' stroke-width='1.5' d='DATA'/>"},
    {.attributes = "fill='none'", .fill = "", .stroke = ""},
};

TEST(SvgRender, FillsAndStrokesLongPathDataWhicheverOrderItsAttributesComeIn) {
  std::string data = "M2 2";
  for (int step = 0; step < 300; ++step) {
    data += "l.1 .05";
  }
  data += "V18H2Z";
  ASSERT_GT(data.size(), 4 * SvgRenderer::kHeldPathData);
  const std::string sheet = "<style>.a { fill: #ddd; stroke: #222; stroke-width: 1.5 }</style>";
  for (const FillAndStroke& one : kFillAndStroke) {
    // The renderer can draw each of these two shapes without holding the data.
    const std::string two = WithData(std::string(one.fill) + std::string(one.stroke), data);
    const Drawing wanted = Draw(Svg(40, 20, two), 40, 20, 0, SIZE_MAX, 0);
    ASSERT_EQ(wanted.report.leftOut, 0u) << one.attributes;
    const std::string attributes(one.attributes);
    for (const std::string& shape : {"<path " + attributes + " d='DATA'/>", "<path d='DATA' " + attributes + "/>",
                                     "<defs><path id='p' d='DATA' " + attributes + "/></defs><use href='#p'/>"}) {
      const std::string file = Svg(40, 20, sheet + WithData(shape, data));
      const Drawing drawing = Draw(file, 40, 20);
      EXPECT_EQ(drawing.gray, wanted.gray) << shape;
      EXPECT_EQ(drawing.report.leftOut, 0u) << shape;
      EXPECT_EQ(drawing.report.shapes, wanted.report.shapes) << shape;
      EXPECT_EQ(drawing.report.strokes, wanted.report.strokes) << shape;
      EXPECT_EQ(drawing.report.commands, wanted.report.commands) << shape;
      for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{511}}) {
        EXPECT_EQ(Draw(file, 40, 20, 3, piece).gray, wanted.gray) << shape << piece;
      }
    }
  }
}

TEST(SvgRender, HoldsPathDataInTheMemoryThatDefinitionsLeaveFree) {
  // The renderer can hold data as long as the free memory, less kHeldSpare. It
  // draws longer data as the data arrives, without the stroke.
  const std::string_view square = "M2 2h12v9h-12z";
  const std::string_view defined = "<rect id='r' width='4' height='4'/>";
  const std::size_t size = 3 * SvgRenderer::kHeldPathData;
  const std::string path =
      "<path d='" + std::string(square) + std::string(size - square.size(), ' ') + "' stroke='#000'/>";
  const std::string plain = Svg(40, 20, path);
  const std::string after = Svg(40, 20, "<defs>" + std::string(defined) + "</defs>" + path);
  const std::size_t needed = size + SvgRenderer::kHeldSpare;
  const std::size_t kept = defined.size() + std::string_view("</defs>").size() + SvgRenderer::kBytesPerDefinition;
  const Drawing wanted = DrawBody("<path d='" + std::string(square) + "' stroke='#000'/>");
  ASSERT_EQ(wanted.report.strokes, 1u);
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}}) {
    for (const auto& [file, room] : {std::pair(plain, needed), std::pair(after, needed + kept)}) {
      const Drawing held = Draw(file, 40, 20, 0, piece, room);
      EXPECT_EQ(held.gray, wanted.gray) << piece;
      EXPECT_EQ(held.report.leftOut, 0u) << piece;
      const Drawing longer = Draw(file, 40, 20, 0, piece, room - 1);
      EXPECT_EQ(longer.report.leftOut, Bits({SvgLeftOut::kStroke})) << piece;
      EXPECT_EQ(longer.report.shapes, 1u) << piece;
      EXPECT_EQ(longer.report.strokes, 0u) << piece;
    }
  }
  // The renderer ignores free memory that is smaller than `held_`.
  const std::string own = Svg(40, 20,
                              "<path d='" + std::string(square) +
                                  std::string(SvgRenderer::kHeldPathData - square.size(), ' ') + "' stroke='#000'/>");
  for (const std::size_t room : {std::size_t{0}, std::size_t{100}, SvgRenderer::kHeldPathData, needed}) {
    EXPECT_EQ(Draw(own, 40, 20, 0, SIZE_MAX, room).gray, wanted.gray) << room;
  }
  // Held data does not change the definitions, and its memory is free again
  // after the shape.
  const std::string both = "<defs>" + std::string(defined) + "</defs>" + path +
                           "<defs><rect id='s' x='20' width='4' height='4'/></defs>" + path +
                           "<use href='#r' x='30'/><use href='#s'/>";
  const Drawing used = Draw(Svg(40, 20, both), 40, 20, 0, 5, size + 256);
  EXPECT_EQ(used.report.leftOut, 0u);
  EXPECT_EQ(used.report.strokes, 2u);
  EXPECT_EQ(used.At(21, 1), kBlack);
  EXPECT_EQ(used.At(31, 1), kBlack);
  // When definitions have filled the memory, the renderer holds the next
  // shape's data in `held_`.
  const std::string filling = "<defs><g id='" + std::string(needed, 'n') + "'/></defs>";
  const Drawing filled =
      Draw(Svg(40, 20, path + filling + "<path d='" + std::string(square) + "' stroke='#000'/>"), 40, 20, 0, 5, needed);
  EXPECT_EQ(filled.report.kept, needed);
  EXPECT_EQ(filled.report.leftOut, Bits({SvgLeftOut::kNoRoom}));
  EXPECT_EQ(filled.report.strokes, 2u);
}

TEST(SvgRender, HoldsTheEntitiesInLongPathData) {
  // The renderer cannot split the text of an entity, so test entities at every
  // position around the end of `held_`.
  const Drawing wanted = DrawBody("<path d='M2 2h12v9h-12z' stroke='#000'/>");
  for (std::size_t spaces = SvgRenderer::kHeldPathData - 40; spaces < SvgRenderer::kHeldPathData + 8; ++spaces) {
    std::string data = "M2 2h12" + std::string(spaces, ' ');
    for (int i = 0; i < 40; ++i) {
      data += "&#32;";
    }
    data += "v9h-12z";
    const std::string file = Svg(40, 20, "<path d='" + data + "' stroke='#000'/>");
    for (const std::size_t piece : {SIZE_MAX, std::size_t{3}}) {
      const Drawing drawing = Draw(file, 40, 20, 0, piece);
      EXPECT_EQ(drawing.gray, wanted.gray) << spaces;
      EXPECT_EQ(drawing.report.leftOut, 0u) << spaces;
    }
  }
  // Without memory for definitions, kHeldSpare entities fit after data that
  // fills the rest of `held_`. With one more entity, the renderer drops the
  // outline.
  const std::string_view square = "M2 2h12v9h-12z";
  std::string data = std::string(square) + std::string(SvgRenderer::kHeldPathData - square.size(), ' ');
  for (std::size_t i = 0; i < SvgRenderer::kHeldSpare; ++i) {
    data += "&#32;";
  }
  const Drawing most = Draw(Svg(40, 20, "<path d='" + data + "' stroke='#000'/>"), 40, 20, 0, SIZE_MAX, 0);
  EXPECT_EQ(most.gray, wanted.gray);
  EXPECT_EQ(most.report.leftOut, 0u);
  const Drawing more = Draw(Svg(40, 20, "<path d='" + data + "&#32;' stroke='#000'/>"), 40, 20, 0, SIZE_MAX, 0);
  EXPECT_EQ(more.report.leftOut, Bits({SvgLeftOut::kBadPath}));
  EXPECT_EQ(more.Covered(), 0.0);
}

TEST(SvgRender, DrawsLongPathDataAsItArrives) {
  // The outline is a staircase of a thousand short lines, far longer than
  // `held_`.
  std::string data = "M0 0";
  for (int step = 0; step < 500; ++step) {
    data += "h.08v.04";
  }
  data += "H0Z";
  ASSERT_GT(data.size(), 4 * SvgRenderer::kHeldPathData);
  const std::string file = Svg(40, 20, "<path d='" + data + "'/>");
  // Test with no memory for the data, with memory for a part of it, and with
  // memory for all of it.
  for (const std::size_t definitions : {std::size_t{0}, std::size_t{1500}, std::size_t{8192}}) {
    for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{5}, std::size_t{511}, std::size_t{4096}}) {
      const Drawing drawing = Draw(file, 40, 20, 0, piece, definitions);
      EXPECT_EQ(drawing.status, SvgStatus::kOk) << definitions << " " << piece;
      EXPECT_EQ(drawing.gray, Filled(data, "", FillRule::kNonZero, kBlack, 40, 20)) << definitions << " " << piece;
      EXPECT_NEAR(drawing.Covered(), 400, 1) << definitions << " " << piece;
      EXPECT_EQ(drawing.report.commands, 1003u) << definitions << " " << piece;
    }
  }
}

// ---- Strips and pieces ----

TEST(SvgRender, DrawsTheSameInAnyStripsAndAnyPieces) {
  std::string longPath = "M2 30";
  for (int step = 0; step < 300; ++step) {
    longPath += "l.15-.05 .02.09";
  }
  const std::string file =
      "<?xml version='1.0'?>\n<!-- Something of everything. -->\n"
      "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 120 90' width='60' height='45'>\n"
      "  <title>Everything</title>\n"
      "  <rect width='100%' height='100%' fill='#eee'/>\n"
      "  <g transform='translate(6 6)' fill='#444'>\n"
      "    <rect width='36' height='24' rx='5'/>\n"
      "    <circle cx='60' cy='12' r='12' fill='black'/>\n"
      "    <ellipse cx='90' cy='12' rx='15' ry='7' style='fill: rgb(50%, 50%, 50%); fill-opacity: .5'/>\n"
      "    <g transform='rotate(15 24 54)'>\n"
      "      <polygon points='6,36 42,36 42,66 24,54 6,66' fill='#888' fill-rule='evenodd'/>\n"
      "      <polyline points='12 42 36 42 24 51' fill='white'/>\n"
      "    </g>\n"
      "  </g>\n"
      "  <path fill-rule='evenodd' d='M66 42h42v36h-42z M75 51v18h24v-18z' opacity='0.8'/>\n"
      "  <path d='M70&#32;45c5-9 12 9 20 0s9 12 2 14z' transform='translate(2)' fill='#222'/>\n"
      "  <svg x='72' y='55' width='30' height='10' viewBox='0 0 100 100' preserveAspectRatio='none'>\n"
      "    <circle cx='50' cy='50' r='50' fill='&#35;222'/>\n"
      "  </svg>\n"
      "  <path fill='#666' d='" +
      longPath +
      "L50 80 2 80z'/>\n"
      "  <g display='none'><rect width='120' height='90'/></g>\n"
      "  <defs>\n"
      "    <path id='leaf' d='M0 0c4-6 10-6 14 0c-4 6-10 6-14 0z'/>\n"
      "    <g id='sprig' fill='#555'>\n"
      "      <use xlink:href='#leaf'/><use xlink:href='#leaf' transform='translate(0 8) rotate(-20)'/>\n"
      "    </g>\n"
      "  </defs>\n"
      "  <use xlink:href='#sprig' x='8' y='70'/>\n"
      "  <use href='#leaf' transform='translate(116 84) scale(-1 1)' fill='#999'/>\n"
      "  <svg x='40' y='66' width='20' height='14.5'><circle cx='10' cy='7' r='12' fill='#333'/></svg>\n"
      "  <text x='6' y='84'>Not drawn</text>\n"
      "  <line x1='0' y1='0' x2='120' y2='90' stroke='red'/>\n"
      "</svg>\n";
  const Drawing whole = Draw(file, 60, 45);
  ASSERT_EQ(whole.status, SvgStatus::kOk);
  EXPECT_EQ(whole.report.leftOut, Bits({SvgLeftOut::kText}));
  EXPECT_EQ(whole.report.shapes, 14u);
  EXPECT_EQ(whole.report.strokes, 1u);
  EXPECT_GT(whole.Covered(), 500.0);
  EXPECT_GT(whole.report.kept, 150u);
  EXPECT_GT(whole.report.reused, 250u);
  for (const std::size_t stripRows : {std::size_t{1}, std::size_t{7}, std::size_t{44}, std::size_t{64}}) {
    for (const std::size_t piece : {std::size_t{1}, std::size_t{3}, std::size_t{17}, std::size_t{1000}, SIZE_MAX}) {
      const Drawing cut = Draw(file, 60, 45, stripRows, piece);
      ASSERT_EQ(cut.gray, whole.gray) << "strips of " << stripRows << ", pieces of " << piece;
      EXPECT_EQ(cut.status, SvgStatus::kOk);
      EXPECT_EQ(cut.report.leftOut, whole.report.leftOut);
      EXPECT_EQ(cut.report.elements, whole.report.elements);
      EXPECT_EQ(cut.report.shapes, whole.report.shapes);
      EXPECT_EQ(cut.report.commands, whole.report.commands);
      EXPECT_EQ(cut.report.kept, whole.report.kept);
      EXPECT_EQ(cut.report.reused, whole.report.reused);
    }
  }
}

// ---- What is defined in one place and used in another ----

constexpr std::string_view kBlock = "<defs><rect id='a' width='4' height='3'/></defs>";

std::string With(std::string_view defs, std::string_view rest) {
  std::string body(defs);
  body += rest;
  return body;
}

TEST(SvgRender, AUseDrawsWhatDefsContainsWhereTheUseIs) {
  const Drawing unused = DrawBody(kBlock);
  EXPECT_TRUE(unused.IsBox(0, 0, 0, 0, kBlack));
  EXPECT_EQ(unused.report.shapes, 0u);
  EXPECT_EQ(unused.report.leftOut, 0u);
  for (const std::string_view use :
       {"<use href='#a' x='10' y='5'/>", "<use xlink:href='#a' x='10' y='5'/>", "<use x='10' href=' #a ' y='5'></use>",
        "<use href='#a' transform='translate(10 5)'/>", "<use href='&#35;a' x='10' y='5'><title>A box</title></use>"}) {
    const Drawing drawing = DrawBody(With(kBlock, use));
    EXPECT_TRUE(drawing.IsBox(10, 5, 14, 8, kBlack)) << use;
    EXPECT_EQ(drawing.report.leftOut, 0u) << use;
    EXPECT_EQ(drawing.report.shapes, 1u) << use;
  }
  const Drawing twice = DrawBody(With(kBlock, "<use href='#a'/><use href='#a' x='4' y='3'/>"));
  EXPECT_EQ(twice.At(3, 2), kBlack);
  EXPECT_EQ(twice.At(4, 3), kBlack);
  EXPECT_EQ(twice.At(4, 2), kWhite);
  EXPECT_DOUBLE_EQ(twice.Covered(), 24);
  EXPECT_EQ(twice.report.shapes, 2u);
  // The file has two `defs`, and one name is the start of the other.
  const Drawing two = DrawBody(
      "<defs><rect id='a' width='4' height='3'/></defs><g><defs><rect id='ab' width='2' height='2'/></defs></g>"
      "<use href='#ab' x='20'/><use href='#a' x='10' y='5'/>");
  EXPECT_EQ(two.report.leftOut, 0u);
  EXPECT_EQ(two.At(21, 1), kBlack);
  EXPECT_EQ(two.At(13, 7), kBlack);
  EXPECT_DOUBLE_EQ(two.Covered(), 16);
}

TEST(SvgRender, AUseMovesWhatItDrawsByItsXAndYInsideItsTransform) {
  EXPECT_TRUE(DrawBody(With(kBlock, "<use href='#a' transform='scale(2)' x='3' y='1'/>")).IsBox(6, 2, 14, 8, kBlack));
  EXPECT_TRUE(DrawBody(With(kBlock, "<g transform='translate(20 10)'><use href='#a' x='1'/></g>"))
                  .IsBox(21, 10, 25, 13, kBlack));
  // The element's own transform applies first.
  EXPECT_TRUE(DrawBody("<defs><rect id='a' width='4' height='3' transform='translate(1 1)'/></defs>"
                       "<use href='#a' transform='scale(2)'/>")
                  .IsBox(2, 2, 10, 8, kBlack));
  // A transform around the `defs` does not apply.
  EXPECT_TRUE(DrawBody("<g transform='translate(20 10)'><defs><rect id='a' width='4' height='3'/></defs></g>"
                       "<use href='#a'/>")
                  .IsBox(0, 0, 4, 3, kBlack));
  // A percentage refers to the viewport around the `use`.
  EXPECT_TRUE(DrawBody(With(kBlock, "<use href='#a' x='50%' y='25%'/>")).IsBox(20, 5, 24, 8, kBlack));
}

TEST(SvgRender, PaintsWhatAUseDrawsAsTheUseWhereItSetsNoPaintOfItsOwn) {
  const std::string_view defs =
      "<defs><rect id='plain' width='4' height='4'/>"
      "<rect id='gray' width='4' height='4' fill='#808080'/></defs>";
  const Drawing drawing = DrawBody(With(defs,
                                        "<use href='#plain' fill='#404040'/>"
                                        "<use href='#gray' x='10' fill='#404040'/>"
                                        "<g fill='#c0c0c0'><use href='#plain' y='10'/></g>"
                                        "<use href='#plain' x='20' style='fill:#202020'/>"
                                        "<use href='#plain' x='30' color='#606060' fill='currentColor'/>"));
  EXPECT_EQ(drawing.At(1, 1), 0x40);
  EXPECT_EQ(drawing.At(11, 1), 0x80);
  EXPECT_EQ(drawing.At(1, 11), 0xc0);
  EXPECT_EQ(drawing.At(21, 1), 0x20);
  EXPECT_EQ(drawing.At(31, 1), 0x60);
  EXPECT_EQ(drawing.report.leftOut, 0u);
  // The element does not inherit the paint from around the `defs`.
  EXPECT_EQ(DrawBody("<g fill='#808080'><defs><rect id='a' width='4' height='4'/></defs></g><use href='#a'/>").At(1, 1),
            kBlack);
  // A `use` with `visibility:hidden` or `display:none` draws nothing.
  const Drawing hidden = DrawBody(With(defs,
                                       "<use href='#plain' visibility='hidden'/>"
                                       "<use href='#plain' x='10' display='none'/>"
                                       "<use href='#plain' x='20' fill='none'/>"));
  EXPECT_TRUE(hidden.IsBox(0, 0, 0, 0, kBlack));
  EXPECT_EQ(hidden.report.leftOut, 0u);
  // The element can override an inherited `visibility`.
  EXPECT_EQ(DrawBody("<defs><rect id='a' width='4' height='4' visibility='visible'/></defs>"
                     "<use href='#a' visibility='hidden'/>")
                .At(1, 1),
            kBlack);
  EXPECT_NEAR(DrawBody(With(defs, "<use href='#plain' fill-opacity='0.5'/>")).At(1, 1), 127, 1);
  // The renderer applies the opacity of a `use` to each shape separately, as it
  // does for a group.
  const Drawing faint = DrawBody(With(defs, "<use href='#plain' opacity='0.5'/>"));
  EXPECT_NEAR(faint.At(1, 1), 127, 1);
  EXPECT_EQ(faint.report.leftOut, Bits({SvgLeftOut::kGroupOpacity}));
}

TEST(SvgRender, AUseDrawsAGroupAndItsContents) {
  const Drawing drawing = DrawBody(
      "<defs><g id='pair' transform='translate(2 2)' fill='#808080'>"
      "<rect width='2' height='2'/><title>Two</title>"
      "<rect x='4' width='2' height='2' fill='black'/></g></defs>"
      "<use href='#pair' x='10'/>");
  EXPECT_EQ(drawing.report.shapes, 2u);
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.At(12, 2), 0x80);
  EXPECT_EQ(drawing.At(13, 3), 0x80);
  EXPECT_EQ(drawing.At(14, 2), kWhite);
  EXPECT_EQ(drawing.At(16, 2), kBlack);
  EXPECT_EQ(drawing.At(17, 3), kBlack);
  EXPECT_EQ(drawing.At(18, 3), kWhite);
  // A `use` can draw an element inside a group without the group. The group's
  // attributes do not apply.
  const Drawing inner = DrawBody(
      "<defs><g id='pair' transform='translate(2 2)' fill='#808080'>"
      "<rect id='one' width='2' height='2'/><rect x='4' width='2' height='2'/></g></defs>"
      "<use href='#one' x='10'/>");
  EXPECT_TRUE(inner.IsBox(10, 0, 12, 2, kBlack));
  // The renderer cannot find a name that is written with an entity. It must not
  // confuse that name with the group's name.
  const Drawing unnamed = DrawBody(
      "<defs><g id='a'><rect id='&#97;' width='2' height='2'/>"
      "<rect x='4' width='2' height='2'/></g></defs><use href='#a'/>");
  EXPECT_EQ(unnamed.report.shapes, 2u);
  EXPECT_EQ(unnamed.report.leftOut, 0u);
  // The renderer reports content that it cannot draw only where a `use` draws
  // the definition.
  const Drawing texted = DrawBody("<defs><g id='g'><text>Words</text><rect width='2' height='2'/></g></defs>");
  EXPECT_EQ(texted.report.leftOut, 0u);
  const Drawing used = DrawBody(
      "<defs><g id='g'><text>Words</text><rect width='2' height='2'/></g></defs>"
      "<use href='#g'/>");
  EXPECT_EQ(used.report.leftOut, Bits({SvgLeftOut::kText}));
  EXPECT_TRUE(used.IsBox(0, 0, 2, 2, kBlack));
}

TEST(SvgRender, KeepsDefinitionsInsideAUsedElementOnlyOnce) {
  const std::string_view defined =
      "<g id='a'><defs><rect id='b' x='10' width='2' height='2'/></defs><rect width='4' height='4'/></g>";
  const std::string file = Svg(
      40, 20, "<defs>" + std::string(defined) + "</defs><use href='#a'/><use href='#b' y='6'/><use href='#a' y='12'/>");
  const Drawing drawing = Draw(file, 40, 20);
  EXPECT_EQ(drawing.status, SvgStatus::kOk);
  EXPECT_EQ(drawing.report.leftOut, 0u);
  // The file draws the group twice, without the inner `defs`, and draws the
  // contents of the inner `defs` once by name.
  EXPECT_EQ(drawing.report.shapes, 3u);
  EXPECT_EQ(drawing.At(0, 0), kBlack);
  EXPECT_EQ(drawing.At(3, 3), kBlack);
  EXPECT_EQ(drawing.At(10, 0), kWhite);
  EXPECT_EQ(drawing.At(10, 6), kBlack);
  EXPECT_EQ(drawing.At(11, 7), kBlack);
  EXPECT_EQ(drawing.At(3, 15), kBlack);
  EXPECT_DOUBLE_EQ(drawing.Covered(), 16 + 4 + 16);
  // A `use` must not copy the inner `defs` or record its names again. So the
  // renderer needs only enough memory for the contents of `defs` and two
  // records.
  const std::size_t held = defined.size() + std::string_view("</defs>").size();
  EXPECT_EQ(drawing.report.kept, held);
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
    const Drawing exact = Draw(file, 40, 20, 0, piece, held + (2 * SvgRenderer::kBytesPerDefinition));
    EXPECT_EQ(exact.gray, drawing.gray) << piece;
    EXPECT_EQ(exact.report.leftOut, 0u) << piece;
    EXPECT_EQ(exact.report.kept, held) << piece;
  }
}

TEST(SvgRender, AUsedElementCanItselfContainAUse) {
  const Drawing drawing = DrawBody(
      "<defs><rect id='dot' width='2' height='2'/>"
      "<g id='row'><use href='#dot'/><use href='#dot' x='4'><desc>Again</desc></use></g>"
      "<use id='moved' href='#row' transform='translate(30 0)'/></defs>"
      "<use href='#row' y='3'/><use href='#row' x='20' y='10' fill='#808080'/>"
      "<use href='#moved' y='16'/>");
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.shapes, 6u);
  EXPECT_EQ(drawing.At(0, 3), kBlack);
  EXPECT_EQ(drawing.At(2, 3), kWhite);
  EXPECT_EQ(drawing.At(5, 4), kBlack);
  EXPECT_EQ(drawing.At(20, 10), 0x80);
  EXPECT_EQ(drawing.At(25, 11), 0x80);
  EXPECT_EQ(drawing.At(30, 16), kBlack);
  EXPECT_EQ(drawing.At(35, 17), kBlack);
  EXPECT_NEAR(drawing.Covered(), 16 + (8 * (255.0 - 0x80) / 255), 0.001);
}

// Returns one or two random shapes as SVG.
std::string AnyShape(std::mt19937& random) {
  const auto upTo = [&random](unsigned count) { return std::to_string(random() % count); };
  std::string paint;
  if (random() % 3 == 0) {
    paint = Joined({" fill='#", upTo(10), upTo(10), upTo(10), "'"});
  }
  if (random() % 5 == 0) {
    paint += " fill-rule='evenodd'";
  }
  switch (random() % 5) {
    case 0:
      return Joined({"<rect x='", upTo(40), "' y='", upTo(30), "' width='", upTo(20), ".5' height='", upTo(14),
                     ".25' rx='", upTo(4), "'", paint, "/>"});
    case 1:
      return Joined({"<circle cx='", upTo(50), "' cy='", upTo(36), "' r='", upTo(12), ".5'", paint, "/>"});
    case 2:
      return Joined({"<path", paint,    " d='M", upTo(40), " ", upTo(30), "c",   upTo(20),
                     " -",    upTo(20), " ",     upTo(30), " ", upTo(20), " ",   upTo(12),
                     " ",     upTo(16), "l-",    upTo(20), " ", upTo(9),  "z'/>"});
    case 3: {
      // This data is too long to hold, so the renderer draws it as it arrives.
      std::string data = Joined({"M", upTo(30), " ", upTo(20)});
      for (int step = 0; step < 120; ++step) {
        data += Joined({"l.", upTo(9), step % 2 == 0 ? " ." : "-.", upTo(9)});
      }
      return "<path" + paint + " d='" + data + "l-9 9z'/>";
    }
    default:
      return Joined({"<g transform='translate(",
                     upTo(9),
                     " ",
                     upTo(9),
                     ")'",
                     paint,
                     "><polygon points='",
                     upTo(30),
                     ",",
                     upTo(20),
                     " ",
                     upTo(30),
                     ",",
                     upTo(20),
                     " ",
                     upTo(30),
                     ",",
                     upTo(20),
                     "'/><ellipse cx='",
                     upTo(40),
                     "' cy='",
                     upTo(30),
                     "' rx='",
                     upTo(9),
                     "' ry='",
                     upTo(6),
                     "'/></g>"});
  }
}

TEST(SvgRender, DrawsAUsedElementAsIfItWereWrittenWhereItIsUsed) {
  std::mt19937 random = Repeatable(47);
  const auto upTo = [&random](unsigned count) { return std::to_string(random() % count); };
  for (int round = 0; round < 60; ++round) {
    // Each file has a few definitions and a few uses. The test replaces each
    // `use` with a group that contains the same shape and has the attributes of
    // the `use`, and compares the two drawings.
    std::vector<std::string> things;
    std::string used = "<defs>";
    for (int thing = 0; thing < 4; ++thing) {
      things.push_back(AnyShape(random));
      // Add the name to the shape's first tag.
      std::string named = things.back();
      named.insert(named.find_first_of(" >"), " id='t" + std::to_string(thing) + "'");
      used += named;
    }
    used += "</defs>";
    std::string written;
    for (int use = 0; use < 6; ++use) {
      const std::size_t which = random() % things.size();
      std::string says;
      if (random() % 2 == 0) {
        says += Joined({" fill='#", upTo(10), upTo(10), upTo(10), "'"});
      }
      if (random() % 4 == 0) {
        says += " fill-opacity='." + upTo(10) + "'";
      }
      std::string moved;
      std::string place;
      switch (random() % 3) {
        case 0:
          moved = Joined({" transform='translate(", upTo(12), " ", upTo(8), ") rotate(", upTo(40), ") scale(.",
                          std::to_string(5 + (random() % 5)), ")'"});
          place = moved;
          break;
        case 1: {
          const std::string x = upTo(15);
          const std::string y = upTo(9);
          moved.append(" x='").append(x).append("' y='").append(y).append("'");
          place.append(" transform='translate(").append(x).append(" ").append(y).append(")'");
          break;
        }
        default:
          break;
      }
      used.append("<use href='#t").append(std::to_string(which)).append("'").append(says).append(moved).append("/>");
      written.append("<g").append(says).append(place).append(">").append(things[which]).append("</g>");
    }
    const Drawing byUse = DrawBody(used, 60, 40);
    const Drawing inPlace = DrawBody(written, 60, 40);
    ASSERT_EQ(byUse.gray, inPlace.gray) << round << ": " << used;
    ASSERT_EQ(byUse.report.shapes, inPlace.report.shapes) << round;
    ASSERT_EQ(byUse.report.commands, inPlace.report.commands) << round;
    ASSERT_EQ(byUse.report.leftOut, inPlace.report.leftOut) << round;
    const auto stripRows = static_cast<std::size_t>(1 + (random() % 40));
    const auto piece = static_cast<std::size_t>(1 + (random() % 50));
    const Drawing cut = Draw(Svg(60, 40, used), 60, 40, stripRows, piece);
    ASSERT_EQ(cut.gray, byUse.gray) << round << ": " << used;
    ASSERT_EQ(cut.report.reused, byUse.report.reused) << round;
    ASSERT_EQ(cut.report.kept, byUse.report.kept) << round;
  }
}

TEST(SvgRender, AUseOfAMissingElementDrawsNothingAndReportsIt) {
  const std::string longest(SvgRenderer::kLongestId, 'n');
  const std::string cases[] = {
      With(kBlock, "<use href='#b'/>"),  // No element has this name.
      With(kBlock, "<use href='#A'/>"),
      With(kBlock, "<use href='#ab'/>"),                                    // The name begins with a defined name.
      "<defs><rect id='ab' width='4' height='3'/></defs><use href='#a'/>",  // A defined name begins with this name.
      With(kBlock, "<use/>"),                                               // The `use` has no name.
      With(kBlock, "<use href=''/>"),
      With(kBlock, "<use href='#'/>"),
      With(kBlock, "<use href='a'/>"),  // This is not a reference to an element in the file.
      With(kBlock, "<use href='other.svg#a'/>"),
      With(kBlock, "<use href='#a b'/>"),
      "<use href='#a'/><defs><rect id='a' width='4' height='3'/></defs>",      // The definition comes after the `use`.
      "<defs><rect id='&#97;' width='4' height='3'/></defs><use href='#a'/>",  // The name contains an entity.
      "<defs><rect id='x&#97;' width='4' height='3'/></defs><use href='#xa'/>",
      "<defs><rect id='x&#97;' width='4' height='3'/></defs><use href='#x&amp;#97;'/>",
      "<defs><rect id='' width='4' height='3'/></defs><use href='#'/>",
      "<defs><rect id=\"a'b\" width='4' height='3'/></defs><use href='#a'/>",
      "<defs><rect id='" + longest + "n' width='4' height='3'/></defs><use href='#" + longest +
          "n'/>",  // The name is too long.
      "<defs><rect xml:id='a' width='4' height='3'/></defs><use href='#a'/>",
  };
  for (const std::string& body : cases) {
    const Drawing drawing = DrawBody(body);
    EXPECT_TRUE(drawing.IsBox(0, 0, 0, 0, kBlack)) << body;
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kUse})) << body;
  }
  // The renderer finds a name of the longest length.
  EXPECT_TRUE(DrawBody("<defs><rect id='" + longest + "' width='4' height='3'/></defs><use href='#" + longest + "'/>")
                  .IsBox(0, 0, 4, 3, kBlack));
  // The renderer does not keep an element that it draws in place, so a `use`
  // cannot draw it.
  const Drawing outside = DrawBody("<rect id='a' width='4' height='3'/><use href='#a' x='10'/>");
  EXPECT_TRUE(outside.IsBox(0, 0, 4, 3, kBlack));
  EXPECT_EQ(outside.report.leftOut, Bits({SvgLeftOut::kUse}));
  // The renderer skips a `defs` inside a `text`.
  const Drawing passedOver = DrawBody("<text><defs><rect id='a' width='4' height='3'/></defs></text><use href='#a'/>");
  EXPECT_TRUE(passedOver.IsBox(0, 0, 0, 0, kBlack));
  EXPECT_EQ(passedOver.report.leftOut, Bits({SvgLeftOut::kText, SvgLeftOut::kUse}));
  // The renderer never draws the contents of a `use` element.
  const Drawing within = DrawBody(With(kBlock,
                                       "<use href='#a'><rect width='9' height='9'/></use>"
                                       "<use href='#none'><rect width='9' height='9'/></use>"));
  EXPECT_TRUE(within.IsBox(0, 0, 4, 3, kBlack));
  // If two elements have the same name, the renderer uses the element that ends
  // first.
  const Drawing twice = DrawBody(
      "<defs><rect id='a' width='4' height='3'/><rect id='a' width='9' height='9'/></defs>"
      "<use href='#a'/>");
  EXPECT_TRUE(twice.IsBox(0, 0, 4, 3, kBlack));
}

TEST(SvgRender, AUseDrawsWhatAHiddenGroupHolds) {
  // A hidden group draws nothing itself, but a `use` can draw an element inside
  // it.
  const std::string sheet = "<style>.h{display:none}</style>";
  for (const std::string_view group :
       {"<g display='none'>HELD</g>", "<g style='display:none'>HELD</g>", "<g class='h'>HELD</g>",
        "<a display='none'>HELD</a>", "<svg display='none' width='3' height='3'>HELD</svg>",
        "<g><g display='none'><g>HELD</g></g></g>", "<g display='none'><defs>HELD</defs></g>",
        "<g display='none'><g display='none'>HELD</g></g>", "<defs/><g display='none'>HELD</g><defs></defs>"}) {
    for (const std::string_view held :
         {"<rect id='a' width='4' height='3'/>", "<g id='a'><rect width='4' height='3'/></g>",
          "<symbol id='a'><rect width='4' height='3'/></symbol>",
          "<text>Words</text><rect id='b' width='9' height='9'/><rect width='4' height='3' id='a'></rect>"}) {
      std::string body(group);
      body.replace(body.find("HELD"), 4, held);
      const std::string file = Svg(40, 20, sheet + body + "<use href='#a' x='10' y='5'/>");
      for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}}) {
        const Drawing drawing = Draw(file, 40, 20, 0, piece);
        EXPECT_TRUE(drawing.IsBox(10, 5, 14, 8, kBlack)) << body << piece;
        EXPECT_EQ(drawing.report.leftOut, 0u) << body << piece;
        EXPECT_EQ(drawing.report.shapes, 1u) << body << piece;
      }
      EXPECT_EQ(DrawBody(sheet + body).Covered(), 0.0) << body;
    }
  }
  // An element with its own `display:none` stays hidden in a `use`.
  const std::string_view hidden =
      "<g display='none'><g id='a' display='none'><rect id='b' width='4' height='3'/></g>"
      "<rect id='c' width='4' height='3' style='display:none'/></g>";
  EXPECT_EQ(DrawBody(std::string(hidden) + "<use href='#a'/><use href='#c'/>").Covered(), 0.0);
  EXPECT_TRUE(DrawBody(std::string(hidden) + "<use href='#b'/>").IsBox(0, 0, 4, 3, kBlack));
  // A `use` must not copy the hidden group inside its element again. The memory
  // has room only for the contents of `defs` and two records.
  const std::string_view inside =
      "<g id='a'><g display='none'><rect id='b' width='9' height='9'/></g><rect width='4' height='3'/></g></defs>";
  const std::string twice = Joined({"<defs>", inside, "<use href='#a'/><use href='#a' x='10'/>"});
  const Drawing used =
      Draw(Svg(40, 20, twice), 40, 20, 0, SIZE_MAX, inside.size() + (2 * SvgRenderer::kBytesPerDefinition));
  EXPECT_EQ(used.report.leftOut, 0u);
  EXPECT_EQ(used.report.kept, inside.size());
  EXPECT_EQ(used.report.shapes, 2u);
}

TEST(SvgRender, WhatAHiddenGroupHoldsLeavesMostOfTheMemoryForDefinitions) {
  // The hidden group is far larger than the memory. A rule, a gradient, and a
  // `defs` after it need most of the memory.
  constexpr std::size_t kRoom = 4096;
  constexpr std::size_t kShare = kRoom / SvgRenderer::kHiddenShare;
  std::string hidden = "<g display='none'><rect id='first' x='10' width='4' height='4'/>";
  for (int i = 0; i < 500; ++i) {
    hidden += "<rect id='n" + std::to_string(i) + "' width='4' height='4'/>";
  }
  hidden += "<g id='open'><rect id='last' width='4' height='4'/></g></g>";
  std::string defs = "<defs>";
  while (defs.size() < kRoom - kShare - 400) {
    defs += "<g><path d='M0 0h1v1'/></g>";
  }
  defs += "<rect id='defined' width='4' height='4'/></defs>";
  const std::string rest =
      "<style>.a{fill:url(#g)}</style><linearGradient id='g'><stop stop-color='#808080'/></linearGradient>" + defs +
      "<use href='#defined' class='a'/><use href='#first'/>";
  const Drawing whole = Draw(Svg(40, 20, hidden + rest), 40, 20, 0, SIZE_MAX, kRoom);
  EXPECT_EQ(whole.report.leftOut, 0u);
  EXPECT_EQ(whole.At(1, 1), 0x80);
  EXPECT_EQ(whole.At(11, 1), kBlack);
  EXPECT_DOUBLE_EQ(whole.Covered(), 16 + (16 * 127.0 / 255));
  for (const std::size_t piece : {std::size_t{1}, std::size_t{13}, std::size_t{700}}) {
    const Drawing cut = Draw(Svg(40, 20, hidden + rest), 40, 20, 0, piece, kRoom);
    EXPECT_EQ(cut.gray, whole.gray) << piece;
    EXPECT_EQ(cut.report.leftOut, 0u) << piece;
    EXPECT_EQ(cut.report.kept, whole.report.kept) << piece;
  }
  // The renderer cannot distinguish an element that it did not keep from an
  // element that does not exist.
  for (const std::string_view name : {"n499", "open", "last"}) {
    const Drawing lost = Draw(Svg(40, 20, hidden + "<use href='#" + std::string(name) + "'/>"), 40, 20, 0, 9, kRoom);
    EXPECT_EQ(lost.Covered(), 0.0) << name;
    EXPECT_EQ(lost.report.leftOut, Bits({SvgLeftOut::kUse})) << name;
  }
  // All hidden groups share the same part of the memory.
  const std::string second = "<g display='none'><rect id='second' x='20' width='4' height='4'/></g>";
  const Drawing after = Draw(Svg(40, 20, second + hidden + "<use href='#second'/>"), 40, 20, 0, SIZE_MAX, kRoom);
  EXPECT_EQ(after.report.leftOut, 0u);
  EXPECT_EQ(after.At(21, 1), kBlack);
  EXPECT_LE(after.report.kept, kShare);
}

TEST(SvgRender, KeepsWhatFitsAndReportsALackOfRoom) {
  const std::string_view first = "<rect id='a' width='4' height='4'/>";
  const std::string_view second = "<rect id='b' x='10' width='4' height='4'/>";
  const std::string file =
      Svg(40, 20, "<defs>" + std::string(first) + std::string(second) + "</defs><use href='#a'/><use href='#b'/>");
  const Drawing roomy = Draw(file, 40, 20);
  EXPECT_EQ(roomy.report.leftOut, 0u);
  EXPECT_DOUBLE_EQ(roomy.Covered(), 32);
  // The renderer keeps the contents and the end tag of `defs`, and a record for
  // each named element.
  const std::size_t held = first.size() + second.size() + std::string_view("</defs>").size();
  EXPECT_EQ(roomy.report.kept, held);
  EXPECT_EQ(roomy.report.reused, first.size() + second.size());
  const std::size_t needed = held + (2 * SvgRenderer::kBytesPerDefinition);
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}}) {
    const Drawing exact = Draw(file, 40, 20, 0, piece, needed);
    EXPECT_EQ(exact.gray, roomy.gray) << piece;
    EXPECT_EQ(exact.report.leftOut, 0u) << piece;
    // With one byte less, the renderer reports the lack of memory, but still
    // draws the elements that it kept whole.
    const Drawing less = Draw(file, 40, 20, 0, piece, needed - 1);
    EXPECT_EQ(less.report.leftOut, Bits({SvgLeftOut::kNoRoom})) << piece;
    EXPECT_EQ(less.gray, roomy.gray) << piece;
    EXPECT_EQ(less.report.kept, held - 1) << piece;
    // The memory has room for the first element and a part of the second, so
    // the renderer draws only the first.
    const Drawing half = Draw(file, 40, 20, 0, piece, first.size() + SvgRenderer::kBytesPerDefinition + 20);
    EXPECT_TRUE(half.IsBox(0, 0, 4, 4, kBlack)) << piece;
    EXPECT_EQ(half.report.leftOut, Bits({SvgLeftOut::kNoRoom, SvgLeftOut::kUse})) << piece;
    EXPECT_EQ(half.report.kept, first.size() + 20) << piece;
    // The memory has room for the first element, but not for its record.
    const Drawing unrecorded = Draw(file, 40, 20, 0, piece, first.size() + SvgRenderer::kBytesPerDefinition - 1);
    EXPECT_TRUE(unrecorded.IsBox(0, 0, 0, 0, kBlack)) << piece;
    EXPECT_EQ(unrecorded.report.leftOut, Bits({SvgLeftOut::kNoRoom, SvgLeftOut::kUse})) << piece;
    const Drawing none = Draw(file, 40, 20, 0, piece, 0);
    EXPECT_TRUE(none.IsBox(0, 0, 0, 0, kBlack)) << piece;
    EXPECT_EQ(none.report.leftOut, Bits({SvgLeftOut::kNoRoom, SvgLeftOut::kUse})) << piece;
    EXPECT_EQ(none.report.kept, 0u) << piece;
    EXPECT_EQ(none.status, SvgStatus::kOk) << piece;
  }
  // The renderer does not draw an element of which it kept only a part.
  const std::string_view inner = "<g id='a'><g><rect width='4' height='4'/></g>";
  const std::string nested =
      Svg(40, 20, "<defs>" + std::string(inner) + "<rect x='10' width='4' height='4'/></g></defs><use href='#a'/>");
  EXPECT_DOUBLE_EQ(Draw(nested, 40, 20).Covered(), 32);
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
    const Drawing part = Draw(nested, 40, 20, 0, piece, inner.size() + (2 * SvgRenderer::kBytesPerDefinition));
    EXPECT_TRUE(part.IsBox(0, 0, 0, 0, kBlack)) << piece;
    EXPECT_EQ(part.report.leftOut, Bits({SvgLeftOut::kNoRoom, SvgLeftOut::kUse})) << piece;
  }
  // The renderer can find a named element inside up to kDeepestNamed - 1
  // others. Here the elements are nested one level deeper, so a `use` of the
  // innermost element fails, but a `use` of any other succeeds.
  std::string deep = "<defs>";
  for (std::size_t level = 0; level <= SvgRenderer::kDeepestNamed; ++level) {
    deep += "<g id='n" + std::to_string(level) + "'>";
  }
  deep += "<rect width='4' height='3'/>";
  for (std::size_t level = 0; level <= SvgRenderer::kDeepestNamed; ++level) {
    deep += "</g>";
  }
  deep += "</defs>";
  const Drawing outermost = DrawBody(deep + "<use href='#n0'/>");
  EXPECT_TRUE(outermost.IsBox(0, 0, 4, 3, kBlack));
  EXPECT_EQ(outermost.report.leftOut, Bits({SvgLeftOut::kNoRoom}));
  const Drawing deepest =
      DrawBody(deep + "<use href='#n" + std::to_string(SvgRenderer::kDeepestNamed - 1) + "' x='10'/>");
  EXPECT_TRUE(deepest.IsBox(10, 0, 14, 3, kBlack));
  const Drawing deeper = DrawBody(deep + "<use href='#n" + std::to_string(SvgRenderer::kDeepestNamed) + "'/>");
  EXPECT_TRUE(deeper.IsBox(0, 0, 0, 0, kBlack));
  EXPECT_EQ(deeper.report.leftOut, Bits({SvgLeftOut::kNoRoom, SvgLeftOut::kUse}));
  // The renderer also keeps the end tag of an empty `defs`, so it reports a
  // lack of memory. An empty-element tag needs no memory.
  const Drawing plain = Draw(Svg(40, 20, "<defs></defs><rect width='4' height='4'/>"), 40, 20, 0, SIZE_MAX, 0);
  EXPECT_EQ(plain.report.leftOut, Bits({SvgLeftOut::kNoRoom}));
  EXPECT_EQ(Draw(Svg(40, 20, "<defs/><rect width='4' height='4'/>"), 40, 20, 0, SIZE_MAX, 0).report.leftOut, 0u);
}

TEST(SvgRender, ForgetsOneFilesDefinitionsWhenTheNextBegins) {
  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  std::vector<std::uint8_t> kept(4096);
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.KeepDefinitionsIn(kept);
  const auto draw = [&renderer, &filler](std::string_view file) {
    renderer.Begin(&filler, Pixels(40), Pixels(20));
    while (!file.empty()) {
      file.remove_prefix(renderer.Step(file));
    }
    return renderer.Finish();
  };
  EXPECT_EQ(draw(Svg(40, 20, With(kBlock, "<use href='#a'/>"))), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().shapes, 1u);
  EXPECT_EQ(renderer.Report().leftOut, 0u);
  // The name from the previous file must not exist here.
  EXPECT_EQ(draw(Svg(40, 20, "<use href='#a' x='10'/>")), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().shapes, 0u);
  EXPECT_EQ(renderer.Report().kept, 0u);
  EXPECT_EQ(renderer.Report().leftOut, Bits({SvgLeftOut::kUse}));
  // A file that ends inside `defs` or during a `use` must not affect the next
  // file either.
  EXPECT_EQ(draw("<svg width='40' height='20'><defs><g id='a'><rect width='4' height='3'/>"), SvgStatus::kTruncated);
  EXPECT_EQ(draw(Svg(40, 20, With(kBlock, "<use href='#a'/>")).substr(0, 97)), SvgStatus::kTruncated);
  EXPECT_EQ(draw(Svg(40, 20, "<use href='#a' x='10'/>")), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().leftOut, Bits({SvgLeftOut::kUse}));
  EXPECT_EQ(draw(Svg(40, 20, With(kBlock, "<use href='#a' x='20' y='10'/>"))), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().shapes, 1u);
  EXPECT_EQ(gray[(std::size_t{11} * 40) + 21], kBlack);
}

TEST(SvgRender, ReadsUsedElementsEvenWithNothingToDrawInto) {
  const std::string file = Svg(40, 20,
                               "<defs><g id='g'><text>Words</text><rect width='2' height='2'/></g></defs>"
                               "<use href='#g'/><use href='#g' x='9'/><use href='#none'/>");
  const Drawing drawn = Draw(file, 40, 20);
  std::vector<std::uint8_t> kept(4096);
  SvgRenderer renderer;
  renderer.KeepDefinitionsIn(kept);
  renderer.Begin(nullptr, 0, 0);
  std::string_view bytes = file;
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().leftOut, drawn.report.leftOut);
  EXPECT_EQ(renderer.Report().leftOut, Bits({SvgLeftOut::kText, SvgLeftOut::kUse}));
  EXPECT_EQ(renderer.Report().elements, drawn.report.elements);
  EXPECT_EQ(renderer.Report().kept, drawn.report.kept);
  EXPECT_EQ(renderer.Report().reused, drawn.report.reused);
  EXPECT_EQ(renderer.Report().shapes, 0u);
  EXPECT_EQ(drawn.report.shapes, 2u);
}

TEST(SvgRender, AFileCannotDemandEndlessWorkThroughNestedUses) {
  // The renderer draws an element that uses itself once for each level up to
  // kDeepestUse.
  const Drawing itself = DrawBody(
      "<defs><g id='a'><rect width='2' height='2'/><use href='#a' x='3'/></g></defs>"
      "<use href='#a'/>");
  EXPECT_EQ(itself.status, SvgStatus::kOk);
  EXPECT_EQ(itself.report.leftOut, Bits({SvgLeftOut::kUseLimit}));
  EXPECT_EQ(itself.report.shapes, SvgRenderer::kDeepestUse);
  EXPECT_DOUBLE_EQ(itself.Covered(), 4.0 * SvgRenderer::kDeepestUse);
  // The renderer draws a chain of kDeepestUse levels completely, but not a
  // longer chain.
  std::string chain = "<defs><rect id='u0' width='2' height='2'/>";
  for (std::size_t link = 1; link <= SvgRenderer::kDeepestUse; ++link) {
    chain += "<use id='u" + std::to_string(link) + "' href='#u" + std::to_string(link - 1) + "' x='3'/>";
  }
  chain += "</defs>";
  const Drawing deep = DrawBody(chain + "<use href='#u" + std::to_string(SvgRenderer::kDeepestUse - 1) + "'/>");
  EXPECT_EQ(deep.report.leftOut, 0u);
  EXPECT_TRUE(deep.IsBox(9, 0, 11, 2, kBlack));
  const Drawing deeper = DrawBody(chain + "<use href='#u" + std::to_string(SvgRenderer::kDeepestUse) + "'/>");
  EXPECT_EQ(deeper.report.leftOut, Bits({SvgLeftOut::kUseLimit}));
  EXPECT_TRUE(deeper.IsBox(0, 0, 0, 0, kBlack));

  // A `use` counts as a group, so it cannot draw anything inside kDeepest
  // groups.
  std::string nest;
  for (std::size_t group = 1; group < SvgRenderer::kDeepest; ++group) {
    nest += "<g>";
  }
  std::string unnest;
  for (std::size_t group = 1; group < SvgRenderer::kDeepest; ++group) {
    unnest += "</g>";
  }
  const Drawing nested = DrawBody(With(kBlock, nest + "<use href='#a'/>" + unnest + "<use href='#a' x='10'/>"));
  EXPECT_EQ(nested.report.leftOut, Bits({SvgLeftOut::kTooDeep}));
  EXPECT_TRUE(nested.IsBox(10, 0, 14, 3, kBlack));
  const Drawing shallower =
      DrawBody(With(kBlock, nest.substr(3) + "<use href='#a'/>" + unnest.substr(4) + "<use href='#a' x='10'/>"));
  EXPECT_EQ(shallower.report.leftOut, 0u);
  EXPECT_DOUBLE_EQ(shallower.Covered(), 24);

  // A file of a few thousand bytes with nested groups of a hundred uses could
  // make the renderer read tens of millions of bytes. After the limit, the
  // renderer begins no further `use`, but finishes the open ones.
  std::string many = "<defs><rect id='m0' width='1' height='1'/>";
  for (int level = 1; level <= 3; ++level) {
    many += "<g id='m" + std::to_string(level) + "'>";
    for (int use = 0; use < 100; ++use) {
      many += "<use href='#m" + std::to_string(level - 1) + "'/>";
    }
    many += "</g>";
  }
  many += "</defs><use href='#m3'/><use href='#m3'/><rect x='10' width='4' height='4'/>";
  ASSERT_LT(many.size(), 6000u);
  const Drawing limited = DrawBody(many);
  EXPECT_EQ(limited.status, SvgStatus::kOk);
  EXPECT_EQ(limited.report.leftOut, Bits({SvgLeftOut::kUseLimit}));
  EXPECT_GE(limited.report.reused, SvgRenderer::kMostReused);
  EXPECT_LT(limited.report.reused, SvgRenderer::kMostReused + (SvgRenderer::kDeepestUse * many.size()));
  // The renderer still draws the next element.
  EXPECT_EQ(limited.At(12, 2), kBlack);
  // Each call reads at most kReusedPerStep bytes.
  EXPECT_GT(limited.calls, SvgRenderer::kMostReused / SvgRenderer::kReusedPerStep);
  EXPECT_LT(limited.calls, 4 * (many.size() + limited.report.reused));
}

TEST(SvgRender, ACallDoesNoMoreThanItsBoundOnWhatItHasKept) {
  // This is ACallDoesNoMoreThanItsBound with kept definitions: an outline of
  // thousands of commands, an outline short enough to hold, hundreds of small
  // shapes, and thousands of tags that draw nothing.
  std::string body = "<defs><path id='long' d='M0 0";
  for (int i = 0; i < 4000; ++i) {
    body += "h1";
  }
  body += "'/><path id='held' d='M0 0";
  for (int i = 0; i < 160; ++i) {
    body += "v1";
  }
  body += "' fill='#000'/><g id='shapes'>";
  for (int i = 0; i < 300; ++i) {
    body += "<rect width='3' height='3' rx='1'/><circle r='2'/>";
  }
  body += "</g><g id='nothing'>";
  for (int i = 0; i < 3000; ++i) {
    body += "<g/>";
  }
  // The renderer ignores this long attribute, so only the limit on bytes
  // divides the work on it.
  body += "</g><rect id='wordy' width='2' height='2' data-note='" + std::string(6000, 'n') + "'/>";
  body +=
      "</defs><use href='#long'/><use href='#held'/><use href='#shapes'/><use href='#nothing'/><use href='#wordy'/>";
  const std::string file = Svg(40, 20, body);

  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  std::vector<std::uint8_t> kept(65536);
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.KeepDefinitionsIn(kept);
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  std::string_view bytes = file;
  std::size_t callsOnKept = 0;
  std::uint32_t mostCommands = 0;
  std::uint32_t mostShapes = 0;
  std::uint32_t mostElements = 0;
  std::uint32_t mostReused = 0;
  while (!bytes.empty()) {
    const SvgReport before = renderer.Report();
    const std::size_t taken = renderer.Step(bytes);
    const SvgReport& after = renderer.Report();
    mostCommands = std::max(mostCommands, after.commands - before.commands);
    mostShapes = std::max(mostShapes, after.shapes - before.shapes);
    mostElements = std::max(mostElements, after.elements - before.elements);
    mostReused = std::max(mostReused, after.reused - before.reused);
    ASSERT_LE(after.lines - before.lines, SvgRenderer::kMostCommandsPerStep * PathFlattener::kMostLinesPerArc);
    // A call reads the file or the definitions, not both.
    ASSERT_TRUE(taken == 0 || after.reused == before.reused);
    callsOnKept += taken == 0 ? 1 : 0;
    bytes.remove_prefix(taken);
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().leftOut, 0u);
  EXPECT_LE(mostCommands, SvgRenderer::kMostCommandsPerStep);
  EXPECT_GE(mostCommands, SvgRenderer::kCommandsPerStep);
  EXPECT_EQ(mostShapes, 1u);
  EXPECT_LE(mostElements, SvgRenderer::kTokensPerStep);
  EXPECT_EQ(mostReused, SvgRenderer::kReusedPerStep);
  // The renderer divides the work on definitions into calls as it does for a
  // file: about one call for every sixteen commands, one for every shape, and
  // one for every sixteen tokens of the tags that draw nothing.
  EXPECT_GT(callsOnKept, (4160 / 17) + 600 + (3000 / 16));
  EXPECT_EQ(renderer.Report().commands, 4001u + 161u + (300 * 16) + 5);
  EXPECT_EQ(renderer.Report().shapes, 603u);
  EXPECT_EQ(renderer.Report().reused, renderer.Report().kept - std::string_view("</defs>").size());
}

TEST(SvgRender, ACallSearchesOnlyOnceForWhatAUseNames) {
  // The search for a name examines all definitions. So a `use` that finds
  // nothing must end its call, although it draws nothing.
  std::string body = "<defs>";
  for (int thing = 0; thing < 50; ++thing) {
    body += "<rect id='thing-" + std::to_string(thing) + "' width='2' height='2'/>";
  }
  body += "</defs>";
  for (int use = 0; use < 200; ++use) {
    body += "<use href='#thing-none'/>";
  }
  const std::string defined = Svg(40, 20, body);
  const Drawing looked = Draw(defined, 40, 20);
  EXPECT_EQ(looked.status, SvgStatus::kOk);
  EXPECT_EQ(looked.report.leftOut, Bits({SvgLeftOut::kUse}));
  // Without a name to find, the renderer reads sixteen tokens per call, and
  // each `use` has four tokens.
  std::string plain = defined;
  for (std::size_t at = plain.find(" href='#thing-none'"); at != std::string::npos;
       at = plain.find(" href='#thing-none'", at)) {
    plain.replace(at, std::string_view(" href='#thing-none'").size(), " x='1'");
  }
  const Drawing unlooked = Draw(plain, 40, 20);
  EXPECT_EQ(unlooked.report.leftOut, Bits({SvgLeftOut::kUse}));
  EXPECT_GE(looked.calls, unlooked.calls + 140);
  EXPECT_GE(looked.calls, 200u);
}

// ---- The edges of an svg inside another ----

constexpr std::string_view kAll = "<rect x='-50' y='-50' width='200' height='200'/>";

TEST(SvgRender, ANestedSvgClipsItsContentsToItsEdges) {
  const auto inner = [](std::string_view attributes, std::string_view holds = kAll) {
    return "<svg " + std::string(attributes) + ">" + std::string(holds) + "</svg>";
  };
  const Drawing cut = DrawBody(inner("x='10' y='5' width='8' height='6'"));
  EXPECT_TRUE(cut.IsBox(10, 5, 18, 11, kBlack));
  EXPECT_EQ(cut.report.leftOut, 0u);
  // The clip applies to groups and to the contents of a `use`.
  EXPECT_TRUE(DrawBody(With("<defs><g id='all'><rect x='-50' y='-50' width='200' height='200'/></g></defs>",
                            inner("x='10' y='5' width='8' height='6'", "<g><g><use href='#all'/></g></g>")))
                  .IsBox(10, 5, 18, 11, kBlack));
  // "hidden" and "scroll" have the same effect as the default.
  for (const std::string_view overflow : {"overflow='hidden'", "overflow='scroll'", "style='overflow: hidden'"}) {
    EXPECT_TRUE(
        DrawBody(inner("x='10' y='5' width='8' height='6' " + std::string(overflow))).IsBox(10, 5, 18, 11, kBlack))
        << overflow;
  }
  // "visible" and "auto" disable the clip.
  for (const std::string_view overflow : {"overflow='visible'", "overflow='auto'", "style='overflow:visible'"}) {
    const Drawing whole = DrawBody(inner("x='10' y='5' width='8' height='6' " + std::string(overflow)));
    EXPECT_TRUE(whole.IsBox(0, 0, 40, 20, kBlack)) << overflow;
    EXPECT_EQ(whole.report.leftOut, 0u) << overflow;
  }
  // Only an explicit "inherit" takes the `overflow` of the group around it.
  const std::string inherited = inner("width='8' height='6' overflow='hidden' style='overflow:inherit'");
  EXPECT_TRUE(DrawBody("<g overflow='visible'>" + inherited + "</g>").IsBox(0, 0, 40, 20, kBlack));
  EXPECT_TRUE(DrawBody("<g overflow='hidden'>" + inherited + "</g>").IsBox(0, 0, 8, 6, kBlack));
  EXPECT_TRUE(DrawBody("<g overflow='visible'>" + inner("width='8' height='6'") + "</g>").IsBox(0, 0, 8, 6, kBlack));
  // The fitted view box extends past two of the edges.
  EXPECT_TRUE(
      DrawBody(inner("x='10' y='5' width='8' height='8' viewBox='0 0 20 10' preserveAspectRatio='xMidYMid slice'",
                     "<rect width='20' height='10'/>"))
          .IsBox(10, 5, 18, 13, kBlack));
  // With nested clips, only the intersection shows.
  EXPECT_TRUE(DrawBody(inner("x='10' y='5' width='8' height='6'", inner("x='4' y='-2' width='10' height='5'")))
                  .IsBox(14, 5, 18, 8, kBlack));
  EXPECT_TRUE(DrawBody(inner("x='10' y='5' width='8' height='6'", inner("x='9' y='0' width='10' height='5'")))
                  .IsBox(0, 0, 0, 0, kBlack));
  // The inner `svg` does not clip its contents, but the outer `svg` still does.
  EXPECT_TRUE(DrawBody(inner("x='10' y='5' width='8' height='6'",
                             inner("x='4' y='-2' width='10' height='5' overflow='visible'")))
                  .IsBox(10, 5, 18, 11, kBlack));
  // The edges follow the transform of the group, including a mirroring.
  EXPECT_TRUE(DrawBody("<g transform='translate(4 2) scale(2)'>" + inner("x='1' y='1' width='3' height='2'") + "</g>")
                  .IsBox(6, 4, 12, 8, kBlack));
  EXPECT_TRUE(
      DrawBody("<g transform='translate(20 0) scale(-1 1)'>" + inner("x='2' y='3' width='5' height='4'") + "</g>")
          .IsBox(13, 3, 18, 7, kBlack));
  // The outermost `svg` clips only at the picture's edges.
  EXPECT_TRUE(DrawBody(kAll).IsBox(0, 0, 40, 20, kBlack));
}

TEST(SvgRender, AClipEdgeThroughAPixelLeavesItTheShareInside) {
  // An edge inside a pixel clips as precisely as the filler draws a rectangle
  // with the same edges.
  const Drawing cut = DrawBody("<svg x='10.5' y='5.25' width='4.25' height='2'>" + std::string(kAll) + "</svg>");
  const Drawing drawn = DrawBody("<rect x='10.5' y='5.25' width='4.25' height='2'/>");
  for (std::size_t y = 0; y < 20; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      ASSERT_NEAR(cut.At(x, y), drawn.At(x, y), 1) << x << "," << y;
    }
  }
  EXPECT_NEAR(cut.Covered(), 8.5, 0.02);
  EXPECT_NEAR(cut.At(10, 5), 255 * (1 - (0.5 * 0.75)), 1);
  // Here the circle's edge and the clip's edge cross the same pixels. Half of
  // the circle must cover half of the area.
  const Drawing half = DrawBody("<svg x='0' y='0' width='20' height='20'><circle cx='20' cy='10' r='8.5'/></svg>");
  const Drawing all = DrawBody("<circle cx='20' cy='10' r='8.5'/>");
  EXPECT_NEAR(half.Covered(), all.Covered() / 2, 0.2);
  EXPECT_EQ(half.At(19, 10), kBlack);
  EXPECT_EQ(half.At(20, 10), kWhite);
}

// ---- Placed in another picture ----

// Draws `file` at `width` by `height` into a picture of `across` by `down`, in
// strips of `stripRows` rows. `place` maps the drawing to the picture.
Drawing DrawPlaced(std::string_view file, std::size_t width, std::size_t height, const Matrix& place,
                   std::size_t across, std::size_t down, std::size_t stripRows) {
  Drawing drawing;
  drawing.width = across;
  drawing.height = down;
  drawing.gray.assign(across * down, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(across, stripRows));
  std::vector<std::uint8_t> kept(8192);
  SvgRenderer renderer;
  renderer.KeepDefinitionsIn(kept);
  renderer.PlaceOn(place);
  for (std::size_t top = 0; top < down; top += stripRows) {
    const std::size_t rows = std::min(stripRows, down - top);
    Filler filler;
    EXPECT_TRUE(filler.Begin(std::span(drawing.gray).subspan(top * across, rows * across), across,
                             static_cast<std::int32_t>(top), cells));
    renderer.Begin(&filler, Pixels(width), Pixels(height));
    for (std::string_view bytes = file; !bytes.empty();) {
      bytes.remove_prefix(renderer.Step(bytes));
    }
    drawing.status = renderer.Finish();
    drawing.report = renderer.Report();
  }
  return drawing;
}

TEST(SvgRender, APictureRotatedByQuarterTurnsMatchesThePictureRotated) {
  // The file contains shapes, a curve, a gradient over a box, and a nested
  // `svg` that clips its contents. It is 20 by 30 pixels.
  const std::string file =
      Svg(20, 30,
          std::string("<linearGradient id='g' x2='0' y2='1'><stop/>"
                      "<stop offset='1' stop-color='#fff'/></linearGradient>") +
              "<rect x='2' y='3' width='9' height='14' fill='url(#g)'/>"
              "<path d='M12 4c6 0 6 9 0 9z' fill='#555'/>"
              "<svg x='3' y='19' width='12' height='7'><circle cx='6' cy='3.5' r='6' fill='#888'/></svg>");
  const Drawing upright = Draw(file, 20, 30);
  EXPECT_EQ(upright.report.leftOut, 0u);
  constexpr Coefficient kOne = kCoefficientOne;
  struct Turn {
    Matrix place;
    std::size_t across = 0;
    std::size_t down = 0;
    // Map a pixel (x, y) of the upright picture to the rotated picture.
    std::size_t (*x)(std::size_t, std::size_t) = nullptr;
    std::size_t (*y)(std::size_t, std::size_t) = nullptr;
  };
  const Turn turns[] = {
      {.place = {.a = 0, .b = -kOne, .c = kOne, .d = 0, .e = 0, .f = Pixels(20)},
       .across = 30,
       .down = 20,
       .x = [](std::size_t, std::size_t y) { return y; },
       .y = [](std::size_t x, std::size_t) { return 19 - x; }},
      {.place = {.a = 0, .b = kOne, .c = -kOne, .d = 0, .e = Pixels(30), .f = 0},
       .across = 30,
       .down = 20,
       .x = [](std::size_t, std::size_t y) { return 29 - y; },
       .y = [](std::size_t x, std::size_t) { return x; }},
      {.place = {.a = -kOne, .b = 0, .c = 0, .d = -kOne, .e = Pixels(20), .f = Pixels(30)},
       .across = 20,
       .down = 30,
       .x = [](std::size_t x, std::size_t) { return 19 - x; },
       .y = [](std::size_t, std::size_t y) { return 29 - y; }},
  };
  for (const Turn& turn : turns) {
    for (const std::size_t rows : {std::size_t{1}, std::size_t{7}, turn.down}) {
      const Drawing turned = DrawPlaced(file, 20, 30, turn.place, turn.across, turn.down, rows);
      // The renderer can still clip the nested `svg`.
      EXPECT_EQ(turned.report.leftOut, 0u);
      int worst = 0;
      for (std::size_t y = 0; y < 30; ++y) {
        for (std::size_t x = 0; x < 20; ++x) {
          worst = std::max(worst, std::abs(turned.At(turn.x(x, y), turn.y(x, y)) - upright.At(x, y)));
        }
      }
      // The filler computes coverage along rows, so a rotated edge can differ
      // slightly.
      EXPECT_LE(worst, 2) << turn.across << " " << rows;
    }
  }
}

TEST(SvgRender, DrawsNothingOutsideThePictureItIsPlacedIn) {
  // The shapes reach past the view box on every side. The renderer places the
  // drawing of 20 by 20 in the middle of a picture of 40 by 40, upright and
  // after a quarter turn. The black pixels must cover exactly the drawing's own
  // area, even with `overflow='visible'`.
  constexpr Coefficient kOne = kCoefficientOne;
  for (const std::string_view overflow : {"", " overflow='visible'"}) {
    const std::string file = "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'" + std::string(overflow) +
                             "><rect x='-10' y='-10' width='40' height='40'/></svg>";
    for (const Matrix& place : {Matrix{.a = kOne, .b = 0, .c = 0, .d = kOne, .e = Pixels(10), .f = Pixels(10)},
                                Matrix{.a = 0, .b = -kOne, .c = kOne, .d = 0, .e = Pixels(10), .f = Pixels(30)}}) {
      const Drawing placed = DrawPlaced(file, 20, 20, place, 40, 40, 16);
      for (std::size_t y = 0; y < 40; ++y) {
        for (std::size_t x = 0; x < 40; ++x) {
          const bool inside = x >= 10 && x < 30 && y >= 10 && y < 30;
          ASSERT_EQ(placed.At(x, y), inside ? kBlack : kWhite) << x << "," << y << overflow;
        }
      }
    }
  }
}

TEST(SvgRender, PlacesAPictureByThePlaceOnMatrix) {
  const std::string file = Svg(10, 10, "<rect width='10' height='10'/>");
  const Drawing moved = DrawPlaced(
      file, 10, 10, {.a = kCoefficientOne, .b = 0, .c = 0, .d = kCoefficientOne, .e = Pixels(15), .f = Pixels(5)}, 40,
      20, 20);
  EXPECT_TRUE(moved.IsBox(15, 5, 25, 15, kBlack));
}

TEST(SvgRender, DrawsARotatedSvgWholeAndReportsIt) {
  // The edges of the rotated `svg` do not follow the pixels.
  const Drawing turned = DrawBody(
      "<g transform='translate(20 10) rotate(45)'>"
      "<svg width='4' height='4'><rect x='-2' y='-2' width='8' height='8'/></svg></g>");
  EXPECT_EQ(turned.report.leftOut, Bits({SvgLeftOut::kViewportClip}));
  EXPECT_NEAR(turned.Covered(), 64, 0.5);
  // An outer `svg` that is not rotated still clips.
  const Drawing within = DrawBody(
      "<svg x='16' y='6' width='8' height='8'><g transform='translate(4 4) rotate(45)'>"
      "<svg width='4' height='4'><rect x='-20' y='-20' width='40' height='40'/></svg></g></svg>");
  EXPECT_EQ(within.report.leftOut, Bits({SvgLeftOut::kViewportClip}));
  EXPECT_TRUE(within.IsBox(16, 6, 24, 14, kBlack));
  // An `svg` that does not clip has nothing to report.
  EXPECT_EQ(DrawBody("<g transform='rotate(45)'><svg overflow='visible'><rect width='4' height='4'/></svg></g>")
                .report.leftOut,
            0u);
  // After a skew in only one direction, two of the edges do not follow the
  // pixels.
  for (const std::string_view slant : {"skewX(30)", "skewY(30)"}) {
    const Drawing slanted =
        DrawBody("<g transform='translate(12 6) " + std::string(slant) +
                 "'><svg width='4' height='4'><rect x='-2' y='-2' width='8' height='8'/></svg></g>");
    EXPECT_EQ(slanted.report.leftOut, Bits({SvgLeftOut::kViewportClip})) << slant;
    EXPECT_NEAR(slanted.Covered(), 64, 0.5) << slant;
  }
}

TEST(SvgRender, DrawsASymbolOnlyWhereItIsUsedAndAsAnSvgThere) {
  const std::string_view defs =
      "<defs><symbol id='s' viewBox='0 0 10 10'>"
      "<rect x='-50' y='-50' width='200' height='200'/></symbol></defs>";
  // The renderer does not draw a symbol in place, inside or outside `defs`.
  EXPECT_TRUE(DrawBody(defs).IsBox(0, 0, 0, 0, kBlack));
  EXPECT_TRUE(DrawBody("<symbol><rect width='5' height='5'/></symbol>").IsBox(0, 0, 0, 0, kBlack));
  // The `use` sets the symbol's size. The renderer fits the view box to that
  // size, and clips to it.
  const Drawing sized = DrawBody(With(defs, "<use href='#s' x='5' y='5' width='6' height='4'/>"));
  EXPECT_TRUE(sized.IsBox(5, 5, 11, 9, kBlack));
  EXPECT_EQ(sized.report.leftOut, 0u);
  // Without a size, the symbol is as large as the viewport around the `use`.
  EXPECT_TRUE(DrawBody(With(defs, "<use href='#s' x='5' y='5'/>")).IsBox(5, 5, 40, 20, kBlack));
  EXPECT_TRUE(DrawBody("<defs><symbol id='s' viewBox='0 0 10 10' preserveAspectRatio='none'>"
                       "<rect x='5' y='5' width='5' height='5'/></symbol></defs>"
                       "<use href='#s' x='10' width='20' height='10'/>")
                  .IsBox(20, 5, 30, 10, kBlack));
  // The size of the `use` replaces that of an `svg`.
  const std::string_view kept =
      "<defs><svg id='v' width='2' height='2' viewBox='0 0 10 10' preserveAspectRatio='none'>"
      "<rect width='10' height='10'/></svg></defs>";
  EXPECT_TRUE(DrawBody(With(kept, "<use href='#v'/>")).IsBox(0, 0, 2, 2, kBlack));
  EXPECT_TRUE(DrawBody(With(kept, "<use href='#v' x='1' width='6' height='4'/>")).IsBox(1, 0, 7, 4, kBlack));
  EXPECT_TRUE(DrawBody(With(kept, "<use href='#v' height='4'/>")).IsBox(0, 0, 2, 4, kBlack));
  EXPECT_TRUE(DrawBody(With(kBlock, "<use href='#a' width='20' height='20'/>")).IsBox(0, 0, 4, 3, kBlack));
}

TEST(SvgRender, AUsedSymbolAlwaysHasInlineDisplay) {
  const std::string_view body =
      " viewBox='0 0 2 2'><rect width='2' height='2'/></symbol></defs>"
      "<use href='#s' x='2' y='2' width='6' height='6'/>";
  for (const std::string_view attribute :
       {"display='contents'", "display='none'", "style='display:contents'", "style='display:none !important'"}) {
    const Drawing drawing = DrawBody("<defs><symbol id='s' " + std::string(attribute) + std::string(body));
    EXPECT_TRUE(drawing.IsBox(2, 2, 8, 8, kBlack)) << attribute;
    EXPECT_EQ(drawing.report.leftOut, 0u) << attribute;
  }
  const Drawing ruled = DrawBody(With("<style>symbol{display:contents;fill:#888}</style><defs><symbol id='s'", body));
  EXPECT_TRUE(ruled.IsBox(2, 2, 8, 8, 136));
  EXPECT_EQ(ruled.report.leftOut, 0u);
  // The `display` of the `use`, of the symbol's children, and of an `svg` that
  // a `use` refers to still applies.
  for (const std::string_view hidden :
       {"<defs><symbol id='s'><rect width='4' height='4'/></symbol></defs><use href='#s' display='none'/>",
        "<defs><symbol id='s'><rect width='4' height='4' display='none'/></symbol></defs><use href='#s'/>",
        "<defs><svg id='s' display='none'><rect width='4' height='4'/></svg></defs><use href='#s'/>"}) {
    EXPECT_EQ(DrawBody(hidden).Covered(), 0.0) << hidden;
  }
}

// ---- A style sheet ----

TEST(SvgRender, AStyleSheetPaintsByClassAndByElementsName) {
  const std::string_view sheet = "<style>.dark{fill:#404040} rect{fill:#c0c0c0} .light , .pale {fill:#e0e0e0}</style>";
  const Drawing drawing = DrawBody(std::string(sheet) +
                                   "<rect width='2' height='2'/>"
                                   "<rect x='4' width='2' height='2' class='dark'/>"
                                   "<rect x='8' width='2' height='2' class='other  pale'/>"
                                   "<path d='M12 0h2v2h-2z' class='dark'/>"
                                   "<path d='M16 0h2v2h-2z' class='nothing'/>");
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.rules, 3u);
  EXPECT_EQ(drawing.At(0, 0), 0xC0);
  // A class selector overrides an element name, in any order of the rules.
  EXPECT_EQ(drawing.At(4, 0), 0x40);
  EXPECT_EQ(drawing.At(8, 1), 0xE0);
  EXPECT_EQ(drawing.At(12, 0), 0x40);
  EXPECT_EQ(drawing.At(16, 0), kBlack);
  // The later of two rules with the same specificity applies.
  EXPECT_EQ(
      DrawBody("<style>.a{fill:#404040}.b{fill:#808080}</style><rect width='2' height='2' class='b a'/>").At(0, 0),
      0x80);
  // A class name must match completely, including its case.
  EXPECT_EQ(DrawBody("<style>.a{fill:#808080}</style><rect width='2' height='2' class='ab A'/>").At(0, 0), kBlack);
}

TEST(SvgRender, ARuleOverridesAnAttributeAndStyleOverridesARule) {
  const std::string_view sheet = "<style>.a{fill:#808080}</style>";
  EXPECT_EQ(DrawBody(std::string(sheet) + "<rect width='2' height='2' fill='#404040' class='a'/>").At(0, 0), 0x80);
  EXPECT_EQ(DrawBody(std::string(sheet) + "<rect class='a' fill='#404040' width='2' height='2'/>").At(0, 0), 0x80);
  EXPECT_EQ(DrawBody(std::string(sheet) + "<rect width='2' height='2' style='fill:#404040' class='a'/>").At(0, 0),
            0x40);
  // The children of a group inherit from a rule for the group.
  const Drawing group = DrawBody(
      "<style>.half{fill-opacity:.5} .gone{display:none} .grey{fill:#808080}</style>"
      "<g class='half'><rect width='4' height='4'/><rect x='6' width='4' height='4' class='grey'/></g>"
      "<g class='gone'><rect x='12' width='4' height='4'/></g>");
  EXPECT_NEAR(group.At(1, 1), 128, 1);
  EXPECT_NEAR(group.At(7, 1), 191, 1);
  EXPECT_EQ(group.At(13, 1), kWhite);
  // The renderer ignores only the declaration that is not valid.
  const Drawing bad = DrawBody("<style>.a{fill:blurple;fill-opacity:.5}</style><rect width='2' height='2' class='a'/>");
  EXPECT_EQ(bad.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  EXPECT_NEAR(bad.At(0, 0), 128, 1);
}

TEST(SvgRender, ADeclarationInASheetThatIsNotValidHidesNothing) {
  // Each case sets one property twice, with a valid value and with one that is
  // not valid. The second comes later, earlier, or in a stronger rule. CSS
  // ignores it.
  struct Case {
    std::string_view good;
    std::string_view bad;
    std::string_view rest;
  };
  const std::array<Case, 16> cases = {{
      {.good = "fill:#808080", .bad = "fill:color(display-p3 .8 .8 .8)", .rest = ""},
      {.good = "fill:#808080", .bad = "fill:oklch(0.8 0 0)", .rest = ""},
      {.good = "fill-rule:evenodd", .bad = "fill-rule:odd", .rest = ""},
      {.good = "fill-opacity:.5", .bad = "fill-opacity:much", .rest = ""},
      {.good = "opacity:.5", .bad = "opacity:much", .rest = ""},
      {.good = "color:#808080", .bad = "color:blurple", .rest = "fill='currentColor'"},
      {.good = "display:none", .bad = "display:bogus", .rest = ""},
      {.good = "visibility:hidden", .bad = "visibility:bogus", .rest = ""},
      {.good = "stroke:#808080", .bad = "stroke:blurple", .rest = "stroke-width='4'"},
      {.good = "stroke-width:4", .bad = "stroke-width:-2", .rest = "stroke='#808080'"},
      {.good = "stroke-opacity:.5", .bad = "stroke-opacity:much", .rest = "stroke='#000' stroke-width='4'"},
      {.good = "stroke-linejoin:round", .bad = "stroke-linejoin:sharp", .rest = "stroke='#808080' stroke-width='4'"},
      {.good = "stroke-linecap:square", .bad = "stroke-linecap:flat", .rest = "stroke='#808080' stroke-width='4'"},
      {.good = "stroke-miterlimit:1",
       .bad = "stroke-miterlimit:0",
       .rest = "stroke='#808080' stroke-width='4' stroke-linejoin='miter'"},
      {.good = "stroke-dashoffset:3",
       .bad = "stroke-dashoffset:some",
       .rest = "stroke='#808080' stroke-width='4' stroke-dasharray='5 4'"},
      {.good = "fill:#808080", .bad = "fill:", .rest = ""},
  }};
  for (const Case& c : cases) {
    const std::string good(c.good);
    const std::string bad(c.bad);
    // The inner square distinguishes the fill rules, and the open end
    // distinguishes the caps.
    const std::string path = Joined({"<path d='M6 4h20v10h-20z M10 6h8v6h-8z M32 4v8' class='a' ", c.rest, "/>"});
    const Drawing plain = DrawBody(path);
    const Drawing right = DrawBody(Joined({"<style>.a{", good, "}</style>", path}));
    ASSERT_NE(right.gray, plain.gray) << good;
    for (const std::string& sheet :
         {Joined({".a{", good, ";", bad, "}"}), Joined({".a{", bad, ";", good, "}"}),
          Joined({".a{", good, "}.a{", bad, "}"}), Joined({"path{", good, "}.a{", bad, "}"})}) {
      for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
        const Drawing drawing = Draw(Svg(40, 20, Joined({"<style>", sheet, "</style>", path})), 40, 20, 0, piece);
        EXPECT_EQ(drawing.gray, right.gray) << sheet;
        EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << sheet;
      }
    }
  }
  // An attribute applies too. The renderer does not report a value in a rule
  // that matches no element.
  const Drawing attribute =
      DrawBody("<style>.a{fill:blurple}</style><rect class='a' width='2' height='2' fill='#808080'/>");
  EXPECT_EQ(attribute.At(0, 0), 0x80);
  EXPECT_EQ(attribute.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  EXPECT_EQ(DrawBody("<style>.b{fill:blurple}</style><rect class='a' width='2' height='2'/>").report.leftOut, 0u);
  // The same applies to a stop's color and opacity.
  const Drawing stop = DrawBody(
      "<style>.s{stop-color:#808080;stop-opacity:.5}stop.x{fill:none}.s{stop-color:oklch(0.8 0 "
      "0);stop-opacity:much}</style>"
      "<linearGradient id='g'><stop class='s'/></linearGradient><rect width='4' height='4' fill='url(#g)'/>");
  EXPECT_NEAR(stop.At(1, 1), 191, 1);
  EXPECT_TRUE(stop.report.Has(SvgLeftOut::kBadValue));
  // To check a value, the renderer sets the property of the current element.
  // The check must not change the group around the sheet or the stops of the
  // gradient.
  const Drawing around = DrawBody(
      "<g fill='#808080' "
      "stroke-width='2'><style>.a{fill:url(#none);stroke:#000;stroke-width:9;clip-path:url(#c)}</style>"
      "<rect width='4' height='4'/></g><linearGradient id='g'><stop stop-color='#404040'/>"
      "<style>.b{stop-color:#fff;color:#fff}</style></linearGradient><rect x='10' width='4' height='4' "
      "fill='url(#g)'/>");
  EXPECT_EQ(around.At(1, 1), 0x80);
  EXPECT_EQ(around.At(11, 1), 0x40);
  EXPECT_EQ(around.report.strokes, 0u);
  // The report has one bit, because the sheet comes after a shape.
  EXPECT_EQ(around.report.leftOut, Bits({SvgLeftOut::kStyleSheet}));
}

TEST(SvgRender, AnImportantDeclarationOverridesOneThatIsNot) {
  struct Case {
    std::string_view sheet;
    std::string_view style;
    std::uint8_t gray;
  };
  const std::array<Case, 19> cases = {{
      // An important declaration overrides a later rule, a class, and a later
      // declaration.
      {.sheet = ".a{fill:#808080 !important}.a{fill:#404040}", .style = "", .gray = 0x80},
      {.sheet = "rect{fill:#808080 !important}.a{fill:#404040}", .style = "", .gray = 0x80},
      {.sheet = ".a{fill:#808080 !important;fill:#404040}", .style = "", .gray = 0x80},
      // Between two important declarations, a class overrides an element name,
      // and then the later declaration applies.
      {.sheet = ".a{fill:#808080 !important}.a{fill:#404040 !important}", .style = "", .gray = 0x40},
      {.sheet = ".a{fill:#808080 !important}rect{fill:#404040 !important}", .style = "", .gray = 0x80},
      // A rule's important declaration overrides `style`, unless that is
      // important too.
      {.sheet = ".a{fill:#808080 !important}", .style = "fill:#404040", .gray = 0x80},
      {.sheet = ".a{fill:#808080 !important}", .style = "fill:#404040 !important", .gray = 0x40},
      {.sheet = ".a{fill:#808080}", .style = "fill:#404040 !important", .gray = 0x40},
      {.sheet = "", .style = "fill:#404040 !important;fill:#808080", .gray = 0x40},
      {.sheet = "", .style = "fill:#404040 !important;fill:#808080 !important", .gray = 0x80},
      {.sheet = "", .style = "fill:#404040 !important;fill:revert-layer", .gray = 0x40},
      {.sheet = ".a{fill:#808080}", .style = "fill:#404040 !important;fill:revert-layer !important", .gray = 0x80},
      // An important declaration that is not valid has no effect.
      {.sheet = ".a{fill:#808080;fill:blurple !important}", .style = "", .gray = 0x80},
      {.sheet = "", .style = "fill:#808080;fill:blurple !important", .gray = 0x80},
      // CSS allows other case, white space, and comments.
      {.sheet = ".a{fill:#808080! IMPORTANT}.a{fill:#404040}", .style = "", .gray = 0x80},
      {.sheet = ".a{fill:#808080!/**/important ;}.a{fill:#404040}", .style = "", .gray = 0x80},
      {.sheet = "", .style = "fill:#808080!important;fill:#404040", .gray = 0x80},
      {.sheet = "", .style = "fill:#808080 ! /**/ Important ; fill:#404040", .gray = 0x80},
      {.sheet = "", .style = "fill:#808080;fill:#404040 important", .gray = 0x80},
  }};
  for (const Case& c : cases) {
    const std::string style = c.style.empty() ? "" : " style='" + std::string(c.style) + "'";
    // The attribute never applies, before or after `style`.
    for (const std::string& attributes : {"fill='#c0c0c0'" + style, style + " fill='#c0c0c0'"}) {
      const std::string file =
          Svg(40, 20,
              "<style>" + std::string(c.sheet) + "</style><rect class='a' width='4' height='4' " + attributes + "/>");
      for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
        const Drawing drawing = Draw(file, 40, 20, 0, piece);
        EXPECT_EQ(drawing.At(1, 1), c.gray) << c.sheet << " " << attributes;
        const bool invalid =
            c.sheet.contains("blurple") || c.style.contains("blurple") || c.style.ends_with("0 important");
        EXPECT_EQ(drawing.report.leftOut, invalid ? Bits({SvgLeftOut::kBadValue}) : 0u) << c.sheet << " " << attributes;
      }
    }
  }
  // "!important" affects only one property.
  const Drawing other = DrawBody(
      "<style>.a{fill:#808080;fill-opacity:1 !important}</style>"
      "<rect class='a' width='4' height='4' style='fill:#404040;fill-opacity:0'/>");
  EXPECT_EQ(other.At(1, 1), 0x40);
  // `marker` sets three properties, each with its own importance.
  const Drawing marker = DrawBody(
      "<path d='M0 0h4v4z' style='marker-start:none !important;marker:url(#m);marker-mid:none;marker-end:none'/>");
  EXPECT_EQ(marker.report.leftOut, 0u);
  const Drawing stop = DrawBody(
      "<style>stop{stop-color:#808080 !important}</style><linearGradient id='g'><stop style='stop-color:#404040'/>"
      "</linearGradient><rect width='4' height='4' fill='url(#g)'/>");
  EXPECT_EQ(stop.At(1, 1), 0x80);
  // An attribute with "!important" is not valid (SVG 2, section 6.6).
  const Drawing attribute = DrawBody("<g fill='#808080'><rect width='4' height='4' fill='#404040 !important'/></g>");
  EXPECT_EQ(attribute.At(1, 1), 0x80);
  EXPECT_EQ(attribute.report.leftOut, Bits({SvgLeftOut::kBadValue}));
}

TEST(SvgRender, IgnoresAClassThatItHasOnlyPartOf) {
  const std::string_view sheet = "<style>.st1{fill:#808080}.st12{fill:#404040}.first{stroke:none}</style>";
  const auto drawn = [&sheet](const std::string& classes) {
    const std::string file = Svg(40, 20, std::string(sheet) + "<rect width='4' height='4' class='" + classes + "'/>");
    const Drawing whole = Draw(file, 40, 20);
    const Drawing pieces = Draw(file, 40, 20, 0, 1);
    EXPECT_EQ(whole.gray, pieces.gray) << classes;
    EXPECT_EQ(whole.report.leftOut, pieces.report.leftOut) << classes;
    return whole;
  };
  // The limit cuts the last name, `st12`, after `st1`.
  const std::string sixty(SvgRenderer::kLongestClasses - 4, 'x');
  const Drawing cut = drawn(sixty + " st12");
  EXPECT_EQ(cut.At(1, 1), kBlack);
  EXPECT_EQ(cut.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  // The names before the limit still apply.
  const Drawing before = drawn("st1 " + std::string(SvgRenderer::kLongestClasses - 8, 'x') + " st12");
  EXPECT_EQ(before.At(1, 1), 0x80);
  EXPECT_EQ(before.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  // A name that ends exactly at the limit is complete.
  for (const std::string_view after : {"", " ", " \n\t "}) {
    const Drawing exact = drawn(sixty + " st1" + std::string(after));
    EXPECT_EQ(exact.At(1, 1), 0x80) << after;
    EXPECT_EQ(exact.report.leftOut, 0u) << after;
  }
  const Drawing more = drawn(sixty + " st1  st12");
  EXPECT_EQ(more.At(1, 1), 0x80);
  EXPECT_EQ(more.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  // This name alone is longer than the limit.
  const Drawing one = drawn("st1" + std::string(SvgRenderer::kLongestClasses, 'x'));
  EXPECT_EQ(one.At(1, 1), kBlack);
  EXPECT_EQ(one.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  // Without rules, the renderer does not report a long `class`.
  EXPECT_EQ(DrawBody("<rect width='4' height='4' class='" + sixty + " st12'/>").report.leftOut, 0u);
}

TEST(SvgRender, ReportsAPropertyItDoesNotApplyWhereItWouldChangeTheDrawing) {
  struct Case {
    std::string_view body;
    bool reported;
  };
  const std::array<Case, 44> cases = {{
      {.body = "<rect width='4' height='4' style='transform:translate(20px,0)'/>", .reported = true},
      {.body = "<g style='transform:scale(2)'><rect width='4' height='4'/></g>", .reported = true},
      {.body = "<style>rect{transform:scale(2)}</style><rect width='4' height='4'/>", .reported = true},
      {.body = "<style>.b{transform:scale(2)}</style><rect width='4' height='4'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='transform:none'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='transform:scale(2);transform:initial'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='transform:scale(2);transform:revert-layer'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='transform:revert'/>", .reported = false},
      // `transform:none` in CSS would cancel the attribute, which the renderer
      // still applies.
      {.body = "<rect width='4' height='4' transform='scale(1 1)' style='transform:none'/>", .reported = false},
      {.body = "<rect width='2' height='2' transform='scale(2)' style='transform:none'/>", .reported = true},
      {.body = "<rect width='2' height='2' style='transform:none' transform='scale(2)'/>", .reported = true},
      {.body = "<style>rect{transform:none}</style><rect width='2' height='2' transform='scale(2)'/>",
       .reported = true},
      {.body = "<rect width='4' height='4' style='x:20px'/>", .reported = true},
      {.body = "<rect width='4' height='4' style='RX:2px'/>", .reported = true},
      {.body = "<rect width='4' height='4' style='width:9px;'/>", .reported = true},
      {.body = "<style>rect{height:9px !important}</style><rect width='4' height='4'/>", .reported = true},
      {.body = "<style>.b{y:3}.c,rect{fill:#000;y:3}</style><rect width='4' height='4'/>", .reported = true},
      {.body = "<style>.b{y:3}circle{r:9}</style><rect width='4' height='4'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='cx:20px;r:4px;x1:3px;d:none'/>", .reported = false},
      {.body = "<g style='x:20px;width:9px;r:4px'><rect width='4' height='4'/></g>", .reported = false},
      {.body = "<rect width='4' height='4'/><circle style='r:0'/>", .reported = true},
      {.body = "<rect width='4' height='4'/><circle style='cy:0'/>", .reported = true},
      {.body = "<rect width='4' height='4'/><circle style='ry:0;height:9px'/>", .reported = false},
      {.body = "<rect width='4' height='4'/><ellipse style='ry:0'/>", .reported = true},
      {.body = "<rect width='4' height='4'/><ellipse style='r:0'/>", .reported = false},
      // A `use` and a nested `svg` have a CSS position, but no CSS size.
      {.body = "<svg style='x:5px'><rect width='4' height='4'/></svg>", .reported = true},
      {.body = "<svg style='width:5px;height:5px'><rect width='4' height='4'/></svg>", .reported = false},
      {.body = "<defs><rect id='r' width='4' height='4'/></defs><use href='#r' style='y:5px'/>", .reported = true},
      {.body = "<defs><rect id='r' width='4' height='4'/></defs><use href='#r' style='width:5px'/>", .reported = false},
      {.body = "<rect width='4' height='4' vector-effect='non-scaling-stroke'/>", .reported = true},
      {.body = "<rect width='4' height='4' style='vector-effect:non-scaling-stroke'/>", .reported = true},
      {.body = "<style>rect{vector-effect:non-scaling-stroke}</style><rect width='4' height='4'/>", .reported = true},
      {.body = "<rect width='4' height='4' vector-effect=' none '/>", .reported = false},
      {.body = "<rect width='4' height='4' vector-effect='non-scaling-stroke' style='vector-effect:none'/>",
       .reported = false},
      {.body = "<rect width='4' height='4' vector-effect='inherit' style='vector-effect:revert'/>", .reported = false},
      {.body = "<rect width='4' height='4' paint-order='stroke'/>", .reported = true},
      {.body = "<rect width='4' height='4' style='paint-order:stroke fill markers'/>", .reported = true},
      {.body = "<rect width='4' height='4' style='paint-order:markers  stroke'/>", .reported = true},
      {.body = "<g paint-order='stroke'><rect width='4' height='4'/></g>", .reported = true},
      {.body = "<rect width='4' height='4' paint-order='normal'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='paint-order:fill markers stroke'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='paint-order:markers fill stroke'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='paint-order:markers'/>", .reported = false},
      {.body = "<rect width='4' height='4' style='paint-order:inherit'/>", .reported = false},
  }};
  for (const Case& c : cases) {
    const Drawing drawing = DrawBody(c.body);
    EXPECT_EQ(drawing.report.leftOut, c.reported ? Bits({SvgLeftOut::kProperty}) : 0u) << c.body;
    // The renderer draws the shape as if the property were missing.
    EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, kBlack)) << c.body;
  }
  // CSS can set the size of the outermost `svg`. Its position has no effect.
  const auto root = [](std::string_view style) {
    return Draw("<svg width='40' height='20' style='" + std::string(style) + "'><rect width='4' height='4'/></svg>", 40,
                20)
        .report.leftOut;
  };
  EXPECT_EQ(root("width:20px"), Bits({SvgLeftOut::kProperty}));
  EXPECT_EQ(root("x:20px;fill:#000"), 0u);
}

TEST(SvgRender, ATransformOfNoneMovesNothing) {
  for (const std::string_view none : {"none", " none\n", "NONE"}) {
    const std::string transform = "transform='" + std::string(none) + "'";
    const Drawing shape = DrawBody(Joined({"<rect width='4' height='4' ", transform, "/>"}));
    EXPECT_TRUE(shape.IsBox(0, 0, 4, 4, kBlack)) << none;
    EXPECT_EQ(shape.report.leftOut, 0u) << none;
    const Drawing group =
        DrawBody(Joined({"<g transform='translate(5)'><g ", transform, "><rect width='4' height='4'/></g></g>"}));
    EXPECT_TRUE(group.IsBox(5, 0, 9, 4, kBlack)) << none;
    // A `transform` that has no effect may follow path data that the renderer
    // draws as it arrives.
    const std::string longData = "M0 0h4v4h-4z" + std::string(2 * SvgRenderer::kHeldPathData, ' ');
    const Drawing late =
        Draw(Svg(40, 20, Joined({"<path d='", longData, "' ", transform, "/>"})), 40, 20, 0, SIZE_MAX, 0);
    EXPECT_TRUE(late.IsBox(0, 0, 4, 4, kBlack)) << none;
    EXPECT_EQ(late.report.leftOut, 0u) << none;
  }
  const Drawing gradient = DrawBody(
      "<linearGradient id='g' gradientTransform='none'><stop stop-color='#808080'/></linearGradient>"
      "<rect width='4' height='4' fill='url(#g)'/>");
  EXPECT_TRUE(gradient.IsBox(0, 0, 4, 4, 0x80));
  EXPECT_EQ(gradient.report.leftOut, 0u);
}

TEST(SvgRender, StylesWhatFollowsASheetAndReportsALateSheet) {
  const Drawing drawing = DrawBody(
      "<rect width='2' height='2' class='a'/><style>.a{fill:#808080}</style>"
      "<rect x='4' width='2' height='2' class='a'/>");
  EXPECT_EQ(drawing.At(0, 0), kBlack);
  EXPECT_EQ(drawing.At(4, 0), 0x80);
  EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kStyleSheet}));
  // The renderer does not report a sheet that only groups precede, or a sheet
  // in `defs`.
  EXPECT_EQ(DrawBody("<g><style>.a{fill:#808080}</style></g><rect width='2' height='2' class='a'/>").At(0, 0), 0x80);
  const Drawing inDefs =
      DrawBody("<defs><style><![CDATA[ .a{fill:#808080} ]]></style></defs><rect width='2' height='2' class='a'/>");
  EXPECT_EQ(inDefs.At(0, 0), 0x80);
  EXPECT_EQ(inDefs.report.leftOut, 0u);
}

TEST(SvgRender, StylesAUsedElementByTheSheetAsWhereItIsDrawn) {
  const Drawing drawing = DrawBody(
      "<style>.a{fill:#808080}</style><defs><rect id='r' class='a' width='2' height='2'/></defs>"
      "<use href='#r'/><use href='#r' x='4'/>");
  EXPECT_EQ(drawing.At(0, 0), 0x80);
  EXPECT_EQ(drawing.At(4, 0), 0x80);
}

TEST(SvgRender, KeepsASheetInTheMemoryForDefinitionsAndReportsWhatDoesNotFit) {
  const std::string file = Svg(40, 20,
                               "<style>.a{fill:#808080}.b{fill:#404040}</style><rect width='2' height='2' class='a'/>"
                               "<rect x='4' width='2' height='2' class='b'/>");
  const Drawing roomy = Draw(file, 40, 20);
  EXPECT_EQ(roomy.report.rules, 2u);
  // A rule needs a record header, one byte for the number of selectors, two
  // bytes and the name for each selector, one byte for the number of
  // declarations, and two bytes and the value for each declaration.
  const std::size_t rule = SvgRenderer::kBytesPerDefinition + 1 + 2 + 1 + 1 + 2 + 7;
  const Drawing room = Draw(file, 40, 20, 0, SIZE_MAX, 2 * rule);
  EXPECT_EQ(room.gray, roomy.gray);
  EXPECT_EQ(room.report.leftOut, 0u);
  const Drawing less = Draw(file, 40, 20, 0, SIZE_MAX, (2 * rule) - 1);
  EXPECT_EQ(less.report.rules, 1u);
  EXPECT_EQ(less.report.leftOut, Bits({SvgLeftOut::kNoRoom}));
  EXPECT_EQ(less.At(0, 0), 0x80);
  EXPECT_EQ(less.At(4, 0), kBlack);
  // The renderer leaves out a rule longer than kLongestRule.
  std::string many = "<style>";
  for (int selector = 0; selector < 6; ++selector) {
    many += ".class-number-" + std::to_string(selector) + ",";
  }
  many += ".a{fill:#808080}</style><rect width='2' height='2' class='a'/>";
  const Drawing longRule = DrawBody(many);
  EXPECT_EQ(longRule.At(0, 0), 0x80);
  std::string longer = "<style>.a{fill:#808080";
  for (int setting = 0; setting < 25; ++setting) {
    longer += ";fill-opacity:0.99999999";
  }
  longer += "}</style><rect width='2' height='2' class='a'/>";
  const Drawing tooLong = DrawBody(longer);
  EXPECT_EQ(tooLong.At(0, 0), kBlack);
  EXPECT_EQ(tooLong.report.leftOut, Bits({SvgLeftOut::kStyleSheet}));
}

TEST(SvgRender, KeepsTheTagsAndTheRulesOfASheetInDefsInFileOrderInAnyPieces) {
  // The renderer keeps the tags inside `defs` and a record for each rule of a
  // sheet there, but not the sheet's text. The same parts must fit for any
  // division of the file into pieces. The cases end the rule in four ways: with
  // and without a semicolon, inside a CDATA section, and with a numeric
  // character reference, which the renderer keeps with the tags.
  struct Written {
    std::string_view open;   // The text that the renderer keeps before the rule.
    std::string_view rule;   // The rule's text.
    std::string_view mark;   // The text that the renderer keeps from the end of the rule.
    std::string_view rest;   // The sheet's text after the rule.
    std::string_view close;  // The text that the renderer keeps after the sheet.
  };
  const std::string_view more = "/* A good deal more, which sets nothing at all. */";
  const std::vector<Written> cases = {
      {.open = "<style>", .rule = ".a{fill:#808080}", .mark = "", .rest = more, .close = "</style></defs>"},
      {.open = "<style>", .rule = ".a{fill:#808080;}", .mark = "", .rest = more, .close = "</style></defs>"},
      {.open = "<style><![CDATA[", .rule = ".a{fill:#808080}", .mark = "", .rest = more, .close = "]]></style></defs>"},
      {.open = "<style>", .rule = ".a{fill:#808080", .mark = "&#125;", .rest = more, .close = "</style></defs>"},
  };
  // The size of the rule's record, which has one selector and one declaration.
  const std::size_t record = SvgRenderer::kBytesPerDefinition + 1 + 2 + 1 + 1 + 2 + 7;
  for (const Written& written : cases) {
    const std::string body = "<defs>" + std::string(written.open) + std::string(written.rule) +
                             std::string(written.mark) + std::string(written.rest) + std::string(written.close) +
                             "<rect width='2' height='2' class='a'/>";
    const std::string file = Svg(40, 20, body);
    const std::size_t asFar = written.open.size() + written.mark.size();
    const Drawing roomy = Draw(file, 40, 20);
    ASSERT_EQ(roomy.report.rules, 1u) << body;
    ASSERT_EQ(roomy.report.kept, asFar + written.close.size()) << body;
    ASSERT_EQ(roomy.At(0, 0), 0x80) << body;
    for (const std::size_t piece :
         {SIZE_MAX, std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{16}, std::size_t{64}}) {
      // With room for the tags before the rule, the rule, and ten more bytes,
      // the renderer keeps exactly those.
      const Drawing some = Draw(file, 40, 20, 0, piece, asFar + record + 10);
      EXPECT_EQ(some.report.rules, 1u) << body << " in pieces of " << piece;
      EXPECT_EQ(some.report.kept, asFar + 10) << body << " in pieces of " << piece;
      EXPECT_EQ(some.report.leftOut, Bits({SvgLeftOut::kNoRoom})) << body << " in pieces of " << piece;
      EXPECT_EQ(some.At(0, 0), 0x80) << body << " in pieces of " << piece;
      // With one byte too little for the rule, the renderer keeps neither the
      // rule nor anything after it.
      const Drawing none = Draw(file, 40, 20, 0, piece, asFar + record - 1);
      EXPECT_EQ(none.report.rules, 0u) << body << " in pieces of " << piece;
      EXPECT_EQ(none.report.kept, asFar) << body << " in pieces of " << piece;
      EXPECT_EQ(none.report.leftOut, Bits({SvgLeftOut::kNoRoom})) << body << " in pieces of " << piece;
      EXPECT_EQ(none.At(0, 0), kBlack) << body << " in pieces of " << piece;
    }
  }
}

TEST(SvgRender, KeepsNeitherTextNorTheValuesOfWhatItNeverDraws) {
  // The file has a font in a sheet, a picture, and a drawing program's data,
  // each far larger than the memory, before the elements that it uses. The
  // renderer keeps only their tags, without the attribute values except `id`.
  // It must still find the later elements.
  const std::string base64(40000, 'A');
  const std::string font = "@font-face{font-family:x;src:url(data:font/woff2;base64," + base64 + ")}";
  const std::string body =
      "<defs>"
      "<style type='text/css'>" +
      font +
      ".a{fill:#808080} /* &lt; */ .b{fill:#404040}</style>"
      "<image id='i' xlink:href='data:image/png;base64," +
      base64 +
      "' width='9' height='9'/>"
      "<metadata about='" +
      base64 + "'>" + base64 +
      "</metadata>"
      "<font><glyph unicode='x' d='" +
      base64 +
      "'/></font>"
      "<linearGradient id='g'><stop inkscape:label='" +
      base64 +
      "' stop-color='#c0c0c0'/></linearGradient>"
      "<g id='s' class='a'>\n  <style>.c{fill:#fff}" +
      base64 + "</style>\n  <title lang='" + base64 + "'>" + base64 +
      "</title><rect id='r' width='4' height='4'/></g>"
      "<symbol id='y' viewBox='0 0 2 2'><rect width='2' height='2' class='b'/></symbol>"
      "</defs>"
      "<use href='#s'/><use href='#r' x='6'/><use href='#y' x='12' width='4' height='4'/>"
      "<rect x='18' width='4' height='4' fill='url(#g)'/>";
  const std::string_view kept =
      "<style type=''>&lt;</style><image id='i' xlink:href='' width='' height=''/>"
      "<metadata about=''></metadata><font><glyph unicode='' d=''/></font>"
      "<linearGradient id=''><stop inkscape:label='' stop-color=''/></linearGradient>"
      "<g id='s' class='a'><style></style><title lang=''></title><rect id='r' width='4' height='4'/></g>"
      "<symbol id='y' viewBox='0 0 2 2'><rect width='2' height='2' class='b'/></symbol></defs>";
  const std::string file = Svg(40, 20, body);
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}, std::size_t{1000}}) {
    const Drawing drawing = Draw(file, 40, 20, 0, piece, 1000);
    EXPECT_EQ(drawing.status, SvgStatus::kOk) << piece;
    // The sheet reader skips `@font-face`.
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kStyleSheet})) << piece;
    EXPECT_EQ(drawing.report.rules, 3u) << piece;
    EXPECT_EQ(drawing.report.gradients, 1u) << piece;
    EXPECT_EQ(drawing.report.kept, kept.size()) << piece;
    EXPECT_EQ(drawing.At(1, 1), 0x80) << piece;
    EXPECT_EQ(drawing.At(7, 1), kBlack) << piece;
    EXPECT_EQ(drawing.At(13, 1), 0x40) << piece;
    EXPECT_EQ(drawing.At(19, 1), 0xC0) << piece;
    EXPECT_NEAR(drawing.Covered(), 16 * ((255 - 0x80) + 255 + (255 - 0x40) + (255 - 0xC0)) / 255.0, 0.01) << piece;
  }
  // A `use` can find an `image`, which the renderer then reports.
  EXPECT_EQ(DrawBody("<defs><image id='i' href='x.png'/></defs><use href='#i'/>").report.leftOut,
            Bits({SvgLeftOut::kImage}));
}

TEST(SvgRender, ACallSearchesTheKeptRecordsThreeTimesForAUseAndTwiceForAShape) {
  // The file has a rule, a gradient, and a definition. The renderer searches
  // the records once to style an element, and once for the gradient that fills
  // it. A `use` needs a third search, for the element that it names.
  const std::string_view kept =
      "<style>.a{fill-opacity:.5}</style>"
      "<linearGradient id='g'><stop/><stop offset='1' stop-color='#fff'/></linearGradient>"
      "<defs><rect id='r' width='8' height='4'/></defs>";
  const Drawing shape = DrawBody(std::string(kept) + "<rect width='8' height='4' fill='url(#g)'/>");
  EXPECT_EQ(shape.mostLooksInACall, 2u);
  const Drawing used = DrawBody(std::string(kept) + "<use href='#r' fill='url(#g)'/>");
  EXPECT_EQ(used.mostLooksInACall, SvgRenderer::kMostLooksPerStep);
  EXPECT_EQ(used.mostLooksInACall, 3u);
  // The gradient fills the element in the `use` as it fills the shape.
  EXPECT_EQ(used.gray, shape.gray);
  EXPECT_LT(used.At(0, 0), used.At(7, 0));
  // The same limit applies to a `use` that finds nothing, and to small pieces.
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{3}}) {
    const Drawing unfound = Draw(Svg(40, 20, std::string(kept) + "<use href='#p' fill='url(#g)'/>"), 40, 20, 0, piece);
    EXPECT_EQ(unfound.mostLooksInACall, 3u) << piece;
    EXPECT_EQ(unfound.report.leftOut, Bits({SvgLeftOut::kUse})) << piece;
  }
}

TEST(SvgRender, ACallStylesOneElementAtTheMost) {
  // Styling an element examines every rule, so a call may style only one
  // element.
  std::string body = "<style>";
  for (int rule = 0; rule < 30; ++rule) {
    body += ".c" + std::to_string(rule) + "{fill:#808080}";
  }
  body += "</style>";
  for (int element = 0; element < 200; ++element) {
    body += "<g/>";
  }
  const Drawing styled = Draw(Svg(40, 20, body), 40, 20);
  EXPECT_EQ(styled.report.rules, 30u);
  EXPECT_GE(styled.calls, 200u);
}

// ---- Gradients ----

// Returns the gray of a gradient from black to white at `along`, which is 0 at
// the start and 1 at the end.
double BlackToWhite(double along) { return 255.0 * std::clamp(along, 0.0, 1.0); }

// Returns whether every pixel that is completely inside the shape from (left,
// top) to (right, bottom) is within `within` of the value that `gray` returns
// for the pixel's center.
bool GradedAs(const Drawing& drawing, std::size_t left, std::size_t top, std::size_t right, std::size_t bottom,
              const std::function<double(double, double)>& gray, double within = 1.01) {
  for (std::size_t y = top; y < bottom; ++y) {
    for (std::size_t x = left; x < right; ++x) {
      const double wanted = gray(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5);
      if (std::abs(drawing.At(x, y) - wanted) > within) {
        ADD_FAILURE() << "the pixel at " << x << "," << y << " is " << static_cast<int>(drawing.At(x, y)) << ", not "
                      << wanted;
        return false;
      }
    }
  }
  return true;
}

constexpr std::string_view kBlackToWhite = "<stop offset='0' stop-color='#000'/><stop offset='1' stop-color='#fff'/>";

std::string Gradient(std::string_view attributes, std::string_view stops = kBlackToWhite) {
  return "<defs><linearGradient id='g' " + std::string(attributes) + ">" + std::string(stops) +
         "</linearGradient></defs>";
}

TEST(SvgRender, ALinearGradientPaintsEachPixelTheGrayAtItsPositionAlongIt) {
  // By default, the gradient goes from the left edge of the shape's box to its
  // right edge.
  const Drawing drawing = DrawBody(Gradient("") + "<rect x='10' y='2' width='20' height='10' fill='url(#g)'/>");
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.gradients, 1u);
  EXPECT_TRUE(GradedAs(drawing, 10, 2, 30, 12, [](double x, double) { return BlackToWhite((x - 10) / 20); }));
  EXPECT_EQ(drawing.At(9, 5), kWhite);
  // This gradient goes down over a part of the box.
  const Drawing down =
      DrawBody(Gradient("x1='0' y1='25%' x2='0' y2='.75'") + "<rect y='4' width='8' height='16' fill='url(#g)'/>");
  EXPECT_TRUE(GradedAs(down, 0, 4, 8, 20, [](double, double y) { return BlackToWhite((y - 8) / 8); }));
  // With `userSpaceOnUse`, a percentage refers to the viewport.
  const Drawing user = DrawBody(Gradient("gradientUnits='userSpaceOnUse' x1='10%' x2='30'") +
                                "<g transform='translate(1 0)'><rect width='39' height='20' fill='url(#g)'/></g>");
  EXPECT_TRUE(GradedAs(user, 1, 0, 40, 20, [](double x, double) { return BlackToWhite((x - 1 - 4) / 26); }));
}

TEST(SvgRender, LaysOutAGradientByItsOwnTransformAndTheShapes) {
  // Transforms skew, scale, and translate both the gradient and the shape. The
  // test computes each pixel's gray in floating point: it maps the pixel's
  // center back to the gradient's space, and measures its position along the
  // gradient.
  const Drawing drawing = DrawBody(
      Gradient(
          "gradientUnits='userSpaceOnUse' x1='2' y1='1' x2='9' y2='5' gradientTransform='matrix(1 .3 -.4 1.5 2 1)'") +
          "<g transform='matrix(1.6 .2 .5 1.1 -3 -2)'><rect x='-10' y='-10' width='60' height='40' "
          "fill='url(#g)'/></g>",
      40, 20);
  const auto gray = [](double x, double y) {
    // Invert the shape's transform, and then the gradient's.
    const auto back = [](double a, double b, double c, double d, double e, double f, double& px, double& py) {
      const double det = (a * d) - (b * c);
      const double qx = px - e;
      const double qy = py - f;
      px = ((d * qx) - (c * qy)) / det;
      py = ((-b * qx) + (a * qy)) / det;
    };
    back(1.6, .2, .5, 1.1, -3, -2, x, y);
    back(1, .3, -.4, 1.5, 2, 1, x, y);
    const double dx = 9 - 2;
    const double dy = 5 - 1;
    return BlackToWhite((((x - 2) * dx) + ((y - 1) * dy)) / ((dx * dx) + (dy * dy)));
  };
  // The renderer computes positions along the gradient in integers, so a gray
  // can differ by more than rounding.
  EXPECT_TRUE(GradedAs(drawing, 0, 0, 40, 20, gray, 2.01));
  // The gradient is rotated inside the shape's box, so it goes down.
  const Drawing turned = DrawBody(Gradient("gradientTransform='rotate(90 .5 .5)'") +
                                  "<g transform='translate(20 10) scale(2 1)'>"
                                  "<rect x='-5' y='-5' width='10' height='10' fill='url(#g)'/></g>");
  EXPECT_TRUE(GradedAs(turned, 11, 6, 29, 14, [](double, double y) { return BlackToWhite((y - 5) / 10); }, 2.01));
}

TEST(SvgRender, AGradientsStopsSetItsGraysAndOpacities) {
  const std::string_view stops =
      "<stop offset='0' stop-color='#000'/><stop offset='50%' style='stop-color:#808080;stop-opacity:.5'/>"
      "<stop offset='.25' stop-color='#fff'/><stop offset='1' stop-color='#fff' stop-opacity='0'/>";
  const Drawing drawing = DrawBody(Gradient("", stops) + "<rect width='40' height='4' fill='url(#g)'/>");
  // The third stop's offset is less than the second's, so the renderer moves
  // the third stop to the second's offset. Over white, with the second stop
  // half opaque, the center of pixel 0 is an 80th of the way along, where the
  // gray is 3 and nearly opaque. Pixel 10 is more than halfway to the second
  // stop, where the gray is 67 at three quarters opacity.
  EXPECT_NEAR(drawing.At(0, 0), 6, 1);
  EXPECT_NEAR(drawing.At(10, 0), 116, 1);
  // In the middle, the gray changes abruptly from nearly half opaque to white.
  EXPECT_NEAR(drawing.At(19, 0), 188, 1);
  EXPECT_NEAR(drawing.At(21, 0), 255, 1);
  // With one stop, the gradient is one gray. Without stops, it paints nothing.
  EXPECT_TRUE(DrawBody(Gradient("", "<stop stop-color='#808080'/>") + "<rect width='4' height='4' fill='url(#g)'/>")
                  .IsBox(0, 0, 4, 4, 0x80));
  EXPECT_EQ(DrawBody(Gradient("", "") + "<rect width='4' height='4' fill='url(#g) #000'/>").Covered(), 0.0);
  // A gradient of zero length has the gray of its last stop.
  EXPECT_TRUE(DrawBody(Gradient("x2='0'") + "<rect width='4' height='4' fill='url(#g)'/>").IsBox(0, 0, 4, 4, kWhite));
  // The opacity of the stops and the opacity of the shape multiply.
  EXPECT_NEAR(DrawBody(Gradient("", "<stop stop-color='#000' stop-opacity='.5'/>") +
                       "<rect width='4' height='4' fill='url(#g)' fill-opacity='.5'/>")
                  .At(1, 1),
              191, 1);
  // The renderer ignores the stops after kMostStops.
  std::string many;
  for (std::size_t stop = 0; stop <= SvgRenderer::kMostStops; ++stop) {
    many += "<stop offset='" + std::to_string(stop) + "%' stop-color='#000'/>";
  }
  EXPECT_EQ(DrawBody(Gradient("", many) + "<rect width='4' height='4' fill='url(#g)'/>").report.leftOut,
            Bits({SvgLeftOut::kPaintServer}));
}

TEST(SvgRender, AStyleSheetSetsAStopsColorAndOpacity) {
  const std::string rect = "<rect width='40' height='4' fill='url(#g)'/>";
  // Drawing programs that write a style sheet use classes for the stops.
  const Drawing drawing = DrawBody("<style>.from{stop-color:#000} .to{stop-color:#fff}</style>" +
                                   Gradient("", "<stop class='from' offset='0'/><stop offset='1' class='to'/>") + rect);
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.rules, 2u);
  EXPECT_TRUE(GradedAs(drawing, 0, 0, 40, 4, [](double x, double) { return BlackToWhite(x / 40); }));
  const Drawing named =
      DrawBody("<style>stop{stop-color:#000;stop-opacity:.5}</style>" + Gradient("", "<stop/>") + rect);
  EXPECT_NEAR(named.At(1, 1), 128, 1);
  EXPECT_EQ(named.report.leftOut, 0u);
  // A rule overrides the attribute, and `style` overrides the rule.
  const std::string sheet = "<style>.a{stop-color:#808080}</style>";
  EXPECT_TRUE(DrawBody(sheet + Gradient("", "<stop stop-color='#404040' class='a'/>") + rect).IsBox(0, 0, 40, 4, 0x80));
  EXPECT_TRUE(DrawBody(sheet + Gradient("", "<stop class='a' stop-color='#404040'/>") + rect).IsBox(0, 0, 40, 4, 0x80));
  EXPECT_TRUE(
      DrawBody(sheet + Gradient("", "<stop class='a' style='stop-color:#404040'/>") + rect).IsBox(0, 0, 40, 4, 0x40));
  EXPECT_TRUE(DrawBody(sheet + Gradient("", "<stop class='b' stop-color='#404040'/>") + rect).IsBox(0, 0, 40, 4, 0x40));
  // The stop keeps its color if the rule's value is not valid.
  const Drawing bad =
      DrawBody("<style>.a{stop-color:blurple}</style>" + Gradient("", "<stop class='a' stop-color='#404040'/>") + rect);
  EXPECT_EQ(bad.report.leftOut, Bits({SvgLeftOut::kBadValue}));
  EXPECT_EQ(bad.At(1, 1), 0x40);
}

TEST(SvgRender, ReportsASheetThatComesAfterAStopItWouldStyle) {
  const std::string rect = "<rect width='40' height='4' fill='url(#g)'/>";
  const Drawing late =
      DrawBody(Gradient("", "<stop class='a' stop-color='#404040'/>") + "<style>.a{stop-color:#808080}</style>" + rect);
  EXPECT_EQ(late.At(1, 1), 0x40);
  EXPECT_EQ(late.report.leftOut, Bits({SvgLeftOut::kStyleSheet}));
  // The renderer does not report a sheet after a gradient if its rules set no
  // property of a stop.
  const Drawing shapes = DrawBody(Gradient("", "<stop stop-color='#000'/>") +
                                  "<style>.a{fill-opacity:.5}</style><rect class='a' width='40' height='4' "
                                  "fill='url(#g)'/>");
  EXPECT_NEAR(shapes.At(1, 1), 128, 1);
  EXPECT_EQ(shapes.report.leftOut, 0u);
}

TEST(SvgRender, ReportsALateColorRuleOnlyWhenAStopUsesCurrentColor) {
  const std::string rect = "<rect width='40' height='4' fill='url(#g)'/>";
  const std::string current = Gradient("", "<stop class='a' stop-color='currentColor'/>");
  const std::string body = current + rect;
  for (const char* sheet : {"<style>stop{color:white}</style>", "<style>.a{color:white}</style>"}) {
    std::string withLateSheet = current;
    withLateSheet += sheet;
    withLateSheet += rect;
    const Drawing late = DrawBody(withLateSheet);
    EXPECT_EQ(late.At(1, 1), kBlack);
    EXPECT_EQ(late.report.leftOut, Bits({SvgLeftOut::kStyleSheet}));
    const Drawing early = DrawBody(sheet + body);
    EXPECT_EQ(early.At(1, 1), kWhite);
    EXPECT_EQ(early.report.leftOut, 0u);
  }
  const Drawing solid =
      DrawBody(Gradient("", "<stop stop-color='black'/>") + "<style>stop{color:white}</style>" + rect);
  EXPECT_EQ(solid.report.leftOut, 0u);
  const Drawing other = DrawBody(current + "<style>rect{color:white;stop-color:white}</style>" + rect);
  EXPECT_EQ(other.report.leftOut, 0u);
}

TEST(SvgRender, ResolvesInheritOnStopsInEitherAttributeOrder) {
  const std::string rect = "<rect width='40' height='4' fill='url(#g)'/>";
  for (const std::string_view stop : {"<stop color='white' style='color:inherit' stop-color='currentColor'/>",
                                      "<stop style='color:inherit' color='white' stop-color='currentColor'/>",
                                      "<stop class='a' color='white' stop-color='currentColor'/>"}) {
    const std::string file =
        Svg(40, 20, "<style>.a{color:inherit}</style><g color='rgba(0,0,0,.5)'>" + Gradient("", stop) + rect + "</g>");
    for (const std::size_t piece : {SIZE_MAX, std::size_t{1}}) {
      const Drawing drawing = Draw(file, 40, 20, 0, piece);
      EXPECT_NEAR(drawing.At(1, 1), 128, 1) << stop;
      EXPECT_EQ(drawing.report.leftOut, 0u) << stop;
    }
  }
  for (const std::string_view stop :
       {"<stop stop-color='transparent' stop-opacity='0' style='stop-color:inherit;stop-opacity:inherit'/>",
        "<stop style='stop-color:inherit;stop-opacity:inherit' stop-color='white' stop-opacity='0'/>",
        "<stop stop-color='currentColor' color='white' style='stop-color:inherit'/>"}) {
    const Drawing drawing = DrawBody(Gradient("", stop) + rect);
    EXPECT_EQ(drawing.At(1, 1), kBlack) << stop;
    EXPECT_EQ(drawing.report.leftOut, 0u) << stop;
  }
  const Drawing bad = DrawBody(Gradient("", "<stop style='stop-color:bogus' stop-color='#808080'/>") + rect);
  EXPECT_EQ(bad.At(1, 1), 128);
  EXPECT_EQ(bad.report.leftOut, Bits({SvgLeftOut::kBadValue}));
}

TEST(SvgRender, ACallStylesOneStopAtTheMost) {
  // Styling a stop needs a search of the records, as for an element.
  std::string stops;
  for (std::size_t stop = 0; stop < SvgRenderer::kMostStops; ++stop) {
    stops += "<stop class='a'/>";
  }
  const std::string body = "<style>.a{stop-color:#808080}</style><linearGradient id='base'/>" +
                           Gradient("href='#base'", stops) + "<rect class='a' width='40' height='4' fill='url(#g)'/>";
  for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}}) {
    const Drawing drawing = Draw(Svg(40, 20, body), 40, 20, 0, piece);
    EXPECT_TRUE(drawing.IsBox(0, 0, 40, 4, 0x80)) << piece;
    EXPECT_LE(drawing.mostLooksInACall, 2u) << piece;
    // The searches are for the stops, the gradient's `href`, the shape's rules,
    // and the shape's gradient.
    EXPECT_EQ(drawing.report.looked, SvgRenderer::kMostStops + 3) << piece;
  }
}

TEST(SvgRender, AStopsCurrentColorIsTheColorInForceAroundIt) {
  const std::string rect = "<rect width='40' height='4' fill='url(#g)'/>";
  const std::string_view current = "<stop stop-color='currentColor'/>";
  // The color comes from the `color` of the group around the gradient, or of
  // the outermost `svg`.
  EXPECT_TRUE(DrawBody("<g color='#808080'>" + Gradient("", current) + rect + "</g>").IsBox(0, 0, 40, 4, 0x80));
  EXPECT_TRUE(Draw("<svg width='40' height='20' color='#404040'>" + Gradient("", current) + rect + "</svg>", 40, 20)
                  .IsBox(0, 0, 40, 4, 0x40));
  // It does not come from the shape that the gradient fills.
  EXPECT_TRUE(DrawBody(Gradient("", current) + "<g color='#808080'>" + rect + "</g>").IsBox(0, 0, 40, 4, kBlack));
  // A stop's own `color` applies, before or after `stop-color`, as an
  // attribute, in `style`, or in a rule.
  for (const std::string_view stop :
       {"<stop stop-color='currentColor' color='#404040'/>", "<stop color='#404040' stop-color='currentColor'/>",
        "<stop style='stop-color:currentColor;color:#404040'/>",
        "<stop stop-color='CURRENTCOLOR' style='color:#404040'/>", "<stop class='c' stop-color='currentColor'/>",
        "<stop class='c d'/>"}) {
    const Drawing drawing = DrawBody("<style>.c{color:#404040} .d{stop-color:currentColor}</style><g color='#808080'>" +
                                     Gradient("", stop) + rect + "</g>");
    EXPECT_TRUE(drawing.IsBox(0, 0, 40, 4, 0x40)) << stop;
    EXPECT_EQ(drawing.report.leftOut, 0u) << stop;
  }
  // A color after "currentColor" replaces both the gray and the opacity.
  EXPECT_TRUE(DrawBody("<g color='#808080'>" +
                       Gradient("", "<stop stop-color='currentColor' style='stop-color:#404040'/>") + rect + "</g>")
                  .IsBox(0, 0, 40, 4, 0x40));
  EXPECT_NEAR(DrawBody("<g color='rgba(0,0,0,.5)'>" + Gradient("", current) + rect + "</g>").At(1, 1), 128, 1);
  // The default `color` is black.
  EXPECT_TRUE(DrawBody(Gradient("", current) + rect).IsBox(0, 0, 40, 4, kBlack));
}

TEST(SvgRender, ExtendsAGradientPastItsEndsByItsSpreadMethod) {
  const auto drawn = [](std::string_view spread) {
    return DrawBody(
        Gradient("gradientUnits='userSpaceOnUse' x1='10' x2='20' spreadMethod='" + std::string(spread) + "'") +
        "<rect width='40' height='2' fill='url(#g)'/>");
  };
  EXPECT_TRUE(GradedAs(drawn("pad"), 0, 0, 40, 2, [](double x, double) { return BlackToWhite((x - 10) / 10); }));
  EXPECT_TRUE(GradedAs(drawn("reflect"), 0, 0, 40, 2, [](double x, double) {
    const double along = std::fmod(std::abs(x - 10) / 10, 2);
    return BlackToWhite(along > 1 ? 2 - along : along);
  }));
  EXPECT_TRUE(GradedAs(drawn("repeat"), 21, 0, 29, 2,
                       [](double x, double) { return BlackToWhite(std::fmod((x - 10) / 10, 1)); }));
}

TEST(SvgRender, AGradientInheritsWhatItDoesNotSetFromTheOneItNames) {
  const Drawing drawing =
      DrawBody("<defs><linearGradient id='base' x2='0' y2='1'>" + std::string(kBlackToWhite) +
               "</linearGradient><linearGradient id='g' xlink:href='#base' x2='1'/>"
               "<linearGradient id='h' href='#g' y2='0'><stop stop-color='#808080'/></linearGradient></defs>"
               "<rect width='20' height='20' fill='url(#g)'/><rect x='20' width='20' height='20' fill='url(#h)'/>");
  EXPECT_EQ(drawing.report.gradients, 3u);
  // The gradient inherits the stops and `y2`, so it goes diagonally.
  EXPECT_TRUE(GradedAs(
      drawing, 0, 0, 20, 20, [](double x, double y) { return BlackToWhite(((x / 20) + (y / 20)) / 2); }, 2.01));
  // This gradient has its own stops, and inherits everything else.
  EXPECT_TRUE(GradedAs(drawing, 20, 0, 40, 20, [](double, double) { return 128.0; }));
}

TEST(SvgRender, AGradientInheritsFromALaterGradientAndFromARadialOne) {
  // `g` inherits only its stops from another gradient, directly or through a
  // third.
  const std::string stops(kBlackToWhite);
  const std::string_view shape = "<rect width='40' height='20' fill='url(#g)'/>";
  const Drawing wanted = DrawBody("<linearGradient id='g' x2='.5' spreadMethod='reflect'>" + stops +
                                  "</linearGradient>" + std::string(shape));
  ASSERT_EQ(wanted.report.leftOut, 0u);
  ASSERT_LT(wanted.At(2, 2), wanted.At(18, 2));
  const std::string g = "<linearGradient id='g' x2='.5' spreadMethod='reflect' href='#s'/>";
  const std::string linear = "<linearGradient id='s'>" + stops + "</linearGradient>";
  const std::string radial = "<radialGradient id='s' cx='.2' r='9' fx='3'>" + stops + "</radialGradient>";
  const std::string through = "<radialGradient id='s' xlink:href='#t'/>";
  const std::string last = "<linearGradient id='t'>" + stops + "</linearGradient>";
  for (const std::string& gradients :
       {Joined({linear, g}), Joined({g, linear}), Joined({radial, g}), Joined({g, radial}), Joined({last, through, g}),
        Joined({last, g, through}), Joined({through, last, g}), Joined({g, last, through})}) {
    for (const std::string& around : {std::string("<defs>GRADIENTS</defs>"), std::string("GRADIENTS")}) {
      std::string body = around;
      body.replace(body.find("GRADIENTS"), 9, gradients);
      const std::string file = Svg(40, 20, body + std::string(shape));
      for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}}) {
        const Drawing drawing = Draw(file, 40, 20, 0, piece);
        EXPECT_EQ(drawing.gray, wanted.gray) << gradients;
        EXPECT_EQ(drawing.report.leftOut, 0u) << gradients;
      }
    }
  }
  // Each gradient also inherits the ends, the units, the transform, and the
  // spread that it does not set. A radial gradient passes on no ends of its
  // own, even if its tag has `x1` and `y2`.
  struct Case {
    std::string_view named;
    std::string_view same;
  };
  const Case cases[] = {
      {.named = "<linearGradient id='s' x1='.2' y2='1' gradientTransform='rotate(20)'>STOPS</linearGradient>",
       .same = "<linearGradient id='g' x1='.2' y2='1' x2='.7' gradientTransform='rotate(20)'>STOPS</linearGradient>"},
      {.named = "<linearGradient id='s' gradientUnits='userSpaceOnUse' x1='5' x2='9'>STOPS</linearGradient>",
       .same = "<linearGradient id='g' gradientUnits='userSpaceOnUse' x1='5' x2='.7'>STOPS</linearGradient>"},
      {.named = "<radialGradient id='s' x1='.2' y2='1' spreadMethod='repeat' gradientTransform='scale(.4)'>STOPS"
                "</radialGradient>",
       .same = "<linearGradient id='g' x2='.7' spreadMethod='repeat' gradientTransform='scale(.4)'>STOPS"
               "</linearGradient>"},
      {.named = "<radialGradient id='s' gradientUnits='userSpaceOnUse'>STOPS</radialGradient>",
       .same = "<linearGradient id='g' gradientUnits='userSpaceOnUse' x2='.7'>STOPS</linearGradient>"},
  };
  const auto draw = [&stops, &shape](std::string gradients) {
    for (std::size_t at = gradients.find("STOPS"); at != std::string::npos; at = gradients.find("STOPS")) {
      gradients.replace(at, 5, stops);
    }
    const Drawing drawing = DrawBody(gradients + std::string(shape));
    EXPECT_EQ(drawing.report.leftOut, 0u) << gradients;
    return drawing.gray;
  };
  const std::string inherits = "<linearGradient id='g' x2='.7' href='#s'/>";
  for (const Case& one : cases) {
    const std::vector<std::uint8_t> same = draw(std::string(one.same));
    EXPECT_EQ(draw(std::string(one.named) + inherits), same) << one.named;
    EXPECT_EQ(draw(inherits + std::string(one.named)), same) << one.named;
  }
}

TEST(SvgRender, FollowsOneLaterGradientAndReportsWhatItDoesNotFind) {
  const std::string stops(kBlackToWhite);
  const std::string_view shape = "<rect width='40' height='20' fill='url(#g)'/>";
  const auto draw = [&shape](const std::string& before, std::string_view after = "") {
    return DrawBody(before + std::string(shape) + std::string(after));
  };
  // None of these gradients finds any stops. Two gradients of the chain come
  // after the gradients that refer to them, or a gradient refers to itself,
  // directly or through another. Or the name does not exist, or belongs to a
  // pattern.
  const std::string g = "<linearGradient id='g' href='#s'/>";
  const std::string last = "<linearGradient id='t'>" + stops + "</linearGradient>";
  for (const std::string& gradients :
       {Joined({g, "<linearGradient id='s' href='#t'/>", last}), std::string("<linearGradient id='g' href='#g'/>"),
        Joined({g, "<linearGradient id='s' href='#g'/>"}), g,
        Joined({g, "<pattern id='s'><rect width='1' height='1'/></pattern>"})}) {
    const Drawing drawing = draw(gradients);
    EXPECT_EQ(drawing.Covered(), 0.0) << gradients;
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kPaintServer})) << gradients;
    EXPECT_EQ(drawing.mostLooksInACall, 2u) << gradients;
  }
  const Drawing late = draw(g, "<linearGradient id='s'>" + stops + "</linearGradient>");
  EXPECT_EQ(late.Covered(), 0.0);
  EXPECT_EQ(late.report.leftOut, Bits({SvgLeftOut::kPaintServer}));
  // A gradient with its own stops does not need the other gradient, but the
  // renderer reports the missing reference.
  const Drawing own = draw("<linearGradient id='g' href='#s'>" + stops + "</linearGradient>");
  EXPECT_EQ(own.gray, draw("<linearGradient id='g'>" + stops + "</linearGradient>").gray);
  EXPECT_EQ(own.report.leftOut, Bits({SvgLeftOut::kPaintServer}));
  // One call finds the element that the `use` names. Another call finds the
  // later gradient that the shape's gradient refers to.
  const Drawing used =
      DrawBody("<style>.a{opacity:1}</style>" + g + "<linearGradient id='s'>" + stops +
               "</linearGradient><defs><rect id='r' class='a' width='40' height='20' fill='url(#g)'/></defs>"
               "<use href='#r' fill='url(#g)'/>");
  EXPECT_EQ(used.gray, draw("<linearGradient id='g'>" + stops + "</linearGradient>").gray);
  EXPECT_EQ(used.report.leftOut, 0u);
  EXPECT_EQ(used.mostLooksInACall, SvgRenderer::kMostLooksPerStep);
}

TEST(SvgRender, ReportsAGradientThatIsMissingOrNotLinear) {
  for (const std::string_view body :
       {"<rect width='4' height='4' fill='url(#g)'/><defs><linearGradient id='g'/></defs>",
        "<defs><radialGradient id='g'><stop/></radialGradient></defs><rect width='4' height='4' fill='url(#g)'/>",
        "<defs><linearGradient id='s'><stop/></linearGradient><radialGradient id='g' href='#s'/></defs>"
        "<rect width='4' height='4' fill='url(#g)'/>",
        "<defs><pattern id='g'><rect width='1' height='1'/></pattern></defs><rect width='4' height='4' "
        "fill='url(#g)'/>"}) {
    const Drawing drawing = DrawBody(body);
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kPaintServer})) << body;
    EXPECT_EQ(drawing.Covered(), 0.0) << body;
  }
  // If two gradients have the same name, the renderer uses the first.
  const Drawing twice = DrawBody(
      "<linearGradient id='g'><stop stop-color='#808080'/></linearGradient>"
      "<linearGradient id='g'><stop stop-color='#404040'/></linearGradient><rect width='2' height='2' "
      "fill='url(#g)'/>");
  EXPECT_EQ(twice.At(0, 0), 0x80);
  EXPECT_EQ(twice.report.gradients, 2u);
  // The renderer finds a gradient outside `defs`, through a rule, and through
  // an inherited paint.
  const Drawing found = DrawBody(
      "<linearGradient id='g'><stop stop-color='#808080'/></linearGradient><style>.a{fill:url(#g)}</style>"
      "<rect width='2' height='2' class='a'/><g fill='url( \"#g\" )'><rect x='4' width='2' height='2'/></g>");
  EXPECT_EQ(found.report.leftOut, 0u);
  EXPECT_EQ(found.At(0, 0), 0x80);
  EXPECT_EQ(found.At(4, 0), 0x80);
}

TEST(SvgRender, ClipsAGradientInsideAnSvgToItsEdges) {
  const Drawing drawing = DrawBody(Gradient("gradientUnits='userSpaceOnUse' x2='40'") +
                                   "<svg x='10' y='4' width='20' height='8'>"
                                   "<rect x='-50' y='-50' width='100' height='100' fill='url(#g)'/></svg>");
  // The gradient is in the coordinates of the nested `svg`, which begins at x =
  // 10.
  EXPECT_TRUE(GradedAs(drawing, 10, 4, 30, 12, [](double x, double) { return BlackToWhite((x - 10) / 40); }));
  EXPECT_EQ(drawing.At(9, 6), kWhite);
  EXPECT_EQ(drawing.At(30, 6), kWhite);
  EXPECT_EQ(drawing.At(15, 3), kWhite);
  EXPECT_EQ(drawing.At(15, 12), kWhite);
}

TEST(SvgRender, DrawsAGradientTheSameInAnyStripsAndAnyPieces) {
  const std::string file = Svg(40, 20,
                               Gradient("gradientTransform='rotate(30)' spreadMethod='reflect' y2='.3'") +
                                   "<style>.g{fill:url(#g)}</style>"
                                   "<path class='g' d='M2 3c10-8 30 0 35 5s-20 15-30 10z'/>"
                                   "<circle cx='20' cy='10' r='6' fill='url(#g)' fill-opacity='.7'/>");
  const Drawing whole = Draw(file, 40, 20);
  EXPECT_EQ(whole.report.leftOut, 0u);
  EXPECT_GT(whole.Covered(), 50);
  for (const std::size_t rows : {std::size_t{1}, std::size_t{3}, std::size_t{7}}) {
    for (const std::size_t piece : {std::size_t{1}, std::size_t{13}, SIZE_MAX}) {
      const Drawing cut = Draw(file, 40, 20, rows, piece);
      EXPECT_EQ(cut.gray, whole.gray) << rows << " " << piece;
      EXPECT_EQ(cut.report.gradients, 1u);
      EXPECT_EQ(cut.report.rules, 1u);
    }
  }
}

// ---- Size ----

// Returns the size that a file specifies, from a pass without a canvas.
SvgSize SizeOf(std::string_view file) {
  SvgRenderer renderer;
  renderer.Begin(nullptr, 0, 0);
  while (!file.empty()) {
    file.remove_prefix(renderer.Step(file));
  }
  renderer.Finish();
  return renderer.Size();
}

TEST(SvgRender, ReportsTheDrawingsSize) {
  const auto natural = [](std::string_view attributes) {
    const SvgSize size = SizeOf("<svg " + std::string(attributes) + "/>");
    EXPECT_TRUE(size.known);
    Fixed width = -1;
    Fixed height = -1;
    size.Natural(width, height);
    return std::to_string(static_cast<double>(width) / kFixedOne) + " by " +
           std::to_string(static_cast<double>(height) / kFixedOne);
  };
  const auto size = [](double width, double height) { return std::to_string(width) + " by " + std::to_string(height); };
  EXPECT_EQ(natural("width='300' height='200' viewBox='0 0 30 20'"), size(300, 200));
  EXPECT_EQ(natural("width='300px' height='200px'"), size(300, 200));
  EXPECT_EQ(natural("width='1in' height='72pt'"), size(96, 96));
  EXPECT_EQ(natural("viewBox='5 5 30 20'"), size(30, 20));
  // A missing side follows from the view box's aspect ratio.
  EXPECT_EQ(natural("width='60' viewBox='0 0 30 20'"), size(60, 40));
  EXPECT_EQ(natural("height='60' viewBox='0 0 30 20'"), size(90, 60));
  // A percentage counts as missing, because the renderer does not know the size
  // that it refers to.
  EXPECT_EQ(natural("width='100%' height='100%' viewBox='0 0 30 20'"), size(30, 20));
  EXPECT_EQ(natural("width='100%' height='40' viewBox='0 0 30 20'"), size(60, 40));
  // Without any size, the default is the same as in a browser.
  EXPECT_EQ(natural(""), size(300, 150));
  EXPECT_EQ(natural("width='80'"), size(80, 150));
  EXPECT_EQ(natural("height='80' viewBox='0 0 0 0'"), size(300, 80));
  EXPECT_EQ(natural("width='0' height='200'"), size(0, 0));
  EXPECT_EQ(natural("width='10' height='-5' viewBox='0 0 30 20'"), size(0, 0));

  const SvgSize read = SizeOf("<svg width='50%' height='2em' viewBox='1 2 3 4'/>");
  EXPECT_TRUE(read.hasWidth);
  EXPECT_EQ(read.width.unit, bn::draw::SvgUnit::kPercent);
  EXPECT_TRUE(read.hasHeight);
  EXPECT_EQ(read.height.unit, bn::draw::SvgUnit::kEm);
  EXPECT_TRUE(read.hasBox);
  EXPECT_EQ(read.box, (bn::draw::SvgBox{.x = 4096, .y = 8192, .width = 12288, .height = 16384}));
}

TEST(SvgRender, KnowsTheSizeAsSoonAsTheFirstTagHasBeenRead) {
  const std::string_view head = "<?xml version='1.0'?><svg width='30' height='20' viewBox='0 0 3 2'>";
  SvgRenderer renderer;
  renderer.Begin(nullptr, 0, 0);
  std::string_view bytes = head.substr(0, head.size() - 1);
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  EXPECT_FALSE(renderer.Size().known);
  bytes = head.substr(head.size() - 1);
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  EXPECT_TRUE(renderer.Size().known);
  Fixed width = 0;
  Fixed height = 0;
  renderer.Size().Natural(width, height);
  EXPECT_EQ(width, Pixels(30));
  EXPECT_EQ(height, Pixels(20));
}

TEST(SvgRender, KeepsNothingFromThePreviousFileWhenReused) {
  // The first file sets a size, a view box, a transform, and styles. The second
  // file sets none of them, so any that were left from the first would show.
  SvgRenderer renderer;
  renderer.Begin(nullptr, 0, 0);
  std::string_view bytes =
      "<svg width='30' height='20' viewBox='0 0 3 2' preserveAspectRatio='none'><svg x='1' y='2' "
      "viewBox='-5 0 20 10' transform='scale(2)' opacity='.5' style='fill:none'><text/></svg></svg>";
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  ASSERT_EQ(renderer.Finish(), SvgStatus::kOk);
  ASSERT_TRUE(renderer.Size().hasBox);
  ASSERT_NE(renderer.Report().leftOut, 0u);

  renderer.Begin(nullptr, 0, 0);
  bytes = "<svg><rect width='4' height='4'/></svg>";
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  ASSERT_EQ(renderer.Finish(), SvgStatus::kOk);
  const SvgSize& size = renderer.Size();
  EXPECT_TRUE(size.known);
  EXPECT_FALSE(size.hasWidth);
  EXPECT_FALSE(size.hasHeight);
  EXPECT_FALSE(size.hasBox);
  EXPECT_EQ(size.box, bn::draw::SvgBox());
  EXPECT_EQ(renderer.Report().leftOut, 0u);
  EXPECT_EQ(renderer.Report().elements, 2u);

  // The reused renderer must draw the second file as a new renderer would.
  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  bytes = "<svg width='40' height='20'><rect width='4' height='4'/></svg>";
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  ASSERT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_EQ(gray, Draw("<svg width='40' height='20'><rect width='4' height='4'/></svg>", 40, 20).gray);
}

TEST(SvgRender, WithNothingToDrawIntoOnlyReads) {
  std::string data = "M0 0";
  for (int step = 0; step < 400; ++step) {
    data += "h.1v.1";
  }
  const std::string file = Svg(40, 20,
                               "<text>x</text><g stroke='#000' opacity='.5'><path d='" + data +
                                   "'/><rect width='4' height='4' fill='url(#g)'/></g><use href='#a'/>");
  SvgRenderer renderer;
  renderer.Begin(nullptr, 0, 0);
  std::string_view bytes = file;
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  // The report still includes the content that the renderer could not draw.
  EXPECT_EQ(renderer.Report().leftOut,
            Bits({SvgLeftOut::kText, SvgLeftOut::kGroupOpacity, SvgLeftOut::kPaintServer, SvgLeftOut::kUse}));
  EXPECT_EQ(renderer.Report().elements, 6u);
  EXPECT_EQ(renderer.Report().commands, 0u);
  EXPECT_EQ(renderer.Report().shapes, 0u);

  // A filler without a strip has the same effect as no filler.
  Filler refused;
  std::vector<std::uint8_t> nothing;
  std::vector<std::int16_t> cells(10);
  EXPECT_FALSE(refused.Begin(nothing, 4, 0, cells));
  renderer.Begin(&refused, Pixels(40), Pixels(20));
  bytes = file;
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().shapes, 0u);
}

// ---- Files that are not what they should be ----

TEST(SvgRender, RejectsAFileThatIsNotADrawing) {
  for (const std::string_view file :
       {"", "   \n", "hello", "<html><svg><rect width='4' height='4'/></svg></html>", "<?xml version='1.0'?><!-- x -->",
        "<rect width='4' height='4'/>", "<SVG><rect width='4' height='4'/></SVG>", "<?xml", "\xFF\xFE<\0s\0v\0g\0"}) {
    const Drawing drawing = Draw(file, 40, 20);
    EXPECT_EQ(drawing.status, SvgStatus::kNotSvg) << file;
    EXPECT_EQ(drawing.Covered(), 0.0) << file;
  }
  // The renderer ignores the prolog before the outermost `svg`, and the
  // comments and elements after it.
  const Drawing drawing =
      Draw("\xEF\xBB\xBF<?xml version='1.0'?>\n<!DOCTYPE svg PUBLIC 'a' 'b'>\n<!-- c -->\n" +
               Svg(40, 20, "<rect width='4' height='4'/>") +
               "\n<!-- d --><rect width='40' height='20'/><svg><rect width='40' height='20'/></svg>",
           40, 20);
  EXPECT_EQ(drawing.status, SvgStatus::kOk);
  EXPECT_TRUE(drawing.IsBox(0, 0, 4, 4, kBlack));
  const Drawing prefixed = Draw(
      "<svg:svg xmlns:svg='http://www.w3.org/2000/svg' width='40' height='20'>"
      "<svg:g><svg:rect width='4' height='4'/></svg:g></svg:svg>",
      40, 20);
  EXPECT_EQ(prefixed.status, SvgStatus::kOk);
  EXPECT_TRUE(prefixed.IsBox(0, 0, 4, 4, kBlack));
  EXPECT_STREQ(bn::draw::SvgStatusName(SvgStatus::kNotSvg), "not svg");
  EXPECT_STREQ(bn::draw::SvgStatusName(SvgStatus::kTruncated), "truncated");
}

TEST(SvgRender, DrawsWhatComesBeforeAnError) {
  const std::string start =
      "<svg width='40' height='20'><rect width='4' height='4'/><g><rect x='10' width='4' height='4'/>";
  const Drawing malformed = Draw(start + "<rect x='20' width='4' height='4'/><<<</g></svg>", 40, 20);
  EXPECT_EQ(malformed.status, SvgStatus::kMalformed);
  // The error is at the second of the three `<`.
  EXPECT_EQ(malformed.errorOffset, start.size() + 36);
  EXPECT_EQ(malformed.Covered(), 48.0);
  const Drawing unbalanced = Draw(start + "</g></svg></svg>", 40, 20);
  EXPECT_EQ(unbalanced.status, SvgStatus::kMalformed);
  EXPECT_EQ(unbalanced.Covered(), 32.0);
  // The file ends between elements, inside a tag, or inside a short or a long
  // outline. The renderer does not draw the unfinished shape.
  const std::string longData = "M20 0h4v4h-4z" + std::string(2 * SvgRenderer::kHeldPathData, ' ') + "M30 0h4v4";
  for (const std::string& rest :
       {std::string(), std::string("<rect x='20' width='4' hei"), std::string("<path d='M20 0h4v4h-4"),
        "<path d='" + longData, "<path d='" + longData + "'", std::string("</g>")}) {
    for (const std::size_t stripRows : {std::size_t{0}, std::size_t{3}}) {
      for (const std::size_t definitions : {std::size_t{0}, std::size_t{8192}}) {
        const Drawing truncated = Draw(start + rest, 40, 20, stripRows, 7, definitions);
        EXPECT_EQ(truncated.status, SvgStatus::kTruncated) << rest.substr(0, 30);
        EXPECT_EQ(truncated.Covered(), 32.0) << rest.substr(0, 30);
      }
    }
  }
  // After an error, the renderer consumes all input and ignores it.
  SvgRenderer renderer;
  renderer.Begin(nullptr, 0, 0);
  EXPECT_EQ(renderer.Step("<svg><<"), 7u);
  EXPECT_EQ(renderer.Status(), SvgStatus::kMalformed);
  EXPECT_EQ(renderer.Step("<rect/></svg>"), 13u);
  EXPECT_EQ(renderer.Finish(), SvgStatus::kMalformed);
}

TEST(SvgRender, DrawsTheLastWholeShapeOfAFileThatEndsAtItsTag) {
  // The file ends at the last byte of a tag, while the renderer still has an
  // outline to read, a stroke to draw, or a `use` to finish.
  const std::string defs = "<svg width='40' height='20'><defs><g id='a'><path d='M10 0h4v4h-4z'/></g></defs>";
  const std::string longData = "M10 0h4v4h-4z" + std::string(2 * SvgRenderer::kHeldPathData, ' ');
  for (const std::string& last :
       {std::string("<path d='M10 0h4v4h-4z'/>"), std::string("<path d='M10 2h4' stroke='#000' stroke-width='4'/>"),
        std::string("<path d='M10 0h2v4h-2z' stroke='none'/><path d='M12 0h2v4h-2z'/>"),
        std::string("<use href='#a'/>"), "<path d='" + longData + "'/>",
        "<path d='" + longData + "' transform='scale(1)' stroke='#000' stroke-width='0'/>"}) {
    for (const std::size_t piece : {SIZE_MAX, std::size_t{1}, std::size_t{7}}) {
      const Drawing drawing = Draw(defs + last, 40, 20, 0, piece);
      EXPECT_EQ(drawing.status, SvgStatus::kTruncated) << last.substr(0, 60) << " in pieces of " << piece;
      EXPECT_TRUE(drawing.IsBox(10, 0, 14, 4, kBlack)) << last.substr(0, 60) << " in pieces of " << piece;
    }
  }
  // The end of the file leaves work for several calls without input. Each of
  // them must stay within the limit.
  std::string file = "<svg width='40' height='20'><path d='";
  for (int square = 0; square < 8; ++square) {
    file += "M10 0h4v4h-4z";
  }
  file += "'/>";
  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  EXPECT_FALSE(renderer.Pending());
  for (std::string_view bytes = file; !bytes.empty();) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  std::size_t calls = 0;
  for (; renderer.Pending(); ++calls) {
    const std::uint32_t before = renderer.Report().commands;
    ASSERT_EQ(renderer.Step({}), 0u);
    ASSERT_LE(renderer.Report().commands - before, SvgRenderer::kMostCommandsPerStep);
    ASSERT_LT(calls, 100u);
  }
  EXPECT_GE(calls, 2u);
  EXPECT_EQ(renderer.Report().shapes, 1u);
  EXPECT_EQ(renderer.Finish(), SvgStatus::kTruncated);
  EXPECT_FALSE(renderer.Pending());
  // After an error, no work is pending.
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  EXPECT_EQ(renderer.Step("<svg><<"), 7u);
  EXPECT_FALSE(renderer.Pending());
}

// ---- How much one call does ----

TEST(SvgRender, ACallDoesNoMoreThanItsBound) {
  // The file has an outline of thousands of short commands, an outline that the
  // renderer holds, hundreds of small shapes, and thousands of tags that draw
  // nothing. The test passes the whole file at once, so that only the
  // renderer's own limits end a call.
  std::string body = "<path d='M0 0";
  for (int i = 0; i < 4000; ++i) {
    body += "h1";
  }
  body += "'/><path d='M0 0";
  for (int i = 0; i < 160; ++i) {
    body += "v1";
  }
  body += "' fill='#000'/>";
  for (int i = 0; i < 300; ++i) {
    body += "<rect width='3' height='3' rx='1'/><circle r='2'/>";
  }
  for (int i = 0; i < 3000; ++i) {
    body += "<g/>";
  }
  const std::string file = Svg(40, 20, body);

  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  std::string_view bytes = file;
  std::size_t calls = 0;
  std::uint32_t mostCommands = 0;
  std::uint32_t mostShapes = 0;
  std::size_t mostBytes = 0;
  while (!bytes.empty()) {
    const SvgReport before = renderer.Report();
    const std::size_t taken = renderer.Step(bytes);
    const SvgReport& after = renderer.Report();
    mostCommands = std::max(mostCommands, after.commands - before.commands);
    mostShapes = std::max(mostShapes, after.shapes - before.shapes);
    mostBytes = std::max(mostBytes, taken);
    // The number of commands limits the number of lines.
    ASSERT_LE(after.lines - before.lines, SvgRenderer::kMostCommandsPerStep * PathFlattener::kMostLinesPerArc);
    bytes.remove_prefix(taken);
    ++calls;
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_LE(mostCommands, SvgRenderer::kMostCommandsPerStep);
  EXPECT_GE(mostCommands, SvgRenderer::kCommandsPerStep);
  EXPECT_EQ(mostShapes, 1u);
  // A call consumes at most the tags that it handles and the path data that it
  // can hold.
  EXPECT_LT(mostBytes, SvgRenderer::kHeldPathData + 200);
  // The renderer needs about one call for every sixteen commands, one for every
  // shape, and one for every sixteen tokens of the tags that draw nothing.
  EXPECT_GT(calls, (4160 / 17) + 600 + (6000 / 16));
  EXPECT_EQ(renderer.Report().commands, 4001u + 161u + (300 * 16));
  EXPECT_EQ(renderer.Report().shapes, 602u);
}

TEST(SvgRender, ACallReadsNoMoreHeldPathDataThanItsBound) {
  // The path data is almost all white space, so only the limit on bytes can end
  // a call.
  const std::size_t size = 20000;
  const std::string file =
      Svg(40, 20, "<path d='M2 2h9v9" + std::string(size, ' ') + "h-9z' fill='#888' stroke='#000'/>");
  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  std::vector<std::uint8_t> kept(24576);
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.KeepDefinitionsIn(kept);
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  std::size_t callsOnHeld = 0;
  for (std::string_view bytes = file; !bytes.empty();) {
    const std::size_t taken = renderer.Step(bytes);
    callsOnHeld += taken == 0 ? 1 : 0;
    bytes.remove_prefix(taken);
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_EQ(renderer.Report().leftOut, 0u);
  EXPECT_EQ(renderer.Report().shapes, 1u);
  EXPECT_EQ(renderer.Report().strokes, 1u);
  // The renderer reads the data once for the fill and once for the stroke.
  EXPECT_GE(callsOnHeld, 2 * (size / SvgRenderer::kHeldPathData));
  EXPECT_LE(callsOnHeld, 2 * ((size / SvgRenderer::kHeldPathData) + 2));
}

TEST(SvgRender, ACallStrokesNoMoreThanItsBound) {
  // The file has strokes with round joins and caps on short and long outlines,
  // outlines that need more than the most dashes, and shapes with both a fill
  // and a stroke. A call must fill only one shape or stroke, and must pass at
  // most kMostLinesPerStep lines to the filler.
  std::string data = "M1 1";
  for (int i = 0; i < 3000; ++i) {
    data += i % 2 == 0 ? "l.01 .006" : "l.006 -.004";
  }
  const std::string body =
      "<g stroke='#000' stroke-linejoin='round' stroke-linecap='round' fill='none'><path d='" + data +
      "'/><path d='M0 0c10 20 30 -20 40 0' stroke-dasharray='.001'/>"
      "<path d='M0 5h40' stroke-dasharray='.01 .002 0 .003'/></g>"
      "<rect x='3' y='3' width='9' height='9' rx='2' stroke='#000' stroke-width='3'/>"
      "<circle cx='20' cy='10' r='8' fill='#888' stroke='#444' stroke-dasharray='1 1' stroke-linecap='square'/>";
  const std::string file = Svg(40, 20, body);
  std::vector<std::uint8_t> gray(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  Filler filler;
  ASSERT_TRUE(filler.Begin(gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  std::string_view bytes = file;
  std::uint64_t mostLines = 0;
  while (!bytes.empty()) {
    const SvgReport before = renderer.Report();
    bytes.remove_prefix(renderer.Step(bytes));
    const SvgReport& after = renderer.Report();
    EXPECT_LE((after.shapes - before.shapes) + (after.strokes - before.strokes), 1u);
    EXPECT_LE(after.commands - before.commands, SvgRenderer::kMostCommandsPerStep);
    mostLines = std::max<std::uint64_t>(mostLines, after.lines - before.lines);
  }
  EXPECT_EQ(renderer.Finish(), SvgStatus::kOk);
  EXPECT_LE(mostLines, SvgRenderer::kMostLinesPerStep);
  // An outline that needs too many dashes has a solid stroke from there on.
  EXPECT_EQ(renderer.Report().strokes, 5u);
  EXPECT_EQ(renderer.Report().shapes, 2u);
  EXPECT_EQ(renderer.Report().leftOut, Bits({SvgLeftOut::kStroke}));
}

// ---- Strokes ----

TEST(SvgRender, AStrokeGoesOverTheFillHalfInsideTheOutlineAndHalfOut) {
  const Drawing drawing =
      DrawBody("<rect x='2.5' y='2.5' width='8' height='8' fill='#808080' stroke='#000' stroke-width='1'/>");
  EXPECT_EQ(drawing.At(6, 6), 128);
  EXPECT_EQ(drawing.At(2, 6), 0);
  EXPECT_EQ(drawing.At(10, 6), 0);
  EXPECT_EQ(drawing.At(1, 6), kWhite);
  EXPECT_EQ(drawing.At(11, 6), kWhite);
  EXPECT_NEAR(drawing.Covered(), (81 - 49) + (49 * 127.0 / 255), 0.1);
  EXPECT_EQ(drawing.report.shapes, 1u);
  EXPECT_EQ(drawing.report.strokes, 1u);
  // The stroke's opacity and the shape's opacity multiply.
  const Drawing faint = DrawBody(
      "<rect x='2.5' y='2.5' width='8' height='8' fill='none' stroke='#000' stroke-opacity='.5' opacity='.5'/>");
  EXPECT_NEAR(faint.At(2, 6), 191, 1);
}

// Draws `body` at 40 by 20 in one strip, with a minimum stroke width of
// `thinnest` pixels.
Drawing DrawThinnest(std::string_view body, double thinnest) {
  Drawing drawing;
  drawing.width = 40;
  drawing.height = 20;
  drawing.gray.assign(std::size_t{40} * 20, kWhite);
  std::vector<std::int16_t> cells(Filler::CellsFor(40, 20));
  Filler filler;
  EXPECT_TRUE(filler.Begin(drawing.gray, 40, 0, cells));
  SvgRenderer renderer;
  renderer.SetThinnestStroke(static_cast<Fixed>(thinnest * kFixedOne));
  renderer.Begin(&filler, Pixels(40), Pixels(20));
  const std::string file = Svg(40, 20, body);
  std::string_view bytes = file;
  while (!bytes.empty()) {
    bytes.remove_prefix(renderer.Step(bytes));
  }
  drawing.status = renderer.Finish();
  drawing.report = renderer.Report();
  return drawing;
}

TEST(SvgRender, WidensAStrokeThinnerThanTheMinimumToTheMinimum) {
  const std::string_view hairline = "<line x1='4' y1='10.5' x2='36' y2='10.5' stroke='#000' stroke-width='.1'/>";
  // As written, the stroke is a tenth of a pixel wide and light gray.
  const Drawing asItIs = DrawThinnest(hairline, 0);
  EXPECT_NEAR(asItIs.Covered(), 3.2, 0.1);
  EXPECT_GT(asItIs.At(20, 10), 200);
  EXPECT_EQ(asItIs.report.widened, 0u);
  // The widened stroke is a pixel wide, and black where it covers a whole
  // pixel.
  const Drawing widened = DrawThinnest(hairline, 1);
  EXPECT_NEAR(widened.Covered(), 32, 0.1);
  EXPECT_EQ(widened.At(20, 10), 0);
  EXPECT_EQ(widened.report.strokes, 1u);
  EXPECT_EQ(widened.report.widened, 1u);
  // The renderer does not change a stroke of the minimum width or wider.
  const std::string_view wide = "<line x1='4' y1='10' x2='36' y2='10' stroke='#000' stroke-width='2'/>";
  EXPECT_EQ(DrawThinnest(wide, 1).gray, DrawThinnest(wide, 0).gray);
  EXPECT_EQ(DrawThinnest(wide, 1).report.widened, 0u);
  // The drawing's scale also counts: at a fifth of its size, a line of width 1
  // is a fifth of a pixel wide.
  const Drawing small =
      DrawThinnest("<g transform='scale(.2)'><line x1='20' y1='52.5' x2='180' y2='52.5' stroke='#000'/></g>", 1);
  // A matrix cannot hold a fifth exactly, so the width is slightly larger.
  EXPECT_NEAR(small.Covered(), 32, 0.2);
  EXPECT_EQ(small.report.widened, 1u);
}

TEST(SvgRender, ATurnDoesNotMakeAStrokeThinner) {
  // A rotation or a mirroring does not change a line's width, so the renderer
  // must not widen a line of 1 pixel.
  for (int degrees = 5; degrees < 360; degrees += 10) {
    for (const std::string_view mirror : {"", " scale(-1 1)"}) {
      const std::string turned = "<g transform='translate(20 10) rotate(" + std::to_string(degrees) + ")" +
                                 std::string(mirror) + "'><line x1='-8' x2='8' stroke='#000'/></g>";
      const Drawing drawing = DrawThinnest(turned, 1);
      EXPECT_EQ(drawing.report.widened, 0u) << turned;
      EXPECT_EQ(drawing.gray, DrawThinnest(turned, 0).gray) << turned;
    }
  }
  // The line is 16 pixels long and a tenth of a pixel wide, at 45 degrees.
  // Widened to exactly 1 pixel, it covers 16 pixels.
  const Drawing hairline = DrawThinnest(
      "<g transform='rotate(45 20 10)'><line x1='12' y1='10' x2='28' y2='10' stroke='#000' stroke-width='.1'/></g>", 1);
  EXPECT_NEAR(hairline.Covered(), 16, 0.1);
  EXPECT_EQ(hairline.report.widened, 1u);
  // This stroke is 1/4096 of a pixel under the minimum. Rounded to 1/4096, the
  // widened stroke has the same width, so the renderer must not count it as
  // widened.
  const std::string_view nearly =
      "<g transform='scale(3)'><line x1='2' y1='3' x2='10' y2='3' stroke='#000' stroke-width='.333251953125'/></g>";
  EXPECT_EQ(DrawThinnest(nearly, 1).report.widened, 0u);
  EXPECT_EQ(DrawThinnest(nearly, 1).gray, DrawThinnest(nearly, 0).gray);
  // At a fifth of its size and rotated, a line of width 1 needs a width of 5 to
  // cover 1 pixel.
  const Drawing small = DrawThinnest(
      "<g transform='translate(20 10) rotate(30) scale(.2)'><line x1='-40' x2='40' stroke='#000'/></g>", 1);
  EXPECT_NEAR(small.Covered(), 16, 0.2);
  EXPECT_EQ(small.report.widened, 1u);
}

TEST(SvgRender, WidensATurnedHairlineAtASmallScaleToOnePixel) {
  // At this scale, the determinant is only about two millionths. The line is
  // 16.8 pixels long, so it must cover that number of pixels at every angle.
  for (const int degrees : {0, 30, 45, 90, 135, 180}) {
    const std::string line = "<g transform='translate(20 10) rotate(" + std::to_string(degrees) +
                             ") scale(.0014)'><line x1='-6000' x2='6000' stroke='#000'/></g>";
    const Drawing drawing = DrawThinnest(line, 1);
    EXPECT_EQ(drawing.report.widened, 1u) << degrees;
    EXPECT_NEAR(drawing.Covered(), 16.8, 0.2) << degrees;
  }
}

TEST(SvgRender, WidensAStrokeToTheMinimumWhereItsMatrixScalesLeast) {
  // The matrix scales x by 4. The horizontal line is a tenth of a pixel wide,
  // and the renderer widens it to 1 unit, which is 1 pixel. It also widens the
  // vertical line to 1 unit, which is 4 pixels.
  const Drawing drawing = DrawThinnest(
      "<g transform='scale(4 1)'><line x1='1' y1='5.5' x2='9' y2='5.5' stroke='#000' stroke-width='.1'/>"
      "<line x1='2' y1='8' x2='2' y2='16' stroke='#000' stroke-width='.1'/></g>",
      1);
  EXPECT_NEAR(drawing.Covered(), 32 + 32, 0.1);
  EXPECT_EQ(drawing.report.widened, 2u);
}

TEST(SvgRender, MeasuresAStrokesWidthInItsShapesOwnUnits) {
  // The matrix scales x by 4, so the vertical line is four times as wide as the
  // horizontal line.
  const Drawing drawing = DrawBody(
      "<g transform='scale(4 1)'><line x1='0.5' y1='5.5' x2='4.5' y2='5.5' stroke='#000'/>"
      "<line x1='2' y1='8' x2='2' y2='16' stroke='#000'/></g>");
  EXPECT_NEAR(drawing.Covered(), 16 + 32, 0.1);
  EXPECT_EQ(drawing.At(6, 12), 0);
  EXPECT_EQ(drawing.At(9, 12), 0);
  EXPECT_EQ(drawing.At(10, 12), kWhite);
  // The percentage refers to the diagonal divided by the square root of two,
  // which is 31.6 here.
  const Drawing wide = DrawBody("<line x1='10' y1='10' x2='30' y2='10' stroke='#000' stroke-width='10%'/>");
  EXPECT_NEAR(wide.Covered(), 20 * 3.162, 0.5);
}

TEST(SvgRender, StrokesLongPathDataAsItArrivesIfItHasAStrokeAndNoFill) {
  std::string data = "M2 10";
  for (int step = 0; step < 600; ++step) {
    data += "h.06";
  }
  ASSERT_GT(data.size(), 4 * SvgRenderer::kHeldPathData);
  const std::string file =
      Svg(40, 20, "<path fill='none' stroke='#000' stroke-width='2' stroke-linecap='square' d='" + data + "'/>");
  const Drawing drawing = Draw(file, 40, 20, 0, SIZE_MAX, 0);
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.strokes, 1u);
  // The stroke is 36 long and 2 wide, with square caps from 1 to 39.
  EXPECT_NEAR(drawing.Covered(), 38 * 2, 1);
  for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{511}}) {
    for (const std::size_t definitions : {std::size_t{0}, std::size_t{1500}, std::size_t{8192}}) {
      EXPECT_EQ(Draw(file, 40, 20, 3, piece, definitions).gray, drawing.gray) << piece << " " << definitions;
    }
  }
}

TEST(SvgRender, StylesLongPathDataFromTheSheetBeforeItDrawsTheData) {
  std::string data = "M2 10";
  for (int step = 0; step < 600; ++step) {
    data += "h.06";
  }
  ASSERT_GT(data.size(), 4 * SvgRenderer::kHeldPathData);
  const Drawing written =
      DrawBody("<path fill='none' stroke='#000' stroke-width='2' stroke-linecap='square' d='" + data + "'/>");
  ASSERT_NEAR(written.Covered(), 38 * 2, 1);
  // The rule selects a class that comes before the data, or the element's name.
  // In the third case, it also overrides attributes that come after the data.
  const std::string_view rule = "{fill:none;stroke:#000;stroke-width:2;stroke-linecap:square}</style>";
  for (const std::string_view styled :
       {"<style>.line RULE<path class='line' d='DATA'/>", "<style>path RULE<path d='DATA'/>",
        "<style>.line RULE<path class='other line' d='DATA' stroke-width='5' fill='#888'/>"}) {
    std::string body(styled);
    body.replace(body.find("RULE"), 4, rule);
    body.replace(body.find("DATA"), 4, data);
    const Drawing drawing = DrawBody(body);
    EXPECT_EQ(drawing.report.leftOut, 0u) << styled;
    EXPECT_EQ(drawing.report.strokes, 1u) << styled;
    EXPECT_EQ(drawing.report.shapes, 0u) << styled;
    EXPECT_EQ(drawing.gray, written.gray) << styled;
    // The result must be the same for other strips and pieces, and with memory
    // for the rule but not for the data. Draw() checks the number of searches.
    const std::string file = Svg(40, 20, body);
    for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{511}}) {
      EXPECT_EQ(Draw(file, 40, 20, 3, piece).gray, written.gray) << styled << piece;
      const Drawing arriving = Draw(file, 40, 20, 3, piece, 256);
      EXPECT_EQ(arriving.gray, written.gray) << styled << piece;
      EXPECT_EQ(arriving.report.leftOut, 0u) << styled << piece;
    }
  }
  // If the class comes after data that the renderer cannot hold, the renderer
  // has already begun to fill the outline, so it reports the missing stroke.
  // The memory has room for the rule but not for the data.
  std::string late = "<style>.line RULE<path d='DATA' class='line'/>";
  late.replace(late.find("RULE"), 4, rule);
  late.replace(late.find("DATA"), 4, data);
  EXPECT_EQ(DrawBody(late).gray, written.gray);
  const Drawing drawing = Draw(Svg(40, 20, late), 40, 20, 0, SIZE_MAX, 256);
  EXPECT_EQ(drawing.report.rules, 1u);
  EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kStroke}));
  EXPECT_EQ(drawing.Covered(), 0.0);
}

TEST(SvgRender, FillsOrStrokesPathDataThatItCannotHoldAndReportsWhatItDoesNotDraw) {
  std::string data = "M2 2";
  for (int step = 0; step < 300; ++step) {
    data += "l.1 .05";
  }
  data += "V18H2Z";
  const auto draw = [&data](std::string_view body) {
    return Draw(Svg(40, 20, WithData(body, data)), 40, 20, 0, SIZE_MAX, 256);
  };
  // With both a fill and a stroke, the renderer draws the fill.
  const Drawing both = draw("<path stroke='#000' d='DATA'/>");
  EXPECT_EQ(both.report.leftOut, Bits({SvgLeftOut::kStroke}));
  EXPECT_EQ(both.report.shapes, 1u);
  EXPECT_EQ(both.report.strokes, 0u);
  // The renderer leaves out a stroke that the tag or the sheet sets or changes
  // after the start of the data.
  for (const std::string_view late :
       {"<path fill='none' stroke='#000' d='DATA' stroke-width='3'/>",
        "<style>.wide { stroke-width: 3 }</style><path fill='none' stroke='#000' d='DATA' class='wide'/>",
        "<path fill='none' d='DATA' stroke='#000'/>"}) {
    const Drawing drawing = draw(late);
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kStroke})) << late;
    EXPECT_EQ(drawing.report.strokes, 0u) << late;
    EXPECT_EQ(drawing.Covered(), 0.0) << late;
  }
  // It also leaves out a fill that comes after the start of an outline that it
  // strokes.
  const Drawing lateFill = draw("<path stroke='#000' fill='none' d='DATA' style='fill:#000'/>");
  EXPECT_EQ(lateFill.report.leftOut, Bits({SvgLeftOut::kStroke}));
  EXPECT_EQ(lateFill.report.shapes, 0u);
  EXPECT_EQ(lateFill.report.strokes, 1u);
}

TEST(SvgRender, ReadsHeldPathDataOnceForTheFillAndAgainForTheStroke) {
  const std::string data = "M4 4C10 0 20 20 30 4V16H4Z";
  const Drawing drawing =
      DrawBody("<path d='" + data + "' fill='#ccc' stroke='#000' stroke-width='2' stroke-dasharray='3 1'/>");
  EXPECT_EQ(drawing.report.leftOut, 0u);
  EXPECT_EQ(drawing.report.shapes, 1u);
  EXPECT_EQ(drawing.report.strokes, 1u);
  EXPECT_EQ(drawing.report.commands, 2u * 5);
  const std::string file =
      Svg(40, 20, "<path d='" + data + "' fill='#ccc' stroke='#000' stroke-width='2' stroke-dasharray='3 1'/>");
  for (const std::size_t rows : {std::size_t{1}, std::size_t{6}}) {
    EXPECT_EQ(Draw(file, 40, 20, rows, 9).gray, drawing.gray) << rows;
  }
}

TEST(SvgRender, ReadsEveryStrokeProperty) {
  // Each property is an attribute, in `style`, in a rule, or inherited from a
  // group.
  const char* const ways[] = {
      "<path d='M10 4h20v12' fill='none' stroke='#000' stroke-width='2' stroke-linejoin='bevel' "
      "stroke-linecap='square' stroke-miterlimit='2' stroke-dasharray='4,2' stroke-dashoffset='1' "
      "stroke-opacity='1'/>",
      "<path d='M10 4h20v12' style='fill:none;stroke:#000;stroke-width:2;stroke-linejoin:bevel;"
      "stroke-linecap:square;stroke-miterlimit:2;stroke-dasharray:4 2;stroke-dashoffset:1'/>",
      "<style>path { fill: none; stroke: #000; stroke-width: 2; stroke-linejoin: bevel; stroke-linecap: square; "
      "stroke-miterlimit: 2; stroke-dasharray: 4 2; stroke-dashoffset: 1 }</style><path d='M10 4h20v12'/>",
      "<g fill='none' stroke='#000' stroke-width='2' stroke-linejoin='bevel' stroke-linecap='square' "
      "stroke-miterlimit='2' stroke-dasharray='4 2' stroke-dashoffset='1'><path d='M10 4h20v12' "
      "stroke-dasharray='inherit' stroke-linejoin='inherit'/></g>"};
  const Drawing first = DrawBody(ways[0]);
  EXPECT_EQ(first.report.leftOut, 0u);
  EXPECT_EQ(first.report.strokes, 1u);
  for (const char* const way : ways) {
    const Drawing drawing = DrawBody(way);
    EXPECT_EQ(drawing.gray, first.gray) << way;
    EXPECT_EQ(drawing.report.leftOut, 0u) << way;
  }
  // The renderer ignores a value that is not valid, and reports it.
  for (const std::string_view bad :
       {"stroke-width='-1'", "stroke-linejoin='pointed'", "stroke-linecap='flat'", "stroke-miterlimit='0.5'",
        "stroke-dasharray='4,,2'", "stroke-dasharray='1 2 3 4 5 6 7 8 9'", "stroke-dasharray='4 -2'",
        "stroke-dashoffset='far'", "stroke-opacity='lots'"}) {
    const Drawing drawing = DrawBody("<path d='M10 4h20v12' fill='none' stroke='#000' " + std::string(bad) + "/>");
    EXPECT_EQ(drawing.report.leftOut, Bits({SvgLeftOut::kBadValue})) << bad;
    EXPECT_EQ(drawing.report.strokes, 1u) << bad;
  }
}

// ---- Anything at all ----

TEST(SvgRender, EndsInAStatusForAnyBytes) {
  // The files are random combinations of SVG fragments, of bytes that the tag
  // reader treats specially, and of random bytes.
  std::mt19937 random = Repeatable(41);
  const std::string_view parts[] = {
      "<defs><rect id='a' width='9' height='6'/><g id='b'><circle r='5'/><use href='#a' x='3'/></g></defs>",
      "<defs><path id='c' d='M0 0h9l-4 7z'/><g id='d'><use href='#d'/><use href='#c'/></g></defs>",
      "<use href='#a' x='12' y='4'/>",
      "<use xlink:href='#b' transform='translate(20 10)'/>",
      "<use href='#c' fill='#777'/>",
      "<use href='#d'/>",
      "<use href='#a'",
      "/>",
      "/>",
      "<rect width='10' height='8'",
      "<rect x='5' y='5' width='20' height='9' rx='3'",
      "<circle cx='9' cy='9' r='7'",
      "<ellipse cx='20' cy='10' rx='15' ry='6'",
      "<path d='M3 3h20v10z'",
      "<path d='M1 1c5 9 20-9 30 9v8h-30z'",
      "<polygon points='2,2 30,4 12,18'",
      "<polyline points='5 5 35 5 20 15'",
      "<g>",
      "<g transform='translate(3 4)'>",
      "<g fill='#888' opacity='.5'>",
      "<svg x='4' y='4' width='20' height='10' viewBox='0 0 2 1'>",
      " fill='#444'",
      " transform='rotate(10)'",
      " style='fill:#999;fill-rule:evenodd'",
      " fill-opacity='.5'",
      "/>",
      "/>",
      "/>",
      "</g>",
      "<svg",
      "<g",
      "<path",
      "<rect",
      "<circle",
      "<ellipse",
      "<polygon",
      "<polyline",
      "<line",
      "<use",
      "<text",
      "<style",
      "<defs",
      "<defs>",
      "</defs>",
      "<symbol",
      " id='",
      " id='a'",
      " href='#",
      " href='#a'",
      " overflow='visible'",
      "a",
      "<svg:g",
      "</g>",
      "</svg>",
      "</path>",
      ">",
      "/>",
      " d='",
      " d=\"",
      " points='",
      " transform='",
      " style='",
      " fill='",
      " viewBox='",
      " width='",
      " height='",
      " x='",
      " rx='",
      " r='",
      " opacity='",
      " stroke='",
      " preserveAspectRatio='",
      "'",
      "\"",
      "M0 0",
      "h10v10",
      "L5 5 9 1",
      "a5 5 0 1 1 3 3",
      "c1 2 3 4 5 6",
      "z",
      "99999999999",
      "-",
      ".",
      "e",
      "1 2 3 4",
      "0 0 40 20",
      "translate(3 4)",
      "scale(2)",
      "rotate(30)",
      "matrix(1 0 0 1 0 0)",
      "#888",
      "none",
      "url(#a)",
      "fill:red;",
      "opacity:.5",
      "50%",
      "10",
      "&amp;",
      "&#32;",
      "&x;",
      "<!--",
      "-->",
      "<![CDATA[",
      "]]>",
      "<?",
      "?>",
      "<!DOCTYPE",
      " ",
      "\n",
      ";",
      ":",
      "(",
      ")",
      ",",
      "xMidYMid",
      "slice",
      "evenodd",
  };
  std::size_t drew = 0;
  std::size_t failed = 0;
  std::size_t used = 0;
  for (int i = 0; i < 6000; ++i) {
    std::string file = (i % 3 == 0) ? "" : "<svg width='40' height='20'>";
    // A quarter of the files begin with definitions.
    if (i % 4 == 1) {
      file += parts[0];
      file += parts[1];
    }
    const std::size_t count = random() % 40;
    for (std::size_t part = 0; part < count; ++part) {
      // The first twenty-nine parts make up shapes, groups, definitions, and
      // uses. The test chooses them more often than the rest, so that files
      // often draw something before an error.
      const auto kind = random() % 12;
      if (kind == 0) {
        file += static_cast<char>(random() % 256);
      } else if (kind < 8) {
        file += parts[random() % 29];
      } else {
        file += parts[random() % std::size(parts)];
      }
    }
    const std::size_t piece = (i % 2 == 0) ? SIZE_MAX : 1 + (random() % 9);
    const Drawing drawing = Draw(file, 40, 20, (i % 5 == 0) ? 6 : 0, piece);
    drew += drawing.report.shapes > 0 ? 1 : 0;
    failed += drawing.status == SvgStatus::kOk ? 0 : 1;
    // Every call consumes a byte, processes held data, or reads kept
    // definitions, so no input makes the renderer loop.
    ASSERT_LT(drawing.calls, (4 * (file.size() + drawing.report.reused + 600)) * ((i % 5 == 0) ? 4 : 1)) << i;
    const Drawing whole = Draw(file, 40, 20);
    ASSERT_EQ(drawing.gray, whole.gray) << i << ": " << file;
    ASSERT_EQ(drawing.status, whole.status) << i << ": " << file;
    ASSERT_EQ(drawing.report.leftOut, whole.report.leftOut) << i << ": " << file;
    ASSERT_EQ(drawing.report.kept, whole.report.kept) << i << ": " << file;
    ASSERT_EQ(drawing.report.reused, whole.report.reused) << i << ": " << file;
    used += drawing.report.reused > 0 ? 1 : 0;
  }
  EXPECT_GT(used, 250u) << used;
  EXPECT_GT(drew, 300u) << drew;
  EXPECT_GT(failed, 3000u) << failed;
  EXPECT_LT(failed, 6000u);
}

}  // namespace
