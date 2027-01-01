#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bn::ui {

// The touch areas of a page's parts (ui/page_parts.h), in the page's pixels.
// PageParts adds the areas of each part as it draws the part.
// docs/page-parts.md (Touch areas) lists them.
//
// The rows are separate from the other areas, because each row extends across
// the whole page and can have a slider.
struct PartSpots {
  // The most rows on a page, and the most tabs.
  static constexpr std::size_t kMostRows = 24;
  static constexpr std::size_t kMostTabs = 4;
  // The most areas other than rows: the tabs, Back, the detail of the title bar,
  // Previous, Next, the detail of one heading, and the switch of one row.
  static constexpr std::size_t kMostAreas = kMostTabs + 6;

  // The kind of an area, and the meaning of `which` in Area and Hit.
  enum class Part : std::uint8_t {
    kNothing,
    kRow,          // A row. `which` is its number on the page.
    kBack,         // Back, at the left of the title bar.
    kTitleDetail,  // The detail at the right of the title bar.
    kEarlier,      // Previous, in the foot of a long list.
    kLater,        // Next, in the foot of a long list.
    kTab,          // A tab. `which` is its number.
    kDetail,       // The detail of a heading. `which` is the row below the heading.
    kSwitch,       // The switch of a row. `which` is the row's number on the page.
  };

  // A row, from `top` up to but not including `bottom`. If the row has a
  // slider, its value is 0 at `from`, and the slider's largest value at `to`.
  struct Row {
    std::int16_t top = 0;
    std::int16_t bottom = 0;
    std::int16_t from = 0;
    std::int16_t to = 0;
    // The distance from `from` and from `to` at which the touch area of the
    // minus or the plus begins. 0 if the slider has no buttons.
    std::int16_t buttonGap = 0;
  };

  // An area of any other part. `right` and `bottom` are past its end.
  struct Area {
    Part part = Part::kNothing;
    std::uint8_t which = 0;
    std::int16_t left = 0;
    std::int16_t top = 0;
    std::int16_t right = 0;
    std::int16_t bottom = 0;
  };

  struct Hit {
    Part part = Part::kNothing;
    std::size_t which = 0;
  };

  std::array<Row, kMostRows> rows{};
  std::size_t count = 0;
  std::array<Area, kMostAreas> areas{};
  std::size_t areaCount = 0;

  // Adds an area. Returns false if there are kMostAreas already.
  bool Add(const Area& area) noexcept;
  // Returns whether the page has an area of `part`. Does not look at the rows.
  bool Has(Part part) const noexcept;
  // Returns the part at `x`, `y`. If an area and a row overlap, returns the
  // area.
  Hit At(std::int32_t x, std::int32_t y) const noexcept;
  // Returns the row at `y`, or nullopt.
  std::optional<std::size_t> RowAt(std::int32_t y) const noexcept;
  // Returns the value at `x` of the slider in row `row`, rounded to a whole
  // number from 0 to `most`, the slider's largest value.
  std::uint16_t ValueAt(std::size_t row, std::int32_t x, std::uint16_t most) const noexcept;
};

// A pixel of a page.
struct PagePixel {
  std::int32_t x = 0;
  std::int32_t y = 0;
};
// Returns the pixel under a finger, whose position is `across` and `down` in
// thousandths of a page of `width` by `height` pixels (core::InputEvent). Maps
// 1000 to the last pixel, because a panel whose coordinates run the other way
// reports its first pixel as 1000.
PagePixel PixelUnder(std::uint16_t across, std::uint16_t down, std::int32_t width, std::int32_t height) noexcept;

}  // namespace bn::ui
