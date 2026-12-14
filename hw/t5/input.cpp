#include "core/input.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>

#include <array>
#include <cstdint>
#include <utility>

#include "esp32/polled_input.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"
#include "parts/gt911.h"
#include "t5/board.h"
#include "t5/light.h"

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
// do (reader/actions.h). The
// panel's own key, below it, turns the front light off and on again
// (t5/light.h).
//
// None of these can raise an interrupt the way the firmware reads them, so
// a timer reads them all every few milliseconds, as on the X4
// (xteink/input.cpp): BOOT from its pin, the key over I2C, which takes
// about a tenth of a millisecond, and then the touch panel's report over
// I2C. The timer queues what the readings show as events.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;  // In the expander's input port 1.

constexpr core::Button kBootButton = core::Button::kRight;
constexpr core::Button kKeyButton = core::Button::kLeft;

// The touch panel: Goodix's GT911 (parts/gt911.h), at either address, in
// the order the firmware tries them (t5/board.h).
constexpr std::array<std::uint8_t, 2> kTouchAddresses = {0x5D, 0x14};
// How the T5's touch panel lies against the page in reading orientation,
// found by tapping its corners (docs/t5.md, The buttons and touch).
constexpr bool kTouchSwap = false;
constexpr bool kTouchFlipAcross = false;
constexpr bool kTouchFlipDown = false;
// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;
// The front key turns the light off or on at most this often, so that one
// press makes one change.
constexpr std::uint64_t kLightStepUs = 300'000;

class T5Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!IsT5()) {
      return false;  // On another board, GPIO0 and the expander serve other purposes.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);

    FindTouch();
    return StartReading("buttons");
  }

 private:
  // Finds the touch panel and reads its largest x and y. Without a touch
  // panel, the timer reads only the buttons.
  void FindTouch() noexcept {
    i2c_master_bus_handle_t bus = T5Bus();
    if (touch_.Found() || bus == nullptr || !touch_.Find(bus, kTouchAddresses)) {
      return;
    }
    touchFrame_ = {.xMax = touch_.XMax(),
                   .yMax = touch_.YMax(),
                   .swap = kTouchSwap,
                   .flipAcross = kTouchFlipAcross,
                   .flipDown = kTouchFlipDown};
    esp_rom_printf("T5: touch panel at 0x%02X, x up to %u and y up to %u\n", static_cast<unsigned>(touch_.Address()),
                   static_cast<unsigned>(touchFrame_.xMax), static_cast<unsigned>(touchFrame_.yMax));
  }

  // Reads the touch panel's report, if it has one, and tracks the finger
  // from where it lands until a report shows that it lifted, or no report
  // has come for a while.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (!touch_.Found()) {
      return;
    }
    const TouchReport report = touch_.Read();
    if (!report.fresh) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        QueueFinger(finger_.Lift(now));
        frontKeyDown_ = false;
      }
      return;
    }
    lastTouchUs_ = now;
    if (report.key && !frontKeyDown_ && now - lastLightUs_ > kLightStepUs) {
      lastLightUs_ = now;
      esp_rom_printf("light: %u thousandths\n", static_cast<unsigned>(ToggleT5Light()));
    }
    frontKeyDown_ = report.key;
    if (report.points == 0) {
      QueueFinger(finger_.Lift(now));
      return;
    }
    const PagePlace place = PlaceOnPage(report.x, report.y, touchFrame_);
    if (!finger_.IsDown()) {
      esp_rom_printf("touch: x %u, y %u; on the page %u across and %u down, in thousandths\n",
                     static_cast<unsigned>(report.x), static_cast<unsigned>(report.y),
                     static_cast<unsigned>(place.across), static_cast<unsigned>(place.down));
    }
    QueueFinger(finger_.Down(place, now));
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
    ReadTouchPanel(now);
    SampleButtons(reading, now);
  }

  // The touch panel, which Start() finds and only the timer's task reads.
  Gt911 touch_;
  TouchFrame touchFrame_;
  TouchTrail finger_;  // The finger on the touch panel.
  std::uint64_t lastTouchUs_ = 0;
  bool frontKeyDown_ = false;
  std::uint64_t lastLightUs_ = 0;
};

}  // namespace

core::Input& SystemInput() noexcept {
  static T5Input instance;
  return instance;
}

}  // namespace bn::hw
