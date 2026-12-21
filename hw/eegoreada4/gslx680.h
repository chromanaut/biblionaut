#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "hw/menu_light_key.h"
#include "hw/touch_turns.h"

namespace bn::hw {

// Protocol of the independent A4 program, gslx680-lab v0.2.1.
// One task owns both the controller and its transport.
class Gslx680 {
 public:
  static constexpr std::size_t kPageBytes = 129;  // Page number and 128 bytes.
  static constexpr std::size_t kProgramBytes = 22 * kPageBytes;

  class Port {
   public:
    virtual bool Reset() noexcept = 0;
    virtual bool Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept = 0;
    virtual bool Read(std::uint8_t reg, std::span<std::uint8_t> data) noexcept = 0;
    virtual void Wait(unsigned ms) noexcept = 0;

   protected:
    ~Port() = default;
  };

  // Load the verified pages into volatile RAM and wait for the first scan.
  [[nodiscard]] bool Start(Port& port, std::span<const std::uint8_t> program, bool hasLight = false) noexcept;

  // Read on a rising edge. While tracking a contact, also read after 30 ms
  // without an edge in case the finger lifted and the interrupt was lost.
  [[nodiscard]] std::optional<core::InputEvent> Read(Port& port, std::uint64_t nowUs) noexcept;
  bool Active() const noexcept { return finger_.IsDown() || home_.IsDown() || waitForClear_; }
  bool Failed() const noexcept { return failed_; }

 private:
  TouchTrail finger_;
  std::uint32_t lastScan_ = 0;
  unsigned failures_ = 0;
  unsigned fingerId_ = 0;
  MenuLightKey home_;
  bool hasLight_ = false;
  bool waitForClear_ = false;
  bool failed_ = true;

  std::optional<core::InputEvent> Cancel(std::uint64_t nowUs) noexcept;
  std::optional<core::InputEvent> Miss(std::uint64_t nowUs) noexcept;
};

}  // namespace bn::hw
