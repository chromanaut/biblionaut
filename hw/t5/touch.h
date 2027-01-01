#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/menu_light_key.h"
#include "hw/touch_contact.h"
#include "hw/touch_gate.h"
#include "hw/touch_turns.h"

namespace bn::hw {

// Converts the T5's touch reports to input events. The GT911 reports a finger
// on the page, or on the key below the page. If a finger slides from one to the
// other, Read() cancels the gesture, and returns no other event until the
// finger lifts (docs/t5.md, The buttons and touch).
//
// `gate` makes Read() ignore the glass until the application accepts touches.
// It must outlive this object. Used by one task.
class T5Touch {
 public:
  explicit constexpr T5Touch(TouchGate& gate) noexcept : contact_(gate) {}

  [[nodiscard]] std::optional<core::InputEvent> Read(const TouchReport& report, const TouchFrame& frame,
                                                     std::uint64_t now) noexcept {
    using enum core::InputEventKind;
    if (!report.fresh && key_.IsDown() && !contact_.Lifting()) {
      // The controller may report the key only when it goes down and when it
      // comes up. The controller keeps each report until the firmware has read
      // it, so the key is down until a new report arrives.
      return key_.Read(true, now);
    }
    const TouchReading reading = !report.fresh                      ? TouchReading::kNoAnswer
                                 : report.key || report.points != 0 ? TouchReading::kDown
                                                                    : TouchReading::kUp;
    switch (contact_.Read(reading, now)) {
      case TouchContact::Finger::kUnsure:
        return std::nullopt;
      case TouchContact::Finger::kUp:
        return key_.IsDown() ? key_.Read(false, contact_.LiftedUs()) : finger_.Lift(contact_.LiftedUs());
      case TouchContact::Finger::kDown:
        break;
    }
    if ((report.key && (report.points != 0 || finger_.IsDown())) || (key_.IsDown() && report.points != 0)) {
      key_.Cancel();
      auto event = finger_.Lift(now);
      if (event) {
        event->kind = kTouchCancel;
      }
      return event;
    }
    return report.key ? key_.Read(true, now) : finger_.Down(PlaceOnPage(report.x, report.y, frame), now);
  }

  // Returns whether a finger is on the page or the key, or may have just lifted
  // (TouchContact::Following()). Keep calling Read() while this is true.
  bool Following() const noexcept { return contact_.Following(); }

 private:
  TouchContact contact_;
  TouchTrail finger_;
  MenuLightKey key_;
};

}  // namespace bn::hw
