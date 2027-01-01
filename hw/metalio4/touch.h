#pragma once

#include "core/input.h"
#include "hw/drawn_key_touch.h"

namespace bn::hw {

// The layout of the E-Ink 4's touch panel, which reports in the page's reading
// orientation. The controller reports a drawn key as a point below the page.
// The order of the points differs from the order of the keys: the middle key has
// the largest x.
inline constexpr DrawnKeyLayout kMetalio4Touch = {
    .frame = {.xMax = 480, .yMax = 800, .swap = false, .flipAcross = false, .flipDown = false},
    .reach = 30,
    .keys = {{
        {.x = 80, .y = 900, .button = core::Button::kBack},   // Home, on the left.
        {.x = 400, .y = 900, .button = core::Button::kUp},    // Previous, in the middle.
        {.x = 240, .y = 900, .button = core::Button::kDown},  // Next, on the right.
    }},
};

}  // namespace bn::hw
