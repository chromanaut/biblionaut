#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "s3panel/panel_bus.h"
#include "s3panel/panel_supply.h"

// The order of the steps that power, drive, and release a panel without a
// controller (docs/panel-and-buttons.md, Panel power and completion). Drive
// such a panel only through DrivePanel(), so that every user keeps this order.

namespace bn::hw {

// The result of DrivePanel().
enum class PanelDrive : std::uint8_t {
  kBusHeld,  // The bus still waits for an earlier row. No voltage came up.
  kNotUp,    // The voltages did not come up.
  kFailed,   // The bus or the panel's drivers did not start, or the frames failed.
  kSent,
};

// Drives a panel once: brings the voltages up, starts the bus, enables the
// panel's drivers, sends the frames, disables the drivers, and stops the bus.
// `up` brings the voltages up through `supply`, and `sendFrames` sends the
// frames. Both return whether they succeeded. The bus's interrupt runs on
// `core`.
//
// This function leaves the voltages up. After every call, including one that
// fails, call PanelDown() until it returns true. A failed start may leave some
// of the voltages up.
//
// If the drivers may still be on, this function drives the panel's lines low
// and leaves it to PanelDown() to release them. If the lines floated, they
// could select rows at random.
template <typename Up, typename SendFrames>
[[nodiscard]] PanelDrive DrivePanel(PanelSupply& supply, S3PanelBus& bus, std::uint32_t clockHz,
                                    S3PanelBus::InterruptCore core, Up up, SendFrames sendFrames) noexcept {
  // While an earlier row holds the bus, the bus can send no frame, so the
  // voltages stay down.
  if (!S3PanelBus::Reclaim()) {
    return PanelDrive::kBusHeld;
  }
  if (!up()) {
    return PanelDrive::kNotUp;
  }
  const bool sent = bus.Start(clockHz, core) && supply.Drive() && sendFrames();
  supply.StopDriving();
  if (supply.DriversOff()) {
    bus.Stop();
  } else {
    bus.HoldLow();
  }
  return sent ? PanelDrive::kSent : PanelDrive::kFailed;
}

// Switches the voltages off (PanelSupply::Down()), and then releases the lines
// if DrivePanel() left them low. Returns whether the voltages are off.
[[nodiscard]] inline bool PanelDown(PanelSupply& supply, S3PanelBus& bus) noexcept {
  if (!supply.Down()) {
    return false;
  }
  if (bus.HeldLow()) {
    bus.Stop();
  }
  return true;
}

// The time between two tries of TakePanelDown().
inline constexpr TickType_t kPanelDownAgainTicks = pdMS_TO_TICKS(500);

// Switches the voltages off, for code that runs without the refresh task. It
// returns only once they are off, and calls `warn` after each failed try.
template <typename Warn>
void TakePanelDown(PanelSupply& supply, S3PanelBus& bus, Warn warn) noexcept {
  while (!PanelDown(supply, bus)) {
    warn();
    vTaskDelay(kPanelDownAgainTicks);
  }
}

}  // namespace bn::hw
