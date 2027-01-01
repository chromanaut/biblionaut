#pragma once

#include "core/input.h"
#include "hw/drawn_key_touch.h"

namespace bn::hw {

// The layout of the E-Ink 4 Plus's touch panel (hw/drawn_key_touch.h). The
// controller reports positions in the page's reading orientation. It reports a
// finger on a key drawn below the page as a point at y 1600. Both are as the
// maker's firmware reads them.
inline constexpr DrawnKeyLayout kMetalio4PlusTouch = {
    .frame = {.xMax = 684, .yMax = 1216, .swap = false, .flipAcross = false, .flipDown = false},
    .reach = 30,
    .keys = {{
        {.x = 100, .y = 1600, .button = core::Button::kBack},  // Home.
        {.x = 200, .y = 1600, .button = core::Button::kUp},    // Previous.
        {.x = 300, .y = 1600, .button = core::Button::kDown},  // Next.
    }},
};

}  // namespace bn::hw
