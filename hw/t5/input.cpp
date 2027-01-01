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

// The T5's input: BOOT, the user key, the touch panel, and the key below the
// panel, which one timer reads (esp32/polled_input.h). docs/t5.md (The buttons
// and touch) explains what each does.
//
// The timer does not wake the chip from light sleep. During light sleep, the
// timer reads everything once each time the loop wakes the chip
// (esp32/loop.cpp). The touch controller keeps its report until the firmware
// has read it. While a button is down or changing, or a finger is on the glass,
// the input keeps the chip awake (watching_), so that the timer reads at its
// full rate.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_0;
constexpr std::uint8_t kKeyBit = 0x04;  // In the expander's input port 1.

constexpr core::Button kBootButton = core::Button::kRight;
constexpr core::Button kKeyButton = core::Button::kLeft;

// The touch panel's axes match the page's in reading orientation. Taps on its
// corners showed this.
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
      return false;  // On another board, GPIO0 and the I2C pins have other uses.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot);
    // Light sleep would switch the pull-up off, and a reading just after the
    // chip wakes could then show the button as down.
    KeepPullUpThroughSleep(kPinBoot);

    FindTouch(bus);
    return StartReading("buttons");
  }

 private:
  // Looks for the touch controller, and sets up touchFrame_ once it answers.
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
    // If the read fails, the key counts as up. One failed read changes nothing,
    // because the sampler needs two readings that agree.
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

  // Start() uses touch_ before it starts the timer. After that, only the
  // timer's task uses it.
  Gt911 touch_;
  LookAgain look_;
  TouchFrame touchFrame_;
  T5Touch contact_{Gate()};
  // Keeps the chip awake while a button is down or changing, or a finger is on
  // the glass.
  AwakeHold watching_{"input"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static T5Input instance;
  return instance;
}

}  // namespace bn::hw
