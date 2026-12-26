#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "s3panel/panel_bus.h"
#include "s3panel/panel_supply.h"

// The order in which a panel with no controller is powered, driven and let go
// (s3panel/panel_supply.h). Everything that drives such a panel goes through
// DrivePanel(): a refresh (s3panel/panel_controller.h), the T5's first light
// (t5/first_light.h), and the measurement of VCOM on the Metalio E-Ink 4 Plus
// (metalio4plus/panel.h).

namespace bn::hw {

// How far DrivePanel() came.
enum class PanelDrive : std::uint8_t {
  kBusHeld,  // A row that never went out still holds the bus. No voltage came up.
  kNotUp,    // The voltages did not come up.
  kFailed,   // The bus or the panel's drivers did not start, or the frames failed.
  kSent,
};

// Drives a panel once. It checks that the bus is free, calls `up`, starts the
// bus, enables the panel's drivers and calls `sendFrames`. Then it switches
// the drivers off and stops the bus, whatever `sendFrames` returned. `up`
// brings the voltages up through `supply`; `sendFrames` sends the frames. Both
// return whether they succeeded.
//
// It leaves the voltages up. The caller then calls supply.Down() until that
// returns true, whatever this returned: a start that fails partway may leave
// some of them up, and where none came up, Down() does nothing.
template <typename Up, typename SendFrames>
[[nodiscard]] PanelDrive DrivePanel(PanelSupply& supply, S3PanelBus& bus, std::uint32_t clockHz,
                                    S3PanelBus::InterruptCore core, Up up, SendFrames sendFrames) noexcept {
  // With the bus held, no frame could be sent, so the voltages stay down.
  if (!S3PanelBus::Reclaim()) {
    return PanelDrive::kBusHeld;
  }
  if (!up()) {
    return PanelDrive::kNotUp;
  }
  const bool sent = bus.Start(clockHz, core) && supply.Drive() && sendFrames();
  supply.StopDriving();
  bus.Stop();
  return sent ? PanelDrive::kSent : PanelDrive::kFailed;
}

// How long TakePanelDown() waits before it tries again.
inline constexpr TickType_t kPanelDownAgainTicks = pdMS_TO_TICKS(500);

// Takes the voltages down, for code that no refresh task follows. It returns
// only once they are down, and calls `warn` after each try that failed.
template <typename Warn>
void TakePanelDown(PanelSupply& supply, Warn warn) noexcept {
  while (!supply.Down()) {
    warn();
    vTaskDelay(kPanelDownAgainTicks);
  }
}

}  // namespace bn::hw
