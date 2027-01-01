#include "core/input.h"

#include <cstdint>

#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/say_line.h"
#include "hw/look_again.h"
#include "hw/platform.h"  // IWYU pragma: keep (declares SystemInput(), which this file defines)
#include "hw/touch_contact.h"
#include "hw/touch_turns.h"
#include "papers3/board.h"
#include "parts/gt911.h"

// The PaperS3's input: its touch panel, which one timer reads
// (esp32/polled_input.h). docs/papers3.md (Touch) describes it. The controller
// also signals a report on GPIO48, which this code does not use.
//
// The timer does not wake the chip from light sleep. During light sleep, the
// timer reads the touch controller once each time the loop wakes the chip
// (esp32/loop.cpp). The controller keeps its report until the firmware has read
// it. While a finger is on the glass, or may have just lifted, the input keeps
// the chip awake (watching_), so that the timer reads at its full rate.

namespace bn::hw {

namespace {

// The touch panel's axes match the page's in reading orientation.
constexpr bool kTouchSwap = false;
constexpr bool kTouchFlipAcross = false;
constexpr bool kTouchFlipDown = false;

class PaperS3Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    const auto bus = kPaperS3Board.Bus();
    if (bus == nullptr) {
      return false;  // On another board, the I2C pins have other uses.
    }
    FindTouch(bus);
    return StartReading("touch");
  }

 private:
  // Looks for the touch controller, and sets up touchFrame_ once it answers.
  // Logs only the first failure.
  void FindTouch(i2c_master_bus_handle_t bus) noexcept {
    if (touch_.Found()) {
      return;
    }
    if (!touch_.Find(bus, kPaperS3TouchAddresses)) {
      if (!touchMissed_) {
        touchMissed_ = true;
        (void)SayLine("PaperS3: no touch panel answers, so the input keeps looking");
      }
      return;
    }
    touchFrame_ = {.xMax = touch_.XMax(),
                   .yMax = touch_.YMax(),
                   .swap = kTouchSwap,
                   .flipAcross = kTouchFlipAcross,
                   .flipDown = kTouchFlipDown};
    (void)SayLine("PaperS3: touch panel at 0x%02X, x up to %u and y up to %u", unsigned{touch_.Address()},
                  unsigned{touchFrame_.xMax}, unsigned{touchFrame_.yMax});
  }

  // Reads the touch controller's report, if it has one, and queues the events
  // that follow from it.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (!touch_.Found()) {
      if (look_.Due(now)) {
        FindTouch(kPaperS3Board.Bus());
      }
      return;
    }
    const TouchReport report = touch_.Read();
    const TouchReading reading = !report.fresh        ? TouchReading::kNoAnswer
                                 : report.points == 0 ? TouchReading::kUp
                                                      : TouchReading::kDown;
    const TouchContact::Finger finger = contact_.Read(reading, now);
    if (finger == TouchContact::Finger::kUp) {
      watching_.Release();
    } else {
      watching_.Hold();
    }
    switch (finger) {
      case TouchContact::Finger::kUnsure:
        return;
      case TouchContact::Finger::kUp:
        QueueFinger(finger_.Lift(contact_.LiftedUs()));
        return;
      case TouchContact::Finger::kDown:
        QueueFinger(finger_.Down(PlaceOnPage(report.x, report.y, touchFrame_), now));
        return;
    }
  }

  void Read(std::uint64_t now) noexcept override { ReadTouchPanel(now); }

  // Start() uses these members before it starts the timer. After that, only the
  // timer's task uses them.
  Gt911 touch_;
  LookAgain look_;
  bool touchMissed_ = false;  // Whether FindTouch() has logged a failure.
  TouchFrame touchFrame_;
  TouchContact contact_{Gate()};
  TouchTrail finger_;
  // Keeps the chip awake while a finger is on the glass.
  AwakeHold watching_{"touch"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static PaperS3Input instance;
  return instance;
}

}  // namespace bn::hw
