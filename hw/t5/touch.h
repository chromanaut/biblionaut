#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/menu_light_key.h"
#include "hw/touch_turns.h"

namespace bn::hw {

// The T5's GT911 reports a point on the page or the key below it.
// A contact that crosses between the two must not start a second action.
class T5Touch {
 public:
  [[nodiscard]] std::optional<core::InputEvent> Read(const TouchReport& report, const TouchFrame& frame,
                                                     std::uint64_t now) noexcept {
    using enum core::InputEventKind;
    if (!report.fresh) {
      // A quiet poll alone proves neither a key release nor a hold.
      return now - lastReportUs_ > kTouchLostUs ? finger_.Lift(now) : std::nullopt;
    }
    lastReportUs_ = now;
    if ((report.key && (report.points != 0 || finger_.IsDown())) || (key_.IsDown() && report.points != 0)) {
      key_.Cancel();
      auto event = finger_.Lift(now);
      if (event) {
        event->kind = kTouchCancel;
      }
      return event;
    }
    if (report.key || key_.IsDown()) {
      return key_.Read(report.key, now);
    }
    return report.points == 0 ? finger_.Lift(now) : finger_.Down(PlaceOnPage(report.x, report.y, frame), now);
  }

 private:
  static constexpr std::uint64_t kTouchLostUs = 100'000;
  TouchTrail finger_;
  std::uint64_t lastReportUs_ = 0;
  MenuLightKey key_;
};

}  // namespace bn::hw
