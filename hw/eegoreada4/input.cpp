#include "core/input.h"

#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "eegoreada4/board.h"
#include "eegoreada4/power.h"
#include "eegoreada4/touch.h"
#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/start_press.h"
#include "hw/platform.h"

// The input of the Eegoread A4 and A4 Lite: three keys, each on its own pin
// (eegoreada4/board.h), and the touch panel.
//
// A timer reads the keys. A separate task reads the touch controller, so the
// keys work while the controller's program loads, while the I2C bus is busy,
// and if touch fails.
//
// The timer does not wake the chip from light sleep. During light sleep, it
// reads the keys once each time something else wakes the chip, which the
// application's loop does every 30 ms (esp32/loop.cpp). A finger on the glass
// also wakes the chip (eegoreada4/touch.cpp).

namespace bn::hw {

namespace {

class EegoreadA4Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!kEegoreadA4Board.Found()) {
      return false;  // On another board these pins serve other purposes.
    }
    ReadyEegoreadA4Keys();
    if (!StartReading("keys")) {
      return false;
    }
    // Without the touch task, the three keys still work.
    if (xTaskCreate(TouchTask, "bn_touch", 4096, this, 4, nullptr) != pdPASS) {
      TouchUnavailable();
    }
    return true;
  }

 private:
  static void TouchTask(void* context) noexcept {
    auto& input = *static_cast<EegoreadA4Input*>(context);
    EegoreadTouch touch;
    input.touching_.Hold();  // Keeps the chip awake while the program loads.
    if (touch.Start()) {
      while (!touch.Stopped()) {
        if (touch.Touched()) {
          input.touching_.Hold();
        } else {
          input.touching_.Release();
        }
        const auto event = touch.Next();
        if (input.Gate().Takes(touch.Touched())) {
          input.QueueFinger(event);
        }
      }
    }
    touch.Stop();
    input.touching_.Release();
    vTaskDelete(nullptr);
  }

  void Read(std::uint64_t now) noexcept override {
    ReadTouchThatWokeTheChip();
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
    if (Sampler().Settled()) {
      EegoreadA4StartPress().See((Sampler().Down() & core::ButtonBit(core::Button::kPower)) != 0, now);
    }
    if (!Sampler().Settled() || Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // Both keep the chip awake. The timer holds `watching_` while a key is down or
  // changing, and the touch task holds `touching_` while something is on the
  // glass.
  AwakeHold watching_{"keys"};
  AwakeHold touching_{"touch"};
};

}  // namespace

core::Input& SystemInput() noexcept {
  static EegoreadA4Input instance;
  return instance;
}

}  // namespace bn::hw
