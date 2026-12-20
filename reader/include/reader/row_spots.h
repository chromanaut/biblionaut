#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bn::reader {

// Where MenuDrawer drew the parts of a page of rows, in the page's pixels: a
// list of a menu (reader/menu.h), or a page with sliders (reader/controls.h).
// A finger acts on what it lands on there. Each row runs across the whole
// page. The title bar runs from the top of the page to `barBottom`, with Back
// in its right half where the page has Back. The foot of a long list runs down
// from `footTop`, with Previous in its left half and Next in its right half,
// where it has them.
struct RowSpots {
  // The most rows on a page.
  static constexpr std::size_t kMostRows = 24;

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

  enum class Part : std::uint8_t { kNothing, kRow, kBack, kEarlier, kLater };
  struct Hit {
    Part part = Part::kNothing;
    std::size_t row = 0;  // kRow: which of the rows drawn.
  };

  std::int32_t width = 0;
  std::int32_t barBottom = 0;
  bool back = false;
  std::array<Row, kMostRows> rows{};
  std::size_t count = 0;
  std::int32_t footTop = 0;
  bool earlier = false;
  bool later = false;

  // What `x` across and `y` down is on.
  Hit At(std::int32_t x, std::int32_t y) const noexcept;
  // The row that holds `y`, if one does.
  std::optional<std::size_t> RowAt(std::int32_t y) const noexcept;
  // The value of the slider in row `row`, whose most is `most`, under `x`
  // along its track: the nearest whole value, 0 before the track's start and
  // `most` past its end.
  std::uint16_t ValueAt(std::size_t row, std::int32_t x, std::uint16_t most) const noexcept;
};

}  // namespace bn::reader
