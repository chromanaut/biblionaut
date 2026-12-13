#include "metalio4plus/power.h"

#include <driver/i2c_master.h>
#include <driver/usb_serial_jtag.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

#include <array>
#include <atomic>
#include <cstdint>

#include "esp32/battery_gauge.h"
#include "metalio4plus/board.h"

// The E-Ink 4 Plus's power.
//
// A BQ27220 gauge (esp32/battery_gauge.h) measures its battery, and a
// CX25601N charges it. The charger also reports whether USB power is
// present. Both are on the board's I2C bus (metalio4plus/board.h). The
// charger's registers are as the maker's firmware reads and writes them
// (main/boards/common/power/cx25601n/cx25601n.cc): its part in register
// 0x38, and in its status register, 0x1E, its input in bits 0 to 2 and its
// charging in bits 3 and 4.
//
// Start() sets the charger up as the maker's firmware does at every start
// (kChargerFieldsBefore and the rest), and starts a timer that asks the
// charger four times a second whether USB power is present. The timer
// connects the USB socket while power is present and disconnects it while
// it is not, without which a computer's USB-C port would not attach the
// board again after an unplug (metalio4plus/board.h).
//
// The device stays awake and at full speed, and the port cannot switch it
// off yet: the maker's firmware does that with a train of pulses on the
// expander's P13, which this firmware does not send.

namespace bn::hw {

namespace {

constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint8_t kChargerStatus = 0x1E;
constexpr std::uint8_t kChargerPart = 0x38;
constexpr std::uint32_t kClockHz = 400000;
// A timeout shorter than FreeRTOS's tick is no time at all (as in
// t5/board.cpp).
constexpr int kTimeoutMs = 20;

constexpr unsigned kInputMask = 0x07U;
constexpr unsigned kInputOtg = 7;
constexpr unsigned kChargingShift = 3;
constexpr unsigned kChargingMask = 0x03U;

// The charger sets bit 7 of register 0x1F while no USB power reaches it: on
// the device the register reads 0x80 on the battery and 0x00 on a
// computer's port. The maker's driver does not read it. The input bits of
// the status register (kInputMask) are no sign of USB power once the setup
// below has turned off D+ and D- detection: they read "none" while the
// charger charges from a computer's port.
constexpr std::uint8_t kChargerInputFlags = 0x1F;
constexpr unsigned kNoInput = 0x80U;

// How often the port's timer asks the charger whether USB power is present.
constexpr std::uint64_t kAskChargerEveryUs = 250000;

// The charger's setup, as the maker's firmware applies it at every start
// (cx25601n.cc, hw_init_defaults()), in the same order, except that this
// code leaves the charging voltage and currents at the charger's own
// defaults. A change to a field of a register, written in one write: the
// register, the field's lowest bit, its mask (before shifting), and the
// value it takes.
struct ChargerField {
  std::uint8_t reg;
  std::uint8_t shift;
  std::uint8_t mask;
  std::uint8_t value;
};
// Before the private registers: D+ and D- detection off (0x15 bit 6), as
// the maker turns it off so that a computer's port does not limit the
// charging current to 500 mA; the input not in high impedance (0x16 bit 4);
// and the charger's I2C watchdog off (0x16 bits 0 and 1), which would
// otherwise return every register to its default whenever no write had
// come for a while.
constexpr std::array kChargerFieldsBefore = {
    ChargerField{.reg = 0x15, .shift = 6, .mask = 0x01, .value = 0},
    ChargerField{.reg = 0x16, .shift = 4, .mask = 0x01, .value = 0},
    ChargerField{.reg = 0x16, .shift = 0, .mask = 0x03, .value = 0},
};
// Three private registers, which the charger accepts only after its unlock
// sequence: the register and the value the maker writes. What they do is
// not documented anywhere this project has found.
constexpr std::uint8_t kChargerUnlock = 0x70;
constexpr std::array<std::uint8_t, 4> kChargerUnlockSequence = {0x00, 0x50, 0x57, 0x44};
constexpr std::uint8_t kChargerUnlocked = 0x03;
constexpr int kChargerUnlockTries = 10;
constexpr std::array<std::array<std::uint8_t, 2>, 3> kChargerPrivate = {{{0x86, 0x06}, {0x3A, 0x10}, {0x46, 0x20}}};
// After them, fields whose meaning is not documented either, then charging
// enabled (0x16 bit 5).
constexpr std::array kChargerFieldsAfter = {
    ChargerField{.reg = 0x14, .shift = 0, .mask = 0x01, .value = 1},
    ChargerField{.reg = 0x18, .shift = 2, .mask = 0x01, .value = 0},
    ChargerField{.reg = 0x1A, .shift = 7, .mask = 0x01, .value = 1},
    ChargerField{.reg = 0x23, .shift = 2, .mask = 0x07, .value = 0x07},
    ChargerField{.reg = 0x24, .shift = 3, .mask = 0x01, .value = 1},
    ChargerField{.reg = 0x16, .shift = 5, .mask = 0x01, .value = 1},
};

class Metalio4PlusPowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return ready_;
    }
    started_ = true;
    i2c_master_bus_handle_t bus = Metalio4PlusBus();
    if (bus == nullptr) {
      return false;
    }
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kCharger;
    config.scl_speed_hz = kClockHz;
    if (i2c_master_bus_add_device(bus, &config, &charger_) != ESP_OK) {
      charger_ = nullptr;
    }
    chargerSetUp_ = SetUpCharger();
    StartAskingCharger();
    std::uint16_t millivolts = 0;
    ready_ = gauge_.Start(bus) && gauge_.Millivolts(millivolts);
    return ready_;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }

  // The gauge's own measurement, made with its own calibration. The gauge
  // measures once a second, so a single reading is enough.
  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    std::uint16_t millivolts = 0;
    if (!ready_ || !gauge_.Millivolts(millivolts)) {
      return {};
    }
    return {.ok = true, .calibrated = true, .millivolts = millivolts, .least = millivolts, .most = millivolts};
  }

  [[nodiscard]] core::BatteryCurrent Current() noexcept override {
    std::int16_t milliamps = 0;
    std::uint16_t mah = 0;
    std::uint16_t fullMah = 0;
    std::uint16_t percent = 0;
    std::int16_t countedOut = 0;
    if (!ready_ || !gauge_.Milliamps(milliamps) || !gauge_.RemainingMah(mah) || !gauge_.FullMah(fullMah) ||
        !gauge_.Percent(percent) || !gauge_.CountedOutMah(countedOut)) {
      return {};
    }
    return {.ok = true,
            .milliamps = milliamps,
            .remainingMah = mah,
            .fullMah = fullMah,
            .percent = percent,
            .countedOutMah = countedOut};
  }

  // What the timer last read (AskCharger()).
  [[nodiscard]] bool ExternalPower() noexcept override { return external_.load(std::memory_order_relaxed); }

  // Of the charger's states, none is known to mean that the charge is done
  // (ChargerStateName()), and no run has measured the battery yet.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}

  // The port cannot switch the device off yet (above), so it stays on.
  void SwitchOff() noexcept override {}

  ChargerReport Charger() noexcept {
    ChargerReport report;
    report.ok = ReadCharger(kChargerPart, report.part) && ReadCharger(kChargerStatus, report.status);
    report.setUp = chargerSetUp_;
    return report;
  }

 private:
  bool ReadCharger(std::uint8_t reg, std::uint8_t& value) noexcept {
    return charger_ != nullptr && i2c_master_transmit_receive(charger_, &reg, 1, &value, 1, kTimeoutMs) == ESP_OK;
  }

  bool WriteCharger(std::uint8_t reg, std::uint8_t value) noexcept {
    const std::array<std::uint8_t, 2> bytes = {reg, value};
    return charger_ != nullptr && i2c_master_transmit(charger_, bytes.data(), bytes.size(), kTimeoutMs) == ESP_OK;
  }

  bool SetChargerField(const ChargerField& change) noexcept {
    std::uint8_t value = 0;
    if (!ReadCharger(change.reg, value)) {
      return false;
    }
    const unsigned mask = unsigned{change.mask} << change.shift;
    const unsigned changed = (unsigned{value} & ~mask) | ((unsigned{change.value} << change.shift) & mask);
    return changed == value || WriteCharger(change.reg, static_cast<std::uint8_t>(changed));
  }

  // Applies the maker's setup to the charger (kChargerFieldsBefore and the
  // rest). Returns false if any step failed; the steps after a failure are
  // still tried.
  bool SetUpCharger() noexcept {
    bool ok = true;
    for (const ChargerField& change : kChargerFieldsBefore) {
      ok = SetChargerField(change) && ok;
    }
    bool unlocked = false;
    for (int attempt = 0; attempt < kChargerUnlockTries && !unlocked; ++attempt) {
      for (const std::uint8_t step : kChargerUnlockSequence) {
        (void)WriteCharger(kChargerUnlock, step);
      }
      std::uint8_t state = 0;
      unlocked = ReadCharger(kChargerUnlock, state) && state == kChargerUnlocked;
    }
    if (unlocked) {
      for (const auto& [reg, value] : kChargerPrivate) {
        ok = WriteCharger(reg, value) && ok;
      }
    }
    ok = WriteCharger(kChargerUnlock, 0x00) && unlocked && ok;
    for (const ChargerField& change : kChargerFieldsAfter) {
      ok = SetChargerField(change) && ok;
    }
    return ok;
  }

  // Asks the charger once, then every kAskChargerEveryUs on a timer, which
  // runs in ESP-IDF's timer task. The I2C driver serializes the timer's
  // transfers with the loop's (Charger()).
  void StartAskingCharger() noexcept {
    if (charger_ == nullptr) {
      return;
    }
    AskCharger();
    esp_timer_create_args_t timer = {};
    timer.callback = &OnTimer;
    timer.arg = this;
    timer.dispatch_method = ESP_TIMER_TASK;
    timer.name = "usb power";
    timer.skip_unhandled_events = true;
    if (esp_timer_create(&timer, &timer_) != ESP_OK || esp_timer_start_periodic(timer_, kAskChargerEveryUs) != ESP_OK) {
      timer_ = nullptr;
    }
  }

  static void OnTimer(void* self) noexcept { static_cast<Metalio4PlusPowerPort*>(self)->AskCharger(); }

  // Records whether USB power is present, and connects the USB socket while
  // it is and disconnects it while it is not (metalio4plus/board.h). A
  // failed read changes nothing.
  void AskCharger() noexcept {
    std::uint8_t flags = 0;
    if (!ReadCharger(kChargerInputFlags, flags)) {
      return;
    }
    const bool present = (unsigned{flags} & kNoInput) == 0;
    external_.store(present, std::memory_order_relaxed);
    if (present != usbConnected_) {
      ConnectMetalio4PlusUsb(present);
      usbConnected_ = present;
      hostAwaited_ = present;
    }
    // ESP-IDF's driver for the USB-Serial-JTAG unit moves the next part of
    // its buffer into the unit only when the host has collected the last
    // one. On the device, after the cable went back in, the driver moved
    // nothing more and the console stayed silent. A line written straight
    // into the unit, as the ROM writes it, gives the host something to
    // collect, after which the driver goes on.
    if (hostAwaited_ && usb_serial_jtag_is_connected()) {
      hostAwaited_ = false;
      esp_rom_printf("Metalio 4 Plus: USB power is back, and a host is connected\n");
    }
  }

  BatteryGauge gauge_;
  i2c_master_dev_handle_t charger_ = nullptr;
  esp_timer_handle_t timer_ = nullptr;
  // Written by the timer's task and read by the loop's. Nothing else depends
  // on it, so it needs no ordering.
  std::atomic<bool> external_{false};
  // Whether the socket is connected. IsMetalio4Plus() connected it; after
  // that, only AskCharger() reads or changes it, first in the task that
  // calls Start() and then in the timer's task, which starts after that
  // call.
  bool usbConnected_ = true;
  // Whether the socket was connected again and no host has connected since.
  // Only AskCharger() reads or changes it.
  bool hostAwaited_ = false;
  bool started_ = false;
  bool ready_ = false;
  bool chargerSetUp_ = false;
};

Metalio4PlusPowerPort& Port() noexcept {
  static Metalio4PlusPowerPort instance;
  return instance;
}

}  // namespace

core::Power& Metalio4PlusPower() noexcept { return Port(); }

ChargerReport Metalio4PlusCharger() noexcept {
  (void)Port().Start();
  return Port().Charger();
}

const char* ChargerInputName(std::uint8_t status) noexcept {
  switch (unsigned{status} & kInputMask) {
    case 0:
      return "none";
    case 1:
      return "USB (SDP)";
    case 2:
      return "USB (CDP)";
    case 3:
      return "USB (DCP)";
    case 4:
      return "an unknown adapter";
    case 5:
      return "a nonstandard adapter";
    case kInputOtg:
      return "OTG";
    default:
      return "an adapter";
  }
}

const char* ChargerStateName(std::uint8_t status) noexcept {
  switch ((unsigned{status} >> kChargingShift) & kChargingMask) {
    case 0:
      return "not charging";
    case 1:
      return "charging at constant current";
    case 2:
      return "charging at constant voltage";
    default:
      return "topping off";
  }
}

}  // namespace bn::hw
