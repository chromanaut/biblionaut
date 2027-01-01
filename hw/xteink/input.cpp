#include "core/input.h"

#include <driver/gpio.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_sleep.h>

#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "esp32/analog_pin.h"
#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/start_press.h"
#include "hw/platform.h"
#include "xteink/power.h"

// The buttons of the Xteink X4 and X3, which are wired alike.
//
// Six of the seven buttons share two analog pins. Each connects its pin to a
// different point on a chain of resistors, so the pin's voltage shows which
// button is down. If no button is down, the pin reads the full voltage. Only
// Power has its own pin. A voltage cannot raise an interrupt, so a timer reads
// the pins (esp32/polled_input.h).
//
// The timer does not wake the chip from light sleep. During light sleep, it
// reads the pins once each time something else wakes the chip, which the
// application's loop does every 30 ms (esp32/loop.cpp). A button that is down
// or changing keeps the chip awake, so that the next readings come at the
// timer's rate. Power also wakes the chip.
//
// The pins and the voltage levels come from the OpenX4 community SDK
// (THIRD_PARTY.md), which measured them on devices.

namespace bn::hw {

namespace {

constexpr adc_channel_t kFrontButtons = ADC_CHANNEL_1;  // GPIO 1: Back, Confirm, Left, Right.
constexpr adc_channel_t kSideButtons = ADC_CHANNEL_2;   // GPIO 2: Up, Down.
constexpr gpio_num_t kPinPower = GPIO_NUM_3;            // Low while the button is down.

// A reading above this, of 4095, means that no button on the pin is down.
constexpr int kNothingDown = 3900;

// One step of a pin's chain. Readings above `above`, up to the previous step's
// `above`, mean this button.
struct Level {
  int above;
  core::Button button;
};

// Each boundary is halfway between two neighboring readings of an X4, and is
// also correct for an X3. The readings measured with each button down:
//
//         Back  Confirm  Left          Right  Up            Down
//   X4    3510  2690     1490          5      2240          5
//   X3    3565  2722     1484 to 1492  0      2267 to 2269  4 to 5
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
    if (!StartAnalogPin(kFrontButtons) || !StartAnalogPin(kSideButtons)) {
      return false;
    }

    gpio_config_t power = {};
    power.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinPower)};
    power.mode = GPIO_MODE_INPUT;
    power.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&power);
    // A low level on this pin wakes the chip from light sleep. If this set-up
    // fails, the next reading still finds the button down, as it does for the
    // other buttons.
    if (gpio_wakeup_enable(kPinPower, GPIO_INTR_LOW_LEVEL) == ESP_OK) {
      (void)esp_sleep_enable_gpio_wakeup();
    }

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
    // Keep the chip awake while a button is down or changing.
    if (!Sampler().Settled() || Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // Returns the button that is down on a pin. A failed reading counts as no
  // button. A single failure changes nothing, because two readings must agree.
  template <std::size_t Count>
  core::ButtonSet ReadPin(adc_channel_t pin, const std::array<Level, Count>& levels) noexcept {
    const std::optional<int> reading = ReadAnalogPin(pin);
    return reading ? ButtonAt(*reading, levels) : core::ButtonSet{0};
  }

  AwakeHold watching_{"buttons"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static XteinkInput instance;
  return instance;
}

}  // namespace bn::hw
