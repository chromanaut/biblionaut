#include "reader/gray_rows.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <utility>
#include <vector>

namespace {

using bn::reader::KeptWhite;
using bn::reader::LevelOf;
using bn::reader::PackLevels;

// What the panel and the cache should receive, worked out one pixel at a time
// without skipping any.
std::vector<std::uint8_t> PlainLevels(const std::vector<std::uint8_t>& grays, unsigned bits, unsigned top) {
  std::vector<std::uint8_t> kept(((grays.size() * bits) + 7) / 8, 0);
  for (std::size_t x = 0; x < grays.size(); ++x) {
    const std::size_t bit = x * bits;
    kept[bit / 8] = static_cast<std::uint8_t>(kept[bit / 8] | (LevelOf(grays[x], top) << (8U - bits - (bit % 8))));
  }
  return kept;
}

// The gray of level `level` of `top` + 1, as the ditherer leaves a pixel.
std::uint8_t GrayOf(unsigned level, unsigned top) { return static_cast<std::uint8_t>((level * 255U) / top); }

// Rows of the kinds a page has: all of one level; white with a little on
// it; runs of white, of black and of anything; every pixel its own.
enum class Kind : std::uint8_t { kWhite, kBlack, kSparse, kRuns, kNoise, kAnyGray };
constexpr Kind kKinds[] = {Kind::kWhite, Kind::kBlack, Kind::kSparse, Kind::kRuns, Kind::kNoise, Kind::kAnyGray};

std::vector<std::uint8_t> RowOf(Kind kind, std::size_t width, unsigned top, std::mt19937& random) {
  std::vector<std::uint8_t> row(width, 255);
  for (std::size_t x = 0; x < width;) {
    const std::uint32_t level = static_cast<std::uint32_t>(random()) % (top + 1);
    const std::size_t run = 1 + (static_cast<std::uint32_t>(random()) % 23);
    const std::uint32_t chance = static_cast<std::uint32_t>(random()) % 100;
    const std::uint32_t gray = static_cast<std::uint32_t>(random()) % 256;
    switch (kind) {
      case Kind::kWhite:
        ++x;
        break;
      case Kind::kBlack:
        row[x++] = 0;
        break;
      case Kind::kSparse:
        // One pixel in twenty is something else.
        row[x++] = chance < 5 ? GrayOf(level, top) : 255;
        break;
      case Kind::kRuns: {
        // A run of white, of black, or of pixels of one level.
        const std::size_t end = std::min(width, x + run);
        for (; x < end; ++x) {
          row[x] = chance < 40 ? 255 : chance < 80 ? 0 : GrayOf(level, top);
        }
        break;
      }
      case Kind::kNoise:
        row[x++] = GrayOf(level, top);
        break;
      case Kind::kAnyGray:
        // A gray that is no level's gray, which a row that the ditherer made
        // never has: the result still matches what each pixel gives.
        row[x++] = static_cast<std::uint8_t>(gray);
        break;
    }
  }
  return row;
}

constexpr std::size_t kWidths[] = {0, 1, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 33, 64, 100, 479, 480, 800};

TEST(GrayRows, PacksOnlyWhatThereIsRoomFor) {
  std::vector<std::uint8_t> row(40, 255);
  row[20] = 85;  // Beyond the bytes given.
  std::vector<std::uint8_t> kept(3, 0);
  PackLevels(row, 2, 3, kept);
  EXPECT_EQ(kept, (std::vector<std::uint8_t>{0xFF, 0xFF, 0xFF}));
  PackLevels(row, 0, 3, kept);
  EXPECT_EQ(kept, (std::vector<std::uint8_t>{0xFF, 0xFF, 0xFF})) << "nothing is stored at zero bits per pixel";
}

struct Depth {
  unsigned bits;
  unsigned top;
};
// Every number of bits the cache keeps a pixel in, with levels that fill
// it and levels that do not.
constexpr Depth kDepths[] = {{1, 1}, {2, 3}, {2, 2}, {4, 15}, {4, 4}, {4, 7}, {8, 255}, {8, 16}};

TEST(GrayRows, PacksTheLevelsOfARowTheSameAsPixelByPixel) {
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same rows every run, so that a failure can be found again.
  std::mt19937 random(11272026);
  for (const Depth depth : kDepths) {
    for (const Kind kind : kKinds) {
      for (const std::size_t width : kWidths) {
        for (unsigned round = 0; round < 4; ++round) {
          const std::vector<std::uint8_t> row = RowOf(kind, width, depth.top, random);
          const std::vector<std::uint8_t> plain = PlainLevels(row, depth.bits, depth.top);
          std::vector<std::uint8_t> kept(plain.size(), 0x5A);
          PackLevels(row, depth.bits, depth.top, kept);
          EXPECT_EQ(kept, plain) << depth.bits << " bits, top " << depth.top << ", kind "
                                 << int{std::to_underlying(kind)} << ", " << width << " wide";
        }
      }
    }
  }
}

TEST(GrayRows, PacksOnePixelThatDiffersFromTheRestWhereverItIs) {
  for (const Depth depth : kDepths) {
    for (const unsigned rest : {0U, 255U}) {
      for (unsigned level = 0; level <= depth.top; ++level) {
        for (std::size_t at = 0; at < 41; ++at) {
          std::vector<std::uint8_t> row(41, static_cast<std::uint8_t>(rest));
          row[at] = GrayOf(level, depth.top);
          const std::vector<std::uint8_t> plain = PlainLevels(row, depth.bits, depth.top);
          std::vector<std::uint8_t> kept(plain.size(), 0x5A);
          PackLevels(row, depth.bits, depth.top, kept);
          ASSERT_EQ(kept, plain) << depth.bits << " bits, top " << depth.top << ", level " << level << " on " << rest
                                 << " at " << at;
        }
      }
    }
  }
}

TEST(GrayRows, ClearsTheBitsAfterARowPackedInLevels) {
  const std::vector<std::uint8_t> row(5, 255);
  std::vector<std::uint8_t> kept(4, 0xFF);
  PackLevels(row, 2, 3, kept);
  EXPECT_EQ(kept, (std::vector<std::uint8_t>{0xFF, 0xC0, 0x00, 0x00}));
}

TEST(GrayRows, ReturnsAByteOfWhiteAsTheCacheStoresIt) {
  EXPECT_EQ(KeptWhite(1, 1), 0xFF);
  EXPECT_EQ(KeptWhite(2, 3), 0xFF);
  EXPECT_EQ(KeptWhite(2, 2), 0xAA);
  EXPECT_EQ(KeptWhite(4, 15), 0xFF);
  EXPECT_EQ(KeptWhite(4, 4), 0x44);
  EXPECT_EQ(KeptWhite(8, 255), 0xFF);
  EXPECT_EQ(KeptWhite(8, 16), 0x10);
  EXPECT_EQ(KeptWhite(0, 3), 0x00);
}

}  // namespace
