#pragma once

#include "core/input.h"
#include "hw/drawn_key_touch.h"

namespace bn::hw {

// The E-Ink 4's touch panel (hw/drawn_key_touch.h). It reports in the page's
// reading orientation, as the maker's firmware reads it: x runs across the
// page to 480 and y down it to 800. The keys drawn below the page come as
// points at y 900, which the maker's firmware matches exactly. From left to
// right they are Home (x 80), Previous (x 400) and Next (x 240): the middle
// key reports the point furthest across.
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
