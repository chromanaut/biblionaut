#include "draw/picture_maker.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "draw/dither.h"
#include "draw/png.h"
#include "draw/scale.h"
#include "jpeg_builder.h"
#include "png_builder.h"
#include "trace_fakes.h"

namespace {

using bn::core::MemoryByteSource;
using bn::core::PictureKind;
using bn::draw::Ditherer;
using bn::draw::PictureMaker;
using bn::draw::PictureMakeStatus;
using bn::draw::PngReader;
using bn::draw::RowSink;
using bn::draw::Scaler;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kWidest = 64;
constexpr std::size_t kRoom = 4096;

// A maker and its memory, for pictures up to kWidest made.
struct Maker {
  explicit Maker(bn::core::Clock* clock = nullptr, std::size_t room = kRoom) : rows(room), maker(Memory(), clock) {}

  PictureMaker::Memory Memory() {
    return PictureMaker::Memory{
        .window = window, .rows = rows, .sums = sums, .scaled = scaled, .row = row, .errors = errors};
  }

  std::vector<std::uint8_t> window = std::vector<std::uint8_t>(PngReader::kWindowBytes);
  std::vector<std::uint8_t> rows;
  std::vector<std::uint32_t> sums = std::vector<std::uint32_t>(Scaler::SumsFor(kWidest));
  std::vector<std::uint8_t> scaled = std::vector<std::uint8_t>(kWidest);
  std::vector<std::uint8_t> row = std::vector<std::uint8_t>(kWidest);
  std::vector<std::int16_t> errors = std::vector<std::int16_t>(Ditherer::ErrorsFor(kWidest));
  PictureMaker maker;
};

// Keeps the rows it is given, and checks they come in order.
class Rows final : public RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    inOrder = inOrder && y == rows.size();
    rows.emplace_back(gray.begin(), gray.end());
    ++sinceStep;
  }
  std::vector<Bytes> rows;
  bool inOrder = true;
  std::size_t sinceStep = 0;
};

// An 8-bit gray PNG whose pixel at (x, y) is `gray(x, y)`.
template <typename Gray>
Bytes GrayPng(std::uint32_t width, std::uint32_t height, Gray gray) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      picture.rows.push_back(gray(x, y));
    }
  }
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

// Reads the header of `file`, then makes it `width` by `height` in
// `levels`: the status it ended with.
PictureMakeStatus Make(Maker& m, const Bytes& file, PictureKind kind, std::uint32_t width, std::uint32_t height,
                       std::uint32_t levels, Rows& rows) {
  MemoryByteSource header(file);
  m.maker.BeginHeader(header, kind);
  while (m.maker.Step()) {
  }
  if (m.maker.Status() != PictureMakeStatus::kOk) {
    return m.maker.Status();
  }
  MemoryByteSource source(file);
  if (!m.maker.Make(source, width, height, levels, rows)) {
    return m.maker.Status();
  }
  while (m.maker.Step()) {
  }
  return m.maker.Status();
}

TEST(PictureMaker, MakesAPictureOfLevelsItsOwnSizeAsItIs) {
  constexpr std::array<std::uint8_t, 4> kLevels = {0, 85, 170, 255};
  const Bytes file = GrayPng(12, 5, [&](std::uint32_t x, std::uint32_t y) { return kLevels[(x + y) % 4]; });
  Maker m;
  Rows rows;
  ASSERT_EQ(Make(m, file, PictureKind::kPng, 12, 5, 4, rows), PictureMakeStatus::kOk);
  EXPECT_TRUE(m.maker.Finished());
  EXPECT_EQ(m.maker.Width(), 12U);
  EXPECT_EQ(m.maker.Height(), 5U);
  EXPECT_STREQ(m.maker.KindName(), "gray");
  ASSERT_EQ(rows.rows.size(), 5U);
  EXPECT_TRUE(rows.inOrder);
  for (std::uint32_t y = 0; y < 5; ++y) {
    ASSERT_EQ(rows.rows[y].size(), 12U);
    for (std::uint32_t x = 0; x < 12; ++x) {
      EXPECT_EQ(rows.rows[y][x], kLevels[(x + y) % 4]) << x << "," << y;
    }
  }
}

TEST(PictureMaker, GivesWhatTheReaderTheScalerAndTheDithererGiveOneAfterAnother) {
  const Bytes file = GrayPng(
      40, 30, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>(((x * 37) + (y * 11)) % 256); });
  // The three by hand.
  class Dither final : public RowSink {
   public:
    explicit Dither(std::uint32_t width) : errors(Ditherer::ErrorsFor(width)) {
      EXPECT_TRUE(ditherer.Begin(width, 4, errors));
    }
    void Row(std::uint32_t /*y*/, std::span<const std::uint8_t> gray) noexcept override {
      Bytes row(gray.begin(), gray.end());
      EXPECT_TRUE(ditherer.Row(row));
      rows.push_back(row);
    }
    std::vector<std::int16_t> errors;
    Ditherer ditherer;
    std::vector<Bytes> rows;
  };
  for (const auto& [width, height] : {std::pair{40U, 30U}, std::pair{17U, 9U}, std::pair{64U, 50U}}) {
    std::vector<std::uint32_t> sums(Scaler::SumsFor(width));
    Bytes scaledRow(width);
    Scaler scaler(sums, scaledRow);
    Dither dither(width);
    ASSERT_EQ(scaler.Begin(40, 30, width, height, dither), bn::draw::ScaleStatus::kOk);
    class Feed final : public RowSink {
     public:
      explicit Feed(Scaler& s) : scaler(s) {}
      void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
        scaler.Row(y, gray);
        while (scaler.Step()) {
        }
      }
      Scaler& scaler;
    } feed(scaler);
    Bytes window(PngReader::kWindowBytes);
    Bytes readerRows(kRoom);
    PngReader reader(window, readerRows);
    MemoryByteSource source(file);
    ASSERT_EQ(reader.Read(source, &feed), bn::draw::PngStatus::kOk);

    Maker m;
    Rows rows;
    ASSERT_EQ(Make(m, file, PictureKind::kPng, width, height, 4, rows), PictureMakeStatus::kOk);
    EXPECT_TRUE(m.maker.Finished());
    EXPECT_EQ(rows.rows, dither.rows) << width << "x" << height;
  }
}

TEST(PictureMaker, ReadsAJpegAsSmallAsItCanAndStillBeAsLargeAsItIsMade) {
  bn::test::JpegPicture picture;
  picture.width = 64;
  picture.height = 48;
  picture.components = {bn::test::JpegComponent{1, 1, 1, 0}};
  picture.Make();
  for (auto& table : picture.steps) {
    table.fill(1);
  }
  const Bytes file = bn::test::JpegFile(picture);
  Maker m;
  Rows rows;
  ASSERT_EQ(Make(m, file, PictureKind::kJpeg, 16, 12, 2, rows), PictureMakeStatus::kOk);
  EXPECT_TRUE(m.maker.Finished());
  EXPECT_EQ(m.maker.Width(), 64U);
  EXPECT_EQ(m.maker.Height(), 48U);
  // A quarter of it is as large as it is made.
  EXPECT_EQ(m.maker.ReadWidth(), 16U);
  EXPECT_EQ(m.maker.ReadHeight(), 12U);
  ASSERT_EQ(rows.rows.size(), 12U);
  // A middle gray in two levels comes out as some of each.
  std::size_t black = 0;
  for (const Bytes& row : rows.rows) {
    ASSERT_EQ(row.size(), 16U);
    for (const std::uint8_t pixel : row) {
      ASSERT_TRUE(pixel == 0 || pixel == 255);
      black += pixel == 0 ? 1 : 0;
    }
  }
  EXPECT_GT(black, 16U * 12U / 4U);
  EXPECT_LT(black, 16U * 12U * 3U / 4U);
}

TEST(PictureMaker, RefusesAFileOfAKindItDoesNotRead) {
  const Bytes file = GrayPng(4, 4, [](std::uint32_t, std::uint32_t) { return std::uint8_t{0}; });
  for (const PictureKind kind : {PictureKind::kGif, PictureKind::kSvg, PictureKind::kOther}) {
    Maker m;
    MemoryByteSource source(file);
    m.maker.BeginHeader(source, kind);
    EXPECT_FALSE(m.maker.Step());
    EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kNotMade);
    Rows rows;
    EXPECT_FALSE(m.maker.Make(source, 4, 4, 2, rows));
    EXPECT_TRUE(rows.rows.empty());
  }
  EXPECT_STREQ(bn::draw::PictureMakeStatusName(PictureMakeStatus::kNotMade), "not made");
}

TEST(PictureMaker, SaysWhyAFileItCannotReadIsNotMade) {
  Maker m;
  Rows rows;
  const Bytes notPng = {'n', 'o', 't', ' ', 'a', ' ', 'p', 'n', 'g'};
  EXPECT_EQ(Make(m, notPng, PictureKind::kPng, 4, 4, 2, rows), PictureMakeStatus::kUnreadable);
  EXPECT_STREQ(m.maker.ReaderStatusName(), "not png");
  EXPECT_FALSE(m.maker.HeaderKnown());

  bn::test::PngFile interlaced;
  interlaced.Header(4, 4, 8, 0, 1);
  interlaced.End();
  EXPECT_EQ(Make(m, interlaced.Bytes(), PictureKind::kPng, 4, 4, 2, rows), PictureMakeStatus::kInterlaced);
  EXPECT_TRUE(rows.rows.empty());
}

TEST(PictureMaker, SaysAPictureCutShortWasNotMadeWhole) {
  Bytes file = GrayPng(20, 20, [](std::uint32_t x, std::uint32_t) { return static_cast<std::uint8_t>(x * 12); });
  file.resize(file.size() / 2);
  Maker m;
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 10, 10, 4, rows), PictureMakeStatus::kUnreadable);
  EXPECT_FALSE(m.maker.Finished());
  EXPECT_STREQ(m.maker.ReaderStatusName(), "truncated");
  EXPECT_LT(rows.rows.size(), 10U);
}

TEST(PictureMaker, RefusesAPictureWhoseRowsNeedMoreThanItsRoom) {
  const Bytes file = GrayPng(200, 4, [](std::uint32_t, std::uint32_t) { return std::uint8_t{9}; });
  Maker m(nullptr, 300);
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 20, 4, 2, rows), PictureMakeStatus::kNoRoom);
  EXPECT_TRUE(rows.rows.empty());
}

TEST(PictureMaker, RefusesASizeOfNothingOrWiderThanItsMemory) {
  const Bytes file = GrayPng(8, 8, [](std::uint32_t, std::uint32_t) { return std::uint8_t{9}; });
  Maker m;
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kPng, kWidest + 1, 8, 2, rows), PictureMakeStatus::kBadSize);
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 0, 8, 2, rows), PictureMakeStatus::kBadSize);
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 8, 0, 2, rows), PictureMakeStatus::kBadSize);
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 8, 8, 1, rows), PictureMakeStatus::kBadSize);
  EXPECT_TRUE(rows.rows.empty());
}

TEST(PictureMaker, RefusesToMakeAPictureWhoseHeaderIsNotKnown) {
  Maker m;
  Rows rows;
  const Bytes file = GrayPng(8, 8, [](std::uint32_t, std::uint32_t) { return std::uint8_t{9}; });
  MemoryByteSource source(file);
  EXPECT_FALSE(m.maker.Make(source, 8, 8, 2, rows));
  EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kNotBegun);
  EXPECT_FALSE(m.maker.Step());
}

TEST(PictureMaker, GivesOneRowAStepAtTheMostAndTakesNoMoreThanItsBound) {
  // Made much taller, so that each row read makes many.
  const Bytes file =
      GrayPng(30, 3, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>((x * 8) + (y * 60)); });
  class Counted final : public bn::core::ByteSource {
   public:
    explicit Counted(const Bytes& b) : source(b) {}
    std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
      const std::ptrdiff_t n = source.Read(dst);
      taken += n > 0 ? static_cast<std::size_t>(n) : 0;
      return n;
    }
    MemoryByteSource source;
    std::size_t taken = 0;
  };
  Maker m;
  Counted header(file);
  m.maker.BeginHeader(header, PictureKind::kPng);
  while (m.maker.Step()) {
  }
  Counted source(file);
  Rows rows;
  ASSERT_TRUE(m.maker.Make(source, 30, 60, 4, rows));
  bool more = true;
  while (more) {
    rows.sinceStep = 0;
    source.taken = 0;
    more = m.maker.Step();
    EXPECT_LE(rows.sinceStep, 1U);
    EXPECT_LE(source.taken, PictureMaker::MostInputPerStep());
  }
  EXPECT_TRUE(m.maker.Finished());
  EXPECT_EQ(rows.rows.size(), 60U);
  EXPECT_EQ(m.maker.RowsMade(), 60U);
}

TEST(PictureMaker, CountsNoneOfTheSinksTimeInItsOwn) {
  bn::test::FakeClock clock;
  // A sink that takes a second a row.
  class Slow final : public RowSink {
   public:
    explicit Slow(bn::test::FakeClock& c) : clock(c) {}
    void Row(std::uint32_t /*y*/, std::span<const std::uint8_t> /*gray*/) noexcept override {
      clock.now += 1'000'000;
      ++rows;
    }
    bn::test::FakeClock& clock;
    std::size_t rows = 0;
  } slow(clock);
  const Bytes file = GrayPng(16, 16, [](std::uint32_t x, std::uint32_t) { return static_cast<std::uint8_t>(x * 16); });
  Maker m(&clock);
  MemoryByteSource header(file);
  m.maker.BeginHeader(header, PictureKind::kPng);
  while (m.maker.Step()) {
  }
  MemoryByteSource source(file);
  ASSERT_TRUE(m.maker.Make(source, 8, 8, 4, slow));
  while (m.maker.Step()) {
  }
  EXPECT_EQ(slow.rows, 8U);
  const PictureMaker::Times& times = m.maker.Timing();
  EXPECT_EQ(times.reading + times.scaling + times.dithering, 0U);
}

}  // namespace
