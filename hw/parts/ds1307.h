#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "parts/register_clock.h"

// The clocks that keep their time as Dallas's DS1307 does, on I2C at 0x68,
// which is where the X3 has its clock.
//
// This project does not know which chip the X3 has. Several makers' clocks
// answer at 0x68 with the time in the same seven registers, and differ in how
// they report that they lost it:
//
//   - the DS1307 has only a bit that stops it (CH, above the seconds), which
//     is usually set when the chip is first powered;
//   - ST's M41T00S and TI's BQ32002 have such a bit too, and also a flag above
//     the minutes that says the crystal has stopped at some time;
//   - Maxim's DS3231 never stops while it has power, and has its flag (OSF) in
//     its status register.
//
// They also differ in how many registers they have. A read that goes past a
// chip's last register continues from its first, so the driver tells them
// apart by reading alone (Identify()). It writes nothing to a chip whose
// registers repeat in any other way, because such a chip may keep its time
// elsewhere, as NXP's PCF8523 does at the same address.

namespace bn::hw {

class Ds1307 final : public RegisterClock {
 public:
  static constexpr std::uint8_t kAddress = 0x68;
  // The DS1307's bus rate; the others are faster.
  static constexpr std::uint32_t kBusHz = 100000;
  // How many registers Identify() needs, from 0x00 on in one transfer.
  static constexpr std::size_t kLookBytes = 32;

  enum class Chip : std::uint8_t {
    kUnknown = 0,  // None of these, or not read yet.
    kDs1307,       // A DS1307, or an M41T00S or a BQ32002.
    kDs3231,
  };
  // "unknown", "like a DS1307" or "a DS3231".
  static const char* ChipName(Chip chip) noexcept;

  // The chip that returned `regs`, its registers from 0x00 on.
  static Chip Identify(std::span<const std::uint8_t, kLookBytes> regs) noexcept;

  Ds1307(RegisterPort& port, const core::DateTime& earliest) noexcept : RegisterClock(port, earliest) {}

  // Identifies the chip, and writes nothing. Returns false if the chip does
  // not answer or is not one of these: Read() and Set() then return
  // kNoAnswer. The caller may try again.
  [[nodiscard]] bool Start() noexcept;
  Chip Found() const noexcept { return chip_; }

 protected:
  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Fetch() noexcept override;
  [[nodiscard]] bool Store(const core::DateTime& time) noexcept override;

 private:
  Chip chip_ = Chip::kUnknown;
};

}  // namespace bn::hw
