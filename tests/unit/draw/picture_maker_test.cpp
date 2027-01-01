#include "draw/picture_maker.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "core/byte_store.h"
#include "core/cooperative_jobs.h"
#include "core/picture_size.h"
#include "draw/dither.h"
#include "draw/png.h"
#include "draw/scale.h"
#include "gif_builder.h"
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

// A `PictureMaker` and its memory, for pictures up to kWidest pixels wide.
struct Maker {
  explicit Maker(bn::core::Clock* clock = nullptr, std::size_t room = kRoom,
                 std::size_t windowBytes = PngReader::kWindowBytes)
      : window(windowBytes), rows(room), maker(Memory(), clock) {}

  PictureMaker::Memory Memory() {
    return PictureMaker::Memory{
        .window = window, .rows = rows, .sums = sums, .scaled = scaled, .row = row, .errors = errors};
  }

  std::vector<std::uint8_t> window;
  std::vector<std::uint8_t> rows;
  std::vector<std::uint32_t> sums = std::vector<std::uint32_t>(Scaler::SumsFor(kWidest));
  std::vector<std::uint8_t> scaled = std::vector<std::uint8_t>(kWidest);
  std::vector<std::uint8_t> row = std::vector<std::uint8_t>(kWidest);
  std::vector<std::int16_t> errors = std::vector<std::int16_t>(Ditherer::ErrorsFor(kWidest));
  PictureMaker maker;
};

// Stores the rows, and records whether they came in order.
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

// Returns an 8-bit gray PNG whose pixel at (x, y) is `gray(x, y)`.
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

// Returns a GIF's color table in which each color is the gray of its index.
std::vector<bn::test::GifColour> GrayTable() {
  std::vector<bn::test::GifColour> table;
  table.reserve(256);
  for (unsigned i = 0; i < 256; ++i) {
    const auto gray = static_cast<std::uint8_t>(i);
    table.push_back({gray, gray, gray});
  }
  return table;
}

// Returns a GIF whose pixel at (x, y) is `gray(x, y)`, with its data in blocks
// of at most `blockBytes`.
template <typename Gray>
Bytes GrayGif(std::uint32_t width, std::uint32_t height, Gray gray, std::size_t blockBytes = 255) {
  bn::test::GifImage image;
  image.width = static_cast<std::uint16_t>(width);
  image.height = static_cast<std::uint16_t>(height);
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      image.indices.push_back(gray(x, y));
    }
  }
  bn::test::GifFile gif;
  gif.Screen(image.width, image.height, GrayTable()).Image(image, blockBytes).End();
  return gif.Bytes();
}

// Makes the picture in `file` from a ByteSource, at `width` by `height` and in
// `levels` levels. Returns the maker's final status.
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

TEST(PictureMaker, JobsKeepOrderAndEveryPixelThroughTheLastPartialBatch) {
  const auto gray = [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>(x * 13 + y * 53); };
  bn::core::CooperativeJobs executor;
  bn::draw::DitherJobs jobs(executor);
  Maker m;
  struct Other final : bn::core::Job {
    bool Step() noexcept override {
      ++steps;
      return false;
    }
    int steps = 0;
  } other;
  for (const auto kind : {PictureKind::kPng, PictureKind::kGif}) {
    const Bytes file = kind == PictureKind::kPng ? GrayPng(43, 77, gray) : GrayGif(43, 77, gray);
    for (const std::uint32_t height : {20U, 128U, 131U}) {
      Rows serial;
      ASSERT_EQ(Make(m, file, kind, 64, height, 4, serial), PictureMakeStatus::kOk);
      for (const bool busy : {false, true}) {
        if (busy) {
          ASSERT_TRUE(executor.Submit(other));
        }
        Rows actual;
        MemoryByteSource header(file);
        m.maker.BeginHeader(header, kind);
        while (m.maker.Step()) {
        }
        MemoryByteSource source(file);
        ASSERT_TRUE(m.maker.Make(source, 64, height, 4, actual));
        m.maker.UseJobs(jobs);
        bool more = true;
        while (more) {
          actual.sinceStep = 0;
          more = m.maker.Step();
          EXPECT_LE(actual.sinceStep, 1U);
          EXPECT_EQ(m.maker.RowsMade(), actual.rows.size());
        }
        ASSERT_TRUE(m.maker.Finished());
        EXPECT_EQ(actual.rows, serial.rows);
        EXPECT_TRUE(actual.inOrder);
        EXPECT_EQ(other.steps, 0);
        executor.Cancel();
      }
    }
  }
}

TEST(PictureMaker, TruncatedInputReturnsTheWorkerAndCountsOnlyRowsDelivered) {
  const Bytes file =
      GrayPng(64, 192, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>((37 * x) ^ (13 * y)); });
  bn::core::CooperativeJobs executor;
  bn::draw::DitherJobs jobs(executor);
  Maker m;
  MemoryByteSource header(file);
  m.maker.BeginHeader(header, PictureKind::kPng);
  while (m.maker.Step()) {
  }
  Rows actual;
  MemoryByteSource shortFile(std::span<const std::uint8_t>(file).first(file.size() / 2));
  ASSERT_TRUE(m.maker.Make(shortFile, 64, 192, 4, actual));
  m.maker.UseJobs(jobs);
  while (m.maker.Step()) {
  }
  EXPECT_FALSE(m.maker.Finished());
  EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kUnreadable);
  EXPECT_EQ(m.maker.RowsMade(), actual.rows.size());
  EXPECT_LT(actual.rows.size(), 192U);
  EXPECT_FALSE(executor.Advance());
}

TEST(PictureMaker, OutputsAPictureOfLevelsAtItsOwnSizeUnchanged) {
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

TEST(PictureMaker, OutputsWhatTheReaderScalerAndDithererProduceInSequence) {
  const Bytes file = GrayPng(
      40, 30, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>(((x * 37) + (y * 11)) % 256); });
  // Connect the PNG reader, the scaler, and the ditherer without the maker.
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
    class Feed final : public bn::draw::RowPieceSink {
     public:
      explicit Feed(Scaler& s) : scaler(s) {}
      void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override {
        scaler.RowPiece(y, x, gray);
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

TEST(PictureMaker, DecodesAJpegAtTheLargestReductionThatIsStillAsLargeAsItIsMade) {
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
  // At a quarter, the decoded picture already has the requested size.
  EXPECT_EQ(m.maker.ReadWidth(), 16U);
  EXPECT_EQ(m.maker.ReadHeight(), 12U);
  ASSERT_EQ(rows.rows.size(), 12U);
  // A middle gray becomes a mixture of both levels.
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

TEST(PictureMaker, DecodesAJpegSmallerThanItIsMadeWhereItsRowsDoNotFitOtherwise) {
  // The picture has only Y. A row of blocks needs 8 rows of 64 pixels at full
  // size, 4 rows of 32 at a half, 2 rows of 16 at a quarter, and 1 row of 8 at
  // an eighth.
  bn::test::JpegPicture picture;
  picture.width = 64;
  picture.height = 48;
  picture.components = {bn::test::JpegComponent{1, 1, 1, 0}};
  picture.Make();
  for (auto& table : picture.steps) {
    table.fill(1);
  }
  const Bytes file = bn::test::JpegFile(picture);
  struct Case {
    std::size_t room;
    std::uint32_t read;  // The expected width of the decoded picture.
  };
  // A width of 40 pixels needs the picture at full size. If the rows do not
  // fit, the maker uses the next larger reduction at which they fit.
  for (const Case& wanted :
       {Case{512, 64}, Case{511, 32}, Case{128, 32}, Case{127, 16}, Case{32, 16}, Case{31, 8}, Case{8, 8}}) {
    Maker m(nullptr, wanted.room);
    Rows rows;
    ASSERT_EQ(Make(m, file, PictureKind::kJpeg, 40, 30, 2, rows), PictureMakeStatus::kOk) << wanted.room;
    EXPECT_TRUE(m.maker.Finished()) << wanted.room;
    EXPECT_EQ(m.maker.ReadWidth(), wanted.read) << wanted.room;
    EXPECT_LE(m.maker.RowRoom(), wanted.room);
    ASSERT_EQ(rows.rows.size(), 30U) << wanted.room;
    EXPECT_EQ(rows.rows.front().size(), 40U) << wanted.room;
  }
  // If the rows do not fit even at an eighth, the maker rejects the picture,
  // and reports the memory that an eighth needs.
  Maker m(nullptr, 7);
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kJpeg, 40, 30, 2, rows), PictureMakeStatus::kNoRoom);
  EXPECT_EQ(m.maker.RowRoom(), 8U);
  EXPECT_TRUE(rows.rows.empty());
}

// Returns a gray picture of 64 by 48 pixels with varied blocks. The baseline
// file and the progressive file have the same coefficients.
Bytes MixedJpeg(bool progressive) {
  bn::test::JpegPicture picture;
  picture.width = 64;
  picture.height = 48;
  picture.components = {bn::test::JpegComponent{1, 1, 1, 0}};
  picture.Make(4);
  for (std::uint32_t y = 0; y < 6; ++y) {
    for (std::uint32_t x = 0; x < 8; ++x) {
      auto& block = picture.Block(0, x, y);
      block[0] = static_cast<std::int16_t>((((x * 37) + (y * 91)) % 200) - 100);
      block[1] = static_cast<std::int16_t>(((x * 5) % 23) - 11);
      block[8] = static_cast<std::int16_t>(((y * 7) % 19) - 9);
      block[(x + (y * 8)) % 63 + 1] = static_cast<std::int16_t>(x % 2 == 0 ? 6 : -3);
    }
  }
  bn::test::JpegOptions options;
  if (progressive) {
    options.frame = 0xC2;
    options.scans = bn::test::JpegUsualScans(picture);
  }
  return bn::test::JpegFile(picture, options);
}

// Makes the picture in `file` from a ByteStore.
PictureMakeStatus MakeFromFile(Maker& m, const Bytes& file, PictureKind kind, std::uint32_t width, std::uint32_t height,
                               std::uint32_t levels, Rows& rows) {
  MemoryByteSource header(file);
  m.maker.BeginHeader(header, kind);
  while (m.maker.Step()) {
  }
  if (m.maker.Status() != PictureMakeStatus::kOk) {
    return m.maker.Status();
  }
  bn::core::MemoryByteStore store(file);
  if (!m.maker.Make(store, width, height, levels, rows)) {
    return m.maker.Status();
  }
  while (m.maker.Step()) {
  }
  return m.maker.Status();
}

TEST(PictureMaker, MakesAProgressiveJpegFromAFileAsItsBaselineTwin) {
  Maker plain;
  Rows expected;
  ASSERT_EQ(Make(plain, MixedJpeg(false), PictureKind::kJpeg, 40, 30, 4, expected), PictureMakeStatus::kOk);
  EXPECT_FALSE(plain.maker.WantsFile());
  EXPECT_EQ(plain.maker.ScansDecoded(), 0U);

  Maker m;
  Rows rows;
  ASSERT_EQ(MakeFromFile(m, MixedJpeg(true), PictureKind::kJpeg, 40, 30, 4, rows), PictureMakeStatus::kOk);
  EXPECT_TRUE(m.maker.WantsFile());
  EXPECT_TRUE(m.maker.Finished());
  EXPECT_STREQ(m.maker.KindName(), "progressive gray");
  // The maker decodes the picture at full size, because half of it is narrower
  // than 40 pixels.
  EXPECT_EQ(m.maker.ReadWidth(), 64U);
  EXPECT_EQ(m.maker.ReadHeight(), 48U);
  EXPECT_EQ(m.maker.Reduction(), bn::draw::JpegReduction::kNone);
  EXPECT_EQ(m.maker.ScansDecoded(), 6U);
  EXPECT_EQ(m.maker.ScansLeftOut(), 0U);
  EXPECT_EQ(rows.rows, expected.rows);
}

TEST(PictureMaker, MakesAProgressiveJpegFromASourceByItsFirstScanAtAnEighth) {
  Maker m;
  Rows rows;
  ASSERT_EQ(Make(m, MixedJpeg(true), PictureKind::kJpeg, 40, 30, 4, rows), PictureMakeStatus::kOk);
  EXPECT_TRUE(m.maker.WantsFile());
  EXPECT_TRUE(m.maker.Finished());
  EXPECT_EQ(m.maker.ReadWidth(), 8U);
  EXPECT_EQ(m.maker.ReadHeight(), 6U);
  EXPECT_EQ(m.maker.ScansDecoded(), 0U);
  EXPECT_EQ(rows.rows.size(), 30U);
}

TEST(PictureMaker, MakesAProgressiveJpegByItsFirstScanWhereItsMemoryHasNoRoomForItsScans) {
  Maker source;
  Rows expected;
  ASSERT_EQ(Make(source, MixedJpeg(true), PictureKind::kJpeg, 40, 30, 4, expected), PictureMakeStatus::kOk);

  Maker m(nullptr, kRoom, 256);
  Rows rows;
  ASSERT_EQ(MakeFromFile(m, MixedJpeg(true), PictureKind::kJpeg, 40, 30, 4, rows), PictureMakeStatus::kOk);
  EXPECT_FALSE(m.maker.WantsFile());
  EXPECT_TRUE(m.maker.Finished());
  EXPECT_EQ(m.maker.ReadWidth(), 8U);
  EXPECT_EQ(m.maker.ScansDecoded(), 0U);
  EXPECT_EQ(rows.rows, expected.rows);
}

TEST(PictureMaker, MakesAnyOtherPictureFromAFileAsFromASource) {
  const auto gray = [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>((x * 9) + (y * 5)); };
  const struct {
    Bytes file;
    PictureKind kind;
  } files[] = {{GrayPng(24, 18, gray), PictureKind::kPng},
               {GrayGif(24, 18, gray), PictureKind::kGif},
               {MixedJpeg(false), PictureKind::kJpeg}};
  for (const auto& file : files) {
    Maker a;
    Rows expected;
    ASSERT_EQ(Make(a, file.file, file.kind, 20, 15, 4, expected), PictureMakeStatus::kOk);
    Maker b;
    Rows rows;
    ASSERT_EQ(MakeFromFile(b, file.file, file.kind, 20, 15, 4, rows), PictureMakeStatus::kOk);
    EXPECT_FALSE(b.maker.WantsFile());
    EXPECT_TRUE(b.maker.Finished());
    EXPECT_EQ(rows.rows, expected.rows);
  }
}

TEST(PictureMaker, ReportsATruncatedProgressiveJpegFromAFileAsUnfinished) {
  Bytes file = MixedJpeg(true);
  file.resize(file.size() - 30);
  Maker m;
  Rows rows;
  EXPECT_EQ(MakeFromFile(m, file, PictureKind::kJpeg, 40, 30, 4, rows), PictureMakeStatus::kUnreadable);
  EXPECT_FALSE(m.maker.Finished());
  EXPECT_STREQ(m.maker.ReaderStatusName(), "truncated");
}

TEST(PictureMaker, MakesAGifAsItsFirstImageOnWhite) {
  // The third of the four colors is transparent. The image does not fill the
  // screen, and a second image follows it.
  const std::vector<bn::test::GifColour> table = {{0, 0, 0}, {85, 85, 85}, {170, 170, 170}, {255, 255, 255}};
  bn::test::GifImage image;
  image.left = 2;
  image.top = 1;
  image.width = 8;
  image.height = 5;
  for (std::uint32_t y = 0; y < 5; ++y) {
    for (std::uint32_t x = 0; x < 8; ++x) {
      image.indices.push_back(static_cast<std::uint8_t>((x + (2 * y)) % 4));
    }
  }
  bn::test::GifImage second;
  second.width = 12;
  second.height = 7;
  second.indices.assign(std::size_t{12} * 7, 0);
  for (const bool version89 : {true, false}) {
    bn::test::GifFile gif;
    gif.Screen(12, 7, table, version89);
    if (version89) {
      gif.Control(true, 2);
    }
    gif.Image(image).Image(second).End();
    Maker m;
    Rows rows;
    ASSERT_EQ(Make(m, gif.Bytes(), PictureKind::kGif, 12, 7, 4, rows), PictureMakeStatus::kOk);
    EXPECT_TRUE(m.maker.Finished());
    EXPECT_EQ(m.maker.Width(), 12U);
    EXPECT_EQ(m.maker.Height(), 7U);
    EXPECT_STREQ(m.maker.KindName(), version89 ? "89a" : "87a");
    EXPECT_EQ(m.maker.ReadWidth(), 12U);
    EXPECT_EQ(m.maker.ReadHeight(), 7U);
    EXPECT_EQ(m.maker.Reduction(), bn::draw::JpegReduction::kNone);
    const Bytes expected = bn::test::PlainGifRows(12, 7, image, table, version89, 2);
    ASSERT_EQ(rows.rows.size(), 7U);
    EXPECT_TRUE(rows.inOrder);
    for (std::size_t y = 0; y < 7; ++y) {
      const auto row = expected.begin() + static_cast<std::ptrdiff_t>(y * 12);
      EXPECT_EQ(rows.rows[y], Bytes(row, row + 12)) << y;
    }
  }
}

TEST(PictureMaker, MakesAGifAsItMakesAPngOfTheSameGrays) {
  const auto gray = [](std::uint32_t x, std::uint32_t y) {
    return static_cast<std::uint8_t>(((x * 37) + (y * 11)) % 256);
  };
  const Bytes png = GrayPng(40, 30, gray);
  const Bytes gif = GrayGif(40, 30, gray);
  for (const auto& [width, height] : {std::pair{40U, 30U}, std::pair{17U, 9U}, std::pair{64U, 50U}}) {
    Maker fromPng;
    Rows pngRows;
    ASSERT_EQ(Make(fromPng, png, PictureKind::kPng, width, height, 4, pngRows), PictureMakeStatus::kOk);
    Maker fromGif;
    Rows gifRows;
    ASSERT_EQ(Make(fromGif, gif, PictureKind::kGif, width, height, 4, gifRows), PictureMakeStatus::kOk);
    EXPECT_TRUE(fromGif.maker.Finished());
    EXPECT_EQ(gifRows.rows.size(), height);
    EXPECT_EQ(gifRows.rows, pngRows.rows) << width << "x" << height;
  }
}

TEST(PictureMaker, ReportsAnInterlacedGifOnceItsRowsBegin) {
  bn::test::GifImage image;
  image.width = 4;
  image.height = 4;
  image.interlaced = true;
  image.indices.assign(16, 1);
  bn::test::GifFile gif;
  gif.Screen(4, 4, GrayTable()).Image(image).End();
  Maker m;
  MemoryByteSource header(gif.Bytes());
  m.maker.BeginHeader(header, PictureKind::kGif);
  while (m.maker.Step()) {
  }
  // A GIF's header does not state whether the image is interlaced.
  ASSERT_EQ(m.maker.Status(), PictureMakeStatus::kOk);
  MemoryByteSource source(gif.Bytes());
  Rows rows;
  ASSERT_TRUE(m.maker.Make(source, 4, 4, 2, rows));
  while (m.maker.Step()) {
  }
  EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kInterlaced);
  EXPECT_STREQ(m.maker.ReaderStatusName(), "interlaced");
  EXPECT_FALSE(m.maker.Finished());
  EXPECT_TRUE(rows.rows.empty());
}

TEST(PictureMaker, ReportsATruncatedGifAsUnfinished) {
  Bytes file = GrayGif(
      20, 20, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>(((x * 97) + (y * 31)) % 256); });
  file.resize(file.size() / 2);
  Maker m;
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kGif, 10, 10, 4, rows), PictureMakeStatus::kUnreadable);
  EXPECT_FALSE(m.maker.Finished());
  EXPECT_STREQ(m.maker.ReaderStatusName(), "truncated");
  EXPECT_LT(rows.rows.size(), 10U);
}

TEST(PictureMaker, RejectsAFileOfAKindItDoesNotRead) {
  const Bytes file = GrayPng(4, 4, [](std::uint32_t, std::uint32_t) { return std::uint8_t{0}; });
  for (const PictureKind kind : {PictureKind::kSvg, PictureKind::kOther}) {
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

TEST(PictureMaker, ReportsWhyItCannotReadAFile) {
  Maker m;
  Rows rows;
  const Bytes notPng = {'n', 'o', 't', ' ', 'a', ' ', 'p', 'n', 'g'};
  EXPECT_EQ(Make(m, notPng, PictureKind::kPng, 4, 4, 2, rows), PictureMakeStatus::kUnreadable);
  EXPECT_STREQ(m.maker.ReaderStatusName(), "not png");
  EXPECT_FALSE(m.maker.HeaderKnown());
  EXPECT_EQ(Make(m, notPng, PictureKind::kGif, 4, 4, 2, rows), PictureMakeStatus::kUnreadable);
  EXPECT_STREQ(m.maker.ReaderStatusName(), "not gif");
  EXPECT_FALSE(m.maker.HeaderKnown());

  bn::test::PngFile interlaced;
  interlaced.Header(4, 4, 8, 0, 1);
  interlaced.End();
  EXPECT_EQ(Make(m, interlaced.Bytes(), PictureKind::kPng, 4, 4, 2, rows), PictureMakeStatus::kInterlaced);
  EXPECT_TRUE(rows.rows.empty());
}

TEST(PictureMaker, WaitsForTheLastPngChecksumBeforeReportingSuccess) {
  Maker m;
  const Bytes stream = bn::test::ZlibStream(Bytes{0, 255});
  for (const bool spoil : {false, true}) {
    bn::test::PngFile file;
    file.Header(1, 1, 8, 0).Add("IDAT", stream, spoil).End();
    MemoryByteSource header(file.Bytes());
    m.maker.BeginHeader(header, PictureKind::kPng);
    while (m.maker.Step()) {
    }
    ASSERT_EQ(m.maker.Status(), PictureMakeStatus::kOk);
    EXPECT_FALSE(m.maker.Finished());

    MemoryByteSource source(file.Bytes());
    Rows rows;
    ASSERT_TRUE(m.maker.Make(source, 1, 1, 2, rows));
    bool sawLastRow = false;
    while (m.maker.Step()) {
      sawLastRow = sawLastRow || !rows.rows.empty();
      EXPECT_FALSE(m.maker.Finished());
    }
    EXPECT_TRUE(sawLastRow);
    EXPECT_EQ(m.maker.Status(), spoil ? PictureMakeStatus::kUnreadable : PictureMakeStatus::kOk);
    EXPECT_STREQ(m.maker.ReaderStatusName(), spoil ? "bad checksum" : "ok");
    EXPECT_EQ(m.maker.Finished(), !spoil);
  }
}

TEST(PictureMaker, ReportsATruncatedPictureAsUnfinished) {
  Bytes file = GrayPng(20, 20, [](std::uint32_t x, std::uint32_t) { return static_cast<std::uint8_t>(x * 12); });
  file.resize(file.size() / 2);
  Maker m;
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 10, 10, 4, rows), PictureMakeStatus::kUnreadable);
  EXPECT_FALSE(m.maker.Finished());
  EXPECT_STREQ(m.maker.ReaderStatusName(), "truncated");
  EXPECT_LT(rows.rows.size(), 10U);
}

TEST(PictureMaker, RejectsAPictureWhoseRowsNeedMoreThanItsRoom) {
  const auto nine = [](std::uint32_t, std::uint32_t) { return std::uint8_t{9}; };
  for (const auto& [file, kind] :
       {std::pair{GrayPng(200, 4, nine), PictureKind::kPng}, std::pair{GrayGif(400, 4, nine), PictureKind::kGif}}) {
    Maker m(nullptr, 300);
    Rows rows;
    EXPECT_EQ(Make(m, file, kind, 20, 4, 2, rows), PictureMakeStatus::kNoRoom);
    EXPECT_GT(m.maker.RowRoom(), 300U);
    EXPECT_TRUE(rows.rows.empty());
  }
}

TEST(PictureMaker, RejectsAPictureOverItsPixelLimitOnceItHasReadTheHeader) {
  // Each header is first just over the limit, and then at it. For a GIF, the
  // limit applies to the screen. For a JPEG, it applies to the full size, even
  // if the maker would decode the JPEG smaller.
  const auto gifOf = [](std::uint16_t width, std::uint16_t height) {
    bn::test::GifImage image;
    image.indices = {0};
    bn::test::GifFile gif;
    gif.Screen(width, height, GrayTable()).Image(image).End();
    return gif.Bytes();
  };
  const auto pngOf = [](std::uint32_t width, std::uint32_t height) {
    bn::test::PngFile png;
    png.Header(width, height, 8, 0, 0);
    png.End();
    return png.Bytes();
  };
  const auto jpegOf = [](std::uint16_t width, std::uint16_t height) {
    Bytes jpeg = {0xFF, 0xD8};
    const Bytes frame = bn::test::JpegSegment(
        0xC0, {8, static_cast<std::uint8_t>(height >> 8U), static_cast<std::uint8_t>(height & 0xFFU),
               static_cast<std::uint8_t>(width >> 8U), static_cast<std::uint8_t>(width & 0xFFU), 1, 1, 0x11, 0});
    jpeg.insert(jpeg.end(), frame.begin(), frame.end());
    return jpeg;
  };
  static_assert(PictureMaker::kMostPixels == std::uint64_t{4096} * 4096);
  const std::array<std::pair<Bytes, PictureKind>, 3> tooLarge = {std::pair{gifOf(4096, 4097), PictureKind::kGif},
                                                                 std::pair{pngOf(65535, 257), PictureKind::kPng},
                                                                 std::pair{jpegOf(65535, 257), PictureKind::kJpeg}};
  for (const auto& [file, kind] : tooLarge) {
    Maker m;
    Rows rows;
    EXPECT_EQ(Make(m, file, kind, 8, 8, 2, rows), PictureMakeStatus::kTooLarge);
    EXPECT_TRUE(m.maker.HeaderKnown());
    EXPECT_GT(std::uint64_t{m.maker.Width()} * m.maker.Height(), PictureMaker::kMostPixels);
    MemoryByteSource source(file);
    EXPECT_FALSE(m.maker.Make(source, 8, 8, 2, rows));
    EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kTooLarge);
    EXPECT_TRUE(rows.rows.empty());
  }
  const std::array<std::pair<Bytes, PictureKind>, 3> atTheMost = {std::pair{gifOf(4096, 4096), PictureKind::kGif},
                                                                  std::pair{pngOf(65536, 256), PictureKind::kPng},
                                                                  std::pair{jpegOf(4096, 4096), PictureKind::kJpeg}};
  for (const auto& [file, kind] : atTheMost) {
    Maker m;
    MemoryByteSource header(file);
    m.maker.BeginHeader(header, kind);
    while (m.maker.Step()) {
    }
    EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kOk);
    EXPECT_TRUE(m.maker.HeaderKnown());
  }
  EXPECT_STREQ(bn::draw::PictureMakeStatusName(PictureMakeStatus::kTooLarge), "too large");
}

TEST(PictureMaker, RejectsAPictureOfMoreRowsThanItsRowLimitOnceItHasReadTheHeader) {
  // Only a PNG's header can specify more than kMostRows rows. The headers have
  // one row too many, as many rows as the limit on pixels allows, and
  // kMostRows.
  const auto pngOf = [](std::uint32_t width, std::uint32_t height) {
    bn::test::PngFile png;
    png.Header(width, height, 8, 0, 0);
    png.End();
    return png.Bytes();
  };
  static_assert(PictureMaker::kMostRows == 65535);
  for (const Bytes& file : {pngOf(1, 65536), pngOf(1, 16777216), pngOf(256, 65536)}) {
    Maker m;
    Rows rows;
    EXPECT_EQ(Make(m, file, PictureKind::kPng, 1, 8, 2, rows), PictureMakeStatus::kTooLarge);
    EXPECT_TRUE(m.maker.HeaderKnown());
    EXPECT_LE(std::uint64_t{m.maker.Width()} * m.maker.Height(), PictureMaker::kMostPixels);
    EXPECT_GT(m.maker.Height(), PictureMaker::kMostRows);
    MemoryByteSource source(file);
    EXPECT_FALSE(m.maker.Make(source, 1, 8, 2, rows));
    EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kTooLarge);
    EXPECT_TRUE(rows.rows.empty());
  }
  for (const Bytes& file : {pngOf(1, 65535), pngOf(256, 65535)}) {
    Maker m;
    MemoryByteSource header(file);
    m.maker.BeginHeader(header, PictureKind::kPng);
    while (m.maker.Step()) {
    }
    EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kOk);
    EXPECT_TRUE(m.maker.HeaderKnown());
  }
}

TEST(PictureMaker, RejectsAGifWhoseImageHasMorePixelsToDecodeThanItsPixelLimit) {
  // The image is 65,535 pixels wide, and the screen only two. The GIF reader
  // decodes every pixel of the image's rows that are on the screen. One pixel
  // of data is enough, because the maker rejects the picture before the data.
  const auto gifOf = [](std::uint16_t screenHeight, std::uint16_t top, std::uint16_t imageHeight) {
    bn::test::GifImage image;
    image.top = top;
    image.width = 65535;
    image.height = imageHeight;
    image.indices = {0};
    bn::test::GifFile gif;
    gif.Screen(2, screenHeight, GrayTable()).Image(image).End();
    return gif.Bytes();
  };
  static_assert(std::uint64_t{65535} * 256 <= PictureMaker::kMostPixels);
  static_assert(std::uint64_t{65535} * 257 > PictureMaker::kMostPixels);
  // In both files, 257 rows of the image are on the screen. In the second file,
  // the image also has rows below the screen, which do not count.
  for (const Bytes& file : {gifOf(257, 0, 257), gifOf(300, 43, 65535)}) {
    Maker m;
    Rows rows;
    MemoryByteSource header(file);
    m.maker.BeginHeader(header, PictureKind::kGif);
    while (m.maker.Step()) {
    }
    // The header states only the size of the screen, which is small.
    ASSERT_EQ(m.maker.Status(), PictureMakeStatus::kOk);
    MemoryByteSource source(file);
    ASSERT_TRUE(m.maker.Make(source, 2, 8, 2, rows));
    while (m.maker.Step()) {
    }
    EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kTooLarge);
    EXPECT_FALSE(m.maker.Finished());
    EXPECT_TRUE(rows.rows.empty());
  }
  // With 256 rows on the screen, the maker begins to read the data, and finds
  // that it ends early.
  for (const Bytes& file : {gifOf(256, 0, 256), gifOf(300, 44, 65535)}) {
    Maker m;
    Rows rows;
    EXPECT_EQ(Make(m, file, PictureKind::kGif, 2, 8, 2, rows), PictureMakeStatus::kUnreadable);
  }
  // If no row of the image is on the screen, `GifReader` decodes nothing, and
  // the picture is white.
  Maker m;
  Rows rows;
  EXPECT_EQ(Make(m, gifOf(300, 300, 65535), PictureKind::kGif, 2, 8, 2, rows), PictureMakeStatus::kOk);
  EXPECT_EQ(rows.rows.size(), 8U);
  // For an interlaced image that is also too large, the status is kInterlaced.
  bn::test::GifImage passes;
  passes.width = 65535;
  passes.height = 300;
  passes.interlaced = true;
  passes.indices = {0};
  bn::test::GifFile interlaced;
  interlaced.Screen(2, 300, GrayTable()).Image(passes).End();
  Maker second;
  Rows none;
  EXPECT_EQ(Make(second, interlaced.Bytes(), PictureKind::kGif, 2, 8, 2, none), PictureMakeStatus::kInterlaced);
}

TEST(PictureMaker, MakesAGifWhoseImageIsWiderThanItsScreen) {
  // The picture shows only the part of the image that is on the screen.
  bn::test::GifImage image;
  image.width = 24;
  image.height = 5;
  for (std::uint32_t y = 0; y < 5; ++y) {
    for (std::uint32_t x = 0; x < 24; ++x) {
      image.indices.push_back(x < 12 ? std::uint8_t{0} : std::uint8_t{255});
    }
  }
  bn::test::GifFile gif;
  gif.Screen(12, 5, GrayTable()).Image(image).End();
  Maker m;
  Rows rows;
  ASSERT_EQ(Make(m, gif.Bytes(), PictureKind::kGif, 12, 5, 2, rows), PictureMakeStatus::kOk);
  EXPECT_TRUE(m.maker.Finished());
  ASSERT_EQ(rows.rows.size(), 5U);
  for (const Bytes& row : rows.rows) {
    EXPECT_EQ(row, Bytes(12, 0));
  }
}

TEST(PictureMaker, RejectsASizeOfZeroOrWiderThanItsMemoryOrOneLevel) {
  const Bytes file = GrayPng(8, 8, [](std::uint32_t, std::uint32_t) { return std::uint8_t{9}; });
  Maker m;
  Rows rows;
  EXPECT_EQ(Make(m, file, PictureKind::kPng, kWidest + 1, 8, 2, rows), PictureMakeStatus::kBadSize);
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 0, 8, 2, rows), PictureMakeStatus::kBadSize);
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 8, 0, 2, rows), PictureMakeStatus::kBadSize);
  EXPECT_EQ(Make(m, file, PictureKind::kPng, 8, 8, 1, rows), PictureMakeStatus::kBadSize);
  EXPECT_TRUE(rows.rows.empty());
}

TEST(PictureMaker, RejectsMakingAPictureBeforeItKnowsTheHeader) {
  Maker m;
  Rows rows;
  const Bytes file = GrayPng(8, 8, [](std::uint32_t, std::uint32_t) { return std::uint8_t{9}; });
  MemoryByteSource source(file);
  EXPECT_FALSE(m.maker.Make(source, 8, 8, 2, rows));
  EXPECT_EQ(m.maker.Status(), PictureMakeStatus::kNotBegun);
  EXPECT_FALSE(m.maker.Step());
}

TEST(PictureMaker, OutputsAtMostOneRowAStepAndReadsNoMoreThanItsBound) {
  // The test makes the pictures much taller, so each decoded row gives many
  // output rows. The GIF's data is in blocks of one byte, for which a step of
  // `GifReader` reads the most input.
  const auto gray = [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>((x * 8) + (y * 60)); };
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
  for (const auto& [file, kind] :
       {std::pair{GrayPng(30, 3, gray), PictureKind::kPng}, std::pair{GrayGif(30, 3, gray, 1), PictureKind::kGif}}) {
    Maker m;
    Counted header(file);
    m.maker.BeginHeader(header, kind);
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
}

TEST(PictureMaker, CountsNoneOfTheSinksTimeInItsOwn) {
  bn::test::FakeClock clock;
  // A sink that needs one second for each row.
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
