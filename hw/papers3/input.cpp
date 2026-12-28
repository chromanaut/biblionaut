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

// The PaperS3's input: its touch panel, a GT911, and nothing else. Its one
// button belongs to the board's power microcontroller, which the processor
// cannot read.
//
// A finger on the panel queues a touch event where it lands, move events
// as it slides, and a lift event where it lifts, each with where it is on
// the page in reading orientation (core::InputEventKind::kTouch,
// hw/touch_turns.h, TouchTrail): the screen decides what they do
// (ui/actions.h). A finger counts as lifted a moment after a report shows
// no finger, or when no report has come for a while. The panel is ignored
// until the application takes touches (hw/touch_contact.h).
//
// The panel raises its interrupt line (GPIO48) when it has a report, but a
// timer reads it every few milliseconds instead, as on every board
// (esp32/polled_input.h), and queues what the readings show as events. If the
// panel does not answer as the input starts, the timer looks for it until it
// does (hw/look_again.h).
//
// That timer does not wake a chip that sleeps lightly while the application is
// idle. The timer then reads the panel once each time something else wakes
// the chip, which the application's loop does every 30 ms (esp32/loop.cpp).
// The panel keeps its report until the firmware has read it, so a finger that
// lands between two readings is found at the next. A finger on the panel, or
// one that may have lifted, keeps the chip awake, so that the readings after
// it come at the timer's rate.
//
// The page's reading orientation on the PaperS3 is portrait, with the USB
// socket on the bottom edge. The touch panel reports in that orientation:
// x runs across the page from the left edge, to 540, and y runs down from
// the top, to 960. So the panel's axes are the page's, unswapped and
// unflipped.

namespace bn::hw {

namespace {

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
      return false;  // On another board, the I2C pins serve other purposes.
    }
    FindTouch(bus);
    return StartReading("touch");
  }

 private:
  // Looks for the touch panel, and reads its largest x and y once it answers.
  // Logs only the first look that misses it.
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

  // Reads the touch panel's report, if it has one, and queues what the finger
  // on it has done.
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

  // The touch panel, and whether a finger is down on it. Start() looks for it
  // before the timer starts, and from then on only the timer's task looks for
  // it and reads it.
  Gt911 touch_;
  LookAgain look_;
  bool touchMissed_ = false;  // A look has not found it.
  TouchFrame touchFrame_;
  TouchContact contact_{Gate()};
  TouchTrail finger_;
  // Keeps the chip awake while a finger is on the panel.
  AwakeHold watching_{"touch"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static PaperS3Input instance;
  return instance;
}

}  // namespace bn::hw
