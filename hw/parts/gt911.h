#pragma once

#include <driver/i2c_master.h>

#include <cstdint>
#include <span>

#include "hw/touch_turns.h"

// Goodix's GT911 touch controller, on I2C, which the T5 and the PaperS3
// have. This class finds the controller and reads its reports;
// hw/touch_turns.h parses a report and places its point on the page.
//
// The controller answers at 0x5D or 0x14, whichever its reset left it at.
// Its registers have addresses of two bytes, the high byte first.
//
// One task at a time uses it: the task that starts a board's input calls
// Find() before the timer starts, and from then on only the timer's task
// calls Read(), and Find() again if the controller has not been found. Other
// tasks can share the bus, because ESP-IDF's driver acquires the bus for each
// transfer.

namespace bn::hw {

class Gt911 {
 public:
  // Its product's name, four bytes of ASCII that begin "911".
  static constexpr std::uint16_t kProductRegister = 0x8140;
  // Its largest x and y, two bytes each, low byte first.
  static constexpr std::uint16_t kResolutionRegister = 0x8048;

  // Finds the controller on `bus`: tries each of `addresses` in turn, takes
  // the first at which a part answers with the controller's name, and reads
  // its largest x and y. Returns false if none does. Call it only until it
  // has returned true.
  [[nodiscard]] bool Find(i2c_master_bus_handle_t bus, std::span<const std::uint8_t> addresses) noexcept;

  // Whether Find() has found the controller.
  bool Found() const noexcept { return device_ != nullptr; }

  // Where Find() found it, and the largest x and y it reports.
  std::uint8_t Address() const noexcept { return address_; }
  std::uint16_t XMax() const noexcept { return xMax_; }
  std::uint16_t YMax() const noexcept { return yMax_; }

  // Reads the controller's report. If the report is fresh, clears the
  // controller's flag, as its guide requires, so that the next report can
  // replace it. Returns a report that is not fresh if the controller has
  // none, did not answer, or has not been found.
  [[nodiscard]] TouchReport Read() noexcept;

 private:
  bool ReadRegister(std::uint16_t reg, std::span<std::uint8_t> bytes) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
  std::uint8_t address_ = 0;
  std::uint16_t xMax_ = 0;
  std::uint16_t yMax_ = 0;
};

}  // namespace bn::hw
