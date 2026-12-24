#include "draw/drawing_maker.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "draw/dither.h"
#include "draw/fill.h"
#include "draw/row_sink.h"
#include "draw/spool.h"
#include "draw/svg_render.h"

namespace {

using bn::draw::DrawingMaker;
using bn::draw::DrawingMakeStatus;
using bn::draw::Filler;
using bn::draw::Fixed;
using bn::draw::kFixedOne;
using bn::draw::SvgRenderer;
using bn::draw::SvgStatus;
using Bytes = std::vector<std::uint8_t>;

// Definitions, a style sheet, a gradient, strokes and a curve.
constexpr std::string_view kDrawing =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 60 40'><style>.hill { fill: #555 }</style>"
    "<defs><path id='leaf' d='M0 0c4-4 8-4 12 0c-4 4-8 4-12 0z'/></defs>"
    "<linearGradient id='dusk' x2='0' y2='1'><stop offset='0' stop-color='#222'/><stop offset='1' stop-color='#ddd'/>"
    "</linearGradient><rect width='60' height='30' fill='url(#dusk)'/>"
    "<path class='hill' d='M0 40c10-14 22-14 32-4s18-10 28-6v10z'/><use href='#leaf' x='20' y='12'/>"
    "<use href='#leaf' x='40' y='33' fill='#fff'/><path d='M2 38L58 2' stroke='#000' stroke-width='.1'/></svg>";

// A source that returns a few bytes at a time, and fails at its end if `fails`.
class Source final : public bn::core::ByteSource {
 public:
  explicit Source(std::string_view text, bool failsAtEnd = false)
      : bytes(text.begin(), text.end()), fails(failsAtEnd) {}
  std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    const std::size_t count = std::min({dst.size(), bytes.size() - at, std::size_t{700}});
    if (count == 0 && !dst.empty()) {
      ended = !fails;
      return fails ? kError : 0;
    }
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), count, dst.begin());
    at += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  Bytes bytes;
  bool fails;
  std::size_t at = 0;
  bool ended = false;
};

class Store final : public bn::draw::SpoolStore {
 public:
  bool Append(std::span<const std::uint8_t> more) noexcept override {
    if (bytes.size() >= failAppendAt) {
      return false;
    }
    bytes.insert(bytes.end(), more.begin(), more.end());
    return true;
  }
  bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> out) noexcept override {
    if (failReads || offset + out.size() > bytes.size()) {
      return false;
    }
    std::copy_n(bytes.begin() + offset, out.size(), out.begin());
    return true;
  }

  Bytes bytes;
  std::size_t failAppendAt = SIZE_MAX;
  bool failReads = false;
};

class Rows final : public bn::draw::RowSink {
 public:
  explicit Rows(const Source& from) : source(from) {}
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    EXPECT_EQ(y, count);
    EXPECT_TRUE(source.ended) << "a row came before the source's end";
    ++count;
    pixels.insert(pixels.end(), gray.begin(), gray.end());
  }

  const Source& source;
  std::uint32_t count = 0;
  Bytes pixels;
};

struct Fixture {
  // Memory for a page `pageWidth` pixels wide.
  explicit Fixture(std::uint16_t pageWidth, std::size_t inputBytes = 512)
      : rows(std::max<std::size_t>(DrawingMaker::RowBytesFor(pageWidth), 16384)),
        input(inputBytes),
        errors(bn::draw::Ditherer::ErrorsFor(pageWidth)),
        maker(std::make_unique<DrawingMaker>(
            DrawingMaker::Memory{
                .window = window, .rows = rows, .input = input, .afterSource = afterSource, .errors = errors},
            nullptr)) {}

  // Runs the maker to its end, checking that no step outputs more than a row.
  void Run(const Rows& made) const {
    bool more = true;
    while (more) {
      const std::uint32_t before = made.count;
      more = maker->Step();
      ASSERT_LE(made.count - before, 1U);
    }
    EXPECT_EQ(maker->RowsMade(), made.count);
  }

  Bytes window = Bytes(DrawingMaker::kWindowBytes);
  Bytes afterSource = Bytes(DrawingMaker::kWindowBytes);
  Bytes rows;
  Bytes input;
  std::vector<std::int16_t> errors;
  std::unique_ptr<DrawingMaker> maker;
};

// The drawing rendered in one strip as high as the picture, and dithered.
Bytes Expected(std::string_view file, std::uint32_t width, std::uint32_t height, std::uint32_t levels) {
  Bytes gray(std::size_t{width} * height, 255);
  std::vector<std::int16_t> cells(Filler::CellsFor(width, height));
  Bytes kept(DrawingMaker::kDefinitionBytes);
  Filler filler;
  EXPECT_TRUE(filler.Begin(gray, width, 0, cells));
  const auto renderer = std::make_unique<SvgRenderer>();
  renderer->KeepDefinitionsIn(kept);
  renderer->SetThinnestStroke(kFixedOne);
  renderer->Begin(&filler, static_cast<Fixed>(width) * kFixedOne, static_cast<Fixed>(height) * kFixedOne);
  while (!file.empty() || renderer->Pending()) {
    file.remove_prefix(renderer->Step(file));
  }
  static_cast<void>(renderer->Finish());
  std::vector<std::int16_t> errors(bn::draw::Ditherer::ErrorsFor(width));
  bn::draw::Ditherer ditherer;
  EXPECT_TRUE(ditherer.Begin(width, levels, errors));
  for (std::uint32_t y = 0; y < height; ++y) {
    EXPECT_TRUE(ditherer.Row(std::span(gray).subspan(std::size_t{y} * width, width)));
  }
  return gray;
}

TEST(DrawingMaker, MakesADrawingAsTheRendererDrawsItInOneStrip) {
  const struct {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t levels;
    std::size_t input;
    bool stored;
  } cases[] = {
      {1, 1, 4, 512, false},   {30, 20, 4, 512, false},   {60, 40, 2, 1, false},    {120, 64, 4, 512, false},
      {128, 64, 4, 512, true}, {8, 200, 4, 512, false},   {8, 1000, 4, 512, true},  {480, 33, 4, 512, true},
      {480, 34, 4, 100, true}, {480, 320, 4, 3840, true}, {480, 800, 2, 512, true}, {300, 200, 16, 512, true},
      {77, 611, 4, 512, true},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(std::to_string(test.width) + " by " + std::to_string(test.height));
    const Fixture fixture(480, test.input);
    Source source(kDrawing);
    Store store;
    Rows made(source);
    EXPECT_EQ(fixture.maker->NeedsStore(test.width, test.height), test.stored);
    ASSERT_TRUE(
        fixture.maker->Make(source, test.width, test.height, test.levels, made, test.stored ? &store : nullptr));
    fixture.Run(made);
    EXPECT_TRUE(fixture.maker->Finished());
    EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kOk);
    EXPECT_EQ(fixture.maker->FileStatus(), SvgStatus::kOk);
    EXPECT_EQ(fixture.maker->Report().strokes, 1U);
    EXPECT_EQ(made.count, test.height);
    EXPECT_EQ(made.pixels, Expected(kDrawing, test.width, test.height, test.levels));
    EXPECT_EQ(store.bytes.empty(), !test.stored);
  }
}

TEST(DrawingMaker, PausesCurvesDashesAndBandWritesWithoutChangingThePicture) {
  const Fixture fixture(480, 7);
  for (const std::string_view shape :
       {"<rect width='480' height='800'/>",
        "<path d='M0 0L480 800' stroke='black' stroke-linecap='round' stroke-dasharray='.1 .1'/>",
        ("<path fill='none' stroke='#444' stroke-width='4' stroke-dasharray='7 0 3' stroke-linecap='round' "
         "d='M0 0Q240 20 400 22L400 720C250 800 100 800 60 700A60 80 30 1 1 40 190Z'/>"),
        "<rect width='460' height='780' rx='45' stroke='#777' stroke-dasharray='5 4'/>",
        "<circle cx='240' cy='400' r='200' fill='#ccc' stroke='#222' stroke-width='30'/>"}) {
    SCOPED_TRACE(shape);
    const std::string file = std::string("<svg xmlns='http://www.w3.org/2000/svg' width='480' height='800'>") +
                             std::string(shape) + "</svg>";
    Source source(file);
    Store store;
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, 480, 800, 4, made, &store));
    bool more = true;
    while (more) {
      const auto before = store.bytes.size();
      more = fixture.maker->Step();
      ASSERT_LE(store.bytes.size() - before, DrawingMaker::kChunksPerStep * bn::draw::SpoolWriter::kChunkBytes);
    }
    ASSERT_TRUE(fixture.maker->Finished());
    EXPECT_GT(store.bytes.size(), DrawingMaker::kChunksPerStep * bn::draw::SpoolWriter::kChunkBytes);
    EXPECT_EQ(made.pixels, Expected(file, 480, 800, 4));
  }
}

TEST(DrawingMaker, MakesOneDrawingAfterAnotherInTheSameMemory) {
  const Fixture fixture(480);
  for (const std::uint32_t height : {320U, 40U, 200U}) {
    Source source(kDrawing);
    Store store;
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, 60, height, 4, made, &store));
    fixture.Run(made);
    EXPECT_EQ(made.pixels, Expected(kDrawing, 60, height, 4)) << height;
  }
}

TEST(DrawingMaker, HasRoomForADrawingAsLargeAsThePageOfEachDevice) {
  constexpr std::array<std::array<std::uint16_t, 2>, 5> kPages = {
      {{480, 800}, {528, 792}, {540, 960}, {552, 768}, {684, 1216}}};
  for (const auto& [width, height] : kPages) {
    const Fixture fixture(width);
    Source source(kDrawing);
    Store store;
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, width, height, 4, made, &store)) << width;
    fixture.Run(made);
    EXPECT_EQ(made.count, height) << width;
  }
}

TEST(DrawingMaker, RecordsAPictureThatLeavesNoRoomForTheDefinitions) {
  // The rows of the widest page have room for the cells of all of these, but
  // the first memory has room for the grays of 8,192 pixels alone.
  const Fixture fixture(684);
  for (const std::uint32_t height : {68U, 69U, 100U}) {
    Source source(kDrawing);
    Store store;
    Rows made(source);
    EXPECT_EQ(fixture.maker->NeedsStore(120, height), height > 68) << height;
    ASSERT_TRUE(fixture.maker->Make(source, 120, height, 4, made, &store));
    fixture.Run(made);
    EXPECT_EQ(made.pixels, Expected(kDrawing, 120, height, 4)) << height;
  }
}

TEST(DrawingMaker, OutputsNoRowOfAFileWhoseSourceFailsAtItsEnd) {
  for (const std::uint32_t height : {40U, 400U}) {
    const Fixture fixture(480);
    Source source(kDrawing, true);
    Store store;
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, 60, height, 4, made, &store));
    fixture.Run(made);
    EXPECT_EQ(made.count, 0U);
    EXPECT_FALSE(fixture.maker->Finished());
    EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kSourceFailed);
  }
}

TEST(DrawingMaker, DrawsAFileWithAnErrorAsFarAsTheError) {
  const std::string start =
      "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20'><rect width='9' height='9'/>";
  for (const auto& [file, status] :
       {std::pair{start, SvgStatus::kTruncated}, std::pair{start + "<rect <", SvgStatus::kMalformed}}) {
    const Fixture fixture(480);
    Source source(file);
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, 20, 20, 2, made, nullptr));
    fixture.Run(made);
    EXPECT_TRUE(fixture.maker->Finished());
    EXPECT_EQ(fixture.maker->FileStatus(), status);
    ASSERT_EQ(made.pixels.size(), 400U);
    EXPECT_EQ(made.pixels[0], 0);
    EXPECT_EQ(made.pixels[399], 255);
  }
}

TEST(DrawingMaker, DrawsTheLastShapeOfAFileThatEndsRightAfterItsTag) {
  // The renderer has the shape's outline still to read, and then its stroke to
  // draw, or an element that a `use` draws, when the source ends.
  constexpr std::string_view kFiles[] = {
      "<svg xmlns='http://www.w3.org/2000/svg' width='40' height='24'>"
      "<path d='M8 4h24v16h-24z' fill='#000' stroke='#000' stroke-width='8'/>",
      "<svg xmlns='http://www.w3.org/2000/svg' width='40' height='24'>"
      "<defs><path id='a' d='M8 4h24v16h-24z' fill='#000' stroke='#000' stroke-width='8'/></defs><use href='#a'/>",
  };
  for (const std::string_view file : kFiles) {
    for (const std::uint32_t scale : {1U, 10U}) {
      for (const std::size_t input : {std::size_t{1}, std::size_t{512}}) {
        SCOPED_TRACE(std::to_string(scale) + " times its size, in pieces of " + std::to_string(input));
        const Fixture fixture(480, input);
        Source source(file);
        Store store;
        Rows made(source);
        ASSERT_TRUE(fixture.maker->Make(source, 40 * scale, 24 * scale, 2, made, &store));
        fixture.Run(made);
        EXPECT_TRUE(fixture.maker->Finished());
        EXPECT_EQ(fixture.maker->FileStatus(), SvgStatus::kTruncated);
        EXPECT_EQ(fixture.maker->Report().shapes, 1U);
        EXPECT_EQ(fixture.maker->Report().strokes, 1U);
        // The stroke reaches 4 units past the outline on each side.
        constexpr std::ptrdiff_t kInk = 768;  // 32 by 24.
        EXPECT_EQ(std::count(made.pixels.begin(), made.pixels.end(), 0), kInk * scale * scale);
        EXPECT_EQ(made.pixels, Expected(file, 40 * scale, 24 * scale, 2));
      }
    }
  }
}

TEST(DrawingMaker, OutputsNoRowOfAFileThatIsNotAnSvg) {
  for (const std::string_view file : {"", "<html></html>", "words"}) {
    const Fixture fixture(480);
    Source source(file);
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, 20, 20, 4, made, nullptr));
    fixture.Run(made);
    EXPECT_EQ(made.count, 0U) << file;
    EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kNotSvg) << file;
  }
}

TEST(DrawingMaker, StopsWhenItsStoreFails) {
  for (const bool reads : {false, true}) {
    const Fixture fixture(480);
    Source source(kDrawing);
    Store store;
    store.failReads = reads;
    store.failAppendAt = reads ? SIZE_MAX : 512;
    Rows made(source);
    ASSERT_TRUE(fixture.maker->Make(source, 480, 320, 4, made, &store));
    fixture.Run(made);
    EXPECT_EQ(made.count, 0U);
    EXPECT_FALSE(fixture.maker->Finished());
    EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kStoreFailed);
  }
}

TEST(DrawingMaker, StopsReadingADrawingWhoseRecordingIsTooLarge) {
  // Each line crosses every band.
  std::string file = "<svg xmlns='http://www.w3.org/2000/svg' width='480' height='800'><path d='M0 0";
  for (int i = 0; i < 40000; ++i) {
    file += i % 2 == 0 ? "L9 800" : "L400 0";
  }
  file += "'/></svg>";
  const Fixture fixture(480);
  Source source(file);
  Store store;
  Rows made(source);
  ASSERT_TRUE(fixture.maker->Make(source, 480, 800, 4, made, &store));
  fixture.Run(made);
  EXPECT_EQ(made.count, 0U);
  EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kTooLarge);
  EXPECT_LE(store.bytes.size(), DrawingMaker::kMostRecorded);
  EXPECT_LT(source.at, source.bytes.size());
}

TEST(DrawingMaker, StopsReadingADrawingOfTooManyLines) {
  // Strokes along arcs of a circle thousands of times as large as the picture,
  // each of tens of thousands of lines. They run above the picture, so there is
  // nothing to record, and no limit on the recording ends them.
  std::string file =
      "<svg xmlns='http://www.w3.org/2000/svg' width='480' height='800'><path fill='none' stroke='#000' d='M0 -50";
  for (int i = 0; i < 2000; ++i) {
    file += "a99999 99999 0 1 1 1 0";
  }
  file += "'/></svg>";
  const Fixture fixture(480);
  Source source(file);
  Store store;
  Rows made(source);
  ASSERT_TRUE(fixture.maker->Make(source, 480, 800, 4, made, &store));
  fixture.Run(made);
  EXPECT_EQ(made.count, 0U);
  EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kTooLarge);
  EXPECT_TRUE(store.bytes.empty());
  EXPECT_GE(fixture.maker->Report().lines, DrawingMaker::kMostLines);
  EXPECT_LT(fixture.maker->Report().lines, DrawingMaker::kMostLines + 1000);
  EXPECT_LT(source.at, source.bytes.size());
}

TEST(DrawingMaker, RejectsAPictureThatItCannotMake) {
  const Fixture fixture(480);
  Source source(kDrawing);
  Store store;
  Rows made(source);
  EXPECT_EQ(fixture.maker->Status(), DrawingMakeStatus::kNotBegun);
  EXPECT_FALSE(fixture.maker->Step());
  const struct {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t levels;
    bool stored;
    DrawingMakeStatus status;
  } cases[] = {
      {0, 10, 4, true, DrawingMakeStatus::kBadSize},       {10, 0, 4, true, DrawingMakeStatus::kBadSize},
      {481, 10, 4, true, DrawingMakeStatus::kBadSize},     {10, 10, 1, true, DrawingMakeStatus::kBadSize},
      {480, 800, 4, false, DrawingMakeStatus::kNoRoom},    {480, 4000, 4, true, DrawingMakeStatus::kNoRoom},
      {480, 100000, 4, true, DrawingMakeStatus::kBadSize},
  };
  for (const auto& test : cases) {
    EXPECT_FALSE(
        fixture.maker->Make(source, test.width, test.height, test.levels, made, test.stored ? &store : nullptr));
    EXPECT_EQ(fixture.maker->Status(), test.status) << test.width << " by " << test.height;
    EXPECT_FALSE(fixture.maker->Step());
  }
  EXPECT_EQ(source.at, 0U);
  EXPECT_EQ(made.count, 0U);
}

}  // namespace
