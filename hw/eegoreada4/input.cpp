#include "core/input.h"

#include <driver/gpio.h>

#include <cstdint>

#include "eegoreada4/board.h"
#include "esp32/polled_input.h"
#include "hw/platform.h"

// The input of the Eegoread A4 and A4 Lite: their three keys, Up, Down and
// Power, each on a pin of its own (eegoreada4/board.h).
//
// The firmware does not read the touch panel or the Home key on it yet: its
// controller reports nothing until it has been given a firmware of its own
// (docs/eegoreada4.md).

namespace bn::hw {

namespace {

class EegoreadA4Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!IsEegoreadA4()) {
      return false;  // On another board these pins serve other purposes.
    }
    ReadyEegoreadA4Keys();
    return StartReading("keys");
  }

 private:
  void Read(std::uint64_t now) noexcept override {
    core::ButtonSet reading = 0;
    if (gpio_get_level(kEegoreadA4Up) == 0) {
      reading |= core::ButtonBit(core::Button::kUp);
    }
    if (gpio_get_level(kEegoreadA4Down) == 0) {
      reading |= core::ButtonBit(core::Button::kDown);
    }
    if (gpio_get_level(kEegoreadA4Power) != 0) {
      reading |= core::ButtonBit(core::Button::kPower);
    }
    SampleButtons(reading, now);
  }
};

}  // namespace

core::Input& SystemInput() noexcept {
  static EegoreadA4Input instance;
  return instance;
}

}  // namespace bn::hw
