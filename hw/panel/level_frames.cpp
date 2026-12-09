#include "hw/level_frames.h"

#include <algorithm>
#include <utility>

namespace bn::hw {

namespace {

// The shift of pixel `pixel` (0 to 3) of a byte's four codes.
unsigned PixelShift(PixelOrder order, unsigned pixel) noexcept {
  return order == PixelOrder::kFirstLowest ? 2U * pixel : 2U * (3U - pixel);
}

bool Flat(const LevelTable& table) noexcept {
  return std::ranges::all_of(table.drives, [&](Drive drive) { return drive == table.drives[0]; });
}

// Builds a table from a rule that gives the drive for a pixel's old level
// and new level.
template <typename Rule>
constexpr LevelTable TableOf(Rule rule) noexcept {
  LevelTable table;
  for (std::uint32_t from = 0; from < 4; ++from) {
    for (std::uint32_t to = 0; to < 4; ++to) {
      table.drives.at((4 * from) + to) = rule(from, to);
    }
  }
  return table;
}

// How many frames of 50 us move a pixel from white to black, and how many
// from black toward white make each gray.
constexpr std::uint16_t kToBlackFrames = 4;
constexpr std::uint16_t kDarkGrayFrames = 2;
constexpr std::uint16_t kLightGrayFrames = 4;

constexpr bool Gray(std::uint32_t level) noexcept { return level == kDarkGrayLevel || level == kLightGrayLevel; }

// Every pixel toward black, or toward white.
constexpr LevelTable kAllBlack = TableOf([](std::uint32_t, std::uint32_t) { return Drive::kBlack; });
constexpr LevelTable kAllWhite = TableOf([](std::uint32_t, std::uint32_t) { return Drive::kWhite; });
// Each pixel toward white if it should be white, and toward black if not.
constexpr LevelTable kTowardBlackOrWhite =
    TableOf([](std::uint32_t, std::uint32_t to) { return to == kWhiteLevel ? Drive::kWhite : Drive::kBlack; });
// The pixels that should be gray toward white, from black; and those that
// should be light gray.
constexpr LevelTable kGraysUp =
    TableOf([](std::uint32_t, std::uint32_t to) { return Gray(to) ? Drive::kWhite : Drive::kNone; });
constexpr LevelTable kLightGraysUp =
    TableOf([](std::uint32_t, std::uint32_t to) { return to == kLightGrayLevel ? Drive::kWhite : Drive::kNone; });

// The fast refresh's tables: as above, but only for the pixels whose level
// changes, and with the pixels that should be white driven further toward
// white.
constexpr LevelTable kChangesTowardBlackOrWhite = TableOf([](std::uint32_t from, std::uint32_t to) {
  if (from == to) {
    return Drive::kNone;
  }
  return to == kWhiteLevel ? Drive::kWhite : Drive::kBlack;
});
constexpr LevelTable kChangesUp = TableOf([](std::uint32_t from, std::uint32_t to) {
  return from != to && to != kBlackLevel ? Drive::kWhite : Drive::kNone;
});
constexpr LevelTable kChangesToLightUp = TableOf([](std::uint32_t from, std::uint32_t to) {
  return from != to && (to == kLightGrayLevel || to == kWhiteLevel) ? Drive::kWhite : Drive::kNone;
});

constexpr std::array<LevelPhase, 3> kFastPhases = {{{kChangesTowardBlackOrWhite, kToBlackFrames},
                                                    {kChangesUp, kDarkGrayFrames},
                                                    {kChangesToLightUp, kLightGrayFrames - kDarkGrayFrames}}};
constexpr std::array<LevelPhase, 5> kHalfPhases = {{{kAllBlack, 4},
                                                    {kAllWhite, 4},
                                                    {kTowardBlackOrWhite, kToBlackFrames},
                                                    {kGraysUp, kDarkGrayFrames},
                                                    {kLightGraysUp, kLightGrayFrames - kDarkGrayFrames}}};
constexpr std::array<LevelPhase, 5> kFullPhases = {{{kAllBlack, 10},
                                                    {kAllWhite, 10},
                                                    {kTowardBlackOrWhite, kToBlackFrames},
                                                    {kGraysUp, kDarkGrayFrames},
                                                    {kLightGraysUp, kLightGrayFrames - kDarkGrayFrames}}};

}  // namespace

LevelRows::LevelRows(const LevelTable& table, PixelOrder order) noexcept : order_(order) {
  for (unsigned index = 0; index < 256; ++index) {
    const unsigned from = index >> 4U;
    const unsigned to = index & 0xFU;
    unsigned first = 0;
    unsigned second = 0;
    for (unsigned pixel = 0; pixel < 2; ++pixel) {
      // The pair's first pixel in the higher two bits of each half.
      const unsigned shift = 2U * (1U - pixel);
      const auto code = unsigned{std::to_underlying(table.At((from >> shift) & 3U, (to >> shift) & 3U))};
      first |= code << PixelShift(order, pixel);
      second |= code << PixelShift(order, pixel + 2);
    }
    firstTwo_.at(index) = static_cast<std::uint8_t>(first);
    secondTwo_.at(index) = static_cast<std::uint8_t>(second);
  }
}

bool LevelRows::Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                     std::span<std::uint8_t> out) const noexcept {
  const std::size_t bytes = LevelRowBytes(columns);
  if (from.size() < bytes || to.size() < bytes || out.size() < DriveRowBytes(columns)) {
    return false;
  }
  // Each byte of each image holds four pixels and produces one byte of codes. A
  // row is made while the row before is driven, so this loop must be fast.
  for (std::size_t at = 0; at < bytes; ++at) {
    const unsigned old = from[at];
    const unsigned next = to[at];
    out[at] = static_cast<std::uint8_t>(firstTwo_[(old & 0xF0U) | (next >> 4U)] |
                                        secondTwo_[((old & 0x0FU) << 4U) | (next & 0x0FU)]);
  }
  // The pixels past the row's end in its last byte are not driven.
  for (auto pixel = static_cast<unsigned>(columns % 4); columns % 4 != 0 && pixel < 4; ++pixel) {
    out[bytes - 1] = static_cast<std::uint8_t>(out[bytes - 1] & ~(3U << PixelShift(order_, pixel)));
  }
  return true;
}

LevelFrameRows::LevelFrameRows(const LevelTable& table, PixelOrder order, core::DisplaySize size,
                               std::span<const std::uint8_t> from, std::span<const std::uint8_t> to) noexcept
    : rows_(table, order), size_(size), from_(from), to_(to) {
  if (Flat(table)) {
    // Every pixel is driven alike, whatever the images hold: the same code
    // in every pixel, made without reading the images.
    flat_ = true;
    flatByte_ = DriveByte(table.drives[0]);
  }
}

void LevelFrameRows::Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept {
  const std::size_t codeBytes = std::min(DriveRowBytes(size_.width), codes.size());
  const std::size_t rowBytes = LevelRowBytes(size_.width);
  const std::size_t at = static_cast<std::size_t>(row) * rowBytes;
  const bool inPanel = row < size_.height && from_.size() >= at + rowBytes && to_.size() >= at + rowBytes;
  if (flat_ && inPanel) {
    std::fill_n(codes.begin(), codeBytes, flatByte_);
    return;
  }
  if (!inPanel ||
      !rows_.Make(from_.subspan(at, rowBytes), to_.subspan(at, rowBytes), size_.width, codes.first(codeBytes))) {
    std::fill_n(codes.begin(), codeBytes, DriveByte(Drive::kNone));
  }
}

std::span<const LevelPhase> LevelPhasesFor(core::RefreshMode mode) noexcept {
  switch (mode) {
    case core::RefreshMode::kFast:
      return kFastPhases;
    case core::RefreshMode::kHalf:
      return kHalfPhases;
    case core::RefreshMode::kFull:
      break;
  }
  return kFullPhases;
}

}  // namespace bn::hw
