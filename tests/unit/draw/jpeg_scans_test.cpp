#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "core/byte_store.h"
#include "draw/jpeg.h"
#include "draw/row_sink.h"
#include "jpeg_builder.h"

// These tests pass `JpegReader` progressive pictures in a file that it can
// read at any place, and so reads by every scan. The test makes each picture
// twice from the same coefficients, as a progressive file and as a baseline
// file, and requires the same rows of both, pixel for pixel: `JpegReader`
// finishes each block from its scans before it turns the block into pixels,
// so nothing may differ. jpeg_test.cpp compares the rows of baseline files
// with the pixels that their coefficients produce.

namespace {

using bn::draw::JpegHeader;
using bn::draw::JpegReader;
using bn::draw::JpegReduction;
using bn::draw::JpegScans;
using bn::draw::JpegStatus;
using bn::test::JpegComponent;
using bn::test::JpegFile;
using bn::test::JpegOptions;
using bn::test::JpegPicture;
using bn::test::JpegScan;
using bn::test::JpegUsualScans;

using Bytes = std::vector<std::uint8_t>;

constexpr JpegReduction kEveryReduction[] = {JpegReduction::kNone, JpegReduction::kHalf, JpegReduction::kQuarter,
                                             JpegReduction::kEighth};

// A file in memory that counts the bytes read from it, and can fail.
class CountedStore final : public bn::core::ByteStore {
 public:
  explicit CountedStore(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

  [[nodiscard]] std::ptrdiff_t ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept override {
    if (reads_ >= failAtRead_) {
      return kError;
    }
    ++reads_;
    if (offset >= bytes_.size()) {
      return 0;
    }
    const std::size_t count = std::min(dst.size(), bytes_.size() - offset);
    std::copy_n(bytes_.begin() + offset, count, dst.begin());
    taken_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  std::size_t Taken() const { return taken_; }
  std::size_t Reads() const { return reads_; }
  // The store fails every read after this many.
  void FailAtRead(std::size_t read) { failAtRead_ = read; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t taken_ = 0;
  std::size_t reads_ = 0;
  std::size_t failAtRead_ = SIZE_MAX;
};

// Keeps every row it receives, and checks that the rows arrive in order and
// whole.
class Rows final : public bn::draw::RowSink {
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

struct Reading {
  JpegStatus status = JpegStatus::kOk;
  JpegHeader header;
  std::uint32_t width = 0;
  std::uint32_t rows = 0;
  Bytes pixels;
  std::uint32_t decoded = 0;
  std::uint32_t leftOut = 0;
  std::uint32_t passedOver = 0;
  std::size_t reads = 0;
};

// How a test reads a file.
struct How {
  JpegReduction reduction = JpegReduction::kNone;
  JpegScans scans = JpegScans::kAll;
  std::size_t scanBytes = 65536;
  std::size_t failAtRead = SIZE_MAX;
};

JpegHeader HeaderOf(std::span<const std::uint8_t> file) {
  JpegReader peek({});
  bn::core::MemoryByteSource source(file);
  peek.Read(source, nullptr);
  return peek.Header();
}

// Reads `file` from a store a step at a time. Checks every step against
// `JpegReader`'s bound on what it reads, and checks that it returns at most
// one row.
Reading ReadFile(std::span<const std::uint8_t> file, const How& how = {}) {
  const JpegHeader header = HeaderOf(file);
  Bytes rows(static_cast<std::size_t>(JpegReader::RowBytesFor(header, how.reduction, how.scans)), 0xA5);
  Bytes scanMemory(how.scanBytes, 0x5A);
  JpegReader reader(rows, scanMemory);
  CountedStore store(file);
  store.FailAtRead(how.failAtRead);
  Rows sink;
  reader.Begin(store, &sink, how.reduction, how.scans);
  for (;;) {
    if (reader.HeaderKnown()) {
      sink.width = reader.Width();
    }
    const std::size_t taken = store.Taken();
    const std::uint32_t given = sink.count;
    const bool more = reader.Step();
    EXPECT_LE(store.Taken() - taken, JpegReader::MostFilePerStep());
    EXPECT_LE(sink.count - given, 1U);
    if (!more) {
      break;
    }
  }
  Reading reading;
  reading.status = reader.Status();
  reading.header = reader.Header();
  reading.width = reader.Width();
  reading.rows = reader.RowsGiven();
  reading.pixels = sink.pixels;
  reading.decoded = reader.ScansRecorded();
  reading.leftOut = reader.ScansLeftOut();
  reading.passedOver = reader.ScansPassedOver();
  reading.reads = store.Reads();
  EXPECT_EQ(sink.count, reading.rows);
  EXPECT_FALSE(reader.Step());
  EXPECT_EQ(reader.Status(), reading.status);
  return reading;
}

// A random generator that returns the same numbers on every run, so that a
// failure can be reproduced.
std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

// Draws one number from `random`, in its own statement: the order in which a
// call's arguments are evaluated is up to the compiler.
int Draw(std::mt19937& random, int low, int high) { return std::uniform_int_distribution<int>(low, high)(random); }

// A picture with random coefficients in every block: averages that keep it
// mostly within the grays, and others of up to `most`, more of them the lower
// the frequency.
JpegPicture RandomPicture(std::mt19937& random, std::uint32_t width, std::uint32_t height,
                          std::vector<JpegComponent> components, int most = 12) {
  JpegPicture picture;
  picture.width = width;
  picture.height = height;
  picture.components = std::move(components);
  picture.Make();
  for (auto& table : picture.steps) {
    for (std::size_t i = 0; i < 64; ++i) {
      table[i] = static_cast<std::uint16_t>(1 + ((i * 7) % 5));
    }
  }
  for (auto& blocks : picture.blocks) {
    for (auto& block : blocks) {
      block[0] = static_cast<std::int16_t>(Draw(random, -60, 60));
      const int count = Draw(random, 0, 14);
      for (int i = 0; i < count; ++i) {
        const int limit = Draw(random, 0, 63);
        const int at = Draw(random, 0, 63) % (1 + limit);
        if (at != 0) {
          block[static_cast<std::size_t>(at)] = static_cast<std::int16_t>(Draw(random, -most, most));
        }
      }
    }
  }
  return picture;
}

std::vector<JpegComponent> Gray() { return {JpegComponent{1, 1, 1, 0}}; }
std::vector<JpegComponent> Colour(std::uint8_t across, std::uint8_t down) {
  return {JpegComponent{1, across, down, 0}, JpegComponent{2, 1, 1, 1}, JpegComponent{3, 1, 1, 1}};
}

JpegOptions Progressive(std::vector<JpegScan> scans) {
  JpegOptions options;
  options.frame = 0xC2;
  options.scans = std::move(scans);
  return options;
}

// How many of `scans` hold Y: all of them, or only those of averages.
std::uint32_t WithGray(const std::vector<JpegScan>& scans, bool averagesOnly = false) {
  std::uint32_t count = 0;
  for (const JpegScan& scan : scans) {
    const bool gray = std::find(scan.components.begin(), scan.components.end(), 0U) != scan.components.end();
    count += gray && (!averagesOnly || scan.first == 0) ? 1U : 0U;
  }
  return count;
}

// Reads the picture as a progressive file written with `options`, at every
// reduction, and expects the rows of the baseline file with the same
// coefficients.
void ExpectTheBaselineRows(const JpegPicture& picture, const JpegOptions& options, const std::string& what) {
  JpegOptions plain;
  plain.restartInterval = options.restartInterval;
  const Bytes baseline = JpegFile(picture, plain);
  const Bytes file = JpegFile(picture, options);
  for (const JpegReduction reduction : kEveryReduction) {
    const std::string where = what + " at 1/" + std::to_string(std::to_underlying(reduction));
    const Reading expected = ReadFile(baseline, {.reduction = reduction});
    const Reading reading = ReadFile(file, {.reduction = reduction});
    ASSERT_EQ(expected.status, JpegStatus::kOk) << where;
    EXPECT_EQ(reading.status, JpegStatus::kOk) << where;
    EXPECT_TRUE(reading.header.progressive) << where;
    EXPECT_EQ(reading.width, expected.width) << where;
    EXPECT_EQ(reading.rows, expected.rows) << where;
    EXPECT_EQ(reading.pixels, expected.pixels) << where;
    EXPECT_EQ(reading.decoded, WithGray(options.scans, reduction == JpegReduction::kEighth)) << where;
    EXPECT_EQ(reading.leftOut, 0U) << where;
  }
}

TEST(JpegScans, ReadsAProgressivePictureOfEveryKindAsItsBaselineTwin) {
  std::mt19937 random = Repeatable(11);
  const struct {
    std::vector<JpegComponent> components;
    const char* name;
  } kinds[] = {{Gray(), "gray"},        {Colour(1, 1), "4:4:4"}, {Colour(2, 1), "4:2:2"}, {Colour(2, 2), "4:2:0"},
               {Colour(1, 2), "4:4:0"}, {Colour(4, 1), "4:1:1"}, {Colour(4, 2), "4:1:0"}};
  const std::pair<std::uint32_t, std::uint32_t> sizes[] = {{1, 1}, {8, 8}, {37, 21}, {16, 33}, {65, 49}};
  for (const auto& kind : kinds) {
    for (const auto& [width, height] : sizes) {
      const JpegPicture picture = RandomPicture(random, width, height, kind.components);
      const std::string what = std::string(kind.name) + " " + std::to_string(width) + "x" + std::to_string(height);
      ExpectTheBaselineRows(picture, Progressive(JpegUsualScans(picture)), what);
    }
  }
}

TEST(JpegScans, ReadsScansWithRestartsFillBytesAndBlocksMarkedOneByOne) {
  std::mt19937 random = Repeatable(12);
  for (const auto& components : {Gray(), Colour(2, 2), Colour(2, 1)}) {
    const JpegPicture picture = RandomPicture(random, 45, 35, components);
    for (const std::uint16_t interval : {std::uint16_t{1}, std::uint16_t{3}, std::uint16_t{7}}) {
      JpegOptions options = Progressive(JpegUsualScans(picture));
      options.restartInterval = interval;
      ExpectTheBaselineRows(picture, options, "restarts every " + std::to_string(interval));
      options.fill = 3;
      options.fillInData = 2;
      ExpectTheBaselineRows(picture, options, "fill bytes, restarts every " + std::to_string(interval));
    }
    JpegOptions single = Progressive(JpegUsualScans(picture));
    single.blockRuns = false;
    ExpectTheBaselineRows(picture, single, "each block marked by itself");
  }
}

TEST(JpegScans, DecodesEachScanWithTheTablesThatStoodBeforeIt) {
  std::mt19937 random = Repeatable(13);
  for (const auto& components : {Gray(), Colour(2, 2)}) {
    const JpegPicture picture = RandomPicture(random, 40, 24, components);
    JpegOptions options = Progressive(JpegUsualScans(picture));
    options.tablesAnew = true;
    ExpectTheBaselineRows(picture, options, "a table before each scan");
  }
}

TEST(JpegScans, ReadsScansInOtherOrdersAndDivisions) {
  std::mt19937 random = Repeatable(14);
  const JpegPicture picture = RandomPicture(random, 53, 38, Colour(2, 2), 200);
  // Each component's averages in a scan of its own, in three steps.
  ExpectTheBaselineRows(picture,
                        Progressive({{{0}, 0, 0, 0, 2},
                                     {{1}, 0, 0, 0, 2},
                                     {{2}, 0, 0, 0, 2},
                                     {{0}, 1, 63, 0, 3},
                                     {{0}, 0, 0, 2, 1},
                                     {{1}, 0, 0, 2, 1},
                                     {{2}, 0, 0, 2, 1},
                                     {{0}, 1, 63, 3, 2},
                                     {{0}, 1, 63, 2, 1},
                                     {{1}, 1, 63, 0, 0},
                                     {{0}, 0, 0, 1, 0},
                                     {{1}, 0, 0, 1, 0},
                                     {{2}, 0, 0, 1, 0},
                                     {{0}, 1, 63, 1, 0},
                                     {{2}, 1, 63, 0, 0}}),
                        "averages apart");
  // The coefficients divided by frequency alone, the color components first.
  ExpectTheBaselineRows(picture,
                        Progressive({{{1, 2}, 0, 0, 0, 0},
                                     {{1}, 1, 63, 0, 0},
                                     {{0}, 0, 0, 0, 0},
                                     {{0}, 1, 2, 0, 0},
                                     {{0}, 3, 9, 0, 0},
                                     {{2}, 1, 63, 0, 0},
                                     {{0}, 10, 20, 0, 0},
                                     {{0}, 21, 63, 0, 0}}),
                        "by frequency");
  // The high frequencies before the low ones, and a scan of one coefficient.
  ExpectTheBaselineRows(
      picture,
      Progressive(
          {{{0, 1, 2}, 0, 0, 0, 0}, {{0}, 33, 63, 0, 1}, {{0}, 2, 32, 0, 1}, {{0}, 1, 1, 0, 0}, {{0}, 2, 63, 1, 0}}),
      "high frequencies first");
  // A scan that refines the low frequencies alone, in blocks that have
  // values past them.
  ExpectTheBaselineRows(
      picture, Progressive({{{0, 1, 2}, 0, 0, 0, 0}, {{0}, 1, 5, 0, 1}, {{0}, 6, 63, 0, 0}, {{0}, 1, 5, 1, 0}}),
      "a refined band below another");
  // Averages alone: every other coefficient is 0.
  JpegPicture flat = picture;
  for (auto& blocks : flat.blocks) {
    for (auto& block : blocks) {
      std::fill(block.begin() + 1, block.end(), std::int16_t{0});
    }
  }
  ExpectTheBaselineRows(flat, Progressive({{{0, 1, 2}, 0, 0, 0, 1}, {{0, 1, 2}, 0, 0, 1, 0}}), "averages alone");
}

TEST(JpegScans, ReadsTheLargestCoefficientsAndLongRunsOfBlocks) {
  std::mt19937 random = Repeatable(15);
  // Coefficients of ten bits, and blocks with nothing but an average for
  // rows on end, which a scan counts in one run.
  JpegPicture picture = RandomPicture(random, 256, 48, Gray(), 1023);
  for (std::uint32_t y = 1; y < 5; ++y) {
    for (std::uint32_t x = 0; x < 32; ++x) {
      auto& block = picture.Block(0, x, y);
      std::fill(block.begin() + 1, block.end(), std::int16_t{0});
    }
  }
  for (auto& table : picture.steps) {
    table.fill(1);
  }
  ExpectTheBaselineRows(picture, Progressive(JpegUsualScans(picture)), "large coefficients");
  ExpectTheBaselineRows(picture,
                        Progressive({{{0}, 0, 0, 0, 0},
                                     {{0}, 1, 63, 0, 9},
                                     {{0}, 1, 63, 9, 8},
                                     {{0}, 1, 63, 8, 7},
                                     {{0}, 1, 63, 7, 6},
                                     {{0}, 1, 63, 6, 5},
                                     {{0}, 1, 63, 5, 4},
                                     {{0}, 1, 63, 4, 3},
                                     {{0}, 1, 63, 3, 2},
                                     {{0}, 1, 63, 2, 1},
                                     {{0}, 1, 63, 1, 0}}),
                        "a bit at a time");

  // More than 16,383 blocks in one run, the longest kind that a scan codes,
  // in a scan of first bits and in one that adds a bit.
  JpegPicture wide;
  wide.width = 1040;
  wide.height = 1040;
  wide.components = Gray();
  wide.Make();
  for (std::uint32_t y = 0; y < 130; ++y) {
    for (std::uint32_t x = 0; x < 130; ++x) {
      wide.Block(0, x, y)[0] = static_cast<std::int16_t>((((x * 3) + (y * 5)) % 100) - 50);
    }
  }
  wide.Block(0, 0, 0)[1] = 6;
  wide.Block(0, 129, 129)[1] = -5;
  wide.Block(0, 129, 129)[8] = 1;
  ExpectTheBaselineRows(wide, Progressive({{{0}, 0, 0, 0, 0}, {{0}, 1, 63, 0, 1}, {{0}, 1, 63, 1, 0}}),
                        "16,898 blocks in a run");
}

TEST(JpegScans, BeginsARestartIntervalWithoutTheRunOfBlocksThatTheLastOneLeftUnfinished) {
  // A damaged file: the run of blocks before a restart marker counts a block
  // more than the interval has. Like libjpeg, the JPEG reader counts no block
  // of the next interval in it.
  std::mt19937 random = Repeatable(27);
  JpegPicture picture = RandomPicture(random, 64, 40, Gray());
  for (std::uint32_t y = 0; y < 5; ++y) {
    for (const std::uint32_t x : {2U, 5U}) {
      auto& block = picture.Block(0, x, y);
      std::fill(block.begin() + 1, block.end(), std::int16_t{0});
    }
  }
  JpegOptions options = Progressive({{{0}, 0, 0, 0, 0}, {{0}, 1, 63, 0, 1}, {{0}, 1, 63, 1, 0}});
  options.restartInterval = 3;
  const Bytes whole = JpegFile(picture, options);
  options.runPastRestart = true;
  const Bytes damaged = JpegFile(picture, options);
  ASSERT_NE(damaged, whole);
  ExpectTheBaselineRows(picture, options, "a run of blocks past a restart");
}

TEST(JpegScans, ReadsABaselinePictureFromAFileAsFromASource) {
  std::mt19937 random = Repeatable(16);
  const JpegPicture picture = RandomPicture(random, 37, 21, Colour(2, 2));
  const Bytes file = JpegFile(picture);
  for (const JpegReduction reduction : kEveryReduction) {
    Bytes rows(static_cast<std::size_t>(JpegReader::RowBytesFor(HeaderOf(file), reduction)));
    JpegReader reader(rows);
    bn::core::MemoryByteSource source(file);
    Rows sink;
    sink.width = JpegReader::WidthAt(HeaderOf(file), reduction);
    ASSERT_EQ(reader.Read(source, &sink, reduction), JpegStatus::kOk);
    const Reading reading = ReadFile(file, {.reduction = reduction, .scanBytes = 0});
    EXPECT_EQ(reading.status, JpegStatus::kOk);
    EXPECT_EQ(reading.pixels, sink.pixels);
    EXPECT_EQ(reading.decoded, 0U);
  }
}

TEST(JpegScans, ReadsTheFirstScanAloneFromAFileWhenAsked) {
  std::mt19937 random = Repeatable(17);
  const JpegPicture picture = RandomPicture(random, 37, 21, Colour(2, 2));
  const Bytes file = JpegFile(picture, Progressive(JpegUsualScans(picture)));
  const JpegHeader header = HeaderOf(file);
  Bytes rows(static_cast<std::size_t>(JpegReader::RowBytesFor(header, JpegReduction::kNone)));
  JpegReader reader(rows);
  bn::core::MemoryByteSource source(file);
  Rows sink;
  sink.width = JpegReader::WidthAt(header, JpegReduction::kNone);
  ASSERT_EQ(reader.Read(source, &sink), JpegStatus::kOk);
  EXPECT_EQ(reader.Reduction(), JpegReduction::kEighth);
  EXPECT_EQ(reader.Scans(), JpegScans::kFirst);

  const Reading reading = ReadFile(file, {.scans = JpegScans::kFirst, .scanBytes = 0});
  EXPECT_EQ(reading.status, JpegStatus::kOk);
  EXPECT_EQ(reading.width, 5U);
  EXPECT_EQ(reading.pixels, sink.pixels);
  EXPECT_EQ(reading.decoded, 0U);
}

TEST(JpegScans, ChoosesAReductionForAProgressivePictureAsForAnyOtherWhenItReadsEveryScan) {
  JpegHeader header;
  header.width = 1048;
  header.height = 1572;
  header.components = 3;
  header.grayAcross = 2;
  header.grayDown = 2;
  header.progressive = true;
  EXPECT_EQ(JpegReader::ReductionFor(header, 524, 786), JpegReduction::kEighth);
  EXPECT_EQ(JpegReader::ReductionFor(header, 524, 786, JpegScans::kAll), JpegReduction::kHalf);
  EXPECT_EQ(JpegReader::ReductionThatFits(header, 1048, 1572, 16384, JpegScans::kAll), JpegReduction::kHalf);
  EXPECT_EQ(JpegReader::ReductionTaken(header, JpegReduction::kNone), JpegReduction::kEighth);
  EXPECT_EQ(JpegReader::ReductionTaken(header, JpegReduction::kNone, JpegScans::kAll), JpegReduction::kNone);
  EXPECT_EQ(JpegReader::WidthAt(header, JpegReduction::kHalf, JpegScans::kAll), 524U);
  EXPECT_EQ(JpegReader::HeightAt(header, JpegReduction::kHalf, JpegScans::kAll), 786U);
  EXPECT_EQ(JpegReader::RowBytesFor(header, JpegReduction::kNone, JpegScans::kAll), 16896U);
  EXPECT_EQ(JpegReader::RowBytesFor(header, JpegReduction::kNone), 264U);
  // A picture that is not progressive needs no room for scans.
  EXPECT_GT(JpegReader::ScanBytesFor(header), 0U);
  header.progressive = false;
  EXPECT_EQ(JpegReader::ScanBytesFor(header), 0U);
}

TEST(JpegScans, LeavesOutTheScansThatItHasNoRoomFor) {
  std::mt19937 random = Repeatable(18);
  const JpegPicture picture = RandomPicture(random, 61, 43, Colour(2, 2));
  const std::vector<JpegScan> scans = JpegUsualScans(picture);
  const Bytes file = JpegFile(picture, Progressive(scans));
  const auto least = static_cast<std::size_t>(JpegReader::ScanBytesFor(HeaderOf(file)));

  // With less than the least, nothing.
  const Reading none = ReadFile(file, {.scanBytes = least - 1});
  EXPECT_EQ(none.status, JpegStatus::kNoRoom);
  EXPECT_EQ(none.rows, 0U);

  // With more, a scan more at a time, until it has them all. What it reads
  // is the picture as the scans that it decodes leave it.
  std::uint32_t most = 0;
  for (std::size_t room = least; room < least + 16384; room += 256) {
    const Reading reading = ReadFile(file, {.scanBytes = room});
    ASSERT_EQ(reading.status, JpegStatus::kOk) << room;
    ASSERT_GE(reading.decoded, std::max<std::uint32_t>(most, 1)) << room;
    ASSERT_EQ(reading.decoded + reading.leftOut, WithGray(scans)) << room;
    if (reading.decoded == most) {
      continue;
    }
    most = reading.decoded;
    // The same scans, and no others that hold Y.
    std::vector<JpegScan> kept;
    std::uint32_t gray = 0;
    for (const JpegScan& scan : scans) {
      const bool hasGray = std::find(scan.components.begin(), scan.components.end(), 0U) != scan.components.end();
      gray += hasGray ? 1U : 0U;
      if (!hasGray || gray <= most) {
        kept.push_back(scan);
      }
    }
    const Reading expected = ReadFile(JpegFile(picture, Progressive(kept)));
    ASSERT_EQ(expected.status, JpegStatus::kOk) << room;
    EXPECT_EQ(expected.leftOut, 0U) << room;
    EXPECT_EQ(reading.pixels, expected.pixels) << room << " bytes, " << most << " scans";
  }
  EXPECT_EQ(most, WithGray(scans));
}

TEST(JpegScans, LeavesOutEveryScanAfterOneThatItHasNoRoomFor) {
  // The second scan needs room for itself and for its table, and the third,
  // which adds a bit to the averages and uses no table, only for itself. With
  // room for the third and not for the second, the JPEG reader decodes
  // neither: the third adds to a picture that the second has changed.
  std::mt19937 random = Repeatable(28);
  const JpegPicture picture = RandomPicture(random, 40, 24, Gray());
  const std::vector<JpegScan> scans = {{{0}, 0, 0, 0, 1}, {{0}, 1, 63, 0, 0}, {{0}, 0, 0, 1, 0}};
  const Bytes file = JpegFile(picture, Progressive(scans));
  const auto least = static_cast<std::size_t>(JpegReader::ScanBytesFor(HeaderOf(file)));
  std::array<std::uint32_t, 4> rooms{};  // How many rooms decoded each number of scans.
  for (std::size_t room = least; room < least + 4096; room += 64) {
    const Reading reading = ReadFile(file, {.scanBytes = room});
    ASSERT_EQ(reading.status, JpegStatus::kOk) << room;
    ASSERT_GE(reading.decoded, 1U) << room;
    ASSERT_EQ(reading.decoded + reading.leftOut, 3U) << room;
    ++rooms[reading.decoded];
    const std::vector<JpegScan> kept(scans.begin(), scans.begin() + reading.decoded);
    const Reading expected = ReadFile(JpegFile(picture, Progressive(kept)));
    ASSERT_EQ(expected.status, JpegStatus::kOk) << room;
    EXPECT_EQ(reading.pixels, expected.pixels) << room << " bytes, " << reading.decoded << " scans";
  }
  // Some of the rooms that hold only the first scan would hold the third
  // with it: more rooms hold one scan than hold two.
  EXPECT_GT(rooms[1], rooms[2]);
  EXPECT_GT(rooms[2], 0U);
  EXPECT_GT(rooms[3], 0U);
}

TEST(JpegScans, DecodesNoMoreScansThanItsLimit) {
  std::mt19937 random = Repeatable(19);
  const JpegPicture picture = RandomPicture(random, 24, 24, Colour(1, 1));
  std::vector<JpegScan> scans = {{{0, 1, 2}, 0, 0, 0, 0}, {{1}, 1, 63, 0, 0}};
  for (std::uint8_t k = 1; k <= 20; ++k) {
    scans.push_back({{0}, k, k, 0, 0});
  }
  scans.push_back({{0}, 21, 63, 0, 0});
  scans.push_back({{2}, 1, 63, 0, 0});
  const Reading reading = ReadFile(JpegFile(picture, Progressive(scans)));
  EXPECT_EQ(reading.status, JpegStatus::kOk);
  EXPECT_EQ(reading.decoded, JpegReader::kMostScans);
  EXPECT_EQ(reading.leftOut, 22U - JpegReader::kMostScans);
  EXPECT_EQ(reading.passedOver, 2U);

  // The scans of averages and of the first fifteen coefficients.
  JpegPicture partly = picture;
  for (auto& block : partly.blocks[0]) {
    for (std::size_t k = 16; k < 64; ++k) {
      block[bn::test::jpeg_detail::Zigzag()[k]] = 0;
    }
  }
  const Reading expected = ReadFile(JpegFile(partly));
  EXPECT_EQ(reading.pixels, expected.pixels);
}

TEST(JpegScans, RejectsAPictureWithoutAScanOfTheAveragesItDecodes) {
  std::mt19937 random = Repeatable(27);
  const JpegPicture picture = RandomPicture(random, 24, 16, Gray());
  // The other coefficients alone: the file ends before a scan of averages.
  const Bytes without = JpegFile(picture, Progressive({{{0}, 1, 63, 0, 0}}));
  for (const JpegReduction reduction : kEveryReduction) {
    const Reading reading = ReadFile(without, {.reduction = reduction});
    EXPECT_EQ(reading.status, JpegStatus::kTruncated);
    EXPECT_EQ(reading.rows, 0U);
  }
  EXPECT_EQ(ReadFile(without, {.scans = JpegScans::kFirst}).status, JpegStatus::kTruncated);
  // The same of a file with more scans than `JpegReader` decodes, none of
  // them of averages: it left out no scan that would have given the rows.
  std::vector<JpegScan> many;
  for (std::uint8_t k = 1; k <= 20; ++k) {
    many.push_back({{0}, k, k, 0, 0});
  }
  const Reading none = ReadFile(JpegFile(picture, Progressive(many)));
  EXPECT_EQ(none.status, JpegStatus::kTruncated);
  EXPECT_EQ(none.leftOut, 20U - JpegReader::kMostScans);

  // The scan of averages after the others: with room for both, the picture.
  const Bytes last = JpegFile(picture, Progressive({{{0}, 1, 63, 0, 0}, {{0}, 0, 0, 0, 0}}));
  const Reading whole = ReadFile(last);
  EXPECT_EQ(whole.status, JpegStatus::kOk);
  EXPECT_EQ(whole.pixels, ReadFile(JpegFile(picture)).pixels);
  // With room for one scan, `JpegReader` leaves the scan of averages out.
  const auto least = static_cast<std::size_t>(JpegReader::ScanBytesFor(HeaderOf(last)));
  const Reading reading = ReadFile(last, {.scanBytes = least});
  EXPECT_EQ(reading.status, JpegStatus::kNoRoom);
  EXPECT_EQ(reading.rows, 0U);
  EXPECT_EQ(reading.leftOut, 1U);
}

TEST(JpegScans, ReadsAFileThatEndsWithoutItsEndMarker) {
  std::mt19937 random = Repeatable(20);
  const JpegPicture picture = RandomPicture(random, 37, 21, Colour(2, 2));
  JpegOptions options = Progressive(JpegUsualScans(picture));
  const Reading expected = ReadFile(JpegFile(picture, options));
  options.end = false;
  const Reading reading = ReadFile(JpegFile(picture, options));
  EXPECT_EQ(reading.status, JpegStatus::kOk);
  EXPECT_EQ(reading.pixels, expected.pixels);
}

TEST(JpegScans, StopsAtTheFirstRowsThatAScanHasNoDataFor) {
  std::mt19937 random = Repeatable(21);
  const JpegPicture picture = RandomPicture(random, 64, 96, Gray());
  JpegOptions options = Progressive(JpegUsualScans(picture));
  options.end = false;
  const Bytes whole = JpegFile(picture, options);
  const Reading expected = ReadFile(whole);
  ASSERT_EQ(expected.status, JpegStatus::kOk);
  // The last scan holds a bit of each coefficient. Cut in half, it has data
  // for the first rows of blocks and none for the last.
  options.scans.pop_back();
  const std::size_t before = JpegFile(picture, options).size();
  ASSERT_LT(before + 40, whole.size());
  const Bytes cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>((before + whole.size()) / 2));
  const Reading reading = ReadFile(cut);
  EXPECT_EQ(reading.status, JpegStatus::kTruncated);
  EXPECT_EQ(reading.decoded, 6U);
  EXPECT_GT(reading.rows, 0U);
  EXPECT_LT(reading.rows, 96U);
  EXPECT_EQ(reading.rows % 8, 0U);
  ASSERT_LE(reading.pixels.size(), expected.pixels.size());
  EXPECT_TRUE(std::equal(reading.pixels.begin(), reading.pixels.end(), expected.pixels.begin()));
}

TEST(JpegScans, RejectsAScanWhoseRestartMarkerIsNotTheOneDue) {
  std::mt19937 random = Repeatable(22);
  const JpegPicture picture = RandomPicture(random, 32, 32, Gray());
  JpegOptions options = Progressive(JpegUsualScans(picture));
  options.restartInterval = 4;
  Bytes file = JpegFile(picture, options);
  ASSERT_EQ(ReadFile(file).status, JpegStatus::kOk);
  // The second restart marker of the last scan.
  std::size_t found = 0;
  for (std::size_t i = file.size() - 2; i > 0 && found == 0; --i) {
    if (file[i] == 0xFF && file[i + 1] == 0xD1) {
      found = i;
    }
  }
  ASSERT_NE(found, 0U);
  file[found + 1] = 0xD5;
  const Reading reading = ReadFile(file);
  EXPECT_EQ(reading.status, JpegStatus::kBadData);
  EXPECT_LT(reading.rows, 32U);
}

TEST(JpegScans, RejectsAScanThatUsesATableTheFileHasNotDefined) {
  std::mt19937 random = Repeatable(23);
  const JpegPicture picture = RandomPicture(random, 16, 16, Gray());
  Bytes file = JpegFile(picture, Progressive(JpegUsualScans(picture)));
  // The second scan's header names table 0 for its coefficients: name table 3.
  std::size_t scans = 0;
  for (std::size_t i = 0; i + 6 < file.size(); ++i) {
    if (file[i] == 0xFF && file[i + 1] == 0xDA && ++scans == 2) {
      ASSERT_EQ(file[i + 6], 0x00);
      file[i + 6] = 0x03;
    }
  }
  ASSERT_GE(scans, 2U);
  EXPECT_EQ(ReadFile(file).status, JpegStatus::kBadScan);
}

TEST(JpegScans, ReportsAFileThatFailsWhereverItFails) {
  std::mt19937 random = Repeatable(24);
  const JpegPicture picture = RandomPicture(random, 40, 40, Colour(2, 2));
  const Bytes file = JpegFile(picture, Progressive(JpegUsualScans(picture)));
  const Reading whole = ReadFile(file);
  ASSERT_EQ(whole.status, JpegStatus::kOk);
  ASSERT_GT(whole.reads, 8U);
  for (std::size_t read = 0; read < whole.reads; ++read) {
    const Reading reading = ReadFile(file, {.failAtRead = read});
    EXPECT_EQ(reading.status, JpegStatus::kSourceFailed) << read;
    ASSERT_LE(reading.pixels.size(), whole.pixels.size());
    EXPECT_TRUE(std::equal(reading.pixels.begin(), reading.pixels.end(), whole.pixels.begin())) << read;
  }
}

// A store that records where each read begins, how long it is, and the
// memory it reads into.
class RecordingStore final : public bn::core::ByteStore {
 public:
  struct Read {
    std::uint32_t offset = 0;
    std::size_t size = 0;
    const std::uint8_t* memory = nullptr;
  };

  explicit RecordingStore(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

  [[nodiscard]] std::ptrdiff_t ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept override {
    reads.push_back({offset, dst.size(), dst.data()});
    const std::size_t count = offset < bytes_.size() ? std::min(dst.size(), bytes_.size() - offset) : 0;
    std::copy_n(bytes_.begin() + offset, count, dst.begin());
    return static_cast<std::ptrdiff_t>(count);
  }

  // The reads of the scans: those from the first that begins before the
  // end of the read before it. Until then the JPEG reader reads the file
  // from its start to its end.
  std::span<const Read> OfScans() const {
    for (std::size_t i = 1; i < reads.size(); ++i) {
      if (reads[i].offset < reads[i - 1].offset + reads[i - 1].size &&
          reads[i - 1].offset + reads[i - 1].size >= bytes_.size()) {
        return std::span(reads).subspan(i);
      }
    }
    return {};
  }
  std::span<const Read> BeforeScans() const { return std::span(reads).first(reads.size() - OfScans().size()); }

  std::vector<Read> reads;

 private:
  std::span<const std::uint8_t> bytes_;
};

// What a file's reads look like when the JPEG reader has read it with rows
// in `rows` and scans in `scans`.
struct Recorded {
  JpegStatus status = JpegStatus::kOk;
  std::uint32_t decoded = 0;
  Bytes pixels;
  std::vector<RecordingStore::Read> beforeScans;
  std::vector<RecordingStore::Read> ofScans;
};

Recorded ReadRecorded(std::span<const std::uint8_t> file, std::span<std::uint8_t> rows, std::span<std::uint8_t> scans,
                      JpegReduction reduction = JpegReduction::kNone) {
  RecordingStore store(file);
  JpegReader reader(rows, scans);
  Rows sink;
  sink.width = JpegReader::WidthAt(HeaderOf(file), reduction, JpegScans::kAll);
  Recorded recorded;
  recorded.status = reader.Read(store, &sink, reduction);
  recorded.decoded = reader.ScansRecorded();
  recorded.pixels = sink.pixels;
  recorded.beforeScans.assign(store.BeforeScans().begin(), store.BeforeScans().end());
  recorded.ofScans.assign(store.OfScans().begin(), store.OfScans().end());
  return recorded;
}

std::size_t LongestOf(std::span<const RecordingStore::Read> reads) {
  std::size_t longest = 0;
  for (const RecordingStore::Read& read : reads) {
    longest = std::max(longest, read.size);
  }
  return longest;
}

TEST(JpegScans, ReadsAFileInWholeSectorsSeveralAtATime) {
  std::mt19937 random = Repeatable(25);
  const JpegPicture picture = RandomPicture(random, 400, 300, Colour(2, 2));
  const std::vector<JpegScan> scans = JpegUsualScans(picture);
  const Bytes file = JpegFile(picture, Progressive(scans));
  ASSERT_GT(file.size(), 8 * JpegReader::kFileBytes);
  Bytes rows(static_cast<std::size_t>(JpegReader::RowBytesFor(HeaderOf(file), JpegReduction::kNone, JpegScans::kAll)));
  ASSERT_GE(rows.size(), JpegReader::kFileBytes + 4);
  Bytes scanMemory(65536);
  const Recorded recorded = ReadRecorded(file, rows, scanMemory);
  ASSERT_EQ(recorded.status, JpegStatus::kOk);
  ASSERT_EQ(recorded.decoded, WithGray(scans));

  // Every read ends where a sector of the file ends, so on a card every read
  // of a place but the first is of whole sectors. The JPEG reader begins
  // partway through a sector once where it goes on through the rows' room,
  // and once for each scan.
  const auto check = [](std::span<const RecordingStore::Read> reads, std::size_t partWay) {
    std::size_t begunPartWay = 0;
    for (const RecordingStore::Read& read : reads) {
      EXPECT_LE(read.size, JpegReader::kFileBytes) << read.offset;
      EXPECT_EQ((read.offset + read.size) % JpegReader::kInputBytes, 0U) << read.offset;
      begunPartWay += read.offset % JpegReader::kInputBytes == 0 ? 0U : 1U;
    }
    EXPECT_LE(begunPartWay, partWay);
  };
  check(recorded.beforeScans, 1);
  check(recorded.ofScans, recorded.decoded);
  // With room, it reads the most that it reads at a time, both ways.
  EXPECT_EQ(LongestOf(recorded.beforeScans), JpegReader::kFileBytes);
  EXPECT_EQ(LongestOf(recorded.ofScans), JpegReader::kFileBytes);
  // So it reads the file twice over in few reads: the file once to find the
  // scans, and then the scans that hold Y.
  EXPECT_LT(recorded.beforeScans.size() + recorded.ofScans.size(), (2 * file.size() / JpegReader::kFileBytes) + 16);
}

TEST(JpegScans, SharesTheRoomThatIsLeftAmongItsScansAsBuffers) {
  std::mt19937 random = Repeatable(31);
  const JpegPicture picture = RandomPicture(random, 320, 200, Colour(2, 2));
  const std::vector<JpegScan> scans = JpegUsualScans(picture);
  const std::uint32_t all = WithGray(scans);
  const Bytes file = JpegFile(picture, Progressive(scans));
  const JpegHeader header = HeaderOf(file);
  Bytes rows(static_cast<std::size_t>(JpegReader::RowBytesFor(header, JpegReduction::kNone, JpegScans::kAll)));
  Bytes ample(65536);
  const Recorded whole = ReadRecorded(file, rows, ample);
  ASSERT_EQ(whole.status, JpegStatus::kOk);
  ASSERT_EQ(whole.decoded, all);

  // From the least room up, a sector more at a time. Once the JPEG reader
  // decodes every scan, each sector more for each scan is a sector more that
  // a scan reads at a time, up to the most.
  const auto least = static_cast<std::size_t>(JpegReader::ScanBytesFor(header));
  std::size_t longestBefore = 0;
  std::size_t roomOfTheFirst = 0;
  for (std::size_t room = least; room <= 49152; room += JpegReader::kInputBytes) {
    Bytes scanMemory(room);
    const Recorded recorded = ReadRecorded(file, rows, scanMemory);
    ASSERT_EQ(recorded.status, JpegStatus::kOk) << room;
    const std::size_t longest = LongestOf(recorded.ofScans);
    EXPECT_GE(longest, JpegReader::kInputBytes) << room;
    EXPECT_LE(longest, JpegReader::kFileBytes) << room;
    EXPECT_EQ(longest % JpegReader::kInputBytes, 0U) << room;
    EXPECT_LE(longest * recorded.decoded, room) << room;
    if (recorded.decoded < all) {
      continue;
    }
    EXPECT_EQ(recorded.pixels, whole.pixels) << room;
    if (roomOfTheFirst == 0) {
      roomOfTheFirst = room;
      // With no room to spare, a sector for each scan.
      EXPECT_EQ(longest, JpegReader::kInputBytes) << room;
    }
    EXPECT_GE(longest, longestBefore) << room;
    // What the room has gained since then, shared among the scans.
    const std::size_t gained = (room - roomOfTheFirst) / (all * JpegReader::kInputBytes) * JpegReader::kInputBytes;
    EXPECT_GE(longest, std::min(JpegReader::kFileBytes, JpegReader::kInputBytes + gained)) << room;
    longestBefore = longest;
  }
  EXPECT_NE(roomOfTheFirst, 0U);
  EXPECT_EQ(longestBefore, JpegReader::kFileBytes);
}

TEST(JpegScans, FindsTheScansThroughTheRoomForRowsWhereItIsLargeEnough) {
  // A narrow picture's rows need less than two sectors, a wide one's more
  // than the most that the JPEG reader reads at a time.
  std::mt19937 random = Repeatable(33);
  const JpegPicture narrow = RandomPicture(random, 24, 4800, Gray());
  const JpegPicture wide = RandomPicture(random, 640, 160, Gray());
  for (const JpegPicture* picture : {&narrow, &wide}) {
    const Bytes file = JpegFile(*picture, Progressive(JpegUsualScans(*picture)));
    ASSERT_GT(file.size(), 2 * JpegReader::kFileBytes);
    const auto least =
        static_cast<std::size_t>(JpegReader::RowBytesFor(HeaderOf(file), JpegReduction::kNone, JpegScans::kAll));
    const Reading expected = ReadFile(file);
    ASSERT_EQ(expected.status, JpegStatus::kOk);
    // With the least room for rows and with more, at every place that the
    // room can begin: the JPEG reader reads whole sectors into memory that
    // begins at a multiple of four, which a card's driver does not copy.
    for (const std::size_t room : {least, least + 700, least + 1500, least + 9000}) {
      for (std::size_t begin = 0; begin < 4; ++begin) {
        Bytes rowMemory(room + begin, 0xA5);
        Bytes scanMemory(65536 + begin, 0x5A);
        const std::span<std::uint8_t> rows = std::span<std::uint8_t>(rowMemory).subspan(begin);
        const Recorded recorded = ReadRecorded(file, rows, std::span<std::uint8_t>(scanMemory).subspan(begin));
        ASSERT_EQ(recorded.status, JpegStatus::kOk) << room << " at " << begin;
        EXPECT_EQ(recorded.pixels, expected.pixels) << room << " at " << begin;
        // As many sectors as the room holds from such a place, up to the most.
        const std::size_t before = (4 - (reinterpret_cast<std::uintptr_t>(rows.data()) % 4)) % 4;
        const std::size_t sectors = (room - before) / JpegReader::kInputBytes;
        const std::size_t longest =
            sectors < 2 ? JpegReader::kInputBytes : std::min(JpegReader::kFileBytes, sectors * JpegReader::kInputBytes);
        EXPECT_EQ(LongestOf(recorded.beforeScans), longest) << room << " at " << begin;
        // It reads through the rows' room from the frame header on. Room for
        // one sector is no more than its own buffer, which it then keeps to.
        const auto from = reinterpret_cast<std::uintptr_t>(rows.data());
        std::size_t throughRows = 0;
        for (const RecordingStore::Read& read : recorded.beforeScans) {
          const auto memory = reinterpret_cast<std::uintptr_t>(read.memory);
          const bool inRows = memory >= from && memory < from + rows.size();
          EXPECT_TRUE(inRows || throughRows == 0) << room << " at " << read.offset;
          throughRows += inRows ? 1U : 0U;
        }
        EXPECT_EQ(throughRows != 0, sectors >= 2) << room << " at " << begin;
        if (sectors >= 2) {
          EXPECT_GE(throughRows + 2, recorded.beforeScans.size()) << room << " at " << begin;
        }
        for (const std::vector<RecordingStore::Read>* reads : {&recorded.beforeScans, &recorded.ofScans}) {
          for (const RecordingStore::Read& read : *reads) {
            EXPECT_EQ((read.offset + read.size) % JpegReader::kInputBytes, 0U) << read.offset;
            if (read.size > JpegReader::kInputBytes) {
              EXPECT_EQ(reinterpret_cast<std::uintptr_t>(read.memory) % 4, 0U) << read.offset;
            }
          }
        }
        EXPECT_EQ(LongestOf(recorded.ofScans), JpegReader::kFileBytes) << room << " at " << begin;
      }
    }
  }
}

}  // namespace
