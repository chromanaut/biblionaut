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

// The E-Ink 4 Plus's power.
//
// A BQ27220 gauge (parts/bq27220.h) measures its battery, and a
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
// Between turns of the application's loop the chip can sleep lightly, once
// the application asks for it (SetMode()), with the front light on or off
// (esp32/light_pwm.h). While it is awake, its clock stays at full speed.
//
// Sleep() stops the timer that asks the charger and the input's timer, waits
// for the power button and restarts the chip, sleeping lightly meanwhile on
// the battery (Sleep(), below).
//
// SwitchOff() sends the train of pulses on the expander's P13 with which the
// maker's firmware switches the board off, after which the power key starts
// it. The maker's firmware uses the charger instead when the battery is low
// (register 0x18). This port does not: the charger is register-compatible
// with TI's BQ25620 where the two have been compared, and that chip's
// shutdown mode ends only when USB power arrives (its datasheet, 8.3.9.1).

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

// The voltage the charger charges the battery to, in 10 mV steps: the low
// five bits in register 0x04's bits 3 to 7, the high four in register 0x05's
// bits 0 to 3, as the maker's driver reads it.
constexpr std::uint8_t kChargeVoltageLow = 0x04;
constexpr std::uint8_t kChargeVoltageHigh = 0x05;
constexpr unsigned kChargeVoltageStepMv = 10;
// The charger has no state that means only "done": it reports 0 both when it
// has ended the charge and when it does not charge. So the port takes the
// charge as done when USB power is present, the charger has reported 0 for
// kIdleAsks readings in a row (10 s), and the battery reads no more than
// kRechargeMv under the voltage it is charged to. TI's BQ25620 begins to
// charge again once the battery falls further than that, with the setting
// that the port gives register 0x14's bit 0 (below). No charge to the end has
// been watched on the device yet.
constexpr unsigned kIdleAsks = 40;
constexpr unsigned kRechargeMv = 200;

// An estimate, not a measurement (docs/battery-calibration.md): the maker's
// table, measured on this battery at about 1,000 mA from a charge to 4.3 V
// (THIRD_PARTY.md, Metalio's firmware for the E-Ink 4 Plus), raised by 95 mV
// for this firmware's much lighter load and stretched to the 4.4 V that the
// maker charges to. The capacity is 97% of the rated 2,000 mAh. This port does
// not set the charging voltage (below), so the model is wrong for a charger
// that has gone back to a lower default.
constexpr core::BatteryModel kMetalio4PlusBattery = {
    .capacityMah = 1950,
    .millivoltsAtTenths = {3400, 3580, 3665, 3725, 3765, 3810, 3870, 3950, 4050, 4190, 4370},
};

// The battery voltage under which the application switches the device off.
// The maker's firmware counts 3,300 mV as empty, from a discharge at about
// 1,000 mA. An awake device draws far less, so its battery reads higher at
// the same charge.
constexpr std::uint16_t kSwitchOffUnderMv = 3400;
// How long the card gets to finish its last command before the power goes
// (as on the X4).
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// The charger sets bit 7 of register 0x1F while no USB power reaches it: on
// the device the register reads 0x80 on the battery and 0x00 on a
// computer's port. The maker's driver does not read it. The input bits of
// the status register (kInputMask) are no sign of USB power once the setup
// below has turned off D+ and D- detection: they read "none" while the
// charger charges from a computer's port.
constexpr std::uint8_t kChargerInputFlags = 0x1F;
constexpr unsigned kNoInput = 0x80U;

// How often the port looks at the power button and asks the charger while it
// waits awake, and how long it waits before it looks again when the chip
// would not sleep.
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(20);

// The record of the last sleep, in memory that a restart keeps (SleepReport,
// power.h). `magic` marks it as written.
constexpr std::uint32_t kSleepMagic = 0x534C5048;  // "SLPH". Earlier records lack the charge validity flag.
struct SleepRecord {
  std::uint32_t magic;
  std::uint32_t ms;
  std::uint32_t wakes;
  std::uint16_t mahBefore;
  std::uint16_t mahAfter;
  std::uint8_t onUsb;
  std::uint8_t chargeKnown;
  std::uint32_t starts;                   // Starts since the device woke.
  std::uint32_t tries;                    // Light sleeps tried,
  std::uint32_t failed;                   // and of those, how many did not sleep;
  std::int32_t lastError;                 // what the last one returned,
  std::uint32_t lastCauses;               // and what woke it.
  std::array<std::uint16_t, 16> changes;  // Wakes that found each input changed,
  std::uint32_t unchanged;                // and none.
  // Whether the board was parked, and what the park did (ParkedBoard, whose
  // own default values would give this record a constructor, which would
  // clear it at every start).
  std::uint8_t parked;
  std::uint8_t linesLow;
  std::uint8_t touch;
  std::uint16_t touchUpMs;
  std::uint16_t touchDownMs;
};
RTC_NOINIT_ATTR SleepRecord sleepRecord;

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

class Metalio4PlusPowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    i2c_master_bus_handle_t bus = kMetalio4PlusBoard.Bus();
    if (bus == nullptr) {
      return false;
    }
    // Retrying the gauge must leave a running charger alone.
    if (charger_ == nullptr && AddI2cPart(bus, kCharger, charger_)) {
      chargerSetUp_ = SetUpCharger();
      ReadChargeVoltage();
      StartAskingCharger();
    }
    ready_ = gauge_.Start(bus);
    return ready_;
  }

  // Nobody has tried a lowered clock on this board, so the port refuses it.
  // Each part's code exempts its own pins from being switched off in light
  // sleep.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    return kMetalio4PlusBoard.Found() ? SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_)
                                      : mode == core::PowerMode::kAwake;
  }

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

  // A failed read leaves the timer's last answer in place. Ask the charger
  // directly before putting an unattended device to sleep.
  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return ReadSupply() == Supply::kBattery; }

  // kIdleAsks says how the port tells that the charge is done. Once it is, it
  // stays done until the charger charges again or USB power goes.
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

  // Waits for the power button, and then restarts the chip, which is how the
  // device wakes (core/power.h). On USB power the chip stays awake, so that a
  // computer can still reach it, and looks at the button every 20 ms. It does
  // the same while the charger does not say whether USB power is present, for
  // up to a second (LightSleepGate). On its battery it sleeps lightly with the
  // board parked (ParkMetalio4PlusForSleep()) until the expander's inputs
  // change, and goes back to sleep unless the power button is down as it
  // wakes: a volume key, or a key released, does not wake the device. Either
  // way, the button must stay down for core::kHoldUs, or the port waits or
  // sleeps again, so that a bump of the button does not wake the device.
  // Before it restarts it records what the sleep cost
  // (Metalio4PlusLastSleep()). The front light goes off first, on USB power
  // as well.
  //
  // The input's timer and the charger's stop before anything is parked. They
  // would otherwise use the I2C bus while the park changes the board's lines
  // and as the chip goes to sleep, which can cut a transfer short and leave a
  // part holding the bus. From then on this task asks the charger itself, so
  // the USB socket still follows USB power (AskCharger()).
  void Sleep() noexcept override {
    // This call does not return, so the loop's task leaves the watchdog.
    (void)esp_task_wdt_delete(nullptr);
    // From here on, the chip sleeps only where this function says so: a light
    // sleep between two of its steps would cut a computer off, and could come
    // while the board is half parked.
    (void)SetMode(core::PowerMode::kAwake);
    HoldMetalio4PlusLightLow();
    StopMetalio4PlusInput();
    (void)esp_timer_stop_blocking(timer_, portMAX_DELAY);
    const auto mahBefore = Charge();
    const std::int64_t began = esp_timer_get_time();
    std::uint32_t wakes = 0;
    bool usbSeen = false;
    LightSleepGate gate;
    // The press that asked for sleep ends first.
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
      // The keys as the chip woke, or, where it did not sleep, as they are.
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

  // Leaves the device on while USB power is present, as the T5's port does:
  // the battery is then charging.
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

  // Whether the power button, down now, stays down for core::kHoldUs from
  // now: as long as any button takes to count as held, which also puts the
  // device to sleep.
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

  // Records what the sleep cost, restores the board, and restarts the chip.
  // The sleep counts as partly on USB power if the port saw USB power while
  // it waited awake (`usbSeen`) or finds it now: USB power that arrives
  // during a light sleep changes none of the expander's inputs, so the chip
  // sleeps on until a key wakes it.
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

  // Reads the voltage the charger charges the battery to; 0 if it does not
  // answer.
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

  // Asks the charger whether USB power is present, keeps the answer for the
  // loop, and connects or disconnects the USB socket if it has changed.
  // Returns the answer. A failed read of either the input flags or the
  // charging status breaks the run of consecutive idle readings on USB power.
  Supply AskCharger() noexcept {
    const Supply supply = ReadSupply();
    const bool present = supply == Supply::kUsb;
    std::uint8_t status = 0;
    const bool idle =
        present && ReadCharger(kChargerStatus, status) && ((unsigned{status} >> kChargingShift) & kChargingMask) == 0;
    idleAsks_ = idle ? std::min(idleAsks_ + 1, kIdleAsks) : 0;
    idle_.store(idleAsks_ == kIdleAsks, std::memory_order_relaxed);

    // Leave the USB socket and the last known power source alone if the
    // charger could not tell us whether USB power is present.
    if (supply == Supply::kUnknown) {
      return supply;
    }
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
    return supply;
  }

  Bq27220 gauge_;
  LightSleepCount sleeps_;
  i2c_master_dev_handle_t charger_ = nullptr;
  esp_timer_handle_t timer_ = nullptr;
  // Written by the timer's task and read by the loop's. Nothing else depends
  // on it, so it needs no ordering.
  std::atomic<bool> external_{false};
  // The same, for whether the charger has reported on USB power that it does
  // not charge for kIdleAsks readings in a row, and how many it has been.
  // Only AskCharger() reads or changes the count.
  std::atomic<bool> idle_{false};
  unsigned idleAsks_ = 0;
  // ChargeDone()'s: its answer, when it reads the battery next, and the
  // voltage the charger charges to, which Start() reads.
  bool chargeDone_ = false;
  std::int64_t nextDoneLookUs_ = 0;
  unsigned chargeVoltageMv_ = 0;
  // Whether the socket is connected. kMetalio4PlusBoard.Found() connected it; after
  // that, only AskCharger() reads or changes it, first in the task that
  // calls Start(), then in the timer's task, which starts after that call,
  // and at last in the task that calls Sleep(), which stops the timer first.
  bool usbConnected_ = true;
  // Whether the socket was connected again and no host has connected since.
  // Only AskCharger() reads or changes it.
  bool hostAwaited_ = false;
  bool ready_ = false;
  bool chargerSetUp_ = false;
  // The light sleeps that Sleep() tried, for its record.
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
