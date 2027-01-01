#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "ui/menu.h"

namespace bn::reader {

// The lists of Date and time, in which the reader edits a copy of the local
// time (docs/settings.md, The device's settings in a menu). DeviceMenu owns it.
//
// Open() copies the time from the clock, and discards earlier edits. Only Set
// clock (kSave) writes the copy to the clock.
class ClockMenu final {
 public:
  enum List : std::uint16_t { kSetup = 0x200, kYear, kMonth, kDay, kHour, kMinute };
  static constexpr bool Has(std::uint16_t list) noexcept { return list >= kSetup && list <= kMinute; }
  // The row of kSetup that sets the clock. It follows the rows of the fields.
  static constexpr std::size_t kSave = kMinute - kSetup;

  // Returns the edited time.
  core::DateTime Draft() const noexcept { return draft_; }
  void Open(core::WallClock& clock) noexcept;
  static std::string Title(std::uint16_t list);
  std::size_t Count(std::uint16_t list) const noexcept;
  ui::MenuItem ItemAt(std::uint16_t list, std::size_t index) const noexcept;
  ui::MenuText TextAt(std::uint16_t list, std::size_t index) const;
  ui::MenuAfter Choose(core::WallClock& clock, std::uint16_t list, std::size_t index) noexcept;

 private:
  // Return the first number and the selected number of a field's list.
  std::uint16_t First(std::uint16_t list) const noexcept;
  std::uint16_t Value(std::uint16_t list) const noexcept;
  core::DateTime earliest_;  // The first whole minute that the clock accepts.
  core::DateTime draft_;
  core::WallClockStatus status_ = core::WallClockStatus::kOk;  // The result of the last read or write.
  bool attempted_ = false;                                     // Whether Set clock ran after the last edit.
};

}  // namespace bn::reader
