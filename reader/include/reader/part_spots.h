#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bn::reader {

// Where the parts of a page (reader/page_parts.h) are that a finger acts on, in
// the page's pixels. As a page is drawn, each part adds its own areas here,
// under the names in `Part`, and a finger acts on what it lands on.
//
// The rows are apart from the other areas: each runs across the whole page, and
// may have a slider, along which a finger moves.
struct PartSpots {
  // The most rows on a page, and the most tabs.
  static constexpr std::size_t kMostRows = 24;
  static constexpr std::size_t kMostTabs = 4;
  // The most areas besides the rows: the tabs; Back; Previous and Next; and the
  // detail of a heading.
  static constexpr std::size_t kMostAreas = kMostTabs + 4;

  // What an area is.
  enum class Part : std::uint8_t {
    kNothing,
    kRow,      // A row: which of those drawn.
    kBack,     // Back, in the title bar.
    kEarlier,  // Previous, in the foot of a long list,
    kLater,    // and Next.
    kTab,      // A tab: which of them.
    kDetail,   // The detail of a heading: which row the heading is above.
  };

  // A row, from `top` up to but not including `bottom`. A row with a slider has
  // its track from `from`, where the value is 0, to `to`, where it is the
  // slider's most.
  struct Row {
    std::int16_t top = 0;
    std::int16_t bottom = 0;
    std::int16_t from = 0;
    std::int16_t to = 0;
    // Distance from each endpoint to the start of its button's touch area.
    // Zero means the slider has no buttons.
    std::int16_t buttonGap = 0;
  };

  // Any other area, up to but not including `right` and `bottom`.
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

  // Adds an area. False, adding nothing, if there are kMostAreas already.
  bool Add(const Area& area) noexcept;
  // Whether the page has an area of `part`, other than a row.
  bool Has(Part part) const noexcept;
  // What `x` across and `y` down is on. An area comes before a row under it.
  Hit At(std::int32_t x, std::int32_t y) const noexcept;
  // The row that holds `y`, if one does.
  std::optional<std::size_t> RowAt(std::int32_t y) const noexcept;
  // The value of the slider in row `row`, whose most is `most`, under `x`
  // along its track: the nearest whole value, 0 before the track's start and
  // `most` past its end.
  std::uint16_t ValueAt(std::size_t row, std::int32_t x, std::uint16_t most) const noexcept;
};

// A pixel of a page.
struct PagePixel {
  std::int32_t x = 0;
  std::int32_t y = 0;
};
// The pixel of a page `width` by `height` that a finger is on, `across` and
// `down` it in thousandths (core::InputEvent). A finger at the page's far edge,
// at 1000, is on the last pixel.
PagePixel PixelUnder(std::uint16_t across, std::uint16_t down, std::int32_t width, std::int32_t height) noexcept;

}  // namespace bn::reader
