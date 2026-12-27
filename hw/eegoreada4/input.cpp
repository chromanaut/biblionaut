#include "core/input.h"

#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "eegoreada4/board.h"
#include "eegoreada4/touch.h"
#include "esp32/polled_input.h"
#include "hw/platform.h"

// The input of the Eegoread A4 and A4 Lite: their three keys, Up, Down and
// Power, each on a pin of its own (eegoreada4/board.h).
//
// The touch task owns the controller. The timer keeps sampling
// keys even while the program loads or the I2C bus is busy. The touch task
// drops what it reads until the application takes touches
// (hw/touch_gate.h).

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
    // A failed touch task leaves the three physical keys available.
    if (xTaskCreate(TouchTask, "bn_touch", 4096, this, 4, nullptr) != pdPASS) {
      TouchUnavailable();
    }
    return true;
  }

 private:
  static void TouchTask(void* context) noexcept {
    auto& input = *static_cast<EegoreadA4Input*>(context);
    EegoreadTouch touch;
    if (touch.Start()) {
      while (!touch.Stopped()) {
        const auto event = touch.Next();
        if (input.Gate().Takes(touch.Touched())) {
          input.QueueFinger(event);
        }
      }
    }
    touch.Stop();
    vTaskDelete(nullptr);
  }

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
