#pragma once

#include <driver/i2c_master.h>

#include <cstddef>
#include <cstdint>

// A touch controller on I2C that reports one point in FocalTech's layout, as
// the FT6336U of the Metalio E-Ink 4 Plus and the CST816S of the Metalio
// E-Ink 4 both do. The report begins at register 02h: the number of points
// in the low four bits; then the first point's event (the top two bits) and
// the high four bits of its x; the low byte of x; the high four bits of its
// y; and the low byte of y. An event of 1 is a lift.
//
// Not for use from two tasks at once.

namespace bn::hw {

class PointTouch {
 public:
  // What one reading found.
  enum class Reading : std::uint8_t {
    kNoAnswer = 0,  // The controller did not answer, as a CST816S does not while it sleeps.
    kUp = 1,        // No finger, or a finger that has just lifted.
    kDown = 2,      // A finger, at (x, y).
  };

  // Adds the controller at `address` to `bus`. Returns false if the driver
  // rejects it. Whether the controller answers is known only when it is
  // read.
  [[nodiscard]] bool Start(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept;
  // Removes the controller from the bus, after which every reading is
  // kNoAnswer.
  void Stop() noexcept;
  bool Started() const noexcept { return device_ != nullptr; }

  // Reads `count` bytes from register `reg`. Returns false if the controller
  // does not answer.
  [[nodiscard]] bool ReadRegister(std::uint8_t reg, std::uint8_t* bytes, std::size_t count) noexcept;

  // Reads the report, and sets `x` and `y` if it holds a finger.
  [[nodiscard]] Reading Read(std::uint16_t& x, std::uint16_t& y) noexcept;

 private:
  i2c_master_dev_handle_t device_ = nullptr;
};

}  // namespace bn::hw
