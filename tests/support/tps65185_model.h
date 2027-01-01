#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "parts/tps65185.h"

// A model of the TPS65185 (parts/tps65185.h) and of the expander that drives
// its lines. The rails are up 12 ms after PWRUP rises, if the ENABLE register
// switches them on, and down 40 ms after PWRUP falls. While the chip sleeps,
// every read and write of its registers fails. The model records each step of
// the driver, and a test selects the faults.

namespace bn::test {

class Tps65185Model {
 public:
  static constexpr unsigned kWakeUp = hw::Tps65185::kWakeUp;
  static constexpr unsigned kPowerUp = hw::Tps65185::kPowerUp;
  static constexpr unsigned kVcomControl = hw::Tps65185::kVcomControl;

  Tps65185Model() { Reset(); }

  bool SetLines(unsigned lines) {
    std::string step = "lines";
    step += (lines & kWakeUp) != 0 ? " WAKEUP" : "";
    step += (lines & kPowerUp) != 0 ? " PWRUP" : "";
    step += (lines & kVcomControl) != 0 ? " VCOM_CTRL" : "";
    step += lines == 0 ? " low" : "";
    steps.push_back(step);
    const bool fails = ++transfers == failAt || refusals > 0;
    refusals -= refusals > 0 ? 1U : 0U;
    if (fails && !failsAfterTheEffect) {
      return false;
    }
    if ((lines & ~held & kPowerUp) != 0) {
      ++rises;
      raisedAtUs_ = nowUs;
      vcomSetBeforeTheRails = registers[3] == kVcomLow;
    }
    if ((held & ~lines & kPowerUp) != 0) {
      fellAtUs_ = nowUs;
    }
    if ((lines & ~held & kVcomControl) != 0) {
      vcomDrivenWithoutRails = PowerGood() != kAllGood;
    }
    if ((lines & kWakeUp) == 0) {
      Reset();
    }
    held = lines;
    return !fails;
  }

  bool Read(std::uint8_t reg, std::uint8_t& value) {
    const std::string step = Hex("read", reg, 0).substr(0, 7);
    // Record repeated reads of one register as one step.
    if (steps.empty() || steps.back() != step) {
      steps.push_back(step);
    }
    if (++transfers == failAt || (held & kWakeUp) == 0 || silent) {
      return false;
    }
    if (reg == 0x10 && oddRevisions > 0) {
      --oddRevisions;
      value = 0xA0;
      return true;
    }
    value = reg == 0x0F ? PowerGood() : registers.at(reg);
    if (reg == 0x07 || reg == 0x08) {
      registers.at(reg) = 0;  // Reading the flags clears them.
    }
    return true;
  }

  bool Write(std::uint8_t reg, std::uint8_t value) {
    steps.push_back(Hex("write", reg, value));
    const bool fails = ++transfers == failAt;
    if ((held & kWakeUp) == 0 || (fails && !failsAfterTheEffect)) {
      return false;
    }
    registers.at(reg) = value;
    if (reg == 0x0D && (value & 0x80U) != 0) {
      registers[0x08] = 0x01;
    }
    if (reg == 0x04) {
      storedVcom = storedVcom || (value & 0x40U) != 0;
      if ((value & 0x80U) != 0) {
        registers[0x07] = 0x02;
        registers[0x03] = 0x8B;
      }
    }
    return !fails;
  }

  bool RailsUp() const { return PowerGood() != 0; }

  // The driver's steps, with repeated reads of one register as one step.
  std::vector<std::string> steps;
  std::array<std::uint8_t, 17> registers{};
  unsigned held = 0;  // The lines that are high.
  std::uint64_t nowUs = 1'000'000;

  // The faults. The transfer with the number `failAt`, counted from 1, returns
  // false. It still has its effect if failsAfterTheEffect is true. The next
  // `refusals` changes to the lines fail in the same way. The next
  // `oddRevisions` reads of the revision return another chip's.
  unsigned transfers = 0;
  unsigned failAt = 0;
  bool failsAfterTheEffect = false;
  unsigned refusals = 0;
  unsigned oddRevisions = 0;
  bool silent = false;     // Every read fails.
  bool railsFail = false;  // The rails never come up.
  bool railsStay = false;  // The rails never read as down.

  // A record of the driver's actions.
  unsigned rises = 0;
  bool vcomSetBeforeTheRails = true;
  bool vcomDrivenWithoutRails = false;
  bool storedVcom = false;

 private:
  static constexpr std::uint8_t kAllGood = 0xFA;
  static constexpr std::uint8_t kVcomLow = 0x8A;  // 1380 mV.

  static std::string Hex(const char* what, unsigned reg, unsigned value) {
    std::array<char, 32> text{};
    (void)std::snprintf(text.data(), text.size(), "%s %02X %02X", what, reg, value);
    return text.data();
  }

  void Reset() {
    registers = {};
    registers[0x00] = 25;
    registers[0x03] = 0x7D;
    registers[0x04] = 0x04;
    registers[0x10] = 0x65;
  }

  std::uint8_t PowerGood() const {
    if ((held & kPowerUp) == 0 || (held & kWakeUp) == 0) {
      return railsStay || (rises > 0 && nowUs - fellAtUs_ < 40'000) ? kAllGood : 0;
    }
    return !railsFail && registers[1] == 0x3F && nowUs - raisedAtUs_ >= 12'000 ? kAllGood : 0;
  }

  std::uint64_t raisedAtUs_ = 0;
  std::uint64_t fellAtUs_ = 0;
};

}  // namespace bn::test
