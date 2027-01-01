#include "metalio4plus/power.h"

#include <driver/i2c_master.h>
#include <driver/usb_serial_jtag.h>
#include <esp_attr.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <utility>

#include "core/input.h"
#include "device_power.h"
#include "esp32/bring_up.h"
#include "esp32/light_sleep.h"
#include "esp32/say_line.h"
#include "hw/usb_supply.h"
#include "metalio4plus/board.h"
#include "metalio4plus/input.h"
#include "metalio4plus/light.h"
#include "metalio4plus/light_sleep_gate.h"
#include "parts/bq27220.h"

// The E-Ink 4 Plus's power port. docs/metalio4plus.md (Power) explains the
// battery, the charger, the USB socket, and the device's sleep.
//
// The registers of the CX25601N charger are as the maker's firmware uses them
// (main/boards/common/power/cx25601n/cx25601n.cc).
//
// SwitchOff() sends pulses on the expander's P13. The maker's firmware uses the
// charger instead when the battery is low (register 0x18). This port does not,
// because the charger may leave that shutdown mode only when USB power arrives.
// TI's BQ25620 behaves so (its datasheet, 8.3.9.1), and its registers match the
// charger's as far as the two have been compared.

namespace bn::hw {

namespace {

constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint8_t kChargerStatus = 0x1E;
constexpr std::uint8_t kChargerPart = 0x38;

constexpr int kFullSpeedMhz = 320;

constexpr unsigned kInputMask = 0x07U;
constexpr unsigned kInputOtg = 7;
constexpr unsigned kChargingShift = 3;
constexpr unsigned kChargingMask = 0x03U;

// The registers of the voltage to which the charger charges the battery, in
// steps of 10 mV: its low five bits are bits 3 to 7 of 0x04, and its high four
// are bits 0 to 3 of 0x05.
constexpr std::uint8_t kChargeVoltageLow = 0x04;
constexpr std::uint8_t kChargeVoltageHigh = 0x05;
constexpr unsigned kChargeVoltageStepMv = 10;
// The limits by which ChargeDone() decides that the charge is done
// (docs/metalio4plus.md, The charger). The charger reports state 0 when it has
// ended the charge, and also when it does not charge for another reason. The
// port therefore requires kIdleAsks such readings in a row (10 s) on USB power,
// and a battery at most kRechargeMv below the charging voltage. Below that,
// TI's BQ25620 starts to charge again, with the value that the port writes to
// bit 0 of register 0x14.
constexpr unsigned kIdleAsks = 40;
constexpr unsigned kRechargeMv = 200;

// An estimate (docs/battery-calibration.md) from the maker's table, which was
// measured at about 1,000 mA from a charge to 4.3 V (THIRD_PARTY.md, Metalio's
// firmware for the E-Ink 4 Plus). The model raises the table by 95 mV for this
// firmware's lighter load, and stretches it to the maker's charging voltage of
// 4.4 V. The capacity is 97% of the rated 2,000 mAh. The port does not set the
// charging voltage, so the model is wrong if the charger has returned to a
// lower default.
constexpr core::BatteryModel kMetalio4PlusBattery = {
    .capacityMah = 1950,
    .millivoltsAtTenths = {3400, 3580, 3665, 3725, 3765, 3810, 3870, 3950, 4050, 4190, 4370},
};

// The battery voltage below which the application switches the device off. The
// maker's firmware counts 3,300 mV as empty, at about 1,000 mA. This firmware
// draws far less, so the battery reads higher at the same charge.
constexpr std::uint16_t kSwitchOffUnderMv = 3400;
// The time that the card has to finish its last command before the power goes,
// as on the X4.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// The charger sets bit 7 of this register while no USB power reaches it, as
// measured on a device. The maker's driver does not read it. Do not use the
// input bits of the status register (kInputMask) for this: once SetUpCharger()
// has turned off the detection on D+ and D-, they read "none" even while the
// charger charges from a computer's port.
constexpr std::uint8_t kChargerInputFlags = 0x1F;
constexpr unsigned kNoInput = 0x80U;

// The pause between two looks at the power key and the charger while the port
// waits awake, and after a light sleep that failed.
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(20);

// The record of the last sleep (SleepReport, power.h), in memory that a restart
// keeps. `magic` marks it as written. Records of older firmware, which lack
// chargeKnown, have another value.
constexpr std::uint32_t kSleepMagic = 0x534C5048;  // "SLPH".
struct SleepRecord {
  std::uint32_t magic;
  std::uint32_t ms;
  std::uint32_t wakes;
  std::uint16_t mahBefore;
  std::uint16_t mahAfter;
  std::uint8_t onUsb;
  std::uint8_t chargeKnown;
  std::uint32_t starts;                   // Starts since the one with which the device woke.
  std::uint32_t tries;                    // Light sleeps that the port tried.
  std::uint32_t failed;                   // Those that failed.
  std::int32_t lastError;                 // The result of the last.
  std::uint32_t lastCauses;               // What woke the chip from the last.
  std::array<std::uint16_t, 16> changes;  // Wakes at which each input had changed.
  std::uint32_t unchanged;                // Wakes at which none had.
  // Whether the port parked the board, and the fields of ParkedBoard. A
  // ParkedBoard would give this record a constructor, which would clear it at
  // every start.
  std::uint8_t parked;
  std::uint8_t linesLow;
  std::uint8_t touch;
  std::uint16_t touchUpMs;
  std::uint16_t touchDownMs;
};
RTC_NOINIT_ATTR SleepRecord sleepRecord;

// How often the port's timer asks the charger whether USB power is present.
constexpr std::uint64_t kAskChargerEveryUs = 250000;

// The setup of the charger that the maker's firmware applies at every start
// (cx25601n.cc, hw_init_defaults()), in the same order, except that this code
// does not set the charging voltage and currents. Each ChargerField is one
// write: a register, the lowest bit of a field, the field's mask before the
// shift, and its new value.
struct ChargerField {
  std::uint8_t reg;
  std::uint8_t shift;
  std::uint8_t mask;
  std::uint8_t value;
};
// Before the private registers: turn off the detection on D+ and D- (0x15 bit
// 6), which would limit the charging current to 500 mA on a computer's port;
// take the input out of high impedance (0x16 bit 4); and turn off the I2C
// watchdog (0x16 bits 0 and 1), which would otherwise reset every register to
// its default after a time without a write.
constexpr std::array kChargerFieldsBefore = {
    ChargerField{.reg = 0x15, .shift = 6, .mask = 0x01, .value = 0},
    ChargerField{.reg = 0x16, .shift = 4, .mask = 0x01, .value = 0},
    ChargerField{.reg = 0x16, .shift = 0, .mask = 0x03, .value = 0},
};
// Three private registers, with the values that the maker writes. The charger
// accepts them only after its unlock sequence. This project has found no
// documentation of them.
constexpr std::uint8_t kChargerUnlock = 0x70;
constexpr std::array<std::uint8_t, 4> kChargerUnlockSequence = {0x00, 0x50, 0x57, 0x44};
constexpr std::uint8_t kChargerUnlocked = 0x03;
constexpr int kChargerUnlockTries = 10;
constexpr std::array<std::array<std::uint8_t, 2>, 3> kChargerPrivate = {{{0x86, 0x06}, {0x3A, 0x10}, {0x46, 0x20}}};
// After the private registers: five fields for which this project has found no
// documentation of this charger, and then enable charging (0x16 bit 5).
constexpr std::array kChargerFieldsAfter = {
    ChargerField{.reg = 0x14, .shift = 0, .mask = 0x01, .value = 1},
    ChargerField{.reg = 0x18, .shift = 2, .mask = 0x01, .value = 0},
    ChargerField{.reg = 0x1A, .shift = 7, .mask = 0x01, .value = 1},
    ChargerField{.reg = 0x23, .shift = 2, .mask = 0x07, .value = 0x07},
    ChargerField{.reg = 0x24, .shift = 3, .mask = 0x01, .value = 1},
    ChargerField{.reg = 0x16, .shift = 5, .mask = 0x01, .value = 1},
};

class Metalio4PlusPowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (gauge_.Started()) {
      return true;
    }
    i2c_master_bus_handle_t bus = kMetalio4PlusBoard.Bus();
    if (bus == nullptr) {
      return false;
    }
    // A second call, which retries the gauge, must leave a running charger
    // alone.
    if (charger_ == nullptr && AddI2cPart(bus, kCharger, charger_)) {
      chargerSetUp_ = SetUpCharger();
      ReadChargeVoltage();
      StartAskingCharger();
    }
    return gauge_.Start(bus);
  }

  // Refuses a lowered clock, because nobody has tried one on this board. The
  // code of each part keeps its own pins on in light sleep.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    return kMetalio4PlusBoard.Found() ? SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_)
                                      : mode == core::PowerMode::kAwake;
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override { return gauge_.Battery(); }
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return gauge_.Current(); }

  // Returns what the timer last read (AskCharger()).
  [[nodiscard]] bool ExternalPower() noexcept override { return external_.load(std::memory_order_relaxed); }

  // Reads the charger again. The timer's last answer is not enough, because it
  // stays in place after a failed read, and a device on USB power must not go
  // to sleep by itself.
  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return ReadSupply() == Supply::kBattery; }

  // Returns whether the charge is done (kIdleAsks explains the rule). It stays
  // done until the charger charges again, USB power goes, or the charger does
  // not answer.
  [[nodiscard]] bool ChargeDone() noexcept override {
    if (!idle_.load(std::memory_order_relaxed)) {
      chargeDone_ = false;
      return false;
    }
    const std::int64_t now = esp_timer_get_time();
    if (chargeDone_ || chargeVoltageMv_ == 0 || now < nextDoneLookUs_) {
      return chargeDone_;
    }
    nextDoneLookUs_ = now + static_cast<std::int64_t>(kAskChargerEveryUs);
    std::uint16_t millivolts = 0;
    if (gauge_.Millivolts(millivolts) && unsigned{millivolts} + kRechargeMv >= chargeVoltageMv_) {
      chargeDone_ = true;
      (void)SayLine("Metalio 4 Plus: charger: the charge is done: the battery reads %u mV, charged to %u mV",
                    unsigned{millivolts}, chargeVoltageMv_);
    }
    return chargeDone_;
  }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kMetalio4PlusBattery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return kSwitchOffUnderMv; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kMetalio4PlusBoard.Found(); }

  // Waits until someone holds the power key for core::kHoldUs, and then
  // restarts the chip, which wakes the device (core/power.h). On the battery,
  // it parks the board, and keeps the chip in light sleep while it waits. On
  // USB power, and for a second after the charger stops answering
  // (LightSleepGate), it keeps the chip awake. docs/metalio4plus.md (Sleep)
  // gives the reasons.
  //
  // Stops the input's timer and the charger's before it parks anything. They
  // would otherwise use the I2C bus while the park changes the board's lines
  // and while the chip goes to sleep, which can cut a transfer short and leave
  // a part holding the bus. From then on, this task asks the charger itself
  // (AskCharger()), so the USB socket still follows USB power.
  void Sleep() noexcept override {
    // This call does not return, so the loop's task leaves the watchdog.
    (void)esp_task_wdt_delete(nullptr);
    // From here on, the chip sleeps only where this function puts it to sleep.
    // A light sleep between two steps would disconnect a computer, or could
    // come while the board is only half parked.
    (void)SetMode(core::PowerMode::kAwake);
    HoldMetalio4PlusLightLow();
    StopMetalio4PlusInput();
    (void)esp_timer_stop_blocking(timer_, portMAX_DELAY);
    const auto mahBefore = Charge();
    const std::int64_t began = esp_timer_get_time();
    std::uint32_t wakes = 0;
    bool usbSeen = false;
    LightSleepGate gate;
    // Wait until the press that requested the sleep ends.
    std::uint8_t keys = 0;
    while (ReadMetalio4PlusKeys(keys) && (unsigned{keys} & kKeyPower) == 0) {
      vTaskDelay(kKeyLookTicks);
    }
    for (;;) {
      const Supply supply = AskCharger();
      if (!gate.MaySleep(supply, esp_timer_get_time())) {
        usbSeen = usbSeen || supply == Supply::kUsb;
        if (ReadMetalio4PlusKeys(keys) && (unsigned{keys} & kKeyPower) == 0 && PowerHeld()) {
          Wake(began, mahBefore, wakes, usbSeen);
        }
        vTaskDelay(kKeyLookTicks);
        continue;
      }
      park_ = ParkMetalio4PlusForSleep();
      parked_ = true;
      const LightSleepTry tried = LightSleepUntilExpanderChanges();
      ++tries_;
      lastError_ = tried.error;
      lastCauses_ = tried.causes;
      if (tried.slept) {
        gate.Slept();
        ++wakes;
        if (tried.keysRead && tried.changed == 0) {
          ++unchanged_;
        }
        for (std::size_t input = 0; input < changes_.size(); ++input) {
          if (((unsigned{tried.changed} >> input) & 1U) != 0 && changes_[input] < UINT16_MAX) {
            ++changes_[input];
          }
        }
      } else {
        ++failed_;
      }
      // If the chip slept, use the keys that were read as it woke. Otherwise,
      // read them now.
      keys = 0xFF;
      if (((tried.slept && tried.keysRead && (unsigned{tried.keys} & kKeyPower) == 0) ||
           (!tried.slept && ReadMetalio4PlusKeys(keys) && (unsigned{keys} & kKeyPower) == 0)) &&
          PowerHeld()) {
        Wake(began, mahBefore, wakes, usbSeen);
      }
      if (!tried.slept) {
        vTaskDelay(kKeyLookTicks);
      }
    }
  }

  // Leaves the device on while USB power is present, because the battery is
  // charging.
  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    if (!kMetalio4PlusBoard.Found() || !ConfirmOnBattery()) {
      return;
    }
    PulseMetalio4PlusOff();
    esp_rom_printf("Metalio 4 Plus: the pulses did not switch the board off\n");
  }

  ChargerReport Charger() noexcept {
    ChargerReport report;
    report.ok = ReadCharger(kChargerPart, report.part) && ReadCharger(kChargerStatus, report.status);
    report.setUp = chargerSetUp_;
    return report;
  }

  SleepReport LastSleep() noexcept {
    SleepReport report;
    if (sleepRecord.magic == kSleepMagic) {
      report = SleepReport{.slept = true,
                           .onUsb = sleepRecord.onUsb != 0,
                           .startsAgo = sleepRecord.starts,
                           .ms = sleepRecord.ms,
                           .chargeKnown = sleepRecord.chargeKnown != 0,
                           .mahBefore = sleepRecord.mahBefore,
                           .mahAfter = sleepRecord.mahAfter,
                           .wakes = sleepRecord.wakes,
                           .tries = sleepRecord.tries,
                           .failed = sleepRecord.failed,
                           .lastError = sleepRecord.lastError,
                           .lastCauses = sleepRecord.lastCauses,
                           .changes = sleepRecord.changes,
                           .unchanged = sleepRecord.unchanged,
                           .parked = sleepRecord.parked != 0,
                           .park = {.linesLow = sleepRecord.linesLow != 0,
                                    .touch = static_cast<TouchPark>(sleepRecord.touch),
                                    .touchUpMs = sleepRecord.touchUpMs,
                                    .touchDownMs = sleepRecord.touchDownMs}};
      ++sleepRecord.starts;
    }
    return report;
  }

 private:
  std::optional<std::uint16_t> Charge() noexcept {
    std::uint16_t mah = 0;
    if (!gauge_.RemainingMah(mah)) {
      return std::nullopt;
    }
    return mah;
  }

  // Returns whether the power key, which is down, stays down for core::kHoldUs
  // from now, like the hold that puts the device to sleep.
  bool PowerHeld() noexcept {
    const std::int64_t from = esp_timer_get_time();
    std::uint8_t keys = 0;
    while (static_cast<std::uint64_t>(esp_timer_get_time() - from) < core::kHoldUs) {
      if (!ReadMetalio4PlusKeys(keys) || (unsigned{keys} & kKeyPower) != 0) {
        return false;
      }
      vTaskDelay(kKeyLookTicks);
    }
    return true;
  }

  // Records the sleep, restores the board, and restarts the chip. The sleep
  // counts as partly on USB power if the port saw USB power while it waited
  // awake (`usbSeen`) or finds it now. USB power that arrives during a light
  // sleep changes no input of the expander, so the chip stays asleep until a
  // key wakes it.
  [[noreturn]] void Wake(std::int64_t began, std::optional<std::uint16_t> mahBefore, std::uint32_t wakes,
                         bool usbSeen) noexcept {
    const auto mahAfter = Charge();
    const bool onUsb = usbSeen || ReadSupply() == Supply::kUsb;
    sleepRecord = SleepRecord{.magic = kSleepMagic,
                              .ms = static_cast<std::uint32_t>((esp_timer_get_time() - began) / 1000),
                              .wakes = wakes,
                              .mahBefore = mahBefore.value_or(0),
                              .mahAfter = mahAfter.value_or(0),
                              .onUsb = static_cast<std::uint8_t>(onUsb ? 1 : 0),
                              .chargeKnown = static_cast<std::uint8_t>(mahBefore && mahAfter),
                              .starts = 0,
                              .tries = tries_,
                              .failed = failed_,
                              .lastError = lastError_,
                              .lastCauses = lastCauses_,
                              .changes = changes_,
                              .unchanged = unchanged_,
                              .parked = static_cast<std::uint8_t>(parked_ ? 1 : 0),
                              .linesLow = static_cast<std::uint8_t>(park_.linesLow ? 1 : 0),
                              .touch = std::to_underlying(park_.touch),
                              .touchUpMs = park_.touchUpMs,
                              .touchDownMs = park_.touchDownMs};
    (void)UnparkMetalio4PlusAfterSleep();
    esp_restart();
  }

  bool ReadCharger(std::uint8_t reg, std::uint8_t& value) noexcept {
    return charger_ != nullptr &&
           i2c_master_transmit_receive(charger_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
  }

  Supply ReadSupply() noexcept {
    std::uint8_t flags = 0;
    if (!ReadCharger(kChargerInputFlags, flags)) {
      return Supply::kUnknown;
    }
    return (unsigned{flags} & kNoInput) == 0 ? Supply::kUsb : Supply::kBattery;
  }

  // Reads the voltage to which the charger charges the battery. It stays 0 if
  // the charger does not answer.
  void ReadChargeVoltage() noexcept {
    std::uint8_t low = 0;
    std::uint8_t high = 0;
    if (ReadCharger(kChargeVoltageLow, low) && ReadCharger(kChargeVoltageHigh, high)) {
      const unsigned steps = ((unsigned{high} & 0x0FU) << 5U) | (unsigned{low} >> 3U);
      chargeVoltageMv_ = steps * kChargeVoltageStepMv;
    }
  }

  bool WriteCharger(std::uint8_t reg, std::uint8_t value) noexcept {
    const std::array<std::uint8_t, 2> bytes = {reg, value};
    return charger_ != nullptr &&
           i2c_master_transmit(charger_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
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

  // Applies the maker's setup to the charger. Returns false if a step failed,
  // but tries the later steps all the same, except that it writes the private
  // registers only if the charger accepted the unlock sequence.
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

  // Asks the charger once, and then every kAskChargerEveryUs from a timer,
  // which runs in ESP-IDF's timer task. The I2C driver serializes the timer's
  // transfers with the loop's.
  void StartAskingCharger() noexcept {
    if (charger_ == nullptr) {
      return;
    }
    (void)AskCharger();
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

  static void OnTimer(void* self) noexcept { (void)static_cast<Metalio4PlusPowerPort*>(self)->AskCharger(); }

  // Asks the charger whether USB power is present, records the answer for the
  // loop, and connects or disconnects the USB socket if the answer changed.
  // Returns the answer. A failed read of the input flags or the charging status
  // restarts the count of idle readings.
  Supply AskCharger() noexcept {
    const Supply supply = ReadSupply();
    const bool present = supply == Supply::kUsb;
    std::uint8_t status = 0;
    const bool idle =
        present && ReadCharger(kChargerStatus, status) && ((unsigned{status} >> kChargingShift) & kChargingMask) == 0;
    idleAsks_ = idle ? std::min(idleAsks_ + 1, kIdleAsks) : 0;
    idle_.store(idleAsks_ == kIdleAsks, std::memory_order_relaxed);

    // If the charger did not answer, keep the last known state and leave the
    // USB socket as it is.
    if (supply == Supply::kUnknown) {
      return supply;
    }
    external_.store(present, std::memory_order_relaxed);
    if (present != usbConnected_) {
      ConnectMetalio4PlusUsb(present);
      usbConnected_ = present;
      hostAwaited_ = present;
    }
    // ESP-IDF's driver for the USB-Serial-JTAG unit moves the next part of its
    // buffer into the unit only when the host has collected the last part. On a
    // device, the driver moved nothing more after a replug, and the console
    // stayed silent. A line that the ROM writes directly into the unit gives
    // the host something to collect, and the driver then continues.
    if (hostAwaited_ && usb_serial_jtag_is_connected()) {
      hostAwaited_ = false;
      esp_rom_printf("Metalio 4 Plus: USB power is back, and a host is connected\n");
    }
    return supply;
  }

  Bq27220 gauge_;
  LightSleepCount sleeps_;
  i2c_master_dev_handle_t charger_ = nullptr;
  esp_timer_handle_t timer_ = nullptr;
  // Whether USB power is present. The timer's task writes it, and the loop's
  // task reads it. No other data depends on it, so it needs no memory ordering.
  std::atomic<bool> external_{false};
  // Whether the charger has reported for kIdleAsks readings in a row, on USB
  // power, that it does not charge. Shared like external_.
  std::atomic<bool> idle_{false};
  unsigned idleAsks_ = 0;  // The number of those readings. Only AskCharger() uses it.
  // For ChargeDone(): its last answer, when it next reads the battery, and the
  // voltage to which the charger charges, which Start() reads.
  bool chargeDone_ = false;
  std::int64_t nextDoneLookUs_ = 0;
  unsigned chargeVoltageMv_ = 0;
  // Whether the USB socket is connected. kMetalio4PlusBoard.Found() connects
  // it. After that, only AskCharger() uses this, in one task at a time: the
  // task that calls Start(), then the timer's task, and then the task that
  // calls Sleep(), which stops the timer first.
  bool usbConnected_ = true;
  // Whether the port has connected the socket again and no host has connected
  // since. Only AskCharger() uses it.
  bool hostAwaited_ = false;
  bool chargerSetUp_ = false;
  // The light sleeps that Sleep() tried, for the record.
  std::uint32_t tries_ = 0;
  std::uint32_t failed_ = 0;
  std::int32_t lastError_ = -1;
  std::uint32_t lastCauses_ = 0;
  std::array<std::uint16_t, 16> changes_{};
  std::uint32_t unchanged_ = 0;
  // Whether Sleep() parked the board, and what the park did.
  bool parked_ = false;
  ParkedBoard park_;
};

Metalio4PlusPowerPort& Port() noexcept {
  static Metalio4PlusPowerPort instance;
  return instance;
}

}  // namespace

core::Power& Metalio4PlusPower() noexcept { return Port(); }

SleepReport Metalio4PlusLastSleep() noexcept { return Port().LastSleep(); }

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
