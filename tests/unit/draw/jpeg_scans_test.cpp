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
#include "jpeg_builder.h"
#include "row_fakes.h"

// These tests read progressive pictures with JpegScans::kAll. They write the
// same coefficients as a progressive file and as a baseline file, and require
// equal rows from both. jpeg_test.cpp checks the rows of baseline files.
//
// As in draw/jpeg.h, a block's "average" is its DC coefficient.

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
using Rows = bn::test::OrderedRows;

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
  // Makes every read after the first `read` reads fail.
  void FailAtRead(std::size_t read) { failAtRead_ = read; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t taken_ = 0;
  std::size_t reads_ = 0;
  std::size_t failAtRead_ = SIZE_MAX;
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

// The options for reading a file.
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

// Reads `file` from a store. Expects every step to stay within
// MostFilePerStep(), and to output at most one row.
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

// Returns a generator with a fixed seed, so that a failure is reproducible.
std::mt19937 Repeatable(std::uint32_t seed) { return std::mt19937(seed); }

// Draws one number. Call this at most once per statement, because the compiler
// chooses the order in which it evaluates a call's arguments.
int Draw(std::mt19937& random, int low, int high) { return std::uniform_int_distribution<int>(low, high)(random); }

// Returns a picture with random coefficients in every block. The averages keep
// most pixels within 0 to 255. The other coefficients are at most `most`, and
// low frequencies are more common than high ones.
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

// Returns how many of `scans` hold Y, or how many hold Y's averages.
std::uint32_t WithGray(const std::vector<JpegScan>& scans, bool averagesOnly = false) {
  std::uint32_t count = 0;
  for (const JpegScan& scan : scans) {
    const bool gray = std::ranges::find(scan.components, 0U) != scan.components.end();
    count += gray && (!averagesOnly || scan.first == 0) ? 1U : 0U;
  }
  return count;
}

// Writes the picture as a progressive file with `options` and as a baseline
// file, and expects equal rows from both at every reduction.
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
  // Each component has separate scans of its averages, in three steps.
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
  // No scan refines another, and the color components come first.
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
  // The high frequencies come before the low ones, and one scan has a single
  // coefficient.
  ExpectTheBaselineRows(
      picture,
      Progressive(
          {{{0, 1, 2}, 0, 0, 0, 0}, {{0}, 33, 63, 0, 1}, {{0}, 2, 32, 0, 1}, {{0}, 1, 1, 0, 0}, {{0}, 2, 63, 1, 0}}),
      "high frequencies first");
  // One scan refines only the low frequencies, in blocks that also have values
  // at higher ones.
  ExpectTheBaselineRows(
      picture, Progressive({{{0, 1, 2}, 0, 0, 0, 0}, {{0}, 1, 5, 0, 1}, {{0}, 6, 63, 0, 0}, {{0}, 1, 5, 1, 0}}),
      "a refined band below another");
  // No scan holds other coefficients, so they are all 0.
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
  // The coefficients have up to ten bits. Four of the six rows of blocks have
  // only averages, which gives long end-of-band runs.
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

  // A run of more than 16,383 blocks needs the longest code for a run. The file
  // has one in a scan of first bits, and one in a scan that refines.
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
  // In this damaged file, an end-of-band run is one block longer than the rest
  // of its restart interval. Like libjpeg, `JpegReader` ends the run at the
  // restart marker.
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

  const Reading none = ReadFile(file, {.scanBytes = least - 1});
  EXPECT_EQ(none.status, JpegStatus::kNoRoom);
  EXPECT_EQ(none.rows, 0U);

  // With more memory, `JpegReader` decodes more scans. The rows must equal the
  // rows of a file that has only those scans.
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
    // Keep the scans that `JpegReader` decoded, and the scans of only color.
    std::vector<JpegScan> kept;
    std::uint32_t gray = 0;
    for (const JpegScan& scan : scans) {
      const bool hasGray = std::ranges::find(scan.components, 0U) != scan.components.end();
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
  // The third scan refines the averages, and needs less memory than the second
  // scan, because it has no Huffman table. If the second scan does not fit,
  // `JpegReader` must leave out the third scan even if the third would fit.
  std::mt19937 random = Repeatable(28);
  const JpegPicture picture = RandomPicture(random, 40, 24, Gray());
  const std::vector<JpegScan> scans = {{{0}, 0, 0, 0, 1}, {{0}, 1, 63, 0, 0}, {{0}, 0, 0, 1, 0}};
  const Bytes file = JpegFile(picture, Progressive(scans));
  const auto least = static_cast<std::size_t>(JpegReader::ScanBytesFor(HeaderOf(file)));
  std::array<std::uint32_t, 4> rooms{};  // For each number of decoded scans, how many memory sizes gave it.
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
  // The step from one scan to two needs more memory than the step from two to
  // three. So in some of the sizes that gave one scan, the third scan would
  // fit.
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

  // `JpegReader` decodes only the averages and the first fifteen other
  // coefficients.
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
  // The file has only a scan of other coefficients.
  const Bytes without = JpegFile(picture, Progressive({{{0}, 1, 63, 0, 0}}));
  for (const JpegReduction reduction : kEveryReduction) {
    const Reading reading = ReadFile(without, {.reduction = reduction});
    EXPECT_EQ(reading.status, JpegStatus::kTruncated);
    EXPECT_EQ(reading.rows, 0U);
  }
  EXPECT_EQ(ReadFile(without, {.scans = JpegScans::kFirst}).status, JpegStatus::kTruncated);
  // This file has more than kMostScans scans, and none of averages. The status
  // must not be kNoRoom, because more memory would not help.
  std::vector<JpegScan> many;
  for (std::uint8_t k = 1; k <= 20; ++k) {
    many.push_back({{0}, k, k, 0, 0});
  }
  const Reading none = ReadFile(JpegFile(picture, Progressive(many)));
  EXPECT_EQ(none.status, JpegStatus::kTruncated);
  EXPECT_EQ(none.leftOut, 20U - JpegReader::kMostScans);

  // The scan of averages can come last, if both scans fit.
  const Bytes last = JpegFile(picture, Progressive({{{0}, 1, 63, 0, 0}, {{0}, 0, 0, 0, 0}}));
  const Reading whole = ReadFile(last);
  EXPECT_EQ(whole.status, JpegStatus::kOk);
  EXPECT_EQ(whole.pixels, ReadFile(JpegFile(picture)).pixels);
  // With memory for one scan, `JpegReader` leaves out the scan of averages.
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
  // The last scan refines every coefficient. The file ends in the middle of it,
  // so the scan has data for the first rows of blocks but not for the last
  // ones.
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
  // Find the second restart marker of the last scan.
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
  // Change the Huffman table in the second scan's header from 0 to 3, which the
  // file does not define.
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

// A store that records the offset, the size, and the destination of each read.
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

  // Returns the reads that `JpegReader` makes to decode the scans. They begin
  // with the first read that goes back in the file after a read reached the
  // end.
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

// The result of reading a file from a RecordingStore.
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

  // Every read must end at a sector boundary. Only the first read at a new
  // position can begin inside a sector: once when `JpegReader` begins to read
  // through the memory for rows, and once for each scan.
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
  EXPECT_EQ(LongestOf(recorded.beforeScans), JpegReader::kFileBytes);
  EXPECT_EQ(LongestOf(recorded.ofScans), JpegReader::kFileBytes);
  // `JpegReader` reads the file once to find the scans, and then reads the
  // scans that hold Y again.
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

  // Increase the memory by one sector at a time. Once every scan fits, the
  // buffers must grow by one sector for each sector per scan, up to kFileBytes.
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
      // This is the first size at which every scan fits, so each buffer has one
      // sector.
      EXPECT_EQ(longest, JpegReader::kInputBytes) << room;
    }
    EXPECT_GE(longest, longestBefore) << room;
    // The scans share the memory beyond that size equally.
    const std::size_t gained = (room - roomOfTheFirst) / (all * JpegReader::kInputBytes) * JpegReader::kInputBytes;
    EXPECT_GE(longest, std::min(JpegReader::kFileBytes, JpegReader::kInputBytes + gained)) << room;
    longestBefore = longest;
  }
  EXPECT_NE(roomOfTheFirst, 0U);
  EXPECT_EQ(longestBefore, JpegReader::kFileBytes);
}

TEST(JpegScans, FindsTheScansThroughTheRoomForRowsWhereItIsLargeEnough) {
  // The narrow picture's rows need less than two sectors, and the wide
  // picture's rows need more than kFileBytes.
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
    // Try every alignment of the memory for rows. `JpegReader` must read into
    // an address that is a multiple of four, so that the card's driver does not
    // need a copy.
    for (const std::size_t room : {least, least + 700, least + 1500, least + 9000}) {
      for (std::size_t begin = 0; begin < 4; ++begin) {
        Bytes rowMemory(room + begin, 0xA5);
        Bytes scanMemory(65536 + begin, 0x5A);
        const std::span<std::uint8_t> rows = std::span<std::uint8_t>(rowMemory).subspan(begin);
        const Recorded recorded = ReadRecorded(file, rows, std::span<std::uint8_t>(scanMemory).subspan(begin));
        ASSERT_EQ(recorded.status, JpegStatus::kOk) << room << " at " << begin;
        EXPECT_EQ(recorded.pixels, expected.pixels) << room << " at " << begin;
        // Count the whole sectors after the first aligned address.
        const std::size_t before = (4 - (reinterpret_cast<std::uintptr_t>(rows.data()) % 4)) % 4;
        const std::size_t sectors = (room - before) / JpegReader::kInputBytes;
        const std::size_t longest =
            sectors < 2 ? JpegReader::kInputBytes : std::min(JpegReader::kFileBytes, sectors * JpegReader::kInputBytes);
        EXPECT_EQ(LongestOf(recorded.beforeScans), longest) << room << " at " << begin;
        // `JpegReader` uses this memory after the frame header, unless it holds
        // less than two sectors.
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
