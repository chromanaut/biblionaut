#pragma once

#include "core/power.h"
#include "device_config.h"
#include "device_traits.h"
#include "hw/refresh_policy.h"

namespace bn::hw {

// Only port selection and desktop profiles need to name devices.
inline constexpr DeviceTraits kXteinkTraits{.buttonRow = true};
inline constexpr DeviceTraits kT5Traits{.kind = PanelKind::kLevels,
                                        .power = {.key = core::PowerKey::kWakeOnly, .wake = core::WakeGesture::kHold}};
inline constexpr DeviceTraits kPaperS3Traits{
    .kind = PanelKind::kLevels, .power = {.key = core::PowerKey::kWakeOnly, .wake = core::WakeGesture::kPress}};

// On an X4 a full refresh takes 3.6 to 4.7 s and a half one 1.6 s. The other
// panels' full refreshes take 1.6 s or less, so those devices start with one.
inline constexpr RefreshPolicy kX4Defaults{
    .turnWaitUs = kTurnWaitUs, .fastBookSelection = true, .fastChapters = true, .halfAtStart = true};

inline constexpr DeviceConfig kX4Config{
    .traits = kXteinkTraits, .defaults = kX4Defaults, .trials = {.profile = "x4", .pressure = true}};
inline constexpr DeviceConfig kX3Config{.traits = kXteinkTraits, .trials = {.profile = "x3", .pressure = true}};
inline constexpr DeviceConfig kT5Config{.traits = kT5Traits, .trials = {.profile = "t5", .deferLayout = true}};
inline constexpr DeviceConfig kPaperS3Config{.traits = kPaperS3Traits,
                                             .trials = {.profile = "papers3", .deferLayout = true}};
inline constexpr DeviceConfig kMetalio4PlusConfig{.traits = {.kind = PanelKind::kLevels}};
inline constexpr DeviceConfig kMetalio4Config{.trials = {.profile = "metalio4"}};
inline constexpr DeviceConfig kA4Config{.trials = {.profile = "a4"}};
inline constexpr DeviceConfig kA4LiteConfig{.trials = {.profile = "a4lite"}};
// A failed probe has no workload profile and enables no experiments.
inline constexpr DeviceConfig kUnknownConfig{};

}  // namespace bn::hw
