#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/menu_light_key.h"
#include "hw/touch_contact.h"
#include "hw/touch_gate.h"
#include "hw/touch_turns.h"

namespace bn::hw {

// The T5's GT911 reports a point on the page or the key below it.
// A contact that crosses between the two must not start a second action.
// `gate` ignores both until the application takes touches, and must outlive
// the object.
class T5Touch {
 public:
  explicit constexpr T5Touch(TouchGate& gate) noexcept : contact_(gate) {}

  [[nodiscard]] std::optional<core::InputEvent> Read(const TouchReport& report, const TouchFrame& frame,
                                                     std::uint64_t now) noexcept {
    using enum core::InputEventKind;
    if (!report.fresh && key_.IsDown() && !contact_.Lifting()) {
      // The controller may report the key only twice, as it goes down and as
      // it comes up. It keeps a report until the firmware has read it, so
      // without a new one the key is still down.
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

  // Whether a finger is on the page or on the key, or may have lifted, so that
  // the readings must keep coming (TouchContact::Following()).
  bool Following() const noexcept { return contact_.Following(); }

 private:
  TouchContact contact_;
  TouchTrail finger_;
  MenuLightKey key_;
};

}  // namespace bn::hw
