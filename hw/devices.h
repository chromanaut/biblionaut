#pragma once

#include "core/power.h"
#include "device_config.h"
#include "device_traits.h"
#include "hw/refresh_policy.h"

namespace bn::hw {

// The configuration of every device. Only the code that selects a port and the
// desktop's profiles include this. The densities come from the panels' active
// dimensions (docs/devices.md).
inline constexpr DeviceTraits kT5Traits{.kind = PanelKind::kLevels,
                                        .pixelsPerInch = 234,
                                        .power = {.key = core::PowerKey::kWakeOnly, .wake = core::WakeGesture::kHold}};
inline constexpr DeviceTraits kPaperS3Traits{
    .kind = PanelKind::kLevels,
    .pixelsPerInch = 234,
    .power = {.key = core::PowerKey::kWakeOnly, .wake = core::WakeGesture::kPress}};

// The X4 starts with a half refresh, because its full refresh takes 3.6 to 4.7
// s, and its half refresh 1.6 s. No other device's full refresh takes longer
// than 1.6 s.
inline constexpr RefreshPolicy kX4Defaults{
    .turnWaitUs = kTurnWaitUs, .fastBookSelection = true, .fastChapters = true, .halfAtStart = true};

inline constexpr DeviceConfig kX4Config{.name = "Xteink X4",
                                        .traits = {.pixelsPerInch = 217, .buttonRow = true},
                                        .defaults = kX4Defaults,
                                        .trials = {.profile = "x4", .pressure = true}};
inline constexpr DeviceConfig kX3Config{.name = "Xteink X3",
                                        .traits = {.pixelsPerInch = 257, .buttonRow = true},
                                        .trials = {.profile = "x3", .pressure = true}};
inline constexpr DeviceConfig kT5Config{
    .name = "LilyGo T5 S3 Pro Lite", .traits = kT5Traits, .trials = {.profile = "t5"}};
inline constexpr DeviceConfig kPaperS3Config{
    .name = "M5Stack PaperS3", .traits = kPaperS3Traits, .trials = {.profile = "papers3"}};
inline constexpr DeviceConfig kMetalio4PlusConfig{
    .name = "Metalio E-Ink 4 Plus",
    .traits = {.kind = PanelKind::kLevels, .pixelsPerInch = 297},
    .trials = {.profile = "metalio4plus", .policy = false, .sleep = false}};
inline constexpr DeviceConfig kMetalio4Config{
    .name = "Metalio E-Ink 4", .traits = {.pixelsPerInch = 235}, .trials = {.profile = "metalio4"}};
inline constexpr DeviceConfig kA4Config{
    .name = "Eegoread A4", .traits = {.pixelsPerInch = 238}, .trials = {.profile = "a4"}};
inline constexpr DeviceConfig kA4LiteConfig{
    .name = "Eegoread A4 Lite", .traits = {.pixelsPerInch = 238}, .trials = {.profile = "a4lite"}};
// The configuration if the port does not recognize the board.
inline constexpr DeviceConfig kUnknownConfig{};

}  // namespace bn::hw
