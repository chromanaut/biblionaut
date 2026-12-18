#include "core/input.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "core/haptics.h"
#include "esp32/bring_up.h"
#include "esp32/polled_input.h"
#include "hw/motor_pulse.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"
#include "metalio4plus/board.h"

// The E-Ink 4 Plus's input: its keys and its touch panel.
//
// The keys: the two volume keys turn the page, the upper one back (Up) and
// the lower one forward (Down); the power key is Power; BOOT (GPIO61), which
// is not one of the keys on the case, is Confirm, which opens the book
// viewer's menu. The volume and power keys are on the expander's port 1
// (metalio4plus/board.h), and each reads low while it is pressed, as BOOT
// does.
//
// The touch panel, an FT6336U, reports in the page's reading orientation,
// as the maker's firmware reads it: x runs across the page to 684 and y down
// it to 1216, with the board held with the keys drawn on the glass below
// the page. A finger on the page acts as on the T5 and the PaperS3
// (hw/touch_turns.h): on the left third it holds Up, anywhere else Down, and
// on the band across the bottom it holds Confirm. The band across the top
// turns no page: it is meant for the front light, which the firmware does
// not drive yet. The keys drawn below the page come as points far below it,
// at y 1600, at x 100 (Home), 200 (Previous) and 300 (Next), as the maker's
// firmware reads them: Home is Back, Previous is Up and Next is Down. A
// finger holds the key or the button where it lands until it lifts.
//
// A timer reads the keys and the touch panel every few milliseconds, as on
// every board (esp32/polled_input.h), and queues what the readings show as
// events.
//
// A finger that lands on a key drawn below the page, or on the page where it
// holds a button, buzzes the vibration motor (core/haptics.h), as the maker's
// firmware buzzes it when a finger lands on a control. The buzz begins at
// the reading that first sees the finger, before the press is debounced, and
// ends at the first reading after kTouchBuzzUs (hw/motor_pulse.h). The
// application turns it off and on (SystemHaptics()). The keys on the case
// give the finger something to feel, so they do not buzz the motor.

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinBoot = GPIO_NUM_61;

// The touch panel: FocalTech's FT6336U, whose chip ID (0x64) is in register
// 0xA3. Its report begins at register 0x02: the number of points in the low
// four bits, then the first point's event and x (its high four bits) and
// x's low byte, and its ID and y (its high four bits) and y's low byte.
constexpr std::uint8_t kTouchAddress = 0x38;
constexpr std::uint8_t kTouchChipId = 0xA3;
constexpr std::uint8_t kFt6336uId = 0x64;
constexpr std::uint8_t kTouchReport = 0x02;
constexpr std::size_t kTouchReportBytes = 5;
// A point's event: 1 is a lift.
constexpr unsigned kTouchLifted = 1;
constexpr TouchFrame kTouchFrame{.xMax = 684, .yMax = 1216, .swap = false, .flipAcross = false, .flipDown = false};
// A touch with no report for this long counts as lifted.
constexpr std::uint64_t kTouchLostUs = 100'000;

// How long a buzz drives the motor, at the least. The maker's firmware drives
// it with 50 Hz pulses for 35 ms at its weakest setting, its default, which
// is on for 14 ms of every 20: on for 28 ms in all. The board's expander has
// no pulses of its own to give, so this firmware drives it for those 28 ms
// at once. The buzz ends at the first reading after them, so it lasts 28 to
// 33 ms.
constexpr std::uint64_t kTouchBuzzUs = 28'000;

// The keys drawn below the page, as the maker's firmware finds them: within
// 30 of a key's point.
constexpr std::uint16_t kDrawnKeysY = 1600;
constexpr std::uint16_t kDrawnKeyReach = 30;
struct DrawnKey {
  std::uint16_t x;
  core::Button button;
};
constexpr std::array<DrawnKey, 3> kDrawnKeys = {{
    {.x = 100, .button = core::Button::kBack},  // Home.
    {.x = 200, .button = core::Button::kUp},    // Previous.
    {.x = 300, .button = core::Button::kDown},  // Next.
}};

bool Near(std::uint16_t value, std::uint16_t point) noexcept {
  return value + kDrawnKeyReach >= point && value <= point + kDrawnKeyReach;
}

// The drawn key at (x, y), if there is one.
std::optional<core::Button> DrawnKeyAt(std::uint16_t x, std::uint16_t y) noexcept {
  if (!Near(y, kDrawnKeysY)) {
    return std::nullopt;
  }
  for (const DrawnKey& key : kDrawnKeys) {
    if (Near(x, key.x)) {
      return key.button;
    }
  }
  return std::nullopt;
}

class Metalio4PlusInput final : public PolledInput {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (Started()) {
      return true;
    }
    if (!IsMetalio4Plus()) {
      return false;  // On another board, the I2C pins serve other purposes.
    }
    gpio_config_t boot = {};
    boot.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinBoot)};
    boot.mode = GPIO_MODE_INPUT;
    // The board has no pull-up of its own on BOOT: without the chip's, the
    // pin floats, and reads low within a second (seen on the device).
    boot.pull_up_en = GPIO_PULLUP_ENABLE;
    (void)gpio_config(&boot);
    // The expander keeps its outputs across a restart. If the board's
    // startup writes failed, the timer must keep trying to stop the motor.
    buzz_.Stop(SetMetalio4PlusMotor);
    FindTouch();
    return StartReading("input");
  }

  // The buzz of a touch. The timer's task drives the motor through it, and
  // the application's task turns it on and off (Buzz).
  MotorPulse& TouchBuzz() noexcept { return buzz_; }

 private:
  bool ReadTouch(std::uint8_t reg, std::uint8_t* bytes, std::size_t count) noexcept {
    return i2c_master_transmit_receive(touch_, &reg, 1, bytes, count, kBoardI2cTimeoutMs) == ESP_OK;
  }

  void FindTouch() noexcept {
    i2c_master_bus_handle_t bus = Metalio4PlusBus();
    if (touch_ != nullptr || bus == nullptr) {
      return;
    }
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kTouchAddress;
    config.scl_speed_hz = kBoardI2cHz;
    if (i2c_master_bus_add_device(bus, &config, &touch_) != ESP_OK) {
      touch_ = nullptr;
      esp_rom_printf("Metalio 4 Plus: the touch panel cannot be added to the bus\n");
      return;
    }
    std::uint8_t id = 0;
    if (!ReadTouch(kTouchChipId, &id, 1) || id != kFt6336uId) {
      esp_rom_printf("Metalio 4 Plus: no FT6336U answers at 0x38 (chip ID %02X)\n", id);
      i2c_master_bus_rm_device(touch_);
      touch_ = nullptr;
    }
  }

  // Reads the touch panel. A finger that is down holds the button where it
  // first landed, until a report shows that it lifted, or no report has come
  // for a while.
  void ReadTouchPanel(std::uint64_t now) noexcept {
    if (touch_ == nullptr) {
      return;
    }
    std::array<std::uint8_t, kTouchReportBytes> report{};
    if (!ReadTouch(kTouchReport, report.data(), report.size())) {
      if (now - lastTouchUs_ > kTouchLostUs) {
        Lift();
      }
      return;
    }
    lastTouchUs_ = now;
    const unsigned points = unsigned{report[0]} & 0x0FU;
    const unsigned event = unsigned{report[1]} >> 6U;
    if (points == 0 || points > 2 || event == kTouchLifted) {
      Lift();
      return;
    }
    const auto x = static_cast<std::uint16_t>(((unsigned{report[1]} & 0x0FU) << 8U) | unsigned{report[2]});
    const auto y = static_cast<std::uint16_t>(((unsigned{report[3]} & 0x0FU) << 8U) | unsigned{report[4]});
    const bool landed = !down_;
    if (landed) {
      down_ = true;
      drawnKey_ = DrawnKeyAt(x, y);
    }
    if (!drawnKey_) {
      // A slide along the top band would set the front light, which the
      // firmware does not drive yet.
      static_cast<void>(finger_.Down(PlaceOnPage(x, y, kTouchFrame)));
    }
    // The band across the top holds no button, and does nothing yet.
    if (landed && (drawnKey_ || finger_.Held())) {
      buzz_.Touch(now, SetMetalio4PlusMotor);
    }
  }

  void Lift() noexcept {
    down_ = false;
    drawnKey_.reset();
    finger_.Lift();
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
    if (gpio_get_level(kPinBoot) == 0) {
      reading |= core::ButtonBit(core::Button::kConfirm);
    }
    return reading;
  }

  void Read(std::uint64_t now) noexcept override {
    core::ButtonSet reading = ReadKeys();
    ReadTouchPanel(now);
    buzz_.Tick(now, SetMetalio4PlusMotor);
    if (drawnKey_) {
      reading |= core::ButtonBit(*drawnKey_);
    } else if (const std::optional<core::Button> held = finger_.Held()) {
      reading |= core::ButtonBit(*held);
    }
    SampleButtons(reading, now);
  }

  // The touch panel, which Start() finds and only the timer's task reads.
  i2c_master_dev_handle_t touch_ = nullptr;
  TouchFinger finger_;
  bool down_ = false;
  std::optional<core::Button> drawnKey_;
  std::uint64_t lastTouchUs_ = 0;
  MotorPulse buzz_{kTouchBuzzUs};
};

Metalio4PlusInput& Input() noexcept {
  static Metalio4PlusInput instance;
  return instance;
}

// The application's switch for the buzz.
class Buzz final : public core::Haptics {
 public:
  bool On() noexcept override { return Input().TouchBuzz().On(); }
  void SetOn(bool on) noexcept override { Input().TouchBuzz().SetOn(on); }
};

}  // namespace

core::Input& SystemInput() noexcept { return Input(); }

core::Haptics* SystemHaptics() noexcept {
  static Buzz instance;
  return IsMetalio4Plus() ? &instance : nullptr;
}

}  // namespace bn::hw
