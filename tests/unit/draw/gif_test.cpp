#include "draw/gif.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <span>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "gif_builder.h"

// These tests pass `GifReader` GIF files that the test's own LZW encoder makes,
// at every code size and with every way of placing an image on the screen. They
// compare the rows that `GifReader` returns with the gray that each pixel of
// the screen should have, which gif_builder.h computes one pixel at a time.
// Then they pass it files damaged in each way that `GifReader` checks for.

namespace {

using bn::draw::GifHeader;
using bn::draw::GifReader;
using bn::draw::GifStatus;
using bn::draw::RowSink;
using bn::test::GifColour;
using bn::test::GifFile;
using bn::test::GifImage;
using bn::test::LzwOptions;

using Bytes = std::vector<std::uint8_t>;

std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

// Returns a number from 0 to `below` minus one.
std::size_t Draw(std::mt19937& random, std::size_t below) { return static_cast<std::size_t>(random()) % below; }

// A source that returns at most `piece` bytes from each call, and counts the
// bytes it has returned.
class PieceSource final : public bn::core::ByteSource {
 public:
  PieceSource(std::span<const std::uint8_t> bytes, std::size_t piece) : bytes_(bytes), piece_(piece) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    if (failAt_ <= taken_) {
      return kError;
    }
    const std::size_t count = std::min({dst.size(), piece_, bytes_.size() - taken_, failAt_ - taken_});
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(taken_), count, dst.begin());
    taken_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  std::size_t Taken() const { return taken_; }
  // The source fails once it has returned this many bytes.
  void FailAt(std::size_t at) { failAt_ = at; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t piece_;
  std::size_t taken_ = 0;
  std::size_t failAt_ = SIZE_MAX;
};

// Keeps every row it receives, and checks that the rows arrive in order and
// whole.
class Rows final : public RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    EXPECT_EQ(y, count);
    EXPECT_EQ(gray.size(), width);
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    ++count;
  }

  std::uint32_t width = 0;
  std::uint32_t count = 0;
  Bytes pixels;
};

// The result of reading a file.
struct Reading {
  GifStatus status = GifStatus::kOk;
  GifHeader header;
  bool headerKnown = false;
  std::uint32_t rows = 0;
  Bytes pixels;
  std::size_t mostTakenInAStep = 0;
  std::uint32_t mostRowsInAStep = 0;
  std::uint32_t passedOver = 0;
  bool transparent = false;
  bool imageKnown = false;
  std::uint64_t imagePixels = 0;
};

// Reads `file` a step at a time from a source that returns `piece` bytes from
// each call, with `rowBytes` of room for rows (by default, what the picture
// needs) and `tableBytes` for the tables. Checks every step against
// `GifReader`'s bounds: the input it reads, and at most one row.
Reading ReadGif(std::span<const std::uint8_t> file, std::size_t piece = 4096, std::size_t rowBytes = 0,
                std::size_t tableBytes = GifReader::kTableBytes) {
  if (rowBytes == 0) {
    GifReader peek({}, {});
    bn::core::MemoryByteSource source(file);
    peek.Read(source, nullptr);
    rowBytes = peek.HeaderKnown() ? static_cast<std::size_t>(GifReader::RowBytesFor(peek.Header())) : 0;
  }
  Bytes tables(tableBytes, 0x5A);
  Bytes rows(rowBytes, 0xA5);
  GifReader reader(tables, rows);
  PieceSource source(file, piece);
  Rows sink;
  reader.Begin(source, &sink);
  Reading reading;
  for (;;) {
    if (reader.HeaderKnown()) {
      sink.width = reader.Header().width;
    }
    const std::size_t before = source.Taken();
    const std::uint32_t rowsBefore = sink.count;
    const bool more = reader.Step();
    reading.mostTakenInAStep = std::max(reading.mostTakenInAStep, source.Taken() - before);
    reading.mostRowsInAStep = std::max(reading.mostRowsInAStep, sink.count - rowsBefore);
    EXPECT_LE(source.Taken() - before, GifReader::MostInputPerStep());
    EXPECT_LE(sink.count - rowsBefore, 1U);
    if (!more) {
      break;
    }
  }
  reading.status = reader.Status();
  reading.header = reader.Header();
  reading.headerKnown = reader.HeaderKnown();
  reading.rows = reader.RowsGiven();
  reading.pixels = sink.pixels;
  reading.passedOver = reader.ExtensionsPassedOver();
  reading.transparent = reader.Transparent();
  reading.imageKnown = reader.ImageKnown();
  reading.imagePixels = reader.ImagePixels();
  EXPECT_EQ(sink.count, reading.rows);
  // Once it has stopped, it stays stopped.
  EXPECT_FALSE(reader.Step());
  EXPECT_EQ(reader.Status(), reading.status);
  return reading;
}

std::vector<GifColour> RandomTable(std::mt19937& random, std::size_t entries) {
  std::vector<GifColour> table(entries);
  for (GifColour& colour : table) {
    for (std::uint8_t& value : colour) {
      value = static_cast<std::uint8_t>(Draw(random, 256));
    }
  }
  return table;
}

// An image `width` by `height` at the origin, with indices below `colours` in
// runs, as pictures have them, so that the encoder's strings grow long.
GifImage RandomImage(std::mt19937& random, std::uint16_t width, std::uint16_t height, std::size_t colours) {
  GifImage image;
  image.width = width;
  image.height = height;
  image.indices.resize(std::size_t{width} * height);
  std::uint8_t index = 0;
  for (std::uint8_t& pixel : image.indices) {
    if (Draw(random, 4) == 0) {
      index = static_cast<std::uint8_t>(Draw(random, colours));
    }
    pixel = index;
  }
  return image;
}

TEST(Gif, ReadsTheHeaderAloneWithNoMemory) {
  std::mt19937 random = Repeatable(1);
  const std::vector<GifColour> table = RandomTable(random, 16);
  const Bytes file = GifFile().Screen(300, 200, table).Image(RandomImage(random, 300, 200, 16)).End().Bytes();
  GifReader reader({}, {});
  PieceSource source(file, 4096);
  EXPECT_EQ(reader.Read(source, nullptr), GifStatus::kOk);
  ASSERT_TRUE(reader.HeaderKnown());
  EXPECT_EQ(reader.Header().width, 300U);
  EXPECT_EQ(reader.Header().height, 200U);
  EXPECT_TRUE(reader.Header().version89);
  EXPECT_EQ(reader.Header().colours, 16);
  EXPECT_EQ(source.Taken(), 13U);
  EXPECT_EQ(reader.RowsGiven(), 0U);
}

TEST(Gif, ReadsTheHeaderOfEachVersionAndTheirTables) {
  for (const bool version89 : {false, true}) {
    for (const std::size_t entries : std::array<std::size_t, 9>{0, 2, 4, 8, 16, 32, 64, 128, 256}) {
      std::mt19937 random = Repeatable(2);
      const Bytes file = GifFile().Screen(5, 7, RandomTable(random, entries), version89).Bytes();
      GifReader reader({}, {});
      bn::core::MemoryByteSource source(file);
      EXPECT_EQ(reader.Read(source, nullptr), GifStatus::kOk);
      EXPECT_EQ(reader.Header().version89, version89);
      EXPECT_EQ(reader.Header().colours, entries);
    }
  }
}

TEST(Gif, DecodesEveryCodeSizeToTheGrayItsColorsLook) {
  for (unsigned bits = 1; bits <= 8; ++bits) {
    std::mt19937 random = Repeatable(10 + bits);
    const std::size_t colours = std::size_t{1} << bits;
    const std::vector<GifColour> table = RandomTable(random, colours);
    const GifImage image = RandomImage(random, 37, 23, colours);
    const Bytes file = GifFile().Screen(37, 23, table).Image(image).End().Bytes();
    const Reading reading = ReadGif(file);
    ASSERT_EQ(reading.status, GifStatus::kOk) << bits;
    EXPECT_EQ(reading.rows, 23U);
    EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(37, 23, image, table)) << bits;
  }
}

TEST(Gif, ReadsCodesAsTheyGrowToTwelveBitsAndTheTableFills) {
  // Random pixels, from every index, fill the table many times over. The
  // encoder either clears the table when it is full or continues with it full,
  // since encoders do both.
  std::mt19937 random = Repeatable(20);
  const std::vector<GifColour> table = RandomTable(random, 256);
  GifImage image;
  image.width = 300;
  image.height = 120;
  image.indices.resize(std::size_t{300} * 120);
  for (std::uint8_t& pixel : image.indices) {
    pixel = static_cast<std::uint8_t>(Draw(random, 256));
  }
  for (const bool clearWhenFull : {true, false}) {
    LzwOptions options;
    options.clearWhenFull = clearWhenFull;
    const Bytes file = GifFile().Screen(300, 120, table).Image(image, 255, options).End().Bytes();
    const Reading reading = ReadGif(file);
    ASSERT_EQ(reading.status, GifStatus::kOk) << clearWhenFull;
    EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(300, 120, image, table)) << clearWhenFull;
  }
}

TEST(Gif, AcceptsClearCodesAnywhereInTheData) {
  std::mt19937 random = Repeatable(21);
  const std::vector<GifColour> table = RandomTable(random, 4);
  const GifImage image = RandomImage(random, 40, 30, 4);
  for (const std::size_t after : std::array<std::size_t, 5>{1, 2, 3, 17, 100}) {
    for (const bool first : {true, false}) {
      LzwOptions options;
      options.clearAfter = after;
      options.clearFirst = first;
      const Bytes file = GifFile().Screen(40, 30, table).Image(image, 255, options).End().Bytes();
      const Reading reading = ReadGif(file);
      ASSERT_EQ(reading.status, GifStatus::kOk) << after;
      EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(40, 30, image, table)) << after;
    }
  }
}

TEST(Gif, DecodesACodeForTheStringItIsAboutToAdd) {
  // One color throughout: each code is the string that the previous code made
  // plus one more pixel, which the table does not have until `GifReader` reads
  // the code.
  GifImage image;
  image.width = 200;
  image.height = 50;
  image.indices.assign(std::size_t{200} * 50, 1);
  const std::vector<GifColour> table = {GifColour{0, 0, 0}, GifColour{90, 120, 30}};
  const Bytes file = GifFile().Screen(200, 50, table).Image(image).End().Bytes();
  const Reading reading = ReadGif(file);
  ASSERT_EQ(reading.status, GifStatus::kOk);
  EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(200, 50, image, table));
}

TEST(Gif, DecodesTheTransparentColorAsWhite) {
  std::mt19937 random = Repeatable(30);
  const std::vector<GifColour> table = RandomTable(random, 8);
  const GifImage image = RandomImage(random, 20, 20, 8);
  const Bytes file = GifFile().Screen(20, 20, table).Control(true, 3).Image(image).End().Bytes();
  const Reading reading = ReadGif(file);
  ASSERT_EQ(reading.status, GifStatus::kOk);
  EXPECT_TRUE(reading.transparent);
  EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(20, 20, image, table, true, 3));
  EXPECT_EQ(reading.passedOver, 0U);
}

TEST(Gif, UsesTheLastControlBeforeTheImageAndNotOneBeforeText) {
  std::mt19937 random = Repeatable(31);
  const std::vector<GifColour> table = RandomTable(random, 8);
  const GifImage image = RandomImage(random, 20, 20, 8);
  {
    // A second control states that nothing is transparent.
    const Bytes file = GifFile().Screen(20, 20, table).Control(true, 3).Control(false, 5).Image(image).End().Bytes();
    const Reading reading = ReadGif(file);
    EXPECT_FALSE(reading.transparent);
    EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(20, 20, image, table));
  }
  {
    // A second control names another color.
    const Bytes file = GifFile().Screen(20, 20, table).Control(true, 3).Control(true, 5).Image(image).End().Bytes();
    EXPECT_EQ(ReadGif(file).pixels, bn::test::PlainGifRows(20, 20, image, table, true, 5));
  }
  {
    // Text drawn over the picture uses the control before it.
    const Bytes text(12, 1);
    const Bytes file =
        GifFile().Screen(20, 20, table).Control(true, 3).Extension(0x01, {text, {'h', 'i'}}).Image(image).End().Bytes();
    const Reading reading = ReadGif(file);
    EXPECT_FALSE(reading.transparent);
    EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(20, 20, image, table));
    EXPECT_EQ(reading.passedOver, 1U);
  }
}

TEST(Gif, SkipsExtensionsAndCountsThem) {
  std::mt19937 random = Repeatable(32);
  const std::vector<GifColour> table = RandomTable(random, 4);
  const GifImage image = RandomImage(random, 9, 9, 4);
  const Bytes longComment(255, 'c');
  const Bytes application = {'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0'};
  // A control whose block is not four bytes long has no effect.
  const Bytes oddControl = {1, 0, 0, 2, 0};
  const Bytes file = GifFile()
                         .Screen(9, 9, table)
                         .Extension(0xFE, {longComment, longComment, {'x'}})
                         .Extension(0xFF, {application, {1, 0, 0}})
                         .Extension(0x77, {})
                         .Extension(0xF9, {oddControl})
                         .Image(image)
                         .End()
                         .Bytes();
  const Reading reading = ReadGif(file);
  ASSERT_EQ(reading.status, GifStatus::kOk);
  EXPECT_EQ(reading.passedOver, 4U);
  EXPECT_FALSE(reading.transparent);
  EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(9, 9, image, table));
}

TEST(Gif, UsesTheImagesLocalTableInsteadOfTheGlobalOne) {
  std::mt19937 random = Repeatable(40);
  const std::vector<GifColour> global = RandomTable(random, 16);
  GifImage image = RandomImage(random, 12, 8, 16);
  // The image's own table is shorter: the indices past it are black.
  image.table = RandomTable(random, 4);
  for (const bool withGlobal : {true, false}) {
    const Bytes file =
        GifFile().Screen(12, 8, withGlobal ? global : std::vector<GifColour>{}).Image(image).End().Bytes();
    const Reading reading = ReadGif(file);
    ASSERT_EQ(reading.status, GifStatus::kOk);
    EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(12, 8, image, image.table));
  }
}

TEST(Gif, DecodesAnIndexPastTheTableAndEveryIndexWithNoTableAsBlack) {
  std::mt19937 random = Repeatable(41);
  const std::vector<GifColour> table = RandomTable(random, 2);
  const GifImage image = RandomImage(random, 16, 16, 64);
  {
    const Bytes file = GifFile().Screen(16, 16, table).Image(image).End().Bytes();
    EXPECT_EQ(ReadGif(file).pixels, bn::test::PlainGifRows(16, 16, image, table));
  }
  {
    const Bytes file = GifFile().Screen(16, 16).Image(image).End().Bytes();
    EXPECT_EQ(ReadGif(file).pixels, bn::test::PlainGifRows(16, 16, image, {}));
  }
}

TEST(Gif, PlacesTheImageAtItsPositionOnTheScreenAndWhiteElsewhere) {
  std::mt19937 random = Repeatable(50);
  const std::vector<GifColour> table = RandomTable(random, 4);
  struct Place {
    std::uint16_t left, top, width, height;
  };
  // Inside the screen; at each edge; past the right and the bottom; wholly to
  // the right of the screen or below it; and of no size.
  const std::array<Place, 9> places = {Place{3, 4, 10, 6},  Place{0, 0, 20, 15}, Place{0, 9, 20, 6},
                                       Place{15, 2, 9, 30}, Place{5, 12, 4, 9},  Place{25, 3, 6, 6},
                                       Place{2, 15, 6, 6},  Place{4, 4, 0, 6},   Place{4, 4, 6, 0}};
  for (const Place& place : places) {
    GifImage image = RandomImage(random, place.width, place.height, 4);
    image.left = place.left;
    image.top = place.top;
    const Bytes file = GifFile().Screen(20, 15, table).Image(image).End().Bytes();
    const Reading reading = ReadGif(file);
    ASSERT_EQ(reading.status, GifStatus::kOk) << place.left << ' ' << place.top;
    EXPECT_EQ(reading.rows, 15U);
    EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(20, 15, image, table)) << place.left << ' ' << place.top;
  }
}

TEST(Gif, ProducesTheSameRowsHoweverTheFileIsSplit) {
  std::mt19937 random = Repeatable(60);
  const std::vector<GifColour> table = RandomTable(random, 32);
  const GifImage image = RandomImage(random, 70, 40, 32);
  const Bytes wanted = bn::test::PlainGifRows(70, 40, image, table);
  for (const std::size_t blocks : std::array<std::size_t, 5>{1, 2, 13, 200, 255}) {
    const Bytes file = GifFile().Screen(70, 40, table).Control(true, 7).Image(image, blocks).End().Bytes();
    for (const std::size_t piece : std::array<std::size_t, 3>{1, 7, 4096}) {
      const Reading reading = ReadGif(file, piece);
      ASSERT_EQ(reading.status, GifStatus::kOk) << blocks << ' ' << piece;
      EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(70, 40, image, table, true, 7)) << blocks << ' ' << piece;
    }
  }
}

TEST(Gif, KeepsAStepWithinItsBoundForDataInOneByteSubBlocks) {
  // The most input that a step can be made to read: codes that produce no
  // pixels, one byte of data to a block, and then a block of the most bytes.
  const std::uint32_t clear = 256;
  bn::test::LzwBits bits;
  for (int i = 0; i < 1200; ++i) {
    bits.Put(clear, 9);
  }
  bits.Put(5, 9);
  bits.Put(clear + 1, 9);
  const Bytes codes = bits.Done();
  // The step's 1,024th byte is the first of a block of the most bytes.
  Bytes data = bn::test::GifBlocks(std::span(codes).first(1023), 1, false);
  const Bytes rest = bn::test::GifBlocks(std::span(codes).subspan(1023), 255);
  data.insert(data.end(), rest.begin(), rest.end());
  GifImage image;
  image.width = 1;
  image.height = 1;
  image.indices = {5};
  const std::vector<GifColour> table(256, GifColour{10, 20, 30});
  const Bytes file = GifFile().Screen(1, 1, table).ImageStart(image, 8).Raw(data).End().Bytes();
  const Reading reading = ReadGif(file);
  ASSERT_EQ(reading.status, GifStatus::kOk);
  EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(1, 1, image, table));
  // Within the bound, and not far within it.
  EXPECT_LE(reading.mostTakenInAStep, GifReader::MostInputPerStep());
  EXPECT_GT(reading.mostTakenInAStep, 2 * GifReader::kDataBytesPerStep);
}

TEST(Gif, OutputsAtMostOneRowAStepAndTakesSeveralStepsForAWideRow) {
  // A row wider than a step's pixels takes more than one step.
  std::mt19937 random = Repeatable(61);
  const std::vector<GifColour> table = RandomTable(random, 2);
  const GifImage image = RandomImage(random, 3000, 4, 2);
  const Bytes file = GifFile().Screen(3000, 6, table).Image(image).End().Bytes();
  Bytes tables(GifReader::kTableBytes);
  Bytes rows(3000);
  GifReader reader(tables, rows);
  bn::core::MemoryByteSource source(file);
  Rows sink;
  sink.width = 3000;
  reader.Begin(source, &sink);
  std::size_t steps = 0;
  for (;;) {
    const std::uint32_t rowsBefore = sink.count;
    const bool more = reader.Step();
    EXPECT_LE(sink.count - rowsBefore, 1U);
    if (!more) {
      break;
    }
    ++steps;
  }
  ASSERT_EQ(reader.Status(), GifStatus::kOk);
  EXPECT_EQ(sink.pixels, bn::test::PlainGifRows(3000, 6, image, table));
  // At least three steps to each row of the image, since a step decodes at
  // most kPixelsPerStep of its 3000 pixels, and one step to each row below it.
  EXPECT_GE(steps, (4 * 3) + 2);
}

TEST(Gif, RejectsAnInterlacedImageButReadsTheHeader) {
  std::mt19937 random = Repeatable(70);
  const std::vector<GifColour> table = RandomTable(random, 4);
  GifImage image = RandomImage(random, 10, 10, 4);
  image.interlaced = true;
  const Bytes file = GifFile().Screen(10, 10, table).Image(image).End().Bytes();
  const Reading reading = ReadGif(file);
  EXPECT_EQ(reading.status, GifStatus::kInterlaced);
  EXPECT_TRUE(reading.headerKnown);
  EXPECT_EQ(reading.rows, 0U);
}

TEST(Gif, RejectsWhatIsNotAGif) {
  for (const char* start : {"GIF88a", "gif89a", "\x89PNG\r\n", "GIF89b"}) {
    Bytes file(start, start + 6);
    file.resize(40, 0);
    const Reading reading = ReadGif(file);
    EXPECT_EQ(reading.status, GifStatus::kNotGif) << start;
    EXPECT_FALSE(reading.headerKnown);
  }
  // Too short to identify.
  const Bytes shortFile = {'G', 'I', 'F'};
  EXPECT_EQ(ReadGif(shortFile).status, GifStatus::kTruncated);
  EXPECT_EQ(ReadGif(Bytes{}).status, GifStatus::kTruncated);
}

TEST(Gif, RejectsAScreenOfZeroSize) {
  for (const auto& [width, height] : {std::pair<int, int>{0, 5}, {5, 0}, {0, 0}}) {
    const Bytes file =
        GifFile().Screen(static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height)).End().Bytes();
    const Reading reading = ReadGif(file);
    EXPECT_EQ(reading.status, GifStatus::kBadHeader);
    EXPECT_FALSE(reading.headerKnown);
  }
}

TEST(Gif, RejectsABlockGifDoesNotDefineAndAFileWithNoImage) {
  const std::vector<GifColour> table(2);
  EXPECT_EQ(ReadGif(GifFile().Screen(4, 4, table).Raw({0x00}).Bytes()).status, GifStatus::kBadBlock);
  EXPECT_EQ(ReadGif(GifFile().Screen(4, 4, table).Raw({0x2D}).Bytes()).status, GifStatus::kBadBlock);
  const Reading empty = ReadGif(GifFile().Screen(4, 4, table).Extension(0xFE, {{'a'}}).End().Bytes());
  EXPECT_EQ(empty.status, GifStatus::kNoImage);
  EXPECT_EQ(empty.rows, 0U);
}

TEST(Gif, RejectsCodesThatCannotAppearAndCodeSizesGifDoesNotHave) {
  const std::vector<GifColour> table(4);
  GifImage image;
  image.width = 4;
  image.height = 4;
  const auto withCodes = [&](std::initializer_list<std::uint32_t> codes, unsigned size) {
    bn::test::LzwBits bits;
    for (const std::uint32_t code : codes) {
      bits.Put(code, size);
    }
    const Bytes data = bits.Done();
    return GifFile().Screen(4, 4, table).ImageStart(image, 2).Raw(bn::test::GifBlocks(data)).End().Bytes();
  };
  // After a clear, a code from the table, which is empty.
  EXPECT_EQ(ReadGif(withCodes({4, 6}, 3)).status, GifStatus::kBadData);
  // A code past the next code that the table will add.
  EXPECT_EQ(ReadGif(withCodes({4, 1, 7}, 3)).status, GifStatus::kBadData);
  for (const unsigned size : std::array<unsigned, 5>{0, 1, 9, 12, 255}) {
    const Bytes file =
        GifFile().Screen(4, 4, table).ImageStart(image, size).Raw(bn::test::GifBlocks(Bytes{0, 0})).End().Bytes();
    EXPECT_EQ(ReadGif(file).status, GifStatus::kBadData) << size;
  }
}

TEST(Gif, ReportsAPictureThatEndsTooSoonAndOutputsTheRowsBefore) {
  std::mt19937 random = Repeatable(80);
  const std::vector<GifColour> table = RandomTable(random, 4);
  const GifImage image = RandomImage(random, 10, 10, 4);
  const Bytes wanted = bn::test::PlainGifRows(10, 10, image, table);
  // The end code after half the pixels.
  GifImage half = image;
  half.indices.resize(55);
  const Bytes early = GifFile()
                          .Screen(10, 10, table)
                          .ImageStart(image, 2)
                          .Raw(bn::test::GifBlocks(bn::test::LzwCodes(half.indices, 2, LzwOptions{})))
                          .End()
                          .Bytes();
  const Reading endCode = ReadGif(early);
  EXPECT_EQ(endCode.status, GifStatus::kTruncated);
  EXPECT_EQ(endCode.rows, 5U);
  EXPECT_TRUE(std::equal(endCode.pixels.begin(), endCode.pixels.end(), wanted.begin()));
  // The data's last block with no end code.
  LzwOptions noEnd;
  noEnd.endCode = false;
  const Bytes blocksEnd = GifFile()
                              .Screen(10, 10, table)
                              .ImageStart(image, 2)
                              .Raw(bn::test::GifBlocks(bn::test::LzwCodes(half.indices, 2, noEnd)))
                              .End()
                              .Bytes();
  EXPECT_EQ(ReadGif(blocksEnd).status, GifStatus::kTruncated);
  // The file cut anywhere before the image's last pixel: two bytes of
  // data from the end hold part of its code.
  const Bytes whole = GifFile().Screen(10, 10, table).Image(image, 7).End().Bytes();
  for (std::size_t cut = 0; cut + 8 < whole.size(); ++cut) {
    const Bytes file(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(cut));
    const Reading reading = ReadGif(file);
    EXPECT_EQ(reading.status, GifStatus::kTruncated) << cut;
    EXPECT_TRUE(std::equal(reading.pixels.begin(), reading.pixels.end(), wanted.begin())) << cut;
  }
}

TEST(Gif, ReportsWhenItHasNoRoomForThePicture) {
  std::mt19937 random = Repeatable(90);
  const std::vector<GifColour> table = RandomTable(random, 4);
  const Bytes file = GifFile().Screen(50, 5, table).Image(RandomImage(random, 50, 5, 4)).End().Bytes();
  const Reading rows = ReadGif(file, 4096, 49);
  EXPECT_EQ(rows.status, GifStatus::kNoRoom);
  EXPECT_TRUE(rows.headerKnown);
  EXPECT_EQ(ReadGif(file, 4096, 50, GifReader::kTableBytes - 1).status, GifStatus::kNoRoom);
  EXPECT_EQ(ReadGif(file, 4096, 50).status, GifStatus::kOk);
}

TEST(Gif, ReportsWhenItsSourceFails) {
  std::mt19937 random = Repeatable(91);
  const std::vector<GifColour> table = RandomTable(random, 4);
  const Bytes file = GifFile().Screen(30, 30, table).Image(RandomImage(random, 30, 30, 4), 20).End().Bytes();
  for (std::size_t at = 0; at + 5 < file.size(); at += 11) {
    Bytes tables(GifReader::kTableBytes);
    Bytes rows(30);
    GifReader reader(tables, rows);
    PieceSource source(file, 64);
    source.FailAt(at);
    Rows sink;
    sink.width = 30;
    EXPECT_EQ(reader.Read(source, &sink), GifStatus::kSourceFailed) << at;
  }
}

TEST(Gif, ReadsOnePictureAfterAnother) {
  std::mt19937 random = Repeatable(92);
  Bytes tables(GifReader::kTableBytes);
  Bytes rows(64);
  GifReader reader(tables, rows);
  for (int picture = 0; picture < 6; ++picture) {
    const std::vector<GifColour> table = RandomTable(random, 8);
    const GifImage image = RandomImage(random, 21, 4, 8);
    const bool transparent = picture % 2 == 0;
    GifFile file;
    file.Screen(21, 4, table);
    if (transparent) {
      file.Control(true, 2);
    }
    file.Image(image).End();
    bn::core::MemoryByteSource source(file.Bytes());
    Rows sink;
    sink.width = 21;
    ASSERT_EQ(reader.Read(source, &sink), GifStatus::kOk);
    EXPECT_EQ(sink.pixels, bn::test::PlainGifRows(21, 4, image, table, transparent, 2));
  }
}

TEST(Gif, CountsThePixelsItDecodesForTheImage) {
  std::mt19937 random = Repeatable(51);
  const std::vector<GifColour> table = RandomTable(random, 4);
  struct Place {
    std::uint16_t left, top, width, height;
    std::uint64_t pixels;
  };
  // On a screen 20 by 15. Inside the screen. Past the right edge, and wholly
  // to the right of the screen: `GifReader` decodes those pixels to reach the
  // next row. Past the bottom, and below the screen: `GifReader` decodes no
  // row below the screen's last. Of no width.
  const std::array<Place, 6> places = {Place{3, 4, 10, 6, 60}, Place{15, 2, 9, 10, 90}, Place{25, 3, 6, 6, 36},
                                       Place{5, 12, 4, 9, 12}, Place{2, 15, 6, 6, 0},   Place{4, 4, 0, 6, 0}};
  for (const Place& place : places) {
    GifImage image = RandomImage(random, place.width, place.height, 4);
    image.left = place.left;
    image.top = place.top;
    const Bytes file = GifFile().Screen(20, 15, table).Image(image).End().Bytes();
    const Reading reading = ReadGif(file);
    ASSERT_EQ(reading.status, GifStatus::kOk) << place.left << ' ' << place.top;
    EXPECT_TRUE(reading.imageKnown);
    EXPECT_EQ(reading.imagePixels, place.pixels) << place.left << ' ' << place.top;

    // The header alone reveals nothing about the image.
    GifReader header({}, {});
    bn::core::MemoryByteSource source(file);
    EXPECT_EQ(header.Read(source, nullptr), GifStatus::kOk);
    EXPECT_FALSE(header.ImageKnown());
    EXPECT_EQ(header.ImagePixels(), 0U);
  }
}

TEST(Gif, StopsAtTheScreensLastRow) {
  // `GifReader` reads nothing after the last pixel: more codes, no end code, a
  // broken block, a second image.
  std::mt19937 random = Repeatable(93);
  const std::vector<GifColour> table = RandomTable(random, 4);
  const GifImage image = RandomImage(random, 10, 3, 4);
  GifImage longer = image;
  longer.indices.resize(80, 1);
  LzwOptions noEnd;
  noEnd.endCode = false;
  Bytes file = GifFile()
                   .Screen(10, 3, table)
                   .ImageStart(image, 2)
                   .Raw(bn::test::GifBlocks(bn::test::LzwCodes(longer.indices, 2, noEnd), 255, false))
                   .Raw({0xFF, 0xFF})
                   .Bytes();
  const Reading reading = ReadGif(file);
  EXPECT_EQ(reading.status, GifStatus::kOk);
  EXPECT_EQ(reading.pixels, bn::test::PlainGifRows(10, 3, image, table));
}

}  // namespace
