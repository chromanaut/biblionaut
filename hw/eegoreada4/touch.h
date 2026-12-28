#pragma once

#include <driver/i2c_master.h>

#include <cstdint>
#include <optional>
#include <span>

#include "core/input.h"
#include "eegoreada4/gslx680.h"

namespace bn::hw {

class EegoreadTouch final : private Gslx680::Port {
 public:
  [[nodiscard]] bool Start() noexcept;
  bool Stopped() const noexcept;
  // Block until an interrupt, a wake from light sleep or a possible missed
  // release. While Touched(), keep the chip awake: the controller's reports
  // then come at every scan.
  std::optional<core::InputEvent> Next() noexcept;
  // Whether something is on the glass, as Next() last found it.
  bool Touched() const noexcept { return controller_.Active(); }
  void Stop() noexcept;

 private:
  bool Reset() noexcept override;
  bool Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept override;
  bool Read(std::uint8_t reg, std::span<std::uint8_t> data) noexcept override;
  void Wait(unsigned ms) noexcept override;

  i2c_master_dev_handle_t device_ = nullptr;
  Gslx680 controller_;
  bool attached_ = false;
};

// Has the touch task read the controller if the controller has woken the chip
// from a light sleep since the last call. The keys' timer calls it at each
// reading, and a reading is due as soon as the chip has slept for 5 ms.
void ReadTouchThatWokeTheChip() noexcept;
void TouchUnavailable() noexcept;
void ParkEegoreadTouch() noexcept;

}  // namespace bn::hw
