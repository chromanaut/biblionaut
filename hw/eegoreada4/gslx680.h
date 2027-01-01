#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "hw/menu_light_key.h"
#include "hw/touch_turns.h"

namespace bn::hw {

// Drives the GSLX680 touch controller with the program of gslx680-lab v0.2.1:
// loads the program, and turns the program's reports into the events of one
// finger and of the Home sensor (docs/eegoreada4.md, Touch).
//
// The caller provides the transport (Port). Used by one task.
class Gslx680 {
 public:
  static constexpr std::size_t kPageBytes = 129;  // Page number and 128 bytes.
  static constexpr std::size_t kProgramBytes = 22 * kPageBytes;

  // The controller's bus and reset line. Each function that returns a bool
  // returns false if it failed.
  class Port {
   public:
    virtual bool Reset() noexcept = 0;
    virtual bool Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept = 0;
    virtual bool Read(std::uint8_t reg, std::span<std::uint8_t> data) noexcept = 0;
    virtual void Wait(unsigned ms) noexcept = 0;

   protected:
    ~Port() = default;
  };

  // Resets the controller, loads `program` into its RAM, and waits until the
  // program scans the glass. Nothing should touch the glass meanwhile, because
  // the program measures its baseline. `hasLight` makes a hold of Home toggle the
  // light. Returns false if a transfer fails or the program does not run.
  [[nodiscard]] bool Start(Port& port, std::span<const std::uint8_t> program, bool hasLight = false) noexcept;

  // Reads one report, and returns the event that it causes, if any. Call it
  // after each rising edge of the interrupt. While Active(), also call it after
  // 30 ms without an edge, in case the edge of the release was lost.
  [[nodiscard]] std::optional<core::InputEvent> Read(Port& port, std::uint64_t nowUs) noexcept;
  // Returns whether something is on the glass.
  bool Active() const noexcept { return finger_.IsDown() || home_.IsDown() || waitForClear_; }
  // Returns whether touch is unavailable until the next Start(): three readings
  // in a row failed, or the controller restarted.
  bool Failed() const noexcept { return failed_; }

 private:
  TouchTrail finger_;
  std::uint32_t lastScan_ = 0;
  unsigned failures_ = 0;
  unsigned fingerId_ = 0;
  MenuLightKey home_;
  bool hasLight_ = false;
  bool waitForClear_ = false;  // Whether to ignore all contacts until nothing is on the glass.
  bool failed_ = true;

  // Cancels the current contact, and returns the event for it, if any.
  std::optional<core::InputEvent> Cancel(std::uint64_t nowUs) noexcept;
  // Counts a failed reading.
  std::optional<core::InputEvent> Miss(std::uint64_t nowUs) noexcept;
};

}  // namespace bn::hw
