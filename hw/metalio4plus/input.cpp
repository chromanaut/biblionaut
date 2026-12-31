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

// The E-Ink 4 Plus's input: its keys and its touch panel.
//
// The keys: the two volume keys turn the page, the upper one back (Up) and
// the lower one forward (Down). The power key is Power. These three keys
// read low on the expander's port 1 (metalio4plus/board.h). The separate
// BOOT key (GPIO61) opens the book menu on a short press and toggles the
// light on a hold, just like the T5 face button.
//
// The touch panel, an FT6336U, reports in the page's reading orientation,
// as the maker's firmware reads it: x runs across the page to 684 and y down
// it to 1216, with the board held with the keys drawn on the glass below
// the page. As on the T5 and PaperS3, the screen receives the finger's
// landing, moves and lift. The keys below the page come as points
// at y 1600, at x 100 (Home), 200 (Previous) and 300 (Next), as the maker's
// firmware reads them: Home is Back, Previous is Up and Next is Down. A
// finger on a drawn key holds that key until it lifts.
//
// A timer reads the keys and the touch panel every few milliseconds, as on
// every board (esp32/polled_input.h), and queues what the readings show as
// events. If the touch controller does not answer as the input starts, the
// timer looks for it until it does (hw/look_again.h). That is usual after a
// wake from the battery's sleep, which resets the controller just before the
// chip restarts (metalio4plus/touch_sleep.h).
//
// That timer does not wake a chip that sleeps lightly while the application is
// idle. It then reads everything once each time something else wakes the chip,
// which the application's loop does every 30 ms (esp32/loop.cpp). A key that
// is down or changing, a finger on the glass and a buzz keep the chip awake,
// so that the readings after them come at the timer's rate.
//
// The panel is ignored until the application takes touches, and a finger has
// lifted only once a few readings in a row show none (hw/touch_contact.h).
//
// A finger landing on the page or a drawn key buzzes the motor, as the maker's
// firmware buzzes it when a finger lands on a control. The buzz begins at
// the reading that first sees the finger, before the press is debounced, and
// ends at the first reading after kTouchBuzzUs (hw/motor_pulse.h). The
// application turns it off and on (SystemHaptics()). The keys on the case
// give the finger something to feel, so they do not buzz the motor.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_61;

// The touch panel: FocalTech's FT6336U, whose chip ID (0x64) is in register
// 0xA3 (parts/point_touch.h reads its report).
constexpr std::uint8_t kTouchAddress = 0x38;
constexpr std::uint8_t kTouchChipId = 0xA3;
constexpr std::uint8_t kFt6336uId = 0x64;

// How long a buzz drives the motor, at the least. The maker's firmware drives
// it with 50 Hz pulses for 35 ms at its weakest setting, its default, which
// is on for 14 ms of every 20: on for 28 ms in all. The board's expander has
// no pulses of its own to give, so this firmware drives it for those 28 ms
// at once. The buzz ends at the first reading after them, so it lasts 28 to
// 33 ms.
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
    // The board has no pull-up of its own on BOOT: without the chip's, the
    // pin floats, and reads low within a second (seen on the device).
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    (void)gpio_config(&boot);
    // Light sleep must not switch the pull-up off: a reading just after the
    // chip wakes could then find the key down.
    KeepPullUpThroughSleep(kPinBoot);
    // The expander keeps its outputs across a restart. If the board's
    // startup writes failed, the timer must keep trying to stop the motor.
    buzz_.Stop(SetMetalio4PlusMotor);
    FindTouch(bus);
    return StartReading("input");
  }

  // The buzz of a touch. The timer's task drives the motor through it, and
  // the application's task turns it on and off (Buzz).
  MotorPulse& TouchBuzz() noexcept { return buzz_; }

  // StopMetalio4PlusInput(). Once the timer has stopped, the motor belongs to
  // the task that calls this.
  void Stop() noexcept {
    StopReading();
    buzz_.Stop(SetMetalio4PlusMotor);
  }

 private:
  // Looks for the touch controller, which has been found once it returns its
  // chip ID. Logs the first look that misses it, and the one that then finds
  // it.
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
      // Nothing says what is on the glass, so the gate takes it that a finger
      // is. A hand that rests there as the controller first answers then stays
      // unseen until it lifts, also when the application already takes touches.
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
    // A buzz would otherwise run on until the chip next wakes.
    if (contact_.Following() || menuKey_.Following() || buzz_.Running() || !Sampler().Settled() ||
        Sampler().Down() != 0) {
      watching_.Hold();
    } else {
      watching_.Release();
    }
  }

  // The touch panel. Start() looks for it before the timer starts, and from
  // then on only the timer's task looks for it and reads it.
  PointTouch touch_;
  LookAgain look_;
  bool touchFound_ = false;
  bool touchMissed_ = false;  // A look has not found it.
  // The board starts the light, if it has one, before anything makes the input
  // (BringUpBoard()).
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
