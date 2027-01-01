#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "parts/register_clock.h"

// A clock chip on I2C at 0x68 with the registers of Dallas's DS1307, which is
// what the X3 has. docs/wall-clock.md explains the design.
//
// This project does not know which chip the X3 has. The clock chips of several
// makers answer at 0x68 with the time in the same seven registers, and differ
// in how they report that they lost it:
//
//   - The DS1307 has only a bit that stops it (CH, above the seconds), which is
//     usually set when the chip first gets power.
//   - ST's M41T00S and TI's BQ32002 also have such a bit, and a flag above the
//     minutes that reports that the crystal has stopped.
//   - Maxim's DS3231 never stops while it has power, and has its flag (OSF) in
//     its status register.
//
// They also have different numbers of registers. A read that passes a chip's
// last register continues from its first, so Identify() can distinguish the
// chips without writing to them. If a chip's registers repeat after any other
// number, the driver writes nothing to it, because such a chip may keep its
// time in other registers, as NXP's PCF8523 does at the same address.

namespace bn::hw {

class Ds1307 final : public RegisterClock {
 public:
  static constexpr std::uint8_t kAddress = 0x68;
  // The DS1307's highest bus rate. The other chips are faster.
  static constexpr std::uint32_t kBusHz = 100000;
  // The number of registers that Identify() needs, from 0x00 on, in one
  // transfer.
  static constexpr std::size_t kLookBytes = 32;

  enum class Chip : std::uint8_t {
    kUnknown = 0,  // Another chip, or not read yet.
    kDs1307,       // A DS1307, or an M41T00S or a BQ32002.
    kDs3231,
  };
  // Returns "unknown", "like a DS1307", or "a DS3231".
  static const char* ChipName(Chip chip) noexcept;

  // Returns the chip that has `regs`, its registers from 0x00 on.
  static Chip Identify(std::span<const std::uint8_t, kLookBytes> regs) noexcept;

  Ds1307(RegisterPort& port, const core::DateTime& earliest) noexcept : RegisterClock(port, earliest) {}

  // Identifies the chip, and writes nothing. Returns false if the chip does not
  // answer or is not one of these. Read() and Set() then return kNoAnswer. The
  // caller may try again.
  [[nodiscard]] bool Start() noexcept;
  Chip Found() const noexcept { return chip_; }

 protected:
  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Fetch() noexcept override;
  [[nodiscard]] bool Store(const core::DateTime& time) noexcept override;

 private:
  Chip chip_ = Chip::kUnknown;
};

}  // namespace bn::hw
