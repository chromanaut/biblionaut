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
  // Block until an interrupt or a possible missed release.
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

void TouchUnavailable() noexcept;
void ParkEegoreadTouch() noexcept;

}  // namespace bn::hw
