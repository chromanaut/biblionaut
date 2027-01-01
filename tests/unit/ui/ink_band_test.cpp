#include "ui/ink_band.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "core/display.h"
#include "dice.h"
#include "draw/font.h"
#include "panel_pixels.h"

namespace {

using bn::core::PanelTurn;
using bn::core::PlaneRule;
using bn::test::Dice;
using bn::ui::InkBand;
using bn::ui::PageRect;

// A band that holds one byte of ink for each pixel, and draws pixel by pixel.
class PlainBand {
 public:
  explicit PlainBand(const PageRect& area)
      : area_(area),
        width_(static_cast<std::size_t>(area.right - area.left)),
        height_(static_cast<std::size_t>(area.bottom - area.top)),
        ink_(width_ * height_) {}

  // Calls `draw` with the ink of each pixel of `rect` that is inside the band,
  // and with the pixel's number in `rect`, counted row by row from 0.
  template <typename Draw>
  void ForEach(const PageRect& rect, Draw draw) {
    std::size_t number = 0;
    for (std::int32_t y = rect.top; y < rect.bottom; ++y) {
      for (std::int32_t x = rect.left; x < rect.right; ++x, ++number) {
        if (x >= area_.left && x < area_.right && y >= area_.top && y < area_.bottom) {
          draw(ink_[(static_cast<std::size_t>(y - area_.top) * width_) + static_cast<std::size_t>(x - area_.left)],
               number);
        }
      }
    }
  }

  bool HasGray() const {
    return std::ranges::any_of(ink_, [](std::uint8_t ink) { return ink == 1 || ink == 2; });
  }

  // Returns the strip for a panel with the given turn. `value` returns what the
  // strip holds for a pixel of the given ink, in `bits` bits. The pixels that
  // fill up the last byte of a row are paper.
  template <typename Value>
  std::vector<std::uint8_t> Strip(PanelTurn turn, std::size_t bits, Value value) const {
    const bool quarter = bn::core::IsQuarterTurn(turn);
    const std::size_t bytePixels = 8 / bits;
    const std::size_t rowPixels = ((quarter ? height_ : width_) + bytePixels - 1) / bytePixels * bytePixels;
    std::vector<std::uint8_t> turned(rowPixels * (quarter ? width_ : height_));
    for (std::size_t y = 0; y < height_; ++y) {
      for (std::size_t x = 0; x < width_; ++x) {
        const auto [column, row] = bn::test::OnPanel(turn, width_, height_, x, y);
        turned[(row * rowPixels) + column] = ink_[(y * width_) + x];
      }
    }
    std::vector<std::uint8_t> strip(turned.size() / bytePixels);
    for (std::size_t i = 0; i < turned.size(); ++i) {
      std::uint8_t& byte = strip[i / bytePixels];
      byte = static_cast<std::uint8_t>((std::uint32_t{byte} << bits) | value(turned[i]));
    }
    return strip;
  }

 private:
  PageRect area_;
  std::size_t width_;
  std::size_t height_;
  std::vector<std::uint8_t> ink_;
};

// Draws one random thing in both bands, often partly outside them.
void DrawOne(Dice& dice, const PageRect& area, InkBand& band, PlainBand& plain) {
  const std::uint32_t right = dice.Below(static_cast<std::uint32_t>(area.right - area.left) + 50);
  const std::uint32_t down = dice.Below(static_cast<std::uint32_t>(area.bottom - area.top) + 50);
  const std::uint32_t width = dice.Between(1, 45);
  const std::uint32_t height = dice.Between(1, 45);
  PageRect rect;
  rect.left = area.left - 45 + static_cast<std::int32_t>(right);
  rect.top = area.top - 45 + static_cast<std::int32_t>(down);
  rect.right = rect.left + static_cast<std::int32_t>(width);
  rect.bottom = rect.top + static_cast<std::int32_t>(height);

  bool reaches = false;
  plain.ForEach(rect, [&reaches](std::uint8_t&, std::size_t) { reaches = true; });
  ASSERT_EQ(band.Reaches(rect), reaches);

  switch (dice.Below(4)) {
    case 0: {
      std::vector<std::uint8_t> bitmap(bn::draw::PictureBytes(width, height));
      std::ranges::generate(bitmap, [&dice] { return static_cast<std::uint8_t>(dice.Next()); });
      band.DrawBitmap(bitmap, rect);
      plain.ForEach(rect, [&bitmap](std::uint8_t& ink, std::size_t number) {
        ink = std::max(ink,
                       static_cast<std::uint8_t>((std::uint32_t{bitmap[number / 4]} >> (6 - (number % 4 * 2))) & 3U));
      });
      break;
    }
    case 1: {
      std::vector<std::uint8_t> row(width);
      std::ranges::generate(row, [&dice] { return static_cast<std::uint8_t>(dice.Next()); });
      rect.bottom = rect.top + 1;
      band.DrawRow(row, rect.left, rect.top);
      plain.ForEach(rect, [&row](std::uint8_t& ink, std::size_t number) {
        ink = std::max(ink, static_cast<std::uint8_t>(std::uint32_t{row[number]} & 3U));
      });
      break;
    }
    case 2: {
      const auto level = static_cast<std::uint8_t>(dice.Below(4));
      band.Fill(rect, level);
      plain.ForEach(rect, [level](std::uint8_t& ink, std::size_t) { ink = std::max(ink, level); });
      break;
    }
    default:
      band.Invert(rect);
      plain.ForEach(rect, [](std::uint8_t& ink, std::size_t) { ink = static_cast<std::uint8_t>(3 - ink); });
      break;
  }
}

TEST(InkBand, GivesThePanelTheSamePixelsAsABandThatDrawsThemOneByOne) {
  Dice dice(1);
  for (int round = 0; round < 250; ++round) {
    // The bands of a page have 16 rows or 16 columns.
    const bool narrow = dice.OneIn(3);
    const bool low = dice.OneIn(3);
    const std::uint32_t width = narrow ? 16 : dice.Between(1, 70);
    const std::uint32_t height = low ? 16 : dice.Between(1, 40);
    const std::uint32_t left = dice.Below(40);
    const std::uint32_t top = dice.Below(40);
    const PageRect area{.left = static_cast<std::int32_t>(left),
                        .top = static_cast<std::int32_t>(top),
                        .right = static_cast<std::int32_t>(left + width),
                        .bottom = static_cast<std::int32_t>(top + height)};
    for (const PanelTurn turn : bn::test::kPanelTurns) {
      SCOPED_TRACE(testing::Message() << "round " << round << ": " << width << " by " << height << " pixels at " << left
                                      << "," << top << ", turn " << int{std::to_underlying(turn)});
      // The memory still holds another band.
      std::vector<std::uint32_t> memory(InkBand::WordsFor(width, height), 0xDEADBEEFU);
      InkBand band(memory, area, turn);
      PlainBand plain(area);
      for (std::uint32_t things = dice.Below(8); things > 0; --things) {
        ASSERT_NO_FATAL_FAILURE(DrawOne(dice, area, band, plain));
      }

      ASSERT_EQ(band.HasGray(), plain.HasGray());
      const std::vector<std::uint8_t> levels = plain.Strip(turn, 2, [](std::uint8_t ink) { return 3U - ink; });
      std::vector<std::uint8_t> out(levels.size());
      band.Levels(out);
      ASSERT_EQ(out, levels);
      for (const PlaneRule rule :
           {PlaneRule::kWhite, PlaneRule::kLight, PlaneRule::kDarkGray, PlaneRule::kEitherGray}) {
        const std::vector<std::uint8_t> bits =
            plain.Strip(turn, 1, [rule](std::uint8_t ink) { return bn::test::InPlane(rule, 3U - ink) ? 1U : 0U; });
        out.assign(bits.size(), 0x5A);
        band.Bits(rule, out);
        ASSERT_EQ(out, bits) << "rule " << int{std::to_underlying(rule)};
      }
    }
  }
}

}  // namespace
