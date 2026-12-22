#pragma once

#include "core/input.h"
#include "hw/drawn_key_touch.h"

namespace bn::hw {

// The E-Ink 4 Plus's touch panel (hw/drawn_key_touch.h). It reports in the
// page's reading orientation: x runs across the page to 684 and y down it to
// 1216. The keys drawn below the page come as points at y 1600, as the
// maker's firmware finds them: within 30 of a key's point.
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
