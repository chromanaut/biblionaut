#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "ui/menu.h"

namespace bn::reader {

// A local time being edited. Only entering Date and time reads the clock.
// Each field opens a list of numbers, generated as the drawer asks for them.
// Leaving without choosing Set clock discards the edits on the next Open.
class ClockMenu final {
 public:
  enum List : std::uint16_t { kSetup = 0x200, kYear, kMonth, kDay, kHour, kMinute };
  static constexpr bool Has(std::uint16_t list) noexcept { return list >= kSetup && list <= kMinute; }
  static constexpr std::size_t kSave = kMinute - kSetup;

  core::DateTime Draft() const noexcept { return draft_; }
  void Open(core::WallClock& clock) noexcept;
  static std::string Title(std::uint16_t list);
  std::size_t Count(std::uint16_t list) const noexcept;
  ui::MenuItem ItemAt(std::uint16_t list, std::size_t index) const noexcept;
  ui::MenuText TextAt(std::uint16_t list, std::size_t index) const;
  ui::MenuAfter Choose(core::WallClock& clock, std::uint16_t list, std::size_t index) noexcept;

 private:
  // The first number and the selected number of a field's list.
  std::uint16_t First(std::uint16_t list) const noexcept;
  std::uint16_t Value(std::uint16_t list) const noexcept;
  core::DateTime earliest_;
  core::DateTime draft_;
  core::WallClockStatus status_ = core::WallClockStatus::kOk;
  bool attempted_ = false;
};

}  // namespace bn::reader
