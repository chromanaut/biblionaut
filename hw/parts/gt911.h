#pragma once

#include <driver/i2c_master.h>

#include <cstdint>
#include <span>

#include "hw/touch_turns.h"

// Goodix's GT911 touch controller, on I2C, which the T5 and the PaperS3 have.
// This class finds the controller and reads its reports. hw/touch_turns.h
// parses a report and converts its point to a place on the page.
//
// The controller answers at 0x5D or 0x14, depending on its reset. Its registers
// have two-byte addresses, high byte first.
//
// Used by one task at a time: the task that starts a board's input calls Find()
// before the timer starts. From then on, only the timer's task calls Read(),
// and calls Find() again if Find() has not found the controller. Other tasks
// can share the bus, because ESP-IDF's driver acquires the bus for each
// transfer.

namespace bn::hw {

class Gt911 {
 public:
  // The register of the product's name, four bytes of ASCII that begin with
  // "911".
  static constexpr std::uint16_t kProductRegister = 0x8140;
  // The register of the largest x and y, two bytes each, low byte first.
  static constexpr std::uint16_t kResolutionRegister = 0x8048;

  // Finds the controller on `bus`. It tries `addresses` in order, selects the
  // first at which a part returns the controller's name, and reads the largest
  // x and y. Returns false if it does not find the controller. Do not call it
  // again after it has returned true.
  [[nodiscard]] bool Find(i2c_master_bus_handle_t bus, std::span<const std::uint8_t> addresses) noexcept;

  // Returns whether Find() has found the controller.
  bool Found() const noexcept { return device_ != nullptr; }

  // Return the controller's address, and the largest x and y that it reports.
  std::uint8_t Address() const noexcept { return address_; }
  std::uint16_t XMax() const noexcept { return xMax_; }
  std::uint16_t YMax() const noexcept { return yMax_; }

  // Reads the controller's report. If the report is fresh, Read() clears the
  // controller's flag, as the GT911's programming guide requires, so that the
  // next report can replace it. Returns a report that is not fresh if the
  // controller has no new report, does not answer, or has not been found.
  [[nodiscard]] TouchReport Read() noexcept;

 private:
  bool ReadRegister(std::uint16_t reg, std::span<std::uint8_t> bytes) noexcept;

  i2c_master_dev_handle_t device_ = nullptr;
  std::uint8_t address_ = 0;
  std::uint16_t xMax_ = 0;
  std::uint16_t yMax_ = 0;
};

}  // namespace bn::hw
