#include "core/input.h"

#include <driver/gpio.h>

#include <cstdint>
#include <utility>

#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/say_line.h"
#include "hw/look_again.h"
#include "hw/platform.h"  // IWYU pragma: keep (declares SystemInput(), which this file defines)
#include "hw/touch_turns.h"
#include "parts/gt911.h"
#include "t5/board.h"
#include "t5/touch.h"

// The T5's two buttons that the firmware can read: BOOT, on GPIO0, and the
// user key, on the expander's IO1_2, each low while it is down. Touch turns
// the pages (below), so BOOT acts as Right, the next chapter, and the key
// as Left, the previous chapter. The firmware cannot read the T5's reset
// button or its power key.
//
// Its touch panel, a GT911 (hw/touch_turns.h): a finger on the page queues
// a touch event where it lands, move events as it slides, and a lift event
// where it lifts, each with where it is on the page in reading orientation
// (core::InputEventKind::kTouch, TouchTrail). The screen decides what they
// do (ui/actions.h). The key below the panel opens the
// book menu on a tap and toggles the front light on a hold (t5/touch.h).
//
// None of these can raise an interrupt the way the firmware reads them, so
// a timer reads them all every few milliseconds, as on every board
// (esp32/polled_input.h): BOOT from its pin, the key over I2C, which takes
// about a tenth of a millisecond, and then the touch panel's report over
// I2C. The timer queues what the readings show as events. If the touch panel
// does not answer as the input starts, the timer looks for it until it does
// (hw/look_again.h).
//
// That timer does not wake a chip that sleeps lightly while the application is
// idle. It then reads everything once each time something else wakes the chip,
// which the application's loop does every 30 ms (esp32/loop.cpp). The touch
// panel keeps its report until the firmware has read it, so a finger that
// lands between two readings is found at the next. A button that is down or
// changing, and a finger on the page or the key, keep the chip awake, so that
// the readings after it come at the timer's rate.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;  // In the expander's input port 1.

constexpr core::Button kBootButton = core::Button::kRight;
constexpr core::Button kKeyButton = core::Button::kLeft;

// How the T5's touch panel lies against the page in reading orientation,
// found by tapping its corners (docs/t5.md, The buttons and touch).
constexpr bool kTouchSwap = false;
constexpr bool kTouchFlipAcross = false;
constexpr bool kTouchFlipDown = false;

class T5Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    const auto bus = kT5Board.Bus();
    if (bus == nullptr) {
      return false;  // On another board, GPIO0 and the expander serve other purposes.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);
    // Light sleep would switch the pull-up off, and a reading just after the
    // chip wakes could then find the button down.
    KeepPullUpThroughSleep(kPinBoot);

    FindTouch(bus);
    return StartReading("buttons");
  }

 private:
  // Looks for the touch panel, and reads its largest x and y once it answers.
  // Until then, the timer reads only the buttons.
  void FindTouch(i2c_master_bus_handle_t bus) noexcept {
    if (touch_.Found() || !touch_.Find(bus, kT5TouchAddresses)) {
      return;
    }
    touchFrame_ = {.xMax = touch_.XMax(),
                   .yMax = touch_.YMax(),
                   .swap = kTouchSwap,
                   .flipAcross = kTouchFlipAcross,
                   .flipDown = kTouchFlipDown};
    (void)SayLine("T5: touch panel at 0x%02X, x up to %u and y up to %u", unsigned{touch_.Address()},
                  unsigned{touchFrame_.xMax}, unsigned{touchFrame_.yMax});
  }

  void Read(std::uint64_t now) noexcept override {
    core::ButtonSet reading = 0;
    if (gpio_get_level(kPinBoot) == 0) {
      reading |= core::ButtonBit(kBootButton);
    }
    // A failed reading of the key counts as up; one such reading alone
    // changes nothing, since two must agree.
    std::uint8_t keys = 0xFF;
    if (ReadT5Keys(keys) && (keys & kKeyBit) == 0) {
      reading |= core::ButtonBit(kKeyButton);
    }
    if (touch_.Found()) {
      const TouchReport report = touch_.Read();
      const auto event = contact_.Read(report, touchFrame_, now);
      if (event && event->kind == core::InputEventKind::kTouch) {
        (void)SayLine("touch: x %u, y %u; on the page %u across and %u down, in thousandths", unsigned{report.x},
                      unsigned{report.y}, unsigned{event->across}, unsigned{event->down});
      }
      QueueFinger(event);
    } else if (look_.Due(now)) {
      FindTouch(kT5Board.Bus());
    }
    SampleButtons(reading, now);
    if (contact_.Following() || !Sampler().Settled() || Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // The touch panel. Start() looks for it before the timer starts, and from
  // then on only the timer's task looks for it and reads it.
  Gt911 touch_;
  LookAgain look_;
  TouchFrame touchFrame_;
  T5Touch contact_{Gate()};
  // Keeps the chip awake while a button or a finger is down.
  AwakeHold watching_{"input"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static T5Input instance;
  return instance;
}

}  // namespace bn::hw
