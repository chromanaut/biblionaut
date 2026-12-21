#include "core/input.h"

#include <driver/gpio.h>

#include <cstdint>

#include "esp32/polled_input.h"
#include "hw/platform.h"
#include "metalio4/board.h"

// The Metalio E-Ink 4's input: its keys.
//
// The two volume keys turn the page, the upper one back (Up) and the lower
// one forward (Down); they read low among the expander's inputs. The power
// key, on a pin of its own, is Power (metalio4/board.h).
//
// A timer reads the keys every few milliseconds, as on every board
// (esp32/polled_input.h), and queues what the readings show as events. A
// reading that the expander does not answer shows the volume keys up.

namespace bn::hw {

namespace {

class Metalio4Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!IsMetalio4()) {
      return false;  // On another board these pins serve other purposes.
    }
    ReadyMetalio4Keys();
    return StartReading("keys");
  }

 private:
  void Read(std::uint64_t now) noexcept override {
    core::ButtonSet reading = 0;
    std::uint16_t inputs = 0;
    if (ReadMetalio4Inputs(inputs)) {
      const unsigned down = ~unsigned{inputs};
      if ((down & kMetalio4VolumeUp) != 0) {
        reading |= core::ButtonBit(core::Button::kUp);
      }
      if ((down & kMetalio4VolumeDown) != 0) {
        reading |= core::ButtonBit(core::Button::kDown);
      }
    }
    if (gpio_get_level(kMetalio4Power) == 0) {
      reading |= core::ButtonBit(core::Button::kPower);
    }
    SampleButtons(reading, now);
  }
};

}  // namespace

core::Input& SystemInput() noexcept {
  static Metalio4Input instance;
  return instance;
}

}  // namespace bn::hw
