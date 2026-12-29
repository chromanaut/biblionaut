#include "core/input.h"

#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_sleep.h>
#include <sdkconfig.h>

#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/start_press.h"
#include "hw/platform.h"
#include "xteink/adc.h"
#include "xteink/power.h"

// The Xteink X4's buttons, and the X3's, which are wired alike.
//
// Six of the seven share two analog pins. Each button connects its pin to a
// different point on a chain of resistors, so the pin's voltage shows which
// button is down; with nothing down, the pin reads the full voltage. Only the
// power button has its own pin. A voltage cannot raise an interrupt, so a
// timer reads the pins every few milliseconds, whatever the rest of the
// firmware is doing, and queues what the readings show as events.
//
// That timer does not wake a chip that sleeps while the application is idle.
// The timer then reads the pins once each time something else wakes the
// chip, which the application's loop does every few tens of milliseconds. A
// reading that shows a change keeps the chip awake, so that the readings
// after it come at the timer's rate and the sampler accepts a press as soon
// as it would have if the chip had not slept. A button that is down also
// keeps the chip awake, until it is released. The Power button wakes the
// chip by itself.
//
// The pins and the voltage levels follow the OpenX4 community SDK (see
// THIRD_PARTY.md), which measured them on real devices.

namespace bn::hw {

namespace {

constexpr adc_channel_t kFrontButtons = ADC_CHANNEL_1;  // GPIO 1: Back, Confirm, Left, Right.
constexpr adc_channel_t kSideButtons = ADC_CHANNEL_2;   // GPIO 2: Up, Down.
constexpr gpio_num_t kPinPower = GPIO_NUM_3;            // Low while the button is down.

// A reading above this (of 4095) means no button on the pin is down.
constexpr int kNothingDown = 3900;

// One step of a pin's chain: readings above `above`, and below the previous
// step, mean this button.
struct Level {
  int above;
  core::Button button;
};

// Readings measured with each button down, on an X4: Back about 3510,
// Confirm 2690, Left 1490, Right 5; Up about 2240, Down 5. On an X3: Back
// 3565, Confirm 2722, Left 1484 to 1492, Right 0; Up 2267 to 2269, Down 4
// to 5. Each boundary lies halfway between neighboring X4 readings, and every
// X3 reading falls on the correct side of each boundary.
constexpr std::array<Level, 4> kFrontLevels = {{
    {3100, core::Button::kBack},
    {2090, core::Button::kConfirm},
    {750, core::Button::kLeft},
    {INT_MIN, core::Button::kRight},
}};
constexpr std::array<Level, 2> kSideLevels = {{
    {1120, core::Button::kUp},
    {INT_MIN, core::Button::kDown},
}};

template <std::size_t Count>
core::ButtonSet ButtonAt(int reading, const std::array<Level, Count>& levels) noexcept {
  if (reading > kNothingDown) {
    return 0;
  }
  for (const Level& level : levels) {
    if (reading > level.above) {
      return core::ButtonBit(level.button);
    }
  }
  return 0;
}

class XteinkInput final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!XteinkAdcUse(kFrontButtons) || !XteinkAdcUse(kSideButtons)) {
      return false;
    }

    gpio_config_t power = {};
    power.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinPower)};
    power.mode = GPIO_MODE_INPUT;
    power.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&power);
#if CONFIG_PM_ENABLE
    // While the chip sleeps, this pin going low wakes it. If that cannot be
    // set up, the next reading finds the button down, as it does for the
    // others.
    if (gpio_wakeup_enable(kPinPower, GPIO_INTR_LOW_LEVEL) == ESP_OK) {
      (void)esp_sleep_enable_gpio_wakeup();
    }
#endif

    return StartReading("buttons");
  }

 private:
  void Read(std::uint64_t now) noexcept override {
    core::ButtonSet reading = ReadPin(kFrontButtons, kFrontLevels) | ReadPin(kSideButtons, kSideLevels);
    if (gpio_get_level(kPinPower) == 0) {
      reading |= core::ButtonBit(core::Button::kPower);
    }

    SampleButtons(reading, now);
    if (Sampler().Settled()) {
      X4StartPress().See((Sampler().Down() & core::ButtonBit(core::Button::kPower)) != 0, now);
    }
    // A button change is in progress or a button is down: keep the chip
    // awake for the readings that will resolve it.
    if (!Sampler().Settled() || Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // Which button on one pin is down. A failed reading counts as no button;
  // one such reading alone changes nothing, since two must agree.
  template <std::size_t Count>
  core::ButtonSet ReadPin(adc_channel_t pin, const std::array<Level, Count>& levels) noexcept {
    int reading = 0;
    if (!XteinkAdcRead(pin, reading)) {
      return 0;
    }
    return ButtonAt(reading, levels);
  }

  AwakeHold watching_{"buttons"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static XteinkInput instance;
  return instance;
}

}  // namespace bn::hw
