#pragma once

#include <cstdint>
#include <string_view>

#include "core/power.h"
#include "hw/refresh_policy.h"

namespace bn::hw {

// The firmware and simulator share these settings. Optional drivers and
// live readings come from the ports, including how much PSRAM is usable.
enum class PanelKind : std::uint8_t { kPlanes, kLevels };

struct DeviceTraits {
  PanelKind kind = PanelKind::kPlanes;
  bool buttonRow = false;
  core::PowerControls power{};
  RefreshPolicy defaults{};
  RefreshTrials trials{};
};

// On an X4 a full refresh takes 3.6 to 4.7 s and a half one 1.6 s. The other
// panels' full refreshes take 1.6 s or less, so those devices start with one.
inline constexpr DeviceTraits kX4Traits{
    .buttonRow = true,
    .defaults = {.turnWaitUs = kTurnWaitUs, .fastBookSelection = true, .fastChapters = true, .halfAtStart = true},
    .trials = {.profile = "x4", .pressure = true}};
inline constexpr DeviceTraits kX3Traits{.buttonRow = true, .trials = {.profile = "x3", .pressure = true}};
inline constexpr DeviceTraits kT5Traits{.kind = PanelKind::kLevels,
                                        .power = {.key = core::PowerKey::kWakeOnly, .wake = core::WakeGesture::kHold},
                                        .trials = {.profile = "t5", .deferLayout = true}};
inline constexpr DeviceTraits kPaperS3Traits{
    .kind = PanelKind::kLevels,
    .power = {.key = core::PowerKey::kWakeOnly, .wake = core::WakeGesture::kPress},
    .trials = {.profile = "papers3", .deferLayout = true}};
inline constexpr DeviceTraits kMetalio4PlusTraits{.kind = PanelKind::kLevels};
inline constexpr DeviceTraits kMetalio4Traits{.trials = {.profile = "metalio4"}};
inline constexpr DeviceTraits kA4Traits{.trials = {.profile = "a4"}};
inline constexpr DeviceTraits kA4LiteTraits{.trials = {.profile = "a4lite"}};
inline constexpr DeviceTraits kUnknownTraits{};

// Only a panel with planes can wait for a queued turn. An unrecognized
// trial leaves the device's defaults in force. No trial shows another chapter
// with a fast refresh, so "both" is the X4's own policy with a half refresh there.
constexpr RefreshPolicy RefreshFor(const DeviceTraits& device, std::string_view trial = {}) noexcept {
  if (device.trials.profile == nullptr ||
      (trial != "baseline" && trial != "books" && trial != "turns" && trial != "both")) {
    return device.defaults;
  }
  const bool wait = device.kind == PanelKind::kPlanes && (trial == "turns" || trial == "both");
  return {.turnWaitUs = wait ? kTurnWaitUs : 0,
          .fastBookSelection = trial == "books" || trial == "both",
          .halfAtStart = device.defaults.halfAtStart};
}

// Private to the hardware layer. A failed probe selects kUnknownTraits.
const DeviceTraits& SystemTraits() noexcept;

}  // namespace bn::hw
