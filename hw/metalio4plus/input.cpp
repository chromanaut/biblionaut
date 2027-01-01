#include "core/input.h"

#include <driver/gpio.h>

#include <cstdint>
#include <utility>

#include "core/haptics.h"
#include "esp32/loop.h"
#include "esp32/polled_input.h"
#include "esp32/say_line.h"
#include "hw/debounced_menu_key.h"
#include "hw/drawn_key_touch.h"
#include "hw/look_again.h"
#include "hw/motor_pulse.h"
#include "hw/platform.h"
#include "hw/touch_contact.h"
#include "metalio4plus/board.h"
#include "metalio4plus/input.h"
#include "metalio4plus/light.h"
#include "metalio4plus/touch.h"
#include "parts/point_touch.h"

// The E-Ink 4 Plus's input: its keys, its touch panel, and the vibration motor
// that buzzes at a touch. docs/metalio4plus.md describes them (The keys and the
// touch panel, and The vibration motor).
//
// A timer reads the keys and the touch panel every few milliseconds
// (esp32/polled_input.h), and queues events. The timer does not wake the chip
// from light sleep. While the chip sleeps, the timer runs only once each time
// the application's loop wakes the chip, every 30 ms (esp32/loop.cpp). A key
// that is down or changing, a finger on the glass, and a buzz keep the chip
// awake, so the next readings come at the timer's usual rate.
//
// The motor buzzes when a finger lands on the page or on a drawn key, at the
// first reading that finds the finger, before the press is debounced. The side
// keys do not start a buzz, because the reader feels them move.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_61;

// The touch controller, an FT6336U, and the register of its chip ID.
constexpr std::uint8_t kTouchAddress = 0x38;
constexpr std::uint8_t kTouchChipId = 0xA3;
constexpr std::uint8_t kFt6336uId = 0x64;

// The shortest time for which a buzz drives the motor. The maker's firmware
// drives it with 50 Hz pulses for 35 ms at its weakest setting, the default,
// which are on for 14 ms of every 20, and so for 28 ms in all. The expander
// cannot generate pulses, so this firmware drives the motor for those 28 ms
// without a pause. The buzz ends at the first reading after that, at most 5 ms
// later.
constexpr std::uint64_t kTouchBuzzUs = 28'000;

class Metalio4PlusInput final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    const auto bus = kMetalio4PlusBoard.Bus();
    if (bus == nullptr) {
      return false;  // On another board, the I2C pins serve other purposes.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    // The board has no pull-up on BOOT. Without the chip's, the pin floats and
    // reads low within a second, as seen on a device.
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    (void)gpio_config(&boot);
    // Keep the pull-up on in light sleep. Otherwise a reading just after the
    // chip wakes could find the key down.
    KeepPullUpThroughSleep(kPinBoot);
    // The expander keeps its outputs across a restart. If the board failed to
    // stop the motor as it started, the timer must keep trying.
    buzz_.Stop(SetMetalio4PlusMotor);
    FindTouch(bus);
    return StartReading("input");
  }

  // The buzz of a touch. The timer's task drives the motor through it, and the
  // application's task switches the buzz on and off.
  MotorPulse& TouchBuzz() noexcept { return buzz_; }

  // Does the work of StopMetalio4PlusInput(). Once the timer has stopped, only
  // the task that calls this drives the motor.
  void Stop() noexcept {
    StopReading();
    buzz_.Stop(SetMetalio4PlusMotor);
  }

 private:
  // Looks for the touch controller, and sets touchFound_ if the controller
  // returns its chip ID. Logs the first failure and the later success.
  void FindTouch(i2c_master_bus_handle_t bus) noexcept {
    std::uint8_t id = 0;
    touchFound_ = touch_.Start(bus, kTouchAddress) && touch_.ReadRegister(kTouchChipId, &id, 1) && id == kFt6336uId;
    if (touchFound_ && touchMissed_) {
      (void)SayLine("Metalio 4 Plus: the FT6336U at 0x38 answers now");
    }
    if (!touchFound_ && !touchMissed_) {
      touchMissed_ = true;
      (void)SayLine("Metalio 4 Plus: no FT6336U answers at 0x38 (chip ID %02X), so the input keeps looking", id);
    }
  }

  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (!touchFound_) {
      // The input cannot tell what is on the glass, so it reports a finger to
      // the gate. If a hand is on the glass when the controller first answers,
      // the gate therefore ignores the hand until it lifts, even if the
      // application already accepts touches.
      (void)Gate().Takes(true);
      if (look_.Due(now)) {
        FindTouch(kMetalio4PlusBoard.Bus());
      }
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
      buzz_.Touch(now, SetMetalio4PlusMotor);
    }
  }

  core::ButtonSet ReadKeys() noexcept {
    core::ButtonSet reading = 0;
    std::uint8_t keys = 0;
    if (ReadMetalio4PlusKeys(keys)) {
      const unsigned pressed = ~unsigned{keys};
      if ((pressed & kKeyVolumeUp) != 0) {
        reading |= core::ButtonBit(core::Button::kUp);
      }
      if ((pressed & kKeyVolumeDown) != 0) {
        reading |= core::ButtonBit(core::Button::kDown);
      }
      if ((pressed & kKeyPower) != 0) {
        reading |= core::ButtonBit(core::Button::kPower);
      }
    }
    return reading;
  }

  void Read(std::uint64_t now) noexcept override {
    core::ButtonSet reading = ReadKeys();
    QueueFinger(menuKey_.Read(gpio_get_level(kPinBoot) == 0, now));
    ReadTouchPanel(now);
    buzz_.Tick(now, SetMetalio4PlusMotor);
    if (const auto key = finger_.Key()) {
      reading |= core::ButtonBit(*key);
    }
    SampleButtons(reading, now);
    // Without the hold, the chip could sleep during a buzz, and the motor would
    // run until the chip next wakes.
    if (contact_.Following() || menuKey_.Following() || buzz_.Running() || !Sampler().Settled() ||
        Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // Start() looks for the touch panel before the timer starts. After that, only
  // the timer's task looks for it and reads it.
  PointTouch touch_;
  LookAgain look_;
  bool touchFound_ = false;
  bool touchMissed_ = false;  // Whether a look has failed.
  // BringUpBoard() starts the light, if the device has one, before anything
  // creates the input.
  DebouncedMenuKey menuKey_{Metalio4PlusLight() != nullptr};
  TouchContact contact_{Gate()};
  DrawnKeyTouch finger_{kMetalio4PlusTouch};
  MotorPulse buzz_{kTouchBuzzUs};
  // Keeps the chip awake while a key or a finger is down, or the motor runs.
  AwakeHold watching_{"input"};
};

Metalio4PlusInput& Input() noexcept {
  static Metalio4PlusInput instance;
  return instance;
}

}  // namespace

core::Input& SystemInput() noexcept { return Input(); }

void StopMetalio4PlusInput() noexcept { Input().Stop(); }

core::Haptics* SystemHaptics() noexcept {
  static MotorPulseSwitch instance(Input().TouchBuzz());
  return kMetalio4PlusBoard.Found() ? &instance : nullptr;
}

}  // namespace bn::hw
