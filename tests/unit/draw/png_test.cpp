#include "draw/png.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "draw/gray.h"
#include "png_builder.h"
#include "source_fakes.h"

// png_builder.h makes the files for these tests with zlib, and computes the
// expected gray of each pixel from the picture's samples (PlainGray()).

namespace {

using bn::draw::PngColour;
using bn::draw::PngHeader;
using bn::draw::PngReader;
using bn::draw::PngStatus;
using bn::draw::RowPieceSink;
using bn::test::PieceSource;
using bn::test::PngExtras;
using bn::test::PngFile;
using bn::test::PngPicture;

using Bytes = std::vector<std::uint8_t>;

std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

// Keeps every row, and checks that the parts of the rows arrive in order
// without gaps.
class Rows final : public RowPieceSink {
 public:
  void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override {
    EXPECT_EQ(y, count);
    EXPECT_EQ(x, across);
    EXPECT_FALSE(gray.empty());
    EXPECT_LE(x + gray.size(), width);
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    across += static_cast<std::uint32_t>(gray.size());
    if (across == width) {
      across = 0;
      ++count;
    }
  }

  std::uint32_t width = 0;
  std::uint32_t count = 0;
  std::uint32_t across = 0;  // How many pixels of the current row have arrived.
  Bytes pixels;
};

// The result of reading a file.
struct Reading {
  PngStatus status = PngStatus::kOk;
  PngHeader header;
  bool headerKnown = false;
  std::uint32_t rows = 0;
  Bytes pixels;
  std::size_t mostTakenInAStep = 0;
  std::uint32_t passedOver = 0;
  std::uint32_t badPassedOver = 0;
  bool transparent = false;
};

// Reads `file` from a source that returns at most `piece` bytes from each call.
// `PngReader` has `rowBytes` of memory for rows (if 0, as much as the picture
// needs). Checks that each step reads at most MostInputPerStep() bytes.
Reading ReadPng(std::span<const std::uint8_t> file, std::size_t piece = 4096, std::size_t rowBytes = 0) {
  static Bytes window(PngReader::kWindowBytes);
  std::uint32_t width = 0;
  if (rowBytes == 0) {
    PngReader peek({}, {});
    bn::core::MemoryByteSource source(file);
    peek.Read(source, nullptr);
    rowBytes = peek.HeaderKnown() ? static_cast<std::size_t>(PngReader::RowBytesFor(peek.Header())) : 0;
  }
  Bytes rows(rowBytes, 0xA5);
  PngReader reader(window, rows);
  PieceSource source(file, piece);
  Rows sink;
  reader.Begin(source, &sink);
  Reading reading;
  for (;;) {
    if (reader.HeaderKnown()) {
      width = reader.Header().width;
      sink.width = width;
    }
    const std::size_t before = source.Taken();
    const bool more = reader.Step();
    reading.mostTakenInAStep = std::max(reading.mostTakenInAStep, source.Taken() - before);
    EXPECT_LE(source.Taken() - before, PngReader::MostInputPerStep());
    if (!more) {
      break;
    }
  }
  reading.status = reader.Status();
  reading.header = reader.Header();
  reading.headerKnown = reader.HeaderKnown();
  reading.rows = reader.RowsGiven();
  reading.pixels = sink.pixels;
  reading.passedOver = reader.ChunksPassedOver();
  reading.badPassedOver = reader.BadChecksumsPassedOver();
  reading.transparent = reader.Transparent();
  EXPECT_EQ(sink.count, reading.rows);
  EXPECT_EQ(sink.across, 0U) << "part of a row arrived without the rest";
  // After the end, a step changes nothing.
  EXPECT_FALSE(reader.Step());
  EXPECT_EQ(reader.Status(), reading.status);
  return reading;
}

// Returns a picture of the given kind with random samples.
PngPicture RandomPicture(std::mt19937& random, std::uint32_t width, std::uint32_t height, std::uint8_t depth,
                         std::uint8_t colour) {
  PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.depth = depth;
  picture.colour = colour;
  picture.rows.resize(picture.Stride() * height);
  std::uniform_int_distribution<int> byte(0, 255);
  for (auto& value : picture.rows) {
    value = static_cast<std::uint8_t>(byte(random));
  }
  // The unused bits after the last pixel of a row are also random. `PngReader`
  // must ignore them.
  return picture;
}

Bytes Be16(std::initializer_list<std::uint16_t> values) {
  Bytes out;
  for (const std::uint16_t value : values) {
    out.push_back(static_cast<std::uint8_t>(value >> 8U));
    out.push_back(static_cast<std::uint8_t>(value));
  }
  return out;
}

struct Kind {
  std::uint8_t colour;
  std::uint8_t depth;
};

constexpr std::array<Kind, 15> kEveryKind = {{
    {0, 1},
    {0, 2},
    {0, 4},
    {0, 8},
    {0, 16},  // gray
    {2, 8},
    {2, 16},  // color
    {3, 1},
    {3, 2},
    {3, 4},
    {3, 8},  // palette
    {4, 8},
    {4, 16},  // gray with alpha
    {6, 8},
    {6, 16},  // color with alpha
}};

constexpr std::array<std::uint8_t, 7> kEveryFilter = {0, 1, 2, 3, 4, 4, 1};

// Returns the data of a `PLTE` chunk with `entries` random colors, and adds the
// colors to `extras`.
Bytes RandomPalette(std::mt19937& random, std::size_t entries, PngExtras& extras) {
  Bytes chunk;
  std::uniform_int_distribution<int> byte(0, 255);
  for (std::size_t entry = 0; entry < entries; ++entry) {
    const std::array<std::uint8_t, 3> colour = {static_cast<std::uint8_t>(byte(random)),
                                                static_cast<std::uint8_t>(byte(random)),
                                                static_cast<std::uint8_t>(byte(random))};
    extras.palette.push_back(colour);
    chunk.insert(chunk.end(), colour.begin(), colour.end());
  }
  return chunk;
}

TEST(Gray, OverWhiteIsTheNearestGrayForEveryGrayAndAlpha) {
  for (unsigned gray = 0; gray < 256; ++gray) {
    for (unsigned alpha = 0; alpha < 256; ++alpha) {
      ASSERT_EQ(bn::draw::OverWhite(static_cast<std::uint8_t>(gray), static_cast<std::uint8_t>(alpha)),
                bn::test::PlainOverWhite(gray, alpha))
          << gray << " " << alpha;
    }
  }
  EXPECT_EQ(bn::draw::OverWhite(0, 255), 0);
  EXPECT_EQ(bn::draw::OverWhite(0, 0), 255);
  EXPECT_EQ(bn::draw::OverWhite(0, 128), 127);
}

TEST(Png, ReadsTheHeaderAloneWithNoMemory) {
  const Bytes file = PngFile().Header(640, 480, 8, 2).Add("tEXt", {'a'}).End().Bytes();
  PngReader reader({}, {});
  PieceSource source(file, 3);
  EXPECT_EQ(reader.Read(source, nullptr), PngStatus::kOk);
  ASSERT_TRUE(reader.HeaderKnown());
  EXPECT_EQ(reader.Header().width, 640U);
  EXPECT_EQ(reader.Header().height, 480U);
  EXPECT_EQ(reader.Header().depth, 8);
  EXPECT_EQ(reader.Header().colour, PngColour::kRgb);
  EXPECT_FALSE(reader.Header().interlaced);
  // The signature, and the header's start, data, and CRC.
  EXPECT_EQ(source.Taken(), 8U + 8U + 13U + 4U);
  EXPECT_EQ(reader.RowsGiven(), 0U);
}

TEST(Png, DecodesEveryKindOfPictureToTheGrayItLooks) {
  std::mt19937 random = Repeatable(1);
  for (const Kind kind : kEveryKind) {
    for (const std::uint32_t width : {1U, 2U, 3U, 7U, 8U, 9U, 31U, 64U}) {
      SCOPED_TRACE(testing::Message() << "color " << int{kind.colour} << " depth " << int{kind.depth} << " width "
                                      << width);
      const PngPicture picture = RandomPicture(random, width, 9, kind.depth, kind.colour);
      PngExtras extras;
      std::vector<std::pair<std::string_view, Bytes>> before;
      if (kind.colour == 3) {
        before.emplace_back("PLTE", RandomPalette(random, std::size_t{1} << kind.depth, extras));
      }
      const Bytes file = bn::test::PngFor(picture, kEveryFilter, before);
      const Reading reading = ReadPng(file);
      ASSERT_EQ(reading.status, PngStatus::kOk) << PngStatusName(reading.status);
      EXPECT_EQ(reading.rows, 9U);
      EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, extras));
      EXPECT_EQ(reading.transparent, kind.colour == 4 || kind.colour == 6);
    }
  }
}

TEST(Png, ReversesEachFilterOnItsOwn) {
  std::mt19937 random = Repeatable(2);
  for (const Kind kind : kEveryKind) {
    for (std::uint8_t filter = 0; filter <= 4; ++filter) {
      const PngPicture picture = RandomPicture(random, 13, 5, kind.depth, kind.colour);
      PngExtras extras;
      std::vector<std::pair<std::string_view, Bytes>> before;
      if (kind.colour == 3) {
        before.emplace_back("PLTE", RandomPalette(random, 256, extras));
      }
      const std::array<std::uint8_t, 1> filters = {filter};
      const Reading reading = ReadPng(bn::test::PngFor(picture, filters, before));
      ASSERT_EQ(reading.status, PngStatus::kOk);
      EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, extras))
          << "color " << int{kind.colour} << " depth " << int{kind.depth} << " filter " << int{filter};
    }
  }
}

TEST(Png, ReversesEachFilterAcrossThePiecesThatARowArrivesIn) {
  // `PngReader` decodes each of these rows in at least three pieces. Some
  // pieces end inside a pixel of 3, 6, or 8 bytes, so the filters need the
  // previous pixel, in this row and the row above, from an earlier piece.
  std::mt19937 random = Repeatable(21);
  for (const Kind kind : kEveryKind) {
    PngPicture sized;
    sized.depth = kind.depth;
    sized.colour = kind.colour;
    const auto bits = static_cast<std::uint32_t>(sized.Samples() * kind.depth);
    for (std::uint8_t filter = 0; filter <= 4; ++filter) {
      const PngPicture picture = RandomPicture(random, ((2500U * 8U) / bits) + 1U, 4, kind.depth, kind.colour);
      ASSERT_GT(picture.Stride(), 2 * PngReader::kRowBytesPerStep);
      PngExtras extras;
      std::vector<std::pair<std::string_view, Bytes>> before;
      if (kind.colour == 3) {
        before.emplace_back("PLTE", RandomPalette(random, 256, extras));
      }
      const std::array<std::uint8_t, 1> filters = {filter};
      const Reading reading = ReadPng(bn::test::PngFor(picture, filters, before));
      ASSERT_EQ(reading.status, PngStatus::kOk);
      EXPECT_TRUE(reading.pixels == bn::test::PlainGray(picture, extras))
          << "color " << int{kind.colour} << " depth " << int{kind.depth} << " filter " << int{filter};
    }
  }
}

TEST(Png, StretchesFewBitsOfGraySoTheLargestIsWhite) {
  PngPicture picture;
  picture.width = 4;
  picture.height = 1;
  picture.depth = 2;
  picture.colour = 0;
  picture.rows = {0b00011011};  // 0, 1, 2, 3
  const std::array<std::uint8_t, 1> none = {0};
  const Reading reading = ReadPng(bn::test::PngFor(picture, none));
  EXPECT_EQ(reading.pixels, (Bytes{0, 85, 170, 255}));
}

TEST(Png, UsesTheHighByteOfSixteenBitSamples) {
  PngPicture picture;
  picture.width = 2;
  picture.height = 1;
  picture.depth = 16;
  picture.colour = 0;
  picture.rows = {0x12, 0xFF, 0xAB, 0x00};
  const std::array<std::uint8_t, 1> none = {0};
  EXPECT_EQ(ReadPng(bn::test::PngFor(picture, none)).pixels, (Bytes{0x12, 0xAB}));
}

TEST(Png, CompositesWhatIsNotOpaqueOverWhite) {
  PngPicture picture;
  picture.width = 3;
  picture.height = 1;
  picture.depth = 8;
  picture.colour = 4;
  picture.rows = {0, 255, 0, 0, 100, 128};  // Opaque black, transparent black, and 100 at half opacity.
  const std::array<std::uint8_t, 1> none = {0};
  const Reading reading = ReadPng(bn::test::PngFor(picture, none));
  EXPECT_EQ(reading.pixels, (Bytes{0, 255, bn::test::PlainOverWhite(100, 128)}));
  EXPECT_TRUE(reading.transparent);
}

TEST(Png, UsesAGrayOrColorThatMarksTransparentPixels) {
  std::mt19937 random = Repeatable(3);
  for (const Kind kind : kEveryKind) {
    if (kind.colour != 0 && kind.colour != 2) {
      continue;
    }
    PngPicture picture = RandomPicture(random, 16, 4, kind.depth, kind.colour);
    // The key is the color of the first pixel, so at least one pixel matches.
    PngExtras extras;
    extras.hasKey = true;
    Bytes chunk;
    for (std::size_t sample = 0; sample < picture.Samples(); ++sample) {
      extras.key[sample] = picture.Sample(0, sample);
      const Bytes value = Be16({static_cast<std::uint16_t>(extras.key[sample])});
      chunk.insert(chunk.end(), value.begin(), value.end());
    }
    const Reading reading = ReadPng(bn::test::PngFor(picture, kEveryFilter, {{"tRNS", chunk}}));
    ASSERT_EQ(reading.status, PngStatus::kOk);
    EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, extras)) << int{kind.colour} << " " << int{kind.depth};
    EXPECT_EQ(reading.pixels[0], 255);
    EXPECT_TRUE(reading.transparent);
  }
}

TEST(Png, ComparesAKeyOfSixteenBitsWhole) {
  // The high bytes of both pixels match the key, but only one pixel matches all
  // of it.
  PngPicture picture;
  picture.width = 2;
  picture.height = 1;
  picture.depth = 16;
  picture.colour = 0;
  picture.rows = {0x40, 0x01, 0x40, 0x02};
  const std::array<std::uint8_t, 1> none = {0};
  const Reading reading = ReadPng(bn::test::PngFor(picture, none, {{"tRNS", Be16({0x4002})}}));
  EXPECT_EQ(reading.pixels, (Bytes{0x40, 255}));
}

TEST(Png, ComparesAKeyOfSixteenBitsWithSamplesOfEight) {
  // The first sample equals the low byte of the first key, but not the key.
  PngPicture picture;
  picture.width = 2;
  picture.height = 1;
  picture.depth = 8;
  picture.colour = 0;
  picture.rows = {0x40, 0x41};
  const std::array<std::uint8_t, 1> none = {0};
  EXPECT_EQ(ReadPng(bn::test::PngFor(picture, none, {{"tRNS", Be16({0x0140})}})).pixels, (Bytes{0x40, 0x41}));
  EXPECT_EQ(ReadPng(bn::test::PngFor(picture, none, {{"tRNS", Be16({0x0040})}})).pixels, (Bytes{255, 0x41}));
}

TEST(Png, ComparesEverySampleOfAColorWithTheKey) {
  // Each pixel but the last differs from the key in one sample.
  PngPicture picture;
  picture.width = 4;
  picture.height = 1;
  picture.depth = 8;
  picture.colour = 2;
  picture.rows = {0, 20, 30, 10, 0, 30, 10, 20, 0, 10, 20, 30};
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes pixels = ReadPng(bn::test::PngFor(picture, none, {{"tRNS", Be16({10, 20, 30})}})).pixels;
  ASSERT_EQ(pixels.size(), 4U);
  EXPECT_LT(pixels[0], 255);
  EXPECT_LT(pixels[1], 255);
  EXPECT_LT(pixels[2], 255);
  EXPECT_EQ(pixels[3], 255);
}

TEST(Png, AppliesAlphasToAPalettesEntries) {
  std::mt19937 random = Repeatable(4);
  for (const std::uint8_t depth : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{4}, std::uint8_t{8}}) {
    const PngPicture picture = RandomPicture(random, 20, 6, depth, 3);
    PngExtras extras;
    const Bytes palette = RandomPalette(random, std::size_t{1} << depth, extras);
    // Only some of the entries have an alpha value.
    extras.alphas.resize(std::max<std::size_t>(1, extras.palette.size() / 2));
    std::uniform_int_distribution<int> byte(0, 255);
    for (auto& alpha : extras.alphas) {
      alpha = static_cast<std::uint8_t>(byte(random));
    }
    const Reading reading =
        ReadPng(bn::test::PngFor(picture, kEveryFilter, {{"PLTE", palette}, {"tRNS", extras.alphas}}));
    ASSERT_EQ(reading.status, PngStatus::kOk);
    EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, extras)) << int{depth};
    EXPECT_TRUE(reading.transparent);
  }
}

TEST(Png, DecodesAnIndexPastThePalettesEndAsBlack) {
  PngPicture picture;
  picture.width = 3;
  picture.height = 1;
  picture.depth = 8;
  picture.colour = 3;
  picture.rows = {0, 1, 200};
  const std::array<std::uint8_t, 1> none = {0};
  const Reading reading = ReadPng(bn::test::PngFor(picture, none, {{"PLTE", Bytes{255, 255, 255, 10, 10, 10}}}));
  ASSERT_EQ(reading.status, PngStatus::kOk);
  EXPECT_EQ(reading.pixels, (Bytes{255, 10, 0}));
}

TEST(Png, SkipsTransparencyItCannotUse) {
  std::mt19937 random = Repeatable(5);
  PngPicture picture = RandomPicture(random, 5, 2, 8, 0);
  picture.rows[0] = 7;
  const std::array<std::uint8_t, 1> none = {0};
  const PngExtras plain;
  // A chunk of the wrong length for a gray picture, and then a second chunk
  // after a valid one.
  Reading reading = ReadPng(bn::test::PngFor(picture, none, {{"tRNS", Bytes{0, 7, 0}}}));
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, plain));
  EXPECT_EQ(reading.passedOver, 1U);
  EXPECT_FALSE(reading.transparent);
  PngExtras keyed;
  keyed.hasKey = true;
  keyed.key[0] = 7;
  reading = ReadPng(bn::test::PngFor(picture, none, {{"tRNS", Be16({7})}, {"tRNS", Be16({9})}}));
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, keyed));
  EXPECT_EQ(reading.passedOver, 1U);
  // Alphas before the palette, and more alphas than the palette has entries.
  PngPicture indexed = RandomPicture(random, 5, 2, 1, 3);
  PngExtras extras;
  const Bytes palette = RandomPalette(random, 2, extras);
  reading = ReadPng(bn::test::PngFor(indexed, none, {{"tRNS", Bytes{0}}, {"PLTE", palette}, {"tRNS", Bytes{0, 0, 0}}}));
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(indexed, extras));
  EXPECT_EQ(reading.passedOver, 2U);
  EXPECT_FALSE(reading.transparent);
  // A `tRNS` chunk in a picture with alpha samples.
  const PngPicture alpha = RandomPicture(random, 5, 2, 8, 4);
  reading = ReadPng(bn::test::PngFor(alpha, none, {{"tRNS", Be16({0})}}));
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(alpha, plain));
  EXPECT_EQ(reading.passedOver, 1U);
}

TEST(Png, SkipsAPaletteInAPictureOfAnotherKind) {
  std::mt19937 random = Repeatable(6);
  for (const std::uint8_t colour : {std::uint8_t{0}, std::uint8_t{2}, std::uint8_t{4}, std::uint8_t{6}}) {
    const PngPicture picture = RandomPicture(random, 6, 3, 8, colour);
    PngExtras unused;
    const Bytes palette = RandomPalette(random, 3, unused);
    const std::array<std::uint8_t, 1> none = {0};
    const Reading reading = ReadPng(bn::test::PngFor(picture, none, {{"PLTE", palette}}));
    ASSERT_EQ(reading.status, PngStatus::kOk);
    EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, PngExtras{}));
    EXPECT_EQ(reading.passedOver, 1U);
  }
}

TEST(Png, ProducesTheSameRowsHoweverTheFileIsSplit) {
  std::mt19937 random = Repeatable(7);
  const PngPicture picture = RandomPicture(random, 50, 40, 8, 6);
  const Bytes filtered = bn::test::FilterPngRows(picture, kEveryFilter);
  const Bytes stream = bn::test::ZlibStream(filtered, 1);
  const Bytes expected = bn::test::PlainGray(picture, PngExtras{});
  for (const std::size_t chunk : {1UL, 2UL, 3UL, 100UL, 1024UL, 8192UL}) {
    for (const unsigned empty : {0U, 1U, 2U}) {
      PngFile file;
      file.Header(50, 40, 8, 6).Add("tEXt", {'h', 'i'}).Data(stream, chunk, empty).End();
      for (const std::size_t piece : {1UL, 5UL, 4096UL}) {
        const Reading reading = ReadPng(file.Bytes(), piece);
        ASSERT_EQ(reading.status, PngStatus::kOk) << chunk << " " << empty << " " << piece;
        EXPECT_EQ(reading.pixels, expected) << chunk << " " << empty << " " << piece;
      }
    }
  }
}

TEST(Png, RejectsMoreEmptyDataChunksInARowThanAnEncoderWouldWrite) {
  std::mt19937 random = Repeatable(8);
  const PngPicture picture = RandomPicture(random, 20, 20, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none));
  PngFile file;
  file.Header(20, 20, 8, 0).Data(stream, 10, PngReader::kMaxEmptyChunksInARow + 1).End();
  EXPECT_EQ(ReadPng(file.Bytes()).status, PngStatus::kBadData);
  // One empty chunk before the data is valid.
  PngFile first;
  first.Header(20, 20, 8, 0).Add("IDAT", std::span<const std::uint8_t>()).Data(stream).End();
  EXPECT_EQ(ReadPng(first.Bytes()).status, PngStatus::kOk);
}

TEST(Png, KeepsAStepWithinItsBoundForDataInOneByteChunks) {
  // Chunks of one byte, with the most empty chunks between them, give each byte
  // of data its largest cost. The rows are longer than kRowBytesPerStep.
  std::mt19937 random = Repeatable(9);
  const PngPicture picture = RandomPicture(random, 3000, 3, 8, 2);
  const std::array<std::uint8_t, 1> none = {0};
  // Level 0 stores the data, so each byte of it is a byte of a row.
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none), 0);
  PngFile file;
  file.Header(3000, 3, 8, 2).Data(stream, 1, PngReader::kMaxEmptyChunksInARow).End();
  const Reading reading = ReadPng(file.Bytes(), 4096);
  ASSERT_EQ(reading.status, PngStatus::kOk);
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, PngExtras{}));
  // The step must come near what this file allows. Each byte of a row costs 37
  // bytes of the file: the byte itself, and three chunk boundaries of 12 bytes.
  EXPECT_LE(reading.mostTakenInAStep, PngReader::MostInputPerStep());
  EXPECT_GT(reading.mostTakenInAStep, PngReader::kRowBytesPerStep * 36);
}

TEST(Png, SkipsALongChunkAPieceAtATime) {
  std::mt19937 random = Repeatable(10);
  const PngPicture picture = RandomPicture(random, 8, 8, 8, 0);
  const Bytes text(100000, 'x');
  const std::array<std::uint8_t, 1> none = {0};
  const Reading reading = ReadPng(bn::test::PngFor(picture, none, {{"zTXt", text}}));
  ASSERT_EQ(reading.status, PngStatus::kOk);
  EXPECT_LE(reading.mostTakenInAStep, PngReader::kChunkBytes + 4);
  EXPECT_EQ(reading.passedOver, 1U);
}

TEST(Png, RejectsInterlacedRowsButReadsTheirHeader) {
  const Bytes file = PngFile().Header(10, 10, 8, 0, 1).Data(bn::test::ZlibStream(Bytes(200, 0))).End().Bytes();
  const Reading reading = ReadPng(file, 4096, 4096);
  EXPECT_EQ(reading.status, PngStatus::kInterlaced);
  EXPECT_TRUE(reading.headerKnown);
  EXPECT_TRUE(reading.header.interlaced);
  EXPECT_EQ(reading.rows, 0U);
  // Without a sink, the reading succeeds.
  PngReader reader({}, {});
  bn::core::MemoryByteSource source(file);
  EXPECT_EQ(reader.Read(source, nullptr), PngStatus::kOk);
  EXPECT_TRUE(reader.Header().interlaced);
}

TEST(Png, RejectsWhatIsNotAPng) {
  EXPECT_EQ(ReadPng(Bytes{}, 4096, 1).status, PngStatus::kNotPng);
  EXPECT_EQ(ReadPng(Bytes{0x89, 'P', 'N', 'G'}, 4096, 1).status, PngStatus::kNotPng);
  // A signature with any one byte changed.
  for (std::size_t at = 0; at < 8; ++at) {
    Bytes file = PngFile().Header(1, 1, 8, 0).Bytes();
    file[at] = static_cast<std::uint8_t>(file[at] ^ 0x20U);
    EXPECT_EQ(ReadPng(file, 4096, 1).status, PngStatus::kNotPng) << at;
  }
}

TEST(Png, RejectsAHeaderPngDoesNotAllow) {
  const auto status = [](const Bytes& header) {
    return ReadPng(PngFile().Add("IHDR", header).End().Bytes(), 4096, 1).status;
  };
  using bn::test::PngHeaderBytes;
  EXPECT_EQ(status(PngHeaderBytes(0, 1, 8, 0)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(1, 0, 8, 0)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(0x80000000U, 1, 8, 0)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(1, 1, 3, 0)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(1, 1, 4, 2)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(1, 1, 16, 3)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(1, 1, 8, 5)), PngStatus::kBadHeader);
  EXPECT_EQ(status(PngHeaderBytes(1, 1, 8, 0, 2)), PngStatus::kBadHeader);
  Bytes compressed = PngHeaderBytes(1, 1, 8, 0);
  compressed[10] = 1;
  EXPECT_EQ(status(compressed), PngStatus::kBadHeader);
  Bytes filtered = PngHeaderBytes(1, 1, 8, 0);
  filtered[11] = 1;
  EXPECT_EQ(status(filtered), PngStatus::kBadHeader);
  // A header of the wrong length, and another chunk before the header.
  EXPECT_EQ(status(Bytes(12, 1)), PngStatus::kBadHeader);
  EXPECT_EQ(ReadPng(PngFile().Add("tEXt", {'a'}).Header(1, 1, 8, 0).Bytes(), 4096, 1).status, PngStatus::kBadHeader);
  // `PngReader` accepts a header with the largest side, and then has no memory
  // for the rows.
  EXPECT_EQ(status(PngHeaderBytes(0x7FFFFFFF, 1, 1, 0)), PngStatus::kNoRoom);
}

TEST(Png, RejectsAChunkThePictureNeedsWithAWrongChecksum) {
  std::mt19937 random = Repeatable(11);
  const PngPicture picture = RandomPicture(random, 30, 30, 8, 3);
  PngExtras extras;
  const Bytes palette = RandomPalette(random, 256, extras);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none));
  const Bytes header = bn::test::PngHeaderBytes(30, 30, 8, 3);
  EXPECT_EQ(ReadPng(PngFile().Add("IHDR", header, true).Bytes(), 4096, 1).status, PngStatus::kBadChecksum);
  EXPECT_EQ(ReadPng(PngFile().Add("IHDR", header).Add("PLTE", palette, true).Data(stream).End().Bytes()).status,
            PngStatus::kBadChecksum);
  // The first of two data chunks has a wrong CRC.
  PngFile spoiled;
  spoiled.Add("IHDR", header).Add("PLTE", palette);
  spoiled.Add("IDAT", std::span(stream).first(stream.size() / 2), true);
  spoiled.Add("IDAT", std::span(stream).subspan(stream.size() / 2)).End();
  const Reading reading = ReadPng(spoiled.Bytes());
  EXPECT_EQ(reading.status, PngStatus::kBadChecksum);
  EXPECT_LT(reading.rows, 30U);
}

TEST(Png, SkipsAChunkItDoesNotNeedThatHasAWrongChecksum) {
  std::mt19937 random = Repeatable(12);
  const PngPicture picture = RandomPicture(random, 30, 3, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  PngFile file;
  file.Header(30, 3, 8, 0).Add("tRNS", Be16({picture.rows[0]}), true).Add("tEXt", {'a', 'b'}, true);
  file.Data(bn::test::ZlibStream(bn::test::FilterPngRows(picture, none))).End();
  const Reading reading = ReadPng(file.Bytes());
  ASSERT_EQ(reading.status, PngStatus::kOk);
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, PngExtras{}));
  EXPECT_EQ(reading.passedOver, 2U);
  EXPECT_EQ(reading.badPassedOver, 2U);
  EXPECT_FALSE(reading.transparent);
}

TEST(Png, RejectsChunksPngDoesNotAllow) {
  const Bytes stream = bn::test::ZlibStream(Bytes(2, 0));
  const auto status = [&](PngFile& file) { return ReadPng(file.Data(stream).End().Bytes(), 4096, 4096).status; };
  PngFile twoHeaders;
  twoHeaders.Header(1, 1, 8, 0).Header(1, 1, 8, 0);
  EXPECT_EQ(status(twoHeaders), PngStatus::kBadChunk);
  PngFile badName;
  badName.Header(1, 1, 8, 0).Add("tE1t", {'a'});
  EXPECT_EQ(status(badName), PngStatus::kBadChunk);
  PngFile twoPalettes;
  twoPalettes.Header(1, 1, 8, 3).Add("PLTE", {1, 2, 3}).Add("PLTE", {1, 2, 3});
  EXPECT_EQ(status(twoPalettes), PngStatus::kBadChunk);
  for (const std::size_t length : {0UL, 4UL, 771UL}) {
    PngFile wrong;
    wrong.Header(1, 1, 8, 3).Add("PLTE", Bytes(length, 9));
    EXPECT_EQ(status(wrong), PngStatus::kBadChunk) << length;
  }
  PngFile noPalette;
  noPalette.Header(1, 1, 8, 3);
  EXPECT_EQ(status(noPalette), PngStatus::kNoPalette);
  PngFile unknown;
  unknown.Header(1, 1, 8, 0).Add("ABCD", {1});
  EXPECT_EQ(status(unknown), PngStatus::kUnknownChunk);
  PngFile ancillary;
  ancillary.Header(1, 1, 8, 0).Add("abcd", {1}).Add("vpAg", {1, 2});
  EXPECT_EQ(status(ancillary), PngStatus::kOk);
  // A chunk longer than PNG allows.
  Bytes huge = PngFile().Header(1, 1, 8, 0).Bytes();
  bn::test::PutBe32(huge, 0x80000000U);
  huge.insert(huge.end(), {'t', 'E', 'X', 't'});
  EXPECT_EQ(ReadPng(huge, 4096, 4096).status, PngStatus::kBadChunk);
  // A data chunk that is also too long, after a valid data chunk with half of
  // the data.
  std::mt19937 random = Repeatable(19);
  const PngPicture picture = RandomPicture(random, 100, 20, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes rows = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none), 0);
  Bytes longData = PngFile().Header(100, 20, 8, 0).Add("IDAT", std::span(rows).first(rows.size() / 2)).Bytes();
  bn::test::PutBe32(longData, 0x80000000U);
  longData.insert(longData.end(), {'I', 'D', 'A', 'T'});
  const Reading reading = ReadPng(longData);
  EXPECT_EQ(reading.status, PngStatus::kBadChunk);
  EXPECT_LT(reading.rows, 20U);
}

TEST(Png, ReadsDataOnlyFromConsecutiveDataChunks) {
  // A text chunk splits the data, which PNG does not allow. The data ends where
  // the text chunk begins.
  std::mt19937 random = Repeatable(20);
  const PngPicture picture = RandomPicture(random, 60, 30, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none), 0);
  PngFile file;
  file.Header(60, 30, 8, 0).Add("IDAT", std::span(stream).first(stream.size() / 2));
  file.Add("tEXt", Bytes(500, 'x')).Add("IDAT", std::span(stream).subspan(stream.size() / 2)).End();
  const Reading reading = ReadPng(file.Bytes());
  EXPECT_EQ(reading.status, PngStatus::kTruncated);
  EXPECT_GT(reading.rows, 0U);
  EXPECT_LT(reading.rows, 30U);
  const Bytes expected = bn::test::PlainGray(picture, PngExtras{});
  EXPECT_TRUE(std::equal(reading.pixels.begin(), reading.pixels.end(), expected.begin()));
}

TEST(Png, ReportsAPictureThatEndsTooSoon) {
  std::mt19937 random = Repeatable(13);
  const PngPicture picture = RandomPicture(random, 40, 40, 8, 2);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none), 0);
  const Bytes whole = PngFile().Header(40, 40, 8, 2).Data(stream, 1000).End().Bytes();
  const Bytes expected = bn::test::PlainGray(picture, PngExtras{});
  // The file is empty, or ends inside the data.
  for (std::size_t length = 0; length + 40 < whole.size(); length += 97) {
    const Bytes cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
    const Reading reading = ReadPng(cut, 4096, 8192);
    const bool signature = length >= 8;
    EXPECT_EQ(reading.status, signature ? PngStatus::kTruncated : PngStatus::kNotPng) << length;
    EXPECT_LT(reading.rows, 40U);
    EXPECT_TRUE(std::equal(reading.pixels.begin(), reading.pixels.end(), expected.begin())) << length;
  }
  // The compressed data is complete, but has one row too few.
  const Reading shorter = ReadPng(PngFile().Header(40, 41, 8, 2).Data(stream).End().Bytes());
  EXPECT_EQ(shorter.status, PngStatus::kTruncated);
  EXPECT_EQ(shorter.rows, 40U);
  // `IEND` comes before any data.
  EXPECT_EQ(ReadPng(PngFile().Header(1, 1, 8, 0).End().Bytes(), 4096, 4096).status, PngStatus::kTruncated);
  // A file without `IEND` is valid if it has every row.
  const Bytes noEnd = PngFile().Header(40, 40, 8, 2).Data(stream, 1000).Bytes();
  EXPECT_EQ(ReadPng(noEnd).status, PngStatus::kOk);
}

TEST(Png, RejectsDataPngDoesNotAllow) {
  std::mt19937 random = Repeatable(14);
  const PngPicture picture = RandomPicture(random, 10, 10, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  Bytes filtered = bn::test::FilterPngRows(picture, none);
  const Bytes stream = bn::test::ZlibStream(filtered);
  // zlib's header with another method, a window that is too large, a wrong
  // check, and a preset dictionary.
  for (const auto& [first, second] :
       std::vector<std::pair<std::uint8_t, std::uint8_t>>{{0x79, 0x9C}, {0x88, 0x98}, {0x78, 0x9D}, {0x78, 0xBB}}) {
    Bytes changed = stream;
    changed[0] = first;
    changed[1] = second;
    EXPECT_EQ(ReadPng(PngFile().Header(10, 10, 8, 0).Data(changed).End().Bytes()).status, PngStatus::kBadData)
        << int{first} << " " << int{second};
  }
  // A DEFLATE block of an undefined type.
  Bytes broken = stream;
  broken[2] = 0x07;
  EXPECT_EQ(ReadPng(PngFile().Header(10, 10, 8, 0).Data(broken).End().Bytes()).status, PngStatus::kBadData);
  // The fifth row has a filter that PNG does not define.
  filtered[(picture.Stride() + 1) * 4] = 5;
  const Reading reading = ReadPng(PngFile().Header(10, 10, 8, 0).Data(bn::test::ZlibStream(filtered)).End().Bytes());
  EXPECT_EQ(reading.status, PngStatus::kBadData);
  EXPECT_EQ(reading.rows, 4U);
}

TEST(Png, ReportsWhenItHasNoRoomForThePicture) {
  std::mt19937 random = Repeatable(15);
  const PngPicture picture = RandomPicture(random, 100, 2, 16, 6);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes file = bn::test::PngFor(picture, none);
  PngHeader header;
  header.width = 100;
  header.height = 2;
  header.depth = 16;
  header.colour = PngColour::kRgba;
  const std::uint64_t needed = PngReader::RowBytesFor(header);
  // The row, and a piece as long as the row and its filter byte.
  EXPECT_EQ(needed, 800U + 801U);
  EXPECT_EQ(ReadPng(file, 4096, needed - 1).status, PngStatus::kNoRoom);
  EXPECT_EQ(ReadPng(file, 4096, needed).status, PngStatus::kOk);
  // For a longer row, the piece is kRowBytesPerStep.
  header.depth = 8;
  header.width = 3840;
  EXPECT_EQ(PngReader::RowBytesFor(header), 16384U);
  // A row that has more pixels than bytes needs no more memory, because
  // `PngReader` passes its grays to the sink in pieces.
  header.width = 100;
  header.depth = 1;
  header.colour = PngColour::kGray;
  EXPECT_EQ(PngReader::RowBytesFor(header), 13U + 14U);
  header.depth = 3;
  EXPECT_EQ(PngReader::RowBytesFor(header), 0U);
  // A window that is one byte too small.
  Bytes small(PngReader::kWindowBytes - 1);
  Bytes rows(needed);
  PngReader reader(small, rows);
  bn::core::MemoryByteSource source(file);
  Rows sink;
  sink.width = 100;
  EXPECT_EQ(reader.Read(source, &sink), PngStatus::kNoRoom);
}

TEST(Png, ReadsAShortRowInOneStepIfTheMemoryHasThreeBytesToSpare) {
  // The reader begins up to three bytes into its piece. How many depends on the
  // width and on the address of the memory.
  constexpr std::uint32_t kHeight = 20;
  std::mt19937 random = Repeatable(18);
  static Bytes window(PngReader::kWindowBytes);
  for (const std::uint32_t width : {8U, 9U, 10U, 11U, 40U}) {
    const PngPicture picture = RandomPicture(random, width, kHeight, 8, 0);
    const std::array<std::uint8_t, 5> filters = {0, 1, 2, 3, 4};
    const Bytes file = bn::test::PngFor(picture, filters);
    const auto needed = static_cast<std::size_t>(PngReader::RowBytesFor({width, kHeight, 8, PngColour::kGray, false}));
    Bytes memory(needed + 6);
    for (std::size_t offset = 0; offset < 4; ++offset) {
      PngReader reader(window, std::span(memory).subspan(offset, needed + 3));
      bn::core::MemoryByteSource source(file);
      Rows sink;
      sink.width = width;
      reader.Begin(source, &sink);
      unsigned steps = 0;  // From the end of the first row to the end of the one before the last.
      while (reader.Step()) {
        steps += reader.RowsGiven() > 1 && reader.RowsGiven() < kHeight ? 1U : 0U;
      }
      EXPECT_EQ(reader.Status(), PngStatus::kOk) << width << " at " << offset;
      EXPECT_EQ(sink.pixels, picture.rows) << width << " at " << offset;
      EXPECT_EQ(steps, kHeight - 2U) << width << " at " << offset;
    }
  }
}

TEST(Png, ReportsWhenItsSourceFails) {
  std::mt19937 random = Repeatable(16);
  const PngPicture picture = RandomPicture(random, 30, 30, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes file = bn::test::PngFor(picture, none, {}, 100);
  static Bytes window(PngReader::kWindowBytes);
  for (std::size_t at = 0; at + 40 < file.size(); at += 37) {
    Bytes rows(static_cast<std::size_t>(PngReader::RowBytesFor({30, 30, 8, PngColour::kGray, false})));
    PngReader reader(window, rows);
    PieceSource source(file, 64);
    source.FailAt(at);
    Rows sink;
    sink.width = 30;
    EXPECT_EQ(reader.Read(source, &sink), PngStatus::kSourceFailed) << at;
  }
}

TEST(Png, ReadsOnePictureAfterAnother) {
  std::mt19937 random = Repeatable(17);
  static Bytes window(PngReader::kWindowBytes);
  Bytes rows(65536);
  PngReader reader(window, rows);
  for (const Kind kind : kEveryKind) {
    const PngPicture picture = RandomPicture(random, 21, 4, kind.depth, kind.colour);
    PngExtras extras;
    std::vector<std::pair<std::string_view, Bytes>> before;
    if (kind.colour == 3) {
      before.emplace_back("PLTE", RandomPalette(random, 3, extras));
    }
    const Bytes file = bn::test::PngFor(picture, kEveryFilter, before);
    bn::core::MemoryByteSource source(file);
    Rows sink;
    sink.width = 21;
    ASSERT_EQ(reader.Read(source, &sink), PngStatus::kOk);
    EXPECT_EQ(sink.pixels, bn::test::PlainGray(picture, extras));
  }
}

TEST(Png, ChecksEveryChunkOfItsDataAfterItsLastRow) {
  std::mt19937 random = Repeatable(21);
  const PngPicture picture = RandomPicture(random, 30, 10, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none));
  const Bytes expected = bn::test::PlainGray(picture, PngExtras{});
  // The only data chunk has a wrong CRC.
  PngFile one;
  one.Header(30, 10, 8, 0).Add("IDAT", stream, true).End();
  Reading reading = ReadPng(one.Bytes());
  EXPECT_EQ(reading.status, PngStatus::kBadChecksum);
  EXPECT_EQ(reading.pixels, expected);
  // The last data chunk, which holds only zlib's checksum, has a wrong CRC.
  PngFile last;
  last.Header(30, 10, 8, 0).Add("IDAT", std::span(stream).first(stream.size() - 4));
  last.Add("IDAT", std::span(stream).last(4), true).End();
  reading = ReadPng(last.Bytes());
  EXPECT_EQ(reading.status, PngStatus::kBadChecksum);
  EXPECT_EQ(reading.pixels, expected);
  // A data chunk after the end of the compressed data has a wrong CRC.
  PngFile after;
  after.Header(30, 10, 8, 0).Data(stream).Add("IDAT", {1, 2, 3}, true).End();
  reading = ReadPng(after.Bytes());
  EXPECT_EQ(reading.status, PngStatus::kBadChecksum);
  EXPECT_EQ(reading.pixels, expected);
  // After the rows, a data chunk that is longer than PNG allows, and then too
  // many empty data chunks.
  Bytes tooLong = PngFile().Header(30, 10, 8, 0).Data(stream).Bytes();
  bn::test::PutBe32(tooLong, 0x80000000U);
  tooLong.insert(tooLong.end(), {'I', 'D', 'A', 'T'});
  EXPECT_EQ(ReadPng(tooLong).status, PngStatus::kBadChunk);
  PngFile empty;
  empty.Header(30, 10, 8, 0).Data(stream);
  for (int i = 0; i < 3; ++i) {
    empty.Add("IDAT", std::span<const std::uint8_t>());
  }
  EXPECT_EQ(ReadPng(empty.End().Bytes()).status, PngStatus::kBadData);
}

TEST(Png, ReadsAPictureWholeWhereTheFileEndsInItsDataAfterItsLastRow) {
  std::mt19937 random = Repeatable(22);
  const PngPicture picture = RandomPicture(random, 30, 10, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  const Bytes stream = bn::test::ZlibStream(bn::test::FilterPngRows(picture, none));
  const Bytes whole = PngFile().Header(30, 10, 8, 0).Data(stream).Bytes();
  // The file ends before the chunk's CRC, or before zlib's checksum.
  for (const std::size_t less : {4UL, 8UL}) {
    const Bytes cut(whole.begin(), whole.end() - static_cast<std::ptrdiff_t>(less));
    const Reading reading = ReadPng(cut);
    EXPECT_EQ(reading.status, PngStatus::kOk) << less;
    EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, PngExtras{})) << less;
  }
}

TEST(Png, ReadsNothingAfterItsData) {
  // The data has 500 bytes more than the rows need. `PngReader` also reads the
  // start of the next chunk, to find the end of the data. It must not reject
  // that chunk, although the chunk's name is not valid and its data is missing.
  std::mt19937 random = Repeatable(18);
  const PngPicture picture = RandomPicture(random, 10, 3, 8, 0);
  const std::array<std::uint8_t, 1> none = {0};
  Bytes filtered = bn::test::FilterPngRows(picture, none);
  filtered.insert(filtered.end(), 500, 0x55);
  Bytes file = PngFile().Header(10, 3, 8, 0).Data(bn::test::ZlibStream(filtered)).Bytes();
  file.insert(file.end(), {0, 0, 0, 1, '!', '!', '!', '!'});
  const Reading reading = ReadPng(file);
  EXPECT_EQ(reading.status, PngStatus::kOk);
  EXPECT_EQ(reading.pixels, bn::test::PlainGray(picture, PngExtras{}));
}

}  // namespace
