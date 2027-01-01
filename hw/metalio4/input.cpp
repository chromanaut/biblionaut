#include "core/input.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>

#include <cstdint>

#include "core/haptics.h"
#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/start_press.h"
#include "hw/debounced_menu_key.h"
#include "hw/drawn_key_touch.h"
#include "hw/motor_pulse.h"
#include "hw/platform.h"
#include "hw/touch_contact.h"
#include "metalio4/board.h"
#include "metalio4/power.h"
#include "metalio4/touch.h"
#include "parts/point_touch.h"

// The Metalio E-Ink 4's input: its keys, its touch panel, and the buzz of a
// touch (docs/metalio4.md, The keys and the touch panel, and The vibration
// motor). A timer reads everything (esp32/polled_input.h). If the expander does
// not answer a reading, the volume keys count as up.
//
// The timer does not wake the chip from light sleep. During light sleep, it
// reads once each time something else wakes the chip, which the application's
// loop does every 30 ms (esp32/loop.cpp).

namespace bn::hw {

namespace {

// The shortest buzz, as on the E-Ink 4 Plus. The timer reads every 5 ms, so a
// touch normally buzzes for 28 to 33 ms.
constexpr std::uint64_t kTouchBuzzUs = 28'000;

class Metalio4Input final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    const auto bus = kMetalio4Board.Bus();
    if (bus == nullptr) {
      return false;  // On another board these pins serve other purposes.
    }
    ReadyMetalio4Keys();
    // If this fails, as the writes at the board's detection may have, the timer
    // keeps trying to stop the motor and to switch its rail off.
    buzz_.Stop(SetMetalio4Motor);
    // The maker's firmware can leave the controller in a sleep that only a
    // reset ends. The keys work even if the touch panel cannot be added.
    ResetMetalio4Touch();
    if (!touch_.Start(bus, kMetalio4TouchAddress)) {
      esp_rom_printf("Metalio 4: the touch panel cannot be added to the bus\n");
    }
    return StartReading("input");
  }

  // The buzz of a touch. The timer's task drives the motor with it, and the
  // application's task enables and disables it (SystemHaptics()).
  MotorPulse& TouchBuzz() noexcept { return buzz_; }

 private:
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (!touch_.Started()) {
      return;
    }
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    const TouchContact::Finger contact = contact_.Read(touch_.Read(x, y), now);
    if (contact == TouchContact::Finger::kUnsure) {
      return;
    }
    if (contact == TouchContact::Finger::kUp) {
      QueueFinger(finger_.Lift(contact_.LiftedUs()));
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
    if (Sampler().Settled()) {
      Metalio4StartPress().See((Sampler().Down() & core::ButtonBit(core::Button::kPower)) != 0, now);
    }
    // A buzz also keeps the chip awake. Otherwise it would last until the chip
    // next wakes.
    if (contact_.Following() || menuKey_.Following() || buzz_.Running() || !Sampler().Settled() ||
        Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // Only the timer's task reads the touch panel after Start() has added it.
  PointTouch touch_;
  // The board has no light for a hold of BOOT to toggle.
  DebouncedMenuKey menuKey_{false};
  TouchContact contact_{Gate()};
  DrawnKeyTouch finger_{kMetalio4Touch};
  MotorPulse buzz_{kTouchBuzzUs};
  // Keeps the chip awake while a key or a finger is down, or the motor runs.
  AwakeHold watching_{"input"};
};

Metalio4Input& Input() noexcept {
  static Metalio4Input instance;
  return instance;
}

}  // namespace

core::Input& SystemInput() noexcept { return Input(); }

core::Haptics* SystemHaptics() noexcept {
  static MotorPulseSwitch instance(Input().TouchBuzz());
  return kMetalio4Board.Found() ? &instance : nullptr;
}

}  // namespace bn::hw
