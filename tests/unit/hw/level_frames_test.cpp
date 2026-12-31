#include "hw/level_frames.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "hw/drive_codes.h"

namespace bn::hw {
namespace {

// A row of an image: `levels`, four pixels a byte, the first in the top bits.
std::vector<std::uint8_t> RowOf(const std::vector<std::uint8_t>& levels) {
  std::vector<std::uint8_t> row(LevelRowBytes(levels.size()), 0);
  for (std::size_t i = 0; i < levels.size(); ++i) {
    const unsigned level = levels[i];
    row[i / 4] = static_cast<std::uint8_t>(unsigned{row[i / 4]} | (level << (6 - (2 * (i % 4)))));
  }
  return row;
}

// The code of pixel `pixel` of a row of codes.
Drive CodeAt(std::span<const std::uint8_t> codes, std::size_t pixel, PixelOrder order) {
  const auto within = static_cast<unsigned>(pixel % 4);
  const unsigned shift = order == PixelOrder::kFirstLowest ? 2U * within : 2U * (3U - within);
  return static_cast<Drive>((unsigned{codes[pixel / 4]} >> shift) & 3U);
}

// A table that assigns each of the sixteen changes from a level to a level its
// own drive, so that a code in the wrong pixel shows.
LevelTable Distinct() {
  LevelTable table;
  for (std::size_t i = 0; i < 16; ++i) {
    table.drives.at(i) = static_cast<Drive>((i * 7 + i / 4) % 3);
  }
  return table;
}

TEST(LevelFrames, DrivesEachPixelByItsOldLevelAndItsNewInEitherOrder) {
  // Sixteen pixels, one of each pair of levels, and two more.
  std::vector<std::uint8_t> from;
  std::vector<std::uint8_t> to;
  for (std::uint8_t old = 0; old < 4; ++old) {
    for (std::uint8_t next = 0; next < 4; ++next) {
      from.push_back(old);
      to.push_back(next);
    }
  }
  const LevelTable table = Distinct();
  for (const PixelOrder order : {PixelOrder::kFirstHighest, PixelOrder::kFirstLowest}) {
    std::vector<std::uint8_t> codes(DriveRowBytes(from.size()), 0xEE);
    ASSERT_TRUE(LevelRows(table, order).Make(RowOf(from), RowOf(to), from.size(), codes));
    for (std::size_t pixel = 0; pixel < from.size(); ++pixel) {
      EXPECT_EQ(CodeAt(codes, pixel, order), table.At(from[pixel], to[pixel])) << pixel;
    }
  }
}

TEST(LevelFrames, DrivesNoPixelPastARowsEndAndRejectsShortSpans) {
  const std::vector<std::uint8_t> black(6, kBlackLevel);
  const std::vector<std::uint8_t> white(6, kWhiteLevel);
  LevelTable all;
  all.drives.fill(Drive::kWhite);
  std::vector<std::uint8_t> codes(2, 0);
  ASSERT_TRUE(LevelRows(all, PixelOrder::kFirstHighest).Make(RowOf(black), RowOf(white), 6, codes));
  // Six pixels driven toward white, and two pixels past the row's end that get
  // no drive.
  EXPECT_EQ(codes[0], DriveByte(Drive::kWhite));
  EXPECT_EQ(codes[1], 0b10100000);

  const std::vector<std::uint8_t> one(1, 0);
  EXPECT_FALSE(LevelRows(all, PixelOrder::kFirstHighest).Make(one, RowOf(white), 6, codes));
  std::vector<std::uint8_t> shortOut(1, 0x5A);
  EXPECT_FALSE(LevelRows(all, PixelOrder::kFirstHighest).Make(RowOf(black), RowOf(white), 6, shortOut));
  EXPECT_EQ(shortOut[0], 0x5A);
}

TEST(LevelFrames, MakesEachRowFromTheSameRowOfBothImagesAndDrivesNothingPastThem) {
  constexpr core::DisplaySize kSize{.width = 8, .height = 3};
  // Row 1 changes from black to white, the others stay black.
  std::vector<std::uint8_t> from(LevelRowBytes(kSize.width) * kSize.height, 0x00);
  std::vector<std::uint8_t> to = from;
  to[2] = 0xFF;
  to[3] = 0xFF;
  LevelTable changes;
  changes.drives.at(3) = Drive::kWhite;  // Black to white.
  LevelFrameRows rows(changes, PixelOrder::kFirstHighest, kSize, from, to);
  std::array<std::uint8_t, 3> codes{};
  codes.fill(0x77);
  rows.Row(0, codes);
  EXPECT_EQ(codes, (std::array<std::uint8_t, 3>{0x00, 0x00, 0x77}));  // The byte past the row as it was.
  rows.Row(1, codes);
  EXPECT_EQ(codes[0], DriveByte(Drive::kWhite));
  EXPECT_EQ(codes[1], DriveByte(Drive::kWhite));
  codes.fill(0x77);
  rows.Row(3, codes);
  EXPECT_EQ(codes[0], DriveByte(Drive::kNone));

  // A table that drives every pixel alike does so without the images.
  LevelTable black;
  black.drives.fill(Drive::kBlack);
  LevelFrameRows flat(black, PixelOrder::kFirstHighest, kSize, from, to);
  flat.Row(2, codes);
  EXPECT_EQ(codes[0], DriveByte(Drive::kBlack));
  // Images too short for a row drive nothing in it.
  LevelFrameRows cut(changes, PixelOrder::kFirstHighest, kSize, std::span(from).first(4), to);
  cut.Row(2, codes);
  EXPECT_EQ(codes[0], DriveByte(Drive::kNone));
}

// Frame counts like those of the panels that the firmware drives: one that
// reaches white with the light gray's last frame, and one whose white takes
// more frames. The third panel's dark gray takes more than one frame.
constexpr LevelFrameCounts kWhiteWithLightGray{.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 6};
constexpr LevelFrameCounts kWhiteAfterLightGray{.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 8};
constexpr LevelFrameCounts kSlowGrays{.toBlack = 4, .darkGray = 2, .lightGray = 4, .toWhite = 8};

constexpr std::array<core::RefreshMode, 3> kModes = {core::RefreshMode::kFast, core::RefreshMode::kHalf,
                                                     core::RefreshMode::kFull};

// A panel with `counts`. A frame toward white moves a pixel one step, and
// white is `counts.toWhite` steps from black. A frame toward black moves a pixel as many steps as take it from
// white to black in `counts.toBlack` frames. A pixel driven past either end
// goes no further.
class ModelPanel {
 public:
  explicit ModelPanel(const LevelFrameCounts& counts) : counts_(counts) {}

  // Where a pixel at `level` is, in steps from black.
  int At(std::uint32_t level) const {
    const std::array<int, 4> at = {0, counts_.darkGray, counts_.lightGray, White()};
    return at.at(level);
  }

  // Where a pixel that starts at level `from` ends after `mode`'s phases, and
  // how many frames drove it.
  std::pair<int, int> After(core::RefreshMode mode, std::uint32_t from, std::uint32_t to) const {
    int at = At(from);
    int driven = 0;
    const LevelPhases phases = LevelPhasesFor(mode, counts_);
    for (const LevelPhase& phase : phases.All()) {
      for (std::uint16_t frame = 0; frame < phase.frames; ++frame) {
        const Drive drive = phase.table.At(from, to);
        at = Driven(at, drive);
        driven += drive != Drive::kNone ? 1 : 0;
      }
    }
    return {at, driven};
  }

 private:
  int White() const { return counts_.toWhite; }

  int Driven(int at, Drive drive) const {
    switch (drive) {
      case Drive::kBlack:
        return std::max(0, at - ((White() + counts_.toBlack - 1) / counts_.toBlack));
      case Drive::kWhite:
        return std::min(White(), at + 1);
      case Drive::kNone:
        break;
    }
    return at;
  }

  LevelFrameCounts counts_;
};

TEST(LevelFrames, EveryRefreshMovesAPixelFromAnyLevelToAnyOtherAndAFastOneDrivesNoUnchangedPixel) {
  for (const LevelFrameCounts& counts : {kWhiteWithLightGray, kWhiteAfterLightGray, kSlowGrays}) {
    const ModelPanel panel(counts);
    for (const core::RefreshMode mode : kModes) {
      for (std::uint32_t from = 0; from < 4; ++from) {
        for (std::uint32_t to = 0; to < 4; ++to) {
          const auto [at, driven] = panel.After(mode, from, to);
          EXPECT_EQ(at, panel.At(to)) << "dark gray in " << counts.darkGray << ", white in " << counts.toWhite
                                      << ", refresh " << int{std::to_underlying(mode)} << ", " << from << " to " << to;
          if (mode == core::RefreshMode::kFast && from == to) {
            EXPECT_EQ(driven, 0) << from;
          }
        }
      }
    }
  }
}

TEST(LevelFrames, ARefreshTakesAsManyFramesAsThePanelsCountsAdd) {
  const auto frames = [](core::RefreshMode mode, const LevelFrameCounts& counts) {
    const LevelPhases phases = LevelPhasesFor(mode, counts);
    int count = 0;
    for (const LevelPhase& phase : phases.All()) {
      count += phase.frames;
    }
    return count;
  };
  EXPECT_EQ(frames(core::RefreshMode::kFast, kWhiteWithLightGray), 6);
  EXPECT_EQ(frames(core::RefreshMode::kHalf, kWhiteWithLightGray), 14);
  EXPECT_EQ(frames(core::RefreshMode::kFull, kWhiteWithLightGray), 26);
  EXPECT_EQ(frames(core::RefreshMode::kFast, kWhiteAfterLightGray), 8);
  EXPECT_EQ(frames(core::RefreshMode::kHalf, kWhiteAfterLightGray), 14);
  EXPECT_EQ(frames(core::RefreshMode::kFull, kWhiteAfterLightGray), 26);
  EXPECT_EQ(frames(core::RefreshMode::kFast, kSlowGrays), 8);
  EXPECT_EQ(frames(core::RefreshMode::kHalf, kSlowGrays), 16);
  EXPECT_EQ(frames(core::RefreshMode::kFull, kSlowGrays), 28);
  // White's frames never cut short the light gray's.
  EXPECT_EQ(frames(core::RefreshMode::kFast, {.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 0}), 6);
}

}  // namespace
}  // namespace bn::hw
