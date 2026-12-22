#include "core/input.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>

#include <cstdint>

#include "core/haptics.h"
#include "esp32/polled_input.h"
#include "hw/debounced_menu_key.h"
#include "hw/drawn_key_touch.h"
#include "hw/motor_pulse.h"
#include "hw/platform.h"
#include "metalio4/board.h"
#include "metalio4/touch.h"
#include "parts/point_touch.h"

// The Metalio E-Ink 4's input: its keys and its touch panel.
//
// The keys: the two volume keys turn the page, the upper one back (Up) and
// the lower one forward (Down); they read low among the expander's inputs.
// The power key, on a pin of its own, is Power (metalio4/board.h). BOOT, on
// a pin of its own too, opens the book menu when it is released.
//
// The touch panel, a CST816S, reports in the page's reading orientation, as
// the maker's firmware reads it: x runs across the page to 480 and y down
// it to 800, with the board held with the keys drawn on the glass below the
// page. As on the E-Ink 4 Plus, the screen receives the finger's landing,
// moves and lift, and a finger on a drawn key holds that key until it lifts:
// Home is Back, Previous is Up and Next is Down (metalio4/touch.h).
//
// On a device, the controller answers every reading, with or without a
// finger on the panel. A reading without an answer is a reading without a
// finger.
//
// A finger landing on the page or a drawn key buzzes the motor, as on the
// E-Ink 4 Plus. The buzz begins at the reading that first sees the finger
// and ends at the first reading after kTouchBuzzUs (hw/motor_pulse.h). The
// main rail, which powers the motor, is on only for the buzz
// (metalio4/board.h). The application turns the buzz off and on
// (SystemHaptics()). The keys on the case give the finger something to
// feel, so they do not buzz the motor.
//
// A timer reads the keys and the touch panel every few milliseconds, as on
// every board (esp32/polled_input.h), and queues what the readings show as
// events. A reading that the expander does not answer shows the volume keys
// up.

namespace bn::hw {

namespace {

// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;

// How long a buzz drives the motor, at the least: the length of the maker's
// firmware's pulse. The buzz ends at the first reading after it, so it lasts
// 35 to 40 ms.
constexpr std::uint64_t kTouchBuzzUs = 35'000;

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
    // If the board's startup writes failed, the timer must keep trying to
    // stop the motor and switch its rail off.
    buzz_.Stop(SetMetalio4Motor);
    // The firmware that ran before may have put the controller to sleep
    // for good, and only a reset wakes it then. A touch panel that cannot
    // be added leaves the keys.
    ResetMetalio4Touch();
    if (!touch_.Start(Metalio4Bus(), kMetalio4TouchAddress)) {
      esp_rom_printf("Metalio 4: the touch panel cannot be added to the bus\n");
    }
    return StartReading("input");
  }

  // The buzz of a touch. The timer's task drives the motor through it, and
  // the application's task turns it on and off (SystemHaptics()).
  MotorPulse& TouchBuzz() noexcept { return buzz_; }

 private:
  // A missing report releases the finger after kTouchLostUs.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (!touch_.Started()) {
      return;
    }
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    const PointTouch::Reading reading = touch_.Read(x, y);
    if (reading == PointTouch::Reading::kNoAnswer) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        QueueFinger(finger_.Lift(now));
      }
      return;
    }
    lastTouchUs_ = now;
    if (reading == PointTouch::Reading::kUp) {
      QueueFinger(finger_.Lift(now));
      return;
    }
    const bool landed = !finger_.IsDown();
    const auto eventOnPage = finger_.Down(x, y, now);
    QueueFinger(eventOnPage);
    if (landed && (finger_.Key() || eventOnPage)) {
      buzz_.Touch(now, SetMetalio4Motor);
    }
  }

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
    QueueFinger(menuKey_.Read(gpio_get_level(kMetalio4Boot) == 0, now));
    ReadTouchPanel(now);
    buzz_.Tick(now, SetMetalio4Motor);
    if (const auto key = finger_.Key()) {
      reading |= core::ButtonBit(*key);
    }
    SampleButtons(reading, now);
  }

  // The touch panel, which only the timer's task reads once Start() has
  // added it.
  PointTouch touch_;
  // The board has no light for a hold of BOOT to toggle.
  DebouncedMenuKey menuKey_{false};
  DrawnKeyTouch finger_{kMetalio4Touch};
  std::uint64_t lastTouchUs_ = 0;
  MotorPulse buzz_{kTouchBuzzUs};
};

Metalio4Input& Input() noexcept {
  static Metalio4Input instance;
  return instance;
}

}  // namespace

core::Input& SystemInput() noexcept { return Input(); }

core::Haptics* SystemHaptics() noexcept {
  static MotorPulseSwitch instance(Input().TouchBuzz());
  return IsMetalio4() ? &instance : nullptr;
}

}  // namespace bn::hw
